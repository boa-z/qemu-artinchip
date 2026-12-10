/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/sysbus.h"
#include "hw/watchdog/artinchip_wdt.h"
#include "migration/vmstate.h"
#include "system/watchdog.h"

#define WDT_CONTROL      0x000
#define WDT_COUNTER      0x004
#define WDT_IRQ_ENABLE   0x008
#define WDT_IRQ_STATUS   0x00c
#define WDT_THRESHOLD0   0x040
#define WDT_THRESHOLD3   0x078
#define WDT_OPERATION    0x0e8
#define WDT_VERSION      0xffc
#define WDT_SIZE         0x1000
#define WDT_ENABLE       BIT(0)
#define WDT_DEBUG_RUN    BIT(1)
#define WDT_PROTECT      MAKE_64BIT_MASK(28, 2)
#define WDT_SCENES       4
#define WDT_TICK_NS      31250
#define WDT_OP_CLEAR_0   0xa1c55555
#define WDT_OP_CLEAR_1   0xa1caaaaa
#define WDT_OP_UNLOCK_0  0xa1c99999
#define WDT_OP_UNLOCK_1  0xa1c66666
#define WDT_OP_SCENE_0   0xa1c5a5a0
#define WDT_OP_SCENE_1   0xa1ca5a50

enum {
    WDT_CLEAR_THRESHOLD,
    WDT_IRQ_THRESHOLD,
    WDT_RESET_THRESHOLD,
    WDT_THRESHOLDS,
};

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipWDTState, ARTINCHIP_WDT)

struct ArtInChipWDTState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    Clock *bus_clock;
    Clock *clock;
    QEMUTimer timer;
    qemu_irq irq;
    qemu_irq timeout;
    uint32_t control;
    uint32_t previous_op;
    uint32_t thresholds[WDT_SCENES * WDT_THRESHOLDS];
    uint32_t count;
    int64_t started_ns;
    uint8_t scene;
    bool irq_enable;
    bool irq_status;
    bool irq_fired;
    bool reset_fired;
};

static uint32_t artinchip_wdt_threshold(ArtInChipWDTState *s, unsigned int kind)
{
    return s->thresholds[s->scene * WDT_THRESHOLDS + kind];
}

static bool artinchip_wdt_running(ArtInChipWDTState *s)
{
    return (s->control & WDT_ENABLE) &&
           (!clock_has_source(s->clock) || clock_is_enabled(s->clock));
}

static uint32_t artinchip_wdt_count(ArtInChipWDTState *s, int64_t now)
{
    uint64_t count = s->count;

    if (artinchip_wdt_running(s)) {
        count += (now - s->started_ns) / WDT_TICK_NS;
    }
    return MIN(count, UINT32_MAX);
}

static void artinchip_wdt_update_irq(ArtInChipWDTState *s)
{
    qemu_set_irq(s->irq, s->irq_enable && s->irq_status);
}

static void artinchip_wdt_schedule(ArtInChipWDTState *s)
{
    uint32_t target;

    timer_del(&s->timer);
    if (!artinchip_wdt_running(s) || s->reset_fired) {
        return;
    }
    target = artinchip_wdt_threshold(s, WDT_RESET_THRESHOLD);
    if (!s->irq_fired) {
        target = MIN(target, artinchip_wdt_threshold(s, WDT_IRQ_THRESHOLD));
    }
    if (target < UINT32_MAX) {
        int64_t ticks = MAX((int64_t)target + 1 - s->count, 0);

        timer_mod_ns(&s->timer, s->started_ns + ticks * WDT_TICK_NS);
    }
}

static void artinchip_wdt_clock_change(void *opaque, ClockEvent event)
{
    ArtInChipWDTState *s = opaque;

    if (event == ClockPreUpdate) {
        int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

        s->count = artinchip_wdt_count(s, now);
        s->started_ns = now;
    } else {
        artinchip_wdt_schedule(s);
    }
}

static void artinchip_wdt_expire(void *opaque)
{
    ArtInChipWDTState *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint32_t count = artinchip_wdt_count(s, now);

    if (!s->irq_fired &&
        count > artinchip_wdt_threshold(s, WDT_IRQ_THRESHOLD)) {
        s->irq_fired = true;
        s->irq_status = true;
        artinchip_wdt_update_irq(s);
    }
    if (count > artinchip_wdt_threshold(s, WDT_RESET_THRESHOLD)) {
        s->reset_fired = true;
        qemu_irq_pulse(s->timeout);
        watchdog_perform_action();
    }
    artinchip_wdt_schedule(s);
}

static void artinchip_wdt_operation(ArtInChipWDTState *s, uint32_t value)
{
    uint32_t previous = s->previous_op;
    unsigned int scene = value & (WDT_SCENES - 1);
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint32_t clear_threshold = artinchip_wdt_threshold(s, WDT_CLEAR_THRESHOLD);

    s->previous_op = value;
    if (previous == WDT_OP_CLEAR_0 && value == WDT_OP_CLEAR_1 &&
        artinchip_wdt_count(s, now) > clear_threshold) {
        s->count = 0;
        s->started_ns = now;
        s->irq_fired = false;
        s->reset_fired = false;
    } else if (previous == WDT_OP_UNLOCK_0 && value == WDT_OP_UNLOCK_1) {
        if ((s->control & WDT_PROTECT) != WDT_PROTECT) {
            s->control &= ~WDT_PROTECT;
        }
    } else if (previous == (WDT_OP_SCENE_0 | scene) &&
               value == (WDT_OP_SCENE_1 | scene)) {
        s->scene = scene;
    }
}

static uint64_t artinchip_wdt_read(void *opaque, hwaddr addr, unsigned size)
{
    ArtInChipWDTState *s = opaque;
    unsigned int scene = (addr - WDT_THRESHOLD0) / 0x10;
    unsigned int index = (addr % 0x10) / 4;

    if (clock_has_source(s->bus_clock) && !clock_is_enabled(s->bus_clock)) {
        return 0;
    }
    switch (addr) {
    case WDT_CONTROL:
        return s->control | ((uint32_t)s->scene << 24);
    case WDT_COUNTER:
        return artinchip_wdt_count(s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    case WDT_IRQ_ENABLE:
        return s->irq_enable;
    case WDT_IRQ_STATUS:
        return s->irq_status;
    case WDT_THRESHOLD0 ... WDT_THRESHOLD3:
        return index < WDT_THRESHOLDS ?
               s->thresholds[scene * WDT_THRESHOLDS + index] : 0;
    case WDT_VERSION:
        return 0x100;
    default:
        return 0;
    }
}

static void artinchip_wdt_write(void *opaque, hwaddr addr, uint64_t value,
                                unsigned size)
{
    ArtInChipWDTState *s = opaque;
    unsigned int scene = (addr - WDT_THRESHOLD0) / 0x10;
    unsigned int index = (addr % 0x10) / 4;
    int64_t now;

    if (clock_has_source(s->bus_clock) && !clock_is_enabled(s->bus_clock)) {
        return;
    }
    if (addr != WDT_OPERATION) {
        s->previous_op = 0;
    }
    if ((s->control & WDT_PROTECT) &&
        addr != WDT_OPERATION && addr != WDT_IRQ_STATUS) {
        return;
    }
    switch (addr) {
    case WDT_CONTROL:
        if ((s->control ^ value) & WDT_ENABLE) {
            now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
            s->count = artinchip_wdt_count(s, now);
            s->started_ns = now;
        }
        s->control = value & (WDT_ENABLE | WDT_DEBUG_RUN | WDT_PROTECT);
        break;
    case WDT_IRQ_ENABLE:
        s->irq_enable = value & 1;
        break;
    case WDT_IRQ_STATUS:
        s->irq_status &= !(value & 1);
        break;
    case WDT_THRESHOLD0 ... WDT_THRESHOLD3:
        if (index < WDT_THRESHOLDS) {
            s->thresholds[scene * WDT_THRESHOLDS + index] = value;
        }
        break;
    case WDT_OPERATION:
        artinchip_wdt_operation(s, value);
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                      __func__, addr);
        return;
    }
    artinchip_wdt_update_irq(s);
    artinchip_wdt_schedule(s);
}

static const MemoryRegionOps artinchip_wdt_ops = {
    .read = artinchip_wdt_read,
    .write = artinchip_wdt_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void artinchip_wdt_reset_in(void *opaque, int index, int level)
{
    if (level) {
        device_cold_reset(DEVICE(opaque));
    }
}

static void artinchip_wdt_init(Object *obj)
{
    ArtInChipWDTState *s = ARTINCHIP_WDT(obj);

    timer_init_ns(&s->timer, QEMU_CLOCK_VIRTUAL, artinchip_wdt_expire, s);
    s->bus_clock = qdev_init_clock_in(DEVICE(s), "bus-clock", NULL, NULL, 0);
    s->clock = qdev_init_clock_in(DEVICE(s), "clock",
                                 artinchip_wdt_clock_change, s,
                                 ClockPreUpdate | ClockUpdate);
    qdev_init_gpio_in_named(DEVICE(s), artinchip_wdt_reset_in, "reset", 1);
    memory_region_init_io(&s->iomem, obj, &artinchip_wdt_ops, s,
                          TYPE_ARTINCHIP_WDT, WDT_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
    qdev_init_gpio_out_named(DEVICE(s), &s->timeout, "timeout", 1);
}

static void artinchip_wdt_reset(Object *obj, ResetType type)
{
    ArtInChipWDTState *s = ARTINCHIP_WDT(obj);

    s->control = 0;
    s->scene = 0;
    s->count = 0;
    s->started_ns = 0;
    s->previous_op = 0;
    s->irq_enable = false;
    s->irq_status = false;
    s->irq_fired = false;
    s->reset_fired = false;
    for (unsigned int index = 0; index < WDT_SCENES; index++) {
        s->thresholds[index * WDT_THRESHOLDS + WDT_CLEAR_THRESHOLD] = 0;
        s->thresholds[index * WDT_THRESHOLDS + WDT_IRQ_THRESHOLD] = 160000;
        s->thresholds[index * WDT_THRESHOLDS + WDT_RESET_THRESHOLD] = 320000;
    }
    artinchip_wdt_update_irq(s);
    timer_del(&s->timer);
}

static int artinchip_wdt_post_load(void *opaque, int version_id)
{
    ArtInChipWDTState *s = opaque;

    if (s->scene >= WDT_SCENES) {
        return -EINVAL;
    }
    artinchip_wdt_update_irq(s);
    if (clock_has_source(s->clock)) {
        artinchip_wdt_schedule(s);
    }
    return 0;
}

static const VMStateDescription vmstate_artinchip_wdt = {
    .name = TYPE_ARTINCHIP_WDT,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = artinchip_wdt_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER(timer, ArtInChipWDTState),
        VMSTATE_UINT32(control, ArtInChipWDTState),
        VMSTATE_UINT32(previous_op, ArtInChipWDTState),
        VMSTATE_UINT32_ARRAY(thresholds, ArtInChipWDTState,
                             WDT_SCENES * WDT_THRESHOLDS),
        VMSTATE_UINT32(count, ArtInChipWDTState),
        VMSTATE_INT64(started_ns, ArtInChipWDTState),
        VMSTATE_UINT8(scene, ArtInChipWDTState),
        VMSTATE_BOOL(irq_enable, ArtInChipWDTState),
        VMSTATE_BOOL(irq_status, ArtInChipWDTState),
        VMSTATE_BOOL(irq_fired, ArtInChipWDTState),
        VMSTATE_BOOL(reset_fired, ArtInChipWDTState),
        VMSTATE_END_OF_LIST()
    },
};

static void artinchip_wdt_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->vmsd = &vmstate_artinchip_wdt;
    dc->user_creatable = false;
    rc->phases.hold = artinchip_wdt_reset;
}

static const TypeInfo artinchip_wdt_types[] = {
    {
        .name = TYPE_ARTINCHIP_WDT,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipWDTState),
        .instance_init = artinchip_wdt_init,
        .class_init = artinchip_wdt_class_init,
    },
};

DEFINE_TYPES(artinchip_wdt_types)
