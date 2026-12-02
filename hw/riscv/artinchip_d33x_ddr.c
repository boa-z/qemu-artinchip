#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "hw/core/clock.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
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
#define DDR_PHY_ZQ_RESULT 0x160
#define DDR_PHY_ZQ_STATUS 0x164
#define DDR_PHY_WL_DQS_STATUS 0x174
#define DDR_PHY_INIT_PROBE 0x288

typedef enum Demo132ReplayStage {
    REPLAY_IDLE,
    REPLAY_ZQ,
    REPLAY_WRITE_LEVEL,
    REPLAY_DQS_GATE,
    REPLAY_READ_TRAINING,
    REPLAY_WRITE_ARMED,
    REPLAY_WRITE_TRAINING,
} Demo132ReplayStage;

/* Synthetic results from the Demo132 DDR3 cold-boot replay experiment. */
static const struct {
    uint16_t offset;
    Demo132ReplayStage stage;
    uint32_t value;
} demo132_replay_results[] = {
    { DDR_PHY_ZQ_RESULT, REPLAY_ZQ, 0x0f0f0505 },
    { 0x280, REPLAY_WRITE_LEVEL, 0x001a0000 },
    { 0x380, REPLAY_WRITE_LEVEL, 0x00210000 },
    { 0x284, REPLAY_DQS_GATE, 0x22334455 },
    { 0x384, REPLAY_DQS_GATE, 0x33445566 },
    { 0x1c4, REPLAY_READ_TRAINING, 0 },
    { 0x294, REPLAY_READ_TRAINING, 0x18202a30 },
    { 0x298, REPLAY_READ_TRAINING, 0x1c242e34 },
    { 0x2a0, REPLAY_READ_TRAINING, 0x10182228 },
    { 0x2a4, REPLAY_READ_TRAINING, 0x141c262c },
    { 0x2ac, REPLAY_READ_TRAINING, 0x17000000 },
    { 0x2ec, REPLAY_READ_TRAINING, 0x10101414 },
    { 0x394, REPLAY_READ_TRAINING, 0x18202a30 },
    { 0x398, REPLAY_READ_TRAINING, 0x1c242e34 },
    { 0x3a0, REPLAY_READ_TRAINING, 0x10182228 },
    { 0x3a4, REPLAY_READ_TRAINING, 0x141c262c },
    { 0x3ac, REPLAY_READ_TRAINING, 0x19000000 },
    { 0x3ec, REPLAY_READ_TRAINING, 0x10101818 },
    { 0x2c0, REPLAY_WRITE_TRAINING, 0x8008 },
    { 0x2c4, REPLAY_WRITE_TRAINING, 0x202020 },
    { 0x2c8, REPLAY_WRITE_TRAINING, 0x242424 },
    { 0x2cc, REPLAY_WRITE_TRAINING, 0x900c },
    { 0x2e0, REPLAY_WRITE_TRAINING, 0x181818 },
    { 0x2e4, REPLAY_WRITE_TRAINING, 0x1a1a1a },
    { 0x3c0, REPLAY_WRITE_TRAINING, 0x8008 },
    { 0x3c4, REPLAY_WRITE_TRAINING, 0x202020 },
    { 0x3c8, REPLAY_WRITE_TRAINING, 0x242424 },
    { 0x3cc, REPLAY_WRITE_TRAINING, 0x900c },
    { 0x3e0, REPLAY_WRITE_TRAINING, 0x181818 },
    { 0x3e4, REPLAY_WRITE_TRAINING, 0x1a1a1a },
};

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
    uint32_t experimental_demo132_training;
    uint8_t replay_stage;
};

static void d33x_ddr_update_dfi(ArtInChipD33xDDR *s)
{
    if (s->controller_reset || s->phy_reset ||
        !clock_is_enabled(s->controller_clock) ||
        !clock_is_enabled(s->phy_clock)) {
        s->dfi_complete = false;
        s->normal_mode = false;
        s->replay_stage = REPLAY_IDLE;
        return;
    }

    if (s->dfi_control & DDRC_DFI_INIT_START) {
        s->normal_mode = false;
        s->dfi_complete = true;
        s->replay_stage = REPLAY_IDLE;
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

static void demo132_replay_trigger(ArtInChipD33xDDR *s, hwaddr reg,
                                  uint32_t previous, uint32_t value)
{
    static const struct {
        hwaddr reg;
        uint32_t bit;
        uint32_t value;
        Demo132ReplayStage stage;
    } requests[] = {
        { 0x04, BIT(4), 0x40444690, REPLAY_WRITE_LEVEL },
        { 0x04, BIT(0), 0x40444609, REPLAY_DQS_GATE },
        { 0xa4, BIT(0), 0x00000201, REPLAY_READ_TRAINING },
        { 0xb0, BIT(1), 0x00000183, REPLAY_WRITE_ARMED },
        { 0xb0, BIT(25), 0x02000183, REPLAY_WRITE_TRAINING },
    };
    uint32_t rising = value & ~previous;

    if (!s->normal_mode) {
        return;
    }
    if (reg == DDR_PHY_ZQ_CONTROL && (rising & DDR_PHY_ZQ_START)) {
        s->replay_stage = REPLAY_IDLE;
        if (value == 0x1ff0fc01 &&
            s->phy_config[DDR_PHY_ZQ_REFERENCE0 / 4] == 0x80db &&
            s->phy_config[DDR_PHY_ZQ_REFERENCE1 / 4] == 0x80aa) {
            s->replay_stage = REPLAY_ZQ;
            qemu_log_mask(LOG_UNIMP, "d33x-ddr-phy: replaying synthetic "
                          "Demo132 DDR3 training results\n");
        }
        return;
    }
    for (size_t index = 0; index < ARRAY_SIZE(requests); index++) {
        if (reg == requests[index].reg && value == requests[index].value &&
            (rising & requests[index].bit) &&
            s->replay_stage + 1 == requests[index].stage) {
            s->replay_stage = requests[index].stage;
            return;
        }
    }
}

static bool demo132_replay_read(ArtInChipD33xDDR *s, hwaddr reg,
                               uint32_t *value)
{
    switch (reg) {
    case DDR_PHY_ZQ_STATUS:
        *value = s->replay_stage == REPLAY_ZQ &&
            (s->phy_config[DDR_PHY_ZQ_CONTROL / 4] & DDR_PHY_ZQ_START)
            ? BIT(28) : 0;
        return true;
    case DDR_PHY_WL_DQS_STATUS:
        *value = 0;
        if (s->replay_stage == REPLAY_WRITE_LEVEL &&
            (s->phy_config[0x04 / 4] & BIT(4))) {
            *value = BIT(11) | (3 << 16);
        } else if (s->replay_stage == REPLAY_DQS_GATE &&
                   (s->phy_config[0x04 / 4] & BIT(0))) {
            *value = BIT(10) | 3;
        }
        return true;
    case DDR_PHY_RW_TRAINING_STATUS:
        *value = 0;
        if (s->replay_stage == REPLAY_READ_TRAINING &&
            (s->phy_config[0xa4 / 4] & BIT(0))) {
            *value = BIT(0);
        } else if (s->replay_stage == REPLAY_WRITE_TRAINING &&
                   (s->phy_config[0xb0 / 4] & BIT(1))) {
            *value = BIT(6) | BIT(7);
        }
        return true;
    }
    for (size_t index = 0; index < ARRAY_SIZE(demo132_replay_results);
         index++) {
        if (reg == demo132_replay_results[index].offset &&
            s->replay_stage >= demo132_replay_results[index].stage) {
            *value = demo132_replay_results[index].value;
            return true;
        }
    }
    return false;
}

static MemTxResult phy_read(void *opaque, hwaddr offset, uint64_t *value,
                           unsigned size, MemTxAttrs attrs)
{
    ArtInChipD33xDDR *s = opaque;
    hwaddr reg = offset & ~3;
    uint32_t result;

    if (offset == DDR_PHY_INIT_PROBE) {
        *value = 0;
        return MEMTX_OK;
    }
    if (!s->phy_reset && offset == DDR_PHY_READY) {
        *value = s->normal_mode ? DDR_PHY_READY_BIT : 0;
        return MEMTX_OK;
    }
    if (!s->phy_reset && s->experimental_demo132_training &&
        demo132_replay_read(s, reg, &result)) {
        *value = extract32(result, (offset & 3) * 8, size * 8);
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
        if (s->experimental_demo132_training) {
            demo132_replay_trigger(s, offset & ~3, previous, *reg);
        }
        if (s->replay_stage == REPLAY_IDLE &&
            (offset & ~3) == DDR_PHY_ZQ_CONTROL &&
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

static int d33x_ddr_post_load(void *opaque, int version)
{
    ArtInChipD33xDDR *s = opaque;

    if (s->replay_stage > REPLAY_WRITE_TRAINING ||
        (s->replay_stage != REPLAY_IDLE && !s->experimental_demo132_training)) {
        return -EINVAL;
    }
    return 0;
}

static const VMStateDescription d33x_ddr_vmstate = {
    .name = TYPE_ARTINCHIP_D33X_DDR,
    .version_id = 4,
    .minimum_version_id = 1,
    .post_load = d33x_ddr_post_load,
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
        VMSTATE_UINT8_V(replay_stage, ArtInChipD33xDDR, 3),
        VMSTATE_UINT32_EQUAL_V(experimental_demo132_training, ArtInChipD33xDDR,
                               4),
        VMSTATE_END_OF_LIST()
    },
};

static const Property d33x_ddr_properties[] = {
    DEFINE_PROP_BIT("experimental-demo132-training", ArtInChipD33xDDR,
                    experimental_demo132_training, 0, false),
};

static void d33x_ddr_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->user_creatable = false;
    dc->vmsd = &d33x_ddr_vmstate;
    device_class_set_props(dc, d33x_ddr_properties);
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
