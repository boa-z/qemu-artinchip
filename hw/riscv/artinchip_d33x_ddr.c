#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "hw/core/clock.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/resettable.h"
#include "hw/core/sysbus.h"
#include "hw/misc/artinchip_d33x_ddr.h"
#include "migration/vmstate.h"

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipD33xDDR, ARTINCHIP_D33X_DDR)

#define DDR_MMIO_SIZE 0x10000
#define DDRC_CONFIG_SIZE 0x814
#define DDR_PHY_CONFIG_SIZE 0x400
#define DDRC_STAT 0x004
#define DDRC_DFIMISC 0x1b0
#define DDRC_DFISTAT 0x1bc
#define DDRC_SWCTL 0x320
#define DDRC_SWSTAT 0x324
#define DDRC_SW_DONE BIT(0)
#define DDRC_DFI_COMPLETE_ENABLE BIT(0)
#define DDRC_DFI_INIT_START BIT(5)
#define DDRC_DFI_INIT_COMPLETE BIT(0)
#define DDRC_STAT_NORMAL 1
#define DDR_PHY_RW_TRAINING_STATUS 0x158
#define DDR_PHY_READY 0x15c
#define DDR_PHY_READY_BIT BIT(0)
#define DDR_PHY_ZQ_CONTROL 0x094
#define DDR_PHY_ZQ_START BIT(0)
#define DDR_PHY_ZQ_REFERENCE0 0x098
#define DDR_PHY_ZQ_REFERENCE1 0x09c
#define DDR_PHY_ZQ_STATUS 0x164
#define DDR_PHY_WL_DQS_STATUS 0x174
#define DDR_PHY_INIT_PROBE 0x288

struct ArtInChipD33xDDR {
    SysBusDevice parent_obj;
    MemoryRegion controller;
    MemoryRegion phy;
    Clock *controller_clock;
    Clock *phy_clock;
    uint32_t config[DDRC_CONFIG_SIZE / 4];
    uint32_t phy_config[DDR_PHY_CONFIG_SIZE / 4];
    bool controller_reset;
    bool phy_reset;
    bool sw_done;
    uint32_t dfi_control;
    bool dfi_complete;
    bool normal_mode;
};

static void d33x_ddr_update_dfi(ArtInChipD33xDDR *s)
{
    if (s->controller_reset || s->phy_reset ||
        !clock_is_enabled(s->controller_clock) ||
        !clock_is_enabled(s->phy_clock)) {
        s->dfi_complete = false;
        s->normal_mode = false;
        return;
    }

    if (s->dfi_control & DDRC_DFI_INIT_START) {
        s->normal_mode = false;
        s->dfi_complete = true;
    } else if (s->dfi_complete &&
               (s->dfi_control & DDRC_DFI_COMPLETE_ENABLE)) {
        s->normal_mode = true;
    }
}

static void d33x_ddr_clock_update(void *opaque, ClockEvent event)
{
    d33x_ddr_update_dfi(opaque);
}

static bool ddrc_config_register(hwaddr offset)
{
    if (offset >= 0x490 && offset <= 0x810) {
        return (offset - 0x490) % 0xb0 <= 0x10;
    }
    switch (offset) {
    case 0x000:
    case 0x060:
    case 0x064:
    case 0x0d0:
    case 0x0dc ... 0x0e4:
    case 0x100 ... 0x120:
    case 0x138:
    case 0x180:
    case 0x190:
    case 0x194:
    case 0x1a0:
    case DDRC_DFIMISC:
    case 0x200 ... 0x218:
    case 0x240:
    case 0x244:
    case 0x250:
    case 0x254:
    case 0x25c:
    case 0x264:
    case 0x26c:
    case 0x400:
        return true;
    default:
        return false;
    }
}

static MemTxResult ddrc_read(void *opaque, hwaddr offset, uint64_t *value,
                            unsigned size, MemTxAttrs attrs)
{
    ArtInChipD33xDDR *s = opaque;

    if (s->controller_reset) {
        return MEMTX_ERROR;
    }
    switch (offset) {
    case DDRC_SWCTL:
    case DDRC_SWSTAT:
        *value = s->sw_done ? DDRC_SW_DONE : 0;
        return MEMTX_OK;
    case DDRC_STAT:
        *value = s->normal_mode ? DDRC_STAT_NORMAL : 0;
        return MEMTX_OK;
    case DDRC_DFISTAT:
        *value = s->dfi_complete ? DDRC_DFI_INIT_COMPLETE : 0;
        return MEMTX_OK;
    default:
        if (offset < DDRC_CONFIG_SIZE && ddrc_config_register(offset)) {
            *value = s->config[offset / 4];
            return MEMTX_OK;
        }
        qemu_log_mask(LOG_UNIMP, "d33x-ddrc: read at 0x%" HWADDR_PRIx "\n",
                      offset);
        return MEMTX_ERROR;
    }
}

static MemTxResult ddrc_write(void *opaque, hwaddr offset, uint64_t value,
                             unsigned size, MemTxAttrs attrs)
{
    ArtInChipD33xDDR *s = opaque;

    if (s->controller_reset) {
        return MEMTX_ERROR;
    }
    switch (offset) {
    case DDRC_SWCTL: {
        bool done = value & DDRC_SW_DONE;

        if (done && !s->sw_done) {
            s->dfi_control = s->config[DDRC_DFIMISC / 4];
            d33x_ddr_update_dfi(s);
        }
        s->sw_done = done;
        break;
    }
    case DDRC_SWSTAT:
    case DDRC_STAT:
    case DDRC_DFISTAT:
        break;
    default:
        if (offset < DDRC_CONFIG_SIZE && ddrc_config_register(offset)) {
            s->config[offset / 4] = value;
            break;
        }
        qemu_log_mask(LOG_UNIMP, "d33x-ddrc: write at 0x%" HWADDR_PRIx "\n",
                      offset);
        return MEMTX_ERROR;
    }
    return MEMTX_OK;
}

static bool phy_config_register(hwaddr offset)
{
    switch (offset) {
    case 0x000 ... 0x014:
    case 0x01c:
    case 0x020:
    case 0x04c:
    case 0x054:
    case 0x088:
    case 0x08c:
    case DDR_PHY_ZQ_CONTROL:
    case DDR_PHY_ZQ_REFERENCE0:
    case DDR_PHY_ZQ_REFERENCE1:
    case 0x0a0:
    case 0x0a4:
    case 0x0b0:
    case 0x0b8:
    case 0x0c0:
    case 0x0c4:
    case 0x0c8:
    case 0x0cc:
    case 0x200:
    case 0x204:
    case 0x210:
    case 0x218 ... 0x234:
    case 0x258:
    case 0x300:
    case 0x304:
    case 0x310:
    case 0x318 ... 0x334:
    case 0x358:
        return true;
    default:
        return false;
    }
}

static MemTxResult phy_read(void *opaque, hwaddr offset, uint64_t *value,
                           unsigned size, MemTxAttrs attrs)
{
    ArtInChipD33xDDR *s = opaque;
    hwaddr reg = offset & ~3;

    if (offset == DDR_PHY_INIT_PROBE) {
        *value = 0;
        return MEMTX_OK;
    }
    if (!s->phy_reset && offset == DDR_PHY_READY) {
        *value = s->normal_mode ? DDR_PHY_READY_BIT : 0;
        return MEMTX_OK;
    }
    if (!s->phy_reset && (reg == DDR_PHY_ZQ_STATUS ||
                         reg == DDR_PHY_RW_TRAINING_STATUS ||
                         reg == DDR_PHY_WL_DQS_STATUS)) {
        *value = 0;
        return MEMTX_OK;
    }
    if (!s->phy_reset && phy_config_register(reg)) {
        *value = extract32(s->phy_config[offset / 4], (offset & 3) * 8,
                           size * 8);
        return MEMTX_OK;
    }

    qemu_log_mask(LOG_UNIMP, "d33x-ddr-phy: read at 0x%" HWADDR_PRIx "\n",
                  offset);
    return MEMTX_ERROR;
}

static MemTxResult phy_write(void *opaque, hwaddr offset, uint64_t value,
                            unsigned size, MemTxAttrs attrs)
{
    ArtInChipD33xDDR *s = opaque;

    if (!s->phy_reset && phy_config_register(offset & ~3)) {
        uint32_t *reg = &s->phy_config[offset / 4];
        uint32_t previous = *reg;

        *reg = deposit32(*reg, (offset & 3) * 8, size * 8, value);
        if ((offset & ~3) == DDR_PHY_ZQ_CONTROL &&
            (*reg & DDR_PHY_ZQ_START) && !(previous & DDR_PHY_ZQ_START)) {
            qemu_log_mask(LOG_UNIMP,
                          "d33x-ddr-phy: ZQ calibration pending "
                          "(control=0x%08x, references=0x%08x/0x%08x)\n",
                          *reg, s->phy_config[DDR_PHY_ZQ_REFERENCE0 / 4],
                          s->phy_config[DDR_PHY_ZQ_REFERENCE1 / 4]);
        }
        return MEMTX_OK;
    }
    qemu_log_mask(LOG_UNIMP, "d33x-ddr-phy: write at 0x%" HWADDR_PRIx "\n",
                  offset);
    return MEMTX_ERROR;
}

static const MemoryRegionOps ddrc_ops = {
    .read_with_attrs = ddrc_read,
    .write_with_attrs = ddrc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static const MemoryRegionOps phy_ops = {
    .read_with_attrs = phy_read,
    .write_with_attrs = phy_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 2, .max_access_size = 4 },
};

static void d33x_ddr_apb_reset(void *opaque, int index, int level)
{
    ArtInChipD33xDDR *s = opaque;

    if (index == 0) {
        s->controller_reset = level;
        if (level) {
            memset(s->config, 0, sizeof(s->config));
            s->sw_done = true;
            s->dfi_control = 0;
        }
    } else {
        s->phy_reset = level;
        if (level) {
            memset(s->phy_config, 0, sizeof(s->phy_config));
        }
    }
    d33x_ddr_update_dfi(s);
}

static void d33x_ddr_reset(Object *obj, ResetType type)
{
    d33x_ddr_apb_reset(obj, 0, 1);
    d33x_ddr_apb_reset(obj, 1, 1);
}

static void d33x_ddr_init(Object *obj)
{
    ArtInChipD33xDDR *s = ARTINCHIP_D33X_DDR(obj);
    DeviceState *dev = DEVICE(obj);

    s->controller_clock = qdev_init_clock_in(dev, "controller-clock",
                                            d33x_ddr_clock_update, s,
                                            ClockUpdate);
    s->phy_clock = qdev_init_clock_in(dev, "phy-clock", d33x_ddr_clock_update,
                                     s, ClockUpdate);

    memory_region_init_io(&s->controller, obj, &ddrc_ops, s, "d33x-ddrc",
                          DDR_MMIO_SIZE);
    memory_region_init_io(&s->phy, obj, &phy_ops, s, "d33x-ddr-phy",
                          DDR_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->controller);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->phy);
    qdev_init_gpio_in_named(DEVICE(s), d33x_ddr_apb_reset, "apb-reset", 2);
}

static const VMStateDescription d33x_ddr_vmstate = {
    .name = TYPE_ARTINCHIP_D33X_DDR,
    .version_id = 2,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(config, ArtInChipD33xDDR, DDRC_CONFIG_SIZE / 4),
        VMSTATE_UINT32_ARRAY(phy_config, ArtInChipD33xDDR,
                             DDR_PHY_CONFIG_SIZE / 4),
        VMSTATE_BOOL(controller_reset, ArtInChipD33xDDR),
        VMSTATE_BOOL(phy_reset, ArtInChipD33xDDR),
        VMSTATE_BOOL(sw_done, ArtInChipD33xDDR),
        VMSTATE_UINT32_V(dfi_control, ArtInChipD33xDDR, 2),
        VMSTATE_BOOL_V(dfi_complete, ArtInChipD33xDDR, 2),
        VMSTATE_BOOL_V(normal_mode, ArtInChipD33xDDR, 2),
        VMSTATE_END_OF_LIST()
    },
};

static void d33x_ddr_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->user_creatable = false;
    dc->vmsd = &d33x_ddr_vmstate;
    RESETTABLE_CLASS(klass)->phases.hold = d33x_ddr_reset;
}

static const TypeInfo d33x_ddr_info = {
    .name = TYPE_ARTINCHIP_D33X_DDR,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ArtInChipD33xDDR),
    .instance_init = d33x_ddr_init,
    .class_init = d33x_ddr_class_init,
};

static void d33x_ddr_register_types(void)
{
    type_register_static(&d33x_ddr_info);
}

type_init(d33x_ddr_register_types)
