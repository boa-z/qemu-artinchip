#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "hw/core/irq.h"
#include "hw/core/ptimer.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/timer/artinchip_cap.h"
#include "hw/timer/artinchip_epwm.h"
#include "migration/vmstate.h"

#define EPWM_CHANNELS 6
#define EPWM_STRIDE 0x100
#define EPWM_PRD 0x00
#define EPWM_PHASE 0x04
#define EPWM_COUNT 0x08
#define EPWM_CONFIG 0x0c
#define EPWM_COUNT_STATUS 0x10
#define EPWM_COMPARE_A 0x14
#define EPWM_COMPARE_B 0x18
#define EPWM_COMPARE_UPDATE 0x1c
#define EPWM_ACTION_A 0x20
#define EPWM_ACTION_B 0x24
#define EPWM_PROTECT 0x44
#define EPWM_EVENT_CONTROL 0x58
#define EPWM_EVENT_PRESCALE 0x5c
#define EPWM_EVENT_FLAGS 0x60
#define EPWM_EVENT_CLEAR 0x64
#define EPWM_EVENT_FORCE 0x68
#define EPWM_INT_FLAG BIT(0)
#define EPWM_D33X_INT_ENABLE BIT(4)
#define EPWM_EVENT_MASK (EPWM_INT_FLAG | BIT(2) | BIT(3))
#define EPWM_GLOBAL_INT_STATUS 0x04
#define EPWM_GLOBAL_ENABLE 0x14
#define EPWM_GLOBAL_CLOCK_V10 0x00
#define EPWM_GLOBAL_CLOCK 0x20
#define EPWM_GLOBAL_RESET 0x30
#define EPWM_PERIOD_DIRECT BIT(3)
#define EPWM_PHASE_ENABLE BIT(2)
#define EPWM_FORCE_SYNC BIT(6)
#define EPWM_PHASE_UP BIT(13)
#define EPWM_ACTION_DIRECT BIT(15)
#define EPWM_STOP_INITIAL BIT(21)
#define EPWM_STOP_RANGE BIT(22)
#define EPWM_MODE_MASK 3
#define EPWM_MODE_UP 0
#define EPWM_MODE_DOWN 1
#define EPWM_MODE_UP_DOWN 2
#define EPWM_MODE_STOP 3
#define EPWM_CONFIG_MASK (EPWM_STOP_INITIAL | EPWM_STOP_RANGE | 0x1f8b)
#define EPWM_DOWN_WRAP UINT32_MAX
#define EPWM_CHANNEL_MASK MAKE_64BIT_MASK(0, EPWM_CHANNELS)
#define EPWM_V10_CAP_CLOCK_SHIFT 16

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipEPWM, ARTINCHIP_EPWM)

typedef struct ArtInChipEPWMChannel {
    ArtInChipEPWM *parent;
    ptimer_state *timer;
    unsigned index;
    uint32_t config;
    uint16_t phase;
    uint32_t period;
    uint32_t compare[2];
    uint32_t compare_update;
    uint32_t action[2];
    uint32_t protect;
    uint16_t event_control;
    uint16_t event_prescale;
    uint8_t event_flags;
    uint32_t active_period;
    uint32_t active_compare[2];
    uint32_t active_action[2];
    uint32_t next_count;
    uint8_t levels;
    bool start_pending;
    bool descending;
} ArtInChipEPWMChannel;

struct ArtInChipEPWM {
    SysBusDevice parent_obj;
    MemoryRegion channels_mmio;
    MemoryRegion global_mmio;
    Clock *clock;
    Clock *bus_clock;
    ArtInChipEPWMChannel channels[EPWM_CHANNELS];
    qemu_irq pwm[EPWM_CHANNELS * 2];
    qemu_irq adc_trigger[2];
    qemu_irq cap_clock[ARTINCHIP_CAP_CHANNELS];
    qemu_irq irq;
    uint32_t global_enable;
    uint32_t global_clock;
    uint32_t global_reset;
    bool v10;
};

static bool epwm_bus_enabled(ArtInChipEPWM *s)
{
    return clock_is_enabled(s->v10 ? s->bus_clock : s->clock);
}

static bool epwm_running(ArtInChipEPWMChannel *channel)
{
    ArtInChipEPWM *s = channel->parent;

    return clock_is_enabled(s->clock) && s->global_enable &&
           (s->global_clock & s->global_reset & BIT(channel->index)) &&
           (channel->config & EPWM_MODE_MASK) != EPWM_MODE_STOP;
}

static void epwm_drive(ArtInChipEPWMChannel *channel)
{
    ArtInChipEPWM *s = channel->parent;
    bool initial = (channel->config & EPWM_MODE_MASK) == EPWM_MODE_STOP &&
                   (channel->config & EPWM_STOP_INITIAL);

    for (unsigned output = 0; output < 2; output++) {
        bool level = initial ?
                     extract32(channel->protect, 16 + output * 2, 2) == 1 :
                     (channel->levels & BIT(output)) != 0;

        qemu_set_irq(s->pwm[channel->index * 2 + output], level);
    }
}

static uint32_t epwm_count(ArtInChipEPWMChannel *channel)
{
    uint32_t remaining = ptimer_get_count(channel->timer);

    return channel->descending ? channel->next_count + remaining :
                                 channel->next_count - remaining;
}

static void epwm_latch(ArtInChipEPWMChannel *channel)
{
    channel->active_period = channel->period;
    for (unsigned output = 0; output < 2; output++) {
        channel->active_compare[output] = channel->compare[output];
        channel->active_action[output] = channel->action[output];
    }
    channel->compare_update &= 0xc0;
}

static void epwm_apply_action(ArtInChipEPWMChannel *channel, unsigned event)
{
    for (unsigned output = 0; output < 2; output++) {
        switch (extract32(channel->active_action[output], event, 2)) {
        case 1:
            channel->levels &= ~BIT(output);
            break;
        case 2:
            channel->levels |= BIT(output);
            break;
        case 3:
            channel->levels ^= BIT(output);
            break;
        }
    }
}

static unsigned epwm_irq_status(ArtInChipEPWM *s)
{
    unsigned status = 0;

    for (unsigned index = 0; index < EPWM_CHANNELS; index++) {
        ArtInChipEPWMChannel *channel = &s->channels[index];

        if ((channel->event_flags & EPWM_INT_FLAG) &&
            (s->v10 || (channel->event_control & EPWM_D33X_INT_ENABLE))) {
            status |= BIT(index);
        }
    }
    return status;
}

static void epwm_update_irq(ArtInChipEPWM *s)
{
    qemu_set_irq(s->irq, (s->v10 || clock_is_enabled(s->clock)) &&
                 epwm_irq_status(s));
}

static bool epwm_event_due(ArtInChipEPWMChannel *channel, unsigned sources,
                           unsigned shift)
{
    unsigned config = extract32(channel->event_control, shift, 4);
    unsigned divisor = extract32(channel->event_prescale, shift, 2);
    unsigned events = extract32(channel->event_prescale, shift + 2, 2);

    if (!(config & BIT(3)) || !divisor || !(sources & BIT(config & 7))) {
        return false;
    }
    events++;
    channel->event_prescale = deposit32(channel->event_prescale, shift + 2,
                                         2, events >= divisor ? 0 : events);
    return events >= divisor;
}

static void epwm_d33x_interrupt(ArtInChipEPWMChannel *channel, unsigned sources)
{
    unsigned divisor = extract32(channel->event_prescale, 0, 4);
    unsigned events = extract32(channel->event_prescale, 4, 4);
    unsigned select = extract32(channel->event_control, 0, 4);

    if (!(channel->event_control & EPWM_D33X_INT_ENABLE) || !divisor ||
        !(sources & BIT(select))) {
        return;
    }
    if (++events >= divisor) {
        events = 0;
        channel->event_flags |= EPWM_INT_FLAG;
        epwm_update_irq(channel->parent);
    }
    channel->event_prescale = deposit32(channel->event_prescale, 4, 4, events);
}

static void epwm_events(ArtInChipEPWMChannel *channel, uint32_t count)
{
    unsigned sources = 0;
    unsigned direction = channel->descending;

    if (count == 0) {
        epwm_apply_action(channel, 0);
        sources |= BIT(0) | BIT(6);
    }
    if (count == channel->active_period) {
        epwm_apply_action(channel, 2);
        sources |= BIT(1) | BIT(6);
    }
    if (count == channel->active_compare[0]) {
        epwm_apply_action(channel, 4 + 2 * direction);
        sources |= BIT(2 + direction);
    }
    if (count == channel->active_compare[1]) {
        epwm_apply_action(channel, 8 + 2 * direction);
        sources |= BIT(4 + direction);
    }
    if (!channel->parent->v10) {
        epwm_d33x_interrupt(channel, sources);
        return;
    }
    if (epwm_event_due(channel, sources, 0)) {
        channel->event_flags |= EPWM_INT_FLAG;
        qemu_irq_raise(channel->parent->irq);
    }
    for (unsigned output = 0; output < 2; output++) {
        if (epwm_event_due(channel, sources, 8 + 4 * output)) {
            channel->event_flags |= BIT(2 + output);
            qemu_irq_pulse(channel->parent->adc_trigger[output]);
        }
    }
}

static void epwm_update_direction(ArtInChipEPWMChannel *channel, uint32_t count)
{
    if ((channel->config & EPWM_MODE_MASK) == EPWM_MODE_UP_DOWN) {
        if (count == 0) {
            channel->descending = false;
        } else if (count >= channel->active_period) {
            channel->descending = true;
        }
    }
}

static uint32_t epwm_next_count(ArtInChipEPWMChannel *channel, uint32_t count)
{
    uint32_t period = channel->active_period;
    bool descending = channel->descending;
    uint32_t next = count < period ? period : MAX(count, period) + 1;

    if (descending) {
        if (!count) {
            return EPWM_DOWN_WRAP;
        }
        next = 0;
    }
    for (unsigned output = 0; output < 2; output++) {
        uint32_t compare = channel->active_compare[output];

        if (descending ? compare < count && compare > next :
                         compare > count && compare < next) {
            next = compare;
        }
    }
    return next;
}

static void epwm_schedule(ArtInChipEPWMChannel *channel, uint32_t count)
{
    static const unsigned div1[] = { 1, 2, 4, 6, 8, 10, 12, 14 };
    unsigned divisor = div1[extract32(channel->config, 7, 3)] <<
                       extract32(channel->config, 10, 3);
    ptimer_state *timer = channel->timer;

    ptimer_stop(timer);
    ptimer_set_count(timer, 0);
    if (epwm_running(channel) && channel->start_pending &&
        (count == 0 || channel->parent->v10)) {
        epwm_latch(channel);
        if (channel->active_period) {
            channel->start_pending = false;
            if (count == 0) {
                if ((channel->config & EPWM_MODE_MASK) == EPWM_MODE_DOWN) {
                    count = channel->active_period;
                }
                epwm_update_direction(channel, count);
                epwm_events(channel, count);
            }
        }
    }
    channel->next_count = count;
    if (epwm_running(channel) && channel->active_period) {
        uint32_t next, ticks;

        epwm_update_direction(channel, count);
        next = epwm_next_count(channel, count);
        ticks = next == EPWM_DOWN_WRAP ? 1 :
                (channel->descending ? count - next : next - count);

        ptimer_set_period_from_clock(timer, channel->parent->clock, divisor);
        channel->next_count = next;
        ptimer_set_count(timer, ticks);
        ptimer_run(timer, 1);
    }
    epwm_drive(channel);
}

static void epwm_tick(void *opaque)
{
    ArtInChipEPWMChannel *channel = opaque;
    uint32_t count = channel->next_count;

    if (count == EPWM_DOWN_WRAP) {
        count = channel->active_period;
    } else if (channel->descending && count == 0) {
        epwm_latch(channel);
        channel->start_pending = !channel->active_period;
    } else if (!channel->descending && count > channel->active_period) {
        epwm_latch(channel);
        count = 0;
        channel->start_pending = !channel->active_period;
    }
    epwm_update_direction(channel, count);
    epwm_events(channel, count);
    epwm_schedule(channel, count);
}

static void epwm_reschedule(ArtInChipEPWMChannel *channel, uint32_t count)
{
    ptimer_transaction_begin(channel->timer);
    epwm_schedule(channel, count);
    ptimer_transaction_commit(channel->timer);
}

static void epwm_update(ArtInChipEPWM *s)
{
    for (unsigned index = 0; index < EPWM_CHANNELS; index++) {
        ArtInChipEPWMChannel *channel = &s->channels[index];

        epwm_reschedule(channel, epwm_count(channel));
    }
}

static void epwm_clock_changed(void *opaque, ClockEvent event)
{
    ArtInChipEPWM *s = opaque;

    epwm_update(s);
    epwm_update_irq(s);
}

static uint64_t epwm_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipEPWM *s = opaque;
    unsigned index = offset / EPWM_STRIDE;
    ArtInChipEPWMChannel *channel;

    if (!epwm_bus_enabled(s) || index >= EPWM_CHANNELS ||
        !(s->global_reset & BIT(index))) {
        return 0;
    }
    channel = &s->channels[index];
    switch (offset % EPWM_STRIDE) {
    case EPWM_CONFIG:
        return channel->config;
    case EPWM_COUNT:
        return epwm_count(channel);
    case EPWM_COUNT_STATUS:
        return s->v10 && (channel->config & EPWM_MODE_MASK) != EPWM_MODE_STOP &&
               !channel->descending;
    case EPWM_PRD:
        return channel->period;
    case EPWM_PHASE:
        return s->v10 ? channel->phase : 0;
    case EPWM_COMPARE_A:
    case EPWM_COMPARE_B:
        return channel->compare[(offset % EPWM_STRIDE - EPWM_COMPARE_A) / 4];
    case EPWM_COMPARE_UPDATE:
        return channel->compare_update;
    case EPWM_ACTION_A:
    case EPWM_ACTION_B:
        return channel->action[(offset % EPWM_STRIDE - EPWM_ACTION_A) / 4];
    case EPWM_PROTECT:
        return channel->protect;
    case EPWM_EVENT_CONTROL:
        return channel->event_control;
    case EPWM_EVENT_PRESCALE:
        return channel->event_prescale;
    case EPWM_EVENT_FLAGS:
        return channel->event_flags;
    case EPWM_EVENT_CLEAR:
    case EPWM_EVENT_FORCE:
        return 0;
    default:
        qemu_log_mask(LOG_UNIMP, "artinchip-epwm: read at 0x%" HWADDR_PRIx
                      "\n", offset);
        return 0;
    }
}

static void epwm_write(void *opaque, hwaddr offset, uint64_t value,
                       unsigned size)
{
    ArtInChipEPWM *s = opaque;
    unsigned index = offset / EPWM_STRIDE;
    ArtInChipEPWMChannel *channel;
    uint32_t count;

    if (!epwm_bus_enabled(s) || index >= EPWM_CHANNELS ||
        !(s->global_reset & BIT(index))) {
        return;
    }
    channel = &s->channels[index];
    count = epwm_count(channel);
    switch (offset % EPWM_STRIDE) {
    case EPWM_CONFIG: {
        unsigned old_mode = channel->config & EPWM_MODE_MASK;
        unsigned mode = value & EPWM_MODE_MASK;
        uint32_t mask = EPWM_CONFIG_MASK;

        if (s->v10) {
            mask |= EPWM_PHASE_ENABLE | EPWM_PHASE_UP;
        }
        if (value & ~(mask | (s->v10 ? EPWM_FORCE_SYNC : 0))) {
            qemu_log_mask(LOG_UNIMP, "artinchip-epwm: counter mode 0x%"
                          PRIx64 "\n", value);
        }
        channel->config = value & mask;
        if (mode != old_mode && mode != EPWM_MODE_STOP) {
            channel->descending = mode == EPWM_MODE_DOWN;
        }
        if (s->v10 && (value & EPWM_FORCE_SYNC) &&
            (channel->config & EPWM_PHASE_ENABLE)) {
            count = channel->phase;
            if (mode == EPWM_MODE_UP_DOWN) {
                channel->descending = !(value & EPWM_PHASE_UP);
            }
        }
        break;
    }
    case EPWM_PHASE:
        if (s->v10) {
            channel->phase = value;
        }
        return;
    case EPWM_COUNT:
        count = value & UINT16_MAX;
        break;
    case EPWM_PRD:
        channel->period = value & UINT16_MAX;
        if (channel->config & EPWM_PERIOD_DIRECT) {
            channel->active_period = channel->period;
            if (!channel->active_period) {
                count = 0;
                channel->start_pending = true;
            }
        } else if (!channel->start_pending) {
            return;
        }
        break;
    case EPWM_COMPARE_A:
    case EPWM_COMPARE_B: {
        unsigned compare = (offset % EPWM_STRIDE - EPWM_COMPARE_A) / 4;

        channel->compare[compare] = value & UINT16_MAX;
        if (channel->compare_update & BIT(6 + compare)) {
            channel->active_compare[compare] = channel->compare[compare];
        } else {
            channel->compare_update |= BIT(8 + compare);
            return;
        }
        break;
    }
    case EPWM_COMPARE_UPDATE:
        if (value & 0x3f) {
            qemu_log_mask(LOG_UNIMP, "artinchip-epwm: compare load point\n");
        }
        channel->compare_update = (channel->compare_update & 0x300) |
                                  (value & 0xc0);
        return;
    case EPWM_ACTION_A:
    case EPWM_ACTION_B: {
        unsigned output = (offset % EPWM_STRIDE - EPWM_ACTION_A) / 4;

        if (value & ~(EPWM_ACTION_DIRECT | 0xfff)) {
            qemu_log_mask(LOG_UNIMP, "artinchip-epwm: action mode 0x%"
                          PRIx64 "\n", value);
        }
        channel->action[output] = value & (EPWM_ACTION_DIRECT | 0xfff);
        if (value & EPWM_ACTION_DIRECT) {
            channel->active_action[output] = channel->action[output];
        }
        return;
    }
    case EPWM_PROTECT:
        channel->protect = value & 0x000f0000;
        epwm_drive(channel);
        return;
    case EPWM_EVENT_CONTROL:
        channel->event_control = value & (s->v10 ? 0xff0f : 0x1f);
        epwm_update_irq(s);
        return;
    case EPWM_EVENT_PRESCALE:
        if (s->v10) {
            channel->event_prescale = value & 0x3303;
        } else {
            channel->event_prescale = (channel->event_prescale & 0xf0) |
                                      (value & 0xf);
        }
        return;
    case EPWM_EVENT_CLEAR:
        channel->event_flags &= ~(value & EPWM_EVENT_MASK);
        epwm_update_irq(s);
        return;
    case EPWM_EVENT_FORCE:
        if (!s->v10) {
            channel->event_flags |= value & EPWM_INT_FLAG;
            epwm_update_irq(s);
        }
        return;
    default:
        qemu_log_mask(LOG_UNIMP, "artinchip-epwm: write at 0x%" HWADDR_PRIx
                      "\n", offset);
        return;
    }
    epwm_reschedule(channel, count);
}

static void epwm_channel_reset(ArtInChipEPWMChannel *channel)
{
    channel->config = 0x83;
    channel->phase = 0;
    channel->period = 0;
    memset(channel->compare, 0, sizeof(channel->compare));
    channel->compare_update = 0;
    memset(channel->action, 0, sizeof(channel->action));
    channel->protect = 0;
    channel->event_control = 0;
    channel->event_prescale = 0;
    channel->event_flags = 0;
    channel->levels = 0;
    channel->start_pending = true;
    channel->descending = false;
    epwm_latch(channel);
    epwm_reschedule(channel, 0);
}

static void epwm_v10_update_cap_clock(ArtInChipEPWM *s)
{
    for (unsigned index = 0; index < ARTINCHIP_CAP_CHANNELS; index++) {
        qemu_set_irq(s->cap_clock[index],
                     extract32(s->global_clock,
                               EPWM_V10_CAP_CLOCK_SHIFT + index, 1));
    }
}

static uint64_t epwm_global_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipEPWM *s = opaque;

    if (!epwm_bus_enabled(s)) {
        return 0;
    }
    if (offset == (s->v10 ? EPWM_GLOBAL_CLOCK_V10 : EPWM_GLOBAL_CLOCK)) {
        return s->global_clock;
    }
    switch (offset) {
    case EPWM_GLOBAL_INT_STATUS:
        return epwm_irq_status(s);
    case EPWM_GLOBAL_ENABLE:
        return s->global_enable;
    case EPWM_GLOBAL_RESET:
        return s->v10 ? 0 : s->global_reset;
    default:
        qemu_log_mask(LOG_UNIMP, "artinchip-epwm: global read at 0x%"
                      HWADDR_PRIx "\n", offset);
        return 0;
    }
}

static void epwm_global_write(void *opaque, hwaddr offset, uint64_t value,
                              unsigned size)
{
    ArtInChipEPWM *s = opaque;

    if (!epwm_bus_enabled(s)) {
        return;
    }
    if (offset == (s->v10 ? EPWM_GLOBAL_CLOCK_V10 : EPWM_GLOBAL_CLOCK)) {
        s->global_clock = value & EPWM_CHANNEL_MASK;
        if (s->v10) {
            s->global_clock |= value & MAKE_64BIT_MASK(EPWM_V10_CAP_CLOCK_SHIFT,
                                                      ARTINCHIP_CAP_CHANNELS);
            epwm_v10_update_cap_clock(s);
        }
        epwm_update(s);
        return;
    }
    switch (offset) {
    case EPWM_GLOBAL_ENABLE:
        s->global_enable = value & 1;
        break;
    case EPWM_GLOBAL_RESET:
        if (s->v10) {
            return;
        }
        s->global_reset = value & EPWM_CHANNEL_MASK;
        for (unsigned index = 0; index < EPWM_CHANNELS; index++) {
            if (!(s->global_reset & BIT(index))) {
                epwm_channel_reset(&s->channels[index]);
            }
        }
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "artinchip-epwm: global write at 0x%"
                      HWADDR_PRIx "\n", offset);
        return;
    }
    epwm_update(s);
    epwm_update_irq(s);
}

static const MemoryRegionOps epwm_ops = {
    .read = epwm_read,
    .write = epwm_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static const MemoryRegionOps epwm_global_ops = {
    .read = epwm_global_read,
    .write = epwm_global_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static void epwm_reset(Object *obj, ResetType type)
{
    ArtInChipEPWM *s = ARTINCHIP_EPWM(obj);

    s->global_enable = 0;
    s->global_clock = 0;
    if (s->v10) {
        epwm_v10_update_cap_clock(s);
    }
    s->global_reset = EPWM_CHANNEL_MASK;
    for (unsigned index = 0; index < EPWM_CHANNELS; index++) {
        epwm_channel_reset(&s->channels[index]);
    }
    qemu_irq_lower(s->irq);
}

static void epwm_reset_in(void *opaque, int index, int level)
{
    if (level) {
        device_cold_reset(DEVICE(opaque));
    }
}

static void epwm_init(Object *obj)
{
    ArtInChipEPWM *s = ARTINCHIP_EPWM(obj);
    DeviceState *dev = DEVICE(obj);

    for (unsigned index = 0; index < EPWM_CHANNELS; index++) {
        ArtInChipEPWMChannel *channel = &s->channels[index];

        channel->parent = s;
        channel->index = index;
        channel->timer = ptimer_init(epwm_tick, channel,
                                     PTIMER_POLICY_NO_COUNTER_ROUND_DOWN);
    }
    s->clock = qdev_init_clock_in(dev, "clock", epwm_clock_changed, s,
                                 ClockUpdate);
    s->bus_clock = qdev_init_clock_in(dev, "bus-clock", NULL, NULL, 0);
    qdev_init_gpio_in_named(dev, epwm_reset_in, "reset", 1);
    qdev_init_gpio_out_named(dev, s->pwm, "pwm", EPWM_CHANNELS * 2);
    qdev_init_gpio_out_named(dev, s->adc_trigger, "adc-trigger", 2);
    qdev_init_gpio_out_named(dev, s->cap_clock, "cap-clock-enable",
                            ARTINCHIP_CAP_CHANNELS);
    memory_region_init_io(&s->channels_mmio, obj, &epwm_ops, s,
                          "artinchip-epwm", 0xc00);
    memory_region_init_io(&s->global_mmio, obj, &epwm_global_ops, s,
                          "artinchip-epwm-global", 0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->channels_mmio);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->global_mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
}

static void epwm_realize(DeviceState *dev, Error **errp)
{
    ArtInChipEPWM *s = ARTINCHIP_EPWM(dev);

    if (s->v10) {
        memory_region_set_size(&s->channels_mmio, EPWM_CHANNELS * EPWM_STRIDE);
    }
}

static void epwm_finalize(Object *obj)
{
    ArtInChipEPWM *s = ARTINCHIP_EPWM(obj);

    for (unsigned index = 0; index < EPWM_CHANNELS; index++) {
        ptimer_free(s->channels[index].timer);
    }
}

static bool epwm_events_needed(void *opaque)
{
    ArtInChipEPWMChannel *channel = opaque;

    return channel->event_control || channel->event_prescale ||
           channel->event_flags;
}

static const VMStateDescription vmstate_epwm_events = {
    .name = "artinchip-epwm-channel/adc",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = epwm_events_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT16(event_control, ArtInChipEPWMChannel),
        VMSTATE_UINT16(event_prescale, ArtInChipEPWMChannel),
        VMSTATE_UINT8(event_flags, ArtInChipEPWMChannel),
        VMSTATE_END_OF_LIST()
    },
};

static bool epwm_descending_needed(void *opaque)
{
    ArtInChipEPWMChannel *channel = opaque;

    return channel->descending;
}

static const VMStateDescription vmstate_epwm_direction = {
    .name = "artinchip-epwm-channel/direction",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = epwm_descending_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(descending, ArtInChipEPWMChannel),
        VMSTATE_END_OF_LIST()
    },
};

static int epwm_channel_pre_load(void *opaque)
{
    ArtInChipEPWMChannel *channel = opaque;

    channel->descending = false;
    channel->phase = 0;
    return 0;
}

static bool epwm_phase_needed(void *opaque)
{
    ArtInChipEPWMChannel *channel = opaque;

    return channel->phase != 0;
}

static const VMStateDescription vmstate_epwm_phase = {
    .name = "artinchip-epwm-channel/phase",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = epwm_phase_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT16(phase, ArtInChipEPWMChannel),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_epwm_channel = {
    .name = "artinchip-epwm-channel",
    .version_id = 1,
    .minimum_version_id = 1,
    .pre_load = epwm_channel_pre_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(config, ArtInChipEPWMChannel),
        VMSTATE_UINT32(period, ArtInChipEPWMChannel),
        VMSTATE_UINT32_ARRAY(compare, ArtInChipEPWMChannel, 2),
        VMSTATE_UINT32(compare_update, ArtInChipEPWMChannel),
        VMSTATE_UINT32_ARRAY(action, ArtInChipEPWMChannel, 2),
        VMSTATE_UINT32(protect, ArtInChipEPWMChannel),
        VMSTATE_UINT32(active_period, ArtInChipEPWMChannel),
        VMSTATE_UINT32_ARRAY(active_compare, ArtInChipEPWMChannel, 2),
        VMSTATE_UINT32_ARRAY(active_action, ArtInChipEPWMChannel, 2),
        VMSTATE_UINT32(next_count, ArtInChipEPWMChannel),
        VMSTATE_UINT8(levels, ArtInChipEPWMChannel),
        VMSTATE_BOOL(start_pending, ArtInChipEPWMChannel),
        VMSTATE_PTIMER(timer, ArtInChipEPWMChannel),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_epwm_events,
        &vmstate_epwm_direction,
        &vmstate_epwm_phase,
        NULL,
    },
};

static int epwm_post_load(void *opaque, int version)
{
    ArtInChipEPWM *s = opaque;

    for (unsigned index = 0; index < EPWM_CHANNELS; index++) {
        epwm_drive(&s->channels[index]);
    }
    epwm_update_irq(s);
    return 0;
}

static bool epwm_v10_needed(void *opaque)
{
    ArtInChipEPWM *s = opaque;

    return s->v10;
}

static const VMStateDescription vmstate_epwm_v10 = {
    .name = TYPE_ARTINCHIP_EPWM "/v1.0",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = epwm_v10_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_CLOCK(bus_clock, ArtInChipEPWM),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_epwm = {
    .name = TYPE_ARTINCHIP_EPWM,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = epwm_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(global_enable, ArtInChipEPWM),
        VMSTATE_UINT32(global_clock, ArtInChipEPWM),
        VMSTATE_UINT32(global_reset, ArtInChipEPWM),
        VMSTATE_CLOCK(clock, ArtInChipEPWM),
        VMSTATE_STRUCT_ARRAY(channels, ArtInChipEPWM, EPWM_CHANNELS, 1,
                             vmstate_epwm_channel, ArtInChipEPWMChannel),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_epwm_v10,
        NULL,
    },
};

static const Property epwm_properties[] = {
    DEFINE_PROP_BOOL("v1-0", ArtInChipEPWM, v10, false),
};

static void epwm_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    RESETTABLE_CLASS(klass)->phases.hold = epwm_reset;
    dc->realize = epwm_realize;
    dc->vmsd = &vmstate_epwm;
    dc->user_creatable = false;
    device_class_set_props(dc, epwm_properties);
}

static const TypeInfo epwm_type = {
    .name = TYPE_ARTINCHIP_EPWM,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ArtInChipEPWM),
    .instance_init = epwm_init,
    .instance_finalize = epwm_finalize,
    .class_init = epwm_class_init,
};

static void epwm_register_types(void)
{
    type_register_static(&epwm_type);
}

type_init(epwm_register_types)
