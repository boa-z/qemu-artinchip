/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/rcu.h"
#include "qemu/timer.h"
#include "qemu/units.h"
#include "hw/core/clock.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/sysbus.h"
#include "hw/dma/artinchip_dma.h"
#include "migration/vmstate.h"
#include "system/address-spaces.h"
#include "system/dma.h"
#include "trace.h"

#define DMA_IRQ_EN       0x000
#define DMA_IRQ_STATUS   0x010
#define DMA_ACTIVE       0x030
#define DMA_CH_BASE      0x100
#define DMA_CH_STRIDE    0x040
#define DMA_CH_COUNT     8
#define DMA_CH_ENABLE    0x00
#define DMA_CH_PAUSE     0x04
#define DMA_CH_TASK      0x08
#define DMA_CH_CONFIG    0x0c
#define DMA_CH_SRC       0x10
#define DMA_CH_DST       0x14
#define DMA_CH_LEFT      0x18
#define DMA_CH_WAIT      0x1c
#define DMA_CH_RD_ACTIVE 0x20
#define DMA_CH_MODE      0x28
#define DMA_CH_FORMER    0x2c
#define DMA_CH_PACKAGES  0x30

#define DMA_IRQ_HALF     BIT(0)
#define DMA_IRQ_TASK     BIT(1)
#define DMA_IRQ_CHAIN    BIT(2)
#define DMA_IRQ_ERROR    BIT(3)
#define DMA_LINK_END     0xfffff800
#define DMA_MAX_LENGTH   MAKE_64BIT_MASK(0, 25)
#define DMA_MAX_CHUNK    (4 * KiB)
#define DMA_PORT_COUNT   64
#define DMA_QUANTUM_NS   1000
#define DMA_SRC_REQUEST  BIT(2)
#define DMA_DST_REQUEST  BIT(3)
#define DMA_SRC_FIXED    BIT(8)
#define DMA_DST_FIXED    BIT(24)
#define DMA_MODE_MASK    (DMA_SRC_REQUEST | DMA_DST_REQUEST)
#define DMA_CONFIG_MASK  0x07ff07ff

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipDMAState, ARTINCHIP_DMA)

typedef struct ArtInChipDMAChannel {
    bool enabled;
    bool paused;
    uint32_t task;
    uint32_t current;
    uint32_t former;
    uint32_t packages;
    uint32_t config;
    uint32_t mode;
    uint32_t src;
    uint32_t dst;
    uint32_t left;
    uint32_t length;
    uint32_t wait_cycles;
} ArtInChipDMAChannel;

typedef struct ArtInChipDMAPort {
    hwaddr rx_addr;
    hwaddr tx_addr;
    bool rx_request;
    bool tx_request;
    bool connected;
} ArtInChipDMAPort;

struct ArtInChipDMAState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clock;
    QEMUTimer *timer;
    qemu_irq irq;
    bool servicing;
    uint32_t irq_enable;
    uint32_t irq_status;
    ArtInChipDMAChannel channels[DMA_CH_COUNT];
    ArtInChipDMAPort ports[DMA_PORT_COUNT];
};

void artinchip_dma_set_port(DeviceState *dev, unsigned port,
                           hwaddr rx_addr, hwaddr tx_addr)
{
    ArtInChipDMAState *s = ARTINCHIP_DMA(dev);

    assert(port < DMA_PORT_COUNT && !s->ports[port].connected);
    s->ports[port].rx_addr = rx_addr;
    s->ports[port].tx_addr = tx_addr;
    s->ports[port].connected = true;
}

static void artinchip_dma_update_irq(ArtInChipDMAState *s)
{
    qemu_set_irq(s->irq, (s->irq_enable & s->irq_status) != 0);
}

static bool artinchip_dma_ram(uint32_t address, size_t size, bool write)
{
    hwaddr length = size;
    hwaddr offset;
    MemoryRegion *region;

    RCU_READ_LOCK_GUARD();
    region = address_space_translate(&address_space_memory, address, &offset,
                                     &length, write, MEMTXATTRS_UNSPECIFIED);
    return length >= size && memory_region_is_ram(region) &&
           !memory_region_is_ram_device(region) &&
           !memory_region_is_rom(region);
}

static bool artinchip_dma_endpoint(ArtInChipDMAState *s, unsigned port,
                                  uint32_t addr, unsigned width, bool fixed,
                                  bool request, bool write, uint32_t length)
{
    ArtInChipDMAPort *peripheral = &s->ports[port];

    if (port <= 1) {
        return !request && addr <= UINT32_MAX - ((fixed ? width : length) - 1);
    }
    return fixed && request && peripheral->connected && addr && width <= 4 &&
           addr == (write ? peripheral->tx_addr : peripheral->rx_addr);
}

static bool artinchip_dma_valid(ArtInChipDMAState *s, ArtInChipDMAChannel *ch)
{
    unsigned src_width = 1 << extract32(ch->config, 9, 2);
    unsigned dst_width = 1 << extract32(ch->config, 25, 2);
    bool src_request = ch->mode & DMA_SRC_REQUEST;
    bool dst_request = ch->mode & DMA_DST_REQUEST;
    bool src_fixed = ch->config & DMA_SRC_FIXED;
    bool dst_fixed = ch->config & DMA_DST_FIXED;
    unsigned beat = src_request ? src_width : dst_width;
    uint32_t progress = ch->length - ch->left;
    uint32_t src_offset = src_fixed ? 0 : progress;
    uint32_t dst_offset = dst_fixed ? 0 : progress;

    if (!ch->mode) {
        beat = MAX(src_width, dst_width);
    }
    return ch->left && !(ch->left % beat) && !(progress % beat) &&
           !(ch->mode && ((src_fixed && !src_request) ||
                          (dst_fixed && !dst_request))) &&
           ch->src >= src_offset && ch->dst >= dst_offset &&
           !((ch->src - src_offset) % src_width) &&
           !((ch->dst - dst_offset) % dst_width) && ch->mode != DMA_MODE_MASK &&
           artinchip_dma_endpoint(s, extract32(ch->config, 0, 6), ch->src,
                                 src_width, src_fixed,
                                 src_request, false, ch->left) &&
           artinchip_dma_endpoint(s, extract32(ch->config, 16, 6), ch->dst,
                                 dst_width, dst_fixed,
                                 dst_request, true, ch->left);
}

static bool artinchip_dma_load(ArtInChipDMAChannel *ch)
{
    uint32_t descriptor[6];

    if ((ch->task & 3) || ch->task > UINT32_MAX - (sizeof(descriptor) - 1) ||
        !artinchip_dma_ram(ch->task, sizeof(descriptor), false) ||
        dma_memory_read(&address_space_memory, ch->task, descriptor,
                        sizeof(descriptor),
                        MEMTXATTRS_UNSPECIFIED) != MEMTX_OK) {
        return false;
    }

    ch->current = ch->task;
    ch->config = le32_to_cpu(descriptor[0]) & DMA_CONFIG_MASK;
    ch->src = le32_to_cpu(descriptor[1]);
    ch->dst = le32_to_cpu(descriptor[2]);
    ch->length = le32_to_cpu(descriptor[3]) & DMA_MAX_LENGTH;
    ch->left = ch->length;
    ch->wait_cycles = le32_to_cpu(descriptor[4]) & 0xff;
    ch->task = le32_to_cpu(descriptor[5]);

    return true;
}

static bool artinchip_dma_port_ready(ArtInChipDMAState *s,
                                    ArtInChipDMAChannel *ch)
{
    return (!(ch->mode & DMA_SRC_REQUEST) ||
            s->ports[extract32(ch->config, 0, 6)].rx_request) &&
           (!(ch->mode & DMA_DST_REQUEST) ||
            s->ports[extract32(ch->config, 16, 6)].tx_request);
}

static bool artinchip_dma_copy(ArtInChipDMAChannel *ch, unsigned count)
{
    bool source_ram = !(ch->mode & DMA_SRC_REQUEST);
    bool dest_ram = !(ch->mode & DMA_DST_REQUEST);
    bool source_fixed = ch->config & DMA_SRC_FIXED;
    bool dest_fixed = ch->config & DMA_DST_FIXED;
    unsigned read_size = source_ram && source_fixed ?
                         1 << extract32(ch->config, 9, 2) : count;
    unsigned write_size = dest_ram && dest_fixed ?
                          1 << extract32(ch->config, 25, 2) : count;
    uint8_t buffer[DMA_MAX_CHUNK];

    if ((source_ram && !artinchip_dma_ram(ch->src, read_size, false)) ||
        (dest_ram && !artinchip_dma_ram(ch->dst, write_size, true)) ||
        dma_memory_read(&address_space_memory, ch->src, buffer, read_size,
                        MEMTXATTRS_UNSPECIFIED) != MEMTX_OK) {
        return false;
    }
    for (unsigned offset = read_size; offset < count; offset += read_size) {
        memcpy(buffer + offset, buffer, read_size);
    }
    if (dma_memory_write(&address_space_memory, ch->dst,
                         buffer + count - write_size, write_size,
                         MEMTXATTRS_UNSPECIFIED) != MEMTX_OK) {
        return false;
    }

    if (!source_fixed) {
        ch->src += count;
    }
    if (!dest_fixed) {
        ch->dst += count;
    }
    ch->left -= count;
    return true;
}

static unsigned artinchip_dma_step(ArtInChipDMAState *s,
                                  ArtInChipDMAChannel *ch)
{
    unsigned count, budget, event = 0;
    bool first_half;

    if ((!ch->left && !artinchip_dma_load(ch)) || !artinchip_dma_valid(s, ch)) {
        ch->enabled = false;
        return DMA_IRQ_ERROR;
    }

    first_half = ch->left > ch->length / 2;
    if (ch->mode) {
        unsigned shift = ch->mode & DMA_SRC_REQUEST ? 9 : 25;

        count = 1 << extract32(ch->config, shift, 2);
    } else {
        count = MIN(ch->left, DMA_MAX_CHUNK);
    }
    budget = ch->mode ? DMA_MAX_CHUNK / count : 1;
    while (ch->left && budget-- && artinchip_dma_port_ready(s, ch)) {
        if (!artinchip_dma_copy(ch, count)) {
            ch->enabled = false;
            return DMA_IRQ_ERROR;
        }
    }
    if (first_half && ch->left <= ch->length / 2) {
        event |= DMA_IRQ_HALF;
    }
    if (!ch->left) {
        ch->former = ch->current;
        ch->packages++;
        event |= DMA_IRQ_TASK;
        if (ch->task == DMA_LINK_END) {
            ch->enabled = false;
            event |= DMA_IRQ_CHAIN;
        }
    }
    return event;
}

static bool artinchip_dma_runnable(ArtInChipDMAState *s,
                                  ArtInChipDMAChannel *ch)
{
    return ch->enabled && !ch->paused &&
           (!ch->left || artinchip_dma_port_ready(s, ch));
}

static void artinchip_dma_schedule(ArtInChipDMAState *s)
{
    if (clock_is_enabled(s->clock)) {
        for (unsigned index = 0; index < DMA_CH_COUNT; index++) {
            ArtInChipDMAChannel *ch = &s->channels[index];

            if (artinchip_dma_runnable(s, ch)) {
                if (!timer_pending(s->timer)) {
                    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

                    timer_mod_ns(s->timer, now + DMA_QUANTUM_NS);
                }
                return;
            }
        }
    }
    timer_del(s->timer);
}

static void artinchip_dma_tick(void *opaque)
{
    ArtInChipDMAState *s = opaque;

    s->servicing = true;
    for (unsigned index = 0; index < DMA_CH_COUNT; index++) {
        ArtInChipDMAChannel *ch = &s->channels[index];

        if (artinchip_dma_runnable(s, ch)) {
            uint32_t descriptor = ch->left ? ch->current : ch->task;
            unsigned event = artinchip_dma_step(s, ch);

            s->irq_status |= (uint32_t)event << (index * 4);
            if (event & DMA_IRQ_TASK) {
                trace_artinchip_dma_task_done(index, descriptor, ch->config,
                                              ch->length, ch->mode);
            }
            if (event & DMA_IRQ_ERROR) {
                trace_artinchip_dma_task_error(index, descriptor, event);
            }
        }
    }
    s->servicing = false;
    artinchip_dma_update_irq(s);
    artinchip_dma_schedule(s);
}

static uint64_t artinchip_dma_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipDMAState *s = opaque;
    unsigned active = 0;

    if (!clock_is_enabled(s->clock)) {
        return 0;
    }
    switch (offset) {
    case DMA_IRQ_EN:
        return s->irq_enable;
    case DMA_IRQ_STATUS:
        return s->irq_status;
    case DMA_ACTIVE:
        for (unsigned index = 0; index < DMA_CH_COUNT; index++) {
            active |= s->channels[index].enabled << index;
        }
        return active;
    case DMA_CH_BASE ... DMA_CH_BASE + DMA_CH_COUNT * DMA_CH_STRIDE - 1: {
        unsigned relative = offset - DMA_CH_BASE;
        ArtInChipDMAChannel *ch = &s->channels[relative / DMA_CH_STRIDE];

        switch (relative % DMA_CH_STRIDE) {
        case DMA_CH_ENABLE:    return ch->enabled;
        case DMA_CH_PAUSE:     return ch->paused;
        case DMA_CH_TASK:      return ch->task;
        case DMA_CH_CONFIG:    return ch->config;
        case DMA_CH_SRC:       return ch->src;
        case DMA_CH_DST:       return ch->dst;
        case DMA_CH_LEFT:      return ch->left;
        case DMA_CH_WAIT:      return ch->wait_cycles;
        case DMA_CH_RD_ACTIVE: return 0;
        case DMA_CH_MODE:      return ch->mode;
        case DMA_CH_FORMER:    return ch->former;
        case DMA_CH_PACKAGES:  return ch->packages;
        }
        break;
    }
    }
    qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                  __func__, offset);
    return 0;
}

static void artinchip_dma_write(void *opaque, hwaddr offset, uint64_t value,
                                 unsigned size)
{
    ArtInChipDMAState *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    switch (offset) {
    case DMA_IRQ_EN:
        s->irq_enable = value;
        artinchip_dma_update_irq(s);
        return;
    case DMA_IRQ_STATUS:
        s->irq_status &= ~value;
        artinchip_dma_update_irq(s);
        return;
    case DMA_CH_BASE ... DMA_CH_BASE + DMA_CH_COUNT * DMA_CH_STRIDE - 1: {
        unsigned relative = offset - DMA_CH_BASE;
        ArtInChipDMAChannel *ch = &s->channels[relative / DMA_CH_STRIDE];

        switch (relative % DMA_CH_STRIDE) {
        case DMA_CH_ENABLE:
            if (!ch->enabled && (value & 1)) {
                ch->left = 0;
            }
            ch->enabled = value & 1;
            artinchip_dma_schedule(s);
            return;
        case DMA_CH_PAUSE:
            ch->paused = value & 1;
            artinchip_dma_schedule(s);
            return;
        case DMA_CH_TASK:
            ch->task = value;
            return;
        case DMA_CH_MODE:
            if (!ch->enabled) {
                ch->mode = value & DMA_MODE_MASK;
            }
            return;
        }
        break;
    }
    }
    qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                  __func__, offset);
}

static const MemoryRegionOps artinchip_dma_ops = {
    .read = artinchip_dma_read,
    .write = artinchip_dma_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void artinchip_dma_clock_update(void *opaque, ClockEvent event)
{
    artinchip_dma_schedule(opaque);
}

static void artinchip_dma_request_schedule(ArtInChipDMAState *s, bool level)
{
    if (s->servicing) {
        return;
    }
    artinchip_dma_schedule(s);
    if (level && timer_pending(s->timer)) {
        int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

        if (timer_expired(s->timer, now)) {
            trace_artinchip_dma_request_overdue(timer_expire_time_ns(s->timer),
                                                now);
            qemu_clock_notify(QEMU_CLOCK_VIRTUAL);
        }
    }
}

static void artinchip_dma_rx_request(void *opaque, int index, int level)
{
    ArtInChipDMAState *s = opaque;

    s->ports[index].rx_request = level;
    artinchip_dma_request_schedule(s, level);
}

static void artinchip_dma_tx_request(void *opaque, int index, int level)
{
    ArtInChipDMAState *s = opaque;

    s->ports[index].tx_request = level;
    artinchip_dma_request_schedule(s, level);
}

static void artinchip_dma_reset_in(void *opaque, int index, int level)
{
    if (level) {
        device_cold_reset(DEVICE(opaque));
    }
}

static void artinchip_dma_reset(Object *obj, ResetType type)
{
    ArtInChipDMAState *s = ARTINCHIP_DMA(obj);

    timer_del(s->timer);
    memset(s->channels, 0, sizeof(s->channels));
    s->irq_enable = 0;
    s->irq_status = 0;
    artinchip_dma_update_irq(s);
}

static void artinchip_dma_init(Object *obj)
{
    ArtInChipDMAState *s = ARTINCHIP_DMA(obj);

    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, artinchip_dma_tick, s);
    s->clock = qdev_init_clock_in(DEVICE(s), "clock",
                                 artinchip_dma_clock_update, s, ClockUpdate);
    qdev_init_gpio_in_named(DEVICE(s), artinchip_dma_reset_in, "reset", 1);
    qdev_init_gpio_in_named(DEVICE(s), artinchip_dma_rx_request, "rx-request",
                            DMA_PORT_COUNT);
    qdev_init_gpio_in_named(DEVICE(s), artinchip_dma_tx_request, "tx-request",
                            DMA_PORT_COUNT);
    memory_region_init_io(&s->mmio, obj, &artinchip_dma_ops, s,
                          TYPE_ARTINCHIP_DMA, 0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
}

static void artinchip_dma_finalize(Object *obj)
{
    ArtInChipDMAState *s = ARTINCHIP_DMA(obj);

    timer_free(s->timer);
}

static int artinchip_dma_post_load(void *opaque, int version_id)
{
    ArtInChipDMAState *s = opaque;

    for (unsigned index = 0; index < DMA_CH_COUNT; index++) {
        ArtInChipDMAChannel *ch = &s->channels[index];

        if (ch->left > ch->length || ch->length > DMA_MAX_LENGTH ||
            (ch->mode & ~DMA_MODE_MASK) ||
            (ch->enabled && ch->left && !artinchip_dma_valid(s, ch))) {
            return -EINVAL;
        }
    }
    artinchip_dma_update_irq(s);
    artinchip_dma_schedule(s);
    return 0;
}

static const VMStateDescription vmstate_artinchip_dma_channel = {
    .name = "artinchip-dma/channel",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(enabled, ArtInChipDMAChannel),
        VMSTATE_BOOL(paused, ArtInChipDMAChannel),
        VMSTATE_UINT32(task, ArtInChipDMAChannel),
        VMSTATE_UINT32(current, ArtInChipDMAChannel),
        VMSTATE_UINT32(former, ArtInChipDMAChannel),
        VMSTATE_UINT32(packages, ArtInChipDMAChannel),
        VMSTATE_UINT32(config, ArtInChipDMAChannel),
        VMSTATE_UINT32(mode, ArtInChipDMAChannel),
        VMSTATE_UINT32(src, ArtInChipDMAChannel),
        VMSTATE_UINT32(dst, ArtInChipDMAChannel),
        VMSTATE_UINT32(left, ArtInChipDMAChannel),
        VMSTATE_UINT32(length, ArtInChipDMAChannel),
        VMSTATE_UINT32(wait_cycles, ArtInChipDMAChannel),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_artinchip_dma = {
    .name = TYPE_ARTINCHIP_DMA,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = artinchip_dma_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(irq_enable, ArtInChipDMAState),
        VMSTATE_UINT32(irq_status, ArtInChipDMAState),
        VMSTATE_CLOCK(clock, ArtInChipDMAState),
        VMSTATE_TIMER_PTR(timer, ArtInChipDMAState),
        VMSTATE_STRUCT_ARRAY(channels, ArtInChipDMAState, DMA_CH_COUNT, 1,
                             vmstate_artinchip_dma_channel,
                             ArtInChipDMAChannel),
        VMSTATE_END_OF_LIST()
    },
};

static void artinchip_dma_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->vmsd = &vmstate_artinchip_dma;
    dc->user_creatable = false;
    rc->phases.hold = artinchip_dma_reset;
}

static const TypeInfo artinchip_dma_types[] = {
    {
        .name = TYPE_ARTINCHIP_DMA,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipDMAState),
        .instance_init = artinchip_dma_init,
        .instance_finalize = artinchip_dma_finalize,
        .class_init = artinchip_dma_class_init,
    },
};

DEFINE_TYPES(artinchip_dma_types)
