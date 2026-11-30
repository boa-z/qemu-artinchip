/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/sysbus.h"
#include "hw/display/artinchip_dphy.h"
#include "migration/vmstate.h"

#define PHY_STATUS 0x110
#define PHY_ULPS 0x11c
#define PHY_INIT 0x130
#define PHY_RES_CAL_OK BIT(16)
#define PHY_SW_INIT BIT(31)
#define PHY_SUPPLIES (BIT(4) | BIT(3) | BIT(2))
#define PHY_RES_CAL_EN BIT(1)
#define PHY_TX_INIT (PHY_SW_INIT | PHY_SUPPLIES | PHY_RES_CAL_EN)
#define PHY_MMIO_SIZE 0x1000
#define PHY_REG_COUNT (0x200 / 4 + 1)

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipDPHYState, ARTINCHIP_DPHY)

struct ArtInChipDPHYState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clock;
    qemu_irq ready;
    uint32_t regs[PHY_REG_COUNT];
};

static bool dphy_tx_ready(ArtInChipDPHYState *s)
{
    return clock_is_enabled(s->clock) &&
           (s->regs[PHY_INIT / 4] & PHY_TX_INIT) == PHY_TX_INIT;
}

static void dphy_clock_changed(void *opaque, ClockEvent event)
{
    ArtInChipDPHYState *s = opaque;

    qemu_set_irq(s->ready, dphy_tx_ready(s));
}

static uint64_t dphy_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipDPHYState *s = opaque;

    if (!clock_is_enabled(s->clock) || offset / 4 >= PHY_REG_COUNT) {
        return 0;
    }
    if (offset == PHY_STATUS) {
        return dphy_tx_ready(s) ? PHY_RES_CAL_OK : 0;
    }
    return s->regs[offset / 4];
}

static void dphy_write(void *opaque, hwaddr offset, uint64_t value,
                       unsigned size)
{
    ArtInChipDPHYState *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    switch (offset) {
    case 0x000:
    case 0x004:
    case 0x030 ... 0x044:
    case 0x108:
    case PHY_ULPS:
    case PHY_INIT:
        s->regs[offset / 4] = value;
        qemu_set_irq(s->ready, dphy_tx_ready(s));
        break;
    }
}

static const MemoryRegionOps dphy_ops = {
    .read = dphy_read,
    .write = dphy_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static void dphy_reset(Object *obj, ResetType type)
{
    ArtInChipDPHYState *s = ARTINCHIP_DPHY(obj);

    memset(s->regs, 0, sizeof(s->regs));
    qemu_set_irq(s->ready, 0);
}

static void dphy_reset_input(void *opaque, int index, int level)
{
    if (level) {
        dphy_reset(OBJECT(opaque), RESET_TYPE_COLD);
    }
}

static int dphy_post_load(void *opaque, int version)
{
    ArtInChipDPHYState *s = opaque;

    qemu_set_irq(s->ready, dphy_tx_ready(s));
    return 0;
}

static const VMStateDescription vmstate_dphy = {
    .name = TYPE_ARTINCHIP_DPHY,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = dphy_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, ArtInChipDPHYState, PHY_REG_COUNT),
        VMSTATE_END_OF_LIST()
    },
};

static void dphy_init(Object *obj)
{
    ArtInChipDPHYState *s = ARTINCHIP_DPHY(obj);
    DeviceState *dev = DEVICE(obj);

    s->clock = qdev_init_clock_in(dev, "clock", dphy_clock_changed, s,
                                 ClockUpdate);
    qdev_init_gpio_in_named(dev, dphy_reset_input, "reset", 1);
    qdev_init_gpio_out_named(dev, &s->ready, "ready", 1);
    memory_region_init_io(&s->mmio, obj, &dphy_ops, s,
                          TYPE_ARTINCHIP_DPHY, PHY_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->mmio);
}

static void dphy_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->vmsd = &vmstate_dphy;
    dc->user_creatable = false;
    RESETTABLE_CLASS(klass)->phases.hold = dphy_reset;
}

static const TypeInfo dphy_info = {
    .name = TYPE_ARTINCHIP_DPHY,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ArtInChipDPHYState),
    .instance_init = dphy_init,
    .class_init = dphy_class_init,
};

static void dphy_register_types(void)
{
    type_register_static(&dphy_info);
}

type_init(dphy_register_types)
