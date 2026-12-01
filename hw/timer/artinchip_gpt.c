/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "hw/core/clock.h"
#include "hw/core/irq.h"
#include "hw/core/ptimer.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/sysbus.h"
#include "hw/timer/artinchip_gpt.h"
#include "migration/vmstate.h"

#define GPT_CTL        0x00
#define GPT_CLK        0x04
#define GPT_IRQ_EN     0x08
#define GPT_IRQ_STA    0x0c
#define GPT_COUNT      0x10
#define GPT_MAX        0x14
#define GPT_CLEAR      0x1c
#define GPT_VERSION    0xfc

#define GPT_ENABLE     BIT(0)
#define GPT_PERIODIC   BIT(4)
#define GPT_TRIGGER    MAKE_64BIT_MASK(8, 2)
#define GPT_DONE       BIT(24)
#define GPT_MAX_IRQ    BIT(0)
#define GPT_CTL_MASK   0x00fff31f
#define GPT_DIV_MASK   0x7ffff

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipGPT, ARTINCHIP_GPT)

struct ArtInChipGPT {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clock;
    qemu_irq irq;
    ptimer_state *timer;
    uint32_t ctl;
    uint32_t divider;
    uint32_t maximum;
    bool done;
    bool irq_enable;
    bool irq_status;
};

static void gpt_update_irq(ArtInChipGPT *s)
{
    qemu_set_irq(s->irq, clock_is_enabled(s->clock) &&
                 s->irq_enable && s->irq_status);
}

static uint32_t gpt_count(ArtInChipGPT *s)
{
    return ptimer_get_limit(s->timer) - ptimer_get_count(s->timer);
}

static void gpt_load_count(ArtInChipGPT *s, uint32_t count)
{
    uint64_t limit = (uint64_t)s->maximum + 1;
    uint64_t distance = limit + (count >= limit ? BIT_ULL(32) : 0) - count;

    ptimer_set_limit(s->timer, limit, 0);
    ptimer_set_count(s->timer, distance);
}

static void gpt_expire(void *opaque)
{
    ArtInChipGPT *s = opaque;

    s->irq_status = true;
    if (!(s->ctl & GPT_PERIODIC)) {
        s->done = true;
        gpt_load_count(s, 0);
    }
    gpt_update_irq(s);
}

static void gpt_update_timer(ArtInChipGPT *s)
{
    unsigned divisor = s->divider + 1;
    uint64_t rate = clock_get_hz(s->clock);

    if (!clock_is_enabled(s->clock) || !(s->ctl & GPT_ENABLE) ||
        (s->ctl & GPT_TRIGGER) || s->done) {
        ptimer_stop(s->timer);
        return;
    }
    if (rate >= divisor && rate <= UINT32_MAX && rate % divisor == 0) {
        ptimer_set_freq(s->timer, rate / divisor);
    } else {
        ptimer_set_period_from_clock(s->timer, s->clock, divisor);
    }
    ptimer_run(s->timer, !(s->ctl & GPT_PERIODIC));
}

static void gpt_clock_update(void *opaque, ClockEvent event)
{
    ArtInChipGPT *s = opaque;

    ptimer_transaction_begin(s->timer);
    gpt_update_timer(s);
    ptimer_transaction_commit(s->timer);
    gpt_update_irq(s);
}

static uint64_t gpt_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipGPT *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return 0;
    }
    switch (offset) {
    case GPT_CTL:
        return s->ctl | (s->done ? GPT_DONE : 0);
    case GPT_CLK:
        return s->divider;
    case GPT_IRQ_EN:
        return s->irq_enable;
    case GPT_IRQ_STA:
        return s->irq_status;
    case GPT_COUNT:
        return gpt_count(s);
    case GPT_MAX:
        return s->maximum;
    case GPT_CLEAR:
        return 0;
    case GPT_VERSION:
        return 0x100;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        return 0;
    }
}

static void gpt_write(void *opaque, hwaddr offset, uint64_t value,
                      unsigned size)
{
    ArtInChipGPT *s = opaque;
    uint32_t count;

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    if (offset == GPT_IRQ_EN) {
        s->irq_enable = value & GPT_MAX_IRQ;
        gpt_update_irq(s);
        return;
    }
    if (offset == GPT_IRQ_STA) {
        s->irq_status &= !(value & GPT_MAX_IRQ);
        gpt_update_irq(s);
        return;
    }

    ptimer_transaction_begin(s->timer);
    switch (offset) {
    case GPT_CTL:
        if (!(value & GPT_ENABLE) || (value & GPT_PERIODIC)) {
            s->done = false;
        }
        s->ctl = value & GPT_CTL_MASK;
        gpt_update_timer(s);
        break;
    case GPT_CLK:
        s->divider = value & GPT_DIV_MASK;
        gpt_update_timer(s);
        break;
    case GPT_COUNT:
        gpt_load_count(s, value);
        break;
    case GPT_MAX:
        count = gpt_count(s);
        s->maximum = value;
        gpt_load_count(s, count);
        break;
    case GPT_CLEAR:
        if (value & 1) {
            gpt_load_count(s, 0);
        }
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        break;
    }
    ptimer_transaction_commit(s->timer);
}

static const MemoryRegionOps gpt_ops = {
    .read = gpt_read,
    .write = gpt_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void gpt_reset(Object *obj, ResetType type)
{
    ArtInChipGPT *s = ARTINCHIP_GPT(obj);

    s->ctl = 0;
    s->divider = 0;
    s->maximum = 0;
    s->done = false;
    s->irq_enable = false;
    s->irq_status = false;
    ptimer_transaction_begin(s->timer);
    ptimer_stop(s->timer);
    gpt_load_count(s, 0);
    ptimer_transaction_commit(s->timer);
    gpt_update_irq(s);
}

static void gpt_reset_input(void *opaque, int line, int level)
{
    if (level) {
        device_cold_reset(opaque);
    }
}

static void gpt_init(Object *obj)
{
    ArtInChipGPT *s = ARTINCHIP_GPT(obj);
    DeviceState *dev = DEVICE(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    s->timer = ptimer_init(gpt_expire, s, PTIMER_POLICY_NO_COUNTER_ROUND_DOWN |
                                       PTIMER_POLICY_TRIGGER_ONLY_ON_DECREMENT);
    s->clock = qdev_init_clock_in(dev, "clock", gpt_clock_update, s,
                                 ClockUpdate);
    qdev_init_gpio_in_named(dev, gpt_reset_input, "reset", 1);
    memory_region_init_io(&s->mmio, obj, &gpt_ops, s, TYPE_ARTINCHIP_GPT, 0x100);
    sysbus_init_mmio(sbd, &s->mmio);
    sysbus_init_irq(sbd, &s->irq);
}

static void gpt_finalize(Object *obj)
{
    ArtInChipGPT *s = ARTINCHIP_GPT(obj);

    ptimer_free(s->timer);
}

static int gpt_post_load(void *opaque, int version_id)
{
    gpt_update_irq(opaque);
    return 0;
}

static const VMStateDescription gpt_vmstate = {
    .name = TYPE_ARTINCHIP_GPT,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = gpt_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_CLOCK(clock, ArtInChipGPT),
        VMSTATE_PTIMER(timer, ArtInChipGPT),
        VMSTATE_UINT32(ctl, ArtInChipGPT),
        VMSTATE_UINT32(divider, ArtInChipGPT),
        VMSTATE_UINT32(maximum, ArtInChipGPT),
        VMSTATE_BOOL(done, ArtInChipGPT),
        VMSTATE_BOOL(irq_enable, ArtInChipGPT),
        VMSTATE_BOOL(irq_status, ArtInChipGPT),
        VMSTATE_END_OF_LIST()
    },
};

static void gpt_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->vmsd = &gpt_vmstate;
    dc->user_creatable = false;
    RESETTABLE_CLASS(klass)->phases.hold = gpt_reset;
}

static const TypeInfo gpt_info = {
    .name = TYPE_ARTINCHIP_GPT,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ArtInChipGPT),
    .instance_init = gpt_init,
    .instance_finalize = gpt_finalize,
    .class_init = gpt_class_init,
};

static void gpt_register_types(void)
{
    type_register_static(&gpt_info);
}

type_init(gpt_register_types)
