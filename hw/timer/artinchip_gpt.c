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
#define GPT_COMPARE    0x40
#define GPT_OUTPUT_STRIDE 0x10
#define GPT_OUTPUT_CFG 0x0c
#define GPT_VERSION    0xfc

#define GPT_ENABLE     BIT(0)
#define GPT_PERIODIC   BIT(4)
#define GPT_TRIGGER    MAKE_64BIT_MASK(8, 2)
#define GPT_DONE       BIT(24)
#define GPT_LEVEL      BIT(28)
#define GPT_MAX_IRQ    BIT(0)
#define GPT_TRIGGER_IRQ BIT(1)
#define GPT_COMPARE_MASK (BIT(16) | BIT(17) | BIT(20) | BIT(21))
#define GPT_IRQ_MASK   (GPT_MAX_IRQ | GPT_TRIGGER_IRQ | GPT_COMPARE_MASK)
#define GPT_CTL_MASK   0x00fff31f
#define GPT_DIV_MASK   0x7ffff
#define GPT_OUT_ENABLE BIT(0)
#define GPT_OUT_INITIAL BIT(4)
#define GPT_OUT_MASK    0x3311

#define GPT_OUTPUTS     2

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
    bool triggered;
    bool input_level;
    uint8_t output_level;
    uint32_t compare[GPT_OUTPUTS][2];
    uint32_t output_config[GPT_OUTPUTS];
    qemu_irq output[GPT_OUTPUTS];
    uint32_t ext_irq_enable;
    uint32_t ext_irq_status;
};

static void gpt_update_irq(ArtInChipGPT *s)
{
    qemu_set_irq(s->irq, clock_is_enabled(s->clock) &&
                 ((s->irq_enable && s->irq_status) ||
                  (s->ext_irq_enable & s->ext_irq_status)));
}

static void gpt_drive_output(ArtInChipGPT *s, unsigned output)
{
    qemu_set_irq(s->output[output],
                 (s->output_config[output] & GPT_OUT_ENABLE) &&
                 (s->output_level & BIT(output)));
}

static unsigned gpt_compare_irq(unsigned output, unsigned comparator)
{
    return BIT(16 + output * 4 + comparator);
}

static uint32_t gpt_count(ArtInChipGPT *s)
{
    return ptimer_get_limit(s->timer) - ptimer_get_count(s->timer);
}

static void gpt_load_count(ArtInChipGPT *s, uint32_t count)
{
    uint64_t limit = (uint64_t)s->maximum + 1;
    uint64_t distance;

    for (unsigned output = 0; output < GPT_OUTPUTS; output++) {
        for (unsigned comparator = 0; comparator < 2; comparator++) {
            uint32_t threshold = s->compare[output][comparator];

            if (threshold > count && threshold < limit &&
                ((s->output_config[output] & GPT_OUT_ENABLE) ||
                 (s->ext_irq_enable & gpt_compare_irq(output, comparator)))) {
                limit = threshold;
            }
        }
    }
    distance = limit + (count >= limit ? BIT_ULL(32) : 0) - count;

    ptimer_set_limit(s->timer, limit, 0);
    ptimer_set_count(s->timer, distance);
}

static void gpt_update_timer(ArtInChipGPT *s);

static void gpt_expire(void *opaque)
{
    ArtInChipGPT *s = opaque;
    uint64_t count = ptimer_get_limit(s->timer);

    if (count <= s->maximum) {
        for (unsigned output = 0; output < GPT_OUTPUTS; output++) {
            for (unsigned comparator = 0; comparator < 2; comparator++) {
                if (count != s->compare[output][comparator]) {
                    continue;
                }
                s->ext_irq_status |= gpt_compare_irq(output, comparator);
                switch (extract32(s->output_config[output],
                                  8 + comparator * 4, 2)) {
                case 0:
                    s->output_level &= ~BIT(output);
                    break;
                case 1:
                    s->output_level |= BIT(output);
                    break;
                case 2:
                    s->output_level ^= BIT(output);
                    break;
                }
            }
            gpt_drive_output(s, output);
        }
        gpt_load_count(s, count);
    } else {
        s->irq_status = true;
        s->done = !(s->ctl & GPT_PERIODIC);
        s->triggered = false;
        gpt_load_count(s, 0);
    }
    gpt_update_timer(s);
    gpt_update_irq(s);
}

static void gpt_update_timer(ArtInChipGPT *s)
{
    unsigned divisor = s->divider + 1;
    uint64_t rate = clock_get_hz(s->clock);

    if (!clock_is_enabled(s->clock) || !(s->ctl & GPT_ENABLE) ||
        ((s->ctl & GPT_TRIGGER) && !s->triggered) || s->done) {
        ptimer_stop(s->timer);
        return;
    }
    if (rate >= divisor && rate <= UINT32_MAX && rate % divisor == 0) {
        ptimer_set_freq(s->timer, rate / divisor);
    } else {
        ptimer_set_period_from_clock(s->timer, s->clock, divisor);
    }
    ptimer_run(s->timer, 1);
}

static void gpt_trigger_input(void *opaque, int line, int level)
{
    ArtInChipGPT *s = opaque;
    unsigned trigger = extract32(s->ctl, 8, 2);
    bool rising = level && !s->input_level;
    bool falling = !level && s->input_level;

    s->input_level = !!level;
    if (!clock_is_enabled(s->clock) || !(s->ctl & GPT_ENABLE) ||
        !((rising && (trigger & 1)) || (falling && (trigger & 2)))) {
        return;
    }
    if (s->ctl & MAKE_64BIT_MASK(12, 12)) {
        qemu_log_mask(LOG_UNIMP, "artinchip-gpt: trigger debounce\n");
        return;
    }
    s->triggered = true;
    s->done = false;
    s->ext_irq_status |= GPT_TRIGGER_IRQ;
    ptimer_transaction_begin(s->timer);
    ptimer_stop(s->timer);
    gpt_load_count(s, 0);
    gpt_update_timer(s);
    ptimer_transaction_commit(s->timer);
    gpt_update_irq(s);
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
        return s->ctl | (s->done ? GPT_DONE : 0) |
               (s->input_level ? GPT_LEVEL : 0);
    case GPT_CLK:
        return s->divider;
    case GPT_IRQ_EN:
        return s->irq_enable | s->ext_irq_enable;
    case GPT_IRQ_STA:
        return s->irq_status | s->ext_irq_status;
    case GPT_COUNT:
        return gpt_count(s);
    case GPT_MAX:
        return s->maximum;
    case GPT_CLEAR:
        return 0;
    case GPT_COMPARE ... GPT_COMPARE + GPT_OUTPUTS * GPT_OUTPUT_STRIDE - 1: {
        unsigned output = (offset - GPT_COMPARE) / GPT_OUTPUT_STRIDE;
        unsigned reg = (offset - GPT_COMPARE) % GPT_OUTPUT_STRIDE;

        if (reg <= 4) {
            return s->compare[output][reg / 4];
        }
        if (reg == GPT_OUTPUT_CFG) {
            return s->output_config[output] |
                   (s->output_level & BIT(output) ? GPT_LEVEL : 0);
        }
        break;
    }
    case GPT_VERSION:
        return 0x100;
    }
    qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                  __func__, offset);
    return 0;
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
        uint32_t changed = (s->ext_irq_enable ^ value) & GPT_COMPARE_MASK;

        s->irq_enable = value & GPT_MAX_IRQ;
        s->ext_irq_enable = value & (GPT_IRQ_MASK & ~GPT_MAX_IRQ);
        if (changed) {
            ptimer_transaction_begin(s->timer);
            gpt_load_count(s, gpt_count(s));
            ptimer_transaction_commit(s->timer);
        }
        gpt_update_irq(s);
        return;
    }
    if (offset == GPT_IRQ_STA) {
        s->irq_status &= !(value & GPT_MAX_IRQ);
        s->ext_irq_status &= ~value;
        gpt_update_irq(s);
        return;
    }

    ptimer_transaction_begin(s->timer);
    switch (offset) {
    case GPT_CTL:
        if (!(value & GPT_ENABLE) || (value & GPT_PERIODIC)) {
            s->done = false;
        }
        if (!(value & GPT_ENABLE) || ((value ^ s->ctl) & GPT_TRIGGER)) {
            s->triggered = false;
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
    case GPT_COMPARE ... GPT_COMPARE + GPT_OUTPUTS * GPT_OUTPUT_STRIDE - 1: {
        unsigned output = (offset - GPT_COMPARE) / GPT_OUTPUT_STRIDE;
        unsigned reg = (offset - GPT_COMPARE) % GPT_OUTPUT_STRIDE;

        count = gpt_count(s);
        if (reg <= 4) {
            s->compare[output][reg / 4] = value;
        } else if (reg == GPT_OUTPUT_CFG) {
            if (!(s->output_config[output] & GPT_OUT_ENABLE)) {
                s->output_level = deposit32(s->output_level, output, 1,
                                             !!(value & GPT_OUT_INITIAL));
            }
            s->output_config[output] = value & GPT_OUT_MASK;
            gpt_drive_output(s, output);
        }
        gpt_load_count(s, count);
        break;
    }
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
    s->triggered = false;
    s->input_level = false;
    s->output_level = 0;
    s->ext_irq_enable = 0;
    s->ext_irq_status = 0;
    memset(s->compare, 0, sizeof(s->compare));
    memset(s->output_config, 0, sizeof(s->output_config));
    for (unsigned output = 0; output < GPT_OUTPUTS; output++) {
        gpt_drive_output(s, output);
    }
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
    qdev_init_gpio_in_named(dev, gpt_trigger_input, "trigger-in", 1);
    qdev_init_gpio_out_named(dev, s->output, "compare-out", GPT_OUTPUTS);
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
    ArtInChipGPT *s = opaque;

    for (unsigned output = 0; output < GPT_OUTPUTS; output++) {
        gpt_drive_output(s, output);
    }
    gpt_update_irq(s);
    return 0;
}

static bool gpt_extended_needed(void *opaque)
{
    ArtInChipGPT *s = opaque;

    return s->triggered || s->input_level || s->output_level ||
           s->ext_irq_enable || s->ext_irq_status ||
           s->output_config[0] || s->output_config[1] ||
           s->compare[0][0] || s->compare[0][1] ||
           s->compare[1][0] || s->compare[1][1];
}

static const VMStateDescription gpt_extended_vmstate = {
    .name = TYPE_ARTINCHIP_GPT "/extended",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = gpt_extended_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(triggered, ArtInChipGPT),
        VMSTATE_BOOL(input_level, ArtInChipGPT),
        VMSTATE_UINT8(output_level, ArtInChipGPT),
        VMSTATE_UINT32(ext_irq_enable, ArtInChipGPT),
        VMSTATE_UINT32(ext_irq_status, ArtInChipGPT),
        VMSTATE_UINT32_ARRAY(output_config, ArtInChipGPT, GPT_OUTPUTS),
        VMSTATE_UINT32_2DARRAY(compare, ArtInChipGPT, GPT_OUTPUTS, 2),
        VMSTATE_END_OF_LIST()
    },
};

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
    .subsections = (const VMStateDescription * const []) {
        &gpt_extended_vmstate,
        NULL,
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
