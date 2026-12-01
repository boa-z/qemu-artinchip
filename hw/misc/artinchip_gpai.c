/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qapi/qapi-builtin-type-infos.h"
#include "qapi/visitor.h"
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
#define GPAI_HIGH_THRESH 0x10
#define GPAI_LOW_THRESH  0x14
#define GPAI_ALARM_CTRL  0x18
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
#define GPAI_SAMPLE_MASK 0xfff
#define GPAI_FIFO_DEPTH  32

#define GPAI_HIGH_VALID   BIT(20)
#define GPAI_HIGH_REMOVED BIT(21)
#define GPAI_LOW_VALID    BIT(22)
#define GPAI_LOW_REMOVED  BIT(23)
#define GPAI_ALARM_FLAGS  (GPAI_HIGH_VALID | GPAI_HIGH_REMOVED | \
                           GPAI_LOW_VALID | GPAI_LOW_REMOVED)
#define GPAI_HIGH_ENABLE  BIT(0)
#define GPAI_LOW_ENABLE   BIT(1)
#define GPAI_HIGH_DISCARD BIT(4)
#define GPAI_LOW_DISCARD  BIT(5)
#define GPAI_NORMAL_DISCARD BIT(6)
#define GPAI_ALARM_ENABLE (GPAI_HIGH_ENABLE | GPAI_LOW_ENABLE)
#define GPAI_ALARM_CTRL_MASK (GPAI_ALARM_ENABLE | GPAI_HIGH_DISCARD | \
                              GPAI_LOW_DISCARD | GPAI_NORMAL_DISCARD)
#define GPAI_THRESH_MASK (GPAI_SAMPLE_MASK | (GPAI_SAMPLE_MASK << 16))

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
    uint8_t head;
    uint8_t alarm_state;
    uint32_t high_threshold;
    uint32_t low_threshold;
    uint32_t alarm_control;
    uint16_t input_code;
    uint16_t samples[GPAI_FIFO_DEPTH];
} GPAIChannel;

struct ArtInChipGPAI {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clock;
    qemu_irq irq;
    qemu_irq drq[GPAI_V22_CHANNELS];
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

static unsigned gpai_fifo_depth(const GPAIChannel *channel)
{
    return channel->index < 2 ? GPAI_FIFO_DEPTH : 8;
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

static bool gpai_drq_pending(const GPAIChannel *channel)
{
    const ArtInChipGPAI *s = channel->controller;
    uint32_t enables = BIT(0) | BIT(8 + channel->index);
    unsigned threshold = extract32(channel->fifo, 8, 8);

    return clock_is_enabled(s->clock) && (s->module & enables) == enables &&
           (s->drq_enable & BIT(channel->index)) && threshold &&
           channel->count >= threshold;
}

static void gpai_update_drq(GPAIChannel *channel)
{
    ArtInChipGPAI *s = channel->controller;

    if (s->v22) {
        qemu_set_irq(s->drq[channel->index], gpai_drq_pending(channel));
    }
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

static bool gpai_filter_sample(GPAIChannel *channel, uint16_t sample)
{
    uint32_t control = channel->alarm_control;

    if (!(channel->control & GPAI_PERIODIC) || !(control & GPAI_ALARM_ENABLE)) {
        return false;
    }
    if (control & GPAI_HIGH_ENABLE) {
        if (channel->alarm_state & GPAI_HIGH_ENABLE) {
            if (sample < (channel->high_threshold >> 16)) {
                channel->alarm_state &= ~GPAI_HIGH_ENABLE;
                channel->irq |= GPAI_HIGH_REMOVED;
            }
        } else if (sample > (channel->high_threshold & GPAI_SAMPLE_MASK)) {
            channel->alarm_state |= GPAI_HIGH_ENABLE;
            channel->irq |= GPAI_HIGH_VALID;
        }
    }
    if (control & GPAI_LOW_ENABLE) {
        if (channel->alarm_state & GPAI_LOW_ENABLE) {
            if (sample > (channel->low_threshold >> 16)) {
                channel->alarm_state &= ~GPAI_LOW_ENABLE;
                channel->irq |= GPAI_LOW_REMOVED;
            }
        } else if (sample < (channel->low_threshold & GPAI_SAMPLE_MASK)) {
            channel->alarm_state |= GPAI_LOW_ENABLE;
            channel->irq |= GPAI_LOW_VALID;
        }
    }
    if (channel->alarm_state) {
        return ((channel->alarm_state << 4) & control) != 0;
    }
    return (control & GPAI_NORMAL_DISCARD) != 0;
}

static void gpai_fifo_push(GPAIChannel *channel)
{
    unsigned threshold = extract32(channel->fifo, 8, 8);

    if (channel->count == gpai_fifo_depth(channel)) {
        channel->fifo |= GPAI_OVERFLOW;
        channel->irq |= GPAI_FIFO_ERROR;
        return;
    }
    if (!channel->controller->v22) {
        unsigned tail = (channel->head + channel->count) % GPAI_FIFO_DEPTH;

        channel->samples[tail] = channel->input_code;
    }
    if (++channel->count >= threshold && threshold) {
        channel->irq |= GPAI_READY;
    }
}

static void gpai_sample(void *opaque)
{
    GPAIChannel *channel = opaque;

    if (channel->controller->v22 ||
        !gpai_filter_sample(channel, channel->input_code)) {
        gpai_fifo_push(channel);
    }
    channel->control &= ~GPAI_SINGLE;
    gpai_update_irq(channel->controller);
    gpai_update_drq(channel);
    gpai_schedule(channel);
}

static void gpai_update_channels(ArtInChipGPAI *s)
{
    for (unsigned index = 0; index < gpai_channel_count(s); index++) {
        gpai_schedule(&s->channels[index]);
        gpai_update_drq(&s->channels[index]);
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
            uint32_t status = s->drq_enable;

            for (unsigned index = 0; index < GPAI_V22_CHANNELS; index++) {
                if (gpai_drq_pending(&s->channels[index])) {
                    status |= BIT(16 + index);
                }
            }
            return status;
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
        case GPAI_HIGH_THRESH:
            if (!s->v22) {
                return channel->high_threshold;
            }
            break;
        case GPAI_LOW_THRESH:
            if (!s->v22) {
                return channel->low_threshold;
            }
            break;
        case GPAI_ALARM_CTRL:
            if (!s->v22) {
                return channel->alarm_control;
            }
            break;
        case GPAI_FIFO:
            return channel->fifo | (uint32_t)channel->count << 24;
        case GPAI_DATA:
            if (channel->count) {
                uint16_t sample;

                channel->count--;
                if (s->v22) {
                    gpai_update_drq(channel);
                    return s->input_code & GPAI_SAMPLE_MASK;
                }
                sample = channel->samples[channel->head];
                channel->head = (channel->head + 1) % GPAI_FIFO_DEPTH;
                return sample;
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
    uint32_t flags = GPAI_CH_FLAGS | (s->v22 ? 0 : GPAI_ALARM_FLAGS);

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
            for (unsigned index = 0; index < GPAI_V22_CHANNELS; index++) {
                gpai_update_drq(&s->channels[index]);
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
            if (!(channel->control & GPAI_PERIODIC)) {
                channel->alarm_state = 0;
            }
            gpai_schedule(channel);
            return;
        case GPAI_CH_IRQ:
            channel->irq = (channel->irq & flags & ~value) |
                           (value & GPAI_CH_IRQ_MASK);
            gpai_update_irq(s);
            return;
        case GPAI_INTERVAL:
            channel->interval = value & 0x0fffffff;
            return;
        case GPAI_HIGH_THRESH:
            if (!s->v22) {
                channel->high_threshold = value & GPAI_THRESH_MASK;
                return;
            }
            break;
        case GPAI_LOW_THRESH:
            if (!s->v22) {
                channel->low_threshold = value & GPAI_THRESH_MASK;
                return;
            }
            break;
        case GPAI_ALARM_CTRL:
            if (!s->v22) {
                channel->alarm_control = value & GPAI_ALARM_CTRL_MASK;
                channel->alarm_state &= channel->alarm_control;
                return;
            }
            break;
        case GPAI_FIFO:
            channel->fifo = (channel->fifo & GPAI_FIFO_ERRORS & ~value) |
                            (value & 0xff00);
            if (value & BIT(0)) {
                channel->count = 0;
                channel->head = 0;
            }
            gpai_update_drq(channel);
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
        channel->head = 0;
        channel->alarm_state = 0;
        channel->high_threshold = 0;
        channel->low_threshold = 0;
        channel->alarm_control = 0;
        memset(channel->samples, 0, sizeof(channel->samples));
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
        channel->input_code = GPAI_SAMPLE;
        timer_init_ns(&channel->timer, QEMU_CLOCK_VIRTUAL, gpai_sample,
                      channel);
    }
    s->clock = qdev_init_clock_in(dev, "clock", gpai_clock_update, s,
                                  ClockUpdate);
    qdev_init_gpio_in_named(dev, gpai_reset_in, "reset", 1);
    qdev_init_gpio_out_named(dev, s->drq, "dma-request", ARRAY_SIZE(s->drq));
    memory_region_init_io(&s->mmio, obj, &gpai_ops, s, TYPE_ARTINCHIP_GPAI,
                          0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(dev), &s->irq);
}

static void gpai_input_get(Object *obj, Visitor *visitor, const char *name,
                           void *opaque, Error **errp)
{
    uint16_t code = *(uint16_t *)opaque;

    visit_type_uint16(visitor, name, &code, errp);
}

static void gpai_input_set(Object *obj, Visitor *visitor, const char *name,
                           void *opaque, Error **errp)
{
    uint16_t code;

    if (!visit_type_uint16(visitor, name, &code, errp)) {
        return;
    }
    if (code > GPAI_SAMPLE_MASK) {
        error_setg(errp, "%s must be a 12-bit value", name);
        return;
    }
    *(uint16_t *)opaque = code;
}

static void gpai_realize(DeviceState *dev, Error **errp)
{
    ArtInChipGPAI *s = ARTINCHIP_GPAI(dev);

    if (!s->v22) {
        for (unsigned index = 0; index < GPAI_CHANNELS; index++) {
            g_autofree char *name = g_strdup_printf("channel%u-sample-code",
                                                  index);

            object_property_add(OBJECT(dev), name, "uint16", &uint16_type_info,
                                gpai_input_get, gpai_input_set, NULL,
                                &s->channels[index].input_code);
        }
    }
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
    ArtInChipGPAI *s = opaque;

    for (unsigned index = 0; index < gpai_channel_count(s); index++) {
        const GPAIChannel *channel = &s->channels[index];

        if (channel->count > gpai_fifo_depth(channel) ||
            channel->head >= GPAI_FIFO_DEPTH ||
            channel->input_code > GPAI_SAMPLE_MASK) {
            return -EINVAL;
        }
    }
    for (unsigned index = 0; index < gpai_channel_count(s); index++) {
        gpai_update_drq(&s->channels[index]);
    }
    gpai_update_irq(s);
    return 0;
}

static int gpai_pre_load(void *opaque)
{
    ArtInChipGPAI *s = opaque;

    if (s->v22) {
        return 0;
    }
    for (unsigned index = 0; index < GPAI_CHANNELS; index++) {
        GPAIChannel *channel = &s->channels[index];

        channel->head = 0;
        channel->alarm_state = 0;
        channel->high_threshold = 0;
        channel->low_threshold = 0;
        channel->alarm_control = 0;
        channel->input_code = GPAI_SAMPLE;
        for (unsigned pos = 0; pos < GPAI_FIFO_DEPTH; pos++) {
            channel->samples[pos] = GPAI_SAMPLE;
        }
    }
    return 0;
}

static const VMStateDescription vmstate_gpai_channel_v10 = {
    .name = "artinchip-gpai/channel-v10",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(head, GPAIChannel),
        VMSTATE_UINT8(alarm_state, GPAIChannel),
        VMSTATE_UINT32(high_threshold, GPAIChannel),
        VMSTATE_UINT32(low_threshold, GPAIChannel),
        VMSTATE_UINT32(alarm_control, GPAIChannel),
        VMSTATE_UINT16(input_code, GPAIChannel),
        VMSTATE_UINT16_ARRAY(samples, GPAIChannel, GPAI_FIFO_DEPTH),
        VMSTATE_END_OF_LIST()
    },
};

static bool gpai_v10_needed(void *opaque)
{
    return !ARTINCHIP_GPAI(opaque)->v22;
}

static const VMStateDescription vmstate_gpai_v10 = {
    .name = TYPE_ARTINCHIP_GPAI "/v10",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = gpai_v10_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT_SUB_ARRAY(channels, ArtInChipGPAI, 0, GPAI_CHANNELS, 1,
                                 vmstate_gpai_channel_v10, GPAIChannel),
        VMSTATE_END_OF_LIST()
    },
};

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
    .pre_load = gpai_pre_load,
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
        &vmstate_gpai_v10, &vmstate_gpai_v22, NULL,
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
    dc->realize = gpai_realize;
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
