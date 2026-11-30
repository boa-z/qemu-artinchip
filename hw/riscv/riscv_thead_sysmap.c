/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "hw/core/sysbus.h"
#include "hw/riscv/riscv_thead_sysmap.h"
#include "migration/vmstate.h"

OBJECT_DECLARE_SIMPLE_TYPE(RISCVTHeadSysmap, RISCV_THEAD_SYSMAP)

#define SYSMAP_REGIONS 8
#define SYSMAP_PAGE_NUMBER MAKE_64BIT_MASK(0, 20)
#define SYSMAP_MEMORY_ATTR MAKE_64BIT_MASK(2, 3)

struct RISCVTHeadSysmap {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    uint32_t regs[2 * SYSMAP_REGIONS];
};

static uint64_t thead_sysmap_read(void *opaque, hwaddr offset, unsigned size)
{
    RISCVTHeadSysmap *s = opaque;

    return s->regs[offset / 4];
}

static void thead_sysmap_write(void *opaque, hwaddr offset, uint64_t value,
                               unsigned size)
{
    RISCVTHeadSysmap *s = opaque;

    s->regs[offset / 4] = value &
        (offset & 4 ? SYSMAP_MEMORY_ATTR : SYSMAP_PAGE_NUMBER);
}

static const MemoryRegionOps thead_sysmap_ops = {
    .read = thead_sysmap_read,
    .write = thead_sysmap_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void thead_sysmap_init(Object *obj)
{
    RISCVTHeadSysmap *s = RISCV_THEAD_SYSMAP(obj);

    memory_region_init_io(&s->mmio, obj, &thead_sysmap_ops, s,
                          TYPE_RISCV_THEAD_SYSMAP, sizeof(s->regs));
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->mmio);
}

static void thead_sysmap_reset(Object *obj, ResetType type)
{
    RISCVTHeadSysmap *s = RISCV_THEAD_SYSMAP(obj);

    memset(s->regs, 0, sizeof(s->regs));
}

static const VMStateDescription vmstate_thead_sysmap = {
    .name = TYPE_RISCV_THEAD_SYSMAP,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, RISCVTHeadSysmap, 2 * SYSMAP_REGIONS),
        VMSTATE_END_OF_LIST()
    },
};

static void thead_sysmap_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->user_creatable = false;
    dc->vmsd = &vmstate_thead_sysmap;
    RESETTABLE_CLASS(klass)->phases.hold = thead_sysmap_reset;
}

static const TypeInfo thead_sysmap_info = {
    .name = TYPE_RISCV_THEAD_SYSMAP,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(RISCVTHeadSysmap),
    .instance_init = thead_sysmap_init,
    .class_init = thead_sysmap_class_init,
};

static void thead_sysmap_register_types(void)
{
    type_register_static(&thead_sysmap_info);
}

type_init(thead_sysmap_register_types)
