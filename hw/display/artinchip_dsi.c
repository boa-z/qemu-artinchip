/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/fifo8.h"
#include "hw/core/clock.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/display/artinchip_dsi.h"
#include "migration/vmstate.h"

#define DSI_CTL 0x00
#define DSI_HEADER 0x20
#define DSI_PAYLOAD 0x24
#define DSI_PACKET_STATUS 0x58
#define DSI_IRQ_EN1 0x60
#define DSI_IRQ_EN2 0x64
#define DSI_IRQ_ST1 0x68
#define DSI_IRQ_ST2 0x6c
#define DSI_PHY_CFG 0x80
#define DSI_PHY_STATUS 0x84
#define DSI_DPI_IF_CFG 0x400
#define DSI_ANA2 0x504
#define DSI_LAST_REG 0x50c
#define DSI_ENABLE BIT(0)
#define DSI_COMMAND_MODE BIT(1)
#define DSI_PHY_POWER (BIT(4) | BIT(5) | BIT(6))
#define DSI_ANA_POWER 0xff
#define DSI_RCAL_REQUEST (BIT(8) | BIT(9))
#define DSI_RCAL_DONE BIT(10)
#define DSI_ANA_CLOCK BIT(12)
#define DSI_PAYLOAD_OVERFLOW BIT(9)
#define DSI_PAYLOAD_UNDERFLOW BIT(10)
#define DSI_PAYLOAD_CAPACITY 256

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipDSIState, ARTINCHIP_DSI)

struct ArtInChipDSIState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clock;
    qemu_irq irq;
    qemu_irq video;
    Fifo8 payload;
    uint32_t regs[DSI_LAST_REG / 4 + 1];
    uint8_t panel_registers[256];
    bool backlight;
    bool panel_asleep;
    bool panel_display;
    bool external_phy;
    bool phy_calibrated;
};

static bool dsi_phy_ready(ArtInChipDSIState *s)
{
    uint32_t analog = s->regs[DSI_ANA2 / 4];

    return clock_is_enabled(s->clock) &&
           (s->external_phy ? s->phy_calibrated :
            (analog & (DSI_RCAL_DONE | DSI_ANA_CLOCK)) ==
            (DSI_RCAL_DONE | DSI_ANA_CLOCK)) &&
           (s->regs[DSI_PHY_CFG / 4] & DSI_PHY_POWER) == DSI_PHY_POWER;
}

static void dsi_update_outputs(ArtInChipDSIState *s)
{
    uint32_t control = s->regs[DSI_CTL / 4];

    qemu_set_irq(s->video, dsi_phy_ready(s) && (control & DSI_ENABLE) &&
                 !(control & DSI_COMMAND_MODE) && s->backlight &&
                 (!s->external_phy || (s->regs[DSI_PHY_CFG / 4] & BIT(2))) &&
                 !s->panel_asleep && s->panel_display &&
                 !(s->regs[DSI_DPI_IF_CFG / 4] & BIT(2)));
    qemu_set_irq(s->irq,
                 (s->regs[DSI_IRQ_ST1 / 4] & s->regs[DSI_IRQ_EN1 / 4]) ||
                 (s->regs[DSI_IRQ_ST2 / 4] & s->regs[DSI_IRQ_EN2 / 4]));
}

static void dsi_panel_reset(ArtInChipDSIState *s)
{
    s->panel_asleep = true;
    s->panel_display = false;
    memset(s->panel_registers, 0, sizeof(s->panel_registers));
}

static void dsi_backlight(void *opaque, int line, int level)
{
    ArtInChipDSIState *s = opaque;

    s->backlight = level;
    dsi_update_outputs(s);
}

static void dsi_clock_changed(void *opaque, ClockEvent event)
{
    dsi_update_outputs(opaque);
}

static void dsi_external_ready(void *opaque, int line, int level)
{
    ArtInChipDSIState *s = opaque;

    s->phy_calibrated = level;
    dsi_update_outputs(s);
}

static void dsi_dcs_write(ArtInChipDSIState *s, uint8_t command,
                          uint8_t parameter)
{
    switch (command) {
    case 0x01:
        dsi_panel_reset(s);
        break;
    case 0x10:
    case 0x11:
        s->panel_asleep = command == 0x10;
        break;
    case 0x28:
    case 0x29:
        s->panel_display = command == 0x29;
        break;
    default:
        s->panel_registers[command] = parameter;
        break;
    }
}

static void dsi_send_packet(ArtInChipDSIState *s, uint32_t header)
{
    unsigned type = extract32(header, 0, 6);
    unsigned length = extract32(header, 8, 16);

    if (!dsi_phy_ready(s) || !(s->regs[DSI_CTL / 4] & DSI_ENABLE)) {
        s->regs[DSI_IRQ_ST2 / 4] |= BIT(0);
        return;
    }
    switch (type) {
    case 0x05:
    case 0x15:
        dsi_dcs_write(s, length, length >> 8);
        break;
    case 0x29:
    case 0x39:
        if (!length || fifo8_num_used(&s->payload) < length) {
            s->regs[DSI_IRQ_ST2 / 4] |= DSI_PAYLOAD_UNDERFLOW;
        } else if (type == 0x39) {
            uint8_t cmd = fifo8_pop(&s->payload);
            uint8_t param = length > 1 ? fifo8_pop(&s->payload) : 0;

            dsi_dcs_write(s, cmd, param);
        }
        fifo8_reset(&s->payload);
        break;
    case 0x04:
    case 0x06:
    case 0x14:
    case 0x24:
        s->regs[DSI_IRQ_ST2 / 4] |= BIT(1);
        break;
    }
}

static uint64_t dsi_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipDSIState *s = opaque;
    uint32_t status = 0;

    if (s->external_phy && !clock_is_enabled(s->clock)) {
        return 0;
    }
    switch (offset) {
    case DSI_PHY_STATUS: {
        static const uint32_t lane_status[] = {
            BIT(4) | BIT(5), BIT(7) | BIT(8), BIT(9) | BIT(10),
            BIT(11) | BIT(12),
        };
        unsigned lanes = extract32(s->regs[DSI_PHY_CFG / 4], 0, 2) + 1;

        if (dsi_phy_ready(s)) {
            status = BIT(0) | BIT(3);
            if (!(s->regs[DSI_PHY_CFG / 4] & BIT(2))) {
                status |= BIT(2);
            }
            for (unsigned index = 0; index < lanes; index++) {
                status |= lane_status[index];
            }
        }
        return status;
    }
    case DSI_PACKET_STATUS:
        return BIT(0) | BIT(4) |
               (fifo8_is_empty(&s->payload) ? BIT(2) : 0) |
               (fifo8_is_full(&s->payload) ? BIT(3) : 0);
    default:
        return offset <= DSI_LAST_REG ? s->regs[offset / 4] : 0;
    }
}

static void dsi_write(void *opaque, hwaddr offset, uint64_t value,
                      unsigned size)
{
    ArtInChipDSIState *s = opaque;

    if (s->external_phy && !clock_is_enabled(s->clock)) {
        return;
    }
    switch (offset) {
    case DSI_ANA2:
        value &= ~DSI_RCAL_DONE;
        if (!s->external_phy && clock_is_enabled(s->clock) &&
            (value & (DSI_RCAL_REQUEST | DSI_ANA_POWER)) ==
                     (DSI_RCAL_REQUEST | DSI_ANA_POWER)) {
            value |= DSI_RCAL_DONE;
        }
        s->regs[offset / 4] = value;
        break;
    case DSI_HEADER:
        dsi_send_packet(s, value);
        break;
    case DSI_PAYLOAD:
        if (fifo8_num_free(&s->payload) < 4) {
            s->regs[DSI_IRQ_ST2 / 4] |= DSI_PAYLOAD_OVERFLOW;
        } else {
            for (unsigned byte = 0; byte < 4; byte++, value >>= 8) {
                fifo8_push(&s->payload, value);
            }
        }
        break;
    case DSI_IRQ_ST1:
    case DSI_IRQ_ST2:
        s->regs[offset / 4] &= ~value;
        break;
    case DSI_PHY_STATUS:
    case DSI_PACKET_STATUS:
        return;
    default:
        if (offset <= DSI_LAST_REG) {
            s->regs[offset / 4] = value;
        }
        break;
    }
    dsi_update_outputs(s);
}

static const MemoryRegionOps dsi_ops = {
    .read = dsi_read,
    .write = dsi_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void dsi_reset(Object *obj, ResetType type)
{
    ArtInChipDSIState *s = ARTINCHIP_DSI(obj);

    memset(s->regs, 0, sizeof(s->regs));
    fifo8_reset(&s->payload);
    dsi_update_outputs(s);
}

static void dsi_reset_input(void *opaque, int line, int level)
{
    if (level) {
        device_cold_reset(opaque);
    }
}

static void dsi_init(Object *obj)
{
    ArtInChipDSIState *s = ARTINCHIP_DSI(obj);
    DeviceState *dev = DEVICE(obj);
    SysBusDevice *bus = SYS_BUS_DEVICE(obj);

    fifo8_create(&s->payload, DSI_PAYLOAD_CAPACITY);
    dsi_panel_reset(s);
    s->clock = qdev_init_clock_in(dev, "clock", dsi_clock_changed, s,
                                 ClockUpdate);
    qdev_init_gpio_in_named(dev, dsi_reset_input, "reset", 1);
    qdev_init_gpio_in_named(dev, dsi_backlight, "backlight", 1);
    qdev_init_gpio_in_named(dev, dsi_external_ready, "phy-ready", 1);
    qdev_init_gpio_out_named(dev, &s->video, "video", 1);
    sysbus_init_irq(bus, &s->irq);
    memory_region_init_io(&s->mmio, obj, &dsi_ops, s,
                          TYPE_ARTINCHIP_DSI, 0x1000);
    sysbus_init_mmio(bus, &s->mmio);
}

static void dsi_finalize(Object *obj)
{
    fifo8_destroy(&ARTINCHIP_DSI(obj)->payload);
}

static int dsi_post_load(void *opaque, int version)
{
    dsi_update_outputs(opaque);
    return 0;
}

static const VMStateDescription vmstate_dsi = {
    .name = TYPE_ARTINCHIP_DSI,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = dsi_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, ArtInChipDSIState, DSI_LAST_REG / 4 + 1),
        VMSTATE_UINT8_ARRAY(panel_registers, ArtInChipDSIState, 256),
        VMSTATE_BOOL(backlight, ArtInChipDSIState),
        VMSTATE_BOOL(panel_asleep, ArtInChipDSIState),
        VMSTATE_BOOL(panel_display, ArtInChipDSIState),
        VMSTATE_FIFO8(payload, ArtInChipDSIState),
        VMSTATE_END_OF_LIST()
    },
};

static const Property dsi_properties[] = {
    DEFINE_PROP_BOOL("external-phy", ArtInChipDSIState, external_phy, false),
};

static void dsi_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->vmsd = &vmstate_dsi;
    dc->user_creatable = false;
    device_class_set_props(dc, dsi_properties);
    RESETTABLE_CLASS(klass)->phases.hold = dsi_reset;
}

static const TypeInfo dsi_types[] = {{
    .name = TYPE_ARTINCHIP_DSI,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ArtInChipDSIState),
    .instance_init = dsi_init,
    .instance_finalize = dsi_finalize,
    .class_init = dsi_class_init,
} };

DEFINE_TYPES(dsi_types)
