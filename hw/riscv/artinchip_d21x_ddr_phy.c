/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "hw/core/resettable.h"
#include "hw/core/sysbus.h"
#include "migration/vmstate.h"

#define TYPE_ARTINCHIP_D21X_DDR_PHY "artinchip-d21x-ddr-phy"
OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipD21xDDRPHY, ARTINCHIP_D21X_DDR_PHY)

#define PHY_MMIO_SIZE 0x10000
#define PHY_PIR 0x004
#define PHY_PIR_INIT BIT(0)
#define PHY_PGSR0 0x010
#define PHY_PGSR0_IDONE BIT(0)
#define PHY_ACBDLR 0x034
#define PHY_DX0_GCR 0x1c0
#define PHY_DX1_GCR 0x200
#define PHY_CONFIG_WORDS (PHY_DX1_GCR / 4 + 1)
#define PHY_BDLR_BASE 0x1cc
#define PHY_LCDLR_BASE 0x1e0
#define PHY_LANE_STRIDE 0x40
#define PHY_LANES 2
#define PHY_BDLR_COUNT 5
#define PHY_LCDLR_COUNT 3
#define DDRC_MMIO_SIZE 0x10000
#define DDRC_STAT 0x004
#define DDRC_DFISTAT 0x1bc
#define DDRC_SWCTL 0x320
#define DDRC_SWSTAT 0x324
#define DDRC_SW_DONE 1
#define DDRC_PCFGR0 0x404
#define DDRC_PCFGW0 0x408
#define DDRC_PCTRL0 0x490
#define DDRC_PORT_STRIDE 0xb0
#define DDRC_PORT_COUNT 5
#define DDRC_CONFIG_SIZE (DDRC_PCTRL0 + (DDRC_PORT_COUNT - 1) * \
                          DDRC_PORT_STRIDE + 0x14)

struct ArtInChipD21xDDRPHY {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    uint32_t bdlr[PHY_LANES * PHY_BDLR_COUNT];
    uint32_t lcdlr[PHY_LANES * PHY_LCDLR_COUNT];
    bool apb_reset;
    MemoryRegion controller;
    uint32_t ddrc_config[DDRC_CONFIG_SIZE / 4];
    bool ddrc_apb_clock;
    bool ddrc_apb_reset;
    bool ddrc_sw_done;
    uint32_t phy_config[PHY_CONFIG_WORDS];
    bool apb_clock;
    bool core_clock;
    bool core_reset;
    bool init_pending;
};

static bool d21x_ddrc_config_register(hwaddr offset)
{
    if (offset >= DDRC_PCFGR0 && offset < DDRC_CONFIG_SIZE) {
        unsigned port_offset = (offset - DDRC_PCFGR0) % DDRC_PORT_STRIDE;
        unsigned control = DDRC_PCTRL0 - DDRC_PCFGR0;

        return port_offset <= DDRC_PCFGW0 - DDRC_PCFGR0 ||
               (port_offset >= control && port_offset <= control + 0x10);
    }

    switch (offset) {
    case 0x000:
    case 0x060:
    case 0x064:
    case 0x0d0:
    case 0x100 ... 0x120:
    case 0x180:
    case 0x190:
    case 0x194:
    case 0x1a0:
    case 0x1b0:
    case 0x200 ... 0x218:
    case 0x240:
    case 0x244:
    case 0x250:
    case 0x254:
    case 0x400:
        return true;
    default:
        return false;
    }
}

static MemTxResult d21x_ddrc_read(void *opaque, hwaddr offset, uint64_t *value,
                                unsigned size, MemTxAttrs attrs)
{
    ArtInChipD21xDDRPHY *s = opaque;

    if (s->ddrc_apb_reset || !s->ddrc_apb_clock) {
        return MEMTX_ERROR;
    }
    switch (offset) {
    case DDRC_STAT:
    case DDRC_DFISTAT:
        *value = 0;
        return MEMTX_OK;
    case DDRC_SWCTL:
    case DDRC_SWSTAT:
        *value = s->ddrc_sw_done ? DDRC_SW_DONE : 0;
        return MEMTX_OK;
    default:
        if (d21x_ddrc_config_register(offset)) {
            *value = s->ddrc_config[offset / 4];
            return MEMTX_OK;
        }
    }
    qemu_log_mask(LOG_UNIMP, "d21x-ddrc: read at 0x%" HWADDR_PRIx "\n",
                  offset);
    return MEMTX_ERROR;
}

static MemTxResult d21x_ddrc_write(void *opaque, hwaddr offset, uint64_t value,
                                 unsigned size, MemTxAttrs attrs)
{
    ArtInChipD21xDDRPHY *s = opaque;

    if (s->ddrc_apb_reset || !s->ddrc_apb_clock) {
        return MEMTX_ERROR;
    }
    switch (offset) {
    case DDRC_STAT:
    case DDRC_DFISTAT:
    case DDRC_SWSTAT:
        return MEMTX_OK;
    case DDRC_SWCTL:
        s->ddrc_sw_done = value & DDRC_SW_DONE;
        return MEMTX_OK;
    default:
        if (d21x_ddrc_config_register(offset)) {
            s->ddrc_config[offset / 4] = value;
            return MEMTX_OK;
        }
    }
    qemu_log_mask(LOG_UNIMP, "d21x-ddrc: write at 0x%" HWADDR_PRIx "\n",
                  offset);
    return MEMTX_ERROR;
}

static const MemoryRegionOps d21x_ddrc_ops = {
    .read_with_attrs = d21x_ddrc_read,
    .write_with_attrs = d21x_ddrc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static void d21x_ddrc_apb_clock(void *opaque, int line, int level)
{
    ArtInChipD21xDDRPHY *s = opaque;

    s->ddrc_apb_clock = level;
}

static void d21x_ddrc_apb_reset(void *opaque, int line, int level)
{
    ArtInChipD21xDDRPHY *s = opaque;

    s->ddrc_apb_reset = level;
    if (level) {
        memset(s->ddrc_config, 0, sizeof(s->ddrc_config));
        s->ddrc_sw_done = true;
    }
}

static uint32_t *d21x_phy_lane_delay(ArtInChipD21xDDRPHY *s, hwaddr offset)
{
    unsigned lane;
    unsigned lane_offset;

    if (offset < PHY_DX0_GCR ||
        offset >= PHY_DX0_GCR + PHY_LANES * PHY_LANE_STRIDE) {
        return NULL;
    }
    lane = (offset - PHY_DX0_GCR) / PHY_LANE_STRIDE;
    lane_offset = offset - lane * PHY_LANE_STRIDE;
    if (lane_offset >= PHY_BDLR_BASE && lane_offset < PHY_LCDLR_BASE) {
        return &s->bdlr[lane * PHY_BDLR_COUNT +
                        (lane_offset - PHY_BDLR_BASE) / sizeof(uint32_t)];
    }
    if (lane_offset >= PHY_LCDLR_BASE &&
        lane_offset < PHY_LCDLR_BASE + PHY_LCDLR_COUNT * sizeof(uint32_t)) {
        return &s->lcdlr[lane * PHY_LCDLR_COUNT +
                         (lane_offset - PHY_LCDLR_BASE) / sizeof(uint32_t)];
    }
    return NULL;
}

static uint32_t *d21x_phy_config_register(ArtInChipD21xDDRPHY *s, hwaddr offset)
{
    switch (offset) {
    case PHY_PIR:
    case 0x008:
    case 0x00c:
    case 0x018:
    case 0x028:
    case 0x02c:
    case PHY_ACBDLR:
    case 0x038 ... 0x068:
    case 0x08c:
    case 0x180:
    case 0x184:
    case PHY_DX0_GCR:
    case PHY_DX1_GCR:
        return &s->phy_config[offset / 4];
    default:
        return d21x_phy_lane_delay(s, offset);
    }
}

static MemTxResult d21x_phy_read(void *opaque, hwaddr offset, uint64_t *value,
                                 unsigned size, MemTxAttrs attrs)
{
    ArtInChipD21xDDRPHY *s = opaque;
    uint32_t *reg;

    if (offset == PHY_LCDLR_BASE + 4 && s->apb_reset) {
        *value = s->lcdlr[1];
        return MEMTX_OK;
    }
    if (s->apb_reset || !s->apb_clock) {
        return MEMTX_ERROR;
    }
    if (offset == PHY_PGSR0) {
        *value = s->core_clock && !s->core_reset && !s->init_pending ?
                 PHY_PGSR0_IDONE : 0;
        return MEMTX_OK;
    }
    reg = d21x_phy_config_register(s, offset);
    if (reg) {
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
    uint32_t *reg;

    if (s->apb_reset || !s->apb_clock) {
        return MEMTX_ERROR;
    }
    if (offset == PHY_PGSR0) {
        return MEMTX_OK;
    }
    if (offset == PHY_PIR && (value & PHY_PIR_INIT) &&
        s->core_clock && !s->core_reset) {
        s->init_pending = true;
        qemu_log_mask(LOG_UNIMP, "d21x-ddr-phy: PIR request 0x%08" PRIx64
                      " pending\n", value);
    }
    reg = d21x_phy_config_register(s, offset);
    if (reg) {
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

static void d21x_phy_apb_clock(void *opaque, int line, int level)
{
    ArtInChipD21xDDRPHY *s = opaque;

    s->apb_clock = level;
}

static void d21x_phy_apb_reset(void *opaque, int line, int level)
{
    ArtInChipD21xDDRPHY *s = opaque;

    s->apb_reset = level;
    if (level) {
        memset(s->bdlr, 0, sizeof(s->bdlr));
        memset(s->lcdlr, 0, sizeof(s->lcdlr));
        memset(s->phy_config, 0, sizeof(s->phy_config));
    }
}

static void d21x_phy_core_clock(void *opaque, int line, int level)
{
    ArtInChipD21xDDRPHY *s = opaque;

    s->core_clock = level;
}

static void d21x_phy_core_reset(void *opaque, int line, int level)
{
    ArtInChipD21xDDRPHY *s = opaque;

    s->core_reset = level;
    if (level) {
        s->init_pending = false;
    }
}

static void d21x_phy_reset(Object *obj, ResetType type)
{
    d21x_phy_apb_reset(obj, 0, 1);
    d21x_phy_core_reset(obj, 0, 1);
    d21x_ddrc_apb_reset(obj, 0, 1);
}

static void d21x_phy_init(Object *obj)
{
    ArtInChipD21xDDRPHY *s = ARTINCHIP_D21X_DDR_PHY(obj);

    memory_region_init_io(&s->mmio, obj, &d21x_phy_ops, s,
                          TYPE_ARTINCHIP_D21X_DDR_PHY, PHY_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->mmio);
    memory_region_init_io(&s->controller, obj, &d21x_ddrc_ops, s,
                          "artinchip-d21x-ddrc", DDRC_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->controller);
    qdev_init_gpio_in_named(DEVICE(obj), d21x_phy_apb_clock,
                           "apb-clock-enable", 1);
    qdev_init_gpio_in_named(DEVICE(obj), d21x_phy_apb_reset, "apb-reset", 1);
    qdev_init_gpio_in_named(DEVICE(obj), d21x_phy_core_clock,
                           "clock-enable", 1);
    qdev_init_gpio_in_named(DEVICE(obj), d21x_phy_core_reset, "reset", 1);
    qdev_init_gpio_in_named(DEVICE(obj), d21x_ddrc_apb_clock,
                           "ddrc-apb-clock-enable", 1);
    qdev_init_gpio_in_named(DEVICE(obj), d21x_ddrc_apb_reset,
                           "ddrc-apb-reset", 1);
}

static const VMStateDescription d21x_phy_vmstate = {
    .name = TYPE_ARTINCHIP_D21X_DDR_PHY,
    .version_id = 4,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(lcdlr, ArtInChipD21xDDRPHY,
                             PHY_LANES * PHY_LCDLR_COUNT),
        VMSTATE_BOOL(apb_reset, ArtInChipD21xDDRPHY),
        VMSTATE_UINT32_ARRAY_V(ddrc_config, ArtInChipD21xDDRPHY,
                               DDRC_CONFIG_SIZE / 4, 2),
        VMSTATE_BOOL_V(ddrc_apb_clock, ArtInChipD21xDDRPHY, 2),
        VMSTATE_BOOL_V(ddrc_apb_reset, ArtInChipD21xDDRPHY, 2),
        VMSTATE_BOOL_V(ddrc_sw_done, ArtInChipD21xDDRPHY, 2),
        VMSTATE_UINT32_ARRAY_V(phy_config, ArtInChipD21xDDRPHY,
                               PHY_CONFIG_WORDS, 2),
        VMSTATE_BOOL_V(apb_clock, ArtInChipD21xDDRPHY, 2),
        VMSTATE_BOOL_V(core_clock, ArtInChipD21xDDRPHY, 3),
        VMSTATE_BOOL_V(core_reset, ArtInChipD21xDDRPHY, 3),
        VMSTATE_BOOL_V(init_pending, ArtInChipD21xDDRPHY, 3),
        VMSTATE_UINT32_ARRAY_V(bdlr, ArtInChipD21xDDRPHY,
                               PHY_LANES * PHY_BDLR_COUNT, 4),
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
