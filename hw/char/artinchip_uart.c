/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/char/artinchip_uart.h"
#include "hw/char/dw8250.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "migration/vmstate.h"

#define UART_HSK         0x88
#define UART_HALT        0xa4
#define UART_RS485_DE    0xb8
#define UART_RS485_CTL   0xc0
#define UART_RS485_MATCH 0xc4
#define UART_RS485_IDLE  0xc8
#define UART_TX_DELAY    0xcc
#define UART_FIFO_DEPTH  128
#define UART_HSK_WAIT    0xa5
#define UART_HSK_REQUEST 0xe5
#define UART_HALT_TX     BIT(0)
#define UART_DMA_TX_PTE  BIT(6)
#define UART_DMA_RX_PTE  BIT(7)
#define UART_HALT_MASK   (UART_HALT_TX | UART_DMA_TX_PTE | UART_DMA_RX_PTE)
#define UART_RS485_SW_DE BIT(7)
#define UART_RS485_CTL_MASK (UART_RS485_SW_DE | 0x0f)
#define UART_RS485_IDLE_EN BIT(7)
#define UART_RS485_BUSY  BIT(6)

OBJECT_DECLARE_TYPE(ArtInChipUARTState, ArtInChipUARTClass, ARTINCHIP_UART)

struct ArtInChipUARTState {
    DW8250State parent_obj;
    MemoryRegion hsk_mmio;
    MemoryRegion halt_mmio;
    MemoryRegion rs485_mmio;
    Clock *clock;
    qemu_irq rx_request;
    qemu_irq tx_request;
    uint32_t boot_baudbase;
    uint8_t hsk;
    uint8_t halt;
    bool tx_request_pending;
    bool rs485_registers;
    uint8_t rs485_de;
    uint8_t rs485_ctl;
    uint8_t rs485_match;
    uint8_t rs485_idle;
    uint8_t tx_delay;
};

struct ArtInChipUARTClass {
    DeviceClass parent_class;
    DeviceRealize parent_realize;
};

static void artinchip_uart_update_dma(void *opaque)
{
    ArtInChipUARTState *s = opaque;
    SerialState *serial = &s->parent_obj.serial_mm.serial;
    bool fifo = serial->fcr & UART_FCR_FE;
    bool mode1 = fifo && (serial->fcr & UART_FCR_DMS);
    unsigned rx_level = fifo8_num_used(&serial->recv_fifo);
    unsigned tx_level = fifo8_num_used(&serial->xmit_fifo);
    bool rx_ready = serial->lsr & UART_LSR_DR;
    bool tx_ready = serial->lsr & UART_LSR_THRE;
    bool handshake = s->hsk == UART_HSK_REQUEST;
    bool data_register = !(serial->lcr & UART_LCR_DLAB);

    if (mode1) {
        rx_ready = rx_level >= serial->recv_fifo_itl ||
                   (rx_level && serial->timeout_ipending);
    } else if (fifo && (s->halt & UART_DMA_RX_PTE)) {
        rx_ready = rx_level >= serial->recv_fifo_itl;
    }

    if (fifo && (s->halt & UART_DMA_TX_PTE)) {
        tx_ready = tx_level <= serial_tx_threshold(serial);
    } else if (mode1) {
        tx_ready = !tx_level || (s->tx_request_pending &&
                                tx_level < UART_FIFO_DEPTH);
    }
    s->tx_request_pending = handshake && mode1 &&
                            !(s->halt & UART_DMA_TX_PTE) && tx_ready;
    qemu_set_irq(s->rx_request, handshake && data_register && rx_ready);
    qemu_set_irq(s->tx_request, handshake && data_register && tx_ready);
}

static uint64_t artinchip_uart_hsk_read(void *opaque, hwaddr offset,
                                       unsigned size)
{
    ArtInChipUARTState *s = opaque;

    return s->hsk;
}

static void artinchip_uart_hsk_write(void *opaque, hwaddr offset,
                                      uint64_t value, unsigned size)
{
    ArtInChipUARTState *s = opaque;

    s->hsk = value;
    artinchip_uart_update_dma(s);
}

static uint64_t artinchip_uart_halt_read(void *opaque, hwaddr offset,
                                        unsigned size)
{
    ArtInChipUARTState *s = opaque;

    return s->halt;
}

static void artinchip_uart_halt_write(void *opaque, hwaddr offset,
                                       uint64_t value, unsigned size)
{
    ArtInChipUARTState *s = opaque;

    s->halt = value & UART_HALT_MASK;
    serial_set_tx_halt(&s->parent_obj.serial_mm.serial, s->halt & UART_HALT_TX);
    artinchip_uart_update_dma(s);
}

static const MemoryRegionOps artinchip_uart_hsk_ops = {
    .read = artinchip_uart_hsk_read,
    .write = artinchip_uart_hsk_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
};

static const MemoryRegionOps artinchip_uart_halt_ops = {
    .read = artinchip_uart_halt_read,
    .write = artinchip_uart_halt_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
};

static uint64_t artinchip_uart_rs485_read(void *opaque, hwaddr offset,
                                        unsigned size)
{
    ArtInChipUARTState *s = opaque;
    SerialState *serial = &s->parent_obj.serial_mm.serial;

    switch (offset + UART_RS485_DE) {
    case UART_RS485_DE:
        return s->rs485_de;
    case UART_RS485_CTL:
        return s->rs485_ctl;
    case UART_RS485_MATCH:
        return s->rs485_match;
    case UART_RS485_IDLE: {
        bool busy = s->rs485_idle && !(serial->lsr & UART_LSR_TEMT);

        return s->rs485_idle | (busy ? UART_RS485_BUSY : 0);
    }
    case UART_TX_DELAY:
        return s->tx_delay;
    default:
        return 0;
    }
}

static void artinchip_uart_rs485_write(void *opaque, hwaddr offset,
                                       uint64_t value, unsigned size)
{
    ArtInChipUARTState *s = opaque;

    switch (offset + UART_RS485_DE) {
    case UART_RS485_DE:
        s->rs485_de = value;
        break;
    case UART_RS485_CTL:
        s->rs485_ctl = value & UART_RS485_CTL_MASK;
        break;
    case UART_RS485_MATCH:
        s->rs485_match = value;
        break;
    case UART_RS485_IDLE:
        s->rs485_idle = value & UART_RS485_IDLE_EN;
        break;
    case UART_TX_DELAY:
        s->tx_delay = value;
        break;
    }
}

static const MemoryRegionOps artinchip_uart_rs485_ops = {
    .read = artinchip_uart_rs485_read,
    .write = artinchip_uart_rs485_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

static void artinchip_uart_reset(Object *obj, ResetType type)
{
    ArtInChipUARTState *s = ARTINCHIP_UART(obj);

    s->hsk = UART_HSK_WAIT;
    s->halt = 0;
    s->tx_request_pending = false;
    s->rs485_de = 0xff;
    s->rs485_ctl = UART_RS485_SW_DE;
    s->rs485_match = 0;
    s->rs485_idle = 0;
    s->tx_delay = 0;
    qemu_irq_lower(s->rx_request);
    qemu_irq_lower(s->tx_request);
}

static void artinchip_uart_module_reset(void *opaque, int irq, int level)
{
    ArtInChipUARTState *s = opaque;

    if (level) {
        device_cold_reset(DEVICE(s));
        serial_reset_state(&s->parent_obj.serial_mm.serial);
    }
}

static void artinchip_uart_clock_update(void *opaque, ClockEvent event)
{
    ArtInChipUARTState *s = opaque;
    uint64_t baudbase = clock_get_hz(s->clock) / 16;

    serial_set_baudbase(&s->parent_obj.serial_mm.serial,
                        baudbase ?: s->boot_baudbase);
}

static int artinchip_uart_post_load(void *opaque, int version_id)
{
    ArtInChipUARTState *s = opaque;

    if (s->halt & ~UART_HALT_MASK) {
        return -EINVAL;
    }
    s->parent_obj.serial_mm.serial.tx_halted = s->halt & UART_HALT_TX;
    artinchip_uart_update_dma(s);
    return 0;
}

static bool artinchip_uart_rs485_needed(void *opaque)
{
    return ARTINCHIP_UART(opaque)->rs485_registers;
}

static const VMStateDescription artinchip_uart_rs485_vmstate = {
    .name = TYPE_ARTINCHIP_UART "/rs485",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = artinchip_uart_rs485_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(rs485_de, ArtInChipUARTState),
        VMSTATE_UINT8(rs485_ctl, ArtInChipUARTState),
        VMSTATE_UINT8(rs485_match, ArtInChipUARTState),
        VMSTATE_UINT8(rs485_idle, ArtInChipUARTState),
        VMSTATE_UINT8(tx_delay, ArtInChipUARTState),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription artinchip_uart_vmstate = {
    .name = TYPE_ARTINCHIP_UART,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = artinchip_uart_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(hsk, ArtInChipUARTState),
        VMSTATE_UINT8(halt, ArtInChipUARTState),
        VMSTATE_BOOL(tx_request_pending, ArtInChipUARTState),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &artinchip_uart_rs485_vmstate,
        NULL
    },
};

static void artinchip_uart_realize(DeviceState *dev, Error **errp)
{
    ERRP_GUARD();
    ArtInChipUARTClass *auc = ARTINCHIP_UART_GET_CLASS(dev);
    ArtInChipUARTState *s = ARTINCHIP_UART(dev);
    SerialState *serial = &s->parent_obj.serial_mm.serial;
    MemoryRegion *container = &s->parent_obj.container;

    serial->fifo_size = UART_FIFO_DEPTH;
    serial->programmable_thre = true;
    serial->update_fifo = artinchip_uart_update_dma;
    serial->update_fifo_opaque = s;
    s->boot_baudbase = serial->baudbase;
    auc->parent_realize(dev, errp);
    if (*errp) {
        return;
    }
    memory_region_init_io(&s->hsk_mmio, OBJECT(s), &artinchip_uart_hsk_ops, s,
                          "uart-handshake", 4);
    memory_region_init_io(&s->halt_mmio, OBJECT(s), &artinchip_uart_halt_ops, s,
                          "uart-halt", 4);
    memory_region_add_subregion_overlap(container, UART_HSK, &s->hsk_mmio, 1);
    memory_region_add_subregion_overlap(container, UART_HALT, &s->halt_mmio, 1);
    if (s->rs485_registers) {
        memory_region_init_io(&s->rs485_mmio, OBJECT(s),
                              &artinchip_uart_rs485_ops, s, "uart-rs485",
                              UART_TX_DELAY - UART_RS485_DE + 4);
        memory_region_add_subregion_overlap(container, UART_RS485_DE,
                                            &s->rs485_mmio, 1);
    }
    qdev_init_gpio_out_named(dev, &s->rx_request, "rx-request", 1);
    qdev_init_gpio_out_named(dev, &s->tx_request, "tx-request", 1);
    qdev_init_gpio_in_named(dev, artinchip_uart_module_reset, "reset", 1);
    artinchip_uart_clock_update(s, ClockUpdate);
}

static void artinchip_uart_init(Object *obj)
{
    ArtInChipUARTState *s = ARTINCHIP_UART(obj);

    s->clock = qdev_init_clock_in(DEVICE(s), "clock",
                                 artinchip_uart_clock_update, s, ClockUpdate);
}

static const Property artinchip_uart_properties[] = {
    DEFINE_PROP_BOOL("rs485-registers", ArtInChipUARTState,
                     rs485_registers, false),
};

static void artinchip_uart_class_init(ObjectClass *klass, const void *data)
{
    ArtInChipUARTClass *auc = ARTINCHIP_UART_CLASS(klass);
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    device_class_set_parent_realize(dc, artinchip_uart_realize,
                                    &auc->parent_realize);
    dc->vmsd = &artinchip_uart_vmstate;
    dc->user_creatable = false;
    rc->phases.hold = artinchip_uart_reset;
    device_class_set_props(dc, artinchip_uart_properties);
}

static const TypeInfo artinchip_uart_types[] = {
    {
        .name = TYPE_ARTINCHIP_UART,
        .parent = TYPE_DW8250,
        .instance_size = sizeof(ArtInChipUARTState),
        .instance_init = artinchip_uart_init,
        .class_size = sizeof(ArtInChipUARTClass),
        .class_init = artinchip_uart_class_init,
    },
};

DEFINE_TYPES(artinchip_uart_types)
