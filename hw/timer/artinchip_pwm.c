/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "hw/core/irq.h"
#include "hw/core/ptimer.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/sysbus.h"
#include "hw/timer/artinchip_pwm.h"
#include "migration/vmstate.h"

#define PWM_CTL          0x000
#define PWM_MCTL         0x004
#define PWM_CKCTL        0x008
#define PWM_INTCTL       0x00c
#define PWM_INTSTS       0x010
#define PWM_CHANNEL      0x300
#define PWM_STRIDE       0x100
#define PWM_VERSION      0xffc
#define PWM_TBCTL        0x00
#define PWM_TBSTS        0x04
#define PWM_TBCTR        0x10
#define PWM_TBPRD        0x14
#define PWM_CMPCTL       0x18
#define PWM_CMPA         0x20
#define PWM_CMPB         0x24
#define PWM_AQCTLA       0x28
#define PWM_AQCTLB       0x2c
#define PWM_ETSEL        0x44
#define PWM_ETFLG        0x4c
#define PWM_ETCLR        0x50
#define PWM_ETFRC        0x54

#define PWM_CHANNELS     4
#define PWM_CH_MASK      (BIT(PWM_CHANNELS) - 1)
#define PWM_MODE_UP      0
#define PWM_MODE_DOWN    1
#define PWM_MODE_UP_DOWN 2
#define PWM_MODE_STOP    3
#define PWM_AQ_DEFAULT   BIT(16)
#define PWM_CMP_SHADOW   0xa
#define PWM_EVENT_IRQ    BIT(3)

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipPWM, ARTINCHIP_PWM)

typedef struct ArtInChipPWMChannel {
    ArtInChipPWM *parent;
    unsigned index;
    ptimer_state *timer;
    uint32_t control;
    uint16_t period;
    uint16_t compare[2];
    uint32_t actions[2];
    uint8_t compare_ctl;
    uint8_t event_select;
    bool pending;
    uint8_t levels;
    uint16_t active_compare[2];
    uint32_t next_phase;
} ArtInChipPWMChannel;

struct ArtInChipPWM {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clock;
    qemu_irq irq;
    qemu_irq pwm[2 * PWM_CHANNELS];
    uint8_t enable;
    uint8_t channel_enable;
    uint8_t channel_clock;
    uint8_t irq_enable;
    ArtInChipPWMChannel channels[PWM_CHANNELS];
};

static unsigned pwm_mode(ArtInChipPWMChannel *ch)
{
    return ch->control & 3;
}

static uint32_t pwm_cycle(ArtInChipPWMChannel *ch)
{
    if (pwm_mode(ch) == PWM_MODE_UP_DOWN) {
        return MAX(2 * ch->period, 1);
    }
    return ch->period + 1;
}

static uint32_t pwm_phase(ArtInChipPWMChannel *ch)
{
    return ch->next_phase - ptimer_get_count(ch->timer);
}

static bool pwm_descending(ArtInChipPWMChannel *ch, uint32_t phase)
{
    return pwm_mode(ch) == PWM_MODE_DOWN ||
           (pwm_mode(ch) == PWM_MODE_UP_DOWN && phase > ch->period);
}

static uint32_t pwm_count(ArtInChipPWMChannel *ch, uint32_t phase)
{
    if (pwm_mode(ch) == PWM_MODE_DOWN) {
        return ch->period - phase;
    }
    return pwm_descending(ch, phase) ? pwm_cycle(ch) - phase : phase;
}

static uint8_t pwm_irq_status(ArtInChipPWM *s)
{
    unsigned status = 0;

    for (unsigned index = 0; index < PWM_CHANNELS; index++) {
        if (s->channels[index].pending) {
            status |= BIT(index);
        }
    }
    return status;
}

static void pwm_update_irq(ArtInChipPWM *s)
{
    qemu_set_irq(s->irq, clock_is_enabled(s->clock) &&
                 (pwm_irq_status(s) & s->irq_enable));
}

static void pwm_drive(ArtInChipPWMChannel *ch)
{
    for (unsigned output = 0; output < 2; output++) {
        qemu_set_irq(ch->parent->pwm[2 * ch->index + output],
                     !!(ch->levels & BIT(output)));
    }
}

static void pwm_action(ArtInChipPWMChannel *ch, unsigned event)
{
    for (unsigned output = 0; output < 2; output++) {
        switch (extract32(ch->actions[output], 2 * event, 2)) {
        case 1:
            ch->levels &= ~BIT(output);
            break;
        case 2:
            ch->levels |= BIT(output);
            break;
        case 3:
            ch->levels ^= BIT(output);
            break;
        }
    }
}

static void pwm_events(ArtInChipPWMChannel *ch, uint32_t phase)
{
    uint32_t count = pwm_count(ch, phase);
    bool down = pwm_descending(ch, phase);
    unsigned sources = 0;

    if (count == 0) {
        pwm_action(ch, 0);
        sources |= BIT(1);
    }
    if (count == ch->period) {
        pwm_action(ch, 1);
        sources |= BIT(2);
    }
    if (sources) {
        memcpy(ch->active_compare, ch->compare, sizeof(ch->compare));
    }
    for (unsigned output = 0; output < 2; output++) {
        if (count == ch->active_compare[output]) {
            unsigned event = 2 * output + down;

            pwm_action(ch, 2 + event);
            sources |= BIT(4 + event);
        }
    }
    if ((ch->event_select & PWM_EVENT_IRQ) &&
        (sources & BIT(ch->event_select & 7))) {
        ch->pending = true;
        pwm_update_irq(ch->parent);
    }
    pwm_drive(ch);
}

static uint32_t pwm_next(ArtInChipPWMChannel *ch, uint32_t phase)
{
    uint32_t next = pwm_cycle(ch);
    unsigned mode = pwm_mode(ch);
    uint32_t edge = ch->period;

    if (edge > phase) {
        next = MIN(next, edge);
    }
    for (unsigned output = 0; output < 2; output++) {
        uint32_t compare = ch->active_compare[output];

        if (compare > edge) {
            continue;
        }
        uint32_t compare_phase = mode == PWM_MODE_DOWN ? edge - compare :
                                                       compare;
        if (compare_phase > phase) {
            next = MIN(next, compare_phase);
        }
        if (mode == PWM_MODE_UP_DOWN && 2 * edge - compare > phase) {
            next = MIN(next, 2 * edge - compare);
        }
    }
    return next;
}

static void pwm_schedule(ArtInChipPWMChannel *ch, uint32_t phase)
{
    ArtInChipPWM *s = ch->parent;

    phase %= pwm_cycle(ch);
    ch->next_phase = pwm_next(ch, phase);
    ptimer_set_count(ch->timer, ch->next_phase - phase);
    if (clock_is_enabled(s->clock) && s->enable &&
        (s->channel_enable & s->channel_clock & BIT(ch->index)) &&
        pwm_mode(ch) != PWM_MODE_STOP) {
        unsigned divider = extract32(ch->control, 16, 12) + 1;

        ptimer_set_period_from_clock(ch->timer, s->clock, divider);
        ptimer_run(ch->timer, 1);
    }
}

static void pwm_expire(void *opaque)
{
    ArtInChipPWMChannel *ch = opaque;
    uint32_t phase = ch->next_phase % pwm_cycle(ch);

    pwm_events(ch, phase);
    pwm_schedule(ch, phase);
}

static void pwm_reschedule(ArtInChipPWMChannel *ch, bool start)
{
    uint32_t phase = pwm_phase(ch) % pwm_cycle(ch);

    ptimer_transaction_begin(ch->timer);
    ptimer_stop(ch->timer);
    if (start) {
        phase = 0;
        ch->levels = (ch->actions[0] & PWM_AQ_DEFAULT ? BIT(0) : 0) |
                     (ch->actions[1] & PWM_AQ_DEFAULT ? BIT(1) : 0);
        pwm_events(ch, phase);
    }
    pwm_schedule(ch, phase);
    ptimer_transaction_commit(ch->timer);
}

static void pwm_clock_update(void *opaque, ClockEvent event)
{
    ArtInChipPWM *s = opaque;

    for (unsigned index = 0; index < PWM_CHANNELS; index++) {
        pwm_reschedule(&s->channels[index], false);
    }
    pwm_update_irq(s);
}

static uint64_t pwm_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipPWM *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return 0;
    }
    switch (offset) {
    case PWM_CTL:
        return s->enable;
    case PWM_MCTL:
        return s->channel_enable;
    case PWM_CKCTL:
        return s->channel_clock;
    case PWM_INTCTL:
        return s->irq_enable;
    case PWM_INTSTS:
        return pwm_irq_status(s);
    case PWM_VERSION:
        return 0x100;
    case PWM_CHANNEL ... PWM_CHANNEL + PWM_STRIDE * PWM_CHANNELS - 1: {
        ArtInChipPWMChannel *ch = &s->channels[(offset - PWM_CHANNEL) /
                                              PWM_STRIDE];

        switch (offset % PWM_STRIDE) {
        case PWM_TBCTL:
            return ch->control;
        case PWM_TBSTS:
            return !pwm_descending(ch, pwm_phase(ch));
        case PWM_TBCTR:
            return pwm_count(ch, pwm_phase(ch));
        case PWM_TBPRD:
            return ch->period;
        case PWM_CMPCTL:
            return ch->compare_ctl;
        case PWM_CMPA:
            return ch->compare[0];
        case PWM_CMPB:
            return ch->compare[1];
        case PWM_AQCTLA:
            return ch->actions[0];
        case PWM_AQCTLB:
            return ch->actions[1];
        case PWM_ETSEL:
            return ch->event_select;
        case PWM_ETFLG:
            return ch->pending;
        }
        break;
    }
    }
    qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                  __func__, offset);
    return 0;
}

static bool pwm_channel_write(ArtInChipPWMChannel *ch, hwaddr offset,
                              uint32_t value)
{
    unsigned output;

    switch (offset) {
    case PWM_TBCTL:
        ch->control = value & 0x0fff0003;
        break;
    case PWM_TBCTR: {
        uint32_t count = MIN(value, ch->period);
        uint32_t phase = pwm_descending(ch, pwm_phase(ch)) ?
                         pwm_cycle(ch) - count : count;

        if (pwm_mode(ch) == PWM_MODE_DOWN) {
            phase = ch->period - count;
        }
        ptimer_transaction_begin(ch->timer);
        ptimer_stop(ch->timer);
        pwm_schedule(ch, phase);
        ptimer_transaction_commit(ch->timer);
        return true;
    }
    case PWM_TBPRD:
        ch->period = value;
        break;
    case PWM_CMPCTL:
        ch->compare_ctl = value & 0xf;
        break;
    case PWM_CMPA:
    case PWM_CMPB:
        output = (offset - PWM_CMPA) / 4;
        ch->compare[output] = value;
        if (ch->compare_ctl == PWM_CMP_SHADOW) {
            return true;
        }
        ch->active_compare[output] = value;
        break;
    case PWM_AQCTLA:
    case PWM_AQCTLB:
        output = (offset - PWM_AQCTLA) / 4;
        ch->actions[output] = value & (PWM_AQ_DEFAULT | 0xfff);
        return true;
    case PWM_ETSEL:
        ch->event_select = value & 0xf;
        return true;
    case PWM_ETCLR:
        ch->pending &= !(value & 1);
        pwm_update_irq(ch->parent);
        return true;
    case PWM_ETFRC:
        ch->pending |= value & 1;
        pwm_update_irq(ch->parent);
        return true;
    default:
        return false;
    }
    pwm_reschedule(ch, false);
    return true;
}

static void pwm_write(void *opaque, hwaddr offset, uint64_t value,
                      unsigned size)
{
    ArtInChipPWM *s = opaque;
    unsigned was_active = s->enable ? s->channel_enable & s->channel_clock : 0;
    unsigned active;

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    switch (offset) {
    case PWM_CTL:
        s->enable = value & 1;
        break;
    case PWM_MCTL:
        s->channel_enable = value & PWM_CH_MASK;
        break;
    case PWM_CKCTL:
        s->channel_clock = value & PWM_CH_MASK;
        break;
    case PWM_INTCTL:
        s->irq_enable = value & PWM_CH_MASK;
        pwm_update_irq(s);
        return;
    case PWM_INTSTS:
        for (unsigned index = 0; index < PWM_CHANNELS; index++) {
            s->channels[index].pending &= !(value & BIT(index));
        }
        pwm_update_irq(s);
        return;
    case PWM_CHANNEL ... PWM_CHANNEL + PWM_STRIDE * PWM_CHANNELS - 1:
        if (pwm_channel_write(&s->channels[(offset - PWM_CHANNEL) / PWM_STRIDE],
                              offset % PWM_STRIDE, value)) {
            return;
        }
        /* fall through */
    default:
        qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        return;
    }
    active = s->enable ? s->channel_enable & s->channel_clock : 0;
    for (unsigned index = 0; index < PWM_CHANNELS; index++) {
        if ((was_active ^ active) & BIT(index)) {
            pwm_reschedule(&s->channels[index], active & BIT(index));
        }
    }
}

static const MemoryRegionOps pwm_ops = {
    .read = pwm_read,
    .write = pwm_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void pwm_reset(Object *obj, ResetType type)
{
    ArtInChipPWM *s = ARTINCHIP_PWM(obj);

    s->enable = 0;
    s->channel_enable = 0;
    s->channel_clock = 0;
    s->irq_enable = 0;
    for (unsigned index = 0; index < PWM_CHANNELS; index++) {
        ArtInChipPWMChannel *ch = &s->channels[index];
        ptimer_state *timer = ch->timer;

        *ch = (ArtInChipPWMChannel) {
            .parent = s,
            .index = index,
            .timer = timer,
        };
        ptimer_transaction_begin(timer);
        ptimer_stop(timer);
        ptimer_set_count(timer, 0);
        ptimer_transaction_commit(timer);
        pwm_drive(ch);
    }
    pwm_update_irq(s);
}

static void pwm_reset_input(void *opaque, int line, int level)
{
    if (level) {
        device_cold_reset(opaque);
    }
}

static int pwm_post_load(void *opaque, int version_id)
{
    ArtInChipPWM *s = opaque;

    for (unsigned index = 0; index < PWM_CHANNELS; index++) {
        pwm_drive(&s->channels[index]);
    }
    pwm_update_irq(s);
    return 0;
}

static const VMStateDescription pwm_channel_vmstate = {
    .name = "artinchip-pwm-channel",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_PTIMER(timer, ArtInChipPWMChannel),
        VMSTATE_UINT32(control, ArtInChipPWMChannel),
        VMSTATE_UINT16(period, ArtInChipPWMChannel),
        VMSTATE_UINT16_ARRAY(compare, ArtInChipPWMChannel, 2),
        VMSTATE_UINT32_ARRAY(actions, ArtInChipPWMChannel, 2),
        VMSTATE_UINT8(compare_ctl, ArtInChipPWMChannel),
        VMSTATE_UINT8(event_select, ArtInChipPWMChannel),
        VMSTATE_BOOL(pending, ArtInChipPWMChannel),
        VMSTATE_UINT8(levels, ArtInChipPWMChannel),
        VMSTATE_UINT16_ARRAY(active_compare, ArtInChipPWMChannel, 2),
        VMSTATE_UINT32(next_phase, ArtInChipPWMChannel),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription pwm_vmstate = {
    .name = TYPE_ARTINCHIP_PWM,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = pwm_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_CLOCK(clock, ArtInChipPWM),
        VMSTATE_UINT8(enable, ArtInChipPWM),
        VMSTATE_UINT8(channel_enable, ArtInChipPWM),
        VMSTATE_UINT8(channel_clock, ArtInChipPWM),
        VMSTATE_UINT8(irq_enable, ArtInChipPWM),
        VMSTATE_STRUCT_ARRAY(channels, ArtInChipPWM, PWM_CHANNELS, 1,
                             pwm_channel_vmstate, ArtInChipPWMChannel),
        VMSTATE_END_OF_LIST()
    },
};

static void pwm_init(Object *obj)
{
    ArtInChipPWM *s = ARTINCHIP_PWM(obj);
    DeviceState *dev = DEVICE(obj);

    for (unsigned index = 0; index < PWM_CHANNELS; index++) {
        ArtInChipPWMChannel *ch = &s->channels[index];

        ch->parent = s;
        ch->index = index;
        ch->timer = ptimer_init(pwm_expire, ch,
                               PTIMER_POLICY_NO_COUNTER_ROUND_DOWN |
                               PTIMER_POLICY_TRIGGER_ONLY_ON_DECREMENT);
    }
    s->clock = qdev_init_clock_in(dev, "clock", pwm_clock_update, s,
                                 ClockUpdate);
    qdev_init_gpio_in_named(dev, pwm_reset_input, "reset", 1);
    qdev_init_gpio_out_named(dev, s->pwm, "pwm", ARRAY_SIZE(s->pwm));
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
    memory_region_init_io(&s->mmio, obj, &pwm_ops, s, TYPE_ARTINCHIP_PWM, 0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->mmio);
}

static void pwm_finalize(Object *obj)
{
    ArtInChipPWM *s = ARTINCHIP_PWM(obj);

    for (unsigned index = 0; index < PWM_CHANNELS; index++) {
        ptimer_free(s->channels[index].timer);
    }
}

static void pwm_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->vmsd = &pwm_vmstate;
    dc->user_creatable = false;
    RESETTABLE_CLASS(klass)->phases.hold = pwm_reset;
}

static const TypeInfo pwm_types[] = {
    {
        .name = TYPE_ARTINCHIP_PWM,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipPWM),
        .instance_init = pwm_init,
        .instance_finalize = pwm_finalize,
        .class_init = pwm_class_init,
    },
};

DEFINE_TYPES(pwm_types)
