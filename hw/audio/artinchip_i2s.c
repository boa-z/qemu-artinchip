/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "hw/audio/artinchip_i2s.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/sysbus.h"
#include "migration/vmstate.h"
#include "qemu/bitops.h"
#include "qemu/fifo32.h"
#include "qemu/timer.h"

#define I2S_CTL         0x00
#define I2S_FMT0        0x04
#define I2S_FMT1        0x08
#define I2S_INT_STATUS  0x0c
#define I2S_FIFO_CTL    0x14
#define I2S_FIFO_STATUS 0x18
#define I2S_INT_ENABLE  0x1c
#define I2S_CLK_DIV     0x24
#define I2S_TX_COUNT    0x28
#define I2S_RX_COUNT    0x2c
#define I2S_CH_CFG      0x30
#define I2S_TX_SELECT   0x34
#define I2S_TX_MAP0     0x44
#define I2S_TX_MAP1     0x48
#define I2S_RX_SELECT   0x64
#define I2S_RX_MAP0     0x68
#define I2S_RX_MAP1     0x6c
#define I2S_VERSION     0x74
#define I2S_REG_COUNT   (I2S_RX_MAP1 / 4 + 1)

#define I2S_ENABLE      BIT(0)
#define I2S_RX_ENABLE   BIT(1)
#define I2S_TX_ENABLE   BIT(2)
#define I2S_LOOPBACK    BIT(3)
#define I2S_MUTE        BIT(6)
#define I2S_DOUT_ENABLE BIT(8)
#define I2S_CLK_MASTER  (BIT(18) | BIT(17))
#define I2S_RX_READY    BIT(0)
#define I2S_RX_OVERRUN  BIT(1)
#define I2S_RX_UNDERRUN BIT(2)
#define I2S_RX_DRQ      BIT(3)
#define I2S_TX_EMPTY    BIT(4)
#define I2S_TX_OVERRUN  BIT(5)
#define I2S_TX_UNDERRUN BIT(6)
#define I2S_TX_DRQ      BIT(7)
#define I2S_IRQ_MASK    0x77
#define I2S_TX_LOW      BIT(2)
#define I2S_RX_FLUSH    BIT(24)
#define I2S_TX_FLUSH    BIT(25)

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipI2SState, ARTINCHIP_I2S)

struct ArtInChipI2SState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    Clock *bus_clock;
    Clock *module_clock;
    QEMUTimer *frame_timer;
    qemu_irq irq;
    qemu_irq tx_request;
    qemu_irq rx_request;
    Fifo32 tx_fifo;
    Fifo32 rx_fifo;
    uint32_t regs[I2S_REG_COUNT];
};

static bool i2s_tx_below_threshold(ArtInChipI2SState *s)
{
    return fifo32_num_used(&s->tx_fifo) <
           extract32(s->regs[I2S_FIFO_CTL / 4], 12, 7);
}

static bool i2s_rx_above_threshold(ArtInChipI2SState *s)
{
    return fifo32_num_used(&s->rx_fifo) >
           extract32(s->regs[I2S_FIFO_CTL / 4], 4, 6) + 1;
}

static void i2s_update_requests(ArtInChipI2SState *s)
{
    uint32_t control = s->regs[I2S_CTL / 4];
    uint32_t enable = s->regs[I2S_INT_ENABLE / 4];
    bool bus_enabled = clock_is_enabled(s->bus_clock);
    bool running = bus_enabled && clock_is_enabled(s->module_clock) &&
                   (control & I2S_ENABLE);

    qemu_set_irq(s->irq, bus_enabled &&
                 (s->regs[I2S_INT_STATUS / 4] & enable));
    qemu_set_irq(s->tx_request, running && (control & I2S_TX_ENABLE) &&
                 (enable & I2S_TX_DRQ) && i2s_tx_below_threshold(s));
    qemu_set_irq(s->rx_request, running && (control & I2S_RX_ENABLE) &&
                 (enable & I2S_RX_DRQ) && i2s_rx_above_threshold(s));
}

static void i2s_fifo_changed(ArtInChipI2SState *s)
{
    s->regs[I2S_INT_STATUS / 4] |=
        (i2s_tx_below_threshold(s) ? I2S_TX_EMPTY : 0) |
        (i2s_rx_above_threshold(s) ? I2S_RX_READY : 0);
    i2s_update_requests(s);
}

static unsigned i2s_sample_bits(const ArtInChipI2SState *s)
{
    unsigned resolution = extract32(s->regs[I2S_FMT0 / 4], 4, 3);

    return resolution ? (resolution + 1) * 4 : 0;
}

static uint64_t i2s_frame_ticks(const ArtInChipI2SState *s)
{
    static const uint8_t dividers[] = {
        0, 1, 2, 4, 6, 8, 12, 16, 24, 32, 48, 64, 96, 128, 176, 192,
    };
    uint32_t control = s->regs[I2S_CTL / 4];
    uint32_t required = I2S_ENABLE | I2S_TX_ENABLE | I2S_CLK_MASTER;
    unsigned mode = extract32(control, 4, 2);
    unsigned period = extract32(s->regs[I2S_FMT0 / 4], 8, 10) + 1;

    if ((control & required) != required || mode == 3 ||
        !i2s_sample_bits(s) || (s->regs[I2S_FMT1 / 4] & 0xcf) ||
        (s->regs[I2S_CH_CFG / 4] & 0xf) != 1 ||
        (s->regs[I2S_TX_SELECT / 4] & 0xfffff) != 0x10003 ||
        (s->regs[I2S_TX_MAP1 / 4] & 0xff) != 0x10) {
        return 0;
    }

    if (control & I2S_LOOPBACK) {
        if (!(control & I2S_RX_ENABLE) ||
            (s->regs[I2S_CH_CFG / 4] & 0xf0) != 0x10 ||
            (s->regs[I2S_RX_SELECT / 4] & 0xf0000) != 0x10000 ||
            (s->regs[I2S_RX_MAP1 / 4] & 0xff) != 0x10) {
            return 0;
        }
    } else if (!(control & I2S_DOUT_ENABLE)) {
        return 0;
    }

    return period * (mode ? 2 : 1) *
           dividers[extract32(s->regs[I2S_CLK_DIV / 4], 4, 4)];
}

/*
 * In TX-only DMA mode there is no receiver to observe each serial frame.
 * Service up to eight stereo frames per callback, leaving at least half
 * the programmed watermark for the DMA engine. Keep frame granularity for
 * PIO, interrupt-driven playback and loopback.
 */
static unsigned i2s_batch_frames(const ArtInChipI2SState *s)
{
    unsigned threshold = extract32(s->regs[I2S_FIFO_CTL / 4], 12, 7);

    if ((s->regs[I2S_CTL / 4] & (I2S_LOOPBACK | I2S_RX_ENABLE)) ||
        s->regs[I2S_INT_ENABLE / 4] != I2S_TX_DRQ) {
        return 1;
    }
    return MAX(1, MIN(8, threshold / 4));
}

static void i2s_schedule(ArtInChipI2SState *s, int64_t from)
{
    uint64_t ticks = i2s_frame_ticks(s);

    if (ticks && clock_is_enabled(s->bus_clock) &&
        clock_is_enabled(s->module_clock)) {
        uint64_t delay = clock_ticks_to_ns(s->module_clock,
                                           ticks * i2s_batch_frames(s));

        timer_mod_ns(s->frame_timer, from + MAX(1, delay));
    } else {
        timer_del(s->frame_timer);
    }
}

static void i2s_clock_changed(void *opaque, ClockEvent event)
{
    ArtInChipI2SState *s = opaque;

    i2s_schedule(s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    i2s_update_requests(s);
}

static void i2s_shift_frame(ArtInChipI2SState *s)
{
    for (unsigned channel = 0; channel < 2; channel++) {
        uint32_t sample;

        if (fifo32_is_empty(&s->tx_fifo)) {
            s->regs[I2S_INT_STATUS / 4] |= I2S_TX_UNDERRUN;
            break;
        }
        sample = fifo32_pop(&s->tx_fifo);
        /* External serial output consumes samples without feeding RX. */
        if (!(s->regs[I2S_CTL / 4] & I2S_LOOPBACK)) {
            continue;
        }
        if (fifo32_is_full(&s->rx_fifo)) {
            s->regs[I2S_INT_STATUS / 4] |= I2S_RX_OVERRUN;
            continue;
        }
        fifo32_push(&s->rx_fifo, s->regs[I2S_CTL / 4] & I2S_MUTE ? 0 : sample);
        s->regs[I2S_RX_COUNT / 4]++;
    }
}

static void i2s_frame(void *opaque)
{
    ArtInChipI2SState *s = opaque;
    unsigned frames = i2s_batch_frames(s);

    while (frames--) {
        i2s_shift_frame(s);
    }
    i2s_fifo_changed(s);
    i2s_schedule(s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
}

static uint64_t i2s_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipI2SState *s = opaque;
    unsigned tx_free = fifo32_num_free(&s->tx_fifo);
    unsigned rx_used = fifo32_num_used(&s->rx_fifo);
    uint32_t sample;

    if (!clock_is_enabled(s->bus_clock)) {
        return 0;
    }

    switch (offset) {
    case ARTINCHIP_I2S_RX_DATA:
        if (!rx_used) {
            s->regs[I2S_INT_STATUS / 4] |= I2S_RX_UNDERRUN;
            i2s_update_requests(s);
            return 0;
        }
        sample = fifo32_pop(&s->rx_fifo);
        i2s_fifo_changed(s);
        switch (s->regs[I2S_FIFO_CTL / 4] & 3) {
        case 1:
            return (int32_t)sample >> (32 - MAX(i2s_sample_bits(s), 1));
        case 2:
            return sample & 0xffff0000;
        case 3:
            return (int32_t)sample >> 16;
        default:
            return sample;
        }
    case I2S_FIFO_STATUS:
        return (tx_free > 1 ? BIT(28) : 0) | (tx_free << 16) |
               (rx_used > 1 ? BIT(8) : 0) | rx_used;
    case I2S_VERSION:
        return 0x100;
    default:
        return offset / 4 < I2S_REG_COUNT ? s->regs[offset / 4] : 0;
    }
}

static void i2s_write(void *opaque, hwaddr offset, uint64_t value,
                      unsigned size)
{
    static const uint32_t masks[] = {
        [I2S_CTL / 4] = 0x6017f, [I2S_FMT0 / 4] = 0x400bffff,
        [I2S_FMT1 / 4] = 0xff, [I2S_CLK_DIV / 4] = 0x1ff,
        [I2S_TX_COUNT / 4] = UINT32_MAX, [I2S_RX_COUNT / 4] = UINT32_MAX,
        [I2S_CH_CFG / 4] = 0x3ff, [I2S_TX_SELECT / 4] = 0x3fffff,
        [I2S_TX_MAP0 / 4] = UINT32_MAX, [I2S_TX_MAP1 / 4] = UINT32_MAX,
        [I2S_RX_SELECT / 4] = 0x3f0000,
        [I2S_RX_MAP0 / 4] = UINT32_MAX, [I2S_RX_MAP1 / 4] = UINT32_MAX,
    };
    ArtInChipI2SState *s = opaque;
    unsigned bits;
    uint64_t old_ticks;
    unsigned old_batch = i2s_batch_frames(s);

    if (!clock_is_enabled(s->bus_clock)) {
        return;
    }

    switch (offset) {
    case ARTINCHIP_I2S_TX_DATA:
        if (fifo32_is_full(&s->tx_fifo)) {
            s->regs[I2S_INT_STATUS / 4] |= I2S_TX_OVERRUN;
        } else {
            bits = MAX(i2s_sample_bits(s), 1);
            if (s->regs[I2S_FIFO_CTL / 4] & I2S_TX_LOW) {
                value <<= 32 - bits;
            }
            fifo32_push(&s->tx_fifo, (uint32_t)value &
                        (UINT32_MAX << (32 - bits)));
            s->regs[I2S_TX_COUNT / 4]++;
        }
        break;
    case I2S_FIFO_CTL:
        if (value & I2S_TX_FLUSH) {
            fifo32_reset(&s->tx_fifo);
        }
        if (value & I2S_RX_FLUSH) {
            fifo32_reset(&s->rx_fifo);
        }
        s->regs[I2S_FIFO_CTL / 4] = value & 0x7f3f7;
        if (old_batch != i2s_batch_frames(s)) {
            i2s_schedule(s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
        }
        break;
    case I2S_INT_STATUS:
        s->regs[I2S_INT_STATUS / 4] &= ~value;
        i2s_update_requests(s);
        return;
    case I2S_INT_ENABLE:
        s->regs[I2S_INT_ENABLE / 4] = value & (I2S_IRQ_MASK | I2S_TX_DRQ |
                                              I2S_RX_DRQ);
        if (old_batch != i2s_batch_frames(s)) {
            i2s_schedule(s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
        }
        i2s_update_requests(s);
        return;
    default:
        if (offset / 4 < ARRAY_SIZE(masks) && masks[offset / 4]) {
            old_ticks = i2s_frame_ticks(s);
            s->regs[offset / 4] = value & masks[offset / 4];
            if (i2s_frame_ticks(s) != old_ticks ||
                old_batch != i2s_batch_frames(s)) {
                i2s_schedule(s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
            }
            i2s_update_requests(s);
        }
        return;
    }
    i2s_fifo_changed(s);
}

static bool i2s_accepts(void *opaque, hwaddr offset, unsigned size,
                        bool is_write, MemTxAttrs attrs)
{
    return size == 4 || offset == (is_write ? ARTINCHIP_I2S_TX_DATA :
                                              ARTINCHIP_I2S_RX_DATA);
}

static const MemoryRegionOps i2s_ops = {
    .read = i2s_read,
    .write = i2s_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4,
               .accepts = i2s_accepts },
    .impl = { .min_access_size = 1, .max_access_size = 4 },
};

static void i2s_reset(DeviceState *dev)
{
    ArtInChipI2SState *s = ARTINCHIP_I2S(dev);

    memset(s->regs, 0, sizeof(s->regs));
    s->regs[I2S_CTL / 4] = I2S_CLK_MASTER;
    s->regs[I2S_FMT0 / 4] = 0x33;
    s->regs[I2S_FMT1 / 4] = 0x30;
    s->regs[I2S_INT_STATUS / 4] = I2S_TX_EMPTY;
    s->regs[I2S_FIFO_CTL / 4] = 0x400f0;
    timer_del(s->frame_timer);
    fifo32_reset(&s->tx_fifo);
    fifo32_reset(&s->rx_fifo);
    i2s_update_requests(s);
}

static void i2s_reset_in(void *opaque, int index, int level)
{
    if (level) {
        i2s_reset(DEVICE(opaque));
    }
}

static int i2s_post_load(void *opaque, int version_id)
{
    i2s_update_requests(opaque);
    return 0;
}

static const VMStateDescription vmstate_i2s = {
    .name = TYPE_ARTINCHIP_I2S,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = i2s_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, ArtInChipI2SState, I2S_REG_COUNT),
        VMSTATE_FIFO32(tx_fifo, ArtInChipI2SState),
        VMSTATE_FIFO32(rx_fifo, ArtInChipI2SState),
        VMSTATE_CLOCK(bus_clock, ArtInChipI2SState),
        VMSTATE_CLOCK(module_clock, ArtInChipI2SState),
        VMSTATE_TIMER_PTR(frame_timer, ArtInChipI2SState),
        VMSTATE_END_OF_LIST()
    },
};

static void i2s_init(Object *obj)
{
    ArtInChipI2SState *s = ARTINCHIP_I2S(obj);
    DeviceState *dev = DEVICE(obj);

    fifo32_create(&s->tx_fifo, 128);
    fifo32_create(&s->rx_fifo, 64);
    s->frame_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, i2s_frame, s);
    s->bus_clock = qdev_init_clock_in(dev, "bus-clock", i2s_clock_changed,
                                      s, ClockUpdate);
    s->module_clock = qdev_init_clock_in(dev, "module-clock", i2s_clock_changed,
                                         s, ClockUpdate);
    qdev_init_gpio_in_named(dev, i2s_reset_in, "reset", 1);
    qdev_init_gpio_out_named(dev, &s->tx_request, "tx-request", 1);
    qdev_init_gpio_out_named(dev, &s->rx_request, "rx-request", 1);
    memory_region_init_io(&s->iomem, obj, &i2s_ops, s, TYPE_ARTINCHIP_I2S,
                          0x400);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
}

static void i2s_finalize(Object *obj)
{
    ArtInChipI2SState *s = ARTINCHIP_I2S(obj);

    timer_free(s->frame_timer);
    fifo32_destroy(&s->tx_fifo);
    fifo32_destroy(&s->rx_fifo);
}

static void i2s_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, i2s_reset);
    dc->vmsd = &vmstate_i2s;
}

static const TypeInfo i2s_info = {
    .name = TYPE_ARTINCHIP_I2S,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ArtInChipI2SState),
    .instance_init = i2s_init,
    .instance_finalize = i2s_finalize,
    .class_init = i2s_class_init,
};

static void i2s_register_types(void)
{
    type_register_static(&i2s_info);
}

type_init(i2s_register_types)
