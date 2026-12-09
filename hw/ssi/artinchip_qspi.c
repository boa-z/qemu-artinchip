/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/core/clock.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/ssi/artinchip_qspi.h"
#include "hw/ssi/artinchip_spienc.h"
#include "hw/ssi/ssi.h"
#include "migration/vmstate.h"
#include "qemu/fifo8.h"
#include "qemu/log.h"
#include "qemu/rcu.h"
#include "qemu/timer.h"
#include "system/address-spaces.h"
#include "system/dma.h"
#include "trace.h"

#define QSPI_VER       0x000
#define QSPI_CFG       0x004
#define QSPI_TCFG      0x008
#define QSPI_PHACTL    0x00c
#define QSPI_ICR       0x010
#define QSPI_ISTS      0x014
#define QSPI_FCTL      0x018
#define QSPI_FSTS      0x01c
#define QSPI_CCFG      0x024
#define QSPI_TBC       0x030
#define QSPI_TWC       0x034
#define QSPI_TMC       0x038
#define QSPI_BMTC      0x040
#define QSPI_BMCLK     0x044
#define QSPI_BMTXD     0x048
#define QSPI_BMRXD     0x04c
#define QSPI_BTR       0x050
#define QSPI_RCM       0x054
#define QSPI_WRAP_LEN  0x060
#define QSPI_DCR       0x088
#define QSPI_IDMA_TXLEN  0x08c
#define QSPI_IDMA_RXLEN  0x090
#define QSPI_IDMA_TXADDR 0x094
#define QSPI_IDMA_RXADDR 0x098
#define QSPI_IDMA_BCFG   0x09c

#define CFG_ENABLE     BIT(0)
#define CFG_MASTER     BIT(1)
#define CFG_XIP        BIT(2)
#define CFG_RX_IDMA    BIT(3)
#define CFG_TX_IDMA    BIT(4)
#define CFG_PAUSE      BIT(7)
#define CFG_RESET      BIT(31)
#define TCFG_CS_LOW    BIT(2)
#define TCFG_CS_SW     BIT(6)
#define TCFG_CS_LEVEL  BIT(7)
#define TCFG_DISCARD   BIT(8)
#define TCFG_DUMMY_FF  BIT(9)
#define TCFG_LSB       BIT(12)
#define TCFG_START     BIT(31)
#define BMTC_MODE_MASK 3
#define BMTC_3WIRE     2
#define BMTC_4WIRE     3
#define BMTC_CS_LOW    BIT(5)
#define BMTC_CS_SW     BIT(6)
#define BMTC_CS_LEVEL  BIT(7)
#define BMTC_DONE      BIT(25)
#define BMTC_START     BIT(31)
#define RCM_ADDR_4BYTE BIT(18)
#define RCM_MODE_BYTE  BIT(17)
#define RCM_BYPASS     BIT(16)
#define RCM_MASK       0xfff7ffff
#define BTR_MASK       0xfffdffff
#define FCTL_RX_DMA    BIT(8)
#define FCTL_TX_DMA    BIT(24)
#define TMC_DUAL       BIT(28)
#define TMC_QUAD       BIT(29)
#define IRQ_RX_READY   BIT(0)
#define IRQ_RX_EMPTY   BIT(1)
#define IRQ_RX_FULL    BIT(2)
#define IRQ_TX_READY   BIT(4)
#define IRQ_TX_EMPTY   BIT(5)
#define IRQ_TX_FULL    BIT(6)
#define IRQ_RX_OVERRUN BIT(8)
#define IRQ_RX_UNDERRUN BIT(9)
#define IRQ_TX_OVERRUN BIT(10)
#define IRQ_DONE       BIT(12)
#define IRQ_CS_IDLE    BIT(13)
#define IRQ_MASK       0x3f77
#define IRQ_IDMA_ERROR BIT(20)
#define IRQ_IDMA_RX_UNALIGNED BIT(21)
#define IRQ_IDMA_RX_DONE BIT(22)
#define IRQ_IDMA_TX_DONE BIT(23)
#define IRQ_IDMA_MASK  (0xf << 20)
#define COUNT_MASK     0xffffff
#define FIFO_DEPTH     64
#define IDMA_BATCH_BYTES 4096
#define NUM_CS         4

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipQSPIState, ARTINCHIP_QSPI)

struct ArtInChipQSPIState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    MemoryRegion xip;
    SSIBus *ssi;
    char *bus_name;
    Clock *clock;
    ArtInChipSPIEncState *spienc;
    uint8_t spienc_bus;
    qemu_irq irq;
    qemu_irq rx_request;
    qemu_irq tx_request;
    QEMUTimer *timer;
    Fifo8 tx;
    Fifo8 rx;
    bool bus_enabled;
    bool cs_active;
    bool irq_level;
    bool v34;
    bool internal_dma;
    bool bit_mode;
    uint64_t xip_size;
    uint32_t cfg;
    uint32_t tcfg;
    uint32_t icr;
    uint32_t ists;
    uint32_t fctl;
    uint32_t ccfg;
    uint32_t tbc;
    uint32_t twc;
    uint32_t tmc;
    uint32_t bmtc;
    uint32_t bmtxd;
    uint32_t bmrxd;
    uint32_t btr;
    uint32_t rcm;
    uint32_t wrap_len;
    uint8_t bmclk;
    uint32_t dcr;
    uint32_t remaining;
    uint32_t tx_remaining;
    uint8_t dummy_remaining;
    uint32_t phactl;
    uint32_t idma[5];
};

static bool artinchip_qspi_has_idma(const ArtInChipQSPIState *s)
{
    return s->internal_dma || s->v34;
}

static bool artinchip_qspi_in_bit_mode(const ArtInChipQSPIState *s)
{
    unsigned mode = s->bmtc & BMTC_MODE_MASK;

    return s->bit_mode && (mode == BMTC_3WIRE || mode == BMTC_4WIRE);
}

static void artinchip_qspi_update_irq(ArtInChipQSPIState *s)
{
    bool level = s->bus_enabled && (s->ists & s->icr);

    if (s->irq_level != level) {
        s->irq_level = level;
        qemu_set_irq(s->irq, level);
    }
}

static uint32_t artinchip_qspi_fifo_levels(ArtInChipQSPIState *s)
{
    unsigned rx = fifo8_num_used(&s->rx);
    unsigned tx = fifo8_num_used(&s->tx);

    return (rx ? IRQ_RX_READY : IRQ_RX_EMPTY) |
           (rx == FIFO_DEPTH ? IRQ_RX_FULL : 0) |
           (tx <= extract32(s->fctl, 16, 8) ? IRQ_TX_READY : 0) |
           (tx == 0 ? IRQ_TX_EMPTY : 0) |
           (tx == FIFO_DEPTH ? IRQ_TX_FULL : 0);
}

static void artinchip_qspi_update_requests(ArtInChipQSPIState *s)
{
    bool enabled = s->bus_enabled && clock_is_enabled(s->clock) &&
                   (s->cfg & CFG_ENABLE) && !artinchip_qspi_in_bit_mode(s);
    unsigned rx = fifo8_num_used(&s->rx);
    unsigned tx = fifo8_num_used(&s->tx);

    qemu_set_irq(s->rx_request, enabled && (s->fctl & FCTL_RX_DMA) &&
                 !(s->cfg & CFG_RX_IDMA) &&
                 rx && (rx > extract32(s->fctl, 0, 8) || !s->remaining));
    qemu_set_irq(s->tx_request, enabled && (s->fctl & FCTL_TX_DMA) &&
                 !(s->cfg & CFG_TX_IDMA) &&
                 tx < MIN(extract32(s->fctl, 16, 8), FIFO_DEPTH));
}

static void artinchip_qspi_drive_cs(ArtInChipQSPIState *s, unsigned cs,
                                   bool active_low, bool active)
{
    for (unsigned index = 0; index < NUM_CS; index++) {
        DeviceState *dev = ssi_get_cs(s->ssi, index);

        if (dev && object_property_find(OBJECT(dev), SSI_GPIO_CS "[0]")) {
            bool level = (active && index == cs) ^ active_low;

            qemu_set_irq(qdev_get_gpio_in_named(dev, SSI_GPIO_CS, 0), level);
        }
    }
}

static void artinchip_qspi_update_cs(ArtInChipQSPIState *s)
{
    unsigned cs = extract32(s->tcfg, 4, 2);
    bool active_low = s->tcfg & TCFG_CS_LOW;
    bool active = false;

    if (artinchip_qspi_in_bit_mode(s)) {
        cs = extract32(s->bmtc, 2, 2);
        active_low = s->bmtc & BMTC_CS_LOW;
        if (s->cfg & CFG_ENABLE) {
            active = s->bmtc & BMTC_CS_SW ?
                     !!(s->bmtc & BMTC_CS_LEVEL) != active_low :
                     !!(s->bmtc & BMTC_START);
        }
    } else if (s->cfg & CFG_ENABLE) {
        active = s->tcfg & TCFG_CS_SW ?
                 !!(s->tcfg & TCFG_CS_LEVEL) != active_low : s->remaining != 0;
    }
    if (s->cs_active && !active) {
        s->ists |= IRQ_CS_IDLE;
    }
    s->cs_active = active;
    artinchip_qspi_drive_cs(s, cs, active_low, active);
}

static MemTxResult artinchip_qspi_xip_read(void *opaque, hwaddr offset,
                                          uint64_t *value, unsigned size,
                                          MemTxAttrs attrs)
{
    ArtInChipQSPIState *s = opaque;
    const uint32_t mode = CFG_ENABLE | CFG_MASTER | CFG_XIP;
    unsigned addr_bytes = s->rcm & RCM_ADDR_4BYTE ? 4 : 3;
    uint32_t address = extract64(offset, 0, addr_bytes * 8);
    unsigned dummy_bytes = extract32(s->rcm, 20, 4);
    unsigned cs = extract32(s->tcfg, 4, 2);
    bool active_low = s->tcfg & TCFG_CS_LOW;
    bool decrypt;

    *value = 0;
    if (!s->bus_enabled || !clock_is_enabled(s->clock) ||
        (s->cfg & mode) != mode || s->cs_active || s->remaining ||
        artinchip_qspi_in_bit_mode(s) || (s->tcfg & TCFG_CS_SW) ||
        (s->rcm & RCM_BYPASS) || !ssi_get_cs(s->ssi, cs)) {
        return MEMTX_ERROR;
    }

    artinchip_qspi_drive_cs(s, cs, active_low, true);
    ssi_transfer(s->ssi, s->rcm >> 24);
    for (unsigned byte = addr_bytes; byte > 0; byte--) {
        ssi_transfer(s->ssi, extract32(offset, (byte - 1) * 8, 8));
    }
    if (s->rcm & RCM_MODE_BYTE) {
        ssi_transfer(s->ssi, extract32(s->rcm, 0, 8));
    }
    for (unsigned byte = 0; byte < dummy_bytes; byte++) {
        ssi_transfer(s->ssi, 0);
    }
    decrypt = artinchip_spienc_xip_begin(s->spienc);
    for (unsigned byte = 0; byte < size; byte++) {
        uint8_t data = ssi_transfer(s->ssi, 0);

        if (decrypt) {
            data = artinchip_spienc_xip_byte(s->spienc, address + byte, data);
        }
        *value |= (uint64_t)data << (byte * 8);
    }
    artinchip_qspi_drive_cs(s, cs, active_low, false);
    if (decrypt) {
        artinchip_spienc_xip_end(s->spienc);
    }
    return MEMTX_OK;
}

static bool artinchip_qspi_xip_accepts(void *opaque, hwaddr offset,
                                      unsigned size, bool write,
                                      MemTxAttrs attrs)
{
    return !write;
}

static const MemoryRegionOps artinchip_qspi_xip_ops = {
    .read_with_attrs = artinchip_qspi_xip_read,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 1,
        .max_access_size = 4,
        .unaligned = true,
        .accepts = artinchip_qspi_xip_accepts,
    },
    .impl = {
        .min_access_size = 1,
        .max_access_size = 4,
        .unaligned = true,
    },
};

static void artinchip_qspi_bit_transfer(ArtInChipQSPIState *s)
{
    unsigned tx_bits = extract32(s->bmtc, 8, 6);
    unsigned rx_bits = extract32(s->bmtc, 16, 6);

    if (!artinchip_qspi_in_bit_mode(s) || !clock_is_enabled(s->clock) ||
        (s->cfg & (CFG_ENABLE | CFG_MASTER)) != (CFG_ENABLE | CFG_MASTER)) {
        return;
    }
    if ((!tx_bits && !rx_bits) || tx_bits > 32 || rx_bits > 32 ||
        ((tx_bits | rx_bits) & 7)) {
        qemu_log_mask(LOG_UNIMP, "%s: TX %u bits, RX %u bits\n",
                      __func__, tx_bits, rx_bits);
        return;
    }

    s->bmtc |= BMTC_START;
    artinchip_qspi_update_cs(s);
    for (unsigned shift = 0; shift < tx_bits; shift += 8) {
        ssi_transfer(s->ssi, (uint8_t)(s->bmtxd >> shift));
    }
    if (rx_bits) {
        s->bmrxd = 0;
    }
    for (unsigned shift = 0; shift < rx_bits; shift += 8) {
        s->bmrxd |= (uint32_t)(uint8_t)ssi_transfer(s->ssi, 0) << shift;
    }
    s->bmtc = (s->bmtc & ~BMTC_START) | BMTC_DONE;
    artinchip_qspi_update_cs(s);
}

static uint8_t artinchip_qspi_reverse(uint8_t value)
{
    value = ((value & 0x55) << 1) | ((value >> 1) & 0x55);
    value = ((value & 0x33) << 2) | ((value >> 2) & 0x33);
    return (value << 4) | (value >> 4);
}

static bool artinchip_qspi_discard_rx(ArtInChipQSPIState *s)
{
    bool tx = s->tx_remaining != 0;
    bool multiline = (s->tmc & (TMC_DUAL | TMC_QUAD)) != 0;
    uint32_t single_len = s->tmc & COUNT_MASK;

    return ((s->tcfg & TCFG_DISCARD) && (tx || s->dummy_remaining)) ||
           (tx && multiline && s->tbc - s->remaining >= single_len);
}

static bool artinchip_qspi_can_shift(ArtInChipQSPIState *s)
{
    return (!s->tx_remaining || (s->cfg & CFG_TX_IDMA) ||
            !fifo8_is_empty(&s->tx)) &&
           (artinchip_qspi_discard_rx(s) ||
            (s->cfg & CFG_RX_IDMA) ||
            !fifo8_is_full(&s->rx) || !(s->cfg & CFG_PAUSE));
}

static bool artinchip_qspi_idma_byte(ArtInChipQSPIState *s, bool receive,
                                     uint8_t *data)
{
    unsigned direction = receive;
    uint32_t *length = &s->idma[direction];
    uint32_t *addr = &s->idma[direction + 2];
    MemTxAttrs attrs = { .memory = true };
    MemTxResult result;

    if (!*length) {
        return false;
    }
    if (receive) {
        result = dma_memory_write(&address_space_memory, *addr, data, 1, attrs);
    } else {
        result = dma_memory_read(&address_space_memory, *addr, data, 1, attrs);
    }
    if (result != MEMTX_OK) {
        return false;
    }
    ++*addr;
    if (!--*length) {
        s->ists |= receive ? IRQ_IDMA_RX_DONE : IRQ_IDMA_TX_DONE;
    }
    return true;
}

static int artinchip_qspi_idma_rx_batch(ArtInChipQSPIState *s)
{
    uint8_t data[IDMA_BATCH_BYTES];
    uint32_t address = s->idma[3];
    unsigned count = MIN(s->remaining, sizeof(data));
    MemTxAttrs attrs = { .memory = true };
    uint8_t dummy = s->tcfg & TCFG_DUMMY_FF ? 0xff : 0;
    hwaddr length = count;
    hwaddr offset;
    MemoryRegion *region;

    if (s->tx_remaining || s->dummy_remaining || count > s->idma[1] ||
        count - 1 > UINT32_MAX - address) {
        return 0;
    }
    RCU_READ_LOCK_GUARD();
    region = address_space_translate(&address_space_memory, address, &offset,
                                     &length, true, attrs);
    if (length < count || !memory_region_is_ram(region) ||
        memory_region_is_ram_device(region) || memory_region_is_rom(region)) {
        return 0;
    }
    for (unsigned index = 0; index < count; index++) {
        uint8_t received = ssi_transfer(s->ssi, dummy);
        uint8_t mask;

        if (s->spienc &&
            artinchip_spienc_next(s->spienc, s->spienc_bus, &mask)) {
            artinchip_spienc_byte_done(s->spienc, true, received);
            received ^= mask;
        }

        data[index] = s->tcfg & TCFG_LSB ?
                      artinchip_qspi_reverse(received) : received;
    }
    if (dma_memory_write(&address_space_memory, address, data, count, attrs) !=
        MEMTX_OK) {
        return -1;
    }
    s->idma[3] += count;
    s->idma[1] -= count;
    s->remaining -= count;
    if (!s->idma[1]) {
        s->ists |= IRQ_IDMA_RX_DONE;
    }
    return count;
}

static void artinchip_qspi_run(void *opaque)
{
    ArtInChipQSPIState *s = opaque;
    unsigned budget = FIFO_DEPTH * 2 + 15;

    timer_del(s->timer);
    if (!(s->bus_enabled && clock_is_enabled(s->clock) &&
          (s->cfg & CFG_ENABLE) && s->remaining)) {
        artinchip_qspi_update_irq(s);
        artinchip_qspi_update_requests(s);
        return;
    }

    if (s->v34 && s->tbc > IDMA_BATCH_BYTES && (s->cfg & CFG_RX_IDMA)) {
        int moved = artinchip_qspi_idma_rx_batch(s);

        if (moved < 0) {
            goto idma_error;
        }
        if (moved > 0) {
            budget = 0;
        }
    }

    while (budget-- && s->remaining && artinchip_qspi_can_shift(s)) {
        uint32_t old_levels = artinchip_qspi_fifo_levels(s);
        bool discard = artinchip_qspi_discard_rx(s);
        bool transmit = s->tx_remaining != 0;
        bool receive = !transmit && !s->dummy_remaining;
        uint8_t tx = s->tcfg & TCFG_DUMMY_FF ? 0xff : 0;
        uint8_t rx;
        uint8_t mask;
        bool transform;

        if (transmit) {
            if (s->cfg & CFG_TX_IDMA) {
                if (!artinchip_qspi_idma_byte(s, false, &tx)) {
                    goto idma_error;
                }
            } else {
                tx = fifo8_pop(&s->tx);
            }
            s->tx_remaining--;
        } else if (s->dummy_remaining) {
            s->dummy_remaining--;
        }
        if (s->tcfg & TCFG_LSB) {
            tx = artinchip_qspi_reverse(tx);
        }
        transform = s->spienc &&
                    artinchip_spienc_next(s->spienc, s->spienc_bus, &mask);
        if (transform && transmit) {
            tx ^= mask;
        }
        rx = ssi_transfer(s->ssi, tx);
        if (transform) {
            artinchip_spienc_byte_done(s->spienc, receive, rx);
            if (receive) {
                rx ^= mask;
            }
        }
        if (!discard) {
            if (s->tcfg & TCFG_LSB) {
                rx = artinchip_qspi_reverse(rx);
            }
            if (s->cfg & CFG_RX_IDMA) {
                if (!artinchip_qspi_idma_byte(s, true, &rx)) {
                    goto idma_error;
                }
            } else if (fifo8_is_full(&s->rx)) {
                s->ists |= IRQ_RX_OVERRUN;
            } else {
                fifo8_push(&s->rx, rx);
            }
        }
        s->ists |= artinchip_qspi_fifo_levels(s) & ~old_levels;
        s->remaining--;
    }
    if (!s->remaining) {
        trace_artinchip_qspi_done(s->bus_name);
        s->ists |= IRQ_DONE;
        artinchip_qspi_update_cs(s);
    } else if (artinchip_qspi_can_shift(s)) {
        timer_mod_ns(s->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                     SCALE_US);
    }
    artinchip_qspi_update_irq(s);
    artinchip_qspi_update_requests(s);
    return;

idma_error:
    s->ists |= IRQ_IDMA_ERROR;
    s->remaining = 0;
    s->tx_remaining = 0;
    s->dummy_remaining = 0;
    artinchip_qspi_update_cs(s);
    artinchip_qspi_update_irq(s);
    artinchip_qspi_update_requests(s);
}

static void artinchip_qspi_clock_update(void *opaque, ClockEvent event)
{
    artinchip_qspi_run(opaque);
}

static void artinchip_qspi_bus_enable(void *opaque, int line, int level)
{
    ArtInChipQSPIState *s = opaque;

    s->bus_enabled = level;
    artinchip_qspi_run(s);
}

static uint64_t artinchip_qspi_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipQSPIState *s = opaque;
    uint32_t value = 0;
    uint32_t old_levels;

    if (!s->bus_enabled) {
        return 0;
    }
    switch (offset) {
    case QSPI_VER:
        return 0x00090001;
    case QSPI_CFG:
        return s->cfg;
    case QSPI_TCFG:
        return s->tcfg | (s->remaining ? TCFG_START : 0);
    case QSPI_PHACTL:
        return s->phactl;
    case QSPI_ICR:
        return s->icr;
    case QSPI_ISTS:
        if (s->remaining && (s->fctl & (FCTL_RX_DMA | FCTL_TX_DMA))) {
            artinchip_qspi_update_requests(s);
        }
        return s->ists;
    case QSPI_FCTL:
        return s->fctl;
    case QSPI_FSTS:
        return fifo8_num_used(&s->tx) << 16 | fifo8_num_used(&s->rx);
    case QSPI_CCFG:
        return s->ccfg;
    case QSPI_TBC:
        return s->tbc;
    case QSPI_TWC:
        return s->twc;
    case QSPI_TMC:
        return s->tmc;
    case QSPI_BMTC:
        return s->bmtc;
    case QSPI_BMCLK:
        return s->bmclk;
    case QSPI_BMTXD:
        return s->bmtxd;
    case QSPI_BMRXD:
        return s->bmrxd;
    case QSPI_BTR:
        return s->btr;
    case QSPI_RCM:
        return s->rcm;
    case QSPI_WRAP_LEN:
        return s->wrap_len;
    case QSPI_DCR:
        return s->dcr;
    case QSPI_IDMA_TXLEN ... QSPI_IDMA_BCFG:
        return artinchip_qspi_has_idma(s) ?
               s->idma[(offset - QSPI_IDMA_TXLEN) / 4] : 0;
    case ARTINCHIP_QSPI_RXD:
        old_levels = artinchip_qspi_fifo_levels(s);
        for (unsigned index = 0; index < size; index++) {
            if (fifo8_is_empty(&s->rx)) {
                s->ists |= IRQ_RX_UNDERRUN;
                break;
            }
            value |= (uint32_t)fifo8_pop(&s->rx) << (8 * index);
        }
        s->ists |= artinchip_qspi_fifo_levels(s) & ~old_levels;
        artinchip_qspi_run(s);
        return value;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        return 0;
    }
}

static void artinchip_qspi_reset(Object *obj, ResetType type)
{
    ArtInChipQSPIState *s = ARTINCHIP_QSPI(obj);

    timer_del(s->timer);
    fifo8_reset(&s->rx);
    fifo8_reset(&s->tx);
    s->cfg = CFG_PAUSE;
    s->tcfg = 0x87;
    s->icr = 0;
    s->fctl = 0x00400001;
    s->ccfg = 2;
    s->tbc = 0;
    s->twc = 0;
    s->tmc = 0;
    s->bmtc = 0xa0;
    s->bmclk = 0;
    s->bmtxd = 0;
    s->bmrxd = 0;
    if (s->xip_size) {
        s->btr = 0x77304010;
        s->rcm = 0xeb20a000;
        s->wrap_len = 0x03020100;
    }
    s->dcr = 0;
    s->phactl = 0;
    memset(s->idma, 0, sizeof(s->idma));
    s->remaining = 0;
    s->tx_remaining = 0;
    s->dummy_remaining = 0;
    artinchip_qspi_update_cs(s);
    s->ists = artinchip_qspi_fifo_levels(s);
    artinchip_qspi_update_irq(s);
    artinchip_qspi_update_requests(s);
}

static void artinchip_qspi_reset_input(void *opaque, int line, int level)
{
    if (level) {
        artinchip_qspi_reset(OBJECT(opaque), RESET_TYPE_COLD);
    }
}

static void artinchip_qspi_write(void *opaque, hwaddr offset, uint64_t value,
                                 unsigned size)
{
    ArtInChipQSPIState *s = opaque;
    uint32_t old_levels = artinchip_qspi_fifo_levels(s);
    bool idma = artinchip_qspi_has_idma(s);
    uint32_t irq_mask = IRQ_MASK | (idma ? IRQ_IDMA_MASK : 0);

    if (!s->bus_enabled) {
        return;
    }
    switch (offset) {
    case QSPI_CFG:
        if (value & CFG_RESET) {
            artinchip_qspi_reset(OBJECT(s), RESET_TYPE_COLD);
        }
        s->cfg = value & (CFG_ENABLE | CFG_MASTER | CFG_PAUSE);
        if (s->xip_size) {
            s->cfg |= value & CFG_XIP;
        }
        if (idma) {
            s->cfg |= value & (CFG_RX_IDMA | CFG_TX_IDMA);
        }
        artinchip_qspi_update_cs(s);
        break;
    case QSPI_TCFG:
        if (s->remaining) {
            return;
        }
        s->tcfg = value & 0x02007fff;
        if ((value & TCFG_START) && (s->cfg & CFG_ENABLE) &&
            (s->cfg & CFG_MASTER) && s->tbc) {
            if ((s->bmtc & 3) || (s->tcfg & BIT(25))) {
                qemu_log_mask(LOG_UNIMP, "%s: bit or 3-wire mode\n", __func__);
                break;
            }
            s->remaining = s->tbc;
            s->tx_remaining = MIN(s->remaining, s->twc);
            s->dummy_remaining = MIN(s->remaining - s->tx_remaining,
                                     extract32(s->tmc, 24, 4));
            trace_artinchip_qspi_start(s->bus_name, s->tbc, s->twc, s->tmc);
        }
        artinchip_qspi_update_cs(s);
        break;
    case QSPI_ICR:
        s->icr = value & irq_mask;
        break;
    case QSPI_ISTS:
        s->ists &= ~(value & irq_mask);
        break;
    case QSPI_PHACTL:
        if (s->v34) {
            s->phactl = value & 0xd0f7;
        }
        break;
    case QSPI_FCTL:
        if (value & BIT(31)) {
            fifo8_reset(&s->tx);
        }
        if (value & BIT(15)) {
            fifo8_reset(&s->rx);
        }
        s->fctl = value & 0x01ff01ff;
        break;
    case QSPI_CCFG:
        s->ccfg = value & 0x1fff;
        break;
    case QSPI_TBC:
        s->tbc = value & COUNT_MASK;
        break;
    case QSPI_TWC:
        s->twc = value & COUNT_MASK;
        break;
    case QSPI_TMC:
        s->tmc = value & 0x3fffffff;
        break;
    case QSPI_BMTC:
        if (!s->bit_mode) {
            s->bmtc = value & 0x403f3fef;
            break;
        }
        if (s->remaining) {
            return;
        }
        s->bmtc = (value & 0x403f3fef) |
                  (s->bmtc & BMTC_DONE & ~value);
        artinchip_qspi_update_cs(s);
        if (value & BMTC_START) {
            artinchip_qspi_bit_transfer(s);
        }
        break;
    case QSPI_BMCLK:
        if (s->bit_mode) {
            s->bmclk = value;
        }
        break;
    case QSPI_BMTXD:
        if (s->bit_mode) {
            s->bmtxd = value;
        }
        break;
    case QSPI_BMRXD:
        break;
    case QSPI_BTR:
        if (s->xip_size) {
            s->btr = value & BTR_MASK;
        }
        break;
    case QSPI_RCM:
        if (s->xip_size) {
            s->rcm = value & RCM_MASK;
        }
        break;
    case QSPI_WRAP_LEN:
        if (s->xip_size) {
            s->wrap_len = value;
        }
        break;
    case QSPI_DCR:
        s->dcr = value & 0x1f;
        break;
    case QSPI_IDMA_TXLEN ... QSPI_IDMA_BCFG:
        if (idma) {
            s->idma[(offset - QSPI_IDMA_TXLEN) / 4] = value;
        }
        break;
    case ARTINCHIP_QSPI_TXD:
        for (unsigned index = 0; index < size; index++) {
            if (fifo8_is_full(&s->tx)) {
                s->ists |= IRQ_TX_OVERRUN;
                break;
            }
            fifo8_push(&s->tx, value >> (8 * index));
        }
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        return;
    }
    s->ists |= artinchip_qspi_fifo_levels(s) & ~old_levels;
    artinchip_qspi_run(s);
}

static bool artinchip_qspi_accepts(void *opaque, hwaddr offset, unsigned size,
                                  bool write, MemTxAttrs attrs)
{
    if (offset == ARTINCHIP_QSPI_TXD || offset == ARTINCHIP_QSPI_RXD) {
        return (write == (offset == ARTINCHIP_QSPI_TXD)) && size <= 4;
    }
    return size == 4;
}

static const MemoryRegionOps artinchip_qspi_ops = {
    .read = artinchip_qspi_read,
    .write = artinchip_qspi_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4,
               .accepts = artinchip_qspi_accepts },
    .impl = { .min_access_size = 1, .max_access_size = 4 },
};

static void artinchip_qspi_realize(DeviceState *dev, Error **errp)
{
    ArtInChipQSPIState *s = ARTINCHIP_QSPI(dev);

    s->ssi = ssi_create_bus(dev, s->bus_name);
    if (s->xip_size) {
        memory_region_init_io(&s->xip, OBJECT(s), &artinchip_qspi_xip_ops, s,
                              TYPE_ARTINCHIP_QSPI ".xip", s->xip_size);
        sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->xip);
    }
}

static void artinchip_qspi_init(Object *obj)
{
    ArtInChipQSPIState *s = ARTINCHIP_QSPI(obj);
    DeviceState *dev = DEVICE(obj);

    fifo8_create(&s->tx, FIFO_DEPTH);
    fifo8_create(&s->rx, FIFO_DEPTH);
    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, artinchip_qspi_run, s);
    s->clock = qdev_init_clock_in(dev, "clock", artinchip_qspi_clock_update,
                                 s, ClockUpdate);
    qdev_init_gpio_in_named(dev, artinchip_qspi_bus_enable, "bus-enable", 1);
    qdev_init_gpio_in_named(dev, artinchip_qspi_reset_input, "reset", 1);
    qdev_init_gpio_out_named(dev, &s->rx_request, "rx-request", 1);
    qdev_init_gpio_out_named(dev, &s->tx_request, "tx-request", 1);
    memory_region_init_io(&s->mmio, obj, &artinchip_qspi_ops, s,
                          TYPE_ARTINCHIP_QSPI, 0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
}

static void artinchip_qspi_finalize(Object *obj)
{
    ArtInChipQSPIState *s = ARTINCHIP_QSPI(obj);

    timer_free(s->timer);
    fifo8_destroy(&s->tx);
    fifo8_destroy(&s->rx);
}

static int artinchip_qspi_post_load(void *opaque, int version_id)
{
    ArtInChipQSPIState *s = opaque;

    if (s->remaining > COUNT_MASK || s->tx_remaining > s->remaining ||
        s->dummy_remaining > 15 ||
        s->dummy_remaining > s->remaining - s->tx_remaining) {
        return -EINVAL;
    }
    s->irq_level = s->bus_enabled && (s->ists & s->icr);
    artinchip_qspi_update_requests(s);
    return 0;
}

static bool artinchip_qspi_v34_needed(void *opaque)
{
    return ARTINCHIP_QSPI(opaque)->v34;
}

static const VMStateDescription vmstate_artinchip_qspi_v34 = {
    .name = TYPE_ARTINCHIP_QSPI "/v34",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = artinchip_qspi_v34_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(phactl, ArtInChipQSPIState),
        VMSTATE_UINT32_ARRAY(idma, ArtInChipQSPIState, 5),
        VMSTATE_END_OF_LIST()
    },
};

static bool artinchip_qspi_idma_needed(void *opaque)
{
    const ArtInChipQSPIState *s = ARTINCHIP_QSPI(opaque);

    return s->internal_dma && !s->v34;
}

static const VMStateDescription vmstate_artinchip_qspi_idma = {
    .name = TYPE_ARTINCHIP_QSPI "/idma",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = artinchip_qspi_idma_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(idma, ArtInChipQSPIState, 5),
        VMSTATE_END_OF_LIST()
    },
};

static bool artinchip_qspi_bit_mode_needed(void *opaque)
{
    return ARTINCHIP_QSPI(opaque)->bit_mode;
}

static const VMStateDescription vmstate_artinchip_qspi_bit_mode = {
    .name = TYPE_ARTINCHIP_QSPI "/bit-mode",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = artinchip_qspi_bit_mode_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(bmclk, ArtInChipQSPIState),
        VMSTATE_UINT32(bmtxd, ArtInChipQSPIState),
        VMSTATE_UINT32(bmrxd, ArtInChipQSPIState),
        VMSTATE_END_OF_LIST()
    },
};

static bool artinchip_qspi_xip_needed(void *opaque)
{
    return ARTINCHIP_QSPI(opaque)->xip_size != 0;
}

static const VMStateDescription vmstate_artinchip_qspi_xip = {
    .name = TYPE_ARTINCHIP_QSPI "/xip",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = artinchip_qspi_xip_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(btr, ArtInChipQSPIState),
        VMSTATE_UINT32(rcm, ArtInChipQSPIState),
        VMSTATE_UINT32(wrap_len, ArtInChipQSPIState),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_artinchip_qspi = {
    .name = TYPE_ARTINCHIP_QSPI,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = artinchip_qspi_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_FIFO8(tx, ArtInChipQSPIState),
        VMSTATE_FIFO8(rx, ArtInChipQSPIState),
        VMSTATE_CLOCK(clock, ArtInChipQSPIState),
        VMSTATE_TIMER_PTR(timer, ArtInChipQSPIState),
        VMSTATE_BOOL(bus_enabled, ArtInChipQSPIState),
        VMSTATE_BOOL(cs_active, ArtInChipQSPIState),
        VMSTATE_UINT32(cfg, ArtInChipQSPIState),
        VMSTATE_UINT32(tcfg, ArtInChipQSPIState),
        VMSTATE_UINT32(icr, ArtInChipQSPIState),
        VMSTATE_UINT32(ists, ArtInChipQSPIState),
        VMSTATE_UINT32(fctl, ArtInChipQSPIState),
        VMSTATE_UINT32(ccfg, ArtInChipQSPIState),
        VMSTATE_UINT32(tbc, ArtInChipQSPIState),
        VMSTATE_UINT32(twc, ArtInChipQSPIState),
        VMSTATE_UINT32(tmc, ArtInChipQSPIState),
        VMSTATE_UINT32(bmtc, ArtInChipQSPIState),
        VMSTATE_UINT32(dcr, ArtInChipQSPIState),
        VMSTATE_UINT32(remaining, ArtInChipQSPIState),
        VMSTATE_UINT32(tx_remaining, ArtInChipQSPIState),
        VMSTATE_UINT8(dummy_remaining, ArtInChipQSPIState),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_artinchip_qspi_v34,
        &vmstate_artinchip_qspi_idma,
        &vmstate_artinchip_qspi_bit_mode,
        &vmstate_artinchip_qspi_xip,
        NULL
    },
};

static const Property artinchip_qspi_properties[] = {
    DEFINE_PROP_STRING("bus-name", ArtInChipQSPIState, bus_name),
    DEFINE_PROP_BOOL("v34", ArtInChipQSPIState, v34, false),
    DEFINE_PROP_BOOL("internal-dma", ArtInChipQSPIState, internal_dma, false),
    DEFINE_PROP_BOOL("bit-mode", ArtInChipQSPIState, bit_mode, false),
    DEFINE_PROP_SIZE("xip-size", ArtInChipQSPIState, xip_size, 0),
    DEFINE_PROP_LINK("spienc", ArtInChipQSPIState, spienc,
                     TYPE_ARTINCHIP_SPIENC, ArtInChipSPIEncState *),
    DEFINE_PROP_UINT8("spienc-bus", ArtInChipQSPIState, spienc_bus, 0),
};

static void artinchip_qspi_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = artinchip_qspi_realize;
    dc->vmsd = &vmstate_artinchip_qspi;
    dc->user_creatable = false;
    rc->phases.hold = artinchip_qspi_reset;
    device_class_set_props(dc, artinchip_qspi_properties);
}

static const TypeInfo artinchip_qspi_types[] = {
    {
        .name = TYPE_ARTINCHIP_QSPI,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipQSPIState),
        .instance_init = artinchip_qspi_init,
        .instance_finalize = artinchip_qspi_finalize,
        .class_init = artinchip_qspi_class_init,
    },
};

DEFINE_TYPES(artinchip_qspi_types)
