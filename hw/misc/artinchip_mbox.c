#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/misc/artinchip_mbox.h"
#include "migration/vmstate.h"
#include "trace.h"

#define MBOX_DEPTH 32
#define MBOX_CTL 0x00
#define MBOX_FIFO_CSR 0x04
#define MBOX_IRQ_EN 0x08
#define MBOX_IRQ_STATUS 0x0c
#define MBOX_WMSG 0x10
#define MBOX_WCOMP 0x14
#define MBOX_RMSG 0x18
#define MBOX_RCOMP 0x1c
#define MBOX_VERSION 0xffc
#define MBOX_NO_COMPLETE BIT(1)
#define MBOX_DEBUG BIT(0)
#define MBOX_TX_RESET BIT(15)
#define MBOX_RX_RESET BIT(31)
#define MBOX_TX_REJECT_OVERFLOW BIT(14)
#define MBOX_TX_EMPTY BIT(0)
#define MBOX_TX_FULL BIT(1)
#define MBOX_TX_OVERFLOW BIT(2)
#define MBOX_RX_COMPLETE BIT(3)
#define MBOX_RX_EMPTY BIT(8)
#define MBOX_RX_FULL BIT(9)
#define MBOX_RX_UNDERFLOW BIT(10)
#define MBOX_TX_COMPLETE BIT(11)
#define MBOX_IRQ_MASK 0xf0f

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipMbox, ARTINCHIP_MBOX)

typedef struct ArtInChipMboxPort {
    MemoryRegion mmio;
    struct ArtInChipMboxPort *peer;
    qemu_irq irq;
    uint32_t ctl;
    uint32_t fifo_csr;
    uint32_t irq_en;
    uint32_t irq_status;
    uint32_t queued_completions;
    uint32_t tx[MBOX_DEPTH];
    uint8_t head;
    uint8_t count;
} ArtInChipMboxPort;

struct ArtInChipMbox {
    SysBusDevice parent_obj;
    ArtInChipMboxPort port[2];
    uint32_t replay_completions;
};

static unsigned mbox_port_index(ArtInChipMboxPort *port)
{
    ArtInChipMbox *s = ARTINCHIP_MBOX(memory_region_owner(&port->mmio));

    return port - s->port;
}

static void mbox_update_irq(ArtInChipMboxPort *port)
{
    qemu_set_irq(port->irq, (port->irq_en & port->irq_status) != 0);
}

static void mbox_fifo_reset(ArtInChipMboxPort *source)
{
    ArtInChipMboxPort *dest = source->peer;

    source->head = 0;
    source->count = 0;
    source->queued_completions = 0;
    source->irq_status |= MBOX_TX_EMPTY;
    mbox_update_irq(source);
    dest->irq_status |= MBOX_RX_EMPTY;
    mbox_update_irq(dest);
}

static void mbox_send(ArtInChipMboxPort *source, uint32_t value, bool complete)
{
    ArtInChipMboxPort *dest = source->peer;
    unsigned tx_level = extract32(source->fifo_csr, 8, 6);
    unsigned rx_level = extract32(dest->fifo_csr, 24, 6);
    unsigned slot;

    complete = complete && !(source->ctl & MBOX_NO_COMPLETE);

    if (source->count == MBOX_DEPTH) {
        source->irq_status |= MBOX_TX_OVERFLOW;
        mbox_update_irq(source);
        if (source->fifo_csr & MBOX_TX_REJECT_OVERFLOW) {
            return;
        }
        source->head = (source->head + 1) % MBOX_DEPTH;
        source->count--;
    }

    slot = (source->head + source->count) % MBOX_DEPTH;
    source->tx[slot] = value;
    source->queued_completions = deposit32(source->queued_completions, slot, 1,
                                          complete);
    source->count++;
    if (source->count == tx_level) {
        source->irq_status |= MBOX_TX_FULL;
    }
    mbox_update_irq(source);
    if (source->count == rx_level) {
        dest->irq_status |= MBOX_RX_FULL;
    }
    if (complete) {
        dest->irq_status |= MBOX_TX_COMPLETE;
    }
    mbox_update_irq(dest);
}

static uint32_t mbox_receive(ArtInChipMboxPort *dest, bool complete)
{
    ArtInChipMboxPort *source = dest->peer;
    uint32_t value;

    if (!source->count) {
        dest->irq_status |= MBOX_RX_UNDERFLOW;
        mbox_update_irq(dest);
        return 0;
    }
    value = source->tx[source->head];
    source->queued_completions &= ~BIT(source->head);
    source->head = (source->head + 1) % MBOX_DEPTH;
    source->count--;
    if (!source->count) {
        source->irq_status |= MBOX_TX_EMPTY;
        dest->irq_status |= MBOX_RX_EMPTY;
    }
    if (complete && !(dest->ctl & MBOX_NO_COMPLETE)) {
        source->irq_status |= MBOX_RX_COMPLETE;
    }
    mbox_update_irq(source);
    mbox_update_irq(dest);
    return value;
}

static uint64_t mbox_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipMboxPort *port = opaque;
    uint32_t value;

    switch (offset) {
    case MBOX_CTL:
        return port->ctl;
    case MBOX_FIFO_CSR:
        return port->fifo_csr | port->count | (port->peer->count << 16);
    case MBOX_IRQ_EN:
        return port->irq_en;
    case MBOX_IRQ_STATUS:
        trace_artinchip_mbox_irq_status(mbox_port_index(port),
                                        port->irq_status);
        return port->irq_status;
    case MBOX_RMSG:
    case MBOX_RCOMP:
        value = mbox_receive(port, offset == MBOX_RCOMP);
        trace_artinchip_mbox_receive(mbox_port_index(port),
                                     offset == MBOX_RCOMP, value,
                                     port->peer->count);
        return value;
    case MBOX_VERSION:
        return 0x101;
    default:
        qemu_log_mask(LOG_UNIMP, "artinchip-mbox: read at 0x%" HWADDR_PRIx
                      "\n", offset);
        return 0;
    }
}

static void mbox_write(void *opaque, hwaddr offset, uint64_t value, unsigned size)
{
    ArtInChipMboxPort *port = opaque;
    ArtInChipMbox *s = ARTINCHIP_MBOX(memory_region_owner(&port->mmio));

    switch (offset) {
    case MBOX_CTL:
        if (value & MBOX_DEBUG) {
            qemu_log_mask(LOG_UNIMP, "artinchip-mbox: debug loopback\n");
        }
        port->ctl = value & MBOX_NO_COMPLETE;
        break;
    case MBOX_FIFO_CSR:
        port->fifo_csr = value & 0x3f007f00;
        if (value & MBOX_TX_RESET) {
            mbox_fifo_reset(port);
        }
        if (value & MBOX_RX_RESET) {
            mbox_fifo_reset(port->peer);
        }
        break;
    case MBOX_IRQ_EN:
        port->irq_en = value & MBOX_IRQ_MASK;
        break;
    case MBOX_IRQ_STATUS:
        trace_artinchip_mbox_irq_clear(port - s->port, value, port->irq_status);
        port->irq_status &= ~value;
        if (s->replay_completions && (value & MBOX_TX_COMPLETE) &&
            port->peer->queued_completions) {
            port->irq_status |= MBOX_TX_COMPLETE;
        }
        break;
    case MBOX_WMSG:
    case MBOX_WCOMP:
        trace_artinchip_mbox_send(port - s->port, offset == MBOX_WCOMP,
                                  value, port->count);
        mbox_send(port, value, offset == MBOX_WCOMP);
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "artinchip-mbox: write at 0x%" HWADDR_PRIx
                      "\n", offset);
        break;
    }
    mbox_update_irq(port);
}

static const MemoryRegionOps mbox_ops = {
    .read = mbox_read,
    .write = mbox_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static void mbox_reset(Object *obj, ResetType type)
{
    ArtInChipMbox *s = ARTINCHIP_MBOX(obj);

    for (unsigned index = 0; index < ARRAY_SIZE(s->port); index++) {
        ArtInChipMboxPort *port = &s->port[index];

        port->ctl = 0;
        port->fifo_csr = 0x10001000;
        port->irq_en = 0;
        port->irq_status = MBOX_TX_EMPTY | MBOX_RX_EMPTY;
        port->head = 0;
        port->count = 0;
        port->queued_completions = 0;
        mbox_update_irq(port);
    }
}

static void mbox_init(Object *obj)
{
    ArtInChipMbox *s = ARTINCHIP_MBOX(obj);

    for (unsigned index = 0; index < ARRAY_SIZE(s->port); index++) {
        ArtInChipMboxPort *port = &s->port[index];

        port->peer = &s->port[index ^ 1];
        memory_region_init_io(&port->mmio, obj, &mbox_ops, port,
                              TYPE_ARTINCHIP_MBOX, 0x1000);
        sysbus_init_mmio(SYS_BUS_DEVICE(s), &port->mmio);
        sysbus_init_irq(SYS_BUS_DEVICE(s), &port->irq);
    }
}

static int mbox_post_load(void *opaque, int version)
{
    ArtInChipMbox *s = opaque;

    if (version < 2 && s->replay_completions) {
        return -EINVAL;
    }
    for (unsigned index = 0; index < ARRAY_SIZE(s->port); index++) {
        ArtInChipMboxPort *port = &s->port[index];

        if (port->head >= MBOX_DEPTH || port->count > MBOX_DEPTH) {
            return -EINVAL;
        }
        if (version < 2) {
            port->queued_completions = 0;
        }
        if ((uint64_t)ror32(port->queued_completions, port->head) >>
            port->count) {
            return -EINVAL;
        }
        mbox_update_irq(port);
    }
    return 0;
}

static const VMStateDescription vmstate_mbox_port = {
    .name = TYPE_ARTINCHIP_MBOX "/port",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(ctl, ArtInChipMboxPort),
        VMSTATE_UINT32(fifo_csr, ArtInChipMboxPort),
        VMSTATE_UINT32(irq_en, ArtInChipMboxPort),
        VMSTATE_UINT32(irq_status, ArtInChipMboxPort),
        VMSTATE_UINT32_ARRAY(tx, ArtInChipMboxPort, MBOX_DEPTH),
        VMSTATE_UINT8(head, ArtInChipMboxPort),
        VMSTATE_UINT8(count, ArtInChipMboxPort),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_mbox = {
    .name = TYPE_ARTINCHIP_MBOX,
    .version_id = 2,
    .minimum_version_id = 1,
    .post_load = mbox_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT_ARRAY(port, ArtInChipMbox, 2, 0,
                             vmstate_mbox_port, ArtInChipMboxPort),
        VMSTATE_UINT32_EQUAL_V(replay_completions, ArtInChipMbox, 2),
        VMSTATE_UINT32_V(port[0].queued_completions, ArtInChipMbox, 2),
        VMSTATE_UINT32_V(port[1].queued_completions, ArtInChipMbox, 2),
        VMSTATE_END_OF_LIST()
    },
};

static const Property mbox_properties[] = {
    DEFINE_PROP_BIT("experimental-replay-completions", ArtInChipMbox,
                    replay_completions, 0, false),
};

static void mbox_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->user_creatable = false;
    dc->vmsd = &vmstate_mbox;
    device_class_set_props(dc, mbox_properties);
    RESETTABLE_CLASS(klass)->phases.hold = mbox_reset;
}

static const TypeInfo mbox_types[] = {
    {
        .name = TYPE_ARTINCHIP_MBOX,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipMbox),
        .instance_init = mbox_init,
        .class_init = mbox_class_init,
    },
};

DEFINE_TYPES(mbox_types)
