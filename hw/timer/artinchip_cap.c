/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/timer.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/sysbus.h"
#include "hw/timer/artinchip_cap.h"
#include "migration/vmstate.h"

#define CAP_STRIDE        0x100
#define CAP_COUNT         0x00
#define CAP_PHASE         0x04
#define CAP_LATCH0        0x08
#define CAP_LATCH3        0x14
#define CAP_CONF1         0x18
#define CAP_CONF2         0x1c
#define CAP_INT_ENABLE    0x20
#define CAP_FLAGS         0x24
#define CAP_CLEAR         0x28
#define CAP_FORCE         0x2c
#define CAP_SOURCE        0x34
#define CAP_VERSION       0xfc

#define CAP_GLOBAL_IRQ    0x0c
#define CAP_GLOBAL_CLOCK  0x24
#define CAP_GLOBAL_RESET  0x34
#define CAP_CHANNEL_MASK  MAKE_64BIT_MASK(0, ARTINCHIP_CAP_CHANNELS)
#define CAP_EVENT_FLAGS   0x1e
#define CAP_LATCH_ENABLE  BIT(8)
#define CAP_PWM_MODE      BIT(9)
#define CAP_SW_SYNC       BIT(8)
#define CAP_SYNC_ENABLE   BIT(5)
#define CAP_COUNT_ENABLE  BIT(4)
#define CAP_EVENT_RESET   BIT(3)
#define CAP_ONE_SHOT      BIT(0)

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipCAPState, ARTINCHIP_CAP)

typedef struct ArtInChipCAPChannel {
    int64_t epoch;
    uint32_t count;
    uint32_t phase;
    uint32_t latch[4];
    uint16_t conf1;
    uint16_t conf2;
    uint8_t enable;
    uint8_t flags;
    uint8_t source;
    uint8_t next_event;
    uint8_t edges;
    bool divided_level;
    bool stopped;
} ArtInChipCAPChannel;

struct ArtInChipCAPState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    MemoryRegion global;
    MemoryRegion global_regs;
    MemoryRegion global_alias[3];
    Clock *clock;
    qemu_irq irq;
    uint16_t epwm_levels;
    uint8_t pin_levels;
    uint8_t enabled;
    uint8_t released;
    ArtInChipCAPChannel channels[ARTINCHIP_CAP_CHANNELS];
};

static bool cap_running(ArtInChipCAPState *s, unsigned index)
{
    return clock_is_enabled(s->clock) &&
           (s->enabled & s->released & BIT(index)) &&
           (s->channels[index].conf2 & CAP_COUNT_ENABLE);
}

static uint32_t cap_count(ArtInChipCAPState *s, unsigned index, int64_t now)
{
    ArtInChipCAPChannel *channel = &s->channels[index];

    if (!cap_running(s, index) || now <= channel->epoch) {
        return channel->count;
    }
    return channel->count + clock_ns_to_ticks(s->clock, now - channel->epoch);
}

static void cap_snapshot(ArtInChipCAPState *s)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    for (unsigned index = 0; index < ARTINCHIP_CAP_CHANNELS; index++) {
        ArtInChipCAPChannel *channel = &s->channels[index];

        channel->count = cap_count(s, index, now);
        channel->epoch = now;
    }
}

static unsigned cap_irq_status(ArtInChipCAPState *s)
{
    unsigned pending = 0;

    for (unsigned index = 0; index < ARTINCHIP_CAP_CHANNELS; index++) {
        ArtInChipCAPChannel *channel = &s->channels[index];

        if (channel->flags & channel->enable) {
            pending |= BIT(index);
        }
    }
    return pending & s->enabled & s->released;
}

static void cap_update_irq(ArtInChipCAPState *s)
{
    qemu_set_irq(s->irq, clock_is_enabled(s->clock) && cap_irq_status(s));
}

static void cap_clock_change(void *opaque, ClockEvent event)
{
    ArtInChipCAPState *s = opaque;

    if (event == ClockPreUpdate) {
        cap_snapshot(s);
    } else {
        cap_update_irq(s);
    }
}

static void cap_input(ArtInChipCAPState *s, unsigned index, bool level)
{
    ArtInChipCAPChannel *channel = &s->channels[index];
    unsigned divisor = extract32(channel->conf1, 9, 5) * 2;
    unsigned event = channel->next_event;
    int64_t now;

    if (!cap_running(s, index) || channel->stopped ||
        (channel->conf2 & CAP_PWM_MODE)) {
        return;
    }
    if (divisor) {
        if (++channel->edges < divisor) {
            return;
        }
        channel->edges = 0;
        channel->divided_level = !channel->divided_level;
        level = channel->divided_level;
    }
    if (level == !!(channel->conf1 & BIT(event * 2))) {
        return;
    }
    now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    if (channel->conf1 & CAP_LATCH_ENABLE) {
        channel->latch[event] = cap_count(s, index, now);
    }
    if (channel->conf1 & BIT(event * 2 + 1)) {
        channel->count = 0;
        channel->epoch = now;
    }
    channel->flags |= BIT(event + 1);
    channel->next_event = (event + 1) % ARRAY_SIZE(channel->latch);
    channel->stopped = (channel->conf2 & CAP_ONE_SHOT) &&
                       event == extract32(channel->conf2, 1, 2);
    cap_update_irq(s);
}

static void cap_pin_input(void *opaque, int index, int level)
{
    ArtInChipCAPState *s = opaque;
    bool changed = !!(s->pin_levels & BIT(index)) != !!level;

    s->pin_levels = deposit32(s->pin_levels, index, 1, !!level);
    if (changed && !s->channels[index].source) {
        cap_input(s, index, level);
    }
}

static void cap_epwm_input(void *opaque, int input, int level)
{
    ArtInChipCAPState *s = opaque;
    unsigned source = input / 2 + 1 + (input % 2) * 0x10;
    bool changed = !!(s->epwm_levels & BIT(input)) != !!level;

    s->epwm_levels = deposit32(s->epwm_levels, input, 1, !!level);
    if (!changed) {
        return;
    }
    for (unsigned index = 0; index < ARTINCHIP_CAP_CHANNELS; index++) {
        if (s->channels[index].source == source) {
            cap_input(s, index, level);
        }
    }
}

static uint64_t cap_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipCAPState *s = opaque;
    unsigned index = offset / CAP_STRIDE;
    ArtInChipCAPChannel *channel;

    if (!clock_is_enabled(s->clock) || index >= ARTINCHIP_CAP_CHANNELS ||
        !(s->released & BIT(index))) {
        return 0;
    }
    channel = &s->channels[index];
    switch (offset % CAP_STRIDE) {
    case CAP_COUNT:
        return cap_count(s, index, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    case CAP_PHASE:
        return channel->phase;
    case CAP_LATCH0 ... CAP_LATCH3:
        return channel->latch[(offset % CAP_STRIDE - CAP_LATCH0) / 4];
    case CAP_CONF1:
        return channel->conf1;
    case CAP_CONF2:
        return channel->conf2;
    case CAP_INT_ENABLE:
        return channel->enable;
    case CAP_FLAGS:
        return channel->flags | !!(cap_irq_status(s) & BIT(index));
    case CAP_SOURCE:
        return channel->source | (channel->next_event << 16);
    case CAP_VERSION:
        return 0x230;
    default:
        return 0;
    }
}

static void cap_write(void *opaque, hwaddr offset, uint64_t value,
                      unsigned size)
{
    ArtInChipCAPState *s = opaque;
    unsigned index = offset / CAP_STRIDE;
    ArtInChipCAPChannel *channel;

    if (!clock_is_enabled(s->clock) || index >= ARTINCHIP_CAP_CHANNELS ||
        !(s->released & BIT(index))) {
        return;
    }
    channel = &s->channels[index];
    switch (offset % CAP_STRIDE) {
    case CAP_COUNT:
        channel->count = value;
        channel->epoch = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        break;
    case CAP_PHASE:
        channel->phase = value;
        break;
    case CAP_CONF1:
        if ((channel->conf1 ^ value) & MAKE_64BIT_MASK(9, 5)) {
            channel->edges = 0;
        }
        channel->conf1 = value;
        break;
    case CAP_CONF2:
        cap_snapshot(s);
        channel->conf2 = value & (0xfff & ~(CAP_SW_SYNC | CAP_EVENT_RESET));
        if (value & CAP_EVENT_RESET) {
            channel->stopped = false;
            channel->next_event = 0;
        }
        if ((value & (CAP_SW_SYNC | CAP_SYNC_ENABLE)) ==
            (CAP_SW_SYNC | CAP_SYNC_ENABLE)) {
            channel->count = channel->phase;
        }
        break;
    case CAP_INT_ENABLE:
        channel->enable = value & CAP_EVENT_FLAGS;
        break;
    case CAP_CLEAR:
        channel->flags &= ~value;
        break;
    case CAP_FORCE:
        channel->flags |= value & CAP_EVENT_FLAGS;
        break;
    case CAP_SOURCE:
        channel->source = value;
        channel->edges = 0;
        break;
    }
    cap_update_irq(s);
}

static uint64_t cap_global_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipCAPState *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return 0;
    }
    switch (offset) {
    case CAP_GLOBAL_IRQ:
        return cap_irq_status(s);
    case CAP_GLOBAL_CLOCK:
        return s->enabled;
    case CAP_GLOBAL_RESET:
        return s->released;
    default:
        return 0;
    }
}

static void cap_global_write(void *opaque, hwaddr offset, uint64_t value,
                             unsigned size)
{
    ArtInChipCAPState *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    if (offset == CAP_GLOBAL_CLOCK) {
        cap_snapshot(s);
        s->enabled = value & CAP_CHANNEL_MASK;
    } else if (offset == CAP_GLOBAL_RESET) {
        cap_snapshot(s);
        s->released = value & CAP_CHANNEL_MASK;
        for (unsigned index = 0; index < ARTINCHIP_CAP_CHANNELS; index++) {
            if (!(s->released & BIT(index))) {
                memset(&s->channels[index], 0, sizeof(s->channels[index]));
            }
        }
    }
    cap_update_irq(s);
}

static const MemoryRegionOps cap_ops = {
    .read = cap_read,
    .write = cap_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static const MemoryRegionOps cap_global_ops = {
    .read = cap_global_read,
    .write = cap_global_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static void cap_reset(Object *obj, ResetType type)
{
    ArtInChipCAPState *s = ARTINCHIP_CAP(obj);

    memset(s->channels, 0, sizeof(s->channels));
    s->enabled = 0;
    s->released = CAP_CHANNEL_MASK;
    cap_update_irq(s);
}

static void cap_reset_in(void *opaque, int index, int level)
{
    if (level) {
        device_cold_reset(DEVICE(opaque));
    }
}

static void cap_init(Object *obj)
{
    static const hwaddr global_offsets[] = {
        CAP_GLOBAL_IRQ, CAP_GLOBAL_CLOCK, CAP_GLOBAL_RESET,
    };
    ArtInChipCAPState *s = ARTINCHIP_CAP(obj);
    DeviceState *dev = DEVICE(obj);
    SysBusDevice *busdev = SYS_BUS_DEVICE(obj);

    s->clock = qdev_init_clock_in(dev, "clock", cap_clock_change, s,
                                 ClockPreUpdate | ClockUpdate);
    qdev_init_gpio_in_named(dev, cap_reset_in, "reset", 1);
    qdev_init_gpio_in_named(dev, cap_pin_input, "capture-in",
                           ARTINCHIP_CAP_CHANNELS);
    qdev_init_gpio_in_named(dev, cap_epwm_input, "epwm-in",
                           ARTINCHIP_CAP_EPWM_INPUTS);
    memory_region_init_io(&s->mmio, obj, &cap_ops, s, "artinchip-cap", 0x600);
    memory_region_init(&s->global, obj, "artinchip-cap-global", 0x1000);
    memory_region_init_io(&s->global_regs, obj, &cap_global_ops, s,
                          "artinchip-cap-global-regs", 0x1000);
    for (unsigned index = 0; index < ARRAY_SIZE(global_offsets); index++) {
        hwaddr offset = global_offsets[index];

        memory_region_init_alias(&s->global_alias[index], obj,
                                 "artinchip-cap-global-reg", &s->global_regs,
                                 offset, 4);
        memory_region_add_subregion(&s->global, offset,
                                    &s->global_alias[index]);
    }
    sysbus_init_mmio(busdev, &s->mmio);
    sysbus_init_mmio(busdev, &s->global);
    sysbus_init_irq(busdev, &s->irq);
}

static int cap_post_load(void *opaque, int version_id)
{
    ArtInChipCAPState *s = opaque;

    for (unsigned index = 0; index < ARTINCHIP_CAP_CHANNELS; index++) {
        if (s->channels[index].next_event >= 4) {
            return -EINVAL;
        }
    }
    cap_update_irq(s);
    return 0;
}

static const VMStateDescription vmstate_cap_channel = {
    .name = TYPE_ARTINCHIP_CAP "/channel",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_INT64(epoch, ArtInChipCAPChannel),
        VMSTATE_UINT32(count, ArtInChipCAPChannel),
        VMSTATE_UINT32(phase, ArtInChipCAPChannel),
        VMSTATE_UINT32_ARRAY(latch, ArtInChipCAPChannel, 4),
        VMSTATE_UINT16(conf1, ArtInChipCAPChannel),
        VMSTATE_UINT16(conf2, ArtInChipCAPChannel),
        VMSTATE_UINT8(enable, ArtInChipCAPChannel),
        VMSTATE_UINT8(flags, ArtInChipCAPChannel),
        VMSTATE_UINT8(source, ArtInChipCAPChannel),
        VMSTATE_UINT8(next_event, ArtInChipCAPChannel),
        VMSTATE_UINT8(edges, ArtInChipCAPChannel),
        VMSTATE_BOOL(divided_level, ArtInChipCAPChannel),
        VMSTATE_BOOL(stopped, ArtInChipCAPChannel),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_cap = {
    .name = TYPE_ARTINCHIP_CAP,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = cap_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT16(epwm_levels, ArtInChipCAPState),
        VMSTATE_UINT8(pin_levels, ArtInChipCAPState),
        VMSTATE_UINT8(enabled, ArtInChipCAPState),
        VMSTATE_UINT8(released, ArtInChipCAPState),
        VMSTATE_STRUCT_ARRAY(channels, ArtInChipCAPState,
                             ARTINCHIP_CAP_CHANNELS, 1,
                             vmstate_cap_channel, ArtInChipCAPChannel),
        VMSTATE_END_OF_LIST()
    },
};

static void cap_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->vmsd = &vmstate_cap;
    dc->user_creatable = false;
    RESETTABLE_CLASS(klass)->phases.hold = cap_reset;
}

static const TypeInfo cap_types[] = {
    {
        .name = TYPE_ARTINCHIP_CAP,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipCAPState),
        .instance_init = cap_init,
        .class_init = cap_class_init,
    },
};

DEFINE_TYPES(cap_types)
