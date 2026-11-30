/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/fifo8.h"
#include "qemu/log.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/i2c/artinchip_i2c.h"
#include "hw/i2c/i2c.h"
#include "migration/vmstate.h"

#define I2C_REG(addr) ((addr) / 4)
#define I2C_CTL        I2C_REG(0x00)
#define I2C_TAR        I2C_REG(0x04)
#define I2C_SAR        I2C_REG(0x08)
#define I2C_GENERAL    I2C_REG(0x0c)
#define I2C_DATA       I2C_REG(0x10)
#define I2C_SS_HI      I2C_REG(0x20)
#define I2C_SS_LO      I2C_REG(0x24)
#define I2C_FS_HI      I2C_REG(0x28)
#define I2C_FS_LO      I2C_REG(0x2c)
#define I2C_HOLD       I2C_REG(0x30)
#define I2C_SETUP      I2C_REG(0x34)
#define I2C_IRQ_MASK   I2C_REG(0x38)
#define I2C_IRQ_CLEAR  I2C_REG(0x3c)
#define I2C_IRQ_RAW    I2C_REG(0x40)
#define I2C_ENABLE     I2C_REG(0x48)
#define I2C_ENABLED    I2C_REG(0x4c)
#define I2C_STATUS     I2C_REG(0x50)
#define I2C_ABORT      I2C_REG(0x54)
#define I2C_DMA_CTL    I2C_REG(0x84)
#define I2C_DMA_TX_TL  I2C_REG(0x88)
#define I2C_DMA_RX_TL  I2C_REG(0x8c)
#define I2C_RX_THRESH  I2C_REG(0x90)
#define I2C_TX_THRESH  I2C_REG(0x94)
#define I2C_TX_LEVEL   I2C_REG(0x98)
#define I2C_RX_LEVEL   I2C_REG(0x9c)
#define I2C_SCL_STUCK  I2C_REG(0xa0)
#define I2C_SDA_STUCK  I2C_REG(0xa4)
#define I2C_SPIKELEN   I2C_REG(0xb0)
#define I2C_VERSION    I2C_REG(0xfc)
#define I2C_REGS       I2C_REG(0x100)
#define I2C_SIZE       0x1000
#define I2C_FIFO_DEPTH 8

#define CTL_MASTER       BIT(0)
#define CTL_10BIT        BIT(2)
#define CTL_RESTART      BIT(6)
#define DATA_READ        BIT(8)
#define DATA_STOP        BIT(9)
#define DATA_RESTART     BIT(10)
#define ENABLE_ON        BIT(0)
#define ENABLE_ABORT     BIT(1)
#define ENABLE_TX_BLOCK  BIT(2)
#define DMA_TX_ENABLE    BIT(0)
#define DMA_RX_ENABLE    BIT(1)
#define IRQ_RX_UNDER     BIT(0)
#define IRQ_RX_OVER      BIT(1)
#define IRQ_RX_FULL      BIT(2)
#define IRQ_TX_EMPTY     BIT(4)
#define IRQ_ABORT        BIT(6)
#define IRQ_ACTIVITY     BIT(8)
#define IRQ_STOP         BIT(9)
#define IRQ_START        BIT(10)
#define IRQ_MASTER_HOLD  BIT(13)
#define STATUS_ACTIVITY  BIT(0)
#define STATUS_TX_SPACE  BIT(1)
#define STATUS_TX_EMPTY  BIT(2)
#define STATUS_RX_DATA   BIT(3)
#define STATUS_RX_FULL   BIT(4)
#define STATUS_MASTER    BIT(5)
#define ABORT_ADDRESS    BIT(0)
#define ABORT_DATA       BIT(3)
#define ABORT_DISABLED   BIT(11)
#define ABORT_USER       BIT(16)

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipI2CState, ARTINCHIP_I2C)

struct ArtInChipI2CState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    I2CBus *bus;
    Clock *clock;
    qemu_irq irq;
    qemu_irq dma_tx;
    qemu_irq dma_rx;
    char *bus_name;
    Fifo8 rx;
    uint32_t regs[I2C_REGS];
    bool v20;
    bool reading;
};

static uint32_t artinchip_i2c_raw_irqs(ArtInChipI2CState *s)
{
    uint32_t irqs = s->regs[I2C_IRQ_RAW];

    if (s->regs[I2C_ENABLE] & ENABLE_ON) {
        irqs |= IRQ_TX_EMPTY;
        if (fifo8_num_used(&s->rx) > s->regs[I2C_RX_THRESH]) {
            irqs |= IRQ_RX_FULL;
        }
    }
    return irqs;
}

static bool artinchip_i2c_clock_enabled(ArtInChipI2CState *s)
{
    return !clock_has_source(s->clock) || clock_is_enabled(s->clock);
}

static void artinchip_i2c_update_irq(ArtInChipI2CState *s)
{
    uint32_t pending = artinchip_i2c_raw_irqs(s) & s->regs[I2C_IRQ_MASK];
    bool clock_enabled = artinchip_i2c_clock_enabled(s);
    bool dma_enabled = s->v20 && clock_enabled &&
                       (s->regs[I2C_ENABLE] & ENABLE_ON) &&
                       !(s->regs[I2C_IRQ_RAW] & IRQ_ABORT);

    qemu_set_irq(s->irq, clock_enabled && pending != 0);
    qemu_set_irq(s->dma_tx, dma_enabled &&
                 (s->regs[I2C_DMA_CTL] & DMA_TX_ENABLE) &&
                 !(s->regs[I2C_ENABLE] & ENABLE_TX_BLOCK) &&
                 !fifo8_is_full(&s->rx));
    qemu_set_irq(s->dma_rx, dma_enabled &&
                 (s->regs[I2C_DMA_CTL] & DMA_RX_ENABLE) &&
                 fifo8_num_used(&s->rx) > s->regs[I2C_DMA_RX_TL]);
}

static void artinchip_i2c_clock_update(void *opaque, ClockEvent event)
{
    artinchip_i2c_update_irq(opaque);
}

static void artinchip_i2c_reset_in(void *opaque, int index, int level)
{
    if (level) {
        device_cold_reset(DEVICE(opaque));
    }
}

static void artinchip_i2c_abort(ArtInChipI2CState *s, uint32_t reason)
{
    i2c_end_transfer(s->bus);
    s->regs[I2C_ABORT] |= reason;
    s->regs[I2C_IRQ_RAW] |= IRQ_ABORT;
}

static void artinchip_i2c_transfer(ArtInChipI2CState *s, uint32_t command)
{
    bool read = command & DATA_READ;
    bool busy = i2c_bus_busy(s->bus);
    uint32_t target = s->regs[I2C_TAR];

    if (!(s->regs[I2C_ENABLE] & ENABLE_ON) ||
        (s->regs[I2C_ENABLE] & ENABLE_TX_BLOCK)) {
        return;
    }
    if (!(s->regs[I2C_CTL] & CTL_MASTER)) {
        artinchip_i2c_abort(s, ABORT_DISABLED);
        return;
    }
    if ((s->regs[I2C_CTL] & CTL_10BIT) || !target || target > 0x7f) {
        artinchip_i2c_abort(s, ABORT_ADDRESS);
        return;
    }
    if (!busy || read != s->reading || (command & DATA_RESTART)) {
        if (busy && !(s->regs[I2C_CTL] & CTL_RESTART)) {
            i2c_end_transfer(s->bus);
            s->regs[I2C_IRQ_RAW] |= IRQ_STOP;
        }
        if (i2c_start_transfer(s->bus, target, read)) {
            artinchip_i2c_abort(s, ABORT_ADDRESS);
            return;
        }
        s->reading = read;
        s->regs[I2C_IRQ_RAW] |= IRQ_START | IRQ_ACTIVITY;
    }
    if (read) {
        uint8_t byte = i2c_recv(s->bus);

        if (fifo8_is_full(&s->rx)) {
            s->regs[I2C_IRQ_RAW] |= IRQ_RX_OVER;
        } else {
            fifo8_push(&s->rx, byte);
        }
    } else if (i2c_send(s->bus, command)) {
        artinchip_i2c_abort(s, ABORT_DATA);
        return;
    }
    if (command & DATA_STOP) {
        if (read) {
            i2c_nack(s->bus);
        }
        i2c_end_transfer(s->bus);
        s->regs[I2C_IRQ_RAW] |= IRQ_STOP;
    } else {
        s->regs[I2C_IRQ_RAW] |= IRQ_MASTER_HOLD;
    }
}

static uint64_t artinchip_i2c_read(void *opaque, hwaddr addr, unsigned size)
{
    ArtInChipI2CState *s = opaque;
    unsigned int reg = I2C_REG(addr);
    uint32_t status;

    if (!artinchip_i2c_clock_enabled(s)) {
        return 0;
    }
    switch (reg) {
    case I2C_DATA:
        if (fifo8_is_empty(&s->rx)) {
            s->regs[I2C_IRQ_RAW] |= IRQ_RX_UNDER;
            artinchip_i2c_update_irq(s);
            return 0;
        }
        status = fifo8_pop(&s->rx);
        artinchip_i2c_update_irq(s);
        return status;
    case I2C_IRQ_RAW:
        return artinchip_i2c_raw_irqs(s);
    case I2C_IRQ_CLEAR:
        status = artinchip_i2c_raw_irqs(s);
        return s->v20 ? status & s->regs[I2C_IRQ_MASK] : status;
    case I2C_ENABLED:
        return s->regs[I2C_ENABLE] & ENABLE_ON;
    case I2C_STATUS:
        status = STATUS_TX_SPACE | STATUS_TX_EMPTY;
        if (i2c_bus_busy(s->bus)) {
            status |= STATUS_ACTIVITY | STATUS_MASTER;
        }
        if (!fifo8_is_empty(&s->rx)) {
            status |= STATUS_RX_DATA;
        }
        if (fifo8_is_full(&s->rx)) {
            status |= STATUS_RX_FULL;
        }
        return status;
    case I2C_RX_LEVEL:
        return fifo8_num_used(&s->rx);
    case I2C_TX_LEVEL:
        return 0;
    case I2C_VERSION:
        return s->v20 ? 0x200 : 0x100;
    default:
        return reg < I2C_REGS ? s->regs[reg] : 0;
    }
}

static void artinchip_i2c_write(void *opaque, hwaddr addr, uint64_t value,
                                unsigned size)
{
    ArtInChipI2CState *s = opaque;
    unsigned int reg = I2C_REG(addr);

    if (!artinchip_i2c_clock_enabled(s)) {
        return;
    }
    switch (reg) {
    case I2C_CTL:
    case I2C_TAR:
    case I2C_SAR:
    case I2C_GENERAL:
    case I2C_SS_HI ... I2C_SETUP:
    case I2C_SCL_STUCK:
    case I2C_SDA_STUCK:
    case I2C_SPIKELEN:
        if (!(s->regs[I2C_ENABLE] & ENABLE_ON)) {
            s->regs[reg] = value;
        }
        break;
    case I2C_DATA:
        artinchip_i2c_transfer(s, value);
        break;
    case I2C_IRQ_MASK:
        s->regs[reg] = value & 0x7fff;
        break;
    case I2C_IRQ_CLEAR:
        s->regs[I2C_IRQ_RAW] &= ~value;
        if (value & IRQ_ABORT) {
            s->regs[I2C_ABORT] = 0;
        }
        break;
    case I2C_ENABLE:
        s->regs[reg] = value & (ENABLE_ON | ENABLE_TX_BLOCK);
        if (!(value & ENABLE_ON)) {
            i2c_end_transfer(s->bus);
            fifo8_reset(&s->rx);
            s->regs[I2C_IRQ_RAW] = 0;
            s->regs[I2C_ABORT] = 0;
        } else if (value & ENABLE_ABORT) {
            artinchip_i2c_abort(s, ABORT_USER);
        }
        break;
    case I2C_RX_THRESH:
    case I2C_TX_THRESH:
        s->regs[reg] = MIN(value & 0xff, I2C_FIFO_DEPTH - 1);
        break;
    case I2C_DMA_CTL:
        if (s->v20) {
            s->regs[reg] = value & (DMA_TX_ENABLE | DMA_RX_ENABLE);
        }
        break;
    case I2C_DMA_TX_TL:
    case I2C_DMA_RX_TL:
        if (s->v20) {
            s->regs[reg] = MIN(value & 0xff, I2C_FIFO_DEPTH - 1);
        }
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                      __func__, addr);
        return;
    }
    artinchip_i2c_update_irq(s);
}

static bool artinchip_i2c_accepts(void *opaque, hwaddr addr, unsigned size,
                                 bool write, MemTxAttrs attrs)
{
    ArtInChipI2CState *s = opaque;

    return size == 4 || (addr == I2C_DATA * 4 &&
                         ((!write && size == 1) || (s->v20 && size == 2)));
}

static const MemoryRegionOps artinchip_i2c_ops = {
    .read = artinchip_i2c_read,
    .write = artinchip_i2c_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .valid.accepts = artinchip_i2c_accepts,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

static void artinchip_i2c_init(Object *obj)
{
    ArtInChipI2CState *s = ARTINCHIP_I2C(obj);

    fifo8_create(&s->rx, I2C_FIFO_DEPTH);
    s->clock = qdev_init_clock_in(DEVICE(s), "clock", artinchip_i2c_clock_update,
                                 s, ClockUpdate);
    qdev_init_gpio_in_named(DEVICE(s), artinchip_i2c_reset_in, "reset", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->dma_tx, "dma-tx", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->dma_rx, "dma-rx", 1);
    memory_region_init_io(&s->iomem, obj, &artinchip_i2c_ops, s,
                          TYPE_ARTINCHIP_I2C, I2C_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
}

static void artinchip_i2c_finalize(Object *obj)
{
    ArtInChipI2CState *s = ARTINCHIP_I2C(obj);

    fifo8_destroy(&s->rx);
}

static void artinchip_i2c_realize(DeviceState *dev, Error **errp)
{
    ArtInChipI2CState *s = ARTINCHIP_I2C(dev);

    s->bus = i2c_init_bus(dev, s->bus_name);
}

static void artinchip_i2c_reset(Object *obj, ResetType type)
{
    ArtInChipI2CState *s = ARTINCHIP_I2C(obj);

    i2c_end_transfer(s->bus);
    fifo8_reset(&s->rx);
    memset(s->regs, 0, sizeof(s->regs));
    s->regs[I2C_CTL] = 0x6f;
    s->regs[I2C_TAR] = 0x5a;
    s->regs[I2C_SAR] = 0x5a;
    s->regs[I2C_GENERAL] = 1;
    s->regs[I2C_SS_HI] = 0x60;
    s->regs[I2C_SS_LO] = 0x70;
    s->regs[I2C_FS_HI] = 0x0f;
    s->regs[I2C_FS_LO] = 0x1f;
    s->regs[I2C_HOLD] = 1;
    s->regs[I2C_SETUP] = 2;
    s->regs[I2C_IRQ_MASK] = 0x48f5;
    s->regs[I2C_SCL_STUCK] = UINT32_MAX;
    s->regs[I2C_SDA_STUCK] = UINT32_MAX;
    s->regs[I2C_SPIKELEN] = 2;
    s->reading = false;
    artinchip_i2c_update_irq(s);
}

static int artinchip_i2c_post_load(void *opaque, int version_id)
{
    artinchip_i2c_update_irq(opaque);
    return 0;
}

static const VMStateDescription vmstate_artinchip_i2c = {
    .name = TYPE_ARTINCHIP_I2C,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = artinchip_i2c_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, ArtInChipI2CState, I2C_REGS),
        VMSTATE_FIFO8(rx, ArtInChipI2CState),
        VMSTATE_BOOL(reading, ArtInChipI2CState),
        VMSTATE_END_OF_LIST()
    },
};

static const Property artinchip_i2c_properties[] = {
    DEFINE_PROP_BOOL("v20", ArtInChipI2CState, v20, false),
    DEFINE_PROP_STRING("bus-name", ArtInChipI2CState, bus_name),
};

static void artinchip_i2c_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = artinchip_i2c_realize;
    dc->vmsd = &vmstate_artinchip_i2c;
    dc->user_creatable = false;
    rc->phases.hold = artinchip_i2c_reset;
    device_class_set_props(dc, artinchip_i2c_properties);
}

static const TypeInfo artinchip_i2c_types[] = {
    {
        .name = TYPE_ARTINCHIP_I2C,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipI2CState),
        .instance_init = artinchip_i2c_init,
        .instance_finalize = artinchip_i2c_finalize,
        .class_init = artinchip_i2c_class_init,
    },
};

DEFINE_TYPES(artinchip_i2c_types)
