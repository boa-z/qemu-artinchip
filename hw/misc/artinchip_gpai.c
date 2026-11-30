/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "hw/core/clock.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/misc/artinchip_gpai.h"
#include "migration/vmstate.h"

#define GPAI_MODULE      0x000
#define GPAI_IRQ         0x004
#define GPAI_CH_BASE     0x100
#define GPAI_CH_STRIDE   0x040
#define GPAI_VERSION     0xffc
#define GPAI_CHANNELS    8
#define GPAI_V22_CHANNELS 16
#define GPAI_IRQ_SET     0x008
#define GPAI_IRQ_CLR     0x00c
#define GPAI_IRQ_STATUS  0x010
#define GPAI_DRQ_SET     0x014
#define GPAI_DRQ_CLR     0x018
#define GPAI_V22_MODULE_MASK 0x00ffff03

#define GPAI_CONTROL     0x00
#define GPAI_CH_IRQ      0x04
#define GPAI_INTERVAL    0x08
#define GPAI_FIFO        0x20
#define GPAI_DATA        0x24

#define GPAI_SINGLE      BIT(0)
#define GPAI_PERIODIC    BIT(1)
#define GPAI_BUSY        BIT(2)
#define GPAI_READY       BIT(16)
#define GPAI_FIFO_ERROR  BIT(17)
#define GPAI_OVERFLOW    BIT(17)
#define GPAI_UNDERFLOW   BIT(18)
#define GPAI_FIFO_ERRORS (GPAI_OVERFLOW | GPAI_UNDERFLOW)
#define GPAI_CH_FLAGS    (GPAI_READY | GPAI_FIFO_ERROR)
#define GPAI_CH_IRQ_MASK 0xf3
#define GPAI_SAMPLE      0x800

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipGPAI, ARTINCHIP_GPAI)

typedef struct GPAIChannel {
    ArtInChipGPAI *controller;
    unsigned index;
    QEMUTimer timer;
    uint32_t control;
    uint32_t interval;
    uint32_t irq;
    uint32_t fifo;
    uint8_t count;
} GPAIChannel;

struct ArtInChipGPAI {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clock;
    qemu_irq irq;
    uint32_t module;
    uint8_t irq_enable;
    uint16_t irq_enable_v22;
    uint16_t drq_enable;
    uint16_t input_code;
    bool v22;
    GPAIChannel channels[GPAI_V22_CHANNELS];
};

static unsigned gpai_channel_count(ArtInChipGPAI *s)
{
    return s->v22 ? GPAI_V22_CHANNELS : GPAI_CHANNELS;
}

static unsigned gpai_pending(ArtInChipGPAI *s)
{
    unsigned pending = 0;

    for (unsigned index = 0; index < gpai_channel_count(s); index++) {
        uint32_t irq = s->channels[index].irq;

        if ((irq >> 16) & irq) {
            pending |= BIT(index);
        }
    }
    return pending;
}

static void gpai_update_irq(ArtInChipGPAI *s)
{
    unsigned enabled = s->v22 ? s->irq_enable_v22 : s->irq_enable;

    qemu_set_irq(s->irq, clock_is_enabled(s->clock) && (s->module & 1) &&
                 (gpai_pending(s) & enabled));
}

static void gpai_schedule(GPAIChannel *channel)
{
    ArtInChipGPAI *s = channel->controller;
    uint32_t enables = BIT(0) | BIT(8 + channel->index);
    uint64_t ticks;

    if (!clock_is_enabled(s->clock) || (s->module & enables) != enables ||
        !(channel->control & (GPAI_SINGLE | GPAI_PERIODIC))) {
        timer_del(&channel->timer);
        return;
    }
    if (!timer_pending(&channel->timer)) {
        ticks = (uint64_t)(extract32(channel->control, 8, 8) + 1) <<
                extract32(channel->control, 24, 2);
        if (channel->control & GPAI_PERIODIC) {
            ticks = MAX(ticks, channel->interval);
        }
        timer_mod_ns(&channel->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                     clock_ticks_to_ns(s->clock, ticks));
    }
}

static void gpai_sample(void *opaque)
{
    GPAIChannel *channel = opaque;
    unsigned threshold = extract32(channel->fifo, 8, 8);
    unsigned capacity = channel->index < 2 ? 32 : 8;

    if (channel->count == capacity) {
        channel->fifo |= GPAI_OVERFLOW;
        channel->irq |= GPAI_FIFO_ERROR;
    } else if (++channel->count >= threshold && threshold) {
        channel->irq |= GPAI_READY;
    }
    channel->control &= ~GPAI_SINGLE;
    gpai_update_irq(channel->controller);
    gpai_schedule(channel);
}

static void gpai_update_channels(ArtInChipGPAI *s)
{
    for (unsigned index = 0; index < gpai_channel_count(s); index++) {
        gpai_schedule(&s->channels[index]);
    }
    gpai_update_irq(s);
}

static uint64_t gpai_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipGPAI *s = opaque;
    GPAIChannel *channel;

    if (!clock_is_enabled(s->clock)) {
        return 0;
    }
    switch (offset) {
    case GPAI_MODULE:
        return s->module | (s->v22 ? GPAI_V22_CHANNELS << 2 : 0);
    case GPAI_IRQ:
        return s->v22 ? 0 : gpai_pending(s) << 16 | s->irq_enable;
    case GPAI_IRQ_SET:
        if (s->v22) {
            return s->irq_enable_v22;
        }
        break;
    case GPAI_IRQ_STATUS:
        if (s->v22) {
            return gpai_pending(s) & s->irq_enable_v22;
        }
        break;
    case GPAI_DRQ_SET:
        if (s->v22) {
            return s->drq_enable;
        }
        break;
    case GPAI_IRQ_CLR:
    case GPAI_DRQ_CLR:
        if (s->v22) {
            return 0;
        }
        break;
    case GPAI_VERSION:
        return s->v22 ? 0x202 : 0x100;
    case GPAI_CH_BASE ... GPAI_CH_BASE + GPAI_CH_STRIDE * GPAI_V22_CHANNELS - 1:
        channel = &s->channels[(offset - GPAI_CH_BASE) / GPAI_CH_STRIDE];
        if (channel->index >= gpai_channel_count(s)) {
            break;
        }
        switch (offset % GPAI_CH_STRIDE) {
        case GPAI_CONTROL:
            return channel->control | channel->index << 16 |
                   (timer_pending(&channel->timer) ? GPAI_BUSY : 0);
        case GPAI_CH_IRQ:
            return channel->irq;
        case GPAI_INTERVAL:
            return channel->interval;
        case GPAI_FIFO:
            return channel->fifo | (uint32_t)channel->count << 24;
        case GPAI_DATA:
            if (channel->count) {
                channel->count--;
                return s->v22 ? s->input_code & 0xfff : GPAI_SAMPLE;
            }
            channel->fifo |= GPAI_UNDERFLOW;
            channel->irq |= GPAI_FIFO_ERROR;
            gpai_update_irq(s);
            return 0;
        }
        break;
    }
    qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                  __func__, offset);
    return 0;
}

static void gpai_write(void *opaque, hwaddr offset, uint64_t value,
                       unsigned size)
{
    ArtInChipGPAI *s = opaque;
    GPAIChannel *channel;

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    switch (offset) {
    case GPAI_MODULE:
        if (s->v22) {
            s->module |= value & GPAI_V22_MODULE_MASK;
        } else {
            s->module = value & 0xff01;
        }
        gpai_update_channels(s);
        return;
    case GPAI_IRQ:
        if (s->v22) {
            s->module &= ~(value & GPAI_V22_MODULE_MASK);
            gpai_update_channels(s);
            return;
        }
        s->irq_enable = value;
        gpai_update_irq(s);
        return;
    case GPAI_IRQ_SET:
    case GPAI_IRQ_CLR:
        if (s->v22) {
            if (offset == GPAI_IRQ_SET) {
                s->irq_enable_v22 |= value;
            } else {
                s->irq_enable_v22 &= ~value;
            }
            gpai_update_irq(s);
            return;
        }
        break;
    case GPAI_DRQ_SET:
    case GPAI_DRQ_CLR:
        if (s->v22) {
            if (offset == GPAI_DRQ_SET) {
                s->drq_enable |= value;
            } else {
                s->drq_enable &= ~value;
            }
            return;
        }
        break;
    case GPAI_CH_BASE ... GPAI_CH_BASE + GPAI_CH_STRIDE * GPAI_V22_CHANNELS - 1:
        channel = &s->channels[(offset - GPAI_CH_BASE) / GPAI_CH_STRIDE];
        if (channel->index >= gpai_channel_count(s)) {
            break;
        }
        switch (offset % GPAI_CH_STRIDE) {
        case GPAI_CONTROL:
            channel->control = value & 0x0300ff13;
            gpai_schedule(channel);
            return;
        case GPAI_CH_IRQ:
            channel->irq = (channel->irq & GPAI_CH_FLAGS & ~value) |
                           (value & GPAI_CH_IRQ_MASK);
            gpai_update_irq(s);
            return;
        case GPAI_INTERVAL:
            channel->interval = value & 0x0fffffff;
            return;
        case GPAI_FIFO:
            channel->fifo = (channel->fifo & GPAI_FIFO_ERRORS & ~value) |
                            (value & 0xff00);
            if (value & BIT(0)) {
                channel->count = 0;
            }
            return;
        }
        break;
    }
    qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                  __func__, offset);
}

static const MemoryRegionOps gpai_ops = {
    .read = gpai_read,
    .write = gpai_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static void gpai_reset(Object *obj, ResetType type)
{
    ArtInChipGPAI *s = ARTINCHIP_GPAI(obj);

    s->module = 0;
    s->irq_enable = 0;
    s->irq_enable_v22 = 0;
    s->drq_enable = 0;
    for (unsigned index = 0; index < gpai_channel_count(s); index++) {
        GPAIChannel *channel = &s->channels[index];

        channel->control = 0x2f00;
        channel->interval = 0x5dc0;
        channel->irq = 0;
        channel->fifo = 0;
        channel->count = 0;
    }
    gpai_update_channels(s);
}

static void gpai_reset_in(void *opaque, int line, int level)
{
    if (level) {
        device_cold_reset(DEVICE(opaque));
    }
}

static void gpai_clock_update(void *opaque, ClockEvent event)
{
    gpai_update_channels(opaque);
}

static void gpai_init(Object *obj)
{
    ArtInChipGPAI *s = ARTINCHIP_GPAI(obj);
    DeviceState *dev = DEVICE(obj);

    for (unsigned index = 0; index < ARRAY_SIZE(s->channels); index++) {
        GPAIChannel *channel = &s->channels[index];

        channel->controller = s;
        channel->index = index;
        timer_init_ns(&channel->timer, QEMU_CLOCK_VIRTUAL, gpai_sample,
                      channel);
    }
    s->clock = qdev_init_clock_in(dev, "clock", gpai_clock_update, s,
                                  ClockUpdate);
    qdev_init_gpio_in_named(dev, gpai_reset_in, "reset", 1);
    memory_region_init_io(&s->mmio, obj, &gpai_ops, s, TYPE_ARTINCHIP_GPAI,
                          0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(dev), &s->irq);
}

static void gpai_finalize(Object *obj)
{
    ArtInChipGPAI *s = ARTINCHIP_GPAI(obj);

    for (unsigned index = 0; index < ARRAY_SIZE(s->channels); index++) {
        timer_del(&s->channels[index].timer);
    }
}

static const VMStateDescription vmstate_gpai_channel = {
    .name = "artinchip-gpai/channel",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(control, GPAIChannel),
        VMSTATE_UINT32(interval, GPAIChannel),
        VMSTATE_UINT32(irq, GPAIChannel),
        VMSTATE_UINT32(fifo, GPAIChannel),
        VMSTATE_UINT8(count, GPAIChannel),
        VMSTATE_TIMER(timer, GPAIChannel),
        VMSTATE_END_OF_LIST()
    },
};

static int gpai_post_load(void *opaque, int version_id)
{
    gpai_update_irq(opaque);
    return 0;
}

static bool gpai_v22_needed(void *opaque)
{
    return ARTINCHIP_GPAI(opaque)->v22;
}

static const VMStateDescription vmstate_gpai_v22 = {
    .name = TYPE_ARTINCHIP_GPAI "/v22",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = gpai_v22_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT16(irq_enable_v22, ArtInChipGPAI),
        VMSTATE_UINT16(drq_enable, ArtInChipGPAI),
        VMSTATE_STRUCT_SUB_ARRAY(channels, ArtInChipGPAI, GPAI_CHANNELS,
                                 GPAI_V22_CHANNELS - GPAI_CHANNELS, 1,
                                 vmstate_gpai_channel, GPAIChannel),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_gpai = {
    .name = TYPE_ARTINCHIP_GPAI,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = gpai_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(module, ArtInChipGPAI),
        VMSTATE_UINT8(irq_enable, ArtInChipGPAI),
        VMSTATE_CLOCK(clock, ArtInChipGPAI),
        VMSTATE_STRUCT_SUB_ARRAY(channels, ArtInChipGPAI, 0, GPAI_CHANNELS, 1,
                                 vmstate_gpai_channel, GPAIChannel),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_gpai_v22, NULL,
    },
};

static const Property gpai_properties[] = {
    DEFINE_PROP_BOOL("v22", ArtInChipGPAI, v22, false),
    DEFINE_PROP_UINT16("input-code", ArtInChipGPAI, input_code, 0),
};

static void gpai_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->user_creatable = false;
    dc->vmsd = &vmstate_gpai;
    device_class_set_props(dc, gpai_properties);
    rc->phases.hold = gpai_reset;
}

static const TypeInfo gpai_types[] = {
    {
        .name = TYPE_ARTINCHIP_GPAI,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipGPAI),
        .instance_init = gpai_init,
        .instance_finalize = gpai_finalize,
        .class_init = gpai_class_init,
    },
};

DEFINE_TYPES(gpai_types)
