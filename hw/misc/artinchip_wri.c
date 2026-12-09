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
#define WRI_OVERTEMP BIT(11)
#define WRI_BOOT_INFO 0x100
#define WRI_SYS_BAK 0x104
#define WRI_VERSION 0xffc
#define WRI_VERSION_12 0x102
#define WRI_VERSION_16 0x106
#define WRI_VERSION_21 0x201
#define WRI_SYS_BAK_END 0x140

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipWRIState, ARTINCHIP_WRI)

struct ArtInChipWRIState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    uint32_t flags;
    uint32_t version;
    uint32_t boot_info;
    uint32_t sys_bak;
    uint32_t sys_bak_v21[(WRI_SYS_BAK_END - WRI_SYS_BAK) / 4];
};

static bool artinchip_wri_has_legacy_boot_info(const ArtInChipWRIState *s)
{
    return s->version == WRI_VERSION_12 || s->version == WRI_VERSION_16;
}

static uint64_t artinchip_wri_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipWRIState *s = opaque;

    switch (offset) {
    case WRI_FLAGS:
        return s->flags;
    case WRI_VERSION:
        return s->version;
    case WRI_BOOT_INFO:
        if (artinchip_wri_has_legacy_boot_info(s) ||
            s->version == WRI_VERSION_21) {
            return s->boot_info;
        }
        break;
    case WRI_SYS_BAK ... WRI_SYS_BAK_END - 4:
        if (s->version == WRI_VERSION_21) {
            return s->sys_bak_v21[(offset - WRI_SYS_BAK) / 4];
        }
        if (artinchip_wri_has_legacy_boot_info(s) && offset == WRI_SYS_BAK) {
            return s->sys_bak;
        }
        break;
    }
    qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                  __func__, offset);
    return 0;
}

static void artinchip_wri_write(void *opaque, hwaddr offset, uint64_t value,
                                unsigned size)
{
    ArtInChipWRIState *s = opaque;

    if (offset == WRI_FLAGS) {
        s->flags &= ~value;
    } else if (offset == WRI_BOOT_INFO &&
               artinchip_wri_has_legacy_boot_info(s)) {
        s->boot_info = value;
    } else if (artinchip_wri_has_legacy_boot_info(s) && offset == WRI_SYS_BAK) {
        s->sys_bak = value;
    } else if (s->version == WRI_VERSION_21 && offset == WRI_BOOT_INFO) {
        s->boot_info = value & 0xff;
    } else if (s->version == WRI_VERSION_21 && offset >= WRI_SYS_BAK &&
               offset < WRI_SYS_BAK_END) {
        s->sys_bak_v21[(offset - WRI_SYS_BAK) / 4] = value;
    }
}

static bool artinchip_wri_accepts(void *opaque, hwaddr offset, unsigned size,
                                bool is_write, MemTxAttrs attrs)
{
    ArtInChipWRIState *s = opaque;

    return size == 4 ||
           (size == 1 && !is_write && offset == WRI_BOOT_INFO &&
            s->version == WRI_VERSION_12);
}

static const MemoryRegionOps artinchip_wri_ops = {
    .read = artinchip_wri_read,
    .write = artinchip_wri_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .valid.accepts = artinchip_wri_accepts,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

static void artinchip_wri_watchdog(void *opaque, int index, int level)
{
    ArtInChipWRIState *s = opaque;

    if (level) {
        s->flags |= WRI_WATCHDOG;
    }
}

static void artinchip_wri_overtemp(void *opaque, int index, int level)
{
    ArtInChipWRIState *s = opaque;

    if (level) {
        s->flags |= WRI_OVERTEMP;
    }
}

static void artinchip_wri_init(Object *obj)
{
    ArtInChipWRIState *s = ARTINCHIP_WRI(obj);

    s->flags = WRI_POR;
    qdev_init_gpio_in_named(DEVICE(s), artinchip_wri_watchdog, "watchdog", 1);
    qdev_init_gpio_in_named(DEVICE(s), artinchip_wri_overtemp, "overtemp", 1);
    memory_region_init_io(&s->mmio, obj, &artinchip_wri_ops, s,
                          TYPE_ARTINCHIP_WRI, 0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
}

static bool artinchip_wri_v16_needed(void *opaque)
{
    return artinchip_wri_has_legacy_boot_info(ARTINCHIP_WRI(opaque));
}

static const VMStateDescription vmstate_artinchip_wri_v16 = {
    .name = TYPE_ARTINCHIP_WRI "/v16",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = artinchip_wri_v16_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(boot_info, ArtInChipWRIState),
        VMSTATE_UINT32(sys_bak, ArtInChipWRIState),
        VMSTATE_END_OF_LIST()
    },
};

static bool artinchip_wri_v21_needed(void *opaque)
{
    return ARTINCHIP_WRI(opaque)->version == WRI_VERSION_21;
}

static const VMStateDescription vmstate_artinchip_wri_v21 = {
    .name = TYPE_ARTINCHIP_WRI "/v21",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = artinchip_wri_v21_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(boot_info, ArtInChipWRIState),
        VMSTATE_UINT32_ARRAY(sys_bak_v21, ArtInChipWRIState,
                             (WRI_SYS_BAK_END - WRI_SYS_BAK) / 4),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_artinchip_wri = {
    .name = TYPE_ARTINCHIP_WRI,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(flags, ArtInChipWRIState),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_artinchip_wri_v16,
        &vmstate_artinchip_wri_v21,
        NULL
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
