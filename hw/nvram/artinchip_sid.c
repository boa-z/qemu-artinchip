/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/core/clock.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/nvram/artinchip_sid.h"
#include "migration/vmstate.h"

/* Controller offsets from the MMIO base. */
#define SID_CONTROL       0x000
#define SID_ADDRESS       0x004
#define SID_WRITE_DATA    0x008
#define SID_READ_DATA     0x00c
#define SID_TIMING        0x010
#define SID_V21_TIMINGS   6
#define SID_PACKAGE_ID    0x01c
#define SID_VERSION       0x0fc
#define SID_SHADOW        0x200
#define SID_BANK_SIZE     0x100

/* Fuse offsets relative to SID_SHADOW, also used by SID_ADDRESS. */
#define SID_CHIPID_LO     0x010
#define SID_CHIPID_HI     0x014
#define SID_MARK          0x018
#define SID_CP_VERSION    0x01c
#define SID_LDO_TRIM      0x028
#define SID_ADC_CODES     0x02c
#define SID_FEATURE       0x024
#define SID_BOOT_CONFIG   0x030
#define SID_SECURITY      0x038

#define SID_IDLE          (2 << 8)
#define SID_READ_START    BIT(4)
#define SID_WRITE_START   BIT(0)
#define SID_READ_OPCODE   (0xa1c << 16)
#define SID_OPCODE_MASK   MAKE_64BIT_MASK(16, 12)

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipSIDState, ARTINCHIP_SID)

struct ArtInChipSIDState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *bus_clock;
    Clock *module_clock;
    bool v21;
    /* D213 CHIPID occupies four words, including mark and CP revision. */
    uint32_t chipid_word0;
    uint32_t chipid_word1;
    uint32_t mark_word;
    uint32_t feature_word;
    uint32_t cp_word;
    uint32_t ldo_word;
    uint32_t adc_word;
    uint32_t boot_config_word;
    uint32_t security_word;
    uint32_t package_id;
    uint32_t address;
    uint32_t read_data;
    uint32_t timing;
    uint32_t timing_v21[SID_V21_TIMINGS - 1];
};

static uint32_t artinchip_sid_fuse_word(ArtInChipSIDState *s, unsigned offset)
{
    switch (offset) {
    case SID_CHIPID_LO:
        return s->chipid_word0;
    case SID_CHIPID_HI:
        return s->chipid_word1;
    case SID_MARK:
        return s->mark_word;
    case SID_CP_VERSION:
        return s->cp_word;
    case SID_LDO_TRIM:
        return s->ldo_word;
    case SID_ADC_CODES:
        return s->adc_word;
    case SID_FEATURE:
        return s->feature_word;
    case SID_BOOT_CONFIG:
        return s->boot_config_word;
    case SID_SECURITY:
        return s->security_word;
    default:
        return 0;
    }
}

static uint64_t artinchip_sid_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipSIDState *s = opaque;

    if (!s->v21 && offset == SID_PACKAGE_ID) {
        return s->package_id;
    }
    if (!clock_is_enabled(s->bus_clock)) {
        return 0;
    }
    if (s->v21 && offset > SID_TIMING &&
        offset < SID_TIMING + 4 * SID_V21_TIMINGS) {
        return s->timing_v21[(offset - SID_TIMING) / 4 - 1];
    }
    switch (offset) {
    case SID_CONTROL:
        return s->v21 ? 0 : SID_IDLE;
    case SID_ADDRESS:
        return s->address;
    case SID_READ_DATA:
        return s->read_data;
    case SID_TIMING:
        return s->timing;
    case SID_VERSION:
        return s->v21 ? 0x201 : 0;
    case SID_SHADOW ... SID_SHADOW + SID_BANK_SIZE - 1:
        return artinchip_sid_fuse_word(s, offset - SID_SHADOW);
    default:
        qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        return 0;
    }
}

static MemTxResult artinchip_sid_write(void *opaque, hwaddr offset,
                                      uint64_t value, unsigned size,
                                      MemTxAttrs attrs)
{
    ArtInChipSIDState *s = opaque;

    if (!clock_is_enabled(s->bus_clock)) {
        return MEMTX_OK;
    }
    if (s->v21 && offset > SID_TIMING &&
        offset < SID_TIMING + 4 * SID_V21_TIMINGS) {
        s->timing_v21[(offset - SID_TIMING) / 4 - 1] = value;
        return MEMTX_OK;
    }
    switch (offset) {
    case SID_CONTROL:
        if (value & SID_WRITE_START) {
            qemu_log_mask(LOG_UNIMP, "%s: fuse programming\n", __func__);
            return MEMTX_ERROR;
        }
        if (value & SID_READ_START) {
            if (!clock_is_enabled(s->module_clock) ||
                (value & SID_OPCODE_MASK) != SID_READ_OPCODE ||
                (s->address & 3) || s->address >= 2 * SID_BANK_SIZE) {
                return MEMTX_ERROR;
            }
            s->read_data = artinchip_sid_fuse_word(s, s->address);
        }
        break;
    case SID_ADDRESS:
        s->address = value;
        break;
    case SID_TIMING:
        s->timing = value;
        break;
    case SID_READ_DATA:
    case SID_PACKAGE_ID:
    case SID_VERSION:
    case SID_SHADOW ... SID_SHADOW + SID_BANK_SIZE - 1:
        break;
    case SID_WRITE_DATA:
        return MEMTX_ERROR;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        break;
    }
    return MEMTX_OK;
}

static const MemoryRegionOps artinchip_sid_ops = {
    .read = artinchip_sid_read,
    .write_with_attrs = artinchip_sid_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void artinchip_sid_init(Object *obj)
{
    ArtInChipSIDState *s = ARTINCHIP_SID(obj);

    s->bus_clock = qdev_init_clock_in(DEVICE(s), "bus-clock", NULL, NULL, 0);
    s->module_clock = qdev_init_clock_in(DEVICE(s), "module-clock", NULL, NULL,
                                        0);
    memory_region_init_io(&s->mmio, obj, &artinchip_sid_ops, s,
                          TYPE_ARTINCHIP_SID, 0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
}

static void artinchip_sid_reset(Object *obj, ResetType type)
{
    ArtInChipSIDState *s = ARTINCHIP_SID(obj);

    s->address = 0;
    s->read_data = 0;
    s->timing = 0;
    memset(s->timing_v21, 0, sizeof(s->timing_v21));
}

static bool artinchip_sid_v21_needed(void *opaque)
{
    ArtInChipSIDState *s = opaque;

    return s->v21;
}

static const VMStateDescription vmstate_artinchip_sid_v21 = {
    .name = TYPE_ARTINCHIP_SID "/v21",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = artinchip_sid_v21_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(timing_v21, ArtInChipSIDState,
                             SID_V21_TIMINGS - 1),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_artinchip_sid = {
    .name = TYPE_ARTINCHIP_SID,
    .version_id = 5,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(address, ArtInChipSIDState),
        VMSTATE_UINT32(read_data, ArtInChipSIDState),
        VMSTATE_UINT32(timing, ArtInChipSIDState),
        VMSTATE_UINT32_EQUAL(feature_word, ArtInChipSIDState),
        VMSTATE_CLOCK(bus_clock, ArtInChipSIDState),
        VMSTATE_CLOCK(module_clock, ArtInChipSIDState),
        VMSTATE_UINT32_EQUAL_V(boot_config_word, ArtInChipSIDState, 2),
        VMSTATE_UINT32_EQUAL_V(security_word, ArtInChipSIDState, 2),
        VMSTATE_UINT32_EQUAL_V(mark_word, ArtInChipSIDState, 3),
        VMSTATE_UINT32_EQUAL_V(cp_word, ArtInChipSIDState, 4),
        VMSTATE_UINT32_EQUAL_V(ldo_word, ArtInChipSIDState, 4),
        VMSTATE_UINT32_EQUAL_V(adc_word, ArtInChipSIDState, 4),
        VMSTATE_UINT32_EQUAL_V(chipid_word0, ArtInChipSIDState, 5),
        VMSTATE_UINT32_EQUAL_V(chipid_word1, ArtInChipSIDState, 5),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_artinchip_sid_v21,
        NULL
    },
};

static const Property artinchip_sid_properties[] = {
    DEFINE_PROP_BOOL("v21", ArtInChipSIDState, v21, false),
    DEFINE_PROP_UINT32("package-id", ArtInChipSIDState, package_id, 0),
    DEFINE_PROP_UINT32("chipid-word0", ArtInChipSIDState, chipid_word0, 0),
    DEFINE_PROP_UINT32("chipid-word1", ArtInChipSIDState, chipid_word1, 0),
    DEFINE_PROP_UINT32("mark-word", ArtInChipSIDState, mark_word, 0),
    DEFINE_PROP_UINT32("cp-word", ArtInChipSIDState, cp_word, 0),
    DEFINE_PROP_UINT32("ldo-word", ArtInChipSIDState, ldo_word, 0),
    DEFINE_PROP_UINT32("adc-word", ArtInChipSIDState, adc_word, 0),
    DEFINE_PROP_UINT32("feature-word", ArtInChipSIDState, feature_word, 0),
    DEFINE_PROP_UINT32("boot-config-word", ArtInChipSIDState,
                       boot_config_word, 0),
    DEFINE_PROP_UINT32("security-word", ArtInChipSIDState, security_word, 0),
};

static void artinchip_sid_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->vmsd = &vmstate_artinchip_sid;
    dc->user_creatable = false;
    rc->phases.hold = artinchip_sid_reset;
    device_class_set_props(dc, artinchip_sid_properties);
}

static const TypeInfo artinchip_sid_types[] = {
    {
        .name = TYPE_ARTINCHIP_SID,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipSIDState),
        .instance_init = artinchip_sid_init,
        .class_init = artinchip_sid_class_init,
    },
};

DEFINE_TYPES(artinchip_sid_types)
