/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "migration/vmstate.h"
#include "net/can_emu.h"

#define TYPE_D12P_CANFD "artinchip-canfd-v10"
#define CANFD_TX 0x50
#define CANFD_CFG 0xa0
#define CANFD_TCMD 0xa1
#define CANFD_TCTRL 0xa2
#define CANFD_RCTRL 0xa3
#define CANFD_RTIE 0xa4
#define CANFD_RTIF 0xa5
#define CANFD_ERRINT 0xa6
#define CANFD_EALCAP 0xb0
#define CANFD_ACFCTRL 0xb4
#define CANFD_EN0 0xb6
#define CANFD_EN1 0xb7
#define CANFD_ACODE 0xb8
#define CANFD_CFG_RESET BIT(7)
#define CANFD_CFG_EXTERNAL BIT(6)
#define CANFD_CFG_INTERNAL BIT(5)
#define CANFD_TCMD_LISTEN BIT(6)
#define CANFD_TCMD_STANDBY BIT(5)
#define CANFD_TCMD_TPE BIT(4)
#define CANFD_RCTRL_RREL BIT(4)
#define CANFD_RCTRL_SACK BIT(7)
#define CANFD_RCTRL_ROV BIT(5)
#define CANFD_RTIF_RX BIT(7)
#define CANFD_RTIF_OVERRUN BIT(6)
#define CANFD_RTIF_TX BIT(3)
#define CANFD_RTIF_ERROR BIT(1)
#define CANFD_ERR_ENABLE BIT(1)
#define CANFD_ERR_FLAG BIT(0)
#define CANFD_FORMAT_EXT BIT(7)
#define CANFD_FORMAT_RTR BIT(6)
#define CANFD_FORMAT_FD BIT(5)
#define CANFD_FORMAT_BRS BIT(4)
#define CANFD_ESI BIT(31)
#define CANFD_SLOT_BYTES 72

OBJECT_DECLARE_SIMPLE_TYPE(D12PCanFd, D12P_CANFD)

struct D12PCanFd {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clk;
    qemu_irq irq;
    CanBusState *bus;
    CanBusClientState client;
    uint8_t regs[0x20];
    uint8_t tx[CANFD_SLOT_BYTES];
    uint8_t rx[CANFD_SLOT_BYTES];
    uint32_t filter[2][16];
    bool rx_valid;
};

static uint8_t *canfd_reg(D12PCanFd *s, unsigned offset)
{
    return &s->regs[offset - CANFD_CFG];
}

static void canfd_update_irq(D12PCanFd *s)
{
    unsigned error = *canfd_reg(s, CANFD_ERRINT);
    bool active = (*canfd_reg(s, CANFD_RTIE) & *canfd_reg(s, CANFD_RTIF)) ||
                  ((error & CANFD_ERR_ENABLE) && (error & CANFD_ERR_FLAG));

    qemu_set_irq(s->irq, clock_is_enabled(s->clk) && active);
}

static bool canfd_active(D12PCanFd *s)
{
    return clock_is_enabled(s->clk) &&
           !(*canfd_reg(s, CANFD_CFG) & CANFD_CFG_RESET) &&
           !(*canfd_reg(s, CANFD_TCMD) & CANFD_TCMD_STANDBY);
}

static bool canfd_filter(D12PCanFd *s, uint32_t id)
{
    unsigned enabled = *canfd_reg(s, CANFD_EN0) |
                       ((unsigned)*canfd_reg(s, CANFD_EN1) << 8);

    if (!enabled) {
        return true;
    }
    for (unsigned index = 0; index < 16; index++) {
        uint32_t mask = s->filter[1][index] & QEMU_CAN_EFF_MASK;

        if ((enabled & BIT(index)) && !((id ^ s->filter[0][index]) & mask)) {
            return true;
        }
    }
    return false;
}

static void canfd_receive_frame(D12PCanFd *s, const qemu_can_frame *frame)
{
    bool ext = frame->can_id & QEMU_CAN_EFF_FLAG;
    bool rtr = frame->can_id & QEMU_CAN_RTR_FLAG;
    bool fd = frame->flags & QEMU_CAN_FRMF_TYPE_FD;
    uint32_t id = frame->can_id & (ext ? QEMU_CAN_EFF_MASK : QEMU_CAN_SFF_MASK);
    unsigned length = frame->can_dlc;
    unsigned format;

    if ((frame->can_id & QEMU_CAN_ERR_FLAG) || length > (fd ? 64 : 8) ||
        (fd && rtr) || !canfd_filter(s, id)) {
        return;
    }
    if (s->rx_valid) {
        *canfd_reg(s, CANFD_RCTRL) |= CANFD_RCTRL_ROV;
        *canfd_reg(s, CANFD_RTIF) |= CANFD_RTIF_OVERRUN;
        return;
    }
    format = can_len2dlc(length) | (ext ? CANFD_FORMAT_EXT : 0) |
             (rtr ? CANFD_FORMAT_RTR : 0) | (fd ? CANFD_FORMAT_FD : 0) |
             ((frame->flags & QEMU_CAN_FRMF_BRS) ? CANFD_FORMAT_BRS : 0);
    memset(s->rx, 0, sizeof(s->rx));
    stl_le_p(&s->rx[0], id | ((frame->flags & QEMU_CAN_FRMF_ESI) ?
                              CANFD_ESI : 0));
    stl_le_p(&s->rx[4], format);
    if (!rtr) {
        memcpy(&s->rx[8], frame->data, length);
    }
    s->rx_valid = true;
    *canfd_reg(s, CANFD_RTIF) |= CANFD_RTIF_RX;
}

static bool canfd_can_receive(CanBusClientState *client)
{
    D12PCanFd *s = container_of(client, D12PCanFd, client);

    return canfd_active(s) && !(*canfd_reg(s, CANFD_CFG) & CANFD_CFG_INTERNAL);
}

static ssize_t canfd_receive(CanBusClientState *client,
                             const qemu_can_frame *frames, size_t count)
{
    D12PCanFd *s = container_of(client, D12PCanFd, client);

    for (size_t index = 0; index < count; index++) {
        canfd_receive_frame(s, &frames[index]);
    }
    canfd_update_irq(s);
    return *canfd_reg(s, CANFD_TCMD) & CANFD_TCMD_LISTEN ? 0 : count;
}

static CanBusClientInfo canfd_client_info = {
    .can_receive = canfd_can_receive,
    .receive = canfd_receive,
};

static void canfd_send(D12PCanFd *s)
{
    qemu_can_frame frame = {};
    uint32_t id = ldl_le_p(&s->tx[0]);
    uint32_t format = ldl_le_p(&s->tx[4]);
    unsigned dlc = format & 15;
    unsigned cfg = *canfd_reg(s, CANFD_CFG);
    bool fd = format & CANFD_FORMAT_FD;
    bool rtr = format & CANFD_FORMAT_RTR;

    if (!canfd_active(s) || (*canfd_reg(s, CANFD_TCMD) & CANFD_TCMD_LISTEN) ||
        (fd && rtr)) {
        return;
    }
    frame.can_id = format & CANFD_FORMAT_EXT ?
                   (id & QEMU_CAN_EFF_MASK) | QEMU_CAN_EFF_FLAG :
                   id & QEMU_CAN_SFF_MASK;
    frame.can_id |= rtr ? QEMU_CAN_RTR_FLAG : 0;
    frame.can_dlc = fd ? can_dlc2len(dlc) : MIN(dlc, 8);
    frame.flags = fd ? QEMU_CAN_FRMF_TYPE_FD : 0;
    if (fd && (format & CANFD_FORMAT_BRS)) {
        frame.flags |= QEMU_CAN_FRMF_BRS;
    }
    if (!rtr) {
        memcpy(frame.data, &s->tx[8], frame.can_dlc);
    }
    if (cfg & CANFD_CFG_INTERNAL) {
        canfd_receive_frame(s, &frame);
    } else {
        bool loopback = cfg & CANFD_CFG_EXTERNAL;
        bool self_ack = loopback && (*canfd_reg(s, CANFD_RCTRL) &
                                     CANFD_RCTRL_SACK);

        if (can_bus_client_send(&s->client, &frame, 1) <= 0 && !self_ack) {
            *canfd_reg(s, CANFD_RTIF) |= CANFD_RTIF_ERROR;
            *canfd_reg(s, CANFD_EALCAP) = 4 << 5;
            *canfd_reg(s, CANFD_ERRINT) |= CANFD_ERR_FLAG;
            return;
        }
        if (loopback) {
            canfd_receive_frame(s, &frame);
        }
    }
    *canfd_reg(s, CANFD_RTIF) |= CANFD_RTIF_TX;
}

static unsigned canfd_read_byte(D12PCanFd *s, unsigned offset)
{
    if (offset < sizeof(s->rx)) {
        return s->rx_valid ? s->rx[offset] : 0;
    }
    if (offset >= CANFD_TX && offset - CANFD_TX < sizeof(s->tx)) {
        return s->tx[offset - CANFD_TX];
    }
    if (offset < CANFD_CFG || offset >= CANFD_CFG + sizeof(s->regs)) {
        return 0;
    }
    if (offset >= CANFD_ACODE && offset < CANFD_ACODE + 4) {
        unsigned selector = *canfd_reg(s, CANFD_ACFCTRL);

        return extract32(s->filter[!!(selector & BIT(5))][selector & 15],
                         8 * (offset - CANFD_ACODE), 8);
    }
    return *canfd_reg(s, offset) | (offset == CANFD_RCTRL && s->rx_valid);
}

static void canfd_write_byte(D12PCanFd *s, unsigned offset, uint8_t value)
{
    uint8_t *reg;

    if (offset >= CANFD_TX && offset - CANFD_TX < sizeof(s->tx)) {
        s->tx[offset - CANFD_TX] = value;
        return;
    }
    if (offset < CANFD_CFG || offset >= CANFD_CFG + sizeof(s->regs)) {
        return;
    }
    reg = canfd_reg(s, offset);
    switch (offset) {
    case CANFD_CFG:
        if ((value & CANFD_CFG_RESET) && !(*reg & CANFD_CFG_RESET)) {
            s->rx_valid = false;
            *canfd_reg(s, CANFD_RTIF) = 0;
        }
        *reg = value & 0xf8;
        break;
    case CANFD_TCMD:
        *reg = value & 0xe0;
        if (value & CANFD_TCMD_TPE) {
            canfd_send(s);
        }
        break;
    case CANFD_TCTRL:
        *reg = value & 0xb0;
        break;
    case CANFD_RCTRL:
        if (value & CANFD_RCTRL_RREL) {
            s->rx_valid = false;
        }
        *reg = (value & 0xc8) | (*reg & CANFD_RCTRL_ROV);
        break;
    case CANFD_RTIF:
        *reg &= ~value;
        if (value & CANFD_RTIF_OVERRUN) {
            *canfd_reg(s, CANFD_RCTRL) &= ~CANFD_RCTRL_ROV;
        }
        break;
    case CANFD_ERRINT:
        *reg = (*reg & CANFD_ERR_FLAG & ~value) | (value & 0x2a);
        break;
    case CANFD_ACODE ... CANFD_ACODE + 3:
        if (*canfd_reg(s, CANFD_CFG) & CANFD_CFG_RESET) {
            unsigned selector = *canfd_reg(s, CANFD_ACFCTRL);
            uint32_t *selected = &s->filter[!!(selector & BIT(5))]
                                          [selector & 15];

            *selected = deposit32(*selected, 8 * (offset - CANFD_ACODE),
                                  8, value);
        }
        break;
    case CANFD_EALCAP:
    case 0xb2:
    case 0xb3:
        break;
    default:
        *reg = value;
        break;
    }
}

static uint64_t canfd_read(void *opaque, hwaddr offset, unsigned size)
{
    D12PCanFd *s = opaque;
    uint64_t result = 0;

    if (clock_is_enabled(s->clk)) {
        for (unsigned index = 0; index < size; index++) {
            result |= (uint64_t)canfd_read_byte(s, offset + index) <<
                      (8 * index);
        }
    }
    return result;
}

static void canfd_write(void *opaque, hwaddr offset, uint64_t value,
                        unsigned size)
{
    D12PCanFd *s = opaque;

    if (!clock_is_enabled(s->clk)) {
        return;
    }
    for (unsigned index = 0; index < size; index++) {
        canfd_write_byte(s, offset + index, value >> (8 * index));
    }
    canfd_update_irq(s);
}

static const MemoryRegionOps canfd_ops = {
    .read = canfd_read,
    .write = canfd_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

static void canfd_reset(Object *obj, ResetType type)
{
    D12PCanFd *s = D12P_CANFD(obj);

    memset(s->regs, 0, sizeof(s->regs));
    memset(s->tx, 0, sizeof(s->tx));
    memset(s->rx, 0, sizeof(s->rx));
    memset(s->filter, 0, sizeof(s->filter));
    s->rx_valid = false;
    *canfd_reg(s, CANFD_CFG) = CANFD_CFG_RESET;
    canfd_update_irq(s);
}

static void canfd_reset_input(void *opaque, int index, int level)
{
    if (level) {
        canfd_reset(OBJECT(opaque), RESET_TYPE_COLD);
    }
}

static void canfd_clock_update(void *opaque, ClockEvent event)
{
    canfd_update_irq(opaque);
}

static void canfd_init(Object *obj)
{
    D12PCanFd *s = D12P_CANFD(obj);

    s->clk = qdev_init_clock_in(DEVICE(s), "clock", canfd_clock_update,
                               s, ClockUpdate);
    qdev_init_gpio_in_named(DEVICE(s), canfd_reset_input, "reset", 1);
    memory_region_init_io(&s->mmio, obj, &canfd_ops, s,
                          TYPE_D12P_CANFD, 0x10000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
}

static void canfd_realize(DeviceState *dev, Error **errp)
{
    D12PCanFd *s = D12P_CANFD(dev);

    s->client.info = &canfd_client_info;
    s->client.fd_mode = true;
    if (s->bus && can_bus_insert_client(s->bus, &s->client) < 0) {
        error_setg(errp, "Could not connect D12P CAN FD");
    }
}

static void canfd_unrealize(DeviceState *dev)
{
    can_bus_remove_client(&D12P_CANFD(dev)->client);
}

static int canfd_post_load(void *opaque, int version)
{
    canfd_update_irq(opaque);
    return 0;
}

static const VMStateDescription canfd_vmstate = {
    .name = TYPE_D12P_CANFD,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = canfd_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8_ARRAY(regs, D12PCanFd, 0x20),
        VMSTATE_UINT8_ARRAY(tx, D12PCanFd, CANFD_SLOT_BYTES),
        VMSTATE_UINT8_ARRAY(rx, D12PCanFd, CANFD_SLOT_BYTES),
        VMSTATE_UINT32_2DARRAY(filter, D12PCanFd, 2, 16),
        VMSTATE_BOOL(rx_valid, D12PCanFd),
        VMSTATE_END_OF_LIST()
    },
};

static const Property canfd_properties[] = {
    DEFINE_PROP_LINK("canbus", D12PCanFd, bus, TYPE_CAN_BUS, CanBusState *),
};

static void canfd_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = canfd_realize;
    dc->unrealize = canfd_unrealize;
    dc->vmsd = &canfd_vmstate;
    dc->user_creatable = false;
    device_class_set_props(dc, canfd_properties);
    RESETTABLE_CLASS(klass)->phases.hold = canfd_reset;
}

static const TypeInfo canfd_types[] = {
    {
        .name = TYPE_D12P_CANFD,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(D12PCanFd),
        .instance_init = canfd_init,
        .class_init = canfd_class_init,
    },
};

DEFINE_TYPES(canfd_types)
