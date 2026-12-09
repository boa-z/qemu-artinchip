/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/log.h"
#include "qemu/rcu.h"
#include "qemu/timer.h"
#include "qemu/units.h"
#include "hw/core/clock.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/dma/artinchip_dma.h"
#include "migration/vmstate.h"
#include "system/address-spaces.h"
#include "system/dma.h"
#include "trace.h"

#define DMA_IRQ_EN       0x000
#define DMA_IRQ_STATUS   0x010
#define DMA_V12_MEM_CFG  0x020
#define DMA_V12_CH_COUNT 4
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
#define DMA_CH_FILL_VALUE 0x34
#define DMA_CH_FILL      BIT(4)

#define DMA_IRQ_HALF     BIT(0)
#define DMA_IRQ_TASK     BIT(1)
#define DMA_IRQ_CHAIN    BIT(2)
#define DMA_IRQ_ERROR    BIT(3)
#define DMA_LINK_END     0xfffff800
#define DMA_MAX_LENGTH   MAKE_64BIT_MASK(0, 25)
#define DMA_MAX_CHUNK    (4 * KiB)
#define DMA_PORT_BITS    6
#define DMA_V32_PORT_BITS 7
#define DMA_PORT_COUNT   (1 << DMA_V32_PORT_BITS)
#define DMA_QUANTUM_NS   1000
#define DMA_SRC_REQUEST  BIT(2)
#define DMA_DST_REQUEST  BIT(3)
#define DMA_SRC_FIXED    BIT(8)
#define DMA_DST_FIXED    BIT(24)
#define DMA_MODE_MASK    (DMA_SRC_REQUEST | DMA_DST_REQUEST)
#define DMA_CONFIG_MASK  0x07ff07ff
#define DMA_V30_CH_STRIDE 0x80
#define DMA_V30_LINK_ID  0xa1c86688
#define DMA_V30_LINK_END 0xfffffffc
#define DMA_V30_ADDR_ERR BIT(4)
#define DMA_V3_RD_AHB_ERR BIT(5)
#define DMA_V3_WR_AHB_ERR BIT(6)
#define DMA_V3_WR_AXI_ERR BIT(7)
#define DMA_V3_ERRORS    (DMA_IRQ_ERROR | DMA_V30_ADDR_ERR | \
                          DMA_V3_RD_AHB_ERR | DMA_V3_WR_AHB_ERR | \
                          DMA_V3_WR_AXI_ERR)
#define DMA_V30_MEMORY   2
#define DMA_V30_FILL     3
#define DMA_V30_CH_FILL_VALUE 0x18
#define DMA_V32_CH_COUNT 12
#define DMA_V32_CH_END \
    (DMA_CH_BASE + DMA_V32_CH_COUNT * DMA_V30_CH_STRIDE - 1)
#define DMA_IRQ_GROUP_SIZE 4

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipDMAState, ARTINCHIP_DMA)

typedef struct ArtInChipDMAChannel {
    bool enabled;
    bool paused;
    bool fill;
    uint32_t fill_value;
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
    bool v12;
    bool v30;
    bool axi_enabled;
    uint8_t v32_channels;
    uint32_t irq_enable[3];
    uint32_t irq_status[3];
    uint32_t link_id;
    uint32_t mem_cfg;
    uint8_t task_address_high[DMA_V32_CH_COUNT];
    ArtInChipDMAAccount account;
    void *account_opaque;
    unsigned account_port;
    ArtInChipDMAChannel channels[DMA_V32_CH_COUNT];
    ArtInChipDMAPort ports[DMA_PORT_COUNT];
};

void artinchip_dma_set_accounting(DeviceState *dev, ArtInChipDMAAccount cb,
                                 void *opaque, unsigned port)
{
    ArtInChipDMAState *s = ARTINCHIP_DMA(dev);

    s->account = cb;
    s->account_opaque = opaque;
    s->account_port = port;
}

void artinchip_dma_set_port(DeviceState *dev, unsigned port,
                           hwaddr rx_addr, hwaddr tx_addr)
{
    ArtInChipDMAState *s = ARTINCHIP_DMA(dev);

    assert(port < DMA_PORT_COUNT && !s->ports[port].connected);
    s->ports[port].rx_addr = rx_addr;
    s->ports[port].tx_addr = tx_addr;
    s->ports[port].connected = true;
}

void artinchip_dma_connect_fifo(DeviceState *dma, unsigned port,
                                DeviceState *device, hwaddr rx, hwaddr tx)
{
    artinchip_dma_set_port(dma, port, rx, tx);
    qdev_connect_gpio_out_named(device, "rx-request", 0,
                               qdev_get_gpio_in_named(dma, "rx-request", port));
    qdev_connect_gpio_out_named(device, "tx-request", 0,
                               qdev_get_gpio_in_named(dma, "tx-request", port));
}

static void artinchip_dma_update_irq(ArtInChipDMAState *s)
{
    uint32_t pending = 0;

    for (unsigned group = 0; group < ARRAY_SIZE(s->irq_enable); group++) {
        pending |= s->irq_enable[group] & s->irq_status[group];
    }
    qemu_set_irq(s->irq, pending != 0);
}

static unsigned artinchip_dma_channel_count(ArtInChipDMAState *s)
{
    if (s->v12) {
        return DMA_V12_CH_COUNT;
    }
    return s->v32_channels ? s->v32_channels : DMA_CH_COUNT;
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
    unsigned port_bits = s->v32_channels ? DMA_V32_PORT_BITS : DMA_PORT_BITS;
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

    if (ch->fill) {
        return ch->left && !ch->mode && !src_fixed && !dst_fixed &&
               extract32(ch->config, 0, port_bits) <= 1 &&
               extract32(ch->config, 16, port_bits) <= 1 &&
               ch->dst >= progress && ch->dst <= UINT32_MAX - (ch->left - 1);
    }
    if (!ch->mode && !s->v30) {
        beat = MAX(src_width, dst_width);
    }
    if (!ch->mode && s->v30) {
        beat = src_width = dst_width = 1;
    } else if (s->v30) {
        src_width = src_request ? src_width : 1;
        dst_width = dst_request ? dst_width : 1;
    }
    return ch->left && !(ch->left % beat) && !(progress % beat) &&
           !(ch->mode && ((src_fixed && !src_request) ||
                          (dst_fixed && !dst_request))) &&
           ch->src >= src_offset && ch->dst >= dst_offset &&
           !((ch->src - src_offset) % src_width) &&
           !((ch->dst - dst_offset) % dst_width) && ch->mode != DMA_MODE_MASK &&
           artinchip_dma_endpoint(s, extract32(ch->config, 0, port_bits),
                                 ch->src, src_width, src_fixed,
                                 src_request, false, ch->left) &&
           artinchip_dma_endpoint(s, extract32(ch->config, 16, port_bits),
                                 ch->dst, dst_width, dst_fixed,
                                 dst_request, true, ch->left);
}

static unsigned artinchip_dma_load(ArtInChipDMAState *s,
                                  ArtInChipDMAChannel *ch)
{
    uint32_t descriptor[8];
    size_t size = (s->v30 ? 8 : 6) * sizeof(descriptor[0]);
    uint8_t address_high = s->task_address_high[ch - s->channels];

    if (address_high || (ch->task & 3) || ch->task > UINT32_MAX - (size - 1) ||
        !artinchip_dma_ram(ch->task, size, false) ||
        dma_memory_read(&address_space_memory, ch->task, descriptor,
                        size, MEMTXATTRS_UNSPECIFIED) != MEMTX_OK) {
        return s->v30 ? DMA_V30_ADDR_ERR : DMA_IRQ_ERROR;
    }

    ch->current = ch->task;
    if (s->account) {
        s->account(s->account_opaque, s->account_port, false, size);
    }
    if (s->v30) {
        uint32_t cfg = le32_to_cpu(descriptor[1]);
        uint32_t cfg2 = le32_to_cpu(descriptor[6]);
        uint32_t next = le32_to_cpu(descriptor[7]);
        unsigned src_type = extract32(cfg, 9, 3);
        unsigned dst_type = extract32(cfg, 25, 3);
        unsigned src_width = extract32(cfg, 12, 3);
        unsigned dst_width = extract32(cfg, 28, 3);
        uint32_t port_mask = s->v32_channels ?
            MAKE_64BIT_MASK(0, DMA_V32_PORT_BITS) :
            MAKE_64BIT_MASK(0, DMA_PORT_BITS);
        bool fill = src_type == DMA_V30_FILL && dst_type == DMA_V30_FILL;
        bool src_io = !fill && src_type != DMA_V30_MEMORY;
        bool dst_io = !fill && dst_type != DMA_V30_MEMORY;

        if (le32_to_cpu(descriptor[0]) != s->link_id) {
            return DMA_IRQ_ERROR;
        }
        if ((cfg2 & 0xffff) ||
            (next != DMA_V30_LINK_END &&
             extract32(cfg2, 16, 8) != 0 && extract32(cfg2, 16, 8) != 0xff) ||
            (!fill && (src_type == DMA_V30_FILL || dst_type == DMA_V30_FILL)) ||
            src_type > 4 || dst_type > 4 ||
            src_width > (src_io ? 2 : 4) || dst_width > (dst_io ? 2 : 4)) {
            return DMA_V30_ADDR_ERR;
        }
        ch->fill = fill;
        ch->config = cfg & (port_mask | (port_mask << 16));
        ch->mode = 0;
        if (src_io) {
            ch->config |= DMA_SRC_FIXED | (src_width << 9);
            ch->mode |= DMA_SRC_REQUEST;
        }
        if (dst_io) {
            ch->config |= DMA_DST_FIXED | (dst_width << 25);
            ch->mode |= DMA_DST_REQUEST;
        }
        ch->src = le32_to_cpu(descriptor[3]);
        ch->dst = le32_to_cpu(descriptor[4]);
        ch->length = le32_to_cpu(descriptor[5]) & DMA_MAX_LENGTH;
        ch->left = ch->length;
        ch->task = next;
        return 0;
    }
    ch->config = le32_to_cpu(descriptor[0]) & DMA_CONFIG_MASK;
    ch->src = le32_to_cpu(descriptor[1]);
    ch->dst = le32_to_cpu(descriptor[2]);
    ch->length = le32_to_cpu(descriptor[3]) & DMA_MAX_LENGTH;
    ch->left = ch->length;
    ch->wait_cycles = le32_to_cpu(descriptor[4]) & 0xff;
    ch->task = le32_to_cpu(descriptor[5]);

    return 0;
}

static bool artinchip_dma_port_ready(ArtInChipDMAState *s,
                                    ArtInChipDMAChannel *ch)
{
    unsigned port_bits = s->v32_channels ? DMA_V32_PORT_BITS : DMA_PORT_BITS;

    return (!(ch->mode & DMA_SRC_REQUEST) ||
            s->ports[extract32(ch->config, 0, port_bits)].rx_request) &&
           (!(ch->mode & DMA_DST_REQUEST) ||
            s->ports[extract32(ch->config, 16, port_bits)].tx_request);
}

static unsigned artinchip_dma_copy(ArtInChipDMAState *s,
                                  ArtInChipDMAChannel *ch, unsigned count,
                                  uint8_t *buffer)
{
    bool source_ram = !(ch->mode & DMA_SRC_REQUEST);
    bool dest_ram = !(ch->mode & DMA_DST_REQUEST);
    bool source_fixed = ch->config & DMA_SRC_FIXED;
    bool dest_fixed = ch->config & DMA_DST_FIXED;
    unsigned read_size = source_ram && source_fixed ?
                         1 << extract32(ch->config, 9, 2) : count;
    unsigned write_size = dest_ram && dest_fixed ?
                          1 << extract32(ch->config, 25, 2) : count;
    unsigned address_error = s->v30 ? DMA_V30_ADDR_ERR : DMA_IRQ_ERROR;

    if (dest_ram && !artinchip_dma_ram(ch->dst, write_size, true)) {
        return address_error;
    }
    if (ch->fill) {
        uint32_t pattern = cpu_to_le32(ch->fill_value);

        for (unsigned offset = 0; offset < count; offset += sizeof(pattern)) {
            memcpy(buffer + offset, &pattern,
                   MIN(count - offset, sizeof(pattern)));
        }
    } else {
        if (source_ram && !artinchip_dma_ram(ch->src, read_size, false)) {
            return address_error;
        }
        if (dma_memory_read(&address_space_memory, ch->src, buffer, read_size,
                            MEMTXATTRS_UNSPECIFIED) != MEMTX_OK) {
            return s->v30 && !source_ram ? DMA_V3_RD_AHB_ERR : address_error;
        }
        if (s->account && source_ram) {
            s->account(s->account_opaque, s->account_port, false, read_size);
        }
        for (unsigned offset = read_size; offset < count; offset += read_size) {
            memcpy(buffer + offset, buffer, read_size);
        }
    }
    if (dma_memory_write(&address_space_memory, ch->dst,
                         buffer + count - write_size, write_size,
                         MEMTXATTRS_UNSPECIFIED) != MEMTX_OK) {
        return s->v30 ? (dest_ram ? DMA_V3_WR_AXI_ERR : DMA_V3_WR_AHB_ERR) :
               address_error;
    }
    if (s->account && dest_ram) {
        s->account(s->account_opaque, s->account_port, true, write_size);
    }

    if (!source_fixed && !ch->fill) {
        ch->src += count;
    }
    if (!dest_fixed) {
        ch->dst += count;
    }
    ch->left -= count;
    return 0;
}

static unsigned artinchip_dma_step(ArtInChipDMAState *s,
                                  ArtInChipDMAChannel *ch)
{
    uint8_t buffer[DMA_MAX_CHUNK];
    unsigned count, budget, event = 0;
    bool first_half;

    if (!ch->left) {
        event = artinchip_dma_load(s, ch);
    }
    if (event || !artinchip_dma_valid(s, ch)) {
        ch->enabled = false;
        return event ? event : (s->v30 ? DMA_V30_ADDR_ERR : DMA_IRQ_ERROR);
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
        event = artinchip_dma_copy(s, ch, count, buffer);
        if (event) {
            ch->enabled = false;
            return event;
        }
    }
    if (first_half && ch->left <= ch->length / 2) {
        event |= DMA_IRQ_HALF;
    }
    if (!ch->left) {
        ch->former = ch->current;
        ch->packages++;
        event |= DMA_IRQ_TASK;
        if (ch->task == (s->v30 ? DMA_V30_LINK_END : DMA_LINK_END)) {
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
    if (s->v32_channels ? s->axi_enabled : clock_is_enabled(s->clock)) {
        for (unsigned index = 0; index < artinchip_dma_channel_count(s);
             index++) {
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
    for (unsigned index = 0; index < artinchip_dma_channel_count(s); index++) {
        ArtInChipDMAChannel *ch = &s->channels[index];

        if (artinchip_dma_runnable(s, ch)) {
            uint32_t descriptor = ch->left ? ch->current : ch->task;
            unsigned event = artinchip_dma_step(s, ch);

            unsigned group = s->v30 ? index / DMA_IRQ_GROUP_SIZE : 0;
            unsigned shift = s->v30 ? (index % DMA_IRQ_GROUP_SIZE) * 8 :
                             index * 4;

            s->irq_status[group] |= (uint32_t)event << shift;
            if (event & DMA_IRQ_TASK) {
                trace_artinchip_dma_task_done(index, descriptor, ch->config,
                                              ch->length, ch->mode);
            }
            if (event & DMA_V3_ERRORS) {
                trace_artinchip_dma_task_error(index, descriptor, event);
            }
        }
    }
    s->servicing = false;
    artinchip_dma_update_irq(s);
    artinchip_dma_schedule(s);
}

static unsigned artinchip_dma_active(ArtInChipDMAState *s)
{
    unsigned active = 0;

    for (unsigned index = 0; index < artinchip_dma_channel_count(s); index++) {
        active |= s->channels[index].enabled << index;
    }
    return active;
}

static uint64_t artinchip_dma_v30_read(ArtInChipDMAState *s, hwaddr offset)
{
    unsigned groups = artinchip_dma_channel_count(s) / DMA_IRQ_GROUP_SIZE;

    switch (offset) {
    case 0x00 ... 0x0c:
        return offset / 4 < groups ? s->irq_enable[offset / 4] : 0;
    case 0x20 ... 0x2c:
        return 0;
    case 0x40 ... 0x4c:
        return (offset - 0x40) / 4 < groups ?
               s->irq_status[(offset - 0x40) / 4] : 0;
    case 0x88: return s->link_id;
    case 0x90:
        if (s->v32_channels) {
            return 0x100;
        }
        break;
    case 0xa0: return artinchip_dma_active(s);
    case 0xfc:
        if (s->v32_channels) {
            return 0x302;
        }
        break;
    case DMA_CH_BASE ... DMA_V32_CH_END: {
        unsigned relative = offset - DMA_CH_BASE;
        unsigned index = relative / DMA_V30_CH_STRIDE;
        ArtInChipDMAChannel *ch = &s->channels[index];

        if (index >= artinchip_dma_channel_count(s)) {
            break;
        }
        switch (relative % DMA_V30_CH_STRIDE) {
        case 0x00: return ch->enabled;
        case 0x04:
            return (ch->paused ? BIT(1) : 0) | (ch->left ? BIT(3) : 0);
        case 0x08: return ch->task;
        case 0x0c: return s->task_address_high[index];
        case DMA_V30_CH_FILL_VALUE: return ch->fill_value;
        case 0x1c: return ch->left;
        case 0x20: return s->link_id;
        case 0x2c: return ch->src;
        case 0x30: return ch->dst;
        case 0x34: return ch->length;
        case 0x3c: return ch->task;
        }
        break;
    }
    }
    qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                  __func__, offset);
    return 0;
}

static void artinchip_dma_v30_write(ArtInChipDMAState *s, hwaddr offset,
                                    uint32_t value)
{
    unsigned groups = artinchip_dma_channel_count(s) / DMA_IRQ_GROUP_SIZE;
    unsigned group = (offset & 0xf) / 4;

    switch (offset) {
    case 0x00 ... 0x0c:
        if (group < groups) {
            if (s->v32_channels) {
                s->irq_enable[group] |= value;
            } else {
                s->irq_enable[group] = value;
            }
        }
        break;
    case 0x20 ... 0x2c:
        if (group < groups) {
            s->irq_enable[group] &= ~value;
        }
        break;
    case 0x40 ... 0x4c:
        if (group < groups) {
            s->irq_status[group] &= ~value;
        }
        break;
    case 0x88:
        s->link_id = value;
        return;
    case DMA_CH_BASE ... DMA_V32_CH_END: {
        unsigned relative = offset - DMA_CH_BASE;
        unsigned index = relative / DMA_V30_CH_STRIDE;
        ArtInChipDMAChannel *ch = &s->channels[index];

        if (index >= artinchip_dma_channel_count(s)) {
            goto unimplemented;
        }
        switch (relative % DMA_V30_CH_STRIDE) {
        case 0x00:
            if (!ch->enabled && (value & 1)) {
                ch->left = 0;
            }
            ch->enabled = value & 1;
            artinchip_dma_schedule(s);
            return;
        case 0x04:
            if (value & BIT(2)) {
                ch->enabled = false;
                ch->left = 0;
            }
            ch->paused = value & (BIT(0) | BIT(1));
            artinchip_dma_schedule(s);
            return;
        case 0x08:
            ch->task = value;
            return;
        case DMA_V30_CH_FILL_VALUE:
            ch->fill_value = value;
            return;
        case 0x0c:
            if (s->v32_channels) {
                s->task_address_high[index] = value & 0xff;
                return;
            }
            goto unimplemented;
        }
        goto unimplemented;
    }
    default:
unimplemented:
        qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        return;
    }
    artinchip_dma_update_irq(s);
}

static uint64_t artinchip_dma_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipDMAState *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return 0;
    }
    if (s->v30) {
        return artinchip_dma_v30_read(s, offset);
    }
    switch (offset) {
    case DMA_IRQ_EN:
        return s->irq_enable[0];
    case DMA_IRQ_STATUS:
        return s->irq_status[0];
    case DMA_V12_MEM_CFG:
        if (s->v12) {
            return s->mem_cfg;
        }
        break;
    case DMA_ACTIVE:
        return artinchip_dma_active(s);
    case DMA_CH_BASE ... DMA_CH_BASE + DMA_CH_COUNT * DMA_CH_STRIDE - 1: {
        unsigned relative = offset - DMA_CH_BASE;
        ArtInChipDMAChannel *ch = &s->channels[relative / DMA_CH_STRIDE];

        if (relative / DMA_CH_STRIDE >= artinchip_dma_channel_count(s)) {
            return 0;
        }
        switch (relative % DMA_CH_STRIDE) {
        case DMA_CH_ENABLE:    return ch->enabled;
        case DMA_CH_PAUSE:
            return ch->paused | (ch->fill ? DMA_CH_FILL : 0);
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
        case DMA_CH_FILL_VALUE: return ch->fill_value;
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
    if (s->v30) {
        artinchip_dma_v30_write(s, offset, value);
        return;
    }
    switch (offset) {
    case DMA_IRQ_EN:
        s->irq_enable[0] = s->v12 ? value & 0xffff : value;
        artinchip_dma_update_irq(s);
        return;
    case DMA_IRQ_STATUS:
        s->irq_status[0] &= ~value;
        artinchip_dma_update_irq(s);
        return;
    case DMA_V12_MEM_CFG:
        if (s->v12) {
            s->mem_cfg = value & BIT(27);
            return;
        }
        break;
    case DMA_CH_BASE ... DMA_CH_BASE + DMA_CH_COUNT * DMA_CH_STRIDE - 1: {
        unsigned relative = offset - DMA_CH_BASE;
        ArtInChipDMAChannel *ch = &s->channels[relative / DMA_CH_STRIDE];

        if (relative / DMA_CH_STRIDE >= artinchip_dma_channel_count(s)) {
            return;
        }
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
            ch->fill = value & DMA_CH_FILL;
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
        case DMA_CH_FILL_VALUE:
            ch->fill_value = value;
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

static void artinchip_dma_axi_enable(void *opaque, int index, int level)
{
    ArtInChipDMAState *s = opaque;

    s->axi_enabled = level;
    artinchip_dma_schedule(s);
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

    s->mem_cfg = 0;
    timer_del(s->timer);
    memset(s->channels, 0, sizeof(s->channels));
    memset(s->irq_enable, 0, sizeof(s->irq_enable));
    memset(s->irq_status, 0, sizeof(s->irq_status));
    memset(s->task_address_high, 0, sizeof(s->task_address_high));
    s->link_id = DMA_V30_LINK_ID;
    artinchip_dma_update_irq(s);
}

static void artinchip_dma_init(Object *obj)
{
    ArtInChipDMAState *s = ARTINCHIP_DMA(obj);

    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, artinchip_dma_tick, s);
    s->clock = qdev_init_clock_in(DEVICE(s), "clock",
                                 artinchip_dma_clock_update, s, ClockUpdate);
    qdev_init_gpio_in_named(DEVICE(s), artinchip_dma_axi_enable,
                            "axi-enable", 1);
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

static void artinchip_dma_realize(DeviceState *dev, Error **errp)
{
    ArtInChipDMAState *s = ARTINCHIP_DMA(dev);

    if (s->v32_channels &&
        (!s->v30 || (s->v32_channels != 4 &&
                     s->v32_channels != DMA_V32_CH_COUNT))) {
        error_setg(errp, "DMA v3.2 requires v30 and 4 or 12 channels");
    }
}

static int artinchip_dma_post_load(void *opaque, int version_id)
{
    ArtInChipDMAState *s = opaque;

    for (unsigned index = 0; index < artinchip_dma_channel_count(s); index++) {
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

static bool artinchip_dma_fill_needed(void *opaque)
{
    ArtInChipDMAChannel *ch = opaque;

    return ch->fill || ch->fill_value;
}

static const VMStateDescription vmstate_artinchip_dma_fill = {
    .name = "artinchip-dma/channel/fill",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = artinchip_dma_fill_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(fill, ArtInChipDMAChannel),
        VMSTATE_UINT32(fill_value, ArtInChipDMAChannel),
        VMSTATE_END_OF_LIST()
    },
};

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
    .subsections = (const VMStateDescription * const []) {
        &vmstate_artinchip_dma_fill,
        NULL
    },
};

static bool artinchip_dma_v30_needed(void *opaque)
{
    return ARTINCHIP_DMA(opaque)->v30;
}

static const VMStateDescription vmstate_artinchip_dma_v30 = {
    .name = TYPE_ARTINCHIP_DMA "/v30",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = artinchip_dma_v30_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_SUB_ARRAY(irq_enable, ArtInChipDMAState, 1, 1),
        VMSTATE_UINT32_SUB_ARRAY(irq_status, ArtInChipDMAState, 1, 1),
        VMSTATE_UINT32(link_id, ArtInChipDMAState),
        VMSTATE_END_OF_LIST()
    },
};

static bool artinchip_dma_v32_needed(void *opaque)
{
    return ARTINCHIP_DMA(opaque)->v32_channels != 0;
}

static const VMStateDescription vmstate_artinchip_dma_v32 = {
    .name = TYPE_ARTINCHIP_DMA "/v32",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = artinchip_dma_v32_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_SUB_ARRAY(irq_enable, ArtInChipDMAState, 2, 1),
        VMSTATE_UINT32_SUB_ARRAY(irq_status, ArtInChipDMAState, 2, 1),
        VMSTATE_UINT8_ARRAY(task_address_high, ArtInChipDMAState,
                            DMA_V32_CH_COUNT),
        VMSTATE_BOOL(axi_enabled, ArtInChipDMAState),
        VMSTATE_STRUCT_SUB_ARRAY(channels, ArtInChipDMAState, DMA_CH_COUNT,
                                 DMA_V32_CH_COUNT - DMA_CH_COUNT, 1,
                                 vmstate_artinchip_dma_channel,
                                 ArtInChipDMAChannel),
        VMSTATE_END_OF_LIST()
    },
};

static bool artinchip_dma_v12_needed(void *opaque)
{
    return ARTINCHIP_DMA(opaque)->v12;
}

static const VMStateDescription vmstate_artinchip_dma_v12 = {
    .name = TYPE_ARTINCHIP_DMA "/v12",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = artinchip_dma_v12_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(mem_cfg, ArtInChipDMAState),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_artinchip_dma = {
    .name = TYPE_ARTINCHIP_DMA,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = artinchip_dma_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_SUB_ARRAY(irq_enable, ArtInChipDMAState, 0, 1),
        VMSTATE_UINT32_SUB_ARRAY(irq_status, ArtInChipDMAState, 0, 1),
        VMSTATE_CLOCK(clock, ArtInChipDMAState),
        VMSTATE_TIMER_PTR(timer, ArtInChipDMAState),
        VMSTATE_STRUCT_SUB_ARRAY(channels, ArtInChipDMAState, 0, DMA_CH_COUNT,
                                 1, vmstate_artinchip_dma_channel,
                                 ArtInChipDMAChannel),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_artinchip_dma_v12,
        &vmstate_artinchip_dma_v30,
        &vmstate_artinchip_dma_v32,
        NULL
    },
};

static const Property artinchip_dma_properties[] = {
    DEFINE_PROP_BOOL("v12", ArtInChipDMAState, v12, false),
    DEFINE_PROP_BOOL("v30", ArtInChipDMAState, v30, false),
    DEFINE_PROP_UINT8("v32-channels", ArtInChipDMAState, v32_channels, 0),
};

static void artinchip_dma_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->vmsd = &vmstate_artinchip_dma;
    dc->realize = artinchip_dma_realize;
    dc->user_creatable = false;
    device_class_set_props(dc, artinchip_dma_properties);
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
