/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "hw/core/clock.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "migration/vmstate.h"
#include "qapi/error.h"
#include "qapi/visitor.h"
#include "qemu/bitops.h"
#include "qemu/timer.h"

#include "hw/input/artinchip_rtp.h"
OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipRTP, ARTINCHIP_RTP)

#define RTP_MCR 0x00
#define RTP_INTR 0x04
#define RTP_AMSC 0x1c
#define RTP_FCR 0x20
#define RTP_VERSION 0xffc
#define RTP_ENABLE BIT(0)
#define RTP_DETECT BIT(8)
#define RTP_RELEASE BIT(17)
#define RTP_PRESS BIT(16)
#define RTP_READY BIT(18)
#define RTP_FIFO_ERROR BIT(19)
#define RTP_IRQ_FLAGS 0x3f0000
#define RTP_IRQ_ENABLE 0x3f
#define RTP_FCR_DMA BIT(30)
#define RTP_FIFO_UNDERFLOW BIT(18)
#define RTP_FIFO_OVERFLOW BIT(17)
#define RTP_FIFO_FLAGS (RTP_FIFO_UNDERFLOW | RTP_FIFO_OVERFLOW)
#define RTP_FCR_WRITABLE (RTP_FCR_DMA | 0x1f00 | BIT(2) | BIT(1))
#define RTP_CONTACT_DOWN BIT_ULL(48)
#define RTP_FIFO_DEPTH 16

struct ArtInChipRTP {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clock;
    QEMUTimer timer;
    qemu_irq irq;
    qemu_irq dma;
    uint32_t regs[17];
    uint32_t fifo[RTP_FIFO_DEPTH];
    uint32_t version;
    uint64_t contact;
    uint8_t head;
    uint8_t count;
    uint8_t dma_words;
    bool reset;
};

static unsigned rtp_threshold(const ArtInChipRTP *s)
{
    return MAX(extract32(s->regs[RTP_FCR / 4], 8, 5), 1);
}

static void rtp_update(ArtInChipRTP *s)
{
    uint32_t intr = s->regs[RTP_INTR / 4];
    bool active = !s->reset && clock_get_hz(s->clock) &&
                  (s->regs[RTP_MCR / 4] & RTP_ENABLE);
    unsigned threshold = rtp_threshold(s);
    bool dma_enabled = s->version >= 0x200 &&
                       (s->regs[RTP_FCR / 4] & RTP_FCR_DMA);

    qemu_set_irq(s->irq, active && ((intr >> 16) & intr & RTP_IRQ_ENABLE));
    if (!dma_enabled) {
        s->dma_words = 0;
    } else if (active && !s->dma_words && s->count >= threshold) {
        s->dma_words = threshold;
    }
    qemu_set_irq(s->dma, active && s->dma_words);
}

static bool rtp_sampling(const ArtInChipRTP *s)
{
    unsigned mode = extract32(s->regs[RTP_MCR / 4], 4, 4);

    return !s->reset && clock_get_hz(s->clock) &&
           (s->regs[RTP_MCR / 4] & RTP_ENABLE) &&
           (s->contact & RTP_CONTACT_DOWN) && (mode == 1 || mode == 2);
}

static void rtp_schedule(ArtInChipRTP *s)
{
    uint32_t period = s->regs[RTP_AMSC / 4];
    uint64_t ticks = 1;

    if (!rtp_sampling(s) || !(period & 3)) {
        timer_del(&s->timer);
        return;
    }
    if (period & BIT(1)) {
        if (s->version == 0x200) {
            ticks = (uint64_t)(period >> 16) << 12;
        } else if (s->version == 0x201) {
            ticks = period >> 4;
        } else {
            ticks = period & 0xfffff000;
        }
    }
    timer_mod(&s->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
              MAX(clock_ticks_to_ns(s->clock, MAX(ticks, 1)), 1));
}

static void rtp_fifo_error(ArtInChipRTP *s, uint32_t flag, uint32_t enable)
{
    s->regs[RTP_FCR / 4] |= flag;
    if (s->regs[RTP_FCR / 4] & enable) {
        s->regs[RTP_INTR / 4] |= RTP_FIFO_ERROR;
    }
}

static void rtp_sample(void *opaque)
{
    ArtInChipRTP *s = opaque;
    const unsigned tag[] = { 1, 0, 0, 1 };
    unsigned mode = extract32(s->regs[RTP_MCR / 4], 4, 4);
    unsigned samples = mode == 2 ? 4 : 2;

    if (!rtp_sampling(s)) {
        return;
    }
    if (RTP_FIFO_DEPTH - s->count < samples) {
        rtp_fifo_error(s, RTP_FIFO_OVERFLOW, BIT(1));
    } else {
        for (unsigned sample = 0; sample < samples; sample++) {
            unsigned tail = (s->head + s->count) % RTP_FIFO_DEPTH;

            s->fifo[tail] = extract64(s->contact, sample * 12, 12) |
                           (tag[sample] << 16);
            s->count++;
        }
        if (s->count >= rtp_threshold(s)) {
            s->regs[RTP_INTR / 4] |= RTP_READY;
        }
    }
    s->regs[RTP_AMSC / 4] &= ~BIT(0);
    rtp_schedule(s);
    rtp_update(s);
}

static void rtp_input_get(Object *obj, Visitor *visitor, const char *name,
                          void *opaque, Error **errp)
{
    ArtInChipRTP *s = ARTINCHIP_RTP(obj);

    visit_type_uint64(visitor, name, &s->contact, errp);
}

static void rtp_input_set(Object *obj, Visitor *visitor, const char *name,
                          void *opaque, Error **errp)
{
    ArtInChipRTP *s = ARTINCHIP_RTP(obj);
    uint64_t contact;
    bool down;
    bool changed;

    if (!visit_type_uint64(visitor, name, &contact, errp)) {
        return;
    }
    if (contact >= RTP_CONTACT_DOWN * 2) {
        error_setg(errp, "contact requires four 12-bit readings and bit 48");
        return;
    }
    down = contact & RTP_CONTACT_DOWN;
    changed = (s->contact ^ contact) & RTP_CONTACT_DOWN;
    s->contact = contact;
    if (changed) {
        if (!s->reset && clock_get_hz(s->clock) &&
            (s->regs[RTP_MCR / 4] & (RTP_ENABLE | RTP_DETECT)) ==
            (RTP_ENABLE | RTP_DETECT)) {
            s->regs[RTP_INTR / 4] |= down ? RTP_PRESS : RTP_RELEASE;
        }
        rtp_schedule(s);
        rtp_update(s);
    }
}

static uint64_t rtp_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipRTP *s = opaque;
    uint32_t sample;

    switch (offset) {
    case RTP_VERSION:
        return s->version;
    case RTP_FCR:
        return s->regs[offset / 4] | ((uint32_t)s->count << 24);
    case ARTINCHIP_RTP_DATA:
        if (!clock_get_hz(s->clock) || s->reset) {
            return 0;
        }
        if (!s->count) {
            rtp_fifo_error(s, RTP_FIFO_UNDERFLOW, BIT(2));
            rtp_update(s);
            return 0;
        }
        sample = s->fifo[s->head];
        s->head = (s->head + 1) % RTP_FIFO_DEPTH;
        s->count--;
        if (s->dma_words) {
            s->dma_words--;
        }
        rtp_update(s);
        return sample;
    default:
        return offset / 4 < ARRAY_SIZE(s->regs) ? s->regs[offset / 4] : 0;
    }
}

static void rtp_write(void *opaque, hwaddr offset, uint64_t value, unsigned size)
{
    ArtInChipRTP *s = opaque;

    if (s->reset || !clock_get_hz(s->clock)) {
        return;
    }
    switch (offset) {
    case RTP_INTR:
        s->regs[offset / 4] = (value & RTP_IRQ_ENABLE) |
                              (s->regs[offset / 4] & RTP_IRQ_FLAGS & ~value);
        break;
    case RTP_FCR:
        s->regs[offset / 4] = (value & RTP_FCR_WRITABLE) |
                              (s->regs[offset / 4] & RTP_FIFO_FLAGS & ~value);
        if (value & BIT(0)) {
            s->head = 0;
            s->count = 0;
            s->dma_words = 0;
            s->regs[RTP_INTR / 4] &= ~RTP_READY;
        }
        break;
    case ARTINCHIP_RTP_DATA:
        return;
    case RTP_AMSC:
    case RTP_MCR:
        s->regs[offset / 4] = value;
        rtp_schedule(s);
        break;
    default:
        if (offset / 4 < ARRAY_SIZE(s->regs)) {
            s->regs[offset / 4] = value;
        }
        break;
    }
    rtp_update(s);
}

static const MemoryRegionOps rtp_ops = {
    .read = rtp_read,
    .write = rtp_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static void rtp_clear(ArtInChipRTP *s)
{
    timer_del(&s->timer);
    memset(s->regs, 0, sizeof(s->regs));
    memset(s->fifo, 0, sizeof(s->fifo));
    s->head = 0;
    s->count = 0;
    s->dma_words = 0;
    rtp_update(s);
}

static void rtp_reset_hold(Object *obj, ResetType type)
{
    rtp_clear(ARTINCHIP_RTP(obj));
}

static void rtp_reset_input(void *opaque, int line, int level)
{
    ArtInChipRTP *s = opaque;

    s->reset = level;
    if (level) {
        rtp_clear(s);
    } else {
        rtp_update(s);
    }
}

static void rtp_clock(void *opaque, ClockEvent event)
{
    rtp_schedule(opaque);
    rtp_update(opaque);
}

static int rtp_post_load(void *opaque, int version_id)
{
    ArtInChipRTP *s = opaque;

    if (s->head >= RTP_FIFO_DEPTH || s->count > RTP_FIFO_DEPTH ||
        s->dma_words > s->count ||
        s->contact >= RTP_CONTACT_DOWN * 2) {
        return -EINVAL;
    }
    rtp_update(s);
    return 0;
}

static const VMStateDescription vmstate_rtp = {
    .name = TYPE_ARTINCHIP_RTP,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = rtp_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, ArtInChipRTP, 17),
        VMSTATE_UINT32_ARRAY(fifo, ArtInChipRTP, RTP_FIFO_DEPTH),
        VMSTATE_UINT64(contact, ArtInChipRTP),
        VMSTATE_UINT8(head, ArtInChipRTP),
        VMSTATE_UINT8(count, ArtInChipRTP),
        VMSTATE_UINT8(dma_words, ArtInChipRTP),
        VMSTATE_BOOL(reset, ArtInChipRTP),
        VMSTATE_CLOCK(clock, ArtInChipRTP),
        VMSTATE_TIMER(timer, ArtInChipRTP),
        VMSTATE_END_OF_LIST()
    },
};

static void rtp_init(Object *obj)
{
    ArtInChipRTP *s = ARTINCHIP_RTP(obj);
    DeviceState *dev = DEVICE(obj);

    timer_init_ns(&s->timer, QEMU_CLOCK_VIRTUAL, rtp_sample, s);
    s->clock = qdev_init_clock_in(dev, "clock", rtp_clock, s, ClockUpdate);
    qdev_init_gpio_in_named(dev, rtp_reset_input, "reset", 1);
    qdev_init_gpio_out_named(dev, &s->dma, "rx-request", 1);
    sysbus_init_irq(SYS_BUS_DEVICE(dev), &s->irq);
    memory_region_init_io(&s->mmio, obj, &rtp_ops, s, TYPE_ARTINCHIP_RTP,
                          0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->mmio);
    object_property_add(obj, "contact", "uint64", NULL, rtp_input_get,
                        rtp_input_set, NULL, NULL);
}

static void rtp_finalize(Object *obj)
{
    timer_del(&ARTINCHIP_RTP(obj)->timer);
}

static const Property rtp_properties[] = {
    DEFINE_PROP_UINT32("version", ArtInChipRTP, version, 0x100),
};

static void rtp_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->vmsd = &vmstate_rtp;
    device_class_set_props(dc, rtp_properties);
    RESETTABLE_CLASS(klass)->phases.hold = rtp_reset_hold;
}

static const TypeInfo rtp_info = {
    .name = TYPE_ARTINCHIP_RTP,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ArtInChipRTP),
    .instance_init = rtp_init,
    .instance_finalize = rtp_finalize,
    .class_init = rtp_class_init,
};

static void rtp_register_types(void)
{
    type_register_static(&rtp_info);
}

type_init(rtp_register_types)

DeviceState *artinchip_rtp_create(Object *parent, DeviceState *cmu,
                                  const char *clock, DeviceState *intc,
                                  unsigned irq, hwaddr base, uint32_t version,
                                  Error **errp)
{
    DeviceState *dev = qdev_new(TYPE_ARTINCHIP_RTP);

    object_property_add_child(parent, "rtp", OBJECT(dev));
    qdev_prop_set_uint32(dev, "version", version);
    qdev_connect_clock_in(dev, "clock", qdev_get_clock_out(cmu, clock));
    qdev_connect_gpio_out_named(cmu, "rtp-reset", 0,
                               qdev_get_gpio_in_named(dev, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), errp)) {
        return NULL;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(dev), 0, base);
    sysbus_connect_irq(SYS_BUS_DEVICE(dev), 0, qdev_get_gpio_in(intc, irq));
    return dev;
}
