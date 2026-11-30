/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/core/resettable.h"
#include "hw/core/sysbus.h"
#include "migration/vmstate.h"

#define TYPE_ARTINCHIP_D21X_DDR_PHY "artinchip-d21x-ddr-phy"
OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipD21xDDRPHY, ARTINCHIP_D21X_DDR_PHY)

#define PHY_MMIO_SIZE 0x10000
#define PHY_LCDLR_BASE 0x1e0
#define PHY_LANE_STRIDE 0x40
#define PHY_LANES 2
#define PHY_LCDLR_COUNT 3

struct ArtInChipD21xDDRPHY {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    uint32_t lcdlr[PHY_LANES * PHY_LCDLR_COUNT];
    bool apb_reset;
};

static uint32_t *d21x_phy_lcdlr(ArtInChipD21xDDRPHY *s, hwaddr offset)
{
    unsigned int lane;
    unsigned int reg;

    if (offset < PHY_LCDLR_BASE) {
        return NULL;
    }
    lane = (offset - PHY_LCDLR_BASE) / PHY_LANE_STRIDE;
    reg = ((offset - PHY_LCDLR_BASE) % PHY_LANE_STRIDE) / sizeof(uint32_t);
    if (lane >= PHY_LANES || reg >= PHY_LCDLR_COUNT) {
        return NULL;
    }
    return &s->lcdlr[lane * PHY_LCDLR_COUNT + reg];
}

static MemTxResult d21x_phy_read(void *opaque, hwaddr offset, uint64_t *value,
                                 unsigned size, MemTxAttrs attrs)
{
    ArtInChipD21xDDRPHY *s = opaque;
    uint32_t *reg = d21x_phy_lcdlr(s, offset);

    if (reg && (!s->apb_reset || offset == PHY_LCDLR_BASE + 4)) {
        *value = *reg;
        return MEMTX_OK;
    }
    qemu_log_mask(LOG_UNIMP, "d21x-ddr-phy: read at 0x%" HWADDR_PRIx "\n",
                  offset);
    return MEMTX_ERROR;
}

static MemTxResult d21x_phy_write(void *opaque, hwaddr offset, uint64_t value,
                                  unsigned size, MemTxAttrs attrs)
{
    ArtInChipD21xDDRPHY *s = opaque;
    uint32_t *reg = d21x_phy_lcdlr(s, offset);

    if (reg && !s->apb_reset) {
        *reg = value;
        return MEMTX_OK;
    }
    qemu_log_mask(LOG_UNIMP, "d21x-ddr-phy: write at 0x%" HWADDR_PRIx "\n",
                  offset);
    return MEMTX_ERROR;
}

static const MemoryRegionOps d21x_phy_ops = {
    .read_with_attrs = d21x_phy_read,
    .write_with_attrs = d21x_phy_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static void d21x_phy_apb_reset(void *opaque, int line, int level)
{
    ArtInChipD21xDDRPHY *s = opaque;

    s->apb_reset = level;
    if (level) {
        memset(s->lcdlr, 0, sizeof(s->lcdlr));
    }
}

static void d21x_phy_reset(Object *obj, ResetType type)
{
    d21x_phy_apb_reset(obj, 0, 1);
}

static void d21x_phy_init(Object *obj)
{
    ArtInChipD21xDDRPHY *s = ARTINCHIP_D21X_DDR_PHY(obj);

    memory_region_init_io(&s->mmio, obj, &d21x_phy_ops, s,
                          TYPE_ARTINCHIP_D21X_DDR_PHY, PHY_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->mmio);
    qdev_init_gpio_in_named(DEVICE(obj), d21x_phy_apb_reset, "apb-reset", 1);
}

static const VMStateDescription d21x_phy_vmstate = {
    .name = TYPE_ARTINCHIP_D21X_DDR_PHY,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(lcdlr, ArtInChipD21xDDRPHY,
                             PHY_LANES * PHY_LCDLR_COUNT),
        VMSTATE_BOOL(apb_reset, ArtInChipD21xDDRPHY),
        VMSTATE_END_OF_LIST()
    },
};

static void d21x_phy_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->user_creatable = false;
    dc->vmsd = &d21x_phy_vmstate;
    RESETTABLE_CLASS(klass)->phases.hold = d21x_phy_reset;
}

static const TypeInfo d21x_phy_info = {
    .name = TYPE_ARTINCHIP_D21X_DDR_PHY,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ArtInChipD21xDDRPHY),
    .instance_init = d21x_phy_init,
    .class_init = d21x_phy_class_init,
};

static void d21x_phy_register_types(void)
{
    type_register_static(&d21x_phy_info);
}

type_init(d21x_phy_register_types)
