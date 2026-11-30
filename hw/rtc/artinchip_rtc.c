/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/rtc/artinchip_rtc.h"
#include "migration/vmstate.h"

#define RTC_CONTROL         0x000
#define RTC_INIT            0x004
#define RTC_IRQ_ENABLE      0x008
#define RTC_IRQ_STATUS      0x00c
#define RTC_IO1_CONFIG      0x010
#define RTC_SLEEP_CONFIG    0x014
#define RTC_TIME            0x020
#define RTC_ALARM           0x030
#define RTC_CALIBRATION     0x040
#define RTC_ANALOG          0x050
#define RTC_KEY             0x0fc
#define RTC_BACKUP          0x100
#define RTC_WAKE_ADDRESS    0x110
#define RTC_WAKE_STATUS     0x130
#define RTC_BOOT_INFO       0x134
#define RTC_COUNTER         0x800
#define RTC_DETECT          0x804
#define RTC_OSC_IRQ_ENABLE  0x808
#define RTC_OSC_IRQ_STATUS  0x80c
#define RTC_VERSION         0x8fc
#define RTC_SIZE            0x1000

#define RTC_COUNT_ENABLE    BIT(0)
#define RTC_CLOCK_SELECT    BIT(1)
#define RTC_ALARM_ENABLE    BIT(2)
#define RTC_IO_MASK         (3 << 4)
#define RTC_IO_ALARM        (2 << 4)
#define RTC_ALARM_IRQ       BIT(0)
#define RTC_IO_STATUS       BIT(1)
#define RTC_OSC_IRQ         BIT(2)
#define RTC_IO1_EDGE_IRQS   (BIT(7) | BIT(6))
#define RTC_IO_MUX          (BIT(7) | BIT(6))
#define RTC_IO1_CONFIG_MASK (BIT(3) | BIT(2) | BIT(0))
#define RTC_SLEEP_START     BIT(4)
#define RTC_WAKE_STATUS_MASK (BIT(7) | BIT(4) | BIT(0))
#define RTC_UNLOCK          0xac
#define RTC_DETECT_RESET    0x0c000000

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipRTCState, ARTINCHIP_RTC)

struct ArtInChipRTCState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    qemu_irq irq;
    QEMUTimer *timer;
    int64_t epoch_ns;
    uint32_t phase_ns;
    uint32_t seconds;
    uint32_t time_set;
    uint32_t alarm;
    uint32_t detect;
    uint8_t control;
    uint8_t init;
    uint8_t irq_enable;
    uint8_t irq_status;
    uint8_t key;
    uint8_t calibration[2];
    uint8_t analog[4];
    uint8_t backup[16];
    uint8_t io1_config;
    uint8_t osc_irq_enable;
    bool bus_enabled;
    bool v121;
};

static uint64_t artinchip_rtc_elapsed(ArtInChipRTCState *s, int64_t now)
{
    return s->phase_ns + ((s->control & RTC_COUNT_ENABLE) ?
                         MAX(0, now - s->epoch_ns) : 0);
}

static void artinchip_rtc_update_irq(ArtInChipRTCState *s)
{
    qemu_set_irq(s->irq, (s->irq_status & s->irq_enable) != 0);
}

static void artinchip_rtc_schedule(ArtInChipRTCState *s, int64_t now)
{
    uint64_t elapsed;
    uint64_t ticks;
    uint32_t seconds;

    timer_del(s->timer);
    if ((s->control & (RTC_COUNT_ENABLE | RTC_ALARM_ENABLE)) !=
        (RTC_COUNT_ENABLE | RTC_ALARM_ENABLE)) {
        return;
    }

    elapsed = artinchip_rtc_elapsed(s, now);
    seconds = s->seconds + elapsed / NANOSECONDS_PER_SECOND;
    ticks = (uint32_t)(s->alarm - seconds);
    if (!ticks) {
        ticks = 1ULL << 32;
    }
    timer_mod_ns(s->timer, now + ticks * NANOSECONDS_PER_SECOND -
                 elapsed % NANOSECONDS_PER_SECOND);
}

static void artinchip_rtc_alarm(void *opaque)
{
    ArtInChipRTCState *s = opaque;

    s->control &= ~RTC_ALARM_ENABLE;
    s->irq_status |= RTC_ALARM_IRQ;
    if (!s->v121 && (s->control & RTC_IO_MASK) == RTC_IO_ALARM) {
        s->irq_status |= RTC_IO_STATUS;
    }
    artinchip_rtc_update_irq(s);
}

static uint64_t artinchip_rtc_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipRTCState *s = opaque;

    if (!s->bus_enabled) {
        return 0;
    }

    switch (offset) {
    case RTC_CONTROL:
        return s->control;
    case RTC_INIT:
        return s->init;
    case RTC_IRQ_ENABLE:
        return s->irq_enable;
    case RTC_IRQ_STATUS:
        return s->irq_status;
    case RTC_IO1_CONFIG:
        if (s->v121) {
            return s->io1_config;
        }
        break;
    case RTC_SLEEP_CONFIG:
    case RTC_OSC_IRQ_STATUS:
        if (s->v121) {
            return 0;
        }
        break;
    case RTC_TIME ... RTC_TIME + 12:
        return extract32(s->time_set, (offset - RTC_TIME) * 2, 8);
    case RTC_ALARM ... RTC_ALARM + 12:
        return extract32(s->alarm, (offset - RTC_ALARM) * 2, 8);
    case RTC_CALIBRATION ... RTC_CALIBRATION + 4:
        return s->calibration[(offset - RTC_CALIBRATION) / 4];
    case RTC_ANALOG ... RTC_ANALOG + 12:
        return s->analog[(offset - RTC_ANALOG) / 4];
    case RTC_KEY:
        return s->key == RTC_UNLOCK;
    case RTC_BACKUP ... RTC_BACKUP + 60:
        if (s->v121 && (offset < RTC_WAKE_ADDRESS || offset > RTC_BOOT_INFO)) {
            return 0;
        }
        return s->backup[(offset - RTC_BACKUP) / 4];
    case RTC_COUNTER:
        return (uint32_t)(s->seconds + artinchip_rtc_elapsed(
            s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL)) / NANOSECONDS_PER_SECOND);
    case RTC_DETECT:
        return s->detect;
    case RTC_OSC_IRQ_ENABLE:
        if (s->v121) {
            return s->osc_irq_enable;
        }
        break;
    case RTC_VERSION:
        return s->v121 ? 0x102 : 0x100;
    default:
        break;
    }

    qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                  __func__, offset);
    return 0;
}

static void artinchip_rtc_write(void *opaque, hwaddr offset, uint64_t value,
                                unsigned size)
{
    static const uint8_t analog_mask[] = { 0xdf, 0x7f, 0x7f, 0xf3 };
    ArtInChipRTCState *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint64_t elapsed;
    uint8_t mask;
    unsigned index;

    if (!s->bus_enabled) {
        return;
    }
    if (offset == RTC_KEY) {
        s->key = value;
        return;
    }
    if (offset < RTC_COUNTER && s->key != RTC_UNLOCK) {
        return;
    }

    switch (offset) {
    case RTC_CONTROL:
        if ((s->control ^ value) & RTC_COUNT_ENABLE) {
            elapsed = artinchip_rtc_elapsed(s, now);
            s->seconds += elapsed / NANOSECONDS_PER_SECOND;
            s->phase_ns = elapsed % NANOSECONDS_PER_SECOND;
            s->epoch_ns = now;
            if ((value & RTC_COUNT_ENABLE) && s->init) {
                s->seconds = s->time_set;
                s->phase_ns = 0;
                s->init = 0;
            }
        }
        mask = RTC_IO_MASK | RTC_ALARM_ENABLE | RTC_COUNT_ENABLE;
        if (s->v121) {
            mask |= RTC_IO_MUX | RTC_CLOCK_SELECT;
        }
        s->control = value & mask;
        artinchip_rtc_schedule(s, now);
        break;
    case RTC_INIT:
        s->init = value & 1;
        break;
    case RTC_IRQ_ENABLE:
        mask = RTC_ALARM_IRQ | (s->v121 ? RTC_IO1_EDGE_IRQS : RTC_OSC_IRQ);
        s->irq_enable = value & mask;
        artinchip_rtc_update_irq(s);
        break;
    case RTC_IRQ_STATUS:
        s->irq_status &= ~value;
        artinchip_rtc_update_irq(s);
        break;
    case RTC_IO1_CONFIG:
        if (s->v121) {
            s->io1_config = value & RTC_IO1_CONFIG_MASK;
        }
        break;
    case RTC_SLEEP_CONFIG:
        if (s->v121 && (value & RTC_SLEEP_START)) {
            qemu_log_mask(LOG_UNIMP, "artinchip-rtc: sleep is not modeled\n");
        }
        break;
    case RTC_TIME ... RTC_TIME + 12:
        s->time_set = deposit32(s->time_set, (offset - RTC_TIME) * 2, 8, value);
        break;
    case RTC_ALARM ... RTC_ALARM + 12:
        s->alarm = deposit32(s->alarm, (offset - RTC_ALARM) * 2, 8, value);
        artinchip_rtc_schedule(s, now);
        break;
    case RTC_CALIBRATION:
        s->calibration[0] = value;
        break;
    case RTC_CALIBRATION + 4:
        s->calibration[1] = value & 0x83;
        break;
    case RTC_ANALOG ... RTC_ANALOG + 12:
        index = (offset - RTC_ANALOG) / 4;
        mask = analog_mask[index];
        if (s->v121 && index == 0) {
            mask &= ~BIT(6);
        } else if (s->v121 && index == 3) {
            mask |= BIT(3);
        }
        s->analog[index] = value & mask;
        break;
    case RTC_BACKUP ... RTC_BACKUP + 60:
        if (s->v121) {
            if (offset < RTC_WAKE_ADDRESS || offset > RTC_BOOT_INFO) {
                break;
            }
            if (offset == RTC_WAKE_STATUS) {
                value &= RTC_WAKE_STATUS_MASK;
            }
        }
        s->backup[(offset - RTC_BACKUP) / 4] = value;
        break;
    case RTC_DETECT:
        s->detect = value & 0x0fff0001;
        break;
    case RTC_OSC_IRQ_ENABLE:
        if (s->v121) {
            s->osc_irq_enable = value & RTC_OSC_IRQ;
        }
        break;
    case RTC_OSC_IRQ_STATUS:
    case RTC_COUNTER:
    case RTC_VERSION:
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        break;
    }
}

static bool artinchip_rtc_accepts(void *opaque, hwaddr offset, unsigned size,
                                 bool is_write, MemTxAttrs attrs)
{
    return !(offset & 3) && (size == 4 || (size == 1 && offset < RTC_COUNTER));
}

static const MemoryRegionOps artinchip_rtc_ops = {
    .read = artinchip_rtc_read,
    .write = artinchip_rtc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .valid.accepts = artinchip_rtc_accepts,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

static void artinchip_rtc_bus_enable(void *opaque, int index, int level)
{
    ArtInChipRTCState *s = opaque;

    s->bus_enabled = level;
}

static void artinchip_rtc_init(Object *obj)
{
    ArtInChipRTCState *s = ARTINCHIP_RTC(obj);

    s->analog[0] = 0x43;
    s->analog[1] = 0x11;
    s->analog[2] = 0x08;
    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, artinchip_rtc_alarm, s);
    qdev_init_gpio_in_named(DEVICE(s), artinchip_rtc_bus_enable,
                           "bus-enable", 1);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
    memory_region_init_io(&s->iomem, obj, &artinchip_rtc_ops, s,
                          TYPE_ARTINCHIP_RTC, RTC_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);
}

static void artinchip_rtc_finalize(Object *obj)
{
    ArtInChipRTCState *s = ARTINCHIP_RTC(obj);

    timer_free(s->timer);
}

static void artinchip_rtc_realize(DeviceState *dev, Error **errp)
{
    ArtInChipRTCState *s = ARTINCHIP_RTC(dev);

    if (s->v121) {
        s->analog[0] = 0x03;
        s->analog[3] = 0x01;
    }
}

static void artinchip_rtc_reset(Object *obj, ResetType type)
{
    ArtInChipRTCState *s = ARTINCHIP_RTC(obj);

    s->detect = RTC_DETECT_RESET;
    s->osc_irq_enable = 0;
}

static void artinchip_rtc_reset_exit(Object *obj, ResetType type)
{
    artinchip_rtc_update_irq(ARTINCHIP_RTC(obj));
}

static int artinchip_rtc_post_load(void *opaque, int version_id)
{
    artinchip_rtc_update_irq(opaque);
    return 0;
}

static bool artinchip_rtc_v121_needed(void *opaque)
{
    ArtInChipRTCState *s = opaque;

    return s->v121;
}

static const VMStateDescription vmstate_artinchip_rtc_v121 = {
    .name = TYPE_ARTINCHIP_RTC "/v121",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = artinchip_rtc_v121_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(io1_config, ArtInChipRTCState),
        VMSTATE_UINT8(osc_irq_enable, ArtInChipRTCState),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_artinchip_rtc = {
    .name = TYPE_ARTINCHIP_RTC,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = artinchip_rtc_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_INT64(epoch_ns, ArtInChipRTCState),
        VMSTATE_UINT32(phase_ns, ArtInChipRTCState),
        VMSTATE_UINT32(seconds, ArtInChipRTCState),
        VMSTATE_UINT32(time_set, ArtInChipRTCState),
        VMSTATE_UINT32(alarm, ArtInChipRTCState),
        VMSTATE_UINT32(detect, ArtInChipRTCState),
        VMSTATE_UINT8(control, ArtInChipRTCState),
        VMSTATE_UINT8(init, ArtInChipRTCState),
        VMSTATE_UINT8(irq_enable, ArtInChipRTCState),
        VMSTATE_UINT8(irq_status, ArtInChipRTCState),
        VMSTATE_UINT8(key, ArtInChipRTCState),
        VMSTATE_UINT8_ARRAY(calibration, ArtInChipRTCState, 2),
        VMSTATE_UINT8_ARRAY(analog, ArtInChipRTCState, 4),
        VMSTATE_UINT8_ARRAY(backup, ArtInChipRTCState, 16),
        VMSTATE_TIMER_PTR(timer, ArtInChipRTCState),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_artinchip_rtc_v121,
        NULL
    },
};

static const Property artinchip_rtc_properties[] = {
    DEFINE_PROP_BOOL("v121", ArtInChipRTCState, v121, false),
};

static void artinchip_rtc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = artinchip_rtc_realize;
    dc->vmsd = &vmstate_artinchip_rtc;
    dc->user_creatable = false;
    device_class_set_props(dc, artinchip_rtc_properties);
    rc->phases.hold = artinchip_rtc_reset;
    rc->phases.exit = artinchip_rtc_reset_exit;
}

static const TypeInfo artinchip_rtc_types[] = {
    {
        .name = TYPE_ARTINCHIP_RTC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipRTCState),
        .instance_init = artinchip_rtc_init,
        .instance_finalize = artinchip_rtc_finalize,
        .class_init = artinchip_rtc_class_init,
    },
};

DEFINE_TYPES(artinchip_rtc_types)
