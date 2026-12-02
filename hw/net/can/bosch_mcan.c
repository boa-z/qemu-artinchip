/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/net/bosch_mcan.h"
#include "migration/vmstate.h"
#include "net/can_emu.h"

enum {
    CREL = 0x00, ENDN = 0x04, DBTP = 0x0c, TEST = 0x10, CCCR = 0x18,
    NBTP = 0x1c, TSCC = 0x20, TOCC = 0x28, PSR = 0x44, TDCR = 0x48,
    IR = 0x50, IE = 0x54, ILS = 0x58, ILE = 0x5c,
    GFC = 0x80, SIDFC = 0x84, XIDFC = 0x88, XIDAM = 0x90,
    RXF0C = 0xa0, RXF0S = 0xa4, RXF0A = 0xa8, RXBC = 0xac,
    RXF1C = 0xb0, RXF1S = 0xb4, RXF1A = 0xb8, RXESC = 0xbc,
    TXBC = 0xc0, TXFQS = 0xc4, TXESC = 0xc8, TXBAR = 0xd0,
    TXBTO = 0xd8, TXBTIE = 0xe0, TXEFC = 0xf0, TXEFS = 0xf4, TXEFA = 0xf8,
};

#define CCCR_INIT BIT(0)
#define CCCR_CCE BIT(1)
#define CCCR_MON BIT(5)
#define CCCR_TEST BIT(7)
#define CCCR_FDOE BIT(8)
#define CCCR_BRSE BIT(9)
#define TEST_LBCK BIT(4)
#define IR_TC BIT(9)
#define IR_MRAF BIT(17)
#define IR_PEA BIT(27)
#define HEADER_RTR BIT(29)
#define HEADER_XTD BIT(30)
#define HEADER_ESI BIT(31)
#define HEADER_BRS BIT(20)
#define HEADER_FDF BIT(21)
#define HEADER_EFC BIT(23)
#define D33X_DMU_TX_ELEMENT 0x200
#define D33X_DMU_RX0_ELEMENT 0x280
#define D33X_DMU_RX1_ELEMENT 0x300
#define D33X_DMU_TXE_ELEMENT 0x380
#define D33X_DMU_ITN 0x3c4
#define D33X_DMU_QCR 0x3c8
#define D33X_DMU_DMACFG 0x3e0
#define D33X_DMU_TXR BIT(0)
#define D33X_DMU_RX0R BIT(1)
#define D33X_DMU_RX1R BIT(2)
#define D33X_DMU_TXER BIT(3)
#define D33X_DMU_WBAE BIT(9)
#define D33X_DMU_DTPEN BIT(10)
#define D33X_DMU_TX_DMA 3U
#define D33X_DMU_RX_DMA(fifo) (3U << (2 + 2 * (fifo)))
#define D33X_DMU_TX_AIA BIT(16)
#define D33X_DMU_RX_AIA(fifo) BIT(17 + (fifo))
#define D33X_DMU_CFG_MASK (D33X_DMU_DTPEN | D33X_DMU_WBAE | \
                           D33X_DMU_TX_DMA | D33X_DMU_RX_DMA(0) | \
                           D33X_DMU_RX_DMA(1) | D33X_DMU_RX_DMA(2))
#define D33X_DMU_AIA_MASK (D33X_DMU_TX_AIA | D33X_DMU_RX_AIA(0) | \
                           D33X_DMU_RX_AIA(1) | D33X_DMU_RX_AIA(2))
#define D33X_DMU_DATA_BYTES 72

OBJECT_DECLARE_SIMPLE_TYPE(BoschMCanState, BOSCH_MCAN)

typedef struct MCanFifo {
    uint8_t head;
    uint8_t count;
    bool lost;
} MCanFifo;

struct BoschMCanState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    MemoryRegion *ram;
    Clock *clock;
    CanBusState *bus;
    CanBusClientState client;
    qemu_irq irq[2];
    uint32_t reg[64];
    MCanFifo fifo[3];
    uint8_t tx_put;
    bool d33x_dmu;
    uint32_t dmu_config;
    uint32_t dmu_auto_addr;
    uint8_t dmu_count[4];
    qemu_irq rx_request[3];
    qemu_irq tx_request;
    uint8_t dmu_tx_words;
    uint8_t dmu_read_words[3];
    uint8_t dmu_tx_data[D33X_DMU_DATA_BYTES];
};

static const unsigned fifo_config[] = { RXF0C, RXF1C, TXEFC };
static const unsigned fifo_irq_shift[] = { 0, 4, 12 };
static const unsigned payload_sizes[] = { 8, 12, 16, 20, 24, 32, 48, 64 };

static bool dmu_tx_ready(BoschMCanState *s);

static void mcan_irq_update(BoschMCanState *s)
{
    uint32_t active = clock_is_enabled(s->clock) ?
                      s->reg[IR / 4] & s->reg[IE / 4] : 0;
    uint32_t tx_mask = D33X_DMU_TX_DMA | D33X_DMU_WBAE;

    qemu_set_irq(s->irq[0], (s->reg[ILE / 4] & 1) &&
                 (active & ~s->reg[ILS / 4]));
    qemu_set_irq(s->irq[1], (s->reg[ILE / 4] & 2) &&
                 (active & s->reg[ILS / 4]));
    if (!s->d33x_dmu) {
        return;
    }
    qemu_set_irq(s->tx_request, clock_is_enabled(s->clock) && dmu_tx_ready(s) &&
                 (s->dmu_config & tx_mask) == tx_mask);
    for (unsigned fifo = 0; fifo < ARRAY_SIZE(s->rx_request); fifo++) {
        uint32_t mask = D33X_DMU_RX_DMA(fifo) | D33X_DMU_WBAE;
        bool request = clock_is_enabled(s->clock) &&
                       !(s->reg[CCCR / 4] & CCCR_INIT) &&
                       (s->dmu_config & mask) == mask && s->fifo[fifo].count;

        qemu_set_irq(s->rx_request[fifo], request);
    }
}

static uint8_t *mcan_ram(BoschMCanState *s, uint32_t config,
                         unsigned index, unsigned bytes)
{
    hwaddr offset = (config & 0xfffc) + index * bytes;

    if (offset + bytes > memory_region_size(s->ram)) {
        s->reg[IR / 4] |= IR_MRAF;
        return NULL;
    }
    return (uint8_t *)memory_region_get_ram_ptr(s->ram) + offset;
}

static unsigned mcan_fifo_size(unsigned fifo, uint32_t config)
{
    return fifo == 2 ? MIN(extract32(config, 16, 6), 32) :
                       MIN(extract32(config, 16, 7), 64);
}

static void mcan_fifo_push(BoschMCanState *s, unsigned fifo,
                           const uint8_t *data, unsigned bytes)
{
    MCanFifo *queue = &s->fifo[fifo];
    uint32_t config = s->reg[fifo_config[fifo] / 4];
    unsigned capacity = mcan_fifo_size(fifo, config);
    unsigned shift = fifo_irq_shift[fifo];
    unsigned watermark = extract32(config, 24, fifo == 2 ? 6 : 7);
    unsigned put;
    uint8_t *entry;

    if (!capacity) {
        return;
    }
    put = (queue->head + queue->count) % capacity;
    if (queue->count == capacity && (fifo == 2 || !(config & BIT(31)))) {
        queue->lost = true;
        s->reg[IR / 4] |= BIT(shift + 3);
        return;
    }
    entry = mcan_ram(s, config, put, bytes);
    if (!entry) {
        return;
    }
    memcpy(entry, data, bytes);
    memory_region_set_dirty(s->ram, (config & 0xfffc) + put * bytes, bytes);
    if (queue->count == capacity) {
        queue->head = (queue->head + 1) % capacity;
        s->dmu_read_words[fifo] = 0;
    } else {
        queue->count++;
    }
    s->reg[IR / 4] |= BIT(shift);
    if (queue->count == watermark) {
        s->reg[IR / 4] |= BIT(shift + 1);
    }
    if (queue->count == capacity) {
        s->reg[IR / 4] |= BIT(shift + 2);
    }
}

static int mcan_filter(BoschMCanState *s, const qemu_can_frame *frame,
                       unsigned *filter_index)
{
    bool extended = frame->can_id & QEMU_CAN_EFF_FLAG;
    uint32_t global = s->reg[GFC / 4];
    uint32_t id = frame->can_id & (extended ? QEMU_CAN_EFF_MASK :
                                             QEMU_CAN_SFF_MASK);
    uint32_t config = s->reg[(extended ? XIDFC : SIDFC) / 4];
    unsigned count = MIN(extract32(config, 16, extended ? 7 : 8),
                         extended ? 64 : 128);

    if ((frame->can_id & QEMU_CAN_RTR_FLAG) &&
        (global & BIT(extended ? 0 : 1))) {
        return -1;
    }
    for (unsigned index = 0; index < count; index++) {
        uint8_t *entry = mcan_ram(s, config, index, extended ? 8 : 4);
        uint32_t first, second, key;
        unsigned type, action;

        if (!entry) {
            return -1;
        }
        first = ldl_le_p(entry);
        second = extended ? ldl_le_p(entry + 4) : first;
        type = extract32(second, 30, 2);
        action = extract32(first, extended ? 29 : 27, 3);
        if (!action || (!extended && type == 3)) {
            continue;
        }
        key = extended && type == 0 ? id & s->reg[XIDAM / 4] : id;
        first = extended ? first & QEMU_CAN_EFF_MASK : extract32(first, 16, 11);
        second &= extended ? QEMU_CAN_EFF_MASK : QEMU_CAN_SFF_MASK;
        if ((type == 1 && key != first && key != second) ||
            (type == 2 && (key & second) != (first & second)) ||
            ((type == 0 || type == 3) && (key < first || key > second))) {
            continue;
        }
        *filter_index = index;
        return action == 1 || action == 5 ? 0 :
               action == 2 || action == 6 ? 1 : -1;
    }
    *filter_index = 0x80;
    return extract32(global, extended ? 2 : 4, 2);
}

static void mcan_receive_frame(BoschMCanState *s, const qemu_can_frame *frame)
{
    bool fd = frame->flags & QEMU_CAN_FRMF_TYPE_FD;
    bool extended = frame->can_id & QEMU_CAN_EFF_FLAG;
    unsigned index, bytes;
    uint8_t data[72] = {};
    uint32_t first, second;
    int fifo;

    if (frame->can_id & QEMU_CAN_ERR_FLAG || frame->can_dlc > 64 ||
        (fd && !(s->reg[CCCR / 4] & CCCR_FDOE))) {
        return;
    }
    fifo = mcan_filter(s, frame, &index);
    if (fifo < 0 || fifo > 1) {
        return;
    }
    bytes = payload_sizes[extract32(s->reg[RXESC / 4], 4 * fifo, 3)];
    first = extended ? HEADER_XTD | (frame->can_id & QEMU_CAN_EFF_MASK) :
                       (frame->can_id & QEMU_CAN_SFF_MASK) << 18;
    first |= frame->can_id & QEMU_CAN_RTR_FLAG ? HEADER_RTR : 0;
    first |= frame->flags & QEMU_CAN_FRMF_ESI ? HEADER_ESI : 0;
    second = index << 24 | can_len2dlc(frame->can_dlc) << 16;
    second |= fd ? HEADER_FDF : 0;
    second |= frame->flags & QEMU_CAN_FRMF_BRS ? HEADER_BRS : 0;
    stl_le_p(data, first);
    stl_le_p(data + 4, second);
    if (!(first & HEADER_RTR)) {
        memcpy(data + 8, frame->data, MIN(bytes, frame->can_dlc));
    }
    mcan_fifo_push(s, fifo, data, bytes + 8);
}

static bool mcan_can_receive(CanBusClientState *client)
{
    BoschMCanState *s = container_of(client, BoschMCanState, client);

    return clock_is_enabled(s->clock) && !(s->reg[CCCR / 4] & CCCR_INIT) &&
           !((s->reg[CCCR / 4] & CCCR_TEST) && (s->reg[TEST / 4] & TEST_LBCK));
}

static ssize_t mcan_receive(CanBusClientState *client,
                            const qemu_can_frame *frames, size_t count)
{
    BoschMCanState *s = container_of(client, BoschMCanState, client);
    size_t accepted = 0;

    for (size_t index = 0; index < count; index++) {
        const qemu_can_frame *frame = &frames[index];

        if (!(frame->flags & QEMU_CAN_FRMF_TYPE_FD) ||
            (s->reg[CCCR / 4] & CCCR_FDOE)) {
            mcan_receive_frame(s, frame);
            accepted++;
        }
    }
    mcan_irq_update(s);
    return s->reg[CCCR / 4] & CCCR_MON ? 0 : accepted;
}

static CanBusClientInfo mcan_bus_info = {
    .can_receive = mcan_can_receive,
    .receive = mcan_receive,
};

static unsigned mcan_tx_dedicated(BoschMCanState *s)
{
    return MIN(extract32(s->reg[TXBC / 4], 16, 6), 32);
}

static unsigned mcan_tx_fifo(BoschMCanState *s)
{
    return MIN(extract32(s->reg[TXBC / 4], 24, 6), 32 - mcan_tx_dedicated(s));
}

static void mcan_transmit(BoschMCanState *s, unsigned index)
{
    uint32_t control = s->reg[CCCR / 4];
    bool loopback = (control & CCCR_TEST) && (s->reg[TEST / 4] & TEST_LBCK);
    unsigned bytes = payload_sizes[s->reg[TXESC / 4] & 7];
    unsigned dedicated = mcan_tx_dedicated(s);
    unsigned capacity = mcan_tx_fifo(s);
    uint8_t *entry = mcan_ram(s, s->reg[TXBC / 4], index, bytes + 8);
    qemu_can_frame frame = {};
    uint32_t first, second;
    unsigned dlc;

    s->reg[TXBTO / 4] &= ~BIT(index);
    if (index >= dedicated) {
        s->tx_put = (index - dedicated + 1) % capacity;
    }
    if (!entry) {
        return;
    }
    first = ldl_le_p(entry);
    second = ldl_le_p(entry + 4);
    frame.can_id = first & HEADER_XTD ? QEMU_CAN_EFF_FLAG |
                   (first & QEMU_CAN_EFF_MASK) : extract32(first, 18, 11);
    dlc = extract32(second, 16, 4);
    if (!(first & HEADER_RTR) && (second & HEADER_FDF) &&
        (control & CCCR_FDOE)) {
        frame.flags = QEMU_CAN_FRMF_TYPE_FD;
        frame.flags |= (second & HEADER_BRS) && (control & CCCR_BRSE) ?
                       QEMU_CAN_FRMF_BRS : 0;
        frame.flags |= first & HEADER_ESI ? QEMU_CAN_FRMF_ESI : 0;
        frame.can_dlc = can_dlc2len(dlc);
    } else {
        frame.can_id |= first & HEADER_RTR ? QEMU_CAN_RTR_FLAG : 0;
        frame.can_dlc = MIN(dlc, 8);
    }
    if (!(frame.can_id & QEMU_CAN_RTR_FLAG)) {
        memcpy(frame.data, entry + 8, MIN(frame.can_dlc, bytes));
        memset(frame.data + MIN(frame.can_dlc, bytes), 0xcc,
               frame.can_dlc - MIN(frame.can_dlc, bytes));
    }
    if (loopback) {
        mcan_receive_frame(s, &frame);
    } else if ((control & CCCR_MON) ||
               can_bus_client_send(&s->client, &frame, 1) <= 0) {
        s->reg[PSR / 4] = deposit32(s->reg[PSR / 4], 0, 3, 3);
        s->reg[IR / 4] |= IR_PEA;
        return;
    }
    s->reg[TXBTO / 4] |= BIT(index);
    if (s->reg[TXBTIE / 4] & BIT(index)) {
        s->reg[IR / 4] |= IR_TC;
    }
    if (second & HEADER_EFC) {
        uint8_t event[8];

        stl_le_p(event, first);
        second &= 0xff0f0000;
        second |= frame.flags & QEMU_CAN_FRMF_TYPE_FD ? HEADER_FDF : 0;
        second |= frame.flags & QEMU_CAN_FRMF_BRS ? HEADER_BRS : 0;
        stl_le_p(event + 4, second | BIT(22));
        mcan_fifo_push(s, 2, event, sizeof(event));
    }
}

static bool dmu_tx_ready(BoschMCanState *s)
{
    return (s->dmu_config & D33X_DMU_DTPEN) && mcan_tx_fifo(s) &&
           !(s->reg[CCCR / 4] & CCCR_INIT);
}

static unsigned dmu_tx_payload_length(BoschMCanState *s)
{
    uint32_t header = ldl_le_p(s->dmu_tx_data);
    uint32_t format = ldl_le_p(s->dmu_tx_data + 4);
    unsigned dlc = extract32(format, 16, 4);

    if (header & HEADER_RTR) {
        return 0;
    }
    return format & HEADER_FDF ? can_dlc2len(dlc) : MIN(dlc, 8);
}

static void dmu_tx_write(BoschMCanState *s, unsigned offset, uint32_t value)
{
    unsigned word = (offset - D33X_DMU_TX_ELEMENT) / 4;
    unsigned capacity = payload_sizes[s->reg[TXESC / 4] & 7];
    unsigned length, index;
    uint32_t config;
    uint8_t *entry;

    if (!dmu_tx_ready(s)) {
        return;
    }
    if (!word && (s->dmu_auto_addr & D33X_DMU_TX_AIA)) {
        word = s->dmu_tx_words;
    } else if (!word) {
        s->dmu_tx_words = 0;
    }
    if (word != s->dmu_tx_words) {
        return;
    }
    stl_le_p(s->dmu_tx_data + word * 4, value);
    if (++s->dmu_tx_words < 2) {
        return;
    }

    length = dmu_tx_payload_length(s);
    if (s->dmu_tx_words != 2 + DIV_ROUND_UP(length, 4)) {
        return;
    }

    s->dmu_tx_words = 0;
    if (length > capacity) {
        return;
    }
    index = mcan_tx_dedicated(s) + s->tx_put;
    config = s->reg[TXBC / 4];
    entry = mcan_ram(s, config, index, capacity + 8);
    if (entry) {
        memset(entry, 0, capacity + 8);
        memcpy(entry, s->dmu_tx_data, length + 8);
        memory_region_set_dirty(s->ram,
                                (config & 0xfffc) + index * (capacity + 8),
                                capacity + 8);
        s->dmu_count[0]++;
        mcan_transmit(s, index);
    }
}

static bool dmu_read_ready(BoschMCanState *s, unsigned fifo)
{
    return (s->dmu_config & (D33X_DMU_DTPEN | D33X_DMU_WBAE)) &&
           !(s->reg[CCCR / 4] & CCCR_INIT) && s->fifo[fifo].count;
}

static unsigned dmu_element_bytes(BoschMCanState *s, unsigned fifo)
{
    return fifo == 2 ? 8 :
           8 + payload_sizes[extract32(s->reg[RXESC / 4], 4 * fifo, 3)];
}

static uint32_t dmu_read_element(BoschMCanState *s, unsigned fifo,
                                 unsigned offset)
{
    MCanFifo *queue = &s->fifo[fifo];
    unsigned bytes = dmu_element_bytes(s, fifo);
    uint32_t config = s->reg[fifo_config[fifo] / 4];
    uint8_t *entry;

    if (offset >= bytes || !dmu_read_ready(s, fifo)) {
        return 0;
    }
    entry = mcan_ram(s, config, queue->head, bytes);
    if (!entry) {
        mcan_irq_update(s);
        return 0;
    }
    if (!offset && (s->dmu_auto_addr & D33X_DMU_RX_AIA(fifo))) {
        offset = s->dmu_read_words[fifo] * 4;
    } else if (!offset) {
        s->dmu_read_words[fifo] = 0;
    }
    if (offset == s->dmu_read_words[fifo] * 4 &&
        ++s->dmu_read_words[fifo] == bytes / 4) {
        queue->head = (queue->head + 1) % mcan_fifo_size(fifo, config);
        queue->count--;
        s->dmu_read_words[fifo] = 0;
        s->dmu_count[1 + fifo]++;
        mcan_irq_update(s);
    }
    return ldl_le_p(entry + offset);
}

static uint64_t mcan_read(void *opaque, hwaddr offset, unsigned size)
{
    BoschMCanState *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return 0;
    }
    if (s->d33x_dmu) {
        if (offset == D33X_DMU_QCR) {
            return ldl_le_p(s->dmu_count);
        }
        if (offset == D33X_DMU_ITN) {
            return s->dmu_auto_addr | (dmu_tx_ready(s) ? D33X_DMU_TXR : 0) |
                   (dmu_read_ready(s, 0) ? D33X_DMU_RX0R : 0) |
                   (dmu_read_ready(s, 1) ? D33X_DMU_RX1R : 0) |
                   (dmu_read_ready(s, 2) ? D33X_DMU_TXER : 0);
        }
        if (offset == D33X_DMU_DMACFG) {
            return s->dmu_config;
        }
        if (offset >= D33X_DMU_RX0_ELEMENT &&
            offset < D33X_DMU_RX0_ELEMENT + D33X_DMU_DATA_BYTES) {
            return dmu_read_element(s, 0, offset - D33X_DMU_RX0_ELEMENT);
        }
        if (offset >= D33X_DMU_RX1_ELEMENT &&
            offset < D33X_DMU_RX1_ELEMENT + D33X_DMU_DATA_BYTES) {
            return dmu_read_element(s, 1, offset - D33X_DMU_RX1_ELEMENT);
        }
        if (offset >= D33X_DMU_TXE_ELEMENT &&
            offset < D33X_DMU_TXE_ELEMENT + 8) {
            return dmu_read_element(s, 2, offset - D33X_DMU_TXE_ELEMENT);
        }
    }
    if (offset >= sizeof(s->reg)) {
        return 0;
    }
    switch (offset) {
    case CREL:
        return 0x33100000;
    case ENDN:
        return 0x87654321;
    case TXFQS: {
        unsigned put = mcan_tx_dedicated(s) + s->tx_put;

        return mcan_tx_fifo(s) | put << 8 | put << 16;
    }
    case RXF0S:
    case RXF1S:
    case TXEFS: {
        unsigned fifo = offset == RXF0S ? 0 : offset == RXF1S ? 1 : 2;
        MCanFifo *queue = &s->fifo[fifo];
        unsigned capacity = mcan_fifo_size(fifo, s->reg[fifo_config[fifo] / 4]);
        unsigned put = capacity ? (queue->head + queue->count) % capacity : 0;

        return queue->count | queue->head << 8 | put << 16 |
               (capacity && queue->count == capacity ? BIT(24) : 0) |
               (queue->lost ? BIT(25) : 0);
    }
    default:
        return s->reg[offset / 4];
    }
}

static void mcan_write(void *opaque, hwaddr offset, uint64_t value,
                       unsigned size)
{
    BoschMCanState *s = opaque;
    uint32_t control = s->reg[CCCR / 4];
    bool config = (control & (CCCR_INIT | CCCR_CCE)) == (CCCR_INIT | CCCR_CCE);

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    if (s->d33x_dmu && offset == D33X_DMU_DMACFG) {
        s->dmu_config = value & D33X_DMU_CFG_MASK;
        if (!(s->dmu_config & D33X_DMU_DTPEN)) {
            s->dmu_tx_words = 0;
        }
        if (!(s->dmu_config & (D33X_DMU_DTPEN | D33X_DMU_WBAE))) {
            memset(s->dmu_read_words, 0, sizeof(s->dmu_read_words));
        }
        mcan_irq_update(s);
        return;
    }
    if (s->d33x_dmu && offset == D33X_DMU_ITN) {
        s->dmu_auto_addr = value & D33X_DMU_AIA_MASK;
        return;
    }
    if (s->d33x_dmu && offset == D33X_DMU_QCR) {
        for (unsigned index = 0; index < ARRAY_SIZE(s->dmu_count); index++) {
            if (extract32(value, 8 * index, 8) == 0xff) {
                s->dmu_count[index] = 0;
            }
        }
        return;
    }
    if (s->d33x_dmu && offset >= D33X_DMU_TX_ELEMENT &&
        offset < D33X_DMU_TX_ELEMENT + D33X_DMU_DATA_BYTES) {
        dmu_tx_write(s, offset, value);
        mcan_irq_update(s);
        return;
    }
    switch (offset) {
    case CCCR: {
        bool stay_in_init = control & value & CCCR_INIT;

        s->reg[CCCR / 4] = (config ? value & 0x3e0 : control & ~3) |
                           (value & CCCR_INIT) |
                           (stay_in_init ? value & CCCR_CCE : 0);
        break;
    }
    case IR:
        s->reg[IR / 4] &= ~value;
        for (unsigned fifo = 0; fifo < ARRAY_SIZE(s->fifo); fifo++) {
            if (value & BIT(fifo_irq_shift[fifo] + 3)) {
                s->fifo[fifo].lost = false;
            }
        }
        break;
    case IE:
    case ILS:
    case ILE:
    case TXBTIE:
        s->reg[offset / 4] = value;
        break;
    case RXF0A:
    case RXF1A:
    case TXEFA: {
        unsigned fifo = offset == RXF0A ? 0 : offset == RXF1A ? 1 : 2;
        MCanFifo *queue = &s->fifo[fifo];
        unsigned capacity = mcan_fifo_size(fifo, s->reg[fifo_config[fifo] / 4]);
        unsigned index = value & (fifo == 2 ? 31 : 63);

        if (index < capacity) {
            unsigned consumed = (index + capacity - queue->head) % capacity + 1;

            if (consumed <= queue->count) {
                queue->count -= consumed;
                queue->head = (index + 1) % capacity;
                s->dmu_read_words[fifo] = 0;
            }
        }
        break;
    }
    case TXBAR:
        if (!(control & CCCR_INIT)) {
            for (unsigned index = 0;
                 index < mcan_tx_dedicated(s) + mcan_tx_fifo(s); index++) {
                if (value & BIT(index)) {
                    mcan_transmit(s, index);
                }
            }
        }
        break;
    case RXF0C:
    case RXF1C:
    case TXEFC:
        if (config) {
            unsigned fifo = offset == RXF0C ? 0 : offset == RXF1C ? 1 : 2;

            s->fifo[fifo] = (MCanFifo){};
            s->dmu_read_words[fifo] = 0;
            s->reg[offset / 4] = value;
        }
        break;
    case TXBC:
        if (config) {
            s->tx_put = 0;
            s->reg[TXBTO / 4] = 0;
            s->reg[offset / 4] = value;
        }
        break;
    case TEST:
        if (config && (control & CCCR_TEST)) {
            s->reg[offset / 4] = value & TEST_LBCK;
        }
        break;
    case DBTP:
    case NBTP:
    case TSCC:
    case TOCC:
    case TDCR:
    case GFC:
    case SIDFC:
    case XIDFC:
    case XIDAM:
    case RXBC:
    case TXESC:
        if (config) {
            s->reg[offset / 4] = value;
        }
        break;
    case RXESC:
        if (config) {
            s->reg[RXESC / 4] = value;
            s->dmu_read_words[0] = 0;
            s->dmu_read_words[1] = 0;
        }
        break;
    }
    mcan_irq_update(s);
}

static const MemoryRegionOps mcan_ops = {
    .read = mcan_read,
    .write = mcan_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void mcan_reset(Object *object, ResetType type)
{
    BoschMCanState *s = BOSCH_MCAN(object);

    memset(s->reg, 0, sizeof(s->reg));
    memset(s->fifo, 0, sizeof(s->fifo));
    memset(s->dmu_tx_data, 0, sizeof(s->dmu_tx_data));
    memset(s->dmu_read_words, 0, sizeof(s->dmu_read_words));
    memset(s->dmu_count, 0, sizeof(s->dmu_count));
    s->dmu_config = 0;
    s->dmu_auto_addr = 0;
    s->dmu_tx_words = 0;
    s->tx_put = 0;
    s->reg[CCCR / 4] = CCCR_INIT;
    s->reg[DBTP / 4] = 0x00000a33;
    s->reg[NBTP / 4] = 0x06000a03;
    s->reg[PSR / 4] = 0x707;
    s->reg[XIDAM / 4] = QEMU_CAN_EFF_MASK;
    mcan_irq_update(s);
}

static void mcan_reset_input(void *opaque, int index, int level)
{
    if (level) {
        mcan_reset(OBJECT(opaque), RESET_TYPE_COLD);
    }
}

static void mcan_clock_changed(void *opaque, ClockEvent event)
{
    mcan_irq_update(opaque);
}

static void mcan_init(Object *object)
{
    BoschMCanState *s = BOSCH_MCAN(object);

    s->clock = qdev_init_clock_in(DEVICE(s), "clock", mcan_clock_changed, s,
                                  ClockUpdate);
    qdev_init_gpio_in_named(DEVICE(s), mcan_reset_input, "reset", 1);
    memory_region_init_io(&s->mmio, object, &mcan_ops, s, TYPE_BOSCH_MCAN,
                          0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
    for (unsigned index = 0; index < ARRAY_SIZE(s->irq); index++) {
        sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq[index]);
    }
}

static void mcan_realize(DeviceState *dev, Error **errp)
{
    BoschMCanState *s = BOSCH_MCAN(dev);

    if (!s->ram || !memory_region_is_ram(s->ram) ||
        memory_region_is_rom(s->ram)) {
        error_setg(errp, "M_CAN requires writable message RAM");
        return;
    }
    s->client.info = &mcan_bus_info;
    if (s->bus && can_bus_insert_client(s->bus, &s->client) < 0) {
        error_setg(errp, "Could not attach M_CAN to CAN bus");
    }
    if (s->d33x_dmu) {
        qdev_init_gpio_out_named(dev, s->rx_request, "rx-request",
                                 ARRAY_SIZE(s->rx_request));
        qdev_init_gpio_out_named(dev, &s->tx_request, "tx-request", 1);
    }
}

static void mcan_unrealize(DeviceState *dev)
{
    can_bus_remove_client(&BOSCH_MCAN(dev)->client);
}

static int mcan_post_load(void *opaque, int version)
{
    BoschMCanState *s = opaque;

    if (s->tx_put >= MAX(1, mcan_tx_fifo(s)) ||
        s->dmu_tx_words >= 2 + DIV_ROUND_UP(dmu_tx_payload_length(s), 4) ||
        (s->dmu_config & ~D33X_DMU_CFG_MASK) ||
        (s->dmu_auto_addr & ~D33X_DMU_AIA_MASK) ||
        ((s->dmu_config || s->dmu_auto_addr || ldl_le_p(s->dmu_count)) &&
         !s->d33x_dmu) ||
        (s->dmu_tx_words && !(s->dmu_config & D33X_DMU_DTPEN))) {
        return -EINVAL;
    }
    for (unsigned fifo = 0; fifo < ARRAY_SIZE(s->fifo); fifo++) {
        unsigned capacity = mcan_fifo_size(fifo, s->reg[fifo_config[fifo] / 4]);

        if (s->fifo[fifo].count > capacity ||
            s->fifo[fifo].head >= MAX(1, capacity)) {
            return -EINVAL;
        }
        if (s->dmu_read_words[fifo] &&
            (!s->fifo[fifo].count ||
             !(s->dmu_config & (D33X_DMU_DTPEN | D33X_DMU_WBAE)) ||
             s->dmu_read_words[fifo] >= dmu_element_bytes(s, fifo) / 4)) {
            return -EINVAL;
        }
    }
    mcan_irq_update(s);
    return 0;
}

static const VMStateDescription vmstate_mcan_fifo = {
    .name = "bosch-mcan/fifo",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(head, MCanFifo),
        VMSTATE_UINT8(count, MCanFifo),
        VMSTATE_BOOL(lost, MCanFifo),
        VMSTATE_END_OF_LIST()
    },
};

static bool mcan_dmu_needed(void *opaque)
{
    BoschMCanState *s = opaque;

    return s->d33x_dmu &&
           (s->dmu_config || s->dmu_auto_addr || s->dmu_tx_words ||
            ldl_le_p(s->dmu_count));
}

static const VMStateDescription vmstate_mcan_dmu = {
    .name = TYPE_BOSCH_MCAN "/d33x-dmu",
    .version_id = 4,
    .minimum_version_id = 1,
    .needed = mcan_dmu_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(dmu_config, BoschMCanState),
        VMSTATE_UINT8(dmu_tx_words, BoschMCanState),
        VMSTATE_UINT8_ARRAY(dmu_tx_data, BoschMCanState, D33X_DMU_DATA_BYTES),
        VMSTATE_UINT8_ARRAY_V(dmu_read_words, BoschMCanState, 3, 2),
        VMSTATE_UINT32_V(dmu_auto_addr, BoschMCanState, 3),
        VMSTATE_UINT8_ARRAY_V(dmu_count, BoschMCanState, 4, 4),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_mcan = {
    .name = TYPE_BOSCH_MCAN,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = mcan_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(reg, BoschMCanState, 64),
        VMSTATE_STRUCT_ARRAY(fifo, BoschMCanState, 3, 0, vmstate_mcan_fifo,
                             MCanFifo),
        VMSTATE_UINT8(tx_put, BoschMCanState),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_mcan_dmu,
        NULL
    },
};

static const Property mcan_properties[] = {
    DEFINE_PROP_BOOL("d33x-dmu", BoschMCanState, d33x_dmu, false),
    DEFINE_PROP_LINK("canbus", BoschMCanState, bus, TYPE_CAN_BUS,
                     CanBusState *),
    DEFINE_PROP_LINK("message-ram", BoschMCanState, ram, TYPE_MEMORY_REGION,
                     MemoryRegion *),
};

static void mcan_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = mcan_realize;
    dc->unrealize = mcan_unrealize;
    dc->user_creatable = false;
    dc->vmsd = &vmstate_mcan;
    RESETTABLE_CLASS(klass)->phases.hold = mcan_reset;
    device_class_set_props(dc, mcan_properties);
}

static const TypeInfo mcan_type = {
    .name = TYPE_BOSCH_MCAN,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(BoschMCanState),
    .instance_init = mcan_init,
    .class_init = mcan_class_init,
};

static void mcan_register(void)
{
    type_register_static(&mcan_type);
}

type_init(mcan_register)
