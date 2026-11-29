/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "hw/core/clock.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/sysbus.h"
#include "hw/timer/artinchip_gtc.h"
#include "migration/vmstate.h"
#include "qapi/error.h"

#define GTC_CONTROL     0x000
#define GTC_STATUS      0x004
#define GTC_COUNTER_LO  0x008
#define GTC_COUNTER_HI  0x00c
#define GTC_FREQ_ID0    0x020
#define GTC_FREQ_ID1    0x024
#define GTC_FREQ_ID2    0x028
#define GTC_FREQ_ID3    0x02c
#define GTC_CONFIG      0x0c0
#define GTC_VERSION     0xffc
#define GTC_ENABLE      BIT(0)
#define GTC_DEBUG_RUN   BIT(1)
#define GTC_FREQ_MASK   MAKE_64BIT_MASK(8, 2)
#define GTC_DIV_MASK    MAKE_64BIT_MASK(8, 5)
#define GTC_COUNT_MASK  MAKE_64BIT_MASK(0, 52)
#define GTC_SIZE        0x2000

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipGTCState, ARTINCHIP_GTC)

struct ArtInChipGTCState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    Clock *clock;
    uint64_t count;
    int64_t started_ns;
    uint32_t control;
    uint32_t config;
};

static unsigned int artinchip_gtc_shift(uint32_t control)
{
    return 2 * MIN(extract32(control, 8, 2), 2);
}

static uint64_t artinchip_gtc_count(ArtInChipGTCState *s, int64_t now)
{
    unsigned int div = extract32(s->config, 8, 5);
    unsigned int shift = artinchip_gtc_shift(s->control);
    uint64_t count = s->count;

    if ((s->control & GTC_ENABLE) && div) {
        count += clock_ns_to_ticks(s->clock, now - s->started_ns) / div;
    }
    return count & GTC_COUNT_MASK & ~(BIT_ULL(shift) - 1);
}

static void artinchip_gtc_sync(ArtInChipGTCState *s)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    s->count = artinchip_gtc_count(s, now);
    s->started_ns = now;
}

static void gtc_clock_change(void *opaque, ClockEvent event)
{
    artinchip_gtc_sync(opaque);
}

static uint64_t artinchip_gtc_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipGTCState *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    switch (offset) {
    case GTC_CONTROL:
        return s->control;
    case GTC_STATUS:
        return s->control & GTC_FREQ_MASK;
    case GTC_COUNTER_LO:
        return (uint32_t)artinchip_gtc_count(s, now);
    case GTC_COUNTER_HI:
        return artinchip_gtc_count(s, now) >> 32;
    case GTC_FREQ_ID0:
        return 4000000;
    case GTC_FREQ_ID1:
        return 1000000;
    case GTC_FREQ_ID2:
        return 250000;
    case GTC_FREQ_ID3:
        return 0;
    case GTC_CONFIG:
        return s->config;
    case GTC_VERSION:
        return 0x100;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        return 0;
    }
}

static void artinchip_gtc_write(void *opaque, hwaddr offset, uint64_t value,
                                unsigned size)
{
    ArtInChipGTCState *s = opaque;
    uint32_t control;
    uint32_t config;

    switch (offset) {
    case GTC_CONTROL:
        if (extract32(value, 8, 2) == 3) {
            value = (value & ~GTC_FREQ_MASK) | (s->control & GTC_FREQ_MASK);
        }
        control = value & (GTC_ENABLE | GTC_DEBUG_RUN | GTC_FREQ_MASK);
        if ((s->control ^ control) & (GTC_ENABLE | GTC_FREQ_MASK)) {
            artinchip_gtc_sync(s);
        }
        s->control = control;
        break;
    case GTC_CONFIG:
        config = value & GTC_DIV_MASK;
        if (s->config != config) {
            artinchip_gtc_sync(s);
            s->config = config;
        }
        break;
    case GTC_COUNTER_LO:
        if (!(s->control & GTC_ENABLE)) {
            s->count = deposit64(s->count, 0, 32, value);
        }
        break;
    case GTC_COUNTER_HI:
        if (!(s->control & GTC_ENABLE)) {
            s->count = deposit64(s->count, 32, 20, value);
        }
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        break;
    }
}

static const MemoryRegionOps artinchip_gtc_ops = {
    .read = artinchip_gtc_read,
    .write = artinchip_gtc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void artinchip_gtc_set_reset(void *opaque, int line, int level)
{
    if (level) {
        device_cold_reset(opaque);
    }
}

static void artinchip_gtc_init(Object *obj)
{
    ArtInChipGTCState *s = ARTINCHIP_GTC(obj);

    s->clock = qdev_init_clock_in(DEVICE(s), "clock", gtc_clock_change,
                                 s, ClockPreUpdate);
    qdev_init_gpio_in_named(DEVICE(s), artinchip_gtc_set_reset, "reset", 1);
    memory_region_init_io(&s->iomem, obj, &artinchip_gtc_ops, s,
                          TYPE_ARTINCHIP_GTC, GTC_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);
}

static void artinchip_gtc_realize(DeviceState *dev, Error **errp)
{
    ArtInChipGTCState *s = ARTINCHIP_GTC(dev);

    if (!clock_has_source(s->clock)) {
        error_setg(errp, "artinchip-gtc requires an input clock");
    }
}

static void artinchip_gtc_reset(Object *obj, ResetType type)
{
    ArtInChipGTCState *s = ARTINCHIP_GTC(obj);

    s->control = 0;
    s->config = 0x600;
    s->count = 0;
    s->started_ns = 0;
}

static const VMStateDescription vmstate_artinchip_gtc = {
    .name = TYPE_ARTINCHIP_GTC,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(control, ArtInChipGTCState),
        VMSTATE_UINT32(config, ArtInChipGTCState),
        VMSTATE_CLOCK(clock, ArtInChipGTCState),
        VMSTATE_UINT64(count, ArtInChipGTCState),
        VMSTATE_INT64(started_ns, ArtInChipGTCState),
        VMSTATE_END_OF_LIST()
    },
};

static void artinchip_gtc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = artinchip_gtc_realize;
    dc->vmsd = &vmstate_artinchip_gtc;
    dc->user_creatable = false;
    rc->phases.hold = artinchip_gtc_reset;
}

static const TypeInfo artinchip_gtc_types[] = {
    {
        .name = TYPE_ARTINCHIP_GTC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipGTCState),
        .instance_init = artinchip_gtc_init,
        .class_init = artinchip_gtc_class_init,
    },
};

DEFINE_TYPES(artinchip_gtc_types)
