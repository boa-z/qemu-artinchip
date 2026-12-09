/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/fifo8.h"
#include "qemu/log.h"
#include "hw/core/clock.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/ssi/artinchip_xspi.h"
#include "migration/vmstate.h"
#include "qapi/error.h"
#include "system/address-spaces.h"

#define XSPI_CTL 0x00
#define XSPI_TCR 0x08
#define XSPI_STATUS 0x0c
#define XSPI_INT_ENABLE 0x20
#define XSPI_INT_STATUS 0x24
#define XSPI_FIFO_CONTROL 0x28
#define XSPI_FIFO_STATUS 0x2c
#define XSPI_START 0x30
#define XSPI_ADDR 0x34
#define XSPI_LUT_LOCK 0x54
#define XSPI_LUT_UPDATE 0x58
#define XSPI_LUT_LOCKED 1
#define XSPI_LUT_UNLOCKED 2
#define XSPI_LUT 0x100
#define XSPI_VERSION 0xffc
#define XSPI_EN BIT(0)
#define XSPI_XIP BIT(2)
#define XSPI_MODE_MASK (3 << 4)
#define XSPI_MODE_OPI (2 << 4)
#define XSPI_PARALLEL BIT(6)
#define XSPI_WIDE BIT(16)
#define XSPI_CS_SEL BIT(4)
#define XSPI_RX_RESET BIT(15)
#define XSPI_TX_RESET BIT(31)
#define XSPI_RX_DRQ BIT(8)
#define XSPI_TX_DRQ BIT(24)
#define XSPI_FIFO_MASK 0x017f017f
#define XSPI_CS0_DONE BIT(12)
#define XSPI_CS1_DONE BIT(13)
#define XSPI_TX_UNDERFLOW BIT(11)
#define XSPI_TX_OVERFLOW BIT(10)
#define XSPI_RX_UNDERFLOW BIT(9)
#define XSPI_RX_OVERFLOW BIT(8)
#define XSPI_LUT_ADDR_ERROR BIT(16)
#define XSPI_LUT_ERROR BIT(17)
#define XSPI_OPI_ERROR BIT(22)
#define LUT_WORDS 32
#define FIFO_BYTES 64
#define PSRAM_MODE_REGS 16

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipXSPIState, ARTINCHIP_XSPI)

struct ArtInChipXSPIState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    MemoryRegion *psram;
    uint64_t interleaved_psram_base;
    Clock *clock;
    Clock *bus_clock;
    qemu_irq irq;
    qemu_irq rx_request;
    qemu_irq tx_request;
    Fifo8 tx;
    Fifo8 rx;
    uint32_t regs[0x90 / 4];
    uint32_t lut[LUT_WORDS];
    uint32_t active_lut[LUT_WORDS];
    uint8_t mode[PSRAM_MODE_REGS][2];
    uint8_t mode_cs1[PSRAM_MODE_REGS][2];
    uint32_t device_id;
    bool lut_locked;
    bool psram_always_mapped;
};

static bool xspi_bus_enabled(ArtInChipXSPIState *s)
{
    return !clock_has_source(s->bus_clock) || clock_is_enabled(s->bus_clock);
}

static void xspi_update_irq(ArtInChipXSPIState *s)
{
    qemu_set_irq(s->irq, xspi_bus_enabled(s) &&
                 (s->regs[XSPI_INT_STATUS / 4] & s->regs[XSPI_INT_ENABLE / 4]));
}

static void xspi_update_requests(ArtInChipXSPIState *s)
{
    uint32_t control = s->regs[XSPI_FIFO_CONTROL / 4];
    bool enabled = (s->regs[XSPI_CTL / 4] & XSPI_EN) && xspi_bus_enabled(s) &&
                   clock_is_enabled(s->clock);

    qemu_set_irq(s->rx_request, enabled && (control & XSPI_RX_DRQ) &&
                 fifo8_num_used(&s->rx) > extract32(control, 0, 7));
    qemu_set_irq(s->tx_request, enabled && (control & XSPI_TX_DRQ) &&
                 !fifo8_is_full(&s->tx) &&
                 fifo8_num_used(&s->tx) < extract32(control, 16, 7));
}

static void xspi_update_window(ArtInChipXSPIState *s)
{
    unsigned wr = extract32(s->active_lut[1], 10, 6);
    unsigned rd = extract32(s->active_lut[17], 10, 6);
    bool enabled = (s->regs[XSPI_CTL / 4] & (XSPI_EN | XSPI_XIP)) ==
                   (XSPI_EN | XSPI_XIP);

    memory_region_set_enabled(s->psram, s->psram_always_mapped ||
                              (enabled && clock_is_enabled(s->clock) &&
                               xspi_bus_enabled(s) &&
                               (wr == 0x04 || wr == 0x14) &&
                               (rd == 0x05 || rd == 0x15)));
}

static void xspi_clock_changed(void *opaque, ClockEvent event)
{
    ArtInChipXSPIState *s = opaque;

    xspi_update_window(s);
    xspi_update_irq(s);
    xspi_update_requests(s);
}

static uint32_t xspi_transfer_data(ArtInChipXSPIState *s, bool write,
                                   unsigned length, unsigned address_bits)
{
    uint32_t control = s->regs[XSPI_CTL / 4];
    bool parallel = control & XSPI_PARALLEL;
    bool cs1 = s->regs[XSPI_TCR / 4] & XSPI_CS_SEL;
    unsigned stride = parallel ? 1 : 2;
    uint64_t address = s->regs[XSPI_ADDR / 4];
    uint8_t data[FIFO_BYTES];
    MemTxAttrs attrs = { .memory = true };

    if ((control & XSPI_MODE_MASK) != XSPI_MODE_OPI ||
        (control & XSPI_WIDE) || !length) {
        return XSPI_OPI_ERROR;
    }
    if (address_bits == 24) {
        address &= 0xffffff;
    } else if (address_bits != 32) {
        return XSPI_LUT_ADDR_ERROR;
    }
    address = address * 2 + (!parallel && cs1);
    if (address + (length - 1) * stride >= memory_region_size(s->psram)) {
        return XSPI_OPI_ERROR;
    }
    if (write) {
        if (length > fifo8_num_used(&s->tx)) {
            return XSPI_TX_UNDERFLOW;
        }
        fifo8_peek_buf(&s->tx, data, length);
    } else if (length > fifo8_num_free(&s->rx)) {
        return XSPI_RX_OVERFLOW;
    }

    address += s->interleaved_psram_base;
    if (parallel) {
        if (address_space_rw(&address_space_memory, address, attrs, data,
                             length, write) != MEMTX_OK) {
            return XSPI_OPI_ERROR;
        }
    } else {
        for (unsigned index = 0; index < length; index++) {
            if (address_space_rw(&address_space_memory,
                                 address + index * stride, attrs,
                                 &data[index], 1, write) != MEMTX_OK) {
                return XSPI_OPI_ERROR;
            }
        }
    }
    if (write) {
        fifo8_drop(&s->tx, length);
    } else {
        fifo8_push_all(&s->rx, data, length);
    }
    if (parallel) {
        return XSPI_CS0_DONE | XSPI_CS1_DONE;
    }
    return cs1 ? XSPI_CS1_DONE : XSPI_CS0_DONE;
}

static void xspi_transfer(ArtInChipXSPIState *s, unsigned sequence)
{
    bool cs1 = s->interleaved_psram_base != UINT64_MAX &&
               !(s->regs[XSPI_CTL / 4] & XSPI_PARALLEL) &&
               (s->regs[XSPI_TCR / 4] & XSPI_CS_SEL);
    uint8_t (*mode)[2] = cs1 ? s->mode_cs1 : s->mode;
    unsigned address = s->regs[XSPI_ADDR / 4];
    unsigned command = UINT_MAX;
    unsigned address_bits = 0;
    unsigned receive = 0;
    unsigned send = 0;
    uint32_t *status = &s->regs[XSPI_INT_STATUS / 4];

    if (!(s->regs[XSPI_CTL / 4] & XSPI_EN) || !clock_is_enabled(s->clock)) {
        return;
    }
    for (unsigned slot = sequence * 8; slot < sequence * 8 + 8; slot++) {
        uint32_t word = s->lut[slot / 2] >> ((1 - (slot & 1)) * 16);
        unsigned operand = extract32(word, 0, 8);
        unsigned opcode = extract32(word, 10, 6);

        if (opcode == 0) {
            break;
        }
        switch (opcode) {
        case 0x01:
        case 0x11:
            command = operand;
            break;
        case 0x04:
        case 0x14:
            send = operand + 1;
            break;
        case 0x05:
        case 0x15:
            receive = operand + 1;
            break;
        case 0x03:
        case 0x13:
            address_bits = operand;
            break;
        case 0x02:
        case 0x10:
        case 0x12:
            break;
        case 0x20:
        case 0x30:
            qemu_log_mask(LOG_UNIMP, "artinchip-xspi: LUT jump 0x%02x\n",
                          opcode);
            return;
        default:
            *status |= XSPI_LUT_ERROR;
            xspi_update_irq(s);
            return;
        }
    }

    if (s->interleaved_psram_base != UINT64_MAX &&
        (command == 0x00 || command == 0x80)) {
        *status |= xspi_transfer_data(s, command == 0x80,
                                      command == 0x80 ? send : receive,
                                      address_bits);
        xspi_update_irq(s);
        return;
    }

    switch (command) {
    case 0xff:
        memset(mode, 0, sizeof(s->mode));
        fifo8_reset(&s->tx);
        break;
    case 0xc0:
        if (send > fifo8_num_used(&s->tx)) {
            *status |= XSPI_TX_UNDERFLOW;
            xspi_update_irq(s);
            return;
        }
        for (unsigned index = 0; index < send && !fifo8_is_empty(&s->tx);
             index++) {
            uint8_t value = fifo8_pop(&s->tx);

            if (address < PSRAM_MODE_REGS && index < 2) {
                mode[address][index] = value;
            }
        }
        break;
    case 0x40:
        if (receive > fifo8_num_free(&s->rx)) {
            *status |= XSPI_RX_OVERFLOW;
            xspi_update_irq(s);
            return;
        }
        for (unsigned index = 0; index < receive && !fifo8_is_full(&s->rx);
             index++) {
            uint8_t value = 0xff;

            if (address == 1 && index < 4) {
                value = s->device_id >> (index * 8);
            } else if (address < PSRAM_MODE_REGS && index < 2) {
                value = mode[address][index];
            }
            fifo8_push(&s->rx, value);
        }
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "artinchip-xspi: PSRAM command 0x%02x\n",
                      command);
        *status |= XSPI_OPI_ERROR;
        xspi_update_irq(s);
        return;
    }
    *status |= cs1 ? XSPI_CS1_DONE : XSPI_CS0_DONE;
    xspi_update_irq(s);
}

static uint64_t xspi_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipXSPIState *s = opaque;
    uint32_t value = 0;

    if (!xspi_bus_enabled(s)) {
        return 0;
    }
    switch (offset) {
    case XSPI_STATUS:
        return 0;
    case XSPI_FIFO_STATUS:
        return fifo8_num_used(&s->rx) | (fifo8_num_used(&s->tx) << 16);
    case XSPI_LUT_LOCK:
        return s->lut_locked ? XSPI_LUT_LOCKED : XSPI_LUT_UNLOCKED;
    case XSPI_LUT ... XSPI_LUT + (LUT_WORDS - 1) * 4:
        return s->lut[(offset - XSPI_LUT) / 4];
    case ARTINCHIP_XSPI_RX:
        if (size > fifo8_num_used(&s->rx)) {
            s->regs[XSPI_INT_STATUS / 4] |= XSPI_RX_UNDERFLOW;
            xspi_update_irq(s);
        }
        for (unsigned byte = 0; byte < size && !fifo8_is_empty(&s->rx);
             byte++) {
            value |= (uint32_t)fifo8_pop(&s->rx) << (byte * 8);
        }
        xspi_update_requests(s);
        return value;
    case XSPI_VERSION:
        return 0x101;
    default:
        return offset < sizeof(s->regs) ? s->regs[offset / 4] : 0;
    }
}

static void xspi_write(void *opaque, hwaddr offset, uint64_t value,
                       unsigned size)
{
    ArtInChipXSPIState *s = opaque;

    if (!xspi_bus_enabled(s)) {
        return;
    }
    switch (offset) {
    case XSPI_CTL:
        s->regs[offset / 4] = value;
        xspi_update_window(s);
        xspi_update_requests(s);
        break;
    case XSPI_INT_ENABLE:
        s->regs[offset / 4] = value;
        xspi_update_irq(s);
        break;
    case XSPI_INT_STATUS:
        s->regs[offset / 4] &= ~value;
        xspi_update_irq(s);
        break;
    case XSPI_FIFO_CONTROL:
        if (value & XSPI_TX_RESET) {
            fifo8_reset(&s->tx);
        }
        if (value & XSPI_RX_RESET) {
            fifo8_reset(&s->rx);
        }
        s->regs[offset / 4] = value & XSPI_FIFO_MASK;
        xspi_update_requests(s);
        break;
    case XSPI_START:
        if (value < 8) {
            xspi_transfer(s, value);
            xspi_update_requests(s);
        }
        break;
    case XSPI_LUT_LOCK:
        value &= 3;
        if (value == XSPI_LUT_LOCKED || value == XSPI_LUT_UNLOCKED) {
            s->lut_locked = value == XSPI_LUT_LOCKED;
        }
        break;
    case XSPI_LUT_UPDATE:
        if (value & 1) {
            memcpy(s->active_lut, s->lut, sizeof(s->lut));
            xspi_update_window(s);
        }
        break;
    case XSPI_LUT ... XSPI_LUT + (LUT_WORDS - 1) * 4:
        if (!s->lut_locked) {
            s->lut[(offset - XSPI_LUT) / 4] = value;
        }
        break;
    case ARTINCHIP_XSPI_TX:
        if (size > fifo8_num_free(&s->tx)) {
            s->regs[XSPI_INT_STATUS / 4] |= XSPI_TX_OVERFLOW;
            xspi_update_irq(s);
        }
        for (unsigned byte = 0; byte < size && !fifo8_is_full(&s->tx);
             byte++, value >>= 8) {
            fifo8_push(&s->tx, value);
        }
        xspi_update_requests(s);
        break;
    case XSPI_STATUS:
    case XSPI_FIFO_STATUS:
    case ARTINCHIP_XSPI_RX:
    case XSPI_VERSION:
        break;
    default:
        if (offset < sizeof(s->regs)) {
            s->regs[offset / 4] = value;
        }
        break;
    }
}

static const MemoryRegionOps xspi_ops = {
    .read = xspi_read,
    .write = xspi_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

static void xspi_reset(Object *obj, ResetType type)
{
    ArtInChipXSPIState *s = ARTINCHIP_XSPI(obj);

    memset(s->regs, 0, sizeof(s->regs));
    s->regs[XSPI_FIFO_CONTROL / 4] = 0x00400001;
    memset(s->lut, 0, sizeof(s->lut));
    memset(s->active_lut, 0, sizeof(s->active_lut));
    memset(s->mode, 0, sizeof(s->mode));
    memset(s->mode_cs1, 0, sizeof(s->mode_cs1));
    s->lut_locked = false;
    fifo8_reset(&s->tx);
    fifo8_reset(&s->rx);
    xspi_update_window(s);
    xspi_update_irq(s);
    xspi_update_requests(s);
}

static void xspi_reset_input(void *opaque, int line, int level)
{
    if (level) {
        device_cold_reset(opaque);
    }
}

static void xspi_init(Object *obj)
{
    ArtInChipXSPIState *s = ARTINCHIP_XSPI(obj);

    fifo8_create(&s->rx, FIFO_BYTES);
    fifo8_create(&s->tx, FIFO_BYTES);
    s->clock = qdev_init_clock_in(DEVICE(s), "clock", xspi_clock_changed,
                                 s, ClockUpdate);
    s->bus_clock = qdev_init_clock_in(DEVICE(s), "bus-clock",
                                     xspi_clock_changed, s, ClockUpdate);
    qdev_init_gpio_in_named(DEVICE(s), xspi_reset_input, "reset", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->rx_request, "rx-request", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->tx_request, "tx-request", 1);
    memory_region_init_io(&s->mmio, obj, &xspi_ops, s, TYPE_ARTINCHIP_XSPI,
                          0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
}

static void xspi_finalize(Object *obj)
{
    ArtInChipXSPIState *s = ARTINCHIP_XSPI(obj);

    fifo8_destroy(&s->rx);
    fifo8_destroy(&s->tx);
}

static void xspi_realize(DeviceState *dev, Error **errp)
{
    ArtInChipXSPIState *s = ARTINCHIP_XSPI(dev);

    if (!s->psram || !clock_has_source(s->clock)) {
        error_setg(errp, "ArtInChip XSPI requires PSRAM and a clock");
    }
}

static int xspi_post_load(void *opaque, int version)
{
    xspi_clock_changed(opaque, ClockUpdate);
    return 0;
}

static bool xspi_cs1_needed(void *opaque)
{
    ArtInChipXSPIState *s = opaque;

    return s->interleaved_psram_base != UINT64_MAX;
}

static const VMStateDescription vmstate_xspi_cs1 = {
    .name = TYPE_ARTINCHIP_XSPI "/cs1",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = xspi_cs1_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8_2DARRAY(mode_cs1, ArtInChipXSPIState, PSRAM_MODE_REGS, 2),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_xspi = {
    .name = TYPE_ARTINCHIP_XSPI,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = xspi_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, ArtInChipXSPIState, 0x90 / 4),
        VMSTATE_UINT32_ARRAY(lut, ArtInChipXSPIState, LUT_WORDS),
        VMSTATE_UINT32_ARRAY(active_lut, ArtInChipXSPIState, LUT_WORDS),
        VMSTATE_UINT8_2DARRAY(mode, ArtInChipXSPIState, PSRAM_MODE_REGS, 2),
        VMSTATE_BOOL(lut_locked, ArtInChipXSPIState),
        VMSTATE_FIFO8(rx, ArtInChipXSPIState),
        VMSTATE_FIFO8(tx, ArtInChipXSPIState),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_xspi_cs1,
        NULL
    },
};

static const Property xspi_properties[] = {
    DEFINE_PROP_LINK("psram", ArtInChipXSPIState, psram, TYPE_MEMORY_REGION,
                     MemoryRegion *),
    DEFINE_PROP_UINT32("device-id", ArtInChipXSPIState, device_id, 0),
    DEFINE_PROP_BOOL("psram-always-mapped", ArtInChipXSPIState,
                     psram_always_mapped, false),
    DEFINE_PROP_UINT64("interleaved-psram-base", ArtInChipXSPIState,
                       interleaved_psram_base, UINT64_MAX),
};

static void xspi_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = xspi_realize;
    dc->vmsd = &vmstate_xspi;
    dc->user_creatable = false;
    device_class_set_props(dc, xspi_properties);
    RESETTABLE_CLASS(klass)->phases.hold = xspi_reset;
}

static const TypeInfo xspi_types[] = {{
    .name = TYPE_ARTINCHIP_XSPI,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ArtInChipXSPIState),
    .instance_init = xspi_init,
    .instance_finalize = xspi_finalize,
    .class_init = xspi_class_init,
} };

DEFINE_TYPES(xspi_types)
