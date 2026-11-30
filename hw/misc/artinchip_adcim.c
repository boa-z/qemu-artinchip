/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/core/clock.h"
#include "hw/core/ptimer.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/misc/artinchip_adcim.h"
#include "migration/vmstate.h"

#define ADCIM_MCSR        0x000
#define ADCIM_CALCSR      0x004
#define ADCIM_FIFOSTS      0x008
#define ADCIM_DATA        0x00c
#define ADCIM_GAIN        0x01c
#define ADCIM_VERSION     0xffc
#define ADCIM_V13_MOD_EN  BIT(6)
#define ADCIM_V13_CAL_VALUE MAKE_64BIT_MASK(16, 14)

#define ADCIM_CAL_ENABLE  BIT(0)
#define ADCIM_CAL_BYPASS  BIT(1)
#define ADCIM_CAL_ACQ     MAKE_64BIT_MASK(8, 8)
#define ADCIM_CAL_VALUE   MAKE_64BIT_MASK(16, 12)
#define ADCIM_CAL_UPDATE  BIT(31)
#define ADCIM_CAL_MID     0x08000000

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipADCIMState, ARTINCHIP_ADCIM)

struct ArtInChipADCIMState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *bus_clock;
    Clock *adc_clock;
    ptimer_state *calibration;
    uint32_t mcsr;
    uint32_t calcsr;
    uint32_t data_select;
    uint32_t gain;
    bool v13;
};

static void artinchip_adcim_complete(void *opaque)
{
    ArtInChipADCIMState *s = opaque;

    s->calcsr = (s->calcsr & ~(ADCIM_CAL_ENABLE | ADCIM_CAL_VALUE)) |
                ADCIM_CAL_MID;
}

static void artinchip_adcim_clock_update(void *opaque, ClockEvent event)
{
    ArtInChipADCIMState *s = opaque;

    ptimer_transaction_begin(s->calibration);
    if (!clock_is_enabled(s->adc_clock)) {
        ptimer_stop(s->calibration);
    } else {
        ptimer_set_period_from_clock(s->calibration, s->adc_clock, 1);
        if (s->calcsr & ADCIM_CAL_ENABLE) {
            ptimer_run(s->calibration, 1);
        }
    }
    ptimer_transaction_commit(s->calibration);
}

static uint64_t artinchip_adcim_read(void *opaque, hwaddr offset,
                                     unsigned size)
{
    ArtInChipADCIMState *s = opaque;

    if (!clock_is_enabled(s->bus_clock)) {
        return 0;
    }
    switch (offset) {
    case ADCIM_MCSR:
        if (s->v13) {
            return s->mcsr;
        }
        return s->mcsr | ((s->calcsr & ADCIM_CAL_ENABLE) ? BIT(16) : 0);
    case ADCIM_CALCSR:
        return s->calcsr;
    case ADCIM_FIFOSTS:
        return BIT(6);
    case ADCIM_DATA:
        if (!s->v13) {
            return s->data_select;
        }
        break;
    case ADCIM_GAIN:
        if (!s->v13) {
            return s->gain;
        }
        break;
    case ADCIM_VERSION:
        if (s->v13) {
            return 0x103;
        }
        break;
    default:
        break;
    }
    qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                  __func__, offset);
    return 0;
}

static void artinchip_adcim_write(void *opaque, hwaddr offset, uint64_t value,
                                  unsigned size)
{
    ArtInChipADCIMState *s = opaque;

    if (!clock_is_enabled(s->bus_clock)) {
        return;
    }
    switch (offset) {
    case ADCIM_MCSR:
        s->mcsr = value & (s->v13 ? ADCIM_V13_MOD_EN :
                          MAKE_64BIT_MASK(8, 8));
        return;
    case ADCIM_CALCSR: {
        bool start = (value & ADCIM_CAL_ENABLE) &&
                     !(s->calcsr & ADCIM_CAL_ENABLE);
        uint32_t mask = ADCIM_CAL_ACQ | ADCIM_CAL_BYPASS;

        if (s->v13 && start) {
            qemu_log_mask(LOG_UNIMP, "artinchip-adcim: v1.3 calibration\n");
            return;
        }
        if (value & ADCIM_CAL_UPDATE) {
            mask |= s->v13 ? ADCIM_V13_CAL_VALUE : ADCIM_CAL_VALUE;
        }
        s->calcsr = (s->calcsr & ~mask) | (value & mask);
        if (start) {
            s->calcsr |= ADCIM_CAL_ENABLE;
            ptimer_transaction_begin(s->calibration);
            ptimer_set_count(s->calibration, extract32(s->calcsr, 8, 8) + 1);
            if (clock_is_enabled(s->adc_clock)) {
                ptimer_run(s->calibration, 1);
            }
            ptimer_transaction_commit(s->calibration);
        }
        return;
    }
    case ADCIM_DATA:
        if (!s->v13) {
            s->data_select = value & MAKE_64BIT_MASK(16, 5);
            return;
        }
        break;
    case ADCIM_GAIN:
        if (!s->v13) {
            s->gain = value & 0x7001ffff;
            return;
        }
        break;
    case ADCIM_FIFOSTS:
        return;
    case ADCIM_VERSION:
        if (s->v13) {
            return;
        }
        break;
    default:
        break;
    }
    qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                  __func__, offset);
}

static const MemoryRegionOps artinchip_adcim_ops = {
    .read = artinchip_adcim_read,
    .write = artinchip_adcim_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void artinchip_adcim_reset_in(void *opaque, int index, int level)
{
    if (level) {
        device_cold_reset(DEVICE(opaque));
    }
}

static void artinchip_adcim_reset(Object *obj, ResetType type)
{
    ArtInChipADCIMState *s = ARTINCHIP_ADCIM(obj);

    ptimer_transaction_begin(s->calibration);
    ptimer_stop(s->calibration);
    ptimer_transaction_commit(s->calibration);
    s->mcsr = 0;
    s->calcsr = ADCIM_CAL_MID | 0x2f00;
    s->data_select = 0x00100000;
    s->gain = 0x70010000;
}

static void artinchip_adcim_init(Object *obj)
{
    ArtInChipADCIMState *s = ARTINCHIP_ADCIM(obj);

    s->calibration = ptimer_init(artinchip_adcim_complete, s,
                                 PTIMER_POLICY_NO_COUNTER_ROUND_DOWN);
    s->bus_clock = qdev_init_clock_in(DEVICE(s), "bus-clock", NULL, NULL, 0);
    s->adc_clock = qdev_init_clock_in(DEVICE(s), "adc-clock",
                                     artinchip_adcim_clock_update, s,
                                     ClockUpdate);
    qdev_init_gpio_in_named(DEVICE(s), artinchip_adcim_reset_in, "reset", 1);
    memory_region_init_io(&s->mmio, obj, &artinchip_adcim_ops, s,
                          TYPE_ARTINCHIP_ADCIM, 0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
}

static void artinchip_adcim_finalize(Object *obj)
{
    ArtInChipADCIMState *s = ARTINCHIP_ADCIM(obj);

    ptimer_free(s->calibration);
}

static const VMStateDescription vmstate_artinchip_adcim = {
    .name = TYPE_ARTINCHIP_ADCIM,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(mcsr, ArtInChipADCIMState),
        VMSTATE_UINT32(calcsr, ArtInChipADCIMState),
        VMSTATE_UINT32(data_select, ArtInChipADCIMState),
        VMSTATE_UINT32(gain, ArtInChipADCIMState),
        VMSTATE_CLOCK(bus_clock, ArtInChipADCIMState),
        VMSTATE_CLOCK(adc_clock, ArtInChipADCIMState),
        VMSTATE_PTIMER(calibration, ArtInChipADCIMState),
        VMSTATE_END_OF_LIST()
    },
};

static const Property artinchip_adcim_props[] = {
    DEFINE_PROP_BOOL("v13", ArtInChipADCIMState, v13, false),
};

static void artinchip_adcim_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->vmsd = &vmstate_artinchip_adcim;
    dc->user_creatable = false;
    device_class_set_props(dc, artinchip_adcim_props);
    rc->phases.hold = artinchip_adcim_reset;
}

static const TypeInfo artinchip_adcim_types[] = {
    {
        .name = TYPE_ARTINCHIP_ADCIM,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipADCIMState),
        .instance_init = artinchip_adcim_init,
        .instance_finalize = artinchip_adcim_finalize,
        .class_init = artinchip_adcim_class_init,
    },
};

DEFINE_TYPES(artinchip_adcim_types)
