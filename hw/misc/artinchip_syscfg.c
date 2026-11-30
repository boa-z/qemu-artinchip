/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/core/clock.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/misc/artinchip_syscfg.h"
#include "migration/vmstate.h"

typedef struct ArtInChipSyscfgReg {
    hwaddr offset;
    uint32_t writable;
    uint32_t reset;
} ArtInChipSyscfgReg;

#define SYSCFG_USB_PLL 0x400
#define SYSCFG_USB0 0x40c
#define SYSCFG_DDR_REXT 0x044
#define SYSCFG_USB_PLL_ENABLE (BIT(18) | BIT(16))

static const ArtInChipSyscfgReg syscfg_v10[] = {
    { 0x020, 0x0f77ff7f, 0x0006000c },
    { 0x024, 0x0f70ff0f, 0x00000009 },
    { 0x028, 0x0000007f, 0x00000043 },
    { 0x040, 0x00000f0f, 0x00000808 },
    { SYSCFG_DDR_REXT, 0x000001ff, 0x00000136 },
    { 0x048, 0x000001ff, 0x00000000 },
    { 0x04c, 0x000001ff, 0x00000160 },
    { 0x140, 0x0000ffff, 0x00000000 },
    { 0x40c, 0x00000001, 0x00000001 },
    { 0x410, 0x3ffffff7, 0x00000000 },
    { 0x414, 0x3ffffff7, 0x00000000 },
    { 0xffc, 0x00000000, 0x00000100 },
};

static const ArtInChipSyscfgReg syscfg_v11[] = {
    { 0x020, 0x0f77ff17, 0x00000000 },
    { 0x024, 0x0f000037, 0x00000000 },
    { 0x028, 0x0000007f, 0x00000000 },
    { 0x048, 0x000001ff, 0x00000000 },
    { 0x140, 0x0003ffff, 0x00000000 },
    { 0x1f0, 0x00007703, 0x00000000 },
    { 0x40c, 0x00000001, 0x00000001 },
    { 0xffc, 0x00000000, 0x00000101 },
};

QEMU_BUILD_BUG_ON(ARRAY_SIZE(syscfg_v11) > ARRAY_SIZE(syscfg_v10));

static const ArtInChipSyscfgReg syscfg_v21[] = {
    { 0x020, 0x00000010, 0 },
    { SYSCFG_USB_PLL, 0x1f0dff31, 0x08041400 },
    { 0x410, 0x60820002, 0 },
    { 0x414, 0x00d10f70, 0 },
    { 0x418, 0x60820002, 0 },
    { 0x41c, 0x00d10f70, 0 },
    { 0x420, 0x60820002, 0 },
    { 0x424, 0x00d10f70, 0 },
    { SYSCFG_USB0, 0x00000001, 0x00000001 },
    { SYSCFG_DDR_REXT, 0x000001ff, 0x00000136 },
};

QEMU_BUILD_BUG_ON(ARRAY_SIZE(syscfg_v21) > ARRAY_SIZE(syscfg_v10));

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipSyscfgState, ARTINCHIP_SYSCFG)

struct ArtInChipSyscfgState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    Clock *clock;
    qemu_irq usb_device;
    qemu_irq usb_pll;
    uint32_t regs[ARRAY_SIZE(syscfg_v10)];
    bool v11;
    bool v21;
};

static const ArtInChipSyscfgReg *artinchip_syscfg_regs(ArtInChipSyscfgState *s,
                                                      size_t *count)
{
    if (s->v21) {
        *count = ARRAY_SIZE(syscfg_v21);
        return syscfg_v21;
    }
    if (s->v11) {
        *count = ARRAY_SIZE(syscfg_v11);
        return syscfg_v11;
    }
    *count = ARRAY_SIZE(syscfg_v10);
    return syscfg_v10;
}

static uint64_t artinchip_syscfg_read(void *opaque, hwaddr offset,
                                     unsigned size)
{
    ArtInChipSyscfgState *s = opaque;
    size_t count;
    const ArtInChipSyscfgReg *regs = artinchip_syscfg_regs(s, &count);

    if (!clock_is_enabled(s->clock)) {
        return 0;
    }
    for (unsigned index = 0; index < count; index++) {
        if (offset == regs[index].offset) {
            return s->regs[index];
        }
    }
    qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                  __func__, offset);
    return 0;
}

static void artinchip_syscfg_write(void *opaque, hwaddr offset, uint64_t value,
                                  unsigned size)
{
    ArtInChipSyscfgState *s = opaque;
    size_t count;
    const ArtInChipSyscfgReg *regs = artinchip_syscfg_regs(s, &count);

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    for (unsigned index = 0; index < count; index++) {
        if (offset == regs[index].offset) {
            uint32_t mask = regs[index].writable;

            s->regs[index] = (s->regs[index] & ~mask) | (value & mask);
            if (offset == SYSCFG_USB0) {
                qemu_set_irq(s->usb_device, s->regs[index] & 1);
            } else if (offset == SYSCFG_USB_PLL && s->v21) {
                qemu_set_irq(s->usb_pll, (s->regs[index] &
                             SYSCFG_USB_PLL_ENABLE) == SYSCFG_USB_PLL_ENABLE);
            }
            return;
        }
    }
    qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                  __func__, offset);
}

static const MemoryRegionOps artinchip_syscfg_ops = {
    .read = artinchip_syscfg_read,
    .write = artinchip_syscfg_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void artinchip_syscfg_reset_in(void *opaque, int index, int level)
{
    if (level) {
        device_cold_reset(DEVICE(opaque));
    }
}

static void artinchip_syscfg_init(Object *obj)
{
    ArtInChipSyscfgState *s = ARTINCHIP_SYSCFG(obj);

    s->clock = qdev_init_clock_in(DEVICE(s), "clock", NULL, NULL, 0);
    qdev_init_gpio_in_named(DEVICE(s), artinchip_syscfg_reset_in, "reset", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->usb_device, "usb-device", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->usb_pll, "usb-pll", 1);
    memory_region_init_io(&s->iomem, obj, &artinchip_syscfg_ops, s,
                          TYPE_ARTINCHIP_SYSCFG, 0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);
}

static void artinchip_syscfg_reset(Object *obj, ResetType type)
{
    ArtInChipSyscfgState *s = ARTINCHIP_SYSCFG(obj);
    size_t count;
    const ArtInChipSyscfgReg *regs = artinchip_syscfg_regs(s, &count);

    for (unsigned index = 0; index < count; index++) {
        s->regs[index] = regs[index].reset;
    }
    qemu_set_irq(s->usb_device, 1);
    qemu_set_irq(s->usb_pll, 0);
}

static const VMStateDescription vmstate_artinchip_syscfg = {
    .name = TYPE_ARTINCHIP_SYSCFG,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, ArtInChipSyscfgState,
                             ARRAY_SIZE(syscfg_v10)),
        VMSTATE_CLOCK(clock, ArtInChipSyscfgState),
        VMSTATE_END_OF_LIST()
    },
};

static const Property artinchip_syscfg_properties[] = {
    DEFINE_PROP_BOOL("v11", ArtInChipSyscfgState, v11, false),
    DEFINE_PROP_BOOL("v21", ArtInChipSyscfgState, v21, false),
};

static void artinchip_syscfg_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->vmsd = &vmstate_artinchip_syscfg;
    dc->user_creatable = false;
    device_class_set_props(dc, artinchip_syscfg_properties);
    rc->phases.hold = artinchip_syscfg_reset;
}

static const TypeInfo artinchip_syscfg_types[] = {
    {
        .name = TYPE_ARTINCHIP_SYSCFG,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipSyscfgState),
        .instance_init = artinchip_syscfg_init,
        .class_init = artinchip_syscfg_class_init,
    },
};

DEFINE_TYPES(artinchip_syscfg_types)
