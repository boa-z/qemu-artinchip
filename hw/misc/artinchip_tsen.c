/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/misc/artinchip_tsen.h"
#include "migration/vmstate.h"
#include "system/runstate.h"

#define TSEN_CONTROL         0x000
#define TSEN_IRQ             0x004
#define TSEN_NUM             0x008
#define TSEN_ACQ             0x010
#define TSEN_CHANNEL_BASE    0x100
#define TSEN_CHANNEL_STRIDE  0x020
#define TSEN_VERSION         0xffc
#define TSEN_CFG             0x00
#define TSEN_INTERVAL        0x04
#define TSEN_FILTER          0x08
#define TSEN_DATA            0x0c
#define TSEN_CHANNEL_IRQ     0x10
#define TSEN_HIGH_ALARM      0x14
#define TSEN_LOW_ALARM       0x18
#define TSEN_OTP_THRESHOLD   0x1c
#define TSEN_CHANNELS        2
#define TSEN_SINGLE          BIT(0)
#define TSEN_PERIODIC        BIT(1)
#define TSEN_READY           BIT(16)
#define TSEN_OVERRUN         BIT(17)
#define TSEN_IRQ_FLAGS       (TSEN_READY | TSEN_OVERRUN)
#define TSEN_IRQ_ENABLE      0x0f03
#define TSEN_IRQ_CHANNELS    0x3
#define TSEN_HIGH_FLAG       24
#define TSEN_LOW_FLAG        26
#define TSEN_ALARM_ENABLE    BIT(31)
#define TSEN_ALARM_FLAGS     (0xf << TSEN_HIGH_FLAG)
#define TSEN_OTP_FLAG        BIT(28)
#define TSEN_OTP_MODE        (0xf << 12)
#define TSEN_OTP_IRQ         (0x5 << 12)
#define TSEN_OTP_RESET       (0xa << 12)
#define TSEN_ADC_MASK        0xfff
#define TSEN_V121_ACQ_MASK   0x70fff

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipTSENState, ARTINCHIP_TSEN)

typedef struct TSENChannel {
    ArtInChipTSENState *controller;
    unsigned index;
    QEMUTimer timer;
    uint32_t regs[TSEN_LOW_ALARM / 4 + 1];
} TSENChannel;

struct ArtInChipTSENState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clock;
    qemu_irq irq;
    qemu_irq overtemp_reset;
    uint32_t control;
    uint32_t irq_enable;
    uint32_t acquisition;
    uint32_t otp_threshold;
    uint16_t sample_code[TSEN_CHANNELS];
    uint8_t alarm_active[TSEN_CHANNELS];
    bool v121;
    bool v20;
    TSENChannel channels[TSEN_CHANNELS];
};

static unsigned tsen_channel_count(const ArtInChipTSENState *s)
{
    return s->v20 ? 1 : TSEN_CHANNELS;
}

static uint32_t tsen_pending(ArtInChipTSENState *s)
{
    uint32_t pending = 0;
    uint32_t mask = s->v121 || s->v20 ? TSEN_IRQ_ENABLE : TSEN_IRQ_CHANNELS;

    for (unsigned index = 0; index < tsen_channel_count(s); index++) {
        uint32_t irq = s->channels[index].regs[TSEN_CHANNEL_IRQ / 4];

        if (((irq >> 16) & irq & mask) ||
            (s->v20 && (irq & TSEN_OTP_FLAG) &&
             (irq & TSEN_OTP_MODE) == TSEN_OTP_IRQ)) {
            pending |= BIT(index);
        }
    }
    return pending;
}

static void tsen_update_irq(ArtInChipTSENState *s)
{
    qemu_set_irq(s->irq, clock_is_enabled(s->clock) &&
                 (tsen_pending(s) & s->irq_enable));
}

static void tsen_schedule(TSENChannel *channel)
{
    ArtInChipTSENState *s = channel->controller;
    uint32_t cfg = channel->regs[TSEN_CFG / 4];
    uint32_t enable = BIT(0) | BIT(16 + channel->index);
    uint64_t ticks;

    if (!clock_is_enabled(s->clock) || (s->control & enable) != enable ||
        !(cfg & (TSEN_SINGLE | TSEN_PERIODIC))) {
        timer_del(&channel->timer);
        return;
    }

    ticks = (s->v121 ? extract32(s->acquisition, 0, 12) :
             extract32(s->control, 8, 8)) + extract32(cfg, 8, 8) + 2;
    ticks <<= channel->regs[TSEN_FILTER / 4];
    if (cfg & TSEN_PERIODIC) {
        uint32_t interval = channel->regs[TSEN_INTERVAL / 4];

        if (s->v121 || s->v20) {
            ticks = MAX(ticks, MAX(interval >> 16, 1) *
                        (uint64_t)((interval & 0xffff) + 1));
        } else {
            ticks = MAX(ticks, interval);
        }
    }
    timer_mod(&channel->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
               MAX(1, clock_ticks_to_ns(s->clock, ticks)));
}

static void tsen_alarm(TSENChannel *channel, uint16_t code, bool low)
{
    ArtInChipTSENState *s = channel->controller;
    uint8_t *active = &s->alarm_active[channel->index];
    unsigned offset = low ? TSEN_LOW_ALARM : TSEN_HIGH_ALARM;
    uint32_t limit = channel->regs[offset / 4];
    uint32_t threshold = extract32(limit, 0, 12);
    uint32_t release = extract32(limit, 16, 12);
    unsigned flag = low ? TSEN_LOW_FLAG : TSEN_HIGH_FLAG;
    uint32_t *irq = &channel->regs[TSEN_CHANNEL_IRQ / 4];

    if (!(limit & TSEN_ALARM_ENABLE)) {
        return;
    }
    if (*active & BIT(low)) {
        if (low ? code > release : code < release) {
            *active &= ~BIT(low);
            *irq |= BIT(flag + 1);
        }
    } else if (low ? code < threshold : code > threshold) {
        *active |= BIT(low);
        *irq |= BIT(flag);
    }
}

static void tsen_sample(void *opaque)
{
    TSENChannel *channel = opaque;
    ArtInChipTSENState *s = channel->controller;
    uint16_t code = s->sample_code[channel->index] & TSEN_ADC_MASK;
    uint32_t *irq = &channel->regs[TSEN_CHANNEL_IRQ / 4];

    channel->regs[TSEN_DATA / 4] = code;
    if ((s->v121 || s->v20) && (channel->regs[TSEN_CFG / 4] & TSEN_PERIODIC)) {
        tsen_alarm(channel, code, false);
        tsen_alarm(channel, code, true);
        if (s->v20 && (s->otp_threshold & TSEN_ALARM_ENABLE) &&
            code > (s->otp_threshold & TSEN_ADC_MASK)) {
            *irq |= TSEN_OTP_FLAG;
            if ((*irq & TSEN_OTP_MODE) == TSEN_OTP_RESET) {
                qemu_irq_pulse(s->overtemp_reset);
                qemu_system_reset_request(SHUTDOWN_CAUSE_GUEST_RESET);
            }
        }
    }
    if (*irq & TSEN_READY) {
        *irq |= TSEN_OVERRUN;
    }
    *irq |= TSEN_READY;
    channel->regs[TSEN_CFG / 4] &= ~TSEN_SINGLE;
    tsen_schedule(channel);
    tsen_update_irq(s);
}

static void tsen_clock_update(void *opaque, ClockEvent event)
{
    ArtInChipTSENState *s = opaque;

    for (unsigned index = 0; index < tsen_channel_count(s); index++) {
        tsen_schedule(&s->channels[index]);
    }
    tsen_update_irq(s);
}

static TSENChannel *tsen_channel(ArtInChipTSENState *s, hwaddr *offset)
{
    hwaddr index;

    if (*offset < TSEN_CHANNEL_BASE) {
        return NULL;
    }
    index = (*offset - TSEN_CHANNEL_BASE) / TSEN_CHANNEL_STRIDE;
    if (index >= tsen_channel_count(s)) {
        return NULL;
    }
    *offset = (*offset - TSEN_CHANNEL_BASE) % TSEN_CHANNEL_STRIDE;
    return *offset <= TSEN_LOW_ALARM ? &s->channels[index] : NULL;
}

static uint64_t tsen_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipTSENState *s = opaque;
    TSENChannel *channel;

    if (!clock_is_enabled(s->clock)) {
        return 0;
    }
    switch (offset) {
    case TSEN_CONTROL:
        return s->control | (s->v121 ? 0x2f30 : s->v20 ? 0x30 : 0);
    case TSEN_IRQ:
        return s->irq_enable | (tsen_pending(s) << 16);
    case TSEN_NUM:
        return s->v121 ? 4 : 0;
    case TSEN_ACQ:
        return s->v121 ? s->acquisition : 0;
    case TSEN_CHANNEL_BASE + TSEN_OTP_THRESHOLD:
        return s->v20 ? s->otp_threshold : 0;
    case TSEN_VERSION:
        return s->v121 ? 0x121 : s->v20 ? 0x200 : 0x100;
    default:
        channel = tsen_channel(s, &offset);
        if (channel && (s->v121 || s->v20) && offset == TSEN_CFG) {
            unsigned adc_channel = channel->index + (s->v20 ? 12 : 8);

            return channel->regs[TSEN_CFG / 4] | (adc_channel << 16) |
                   (timer_pending(&channel->timer) ? BIT(2) : 0);
        }
        return channel ? channel->regs[offset / 4] : 0;
    }
}

static void tsen_write(void *opaque, hwaddr offset, uint64_t value,
                       unsigned size)
{
    ArtInChipTSENState *s = opaque;
    TSENChannel *channel;
    uint32_t *reg;

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    if (offset == TSEN_CONTROL) {
        s->control = value & (s->v121 ? 0x00030001 :
                              s->v20 ? 0x0001ff01 : 0x0033ff01);
        tsen_clock_update(s, ClockUpdate);
        return;
    }
    if (offset == TSEN_IRQ) {
        s->irq_enable = value & (s->v20 ? BIT(0) : TSEN_IRQ_CHANNELS);
        tsen_update_irq(s);
        return;
    }
    if (s->v121 && offset == TSEN_ACQ) {
        s->acquisition = value & TSEN_V121_ACQ_MASK;
        tsen_clock_update(s, ClockUpdate);
        return;
    }
    if (s->v20 && offset == TSEN_CHANNEL_BASE + TSEN_OTP_THRESHOLD) {
        s->otp_threshold = value & (TSEN_ALARM_ENABLE | TSEN_ADC_MASK);
        return;
    }

    channel = tsen_channel(s, &offset);
    if (!channel) {
        return;
    }
    reg = &channel->regs[offset / 4];
    switch (offset) {
    case TSEN_CFG:
        *reg = value & (s->v121 || s->v20 ? 0x0800ff13 : 0x8800ff13);
        tsen_schedule(channel);
        break;
    case TSEN_INTERVAL:
        *reg = value;
        tsen_schedule(channel);
        break;
    case TSEN_FILTER:
        *reg = value & 3;
        tsen_schedule(channel);
        break;
    case TSEN_CHANNEL_IRQ:
        *reg = (*reg & (TSEN_IRQ_FLAGS |
                        (s->v121 || s->v20 ? TSEN_ALARM_FLAGS : 0) |
                        (s->v20 ? TSEN_OTP_FLAG : 0)) & ~value) |
               (value & (TSEN_IRQ_ENABLE | (s->v20 ? TSEN_OTP_MODE : 0)));
        tsen_update_irq(s);
        break;
    case TSEN_HIGH_ALARM:
    case TSEN_LOW_ALARM:
        *reg = value & 0x8fff0fff;
        if ((s->v121 || s->v20) && !(*reg & TSEN_ALARM_ENABLE)) {
            s->alarm_active[channel->index] &= ~BIT(offset == TSEN_LOW_ALARM);
        } else if (!s->v121 && !s->v20 && (*reg & TSEN_ALARM_ENABLE)) {
            qemu_log_mask(LOG_UNIMP, "artinchip-tsen: alarm thresholds\n");
        }
        break;
    }
}

static const MemoryRegionOps tsen_ops = {
    .read = tsen_read,
    .write = tsen_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

static void tsen_reset(Object *obj, ResetType type)
{
    ArtInChipTSENState *s = ARTINCHIP_TSEN(obj);

    s->control = s->v20 ? 0x2f00 : 0;
    s->irq_enable = 0;
    s->acquisition = 0x100;
    s->otp_threshold = 0;
    memset(s->alarm_active, 0, sizeof(s->alarm_active));
    for (unsigned index = 0; index < TSEN_CHANNELS; index++) {
        TSENChannel *channel = &s->channels[index];

        timer_del(&channel->timer);
        memset(channel->regs, 0, sizeof(channel->regs));
        if (s->v121 || s->v20) {
            channel->regs[TSEN_CFG / 4] = 0x2f00;
            channel->regs[TSEN_INTERVAL / 4] = 0x016effff;
        }
    }
    tsen_update_irq(s);
}

static void tsen_reset_in(void *opaque, int line, int level)
{
    if (level) {
        device_cold_reset(DEVICE(opaque));
    }
}

static void tsen_init(Object *obj)
{
    ArtInChipTSENState *s = ARTINCHIP_TSEN(obj);

    s->clock = qdev_init_clock_in(DEVICE(s), "clock", tsen_clock_update, s,
                                  ClockUpdate);
    for (unsigned index = 0; index < TSEN_CHANNELS; index++) {
        TSENChannel *channel = &s->channels[index];

        s->sample_code[index] = index ? 1932 : 1930;
        channel->controller = s;
        channel->index = index;
        timer_init_ns(&channel->timer, QEMU_CLOCK_VIRTUAL, tsen_sample,
                      channel);
    }
    qdev_init_gpio_in_named(DEVICE(s), tsen_reset_in, "reset", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->overtemp_reset,
                            "overtemp-reset", 1);
    memory_region_init_io(&s->mmio, obj, &tsen_ops, s, TYPE_ARTINCHIP_TSEN,
                          0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
}

static void tsen_realize(DeviceState *dev, Error **errp)
{
    ArtInChipTSENState *s = ARTINCHIP_TSEN(dev);

    if (s->v121 || s->v20) {
        for (unsigned index = 0; index < tsen_channel_count(s); index++) {
            g_autofree char *name = g_strdup_printf("channel%u-sample-code",
                                                  index);

            object_property_add_uint16_ptr(OBJECT(dev), name,
                                           &s->sample_code[index],
                                           OBJ_PROP_FLAG_READWRITE);
        }
    }
}

static int tsen_post_load(void *opaque, int version_id)
{
    ArtInChipTSENState *s = opaque;

    for (unsigned index = 0; index < TSEN_CHANNELS; index++) {
        if (s->channels[index].regs[TSEN_FILTER / 4] > 3) {
            return -EINVAL;
        }
    }
    tsen_update_irq(s);
    return 0;
}

static const VMStateDescription vmstate_tsen_channel = {
    .name = "artinchip-tsen/channel",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, TSENChannel, TSEN_LOW_ALARM / 4 + 1),
        VMSTATE_TIMER(timer, TSENChannel),
        VMSTATE_END_OF_LIST()
    },
};

static bool tsen_v121_needed(void *opaque)
{
    return ARTINCHIP_TSEN(opaque)->v121;
}

static const VMStateDescription vmstate_tsen_v121 = {
    .name = TYPE_ARTINCHIP_TSEN "/v121",
    .version_id = 2,
    .minimum_version_id = 1,
    .needed = tsen_v121_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(acquisition, ArtInChipTSENState),
        VMSTATE_UINT16_ARRAY_V(sample_code, ArtInChipTSENState,
                               TSEN_CHANNELS, 2),
        VMSTATE_UINT8_ARRAY_V(alarm_active, ArtInChipTSENState,
                              TSEN_CHANNELS, 2),
        VMSTATE_END_OF_LIST()
    },
};

static bool tsen_v20_needed(void *opaque)
{
    return ARTINCHIP_TSEN(opaque)->v20;
}

static const VMStateDescription vmstate_tsen_v20 = {
    .name = TYPE_ARTINCHIP_TSEN "/v20",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = tsen_v20_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(otp_threshold, ArtInChipTSENState),
        VMSTATE_UINT16(sample_code[0], ArtInChipTSENState),
        VMSTATE_UINT8(alarm_active[0], ArtInChipTSENState),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_tsen = {
    .name = TYPE_ARTINCHIP_TSEN,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = tsen_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(control, ArtInChipTSENState),
        VMSTATE_UINT32(irq_enable, ArtInChipTSENState),
        VMSTATE_CLOCK(clock, ArtInChipTSENState),
        VMSTATE_STRUCT_ARRAY(channels, ArtInChipTSENState, TSEN_CHANNELS, 1,
                             vmstate_tsen_channel, TSENChannel),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_tsen_v121, &vmstate_tsen_v20, NULL,
    },
};

static const Property tsen_properties[] = {
    DEFINE_PROP_BOOL("v121", ArtInChipTSENState, v121, false),
    DEFINE_PROP_BOOL("v20", ArtInChipTSENState, v20, false),
};

static void tsen_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "ArtInChip temperature sensor controller";
    dc->realize = tsen_realize;
    dc->vmsd = &vmstate_tsen;
    device_class_set_props(dc, tsen_properties);
    RESETTABLE_CLASS(klass)->phases.hold = tsen_reset;
}

static const TypeInfo tsen_types[] = {
    {
        .name = TYPE_ARTINCHIP_TSEN,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipTSENState),
        .instance_init = tsen_init,
        .class_init = tsen_class_init,
    },
};

DEFINE_TYPES(tsen_types)
