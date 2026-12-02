/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/timer/artinchip_cap.h"
#include "migration/vmstate.h"
#include "qapi/error.h"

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
#define CAP_IN_FLT        0x30
#define CAP_SOURCE        0x34
#define CAP_VERSION       0xfc

#define CAP_GLOBAL_IRQ    0x0c
#define CAP_GLOBAL_CLOCK  0x24
#define CAP_GLOBAL_RESET  0x34
#define CAP_V11_CHANNELS  6
#define CAP_V11_EPWM_INPUTS 24
#define CAP_V12_CHANNELS  2
#define CAP_EVENT_FLAGS   0x1e
#define CAP_OVERFLOW_FLAG BIT(5)
#define CAP_PERIOD_FLAG   BIT(6)
#define CAP_COMPARE_FLAG  BIT(7)
#define CAP_TIMER_FLAGS   (CAP_OVERFLOW_FLAG | CAP_PERIOD_FLAG | CAP_COMPARE_FLAG)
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

typedef struct ArtInChipCAPFilter {
    ArtInChipCAPState *owner;
    unsigned index;
    QEMUTimer timer;
    QEMUTimer counter_timer;
    uint8_t counter_flags;
    uint32_t fraction;
    uint16_t config;
    uint16_t phase;
    uint8_t pre_samples;
    uint8_t samples;
    bool pre_level;
    bool first_level;
    bool mixed;
    bool level;
} ArtInChipCAPFilter;

struct ArtInChipCAPState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    MemoryRegion global;
    MemoryRegion global_regs;
    MemoryRegion global_alias[3];
    Clock *clock;
    Clock *bus_clock;
    bool v10;
    bool v11;
    bool v12;
    qemu_irq irq[CAP_V12_CHANNELS];
    uint16_t epwm_levels;
    uint8_t epwm_high_levels;
    uint8_t pin_levels;
    uint8_t enabled;
    uint8_t released;
    uint8_t shadow_pending[CAP_V11_CHANNELS];
    ArtInChipCAPChannel channels[CAP_V11_CHANNELS];
    ArtInChipCAPFilter filters[CAP_V11_CHANNELS];
};

static unsigned cap_channel_count(const ArtInChipCAPState *s)
{
    if (s->v11) {
        return CAP_V11_CHANNELS;
    }
    if (s->v12) {
        return CAP_V12_CHANNELS;
    }
    return ARTINCHIP_CAP_CHANNELS;
}

static uint8_t cap_channel_mask(const ArtInChipCAPState *s)
{
    return MAKE_64BIT_MASK(0, cap_channel_count(s));
}

static bool cap_has_separate_bus_clock(const ArtInChipCAPState *s)
{
    return s->v10 || s->v11;
}

static bool cap_bus_enabled(ArtInChipCAPState *s)
{
    return clock_is_enabled(cap_has_separate_bus_clock(s) ? s->bus_clock :
                            s->clock);
}

static bool cap_running(ArtInChipCAPState *s, unsigned index)
{
    return clock_is_enabled(s->clock) &&
           (s->enabled & s->released & BIT(index)) &&
           (s->channels[index].conf2 & CAP_COUNT_ENABLE);
}

static bool cap_raw_level(ArtInChipCAPState *s, unsigned index)
{
    unsigned source = s->channels[index].source;
    unsigned channels = (s->v11 ? CAP_V11_EPWM_INPUTS :
                         ARTINCHIP_CAP_EPWM_INPUTS) / 2;
    uint32_t levels = s->epwm_levels | ((uint32_t)s->epwm_high_levels << 16);

    if (!source) {
        return s->pin_levels & BIT(index);
    }
    if (source >= 0x11 && source < 0x11 + channels) {
        return levels & BIT(2 * (source - 0x11) + 1);
    }
    if (source <= channels) {
        return levels & BIT(2 * (source - 1));
    }
    return false;
}

static void cap_filter_reset(ArtInChipCAPState *s, unsigned index)
{
    ArtInChipCAPFilter *filter = &s->filters[index];

    timer_del(&filter->timer);
    filter->fraction = 0;
    filter->phase = 0;
    filter->pre_samples = 0;
    filter->samples = 0;
    filter->mixed = false;
    filter->first_level = false;
    filter->level = cap_raw_level(s, index);
    filter->pre_level = filter->level;
}

static void cap_load_shadows(ArtInChipCAPState *s, unsigned index, int64_t now)
{
    ArtInChipCAPChannel *channel = &s->channels[index];
    uint32_t period = channel->latch[0];
    uint64_t ticks, delay;

    if (!s->shadow_pending[index] || !period || !cap_running(s, index)) {
        return;
    }
    ticks = period - channel->count % period;
    if (now <= channel->epoch ||
        clock_ns_to_ticks(s->clock, now - channel->epoch) < ticks) {
        return;
    }
    delay = clock_ticks_to_ns(s->clock, ticks);
    channel->epoch += delay + (clock_ns_to_ticks(s->clock, delay) < ticks);
    channel->count = 0;
    channel->flags |= CAP_PERIOD_FLAG;
    for (unsigned reg = 0; reg < 2; reg++) {
        if (s->shadow_pending[index] & BIT(reg)) {
            channel->latch[reg] = channel->latch[reg + 2];
        }
    }
    s->shadow_pending[index] = 0;
}

static uint32_t cap_count(ArtInChipCAPState *s, unsigned index, int64_t now)
{
    ArtInChipCAPChannel *channel = &s->channels[index];
    uint64_t count;

    count = channel->count;
    if (cap_running(s, index) && now > channel->epoch) {
        count += clock_ns_to_ticks(s->clock, now - channel->epoch);
    }
    if ((channel->conf2 & CAP_PWM_MODE) && channel->latch[0]) {
        return count % channel->latch[0];
    }
    return count;
}

static void cap_snapshot(ArtInChipCAPState *s)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    for (unsigned index = 0; index < cap_channel_count(s); index++) {
        ArtInChipCAPChannel *channel = &s->channels[index];

        cap_load_shadows(s, index, now);
        channel->count = cap_count(s, index, now);
        channel->epoch = now;
    }
}

static unsigned cap_irq_status(ArtInChipCAPState *s)
{
    unsigned pending = 0;

    for (unsigned index = 0; index < cap_channel_count(s); index++) {
        ArtInChipCAPChannel *channel = &s->channels[index];

        if (channel->flags & channel->enable) {
            pending |= BIT(index);
        }
    }
    return pending & s->enabled & s->released;
}

static void cap_update_irq(ArtInChipCAPState *s)
{
    unsigned pending = clock_is_enabled(s->clock) ? cap_irq_status(s) : 0;

    if (s->v12) {
        for (unsigned index = 0; index < CAP_V12_CHANNELS; index++) {
            qemu_set_irq(s->irq[index], !!(pending & BIT(index)));
        }
    } else {
        qemu_set_irq(s->irq[0], !!pending);
    }
}

static uint64_t cap_next_counter_event(ArtInChipCAPState *s, unsigned index,
                                       int64_t now, unsigned *flags)
{
    ArtInChipCAPChannel *channel = &s->channels[index];
    uint64_t period = channel->latch[0];
    uint32_t compare = channel->latch[1];
    uint32_t count = cap_count(s, index, now);
    uint64_t ticks = UINT64_MAX;

    *flags = 0;
    if (!(channel->conf2 & CAP_PWM_MODE) || !period) {
        if (!(channel->flags & CAP_OVERFLOW_FLAG)) {
            *flags = CAP_OVERFLOW_FLAG;
            return BIT_ULL(32) - count;
        }
        return ticks;
    }
    count %= period;
    if (!(channel->flags & CAP_PERIOD_FLAG) || s->shadow_pending[index]) {
        ticks = period - count;
        *flags = CAP_PERIOD_FLAG;
    }
    if (compare < period && !(channel->flags & CAP_COMPARE_FLAG)) {
        uint64_t until = compare > count ? compare - count :
                         period - count + compare;

        if (until <= ticks) {
            *flags = (until == ticks ? *flags : 0) | CAP_COMPARE_FLAG;
            ticks = until;
        }
    }
    return ticks;
}

static void cap_counter_schedule(ArtInChipCAPState *s, unsigned index)
{
    ArtInChipCAPChannel *channel = &s->channels[index];
    QEMUTimer *timer = &s->filters[index].counter_timer;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint64_t ticks, delay;
    unsigned flags;

    timer_del(timer);
    if (!cap_running(s, index)) {
        return;
    }
    ticks = cap_next_counter_event(s, index, now, &flags);
    if (!flags) {
        return;
    }
    s->filters[index].counter_flags = flags;
    ticks += clock_ns_to_ticks(s->clock, MAX(0, now - channel->epoch));
    delay = clock_ticks_to_ns(s->clock, ticks);
    if (clock_ns_to_ticks(s->clock, delay) < ticks) {
        delay++;
    }
    timer_mod(timer, channel->epoch + delay);
}

static void cap_counter_tick(void *opaque)
{
    ArtInChipCAPFilter *filter = opaque;
    ArtInChipCAPState *s = filter->owner;
    unsigned index = filter->index;
    ArtInChipCAPChannel *channel = &s->channels[index];

    if (!cap_running(s, index)) {
        return;
    }
    channel->flags |= filter->counter_flags;
    cap_load_shadows(s, index, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    cap_counter_schedule(s, index);
    cap_update_irq(s);
}

static void cap_clock_change(void *opaque, ClockEvent event)
{
    ArtInChipCAPState *s = opaque;

    if (event == ClockPreUpdate) {
        cap_snapshot(s);
    } else {
        for (unsigned index = 0; index < cap_channel_count(s); index++) {
            cap_filter_reset(s, index);
            cap_counter_schedule(s, index);
        }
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
        cap_counter_schedule(s, index);
    }
    channel->flags |= BIT(event + 1);
    channel->next_event = (event + 1) % ARRAY_SIZE(channel->latch);
    channel->stopped = (channel->conf2 & CAP_ONE_SHOT) &&
                       event == extract32(channel->conf2, 1, 2);
    cap_update_irq(s);
}

static void cap_filter_schedule(ArtInChipCAPFilter *filter, unsigned ticks)
{
    ArtInChipCAPState *s = filter->owner;
    uint64_t delay = clock_ticks_to_ns(s->clock, ticks);
    uint32_t fraction = clock_get(s->clock) * ticks;

    filter->fraction += fraction;
    delay += filter->fraction < fraction;
    timer_mod(&filter->timer,
              qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + MAX(1, delay));
}

static unsigned cap_filter_period(uint16_t config)
{
    return MAX(1, extract32(config, 8, 8) * 2);
}

static void cap_filter_tick(void *opaque)
{
    ArtInChipCAPFilter *filter = opaque;
    ArtInChipCAPState *s = filter->owner;
    unsigned index = filter->index;
    uint16_t config = filter->config;
    unsigned pre = extract32(config, 4, 4);
    unsigned main = extract32(config, 0, 4);
    unsigned period = cap_filter_period(config);
    bool raw = cap_raw_level(s, index);
    bool level = filter->level;

    if (!pre || (raw != filter->pre_level && ++filter->pre_samples == pre)) {
        filter->pre_level = raw;
    }
    if (raw == filter->pre_level) {
        filter->pre_samples = 0;
    }

    if (!main) {
        level = filter->pre_level;
    } else if (!pre || ++filter->phase == period) {
        filter->phase = 0;
        if (!filter->samples) {
            filter->first_level = filter->pre_level;
        }
        filter->mixed |= filter->first_level != filter->pre_level;
        if (++filter->samples == main) {
            if (!filter->mixed) {
                level = filter->first_level;
            }
            filter->samples = 0;
            filter->mixed = false;
        }
    }

    if (level != filter->level) {
        filter->level = level;
        cap_input(s, index, level);
    }
    if (raw != filter->pre_level || filter->pre_level != filter->level ||
        filter->samples) {
        cap_filter_schedule(filter, pre ? 1 : period);
    } else {
        filter->phase = 0;
        filter->fraction = 0;
    }
}

static void cap_signal_changed(ArtInChipCAPState *s, unsigned index, bool level)
{
    ArtInChipCAPChannel *channel = &s->channels[index];
    ArtInChipCAPFilter *filter = &s->filters[index];
    uint16_t config = filter->config;

    if (!cap_running(s, index) || (channel->conf2 & CAP_PWM_MODE)) {
        return;
    }
    if (!(config & 0xff)) {
        cap_input(s, index, level);
    } else if (!timer_pending(&filter->timer)) {
        cap_filter_schedule(filter, (config & 0xf0) ? 1 :
                           cap_filter_period(config));
    }
}

static void cap_pin_input(void *opaque, int index, int level)
{
    ArtInChipCAPState *s = opaque;
    bool changed = !!(s->pin_levels & BIT(index)) != !!level;

    s->pin_levels = deposit32(s->pin_levels, index, 1, !!level);
    if (changed && !s->channels[index].source) {
        cap_signal_changed(s, index, level);
    }
}

static void cap_epwm_input(void *opaque, int input, int level)
{
    ArtInChipCAPState *s = opaque;
    unsigned source = input / 2 + 1 + (input % 2) * 0x10;
    bool changed;

    if (input < 16) {
        changed = !!(s->epwm_levels & BIT(input)) != !!level;
        s->epwm_levels = deposit32(s->epwm_levels, input, 1, !!level);
    } else {
        unsigned high = input - 16;

        changed = !!(s->epwm_high_levels & BIT(high)) != !!level;
        s->epwm_high_levels = deposit32(s->epwm_high_levels, high, 1, !!level);
    }
    if (!changed) {
        return;
    }
    for (unsigned index = 0; index < cap_channel_count(s); index++) {
        if (s->channels[index].source == source) {
            cap_signal_changed(s, index, level);
        }
    }
}

static uint64_t cap_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipCAPState *s = opaque;
    unsigned index = offset / CAP_STRIDE;
    ArtInChipCAPChannel *channel;

    if (!cap_bus_enabled(s) || index >= cap_channel_count(s) ||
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
    case CAP_IN_FLT:
        return s->filters[index].config;
    case CAP_SOURCE:
        return channel->source |
               (s->v10 || s->v11 || s->v12 ? 0 : channel->next_event << 16);
    case CAP_VERSION:
        if (s->v12) {
            qemu_log_mask(LOG_UNIMP, "artinchip-cap: v1.2 version value unknown\n");
            return 0;
        }
        return s->v10 || s->v11 ? 0x100 : 0x230;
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

    if (!cap_bus_enabled(s) || index >= cap_channel_count(s) ||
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
    case CAP_LATCH0 ... CAP_LATCH3:
        if (channel->conf2 & CAP_PWM_MODE) {
            unsigned reg = (offset % CAP_STRIDE - CAP_LATCH0) / 4;
            int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

            cap_load_shadows(s, index, now);
            if (!reg) {
                channel->count = cap_count(s, index, now);
                channel->epoch = now;
            }
            channel->latch[reg] = value;
            if (reg >= 2) {
                s->shadow_pending[index] |= BIT(reg - 2);
            }
        }
        break;
    case CAP_CONF1:
        if ((channel->conf1 ^ value) & MAKE_64BIT_MASK(9, 5)) {
            channel->edges = 0;
        }
        channel->conf1 = value;
        break;
    case CAP_CONF2:
        cap_snapshot(s);
        if ((channel->conf2 ^ value) & (CAP_COUNT_ENABLE | CAP_PWM_MODE)) {
            cap_filter_reset(s, index);
        }
        channel->conf2 = value & (0xfff & ~(CAP_SW_SYNC | CAP_EVENT_RESET));
        if (!(value & CAP_PWM_MODE)) {
            s->shadow_pending[index] = 0;
        }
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
        channel->enable = value & (CAP_EVENT_FLAGS | CAP_TIMER_FLAGS);
        break;
    case CAP_CLEAR:
        channel->flags &= ~value;
        break;
    case CAP_FORCE:
        channel->flags |= value & (CAP_EVENT_FLAGS | CAP_TIMER_FLAGS);
        break;
    case CAP_IN_FLT:
        if (s->filters[index].config != (uint16_t)value) {
            s->filters[index].config = value;
            cap_filter_reset(s, index);
        }
        break;
    case CAP_SOURCE:
        channel->source = s->v10 || s->v11 || s->v12 ? value & 0x1f : value;
        channel->edges = 0;
        cap_filter_reset(s, index);
        break;
    }
    cap_counter_schedule(s, index);
    cap_update_irq(s);
}

static void cap_set_enabled(ArtInChipCAPState *s, uint8_t enabled)
{
    if (s->enabled == enabled) {
        return;
    }
    cap_snapshot(s);
    for (unsigned index = 0; index < cap_channel_count(s); index++) {
        if ((s->enabled ^ enabled) & BIT(index)) {
            cap_filter_reset(s, index);
        }
    }
    s->enabled = enabled;
    for (unsigned index = 0; index < cap_channel_count(s); index++) {
        cap_counter_schedule(s, index);
    }
    cap_update_irq(s);
}

static void cap_clock_enable(void *opaque, int index, int level)
{
    ArtInChipCAPState *s = opaque;

    cap_set_enabled(s, deposit32(s->enabled, index, 1, !!level));
}

static uint64_t cap_global_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipCAPState *s = opaque;

    if (!cap_bus_enabled(s)) {
        return 0;
    }
    switch (offset) {
    case CAP_GLOBAL_IRQ:
        return cap_irq_status(s);
    case CAP_GLOBAL_CLOCK:
        return s->v10 ? 0 : s->enabled;
    case CAP_GLOBAL_RESET:
        return s->v10 ? 0 : s->released;
    default:
        return 0;
    }
}

static void cap_global_write(void *opaque, hwaddr offset, uint64_t value,
                             unsigned size)
{
    ArtInChipCAPState *s = opaque;

    if (!cap_bus_enabled(s) || s->v10) {
        return;
    }
    if (offset == CAP_GLOBAL_CLOCK) {
        cap_set_enabled(s, value & cap_channel_mask(s));
        return;
    } else if (offset == CAP_GLOBAL_RESET) {
        cap_snapshot(s);
        s->released = value & cap_channel_mask(s);
        for (unsigned index = 0; index < cap_channel_count(s); index++) {
            if (!(s->released & BIT(index))) {
                memset(&s->channels[index], 0, sizeof(s->channels[index]));
                s->shadow_pending[index] = 0;
                s->filters[index].config = 0;
                cap_filter_reset(s, index);
                timer_del(&s->filters[index].counter_timer);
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
    memset(s->shadow_pending, 0, sizeof(s->shadow_pending));
    for (unsigned index = 0; index < cap_channel_count(s); index++) {
        s->filters[index].config = 0;
        cap_filter_reset(s, index);
        timer_del(&s->filters[index].counter_timer);
    }
    s->enabled = 0;
    s->released = cap_channel_mask(s);
    cap_update_irq(s);
}

static void cap_reset_in(void *opaque, int index, int level)
{
    if (level) {
        device_cold_reset(DEVICE(opaque));
    }
}

static void cap_realize(DeviceState *dev, Error **errp)
{
    static const hwaddr global_offsets[] = {
        CAP_GLOBAL_IRQ, CAP_GLOBAL_CLOCK, CAP_GLOBAL_RESET,
    };
    ArtInChipCAPState *s = ARTINCHIP_CAP(dev);
    size_t count = s->v10 ? 1 : s->v11 || s->v12 ? 2 :
                               ARRAY_SIZE(global_offsets);

    if (s->v10 + s->v11 + s->v12 > 1) {
        error_setg(errp, "artinchip-cap: select a single hardware version");
        return;
    }

    qdev_init_gpio_in_named(dev, cap_clock_enable, "clock-enable",
                           cap_channel_count(s));
    qdev_init_gpio_in_named(dev, cap_pin_input, "capture-in",
                           cap_channel_count(s));
    qdev_init_gpio_in_named(dev, cap_epwm_input, "epwm-in", s->v11 ?
                           CAP_V11_EPWM_INPUTS : ARTINCHIP_CAP_EPWM_INPUTS);
    for (unsigned index = 0; index < (s->v12 ? CAP_V12_CHANNELS : 1); index++) {
        sysbus_init_irq(SYS_BUS_DEVICE(dev), &s->irq[index]);
    }
    if (s->v12) {
        memory_region_set_size(&s->mmio, CAP_V12_CHANNELS * CAP_STRIDE);
    }

    for (unsigned index = 0; index < count; index++) {
        hwaddr offset = global_offsets[index];

        memory_region_init_alias(&s->global_alias[index], OBJECT(dev),
                                 "artinchip-cap-global-reg", &s->global_regs,
                                 offset, 4);
        memory_region_add_subregion(&s->global, offset,
                                    &s->global_alias[index]);
    }
}

static void cap_init(Object *obj)
{
    ArtInChipCAPState *s = ARTINCHIP_CAP(obj);
    DeviceState *dev = DEVICE(obj);
    SysBusDevice *busdev = SYS_BUS_DEVICE(obj);

    s->clock = qdev_init_clock_in(dev, "clock", cap_clock_change, s,
                                 ClockPreUpdate | ClockUpdate);
    s->bus_clock = qdev_init_clock_in(dev, "bus-clock", NULL, NULL, 0);
    for (unsigned index = 0; index < ARRAY_SIZE(s->filters); index++) {
        ArtInChipCAPFilter *filter = &s->filters[index];

        filter->owner = s;
        filter->index = index;
        timer_init_ns(&filter->timer, QEMU_CLOCK_VIRTUAL, cap_filter_tick,
                      filter);
        timer_init_ns(&filter->counter_timer, QEMU_CLOCK_VIRTUAL,
                      cap_counter_tick, filter);
    }
    qdev_init_gpio_in_named(dev, cap_reset_in, "reset", 1);
    memory_region_init_io(&s->mmio, obj, &cap_ops, s, "artinchip-cap", 0x600);
    memory_region_init(&s->global, obj, "artinchip-cap-global", 0x1000);
    memory_region_init_io(&s->global_regs, obj, &cap_global_ops, s,
                          "artinchip-cap-global-regs", 0x1000);
    sysbus_init_mmio(busdev, &s->mmio);
    sysbus_init_mmio(busdev, &s->global);
}

static void cap_finalize(Object *obj)
{
    ArtInChipCAPState *s = ARTINCHIP_CAP(obj);

    for (unsigned index = 0; index < ARRAY_SIZE(s->filters); index++) {
        timer_deinit(&s->filters[index].timer);
        timer_deinit(&s->filters[index].counter_timer);
    }
}

static int cap_post_load(void *opaque, int version_id)
{
    ArtInChipCAPState *s = opaque;

    for (unsigned index = 0; index < cap_channel_count(s); index++) {
        ArtInChipCAPFilter *filter = &s->filters[index];

        if (s->channels[index].next_event >= 4 || filter->phase >= 510 ||
            filter->samples >= 15 || filter->pre_samples >= 15 ||
            s->shadow_pending[index] > 3 ||
            (s->shadow_pending[index] &&
             !(s->channels[index].conf2 & CAP_PWM_MODE))) {
            return -EINVAL;
        }
        if (version_id == 1) {
            cap_filter_reset(s, index);
        }
        cap_load_shadows(s, index, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
        cap_counter_schedule(s, index);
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

static const VMStateDescription vmstate_cap_filter = {
    .name = TYPE_ARTINCHIP_CAP "/filter",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER(timer, ArtInChipCAPFilter),
        VMSTATE_UINT32(fraction, ArtInChipCAPFilter),
        VMSTATE_UINT16(config, ArtInChipCAPFilter),
        VMSTATE_UINT16(phase, ArtInChipCAPFilter),
        VMSTATE_UINT8(pre_samples, ArtInChipCAPFilter),
        VMSTATE_UINT8(samples, ArtInChipCAPFilter),
        VMSTATE_BOOL(pre_level, ArtInChipCAPFilter),
        VMSTATE_BOOL(first_level, ArtInChipCAPFilter),
        VMSTATE_BOOL(mixed, ArtInChipCAPFilter),
        VMSTATE_BOOL(level, ArtInChipCAPFilter),
        VMSTATE_END_OF_LIST()
    },
};

static bool cap_v10_needed(void *opaque)
{
    ArtInChipCAPState *s = opaque;

    return cap_has_separate_bus_clock(s);
}

static const VMStateDescription vmstate_cap_v10 = {
    .name = TYPE_ARTINCHIP_CAP "/v1.0",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = cap_v10_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_CLOCK(clock, ArtInChipCAPState),
        VMSTATE_CLOCK(bus_clock, ArtInChipCAPState),
        VMSTATE_END_OF_LIST()
    },
};

static bool cap_extra_channels_needed(void *opaque)
{
    ArtInChipCAPState *s = opaque;

    return s->v11;
}

static const VMStateDescription vmstate_cap_extra_channels = {
    .name = TYPE_ARTINCHIP_CAP "/extra-channels",
    .version_id = 2,
    .minimum_version_id = 1,
    .needed = cap_extra_channels_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT_SUB_ARRAY(channels, ArtInChipCAPState,
                                 ARTINCHIP_CAP_CHANNELS,
                                 CAP_V11_CHANNELS - ARTINCHIP_CAP_CHANNELS, 1,
                                 vmstate_cap_channel, ArtInChipCAPChannel),
        VMSTATE_STRUCT_SUB_ARRAY(filters, ArtInChipCAPState,
                                 ARTINCHIP_CAP_CHANNELS,
                                 CAP_V11_CHANNELS - ARTINCHIP_CAP_CHANNELS, 1,
                                 vmstate_cap_filter, ArtInChipCAPFilter),
        VMSTATE_UINT8_V(epwm_high_levels, ArtInChipCAPState, 2),
        VMSTATE_END_OF_LIST()
    },
};

static bool cap_v12_needed(void *opaque)
{
    ArtInChipCAPState *s = opaque;

    return s->v12;
}

static const VMStateDescription vmstate_cap_v12 = {
    .name = TYPE_ARTINCHIP_CAP "/v1.2",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = cap_v12_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_CLOCK(clock, ArtInChipCAPState),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_cap = {
    .name = TYPE_ARTINCHIP_CAP,
    .version_id = 3,
    .minimum_version_id = 1,
    .post_load = cap_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT16(epwm_levels, ArtInChipCAPState),
        VMSTATE_UINT8(pin_levels, ArtInChipCAPState),
        VMSTATE_UINT8(enabled, ArtInChipCAPState),
        VMSTATE_UINT8(released, ArtInChipCAPState),
        VMSTATE_UINT8_ARRAY_V(shadow_pending, ArtInChipCAPState,
                              CAP_V11_CHANNELS, 3),
        VMSTATE_STRUCT_SUB_ARRAY(channels, ArtInChipCAPState, 0,
                                 ARTINCHIP_CAP_CHANNELS, 1,
                                 vmstate_cap_channel, ArtInChipCAPChannel),
        VMSTATE_STRUCT_SUB_ARRAY(filters, ArtInChipCAPState, 0,
                                 ARTINCHIP_CAP_CHANNELS, 2,
                                 vmstate_cap_filter, ArtInChipCAPFilter),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_cap_v10,
        &vmstate_cap_extra_channels,
        &vmstate_cap_v12,
        NULL,
    },
};

static const Property cap_properties[] = {
    DEFINE_PROP_BOOL("v1-0", ArtInChipCAPState, v10, false),
    DEFINE_PROP_BOOL("v1-1", ArtInChipCAPState, v11, false),
    DEFINE_PROP_BOOL("v1-2", ArtInChipCAPState, v12, false),
};

static void cap_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->vmsd = &vmstate_cap;
    dc->realize = cap_realize;
    dc->user_creatable = false;
    device_class_set_props(dc, cap_properties);
    RESETTABLE_CLASS(klass)->phases.hold = cap_reset;
}

static const TypeInfo cap_types[] = {
    {
        .name = TYPE_ARTINCHIP_CAP,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipCAPState),
        .instance_init = cap_init,
        .instance_finalize = cap_finalize,
        .class_init = cap_class_init,
    },
};

DEFINE_TYPES(cap_types)
