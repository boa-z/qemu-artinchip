/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/sysbus.h"
#include "hw/display/artinchip_de.h"
#include "migration/vmstate.h"

#define LVDS_CTL       0x00
#define LVDS_CLK       0x10
#define LVDS_SWAP0     0x20
#define LVDS_SWAP1     0x24
#define LVDS_POL0      0x28
#define LVDS_POL1      0x2c
#define LVDS_PHY0      0x30
#define LVDS_PHY1      0x34
#define LVDS_REG_COUNT (LVDS_PHY1 / 4 + 1)

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipLVDSState, ARTINCHIP_LVDS)

struct ArtInChipLVDSState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clock;
    qemu_irq output;
    uint32_t regs[LVDS_REG_COUNT];
};

static void lvds_update(void *opaque, ClockEvent event)
{
    ArtInChipLVDSState *s = opaque;

    qemu_set_irq(s->output, clock_is_enabled(s->clock) && (s->regs[0] & 1));
}

static uint32_t lvds_mask(hwaddr offset)
{
    switch (offset) {
    case LVDS_CTL:
        return 0x337;
    case LVDS_CLK:
        return UINT32_MAX;
    case LVDS_SWAP0:
    case LVDS_SWAP1:
        return 0x77777;
    case LVDS_POL0:
    case LVDS_POL1:
        return 0x1f;
    case LVDS_PHY0:
    case LVDS_PHY1:
        return 0x1f0ff;
    default:
        return 0;
    }
}

static uint64_t lvds_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipLVDSState *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return 0;
    }
    if (lvds_mask(offset)) {
        return s->regs[offset / 4];
    }
    qemu_log_mask(LOG_UNIMP, "artinchip-lvds: read 0x%" HWADDR_PRIx "\n",
                  offset);
    return 0;
}

static void lvds_write(void *opaque, hwaddr offset, uint64_t value,
                       unsigned size)
{
    ArtInChipLVDSState *s = opaque;
    uint32_t mask = lvds_mask(offset);

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    if (!mask) {
        qemu_log_mask(LOG_UNIMP, "artinchip-lvds: write 0x%" HWADDR_PRIx "\n",
                      offset);
        return;
    }
    s->regs[offset / 4] = value & mask;
    lvds_update(s, ClockUpdate);
}

static const MemoryRegionOps lvds_ops = {
    .read = lvds_read,
    .write = lvds_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void lvds_reset_in(void *opaque, int index, int level)
{
    if (level) {
        device_cold_reset(opaque);
    }
}

static void lvds_init(Object *obj)
{
    ArtInChipLVDSState *s = ARTINCHIP_LVDS(obj);

    s->clock = qdev_init_clock_in(DEVICE(s), "clock", lvds_update, s,
                                  ClockUpdate);
    qdev_init_gpio_in_named(DEVICE(s), lvds_reset_in, "reset", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->output, "output", 1);
    memory_region_init_io(&s->mmio, obj, &lvds_ops, s, TYPE_ARTINCHIP_LVDS,
                          0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
}

static void lvds_reset(Object *obj, ResetType type)
{
    ArtInChipLVDSState *s = ARTINCHIP_LVDS(obj);

    memset(s->regs, 0, sizeof(s->regs));
    lvds_update(s, ClockUpdate);
}

static int lvds_post_load(void *opaque, int version_id)
{
    lvds_update(opaque, ClockUpdate);
    return 0;
}

static const VMStateDescription lvds_vmstate = {
    .name = TYPE_ARTINCHIP_LVDS,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = lvds_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, ArtInChipLVDSState, LVDS_REG_COUNT),
        VMSTATE_CLOCK(clock, ArtInChipLVDSState),
        VMSTATE_END_OF_LIST()
    },
};

static void lvds_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->user_creatable = false;
    dc->vmsd = &lvds_vmstate;
    RESETTABLE_CLASS(klass)->phases.hold = lvds_reset;
}

static const TypeInfo lvds_types[] = {
    {
        .name = TYPE_ARTINCHIP_LVDS,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipLVDSState),
        .instance_init = lvds_init,
        .class_init = lvds_class_init,
    },
};

DEFINE_TYPES(lvds_types)
