/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "hw/core/clock.h"
#include "hw/core/irq.h"
#include "hw/core/ptimer.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/timer/artinchip_xpwm.h"
#include "migration/vmstate.h"

#define XPWM_CONFIG       0x00
#define XPWM_CHANNEL      0x04
#define XPWM_STATUS       0x08
#define XPWM_IRQ_ENABLE   0x0c
#define XPWM_FIFO_FLUSH   0x10
#define XPWM_RESUME       0x14
#define XPWM_LIMIT_RESTART 0x18
#define XPWM_PULSE_STATUS 0x24
#define XPWM_COUNT        0x28
#define XPWM_PERIOD       0x50
#define XPWM_PULSES       0x54
#define XPWM_PULSE_LIMIT  0x58
#define XPWM_COMPARE      0x60
#define XPWM_ENABLE       BIT(0)
#define XPWM_PULSE_MODE   BIT(1)
#define XPWM_SW_UPDATE    BIT(2)
#define XPWM_FIFO_ENABLE  BIT(4)
#define XPWM_DMA_ENABLE   BIT(6)
#define XPWM_LIMIT_ENABLE BIT(7)
#define XPWM_IMMEDIATE    BIT(0)
#define XPWM_INVERT       BIT(1)
#define XPWM_IDLE_HIGH    BIT(2)
#define XPWM_AT_ZERO      BIT(0)
#define XPWM_AT_PERIOD    BIT(1)
#define XPWM_UPDATED      BIT(2)
#define XPWM_FIFO_AVAIL   BIT(3)
#define XPWM_FIFO_EMPTY   BIT(4)
#define XPWM_FIFO_FULL    BIT(5)
#define XPWM_FORCE_PULSE  BIT(6)
#define XPWM_LIMIT_HIT    BIT(7)
#define XPWM_AT_COMPARE   BIT(8)
#define XPWM_IRQ_MASK     0x1ff
#define XPWM_FIFO_WORDS   9
#define XPWM_FIFO_WORDS_V11 6

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipXPWMState, ARTINCHIP_XPWM)

struct ArtInChipXPWMState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clock;
    ptimer_state *timer;
    qemu_irq irq;
    qemu_irq output;
    qemu_irq tx_request;
    uint32_t config;
    uint32_t channel;
    uint32_t status;
    uint32_t irq_enable;
    uint32_t period;
    uint32_t compare;
    uint32_t active_period;
    uint32_t active_compare;
    uint32_t next_count;
    uint32_t fifo[XPWM_FIFO_WORDS];
    uint32_t pulse_count;
    uint32_t active_pulses;
    uint32_t sent_pulses;
    uint32_t pulse_limit;
    uint8_t fifo_count;
    bool limit_hit;
    bool v11;
};

static bool xpwm_enabled(ArtInChipXPWMState *s)
{
    return (s->config & XPWM_ENABLE) &&
           (!(s->config & XPWM_PULSE_MODE) ||
            (s->active_pulses && !s->limit_hit));
}

static bool xpwm_fifo_mode(ArtInChipXPWMState *s)
{
    return (s->config & (XPWM_PULSE_MODE | XPWM_FIFO_ENABLE)) ==
           (XPWM_PULSE_MODE | XPWM_FIFO_ENABLE);
}

static unsigned xpwm_fifo_capacity(ArtInChipXPWMState *s)
{
    return s->v11 ? XPWM_FIFO_WORDS_V11 : XPWM_FIFO_WORDS;
}

static bool xpwm_fifo_available(ArtInChipXPWMState *s)
{
    unsigned threshold = MIN(extract32(s->config, 8, 8) + 1,
                             xpwm_fifo_capacity(s));

    return xpwm_fifo_mode(s) && s->fifo_count < threshold;
}

static uint32_t xpwm_count(ArtInChipXPWMState *s)
{
    return s->next_count - ptimer_get_count(s->timer);
}

static void xpwm_update_pins(ArtInChipXPWMState *s, uint32_t count)
{
    bool output = s->channel & XPWM_IDLE_HIGH;

    if (xpwm_enabled(s) && s->active_period) {
        output = (count < s->active_compare) ^ !!(s->channel & XPWM_INVERT);
    }
    qemu_set_irq(s->output, output);
    qemu_set_irq(s->irq, clock_is_enabled(s->clock) &&
                 (s->status & s->irq_enable));
    qemu_set_irq(s->tx_request, clock_is_enabled(s->clock) &&
                 (s->config & XPWM_DMA_ENABLE) && xpwm_fifo_available(s));
}

static void xpwm_latch(ArtInChipXPWMState *s)
{
    if (s->active_period != s->period || s->active_compare != s->compare) {
        s->status |= XPWM_UPDATED;
    }
    s->active_period = s->period;
    s->active_compare = s->compare;
}

static bool xpwm_fifo_load(ArtInChipXPWMState *s)
{
    bool available = xpwm_fifo_available(s);

    if (s->fifo_count < 3) {
        s->pulse_count = 0;
        s->status |= XPWM_FIFO_EMPTY;
        return false;
    }
    s->period = s->fifo[0];
    s->compare = s->fifo[1];
    s->pulse_count = s->fifo[2];
    s->fifo_count -= 3;
    memmove(s->fifo, &s->fifo[3], s->fifo_count * sizeof(s->fifo[0]));
    if (!available && xpwm_fifo_available(s)) {
        s->status |= XPWM_FIFO_AVAIL;
    }
    return true;
}

static void xpwm_pulse_update(ArtInChipXPWMState *s)
{
    xpwm_latch(s);
    s->active_pulses = s->pulse_count;
    s->status |= XPWM_UPDATED;
    if (xpwm_fifo_mode(s)) {
        while (xpwm_fifo_load(s) && !s->active_pulses &&
               !(s->config & XPWM_SW_UPDATE)) {
            xpwm_latch(s);
            s->active_pulses = s->pulse_count;
        }
    }
    if (s->active_pulses == UINT32_MAX) {
        s->status |= XPWM_FORCE_PULSE;
    }
}

static void xpwm_schedule(ArtInChipXPWMState *s, uint32_t count)
{
    ptimer_stop(s->timer);
    s->next_count = 0;
    ptimer_set_count(s->timer, 0);
    if (xpwm_enabled(s) && s->active_period) {
        s->next_count = s->active_period;
        if (s->active_compare > count && s->active_compare < s->active_period) {
            s->next_count = s->active_compare;
        }
        ptimer_set_count(s->timer, s->next_count - count);
        if (clock_is_enabled(s->clock)) {
            ptimer_run(s->timer, 1);
        }
    }
    xpwm_update_pins(s, count);
}

static void xpwm_tick(void *opaque)
{
    ArtInChipXPWMState *s = opaque;
    uint32_t count = s->next_count;

    if (count == s->active_period) {
        s->status |= XPWM_AT_PERIOD | XPWM_AT_ZERO;
        if (s->config & XPWM_PULSE_MODE) {
            if (++s->sent_pulses == s->pulse_limit &&
                (s->config & XPWM_LIMIT_ENABLE)) {
                s->limit_hit = true;
                s->status |= XPWM_LIMIT_HIT;
            }
            if (s->active_pulses == UINT32_MAX) {
                xpwm_latch(s);
            } else if (--s->active_pulses == 0) {
                xpwm_pulse_update(s);
            }
        } else {
            xpwm_latch(s);
        }
        count = 0;
    }
    if (count == s->active_compare) {
        s->status |= XPWM_AT_COMPARE;
    }
    xpwm_schedule(s, count);
}

static void xpwm_clock_changed(void *opaque, ClockEvent event)
{
    ArtInChipXPWMState *s = opaque;

    ptimer_transaction_begin(s->timer);
    if (clock_is_enabled(s->clock)) {
        ptimer_set_period_from_clock(s->timer, s->clock,
                                     extract32(s->config, 16, 10) + 1);
        if (xpwm_enabled(s) && s->active_period) {
            ptimer_run(s->timer, 1);
        }
    } else {
        ptimer_stop(s->timer);
    }
    ptimer_transaction_commit(s->timer);
    xpwm_update_pins(s, xpwm_count(s));
}

static uint64_t xpwm_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipXPWMState *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return 0;
    }
    switch (offset) {
    case XPWM_CONFIG:
        return s->config;
    case XPWM_CHANNEL:
        return s->channel;
    case XPWM_STATUS:
        return s->status;
    case XPWM_IRQ_ENABLE:
        return s->irq_enable;
    case XPWM_FIFO_FLUSH:
        return s->fifo_count << 16;
    case XPWM_RESUME:
    case XPWM_LIMIT_RESTART:
        return 0;
    case XPWM_PULSE_STATUS:
        return s->sent_pulses;
    case XPWM_COUNT:
        return xpwm_count(s);
    case XPWM_PERIOD:
        return s->period;
    case XPWM_PULSES:
        return s->pulse_count;
    case XPWM_PULSE_LIMIT:
        return s->pulse_limit;
    case XPWM_COMPARE:
        return s->compare;
    case 0xfc:
        return s->v11 ? 0x101 : 0x100;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: register 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        return 0;
    }
}

static void xpwm_write(void *opaque, hwaddr offset, uint64_t value,
                       unsigned size)
{
    ArtInChipXPWMState *s = opaque;
    bool enabled = xpwm_enabled(s);
    uint32_t old_config = s->config;
    bool available = xpwm_fifo_available(s);
    uint32_t count = xpwm_count(s);

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    switch (offset) {
    case XPWM_CONFIG:
        s->config = value & 0x0fffffdf;
        if (!available && xpwm_fifo_available(s)) {
            s->status |= XPWM_FIFO_AVAIL;
        }
        break;
    case XPWM_CHANNEL:
        s->channel = value & 0x1f;
        break;
    case XPWM_STATUS:
        s->status &= ~value;
        xpwm_update_pins(s, count);
        return;
    case XPWM_IRQ_ENABLE:
        s->irq_enable = value & XPWM_IRQ_MASK;
        xpwm_update_pins(s, count);
        return;
    case XPWM_FIFO_FLUSH:
        if (value & 1) {
            s->fifo_count = 0;
            if (!available && xpwm_fifo_available(s)) {
                s->status |= XPWM_FIFO_AVAIL;
            }
        }
        xpwm_update_pins(s, count);
        return;
    case ARTINCHIP_XPWM_FIFO:
        if (!xpwm_fifo_mode(s)) {
            return;
        }
        if (s->fifo_count == xpwm_fifo_capacity(s)) {
            s->status |= XPWM_FIFO_FULL;
        } else {
            s->fifo[s->fifo_count++] = value;
            if (s->fifo_count == 3 && (s->config & XPWM_ENABLE) &&
                !(s->config & XPWM_SW_UPDATE) && !s->active_pulses) {
                xpwm_pulse_update(s);
                goto reschedule;
            }
        }
        xpwm_update_pins(s, count);
        return;
    case XPWM_RESUME:
        if (value & BIT(4)) {
            s->sent_pulses = 0;
        }
        if ((value & 1) && (s->config & XPWM_ENABLE) &&
            (s->config & XPWM_PULSE_MODE)) {
            xpwm_pulse_update(s);
            count = 0;
            goto reschedule;
        }
        return;
    case XPWM_LIMIT_RESTART:
        if (value & 1) {
            s->limit_hit = false;
            goto reschedule;
        }
        return;
    case XPWM_PERIOD:
        s->period = value;
        break;
    case XPWM_COMPARE:
        s->compare = value;
        break;
    case XPWM_PULSES:
        s->pulse_count = value;
        if ((s->config & (XPWM_ENABLE | XPWM_PULSE_MODE | XPWM_SW_UPDATE)) ==
            (XPWM_ENABLE | XPWM_PULSE_MODE) && !xpwm_fifo_mode(s) &&
            !s->active_pulses) {
            xpwm_pulse_update(s);
            goto reschedule;
        }
        return;
    case XPWM_PULSE_LIMIT:
        s->pulse_limit = value;
        return;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: register 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        return;
    }
    if (s->config & XPWM_PULSE_MODE) {
        if (offset == XPWM_CONFIG && (s->config & XPWM_ENABLE) &&
            (!(old_config & XPWM_ENABLE) || !(old_config & XPWM_PULSE_MODE))) {
            s->sent_pulses = 0;
            s->limit_hit = false;
            xpwm_pulse_update(s);
        } else if (offset != XPWM_CONFIG) {
            xpwm_update_pins(s, count);
            return;
        }
    } else if (!enabled || !xpwm_enabled(s) || !s->active_period ||
        (s->channel & XPWM_IMMEDIATE)) {
        xpwm_latch(s);
    } else if (offset != XPWM_CONFIG) {
        xpwm_update_pins(s, count);
        return;
    }
reschedule:
    if (count >= s->active_period || !enabled || !xpwm_enabled(s)) {
        count = 0;
    }
    ptimer_transaction_begin(s->timer);
    if (offset == XPWM_CONFIG) {
        ptimer_set_period_from_clock(s->timer, s->clock,
                                     extract32(s->config, 16, 10) + 1);
    }
    xpwm_schedule(s, count);
    ptimer_transaction_commit(s->timer);
}

static const MemoryRegionOps xpwm_ops = {
    .read = xpwm_read,
    .write = xpwm_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void xpwm_reset(Object *obj, ResetType type)
{
    ArtInChipXPWMState *s = ARTINCHIP_XPWM(obj);

    s->config = 0xc00;
    s->channel = 0;
    s->status = 0;
    s->irq_enable = 0;
    s->period = 0;
    s->compare = 0;
    s->active_period = 0;
    s->active_compare = 0;
    s->fifo_count = 0;
    s->pulse_count = 0;
    s->active_pulses = 0;
    s->sent_pulses = 0;
    s->pulse_limit = 0;
    s->limit_hit = false;
    ptimer_transaction_begin(s->timer);
    if (clock_is_enabled(s->clock)) {
        ptimer_set_period_from_clock(s->timer, s->clock, 1);
    }
    xpwm_schedule(s, 0);
    ptimer_transaction_commit(s->timer);
}

static void xpwm_reset_input(void *opaque, int index, int level)
{
    if (level) {
        device_cold_reset(DEVICE(opaque));
    }
}

static void xpwm_init(Object *obj)
{
    ArtInChipXPWMState *s = ARTINCHIP_XPWM(obj);

    s->timer = ptimer_init(xpwm_tick, s, PTIMER_POLICY_NO_COUNTER_ROUND_DOWN);
    s->clock = qdev_init_clock_in(DEVICE(obj), "clock", xpwm_clock_changed, s,
                                 ClockUpdate);
    qdev_init_gpio_in_named(DEVICE(obj), xpwm_reset_input, "reset", 1);
    qdev_init_gpio_out_named(DEVICE(obj), &s->output, "pwm", 1);
    qdev_init_gpio_out_named(DEVICE(obj), &s->tx_request, "tx-request", 1);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
    memory_region_init_io(&s->mmio, obj, &xpwm_ops, s,
                          TYPE_ARTINCHIP_XPWM, 0x100);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->mmio);
}

static void xpwm_finalize(Object *obj)
{
    ptimer_free(ARTINCHIP_XPWM(obj)->timer);
}

static int xpwm_post_load(void *opaque, int version)
{
    ArtInChipXPWMState *s = opaque;

    if (s->fifo_count > xpwm_fifo_capacity(s)) {
        return -EINVAL;
    }
    xpwm_update_pins(s, xpwm_count(s));
    return 0;
}

static bool xpwm_pulses_needed(void *opaque)
{
    ArtInChipXPWMState *s = opaque;

    return s->fifo_count || s->pulse_count || s->active_pulses ||
           s->sent_pulses || s->pulse_limit || s->limit_hit;
}

static const VMStateDescription vmstate_xpwm_pulses = {
    .name = TYPE_ARTINCHIP_XPWM "/pulses",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = xpwm_pulses_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(fifo, ArtInChipXPWMState, XPWM_FIFO_WORDS),
        VMSTATE_UINT32(pulse_count, ArtInChipXPWMState),
        VMSTATE_UINT32(active_pulses, ArtInChipXPWMState),
        VMSTATE_UINT32(sent_pulses, ArtInChipXPWMState),
        VMSTATE_UINT32(pulse_limit, ArtInChipXPWMState),
        VMSTATE_UINT8(fifo_count, ArtInChipXPWMState),
        VMSTATE_BOOL(limit_hit, ArtInChipXPWMState),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_xpwm = {
    .name = TYPE_ARTINCHIP_XPWM,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = xpwm_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(config, ArtInChipXPWMState),
        VMSTATE_UINT32(channel, ArtInChipXPWMState),
        VMSTATE_UINT32(status, ArtInChipXPWMState),
        VMSTATE_UINT32(irq_enable, ArtInChipXPWMState),
        VMSTATE_UINT32(period, ArtInChipXPWMState),
        VMSTATE_UINT32(compare, ArtInChipXPWMState),
        VMSTATE_UINT32(active_period, ArtInChipXPWMState),
        VMSTATE_UINT32(active_compare, ArtInChipXPWMState),
        VMSTATE_UINT32(next_count, ArtInChipXPWMState),
        VMSTATE_CLOCK(clock, ArtInChipXPWMState),
        VMSTATE_PTIMER(timer, ArtInChipXPWMState),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_xpwm_pulses,
        NULL,
    },
};

static const Property xpwm_properties[] = {
    DEFINE_PROP_BOOL("v11", ArtInChipXPWMState, v11, false),
};

static void xpwm_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    RESETTABLE_CLASS(klass)->phases.hold = xpwm_reset;
    dc->vmsd = &vmstate_xpwm;
    dc->user_creatable = false;
    device_class_set_props(dc, xpwm_properties);
}

static const TypeInfo xpwm_info = {
    .name = TYPE_ARTINCHIP_XPWM,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ArtInChipXPWMState),
    .instance_init = xpwm_init,
    .instance_finalize = xpwm_finalize,
    .class_init = xpwm_class_init,
};

static void xpwm_register_types(void)
{
    type_register_static(&xpwm_info);
}

type_init(xpwm_register_types)
