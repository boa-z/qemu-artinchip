/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "qemu/log.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/net/artinchip_can.h"
#include "migration/vmstate.h"
#include "net/can_emu.h"

#define CAN_MODE         0x000
#define CAN_COMMAND      0x004
#define CAN_STATUS       0x008
#define CAN_IRQ          0x00c
#define CAN_IRQ_ENABLE   0x010
#define CAN_TIMING0      0x018
#define CAN_TIMING1      0x01c
#define CAN_ARB_LOST     0x02c
#define CAN_ERROR_CODE   0x030
#define CAN_WARNING      0x034
#define CAN_RX_ERRORS    0x038
#define CAN_TX_ERRORS    0x03c
#define CAN_BUFFER       0x040
#define CAN_RX_COUNT     0x074
#define CAN_RX_START     0x078
#define CAN_RESET        BIT(0)
#define CAN_LISTEN       BIT(1)
#define CAN_SELF_TEST    BIT(2)
#define CAN_SINGLE       BIT(3)
#define CAN_SLEEP        BIT(4)
#define CAN_TX           BIT(0)
#define CAN_RX_RELEASE   BIT(2)
#define CAN_OVR_CLEAR    BIT(3)
#define CAN_SELF_RX      BIT(4)
#define CAN_RX_READY     BIT(0)
#define CAN_OVERRUN      BIT(1)
#define CAN_TX_READY     BIT(2)
#define CAN_TX_COMPLETE  BIT(3)
#define CAN_RX_IRQ       BIT(0)
#define CAN_TX_IRQ       BIT(1)
#define CAN_OVR_IRQ      BIT(3)
#define CAN_ERR_IRQ      BIT(7)
#define CAN_ACK_ERROR    0xd9
#define CAN_FIFO_SIZE    64
#define CAN_FRAME_SIZE   13

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipCANState, ARTINCHIP_CAN)

struct ArtInChipCANState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clock;
    qemu_irq irq;
    bool irq_level;
    CanBusState *bus;
    CanBusClientState client;
    uint8_t mode;
    uint8_t status;
    uint8_t pending;
    uint8_t enabled;
    uint8_t timing[2];
    uint8_t error_code;
    uint8_t warning;
    uint8_t rx_errors;
    uint8_t tx_errors;
    uint8_t filter[8];
    uint8_t tx[CAN_FRAME_SIZE];
    uint8_t fifo[CAN_FIFO_SIZE];
    uint8_t head;
    uint8_t used;
    uint8_t count;
};

static void artinchip_can_update_irq(ArtInChipCANState *s)
{
    bool level = clock_is_enabled(s->clock) && (s->pending & s->enabled);

    if (level != s->irq_level) {
        s->irq_level = level;
        qemu_set_irq(s->irq, level);
    }
}

static bool artinchip_can_filter(ArtInChipCANState *s,
                                 const qemu_can_frame *frame)
{
    uint32_t code = ldl_be_p(s->filter);
    uint32_t mask = ~ldl_be_p(s->filter + 4);
    bool ext = frame->can_id & QEMU_CAN_EFF_FLAG;
    bool remote = frame->can_id & QEMU_CAN_RTR_FLAG;
    uint32_t key;

    if (ext) {
        key = ((frame->can_id & QEMU_CAN_EFF_MASK) << 3) | (remote << 2);
    } else {
        key = ((frame->can_id & QEMU_CAN_SFF_MASK) << 21) | (remote << 20);
    }
    if (s->mode & CAN_SINGLE) {
        if (ext) {
            mask &= 0xfffffffc;
        } else {
            mask &= 0xfff0ffff;
            if (!remote && frame->can_dlc) {
                key |= (uint32_t)frame->data[0] << 8;
            } else {
                mask &= 0xffff00ff;
            }
            if (!remote && frame->can_dlc > 1) {
                key |= frame->data[1];
            } else {
                mask &= 0xffffff00;
            }
        }
        return !((key ^ code) & mask);
    }

    if (!ext) {
        uint32_t first_mask = mask & 0xfff00000;

        if (!remote && frame->can_dlc) {
            key |= (uint32_t)(frame->data[0] & 0xf0) << 12;
            key |= frame->data[0] & 0xf;
            first_mask |= mask & 0x000f000f;
        }
        return !((key ^ code) & first_mask) ||
               !(((key >> 16) ^ code) & mask & 0xfff0);
    }
    return !(((key ^ code) & mask) >> 16) ||
           !(((key >> 16) ^ code) & mask & 0xffff);
}

static void artinchip_can_receive_frame(ArtInChipCANState *s,
                                        const qemu_can_frame *frame)
{
    bool ext = frame->can_id & QEMU_CAN_EFF_FLAG;
    bool remote = frame->can_id & QEMU_CAN_RTR_FLAG;
    unsigned header = ext ? 5 : 3;
    unsigned data = remote ? 0 : frame->can_dlc;
    uint8_t bytes[CAN_FRAME_SIZE];

    if (!artinchip_can_filter(s, frame)) {
        return;
    }
    if (s->used + header + data > CAN_FIFO_SIZE) {
        s->status |= CAN_OVERRUN;
        s->pending |= CAN_OVR_IRQ;
        artinchip_can_update_irq(s);
        return;
    }
    bytes[0] = (ext << 7) | (remote << 6) | frame->can_dlc;
    if (ext) {
        stl_be_p(bytes + 1, (frame->can_id & QEMU_CAN_EFF_MASK) << 3);
    } else {
        stw_be_p(bytes + 1, (frame->can_id & QEMU_CAN_SFF_MASK) << 5);
    }
    memcpy(bytes + header, frame->data, data);
    for (unsigned index = 0; index < header + data; index++) {
        s->fifo[(s->head + s->used++) % CAN_FIFO_SIZE] = bytes[index];
    }
    s->count++;
    s->status |= CAN_RX_READY;
    s->pending |= CAN_RX_IRQ;
    artinchip_can_update_irq(s);
}

static bool artinchip_can_bus_ready(CanBusClientState *client)
{
    ArtInChipCANState *s = container_of(client, ArtInChipCANState, client);

    return clock_is_enabled(s->clock) &&
           !(s->mode & (CAN_RESET | CAN_SLEEP | CAN_SELF_TEST));
}

static ssize_t artinchip_can_bus_receive(CanBusClientState *client,
                                         const qemu_can_frame *frames,
                                         size_t count)
{
    ArtInChipCANState *s = container_of(client, ArtInChipCANState, client);
    bool received = false;

    for (size_t index = 0; index < count; index++) {
        const qemu_can_frame *frame = &frames[index];

        if (!(frame->flags & QEMU_CAN_FRMF_TYPE_FD) &&
            !(frame->can_id & QEMU_CAN_ERR_FLAG) && frame->can_dlc <= 8) {
            artinchip_can_receive_frame(s, frame);
            received = true;
        }
    }
    return received && !(s->mode & CAN_LISTEN);
}

static CanBusClientInfo artinchip_can_bus_info = {
    .can_receive = artinchip_can_bus_ready,
    .receive = artinchip_can_bus_receive,
};

static void artinchip_can_transmit(ArtInChipCANState *s, uint8_t command)
{
    bool ext = s->tx[0] & BIT(7);
    bool remote = s->tx[0] & BIT(6);
    qemu_can_frame frame = { .can_dlc = MIN(s->tx[0] & 0xf, 8) };
    bool ack;

    frame.can_id = ext ? (ldl_be_p(s->tx + 1) >> 3) | QEMU_CAN_EFF_FLAG :
                   lduw_be_p(s->tx + 1) >> 5;
    if (remote) {
        frame.can_id |= QEMU_CAN_RTR_FLAG;
    } else {
        memcpy(frame.data, s->tx + (ext ? 5 : 3), frame.can_dlc);
    }

    if (s->mode & CAN_SELF_TEST) {
        ack = true;
        if (command & CAN_SELF_RX) {
            artinchip_can_receive_frame(s, &frame);
        }
    } else {
        ack = can_bus_client_send(&s->client, &frame, 1) > 0;
    }
    if (ack) {
        s->status |= CAN_TX_COMPLETE;
        s->pending |= CAN_TX_IRQ;
        s->tx_errors -= !!s->tx_errors;
    } else {
        s->status &= ~CAN_TX_COMPLETE;
        s->error_code = CAN_ACK_ERROR;
        s->tx_errors = MIN(s->tx_errors + 8, 255);
        s->pending |= CAN_ERR_IRQ;
    }
}

static unsigned artinchip_can_frame_bytes(uint8_t control)
{
    unsigned len = (control & BIT(7)) ? 5 : 3;

    return len + ((control & BIT(6)) ? 0 : control & 0xf);
}

static void artinchip_can_command(ArtInChipCANState *s, uint8_t command)
{
    if (s->mode & (CAN_RESET | CAN_SLEEP)) {
        return;
    }
    if ((command & (CAN_TX | CAN_SELF_RX)) && !(s->mode & CAN_LISTEN)) {
        artinchip_can_transmit(s, command);
    }
    if ((command & CAN_RX_RELEASE) && s->count) {
        unsigned len = artinchip_can_frame_bytes(s->fifo[s->head]);

        s->head = (s->head + len) % CAN_FIFO_SIZE;
        s->used -= len;
        if (!--s->count) {
            s->status &= ~CAN_RX_READY;
        }
    }
    if (command & CAN_OVR_CLEAR) {
        s->status &= ~CAN_OVERRUN;
    }
    artinchip_can_update_irq(s);
}

static uint64_t artinchip_can_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipCANState *s = opaque;
    unsigned index;

    if (!clock_is_enabled(s->clock)) {
        return 0;
    }
    switch (offset) {
    case CAN_MODE:
        return s->mode;
    case CAN_COMMAND:
    case CAN_ARB_LOST:
        return 0;
    case CAN_STATUS:
        return s->status;
    case CAN_IRQ:
        return s->pending;
    case CAN_IRQ_ENABLE:
        return s->enabled;
    case CAN_TIMING0 ... CAN_TIMING1:
        return s->timing[(offset - CAN_TIMING0) / 4];
    case CAN_ERROR_CODE:
        return s->error_code;
    case CAN_WARNING:
        return s->warning;
    case CAN_RX_ERRORS:
        return s->rx_errors;
    case CAN_TX_ERRORS:
        return s->tx_errors;
    case CAN_RX_COUNT:
        return s->count;
    case CAN_RX_START:
        return s->head;
    case CAN_BUFFER ... CAN_BUFFER + (CAN_FRAME_SIZE - 1) * 4:
        index = (offset - CAN_BUFFER) / 4;
        if (s->mode & CAN_RESET) {
            return index < sizeof(s->filter) ? s->filter[index] : 0;
        }
        if (s->count && index < artinchip_can_frame_bytes(s->fifo[s->head])) {
            return s->fifo[(s->head + index) % CAN_FIFO_SIZE];
        }
        return 0;
    default:
        qemu_log_mask(LOG_UNIMP, "artinchip-can: read 0x%" HWADDR_PRIx "\n",
                      offset);
        return 0;
    }
}

static void artinchip_can_write(void *opaque, hwaddr offset, uint64_t value,
                                unsigned size)
{
    ArtInChipCANState *s = opaque;
    bool reset = s->mode & CAN_RESET;
    unsigned index;

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    switch (offset) {
    case CAN_MODE:
        if (!reset && (value & CAN_RESET)) {
            s->head = s->used = s->count = 0;
            s->status = CAN_TX_READY | CAN_TX_COMPLETE;
            s->pending = 0;
        }
        s->mode = value & 0x1f;
        break;
    case CAN_COMMAND:
        artinchip_can_command(s, value);
        return;
    case CAN_IRQ:
        s->pending &= ~value;
        if (s->count) {
            s->pending |= CAN_RX_IRQ;
        }
        break;
    case CAN_IRQ_ENABLE:
        s->enabled = value;
        break;
    case CAN_TIMING0 ... CAN_TIMING1:
        if (reset) {
            s->timing[(offset - CAN_TIMING0) / 4] = value;
        }
        break;
    case CAN_WARNING:
        if (reset) {
            s->warning = value;
        }
        break;
    case CAN_RX_ERRORS:
        if (reset) {
            s->rx_errors = value;
        }
        break;
    case CAN_TX_ERRORS:
        if (reset) {
            s->tx_errors = value;
        }
        break;
    case CAN_BUFFER ... CAN_BUFFER + (CAN_FRAME_SIZE - 1) * 4:
        index = (offset - CAN_BUFFER) / 4;
        if (!reset) {
            s->tx[index] = value;
        } else if (index < sizeof(s->filter)) {
            s->filter[index] = value;
        }
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "artinchip-can: write 0x%" HWADDR_PRIx "\n",
                      offset);
        return;
    }
    artinchip_can_update_irq(s);
}

static bool artinchip_can_accepts(void *opaque, hwaddr offset, unsigned size,
                                  bool is_write, MemTxAttrs attrs)
{
    /* Registers are word-spaced, but the SDK reads some as bytes. */
    return (offset & 3) == 0 && (size == 4 || (size == 1 && !is_write));
}

static const MemoryRegionOps artinchip_can_ops = {
    .read = artinchip_can_read,
    .write = artinchip_can_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .valid.accepts = artinchip_can_accepts,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void artinchip_can_reset(Object *obj, ResetType type)
{
    ArtInChipCANState *s = ARTINCHIP_CAN(obj);

    s->mode = CAN_RESET;
    s->status = CAN_TX_READY | CAN_TX_COMPLETE;
    s->pending = s->enabled = 0;
    s->timing[0] = s->timing[1] = 0;
    s->warning = 96;
    s->error_code = s->rx_errors = s->tx_errors = 0;
    memset(s->filter, 0, sizeof(s->filter));
    memset(s->tx, 0, sizeof(s->tx));
    memset(s->fifo, 0, sizeof(s->fifo));
    s->head = s->used = s->count = 0;
    artinchip_can_update_irq(s);
}

static void artinchip_can_reset_in(void *opaque, int index, int level)
{
    if (level) {
        device_cold_reset(opaque);
    }
}

static void artinchip_can_clock_update(void *opaque, ClockEvent event)
{
    artinchip_can_update_irq(opaque);
}

static void artinchip_can_init(Object *obj)
{
    ArtInChipCANState *s = ARTINCHIP_CAN(obj);

    s->clock = qdev_init_clock_in(DEVICE(s), "clock",
                                  artinchip_can_clock_update, s, ClockUpdate);
    qdev_init_gpio_in_named(DEVICE(s), artinchip_can_reset_in, "reset", 1);
    memory_region_init_io(&s->mmio, obj, &artinchip_can_ops, s,
                          TYPE_ARTINCHIP_CAN, 0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
}

static void artinchip_can_realize(DeviceState *dev, Error **errp)
{
    ArtInChipCANState *s = ARTINCHIP_CAN(dev);

    s->client.info = &artinchip_can_bus_info;
    if (s->bus && can_bus_insert_client(s->bus, &s->client) < 0) {
        error_setg(errp, "cannot attach ArtInChip CAN controller to bus");
    }
}

static void artinchip_can_unrealize(DeviceState *dev)
{
    ArtInChipCANState *s = ARTINCHIP_CAN(dev);

    can_bus_remove_client(&s->client);
}

static int artinchip_can_post_load(void *opaque, int version_id)
{
    ArtInChipCANState *s = opaque;
    unsigned used = 0;

    if (s->head >= CAN_FIFO_SIZE || s->used > CAN_FIFO_SIZE ||
        s->count > s->used / 3) {
        return -EINVAL;
    }
    for (unsigned index = 0; index < s->count; index++) {
        uint8_t control = s->fifo[(s->head + used) % CAN_FIFO_SIZE];

        if ((control & 0xf) > 8) {
            return -EINVAL;
        }
        used += artinchip_can_frame_bytes(control);
    }
    if (used != s->used) {
        return -EINVAL;
    }
    artinchip_can_update_irq(s);
    return 0;
}

static const VMStateDescription vmstate_artinchip_can = {
    .name = TYPE_ARTINCHIP_CAN,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = artinchip_can_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(mode, ArtInChipCANState),
        VMSTATE_UINT8(status, ArtInChipCANState),
        VMSTATE_UINT8(pending, ArtInChipCANState),
        VMSTATE_UINT8(enabled, ArtInChipCANState),
        VMSTATE_UINT8_ARRAY(timing, ArtInChipCANState, 2),
        VMSTATE_UINT8(error_code, ArtInChipCANState),
        VMSTATE_UINT8(warning, ArtInChipCANState),
        VMSTATE_UINT8(rx_errors, ArtInChipCANState),
        VMSTATE_UINT8(tx_errors, ArtInChipCANState),
        VMSTATE_UINT8_ARRAY(filter, ArtInChipCANState, 8),
        VMSTATE_UINT8_ARRAY(tx, ArtInChipCANState, CAN_FRAME_SIZE),
        VMSTATE_UINT8_ARRAY(fifo, ArtInChipCANState, CAN_FIFO_SIZE),
        VMSTATE_UINT8(head, ArtInChipCANState),
        VMSTATE_UINT8(used, ArtInChipCANState),
        VMSTATE_UINT8(count, ArtInChipCANState),
        VMSTATE_CLOCK(clock, ArtInChipCANState),
        VMSTATE_END_OF_LIST()
    },
};

static const Property artinchip_can_properties[] = {
    DEFINE_PROP_LINK("canbus", ArtInChipCANState, bus, TYPE_CAN_BUS,
                     CanBusState *),
};

static void artinchip_can_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = artinchip_can_realize;
    dc->unrealize = artinchip_can_unrealize;
    dc->vmsd = &vmstate_artinchip_can;
    dc->user_creatable = false;
    RESETTABLE_CLASS(klass)->phases.hold = artinchip_can_reset;
    device_class_set_props(dc, artinchip_can_properties);
}

static const TypeInfo artinchip_can_info = {
    .name = TYPE_ARTINCHIP_CAN,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ArtInChipCANState),
    .instance_init = artinchip_can_init,
    .class_init = artinchip_can_class_init,
};

static void artinchip_can_register_types(void)
{
    type_register_static(&artinchip_can_info);
}

type_init(artinchip_can_register_types)
