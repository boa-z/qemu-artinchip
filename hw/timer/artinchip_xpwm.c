/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "hw/core/clock.h"
#include "hw/core/irq.h"
#include "hw/core/ptimer.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/sysbus.h"
#include "hw/timer/artinchip_xpwm.h"
#include "migration/vmstate.h"

#define XPWM_CONFIG       0x00
#define XPWM_CHANNEL      0x04
#define XPWM_STATUS       0x08
#define XPWM_IRQ_ENABLE   0x0c
#define XPWM_COUNT        0x28
#define XPWM_PERIOD       0x50
#define XPWM_COMPARE      0x60
#define XPWM_ENABLE       BIT(0)
#define XPWM_PULSE_MODE   BIT(1)
#define XPWM_IMMEDIATE    BIT(0)
#define XPWM_INVERT       BIT(1)
#define XPWM_IDLE_HIGH    BIT(2)
#define XPWM_AT_ZERO      BIT(0)
#define XPWM_AT_PERIOD    BIT(1)
#define XPWM_UPDATED      BIT(2)
#define XPWM_AT_COMPARE   BIT(8)
#define XPWM_IRQ_MASK     0x1ff

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipXPWMState, ARTINCHIP_XPWM)

struct ArtInChipXPWMState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clock;
    ptimer_state *timer;
    qemu_irq irq;
    qemu_irq output;
    uint32_t config;
    uint32_t channel;
    uint32_t status;
    uint32_t irq_enable;
    uint32_t period;
    uint32_t compare;
    uint32_t active_period;
    uint32_t active_compare;
    uint32_t next_count;
};

static bool xpwm_enabled(ArtInChipXPWMState *s)
{
    return (s->config & (XPWM_ENABLE | XPWM_PULSE_MODE)) == XPWM_ENABLE;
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
    qemu_set_irq(s->irq, (s->status & s->irq_enable) != 0);
}

static void xpwm_latch(ArtInChipXPWMState *s)
{
    if (s->active_period != s->period || s->active_compare != s->compare) {
        s->status |= XPWM_UPDATED;
    }
    s->active_period = s->period;
    s->active_compare = s->compare;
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
        xpwm_latch(s);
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
    case XPWM_COUNT:
        return xpwm_count(s);
    case XPWM_PERIOD:
        return s->period;
    case XPWM_COMPARE:
        return s->compare;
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
    uint32_t count = xpwm_count(s);

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    switch (offset) {
    case XPWM_CONFIG:
        s->config = value & 0x0fffffdf;
        if ((s->config & (XPWM_ENABLE | XPWM_PULSE_MODE)) ==
            (XPWM_ENABLE | XPWM_PULSE_MODE)) {
            qemu_log_mask(LOG_UNIMP, "artinchip-xpwm: pulse output mode\n");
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
    case XPWM_PERIOD:
        s->period = value;
        break;
    case XPWM_COMPARE:
        s->compare = value;
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: register 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        return;
    }
    if (!enabled || !xpwm_enabled(s) || !s->active_period ||
        (s->channel & XPWM_IMMEDIATE)) {
        xpwm_latch(s);
    } else if (offset != XPWM_CONFIG) {
        xpwm_update_pins(s, count);
        return;
    }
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

    xpwm_update_pins(s, xpwm_count(s));
    return 0;
}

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
};

static void xpwm_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    RESETTABLE_CLASS(klass)->phases.hold = xpwm_reset;
    dc->vmsd = &vmstate_xpwm;
    dc->user_creatable = false;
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
