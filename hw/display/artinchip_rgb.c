/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "hw/core/clock.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/sysbus.h"
#include "hw/display/artinchip_rgb.h"
#include "migration/vmstate.h"

#define RGB_CONTROL 0x00
#define RGB_CLOCK 0x10
#define RGB_DATA_SELECT 0x20
#define RGB_ODD_DATA 0x24
#define RGB_EVEN_DATA 0x28
#define RGB_SEQUENCE 0x30
#define RGB_ENABLE BIT(0)
#define RGB_MODE_MASK (3 << 4)
#define RGB_FORMAT_MASK (7 << 8)

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipRGBState, ARTINCHIP_RGB)

struct ArtInChipRGBState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clock;
    qemu_irq video;
    uint32_t regs[RGB_SEQUENCE / 4 + 1];
    bool backlight;
};

static const uint32_t rgb_masks[] = {
    [RGB_CONTROL / 4] = RGB_ENABLE | RGB_MODE_MASK | RGB_FORMAT_MASK | BIT(12),
    [RGB_CLOCK / 4] = 0x3,
    [RGB_DATA_SELECT / 4] = 0x03330333,
    [RGB_ODD_DATA / 4] = 0xffffff,
    [RGB_EVEN_DATA / 4] = 0xffffff,
    [RGB_SEQUENCE / 4] = 0x7,
};

static void rgb_update(ArtInChipRGBState *s)
{
    uint32_t control = s->regs[RGB_CONTROL / 4];

    /* The parallel RGB bus width does not change the DE scanout format. */
    qemu_set_irq(s->video, clock_is_enabled(s->clock) && s->backlight &&
                 (control & (RGB_ENABLE | RGB_MODE_MASK)) == RGB_ENABLE);
}

static void rgb_clock_changed(void *opaque, ClockEvent event)
{
    rgb_update(opaque);
}

static void rgb_backlight(void *opaque, int line, int level)
{
    ArtInChipRGBState *s = opaque;

    s->backlight = level;
    rgb_update(s);
}

static uint64_t rgb_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipRGBState *s = opaque;

    return offset <= RGB_SEQUENCE && clock_is_enabled(s->clock) ?
           s->regs[offset / 4] : 0;
}

static void rgb_write(void *opaque, hwaddr offset, uint64_t value,
                      unsigned size)
{
    ArtInChipRGBState *s = opaque;

    if (offset <= RGB_SEQUENCE && clock_is_enabled(s->clock)) {
        s->regs[offset / 4] = value & rgb_masks[offset / 4];
        rgb_update(s);
    }
}

static const MemoryRegionOps rgb_ops = {
    .read = rgb_read,
    .write = rgb_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void rgb_reset(Object *obj, ResetType type)
{
    ArtInChipRGBState *s = ARTINCHIP_RGB(obj);

    memset(s->regs, 0, sizeof(s->regs));
    rgb_update(s);
}

static void rgb_reset_input(void *opaque, int line, int level)
{
    if (level) {
        device_cold_reset(opaque);
    }
}

static int rgb_post_load(void *opaque, int version)
{
    rgb_update(opaque);
    return 0;
}

static const VMStateDescription vmstate_rgb = {
    .name = TYPE_ARTINCHIP_RGB,
    .version_id = 2,
    .minimum_version_id = 1,
    .post_load = rgb_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, ArtInChipRGBState, RGB_SEQUENCE / 4 + 1),
        VMSTATE_BOOL(backlight, ArtInChipRGBState),
        VMSTATE_CLOCK_V(clock, ArtInChipRGBState, 2),
        VMSTATE_END_OF_LIST()
    },
};

static void rgb_init(Object *obj)
{
    ArtInChipRGBState *s = ARTINCHIP_RGB(obj);
    DeviceState *dev = DEVICE(obj);

    s->clock = qdev_init_clock_in(dev, "clock", rgb_clock_changed, s,
                                 ClockUpdate);
    qdev_init_gpio_in_named(dev, rgb_reset_input, "reset", 1);
    qdev_init_gpio_in_named(dev, rgb_backlight, "backlight", 1);
    qdev_init_gpio_out_named(dev, &s->video, "video", 1);
    memory_region_init_io(&s->mmio, obj, &rgb_ops, s,
                          TYPE_ARTINCHIP_RGB, 0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->mmio);
}

static void rgb_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->vmsd = &vmstate_rgb;
    dc->user_creatable = false;
    RESETTABLE_CLASS(klass)->phases.hold = rgb_reset;
}

static const TypeInfo rgb_types[] = {{
    .name = TYPE_ARTINCHIP_RGB,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ArtInChipRGBState),
    .instance_init = rgb_init,
    .class_init = rgb_class_init,
} };

DEFINE_TYPES(rgb_types)
