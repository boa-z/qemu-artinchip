/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/misc/artinchip_wri.h"
#include "migration/vmstate.h"

#define WRI_FLAGS 0x000
#define WRI_POR BIT(0)
#define WRI_WATCHDOG BIT(10)
#define WRI_VERSION 0xffc

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipWRIState, ARTINCHIP_WRI)

struct ArtInChipWRIState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    uint32_t flags;
    uint32_t version;
};

static uint64_t artinchip_wri_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipWRIState *s = opaque;

    switch (offset) {
    case WRI_FLAGS:
        return s->flags;
    case WRI_VERSION:
        return s->version;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        return 0;
    }
}

static void artinchip_wri_write(void *opaque, hwaddr offset, uint64_t value,
                                unsigned size)
{
    ArtInChipWRIState *s = opaque;

    if (offset == WRI_FLAGS) {
        s->flags &= ~value;
    }
}

static const MemoryRegionOps artinchip_wri_ops = {
    .read = artinchip_wri_read,
    .write = artinchip_wri_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void artinchip_wri_watchdog(void *opaque, int index, int level)
{
    ArtInChipWRIState *s = opaque;

    if (level) {
        s->flags |= WRI_WATCHDOG;
    }
}

static void artinchip_wri_init(Object *obj)
{
    ArtInChipWRIState *s = ARTINCHIP_WRI(obj);

    s->flags = WRI_POR;
    qdev_init_gpio_in_named(DEVICE(s), artinchip_wri_watchdog, "watchdog", 1);
    memory_region_init_io(&s->mmio, obj, &artinchip_wri_ops, s,
                          TYPE_ARTINCHIP_WRI, 0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
}

static const VMStateDescription vmstate_artinchip_wri = {
    .name = TYPE_ARTINCHIP_WRI,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(flags, ArtInChipWRIState),
        VMSTATE_END_OF_LIST()
    },
};

static const Property artinchip_wri_properties[] = {
    DEFINE_PROP_UINT32("version", ArtInChipWRIState, version, 0x101),
};

static void artinchip_wri_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->user_creatable = false;
    dc->vmsd = &vmstate_artinchip_wri;
    device_class_set_props(dc, artinchip_wri_properties);
}

static const TypeInfo artinchip_wri_types[] = {
    {
        .name = TYPE_ARTINCHIP_WRI,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipWRIState),
        .instance_init = artinchip_wri_init,
        .class_init = artinchip_wri_class_init,
    },
};

DEFINE_TYPES(artinchip_wri_types)
