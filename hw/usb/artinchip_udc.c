/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qapi/error.h"
#include "qemu/error-report.h"
#include "qemu/main-loop.h"
#include "qemu/rcu.h"
#include "hw/core/clock.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/usb/artinchip_udc.h"
#include "hw/usb/usb.h"
#include "migration/vmstate.h"
#include "system/address-spaces.h"
#include "system/dma.h"

#define TYPE_ARTINCHIP_USB_GADGET "artinchip-usb-gadget"
#define UDC_LEGACY_EPS 5
#define UDC_EPS 8
#define UDC_FIFO_BYTES 1024
#define UDC_LEGACY_REGS (0x354 / 4)
#define UDC_REGS (0x360 / 4)
#define UDC_AHB 0x000
#define UDC_INIT 0x004
#define UDC_PHY 0x008
#define UDC_ISR 0x010
#define UDC_IMR 0x014
#define UDC_RX_SIZE 0x018
#define UDC_RX_STATUS 0x01c
#define UDC_TX_SIZE 0x020
#define UDC_TX_STATUS 0x024
#define UDC_PERIODIC_TX_SIZE 0x028
#define UDC_V10_TX_FIFOS 3
#define UDC_RX_POP 0x030
#define UDC_POWER 0x040
#define UDC_TX_SIZE_EP1 0x060
#define UDC_CONF 0x200
#define UDC_FUNC 0x204
#define UDC_LINE 0x208
#define UDC_IN_MASK 0x20c
#define UDC_OUT_MASK 0x210
#define UDC_EP_ISR 0x214
#define UDC_EP_IMR 0x218
#define UDC_IN_CONF 0x220
#define UDC_OUT_CONF 0x240
#define UDC_IN_ISR 0x260
#define UDC_OUT_ISR 0x280
#define UDC_IN_SIZE 0x2a0
#define UDC_OUT_SIZE 0x2c0
#define UDC_IN_DMA 0x300
#define UDC_OUT_DMA 0x320
#define UDC_IN_TX_STATUS 0x340
#define UDC_FIFO 0x1000
#define UDC_TUNE 0x8018

#define UDC_DMA BIT(11)
#define UDC_NP_FIFO_EMPTY_THRESHOLD BIT(10)
#define UDC_CONF_RESERVED MAKE_64BIT_MASK(23, 4)
#define UDC_GLOBAL_IRQ BIT(9)
#define UDC_DISCONNECT BIT(1)
#define UDC_EP_ENABLE BIT(31)
#define UDC_EP_DISABLE BIT(30)
#define UDC_EP_SNAK BIT(27)
#define UDC_EP_CNAK BIT(26)
#define UDC_EP_STALL BIT(21)
#define UDC_EP_NAK BIT(17)
#define UDC_EP_ACTIVE BIT(15)
#define UDC_INT_SETUP BIT(3)
#define UDC_INT_AHB BIT(2)
#define UDC_INT_DISABLED BIT(1)
#define UDC_INT_DONE BIT(0)
#define UDC_IRQ_OUT BIT(19)
#define UDC_IRQ_IN BIT(18)
#define UDC_IRQ_ENUM BIT(13)
#define UDC_IRQ_RESET BIT(12)
#define UDC_IRQ_NP_TX_EMPTY BIT(5)
#define UDC_IRQ_RX BIT(4)

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipUDC, ARTINCHIP_UDC)
OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipUSBGadget, ARTINCHIP_USB_GADGET)

struct ArtInChipUSBGadget {
    USBDevice parent_obj;
    ArtInChipUDC *udc;
};

struct ArtInChipUDC {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clock;
    Clock *phy_clock;
    qemu_irq irq;
    USBDevice *peer;
    QEMUBH *resume;
    USBPacket *pending[2 * UDC_EPS];
    unsigned pending_mask, abort_mask;
    uint32_t regs[UDC_REGS];
    uint32_t tune;
    uint32_t transferred[2 * UDC_EPS];
    uint8_t tx_fifo[UDC_EPS * UDC_FIFO_BYTES];
    uint16_t tx_used[UDC_EPS];
    uint8_t rx_fifo[UDC_FIFO_BYTES];
    uint16_t rx_read, rx_used;
    uint32_t rx_status, rx_done;
    bool v30;
    bool np_tx_fifo;
    bool device_mode, set_address;
};

static unsigned udc_num_eps(const ArtInChipUDC *s)
{
    return s->v30 ? UDC_EPS : UDC_LEGACY_EPS;
}

static unsigned udc_tx_fifo_number(const ArtInChipUDC *s, unsigned ep)
{
    if (s->np_tx_fifo && ep) {
        return extract32(s->regs[UDC_IN_CONF / 4 + ep], 22, 4);
    }
    return ep;
}

static unsigned udc_v10_tx_used(const ArtInChipUDC *s, unsigned fifo)
{
    unsigned used = 0;

    for (unsigned ep = 0; ep < udc_num_eps(s); ep++) {
        if (udc_tx_fifo_number(s, ep) == fifo) {
            used += s->tx_used[ep];
        }
    }
    return used;
}

static unsigned udc_tx_free(const ArtInChipUDC *s, unsigned ep)
{
    unsigned offset = ep ? UDC_TX_SIZE_EP1 + (ep - 1) * 4 : UDC_TX_SIZE;
    unsigned capacity = UDC_FIFO_BYTES;
    unsigned used = s->tx_used[ep];

    if (s->np_tx_fifo) {
        unsigned fifo = udc_tx_fifo_number(s, ep);

        if (fifo >= UDC_V10_TX_FIFOS) {
            return 0;
        }
        offset = fifo ? UDC_PERIODIC_TX_SIZE + (fifo - 1) * 4 : UDC_TX_SIZE;
        capacity = (s->regs[offset / 4] >> 16) * 4;
        used = udc_v10_tx_used(s, fifo);
    } else if (s->v30) {
        capacity = MIN((s->regs[offset / 4] >> 16) * 4, UDC_FIFO_BYTES);
    }
    return capacity > used ? (capacity - used) / 4 : 0;
}

static bool udc_np_tx_empty(const ArtInChipUDC *s)
{
    unsigned used = udc_v10_tx_used(s, 0);

    if (s->regs[UDC_INIT / 4] & UDC_NP_FIFO_EMPTY_THRESHOLD) {
        return !used;
    }
    return udc_tx_free(s, 0) >= DIV_ROUND_UP(used, 4);
}

static uint32_t udc_ep_summary(ArtInChipUDC *s)
{
    uint32_t summary = 0;

    for (unsigned ep = 0; ep < udc_num_eps(s); ep++) {
        if (s->regs[UDC_IN_ISR / 4 + ep] & s->regs[UDC_IN_MASK / 4]) {
            summary |= BIT(ep);
        }
        if (s->regs[UDC_OUT_ISR / 4 + ep] & s->regs[UDC_OUT_MASK / 4]) {
            summary |= BIT(ep + 16);
        }
    }
    return summary;
}

static uint32_t udc_status(ArtInChipUDC *s)
{
    uint32_t endpoints = udc_ep_summary(s) & s->regs[UDC_EP_IMR / 4];

    return s->regs[UDC_ISR / 4] |
           (endpoints & 0xffff ? UDC_IRQ_IN : 0) |
           (endpoints >> 16 ? UDC_IRQ_OUT : 0) |
           (s->np_tx_fifo && udc_np_tx_empty(s) ? UDC_IRQ_NP_TX_EMPTY : 0) |
           (s->rx_status || s->rx_done ? UDC_IRQ_RX : 0);
}

static void udc_update_irq(ArtInChipUDC *s)
{
    qemu_set_irq(s->irq, s->device_mode && clock_is_enabled(s->clock) &&
                 (s->regs[UDC_INIT / 4] & UDC_GLOBAL_IRQ) &&
                 (udc_status(s) & s->regs[UDC_IMR / 4]));
}

static void udc_update_connection(ArtInChipUDC *s)
{
    bool connect = s->device_mode && clock_is_enabled(s->clock) &&
                   clock_is_enabled(s->phy_clock) &&
                   !(s->regs[UDC_FUNC / 4] & UDC_DISCONNECT);

    if (s->peer && connect != s->peer->attached) {
        if (connect) {
            Error *err = NULL;

            usb_device_attach(s->peer, &err);
            if (err) {
                error_report_err(err);
            }
        } else {
            usb_device_detach(s->peer);
        }
    }
    udc_update_irq(s);
}

static void udc_flush_rx(ArtInChipUDC *s)
{
    s->rx_read = 0;
    s->rx_used = 0;
    s->rx_status = 0;
    s->rx_done = 0;
}

static void udc_clear(ArtInChipUDC *s, bool disconnect)
{
    uint32_t function = s->regs[UDC_FUNC / 4];

    memset(s->regs, 0, sizeof(s->regs));
    if (s->np_tx_fifo) {
        s->regs[UDC_TX_SIZE / 4] = 0x04000400;
        s->regs[UDC_PERIODIC_TX_SIZE / 4] = 0x03000800;
        s->regs[UDC_PERIODIC_TX_SIZE / 4 + 1] = 0x03000b00;
    }
    memset(s->transferred, 0, sizeof(s->transferred));
    memset(s->tx_used, 0, sizeof(s->tx_used));
    udc_flush_rx(s);
    s->set_address = false;
    s->regs[UDC_FUNC / 4] = disconnect ? UDC_DISCONNECT : function;
    s->abort_mask |= s->pending_mask;
    if (s->pending_mask) {
        qemu_bh_schedule(s->resume);
    }
}

static void udc_bus_reset(USBDevice *dev)
{
    ArtInChipUDC *s = ARTINCHIP_USB_GADGET(dev)->udc;

    for (unsigned ep = 0; ep < udc_num_eps(s); ep++) {
        s->regs[UDC_IN_CONF / 4 + ep] &= ~(UDC_EP_ENABLE | UDC_EP_STALL);
        s->regs[UDC_OUT_CONF / 4 + ep] &=
            ~(UDC_EP_STALL | (ep ? UDC_EP_ENABLE : 0));
        s->regs[UDC_IN_ISR / 4 + ep] = 0;
        s->regs[UDC_OUT_ISR / 4 + ep] = 0;
    }
    memset(s->transferred, 0, sizeof(s->transferred));
    memset(s->tx_used, 0, sizeof(s->tx_used));
    udc_flush_rx(s);
    s->set_address = false;
    s->regs[UDC_CONF / 4] &= ~(0x7f << 4);
    s->regs[UDC_LINE / 4] = dev->speed == USB_SPEED_HIGH ? 0 : BIT(1);
    s->regs[UDC_ISR / 4] = UDC_IRQ_RESET | UDC_IRQ_ENUM;
    s->abort_mask |= s->pending_mask;
    if (s->pending_mask) {
        qemu_bh_schedule(s->resume);
    }
    udc_update_irq(s);
}

static bool udc_dma_buffer_valid(hwaddr addr, unsigned size, bool write)
{
    MemTxAttrs attrs = { .memory = true };
    hwaddr length = size;
    hwaddr offset;
    MemoryRegion *region;

    if (addr + size > (1ULL << 32)) {
        return false;
    }
    if (!size) {
        return true;
    }

    RCU_READ_LOCK_GUARD();
    region = address_space_translate(&address_space_memory, addr, &offset,
                                     &length, write, attrs);
    return length >= size && memory_region_is_ram(region) &&
           !memory_region_is_ram_device(region) &&
           (!write || !memory_region_is_rom(region));
}

static bool udc_move(ArtInChipUDC *s, USBPacket *packet, unsigned ep,
                     bool in, bool setup, unsigned size)
{
    MemTxAttrs attrs = { .memory = true };
    uint8_t bytes[UDC_FIFO_BYTES];

    if (s->regs[UDC_INIT / 4] & UDC_DMA) {
        unsigned bank = in ? UDC_IN_DMA : UDC_OUT_DMA;
        hwaddr addr = (hwaddr)s->regs[bank / 4 + ep] +
                      s->transferred[(in ? udc_num_eps(s) : 0) + ep];
        MemTxResult result;

        if (!udc_dma_buffer_valid(addr, size, !in)) {
            return false;
        }
        if (in) {
            result = dma_memory_read(&address_space_memory, addr, bytes, size,
                                     attrs);
            if (result == MEMTX_OK) {
                usb_packet_copy(packet, bytes, size);
            }
        } else {
            usb_packet_copy(packet, bytes, size);
            result = dma_memory_write(&address_space_memory, addr, bytes, size,
                                      attrs);
        }
        if (result != MEMTX_OK) {
            return false;
        }
    } else if (in) {
        uint8_t *fifo = s->tx_fifo + ep * UDC_FIFO_BYTES;
        unsigned remaining = s->tx_used[ep] - size;

        usb_packet_copy(packet, fifo, size);
        memmove(fifo, fifo + size, remaining);
        s->tx_used[ep] = remaining;
    } else {
        usb_packet_copy(packet, s->rx_fifo, size);
        s->rx_read = 0;
        s->rx_used = size;
        s->rx_status = ((setup ? 6 : 2) << 17) | (size << 4) | ep;
    }
    if (setup) {
        const uint8_t *data = s->regs[UDC_INIT / 4] & UDC_DMA ?
                              bytes : s->rx_fifo;

        s->set_address = data[0] == 0 && data[1] == USB_REQ_SET_ADDRESS;
    }
    return true;
}

static bool udc_packet(USBDevice *dev, USBPacket *packet)
{
    ArtInChipUDC *s = ARTINCHIP_USB_GADGET(dev)->udc;
    unsigned ep = packet->ep->nr;
    bool in = packet->pid == USB_TOKEN_IN;
    bool setup = packet->pid == USB_TOKEN_SETUP;
    unsigned ctrl_reg = in ? UDC_IN_CONF : UDC_OUT_CONF;
    unsigned size_reg = in ? UDC_IN_SIZE : UDC_OUT_SIZE;
    unsigned irq_reg = in ? UDC_IN_ISR : UDC_OUT_ISR;
    uint32_t *ctrl, *size_word, *irq;
    unsigned len_mask = ep ? 0x7ffff : 0x7f;
    unsigned pkt_mask = ep ? 0x3ff : (in ? 3 : 1);
    unsigned mps, remain, packets, type;
    size_t size = usb_packet_size(packet) - packet->actual_length;
    bool dma = s->regs[UDC_INIT / 4] & UDC_DMA;

    if (ep >= udc_num_eps(s) || packet->parameter ||
        (!in && !setup && packet->pid != USB_TOKEN_OUT)) {
        packet->status = USB_RET_STALL;
        return true;
    }
    ctrl = &s->regs[ctrl_reg / 4 + ep];
    size_word = &s->regs[size_reg / 4 + ep];
    irq = &s->regs[irq_reg / 4 + ep];
    mps = ep ? *ctrl & 0x7ff : 64 >> (*ctrl & 3);
    type = extract32(*ctrl, 18, 2);
    remain = *size_word & len_mask;
    packets = (*size_word >> 19) & pkt_mask;
    if ((ep && (!mps || (type != USB_ENDPOINT_XFER_BULK &&
                         !(in && type == USB_ENDPOINT_XFER_INT)))) ||
        (!setup && (*ctrl & UDC_EP_STALL))) {
        packet->status = USB_RET_STALL;
        return true;
    }
    if (!(*ctrl & UDC_EP_ENABLE) || (ep && !(*ctrl & UDC_EP_ACTIVE)) ||
        (!setup && ((*ctrl & UDC_EP_NAK) || !packets)) ||
        (!in && !dma && (s->rx_status || s->rx_done || s->rx_used))) {
        packet->status = USB_RET_NAK;
        return true;
    }
    if (setup) {
        if (ep || size != 8) {
            packet->status = USB_RET_STALL;
            return true;
        }
        s->regs[UDC_IN_CONF / 4] &= ~(UDC_EP_STALL | UDC_EP_ENABLE);
        *ctrl &= ~UDC_EP_STALL;
    } else {
        size = MIN(size, mps);
        if (in) {
            size = MIN(size, remain);
            if (!dma && s->tx_used[ep] < size) {
                packet->status = USB_RET_NAK;
                return true;
            }
        } else if (size > remain) {
            packet->status = USB_RET_BABBLE;
            return true;
        }
    }
    if (size > UDC_FIFO_BYTES || !udc_move(s, packet, ep, in, setup, size)) {
        packet->status = USB_RET_IOERROR;
        *irq |= UDC_INT_AHB;
        *ctrl &= ~UDC_EP_ENABLE;
        udc_update_irq(s);
        return true;
    }
    s->transferred[(in ? udc_num_eps(s) : 0) + ep] += size;
    remain -= MIN(remain, size);
    packets -= !!packets;
    *size_word = (*size_word & ~(len_mask | (pkt_mask << 19))) |
                 remain | (packets << 19);
    if (setup || !remain || !packets || size < mps) {
        *ctrl &= ~UDC_EP_ENABLE;
        if (in && !dma) {
            s->tx_used[ep] = 0;
        }
        if (!in && !dma) {
            s->rx_done = ((setup ? 4 : 3) << 17) | ep;
        } else {
            *irq |= setup ? UDC_INT_SETUP : UDC_INT_DONE;
        }
    }
    if (in && !ep && !size && s->set_address) {
        dev->addr = extract32(s->regs[UDC_CONF / 4], 4, 7);
        s->set_address = false;
    }
    udc_update_irq(s);
    return setup || (in && size < mps);
}

static void udc_run_token(USBDevice *dev, USBPacket *packet)
{
    packet->status = USB_RET_SUCCESS;
    do {
        if (udc_packet(dev, packet)) {
            return;
        }
    } while (packet->actual_length < usb_packet_size(packet));
}

static unsigned udc_queue_index(USBPacket *packet)
{
    return packet->ep->nr + (packet->pid == USB_TOKEN_IN ? UDC_EPS : 0);
}

static void udc_token(USBDevice *dev, USBPacket *packet)
{
    ArtInChipUDC *s = ARTINCHIP_USB_GADGET(dev)->udc;

    udc_run_token(dev, packet);
    if (packet->status == USB_RET_NAK &&
        (packet->actual_length || packet->state == USB_PACKET_QUEUED)) {
        unsigned index = udc_queue_index(packet);

        s->pending[index] = packet;
        s->pending_mask |= BIT(index);
        packet->status = USB_RET_ASYNC;
    }
}

static void udc_cancel(USBDevice *dev, USBPacket *packet)
{
    ArtInChipUDC *s = ARTINCHIP_USB_GADGET(dev)->udc;
    unsigned index = udc_queue_index(packet);

    s->pending[index] = NULL;
    s->pending_mask &= ~BIT(index);
    s->abort_mask &= ~BIT(index);
}

static void udc_resume(void *opaque)
{
    ArtInChipUDC *s = opaque;

    for (unsigned index = 0; index < ARRAY_SIZE(s->pending); index++) {
        USBPacket *packet = s->pending[index];

        if (!packet) {
            continue;
        }
        if (s->abort_mask & BIT(index)) {
            packet->status = USB_RET_IOERROR;
        } else {
            udc_run_token(s->peer, packet);
            if (packet->status == USB_RET_NAK) {
                packet->status = USB_RET_ASYNC;
                continue;
            }
        }
        udc_cancel(s->peer, packet);
        usb_packet_complete(s->peer, packet);
    }
}

static hwaddr udc_reg_offset(const ArtInChipUDC *s, hwaddr offset)
{
    static const unsigned banks[] = {
        UDC_IN_CONF, UDC_OUT_CONF, UDC_IN_ISR, UDC_OUT_ISR,
        UDC_IN_SIZE, UDC_OUT_SIZE, UDC_IN_DMA, UDC_OUT_DMA,
        UDC_IN_TX_STATUS,
    };
    hwaddr relative, bank, reg;

    if (!s->v30 || offset < UDC_IN_CONF || offset >= UDC_FIFO) {
        return offset;
    }

    relative = offset - UDC_IN_CONF;
    bank = relative / 0x40;
    reg = relative % 0x40;
    if (bank >= ARRAY_SIZE(banks) || reg >= UDC_EPS * 4) {
        return UDC_REGS * 4;
    }
    return banks[bank] + reg;
}

static uint64_t udc_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipUDC *s = opaque;
    uint32_t val;

    if (!clock_is_enabled(s->clock)) {
        return 0;
    }
    if (offset == UDC_TUNE) {
        return s->tune;
    }
    offset = udc_reg_offset(s, offset);
    switch (offset) {
    case UDC_AHB:
        return BIT(2);
    case UDC_ISR:
        return udc_status(s);
    case UDC_EP_ISR:
        return udc_ep_summary(s);
    case UDC_TX_STATUS:
        return BIT(16) | udc_tx_free(s, 0);
    case UDC_IN_TX_STATUS ... UDC_IN_TX_STATUS + (UDC_EPS - 1) * 4: {
        unsigned ep = (offset - UDC_IN_TX_STATUS) / 4;

        return ep < udc_num_eps(s) ? udc_tx_free(s, ep) : 0;
    }
    case UDC_RX_STATUS:
        return s->rx_status ? s->rx_status : s->rx_done;
    case UDC_RX_POP:
        val = s->rx_status ? s->rx_status : s->rx_done;
        if (s->rx_status) {
            s->rx_status = 0;
        } else if (!s->rx_used) {
            s->rx_done = 0;
        } else {
            val = 0;
        }
        udc_update_irq(s);
        if (s->pending_mask) {
            qemu_bh_schedule(s->resume);
        }
        return val;
    case UDC_FIFO ... UDC_FIFO * (UDC_EPS + 1) - 1:
        if (offset / UDC_FIFO > udc_num_eps(s)) {
            return 0;
        }
        val = 0;
        for (unsigned byte = 0; byte < 4 && s->rx_read < s->rx_used; byte++) {
            val |= (uint32_t)s->rx_fifo[s->rx_read++] << (8 * byte);
        }
        if (s->rx_read == s->rx_used) {
            s->rx_read = s->rx_used = 0;
        }
        if (s->pending_mask) {
            qemu_bh_schedule(s->resume);
        }
        return val;
    default:
        return offset < sizeof(s->regs) ? s->regs[offset / 4] : 0;
    }
}

static void udc_ep_control(ArtInChipUDC *s, unsigned offset, uint32_t value)
{
    bool in = offset < UDC_OUT_CONF;
    unsigned ep = (offset - (in ? UDC_IN_CONF : UDC_OUT_CONF)) / 4;
    uint32_t *ctrl = &s->regs[offset / 4];
    uint32_t nak = *ctrl & UDC_EP_NAK;

    if (value & UDC_EP_SNAK) {
        nak = UDC_EP_NAK;
    }
    if (value & UDC_EP_CNAK) {
        nak = 0;
    }
    if ((value & UDC_EP_ENABLE) && !(*ctrl & UDC_EP_ENABLE)) {
        s->transferred[(in ? udc_num_eps(s) : 0) + ep] = 0;
    }
    if (value & UDC_EP_DISABLE) {
        s->regs[(in ? UDC_IN_ISR : UDC_OUT_ISR) / 4 + ep] |= UDC_INT_DISABLED;
        value &= ~UDC_EP_ENABLE;
    }
    *ctrl = (value & ~(UDC_EP_DISABLE | UDC_EP_SNAK | UDC_EP_CNAK |
                      UDC_EP_NAK)) | nak;
}

static void udc_write(void *opaque, hwaddr offset, uint64_t value,
                      unsigned size)
{
    ArtInChipUDC *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    if (offset == UDC_TUNE) {
        s->tune = value & 0xf03;
        return;
    }
    offset = udc_reg_offset(s, offset);
    switch (offset) {
    case UDC_INIT:
        if (value & 1) {
            udc_clear(s, false);
        }
        if (value & BIT(1)) {
            udc_flush_rx(s);
        }
        if (value & BIT(2)) {
            unsigned fifo = extract32(value, 3, 5);

            if (fifo == 16) {
                memset(s->tx_used, 0, sizeof(s->tx_used));
            } else if (fifo < (s->np_tx_fifo ? UDC_V10_TX_FIFOS :
                               udc_num_eps(s))) {
                for (unsigned ep = 0; ep < udc_num_eps(s); ep++) {
                    if (udc_tx_fifo_number(s, ep) == fifo) {
                        s->tx_used[ep] = 0;
                    }
                }
            }
        }
        s->regs[offset / 4] = value & 0xfe00;
        break;
    case UDC_FUNC:
        s->regs[offset / 4] = value & (BIT(11) | 0x73);
        udc_update_connection(s);
        break;
    case UDC_CONF:
        s->regs[offset / 4] = value & ~UDC_CONF_RESERVED;
        break;
    case UDC_ISR:
        s->regs[offset / 4] &= ~value;
        break;
    case UDC_IN_ISR ... UDC_IN_ISR + (UDC_EPS - 1) * 4:
    case UDC_OUT_ISR ... UDC_OUT_ISR + (UDC_EPS - 1) * 4:
        if ((offset & 0x1f) / 4 < udc_num_eps(s)) {
            s->regs[offset / 4] &= ~value;
        }
        break;
    case UDC_IN_CONF ... UDC_IN_CONF + (UDC_EPS - 1) * 4:
    case UDC_OUT_CONF ... UDC_OUT_CONF + (UDC_EPS - 1) * 4:
        if ((offset & 0x1f) / 4 < udc_num_eps(s)) {
            udc_ep_control(s, offset, value);
        }
        break;
    case UDC_TX_SIZE_EP1 ... UDC_TX_SIZE_EP1 + (UDC_EPS - 2) * 4:
        if (s->v30) {
            s->regs[offset / 4] = value;
        }
        break;
    case UDC_PHY:
    case UDC_IMR:
    case UDC_RX_SIZE:
    case UDC_POWER:
    case UDC_IN_MASK:
    case UDC_OUT_MASK:
    case UDC_EP_IMR:
    case UDC_TX_SIZE:
    case UDC_PERIODIC_TX_SIZE ... UDC_PERIODIC_TX_SIZE + 4:
        s->regs[offset / 4] = value;
        break;
    case UDC_IN_SIZE ... UDC_IN_SIZE + (UDC_EPS - 1) * 4:
    case UDC_OUT_SIZE ... UDC_OUT_SIZE + (UDC_EPS - 1) * 4:
    case UDC_IN_DMA ... UDC_IN_DMA + (UDC_EPS - 1) * 4:
    case UDC_OUT_DMA ... UDC_OUT_DMA + (UDC_EPS - 1) * 4:
        if ((offset & 0x1f) / 4 < udc_num_eps(s)) {
            s->regs[offset / 4] = value;
        }
        break;
    case UDC_FIFO ... UDC_FIFO * (UDC_EPS + 1) - 1: {
        unsigned ep = offset / UDC_FIFO - 1;

        if (ep < udc_num_eps(s) && udc_tx_free(s, ep) &&
            s->tx_used[ep] <= UDC_FIFO_BYTES - 4) {
            stl_le_p(s->tx_fifo + ep * UDC_FIFO_BYTES + s->tx_used[ep], value);
            s->tx_used[ep] += 4;
        }
        break;
    }
    default:
        break;
    }
    udc_update_irq(s);
    if (s->pending_mask) {
        qemu_bh_schedule(s->resume);
    }
}

static const MemoryRegionOps udc_ops = {
    .read = udc_read,
    .write = udc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static void udc_clock(void *opaque, ClockEvent event)
{
    udc_update_connection(opaque);
}

static void udc_reset(Object *obj, ResetType type)
{
    ArtInChipUDC *s = ARTINCHIP_UDC(obj);

    udc_clear(s, true);
    s->tune = 0;
    udc_update_connection(s);
}

static void udc_reset_in(void *opaque, int index, int level)
{
    if (level) {
        device_cold_reset(DEVICE(opaque));
    }
}

static void udc_role(void *opaque, int index, int level)
{
    ArtInChipUDC *s = opaque;

    if (s->device_mode != !!level) {
        s->device_mode = level;
        udc_update_connection(s);
    }
}

static void udc_init(Object *obj)
{
    ArtInChipUDC *s = ARTINCHIP_UDC(obj);

    s->resume = qemu_bh_new(udc_resume, s);
    s->clock = qdev_init_clock_in(DEVICE(s), "clock", udc_clock, s,
                                 ClockUpdate);
    s->phy_clock = qdev_init_clock_in(DEVICE(s), "phy-clock", udc_clock, s,
                                     ClockUpdate);
    qdev_init_gpio_in_named(DEVICE(s), udc_role, "device-mode", 1);
    qdev_init_gpio_in_named(DEVICE(s), udc_reset_in, "reset", 1);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
    memory_region_init_io(&s->mmio, obj, &udc_ops, s,
                          TYPE_ARTINCHIP_UDC, 65536);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
}

static void udc_finalize(Object *obj)
{
    qemu_bh_delete(ARTINCHIP_UDC(obj)->resume);
}

static int udc_post_load(void *opaque, int version_id)
{
    ArtInChipUDC *s = opaque;

    if (s->rx_read > s->rx_used || s->rx_used > UDC_FIFO_BYTES) {
        return -EINVAL;
    }
    for (unsigned ep = 0; ep < udc_num_eps(s); ep++) {
        if (s->tx_used[ep] > UDC_FIFO_BYTES) {
            return -EINVAL;
        }
    }
    udc_update_irq(s);
    return 0;
}

static bool udc_v30_needed(void *opaque)
{
    return ARTINCHIP_UDC(opaque)->v30;
}

static const VMStateDescription vmstate_udc_v30 = {
    .name = TYPE_ARTINCHIP_UDC "/v30",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = udc_v30_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_SUB_ARRAY(regs, ArtInChipUDC, UDC_LEGACY_REGS,
                                 UDC_REGS - UDC_LEGACY_REGS),
        VMSTATE_UINT32_SUB_ARRAY(transferred, ArtInChipUDC, 2 * UDC_LEGACY_EPS,
                                 2 * (UDC_EPS - UDC_LEGACY_EPS)),
        VMSTATE_UINT8_SUB_ARRAY(tx_fifo, ArtInChipUDC,
                                UDC_LEGACY_EPS * UDC_FIFO_BYTES,
                                (UDC_EPS - UDC_LEGACY_EPS) * UDC_FIFO_BYTES),
        VMSTATE_UINT16_SUB_ARRAY(tx_used, ArtInChipUDC, UDC_LEGACY_EPS,
                                 UDC_EPS - UDC_LEGACY_EPS),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_udc = {
    .name = TYPE_ARTINCHIP_UDC,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = udc_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_SUB_ARRAY(regs, ArtInChipUDC, 0, UDC_LEGACY_REGS),
        VMSTATE_UINT32(tune, ArtInChipUDC),
        VMSTATE_UINT32_SUB_ARRAY(transferred, ArtInChipUDC, 0,
                                 2 * UDC_LEGACY_EPS),
        VMSTATE_UINT8_SUB_ARRAY(tx_fifo, ArtInChipUDC, 0,
                                UDC_LEGACY_EPS * UDC_FIFO_BYTES),
        VMSTATE_UINT16_SUB_ARRAY(tx_used, ArtInChipUDC, 0, UDC_LEGACY_EPS),
        VMSTATE_UINT8_ARRAY(rx_fifo, ArtInChipUDC, UDC_FIFO_BYTES),
        VMSTATE_UINT16(rx_read, ArtInChipUDC),
        VMSTATE_UINT16(rx_used, ArtInChipUDC),
        VMSTATE_UINT32(rx_status, ArtInChipUDC),
        VMSTATE_UINT32(rx_done, ArtInChipUDC),
        VMSTATE_BOOL(device_mode, ArtInChipUDC),
        VMSTATE_BOOL(set_address, ArtInChipUDC),
        VMSTATE_CLOCK(clock, ArtInChipUDC),
        VMSTATE_CLOCK(phy_clock, ArtInChipUDC),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_udc_v30, NULL,
    },
};

static const Property udc_properties[] = {
    DEFINE_PROP_BOOL("v30", ArtInChipUDC, v30, false),
    DEFINE_PROP_BOOL("np-tx-fifo", ArtInChipUDC, np_tx_fifo, false),
};

static void udc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->user_creatable = false;
    dc->vmsd = &vmstate_udc;
    device_class_set_props(dc, udc_properties);
    RESETTABLE_CLASS(klass)->phases.hold = udc_reset;
}

static void gadget_realize(USBDevice *dev, Error **errp)
{
    ArtInChipUDC *s = ARTINCHIP_USB_GADGET(dev)->udc;

    if (!s || s->peer) {
        error_setg(errp, "artinchip-usb-gadget needs an unused UDC link");
        return;
    }
    dev->speedmask = USB_SPEED_MASK_FULL | USB_SPEED_MASK_HIGH;
    dev->auto_attach = false;
    dev->speed = USB_SPEED_HIGH;
    for (unsigned ep = 1; ep < udc_num_eps(s); ep++) {
        usb_ep_set_type(dev, USB_TOKEN_IN, ep, USB_ENDPOINT_XFER_BULK);
        usb_ep_set_type(dev, USB_TOKEN_OUT, ep, USB_ENDPOINT_XFER_BULK);
    }
    s->peer = dev;
    udc_update_connection(s);
}

static void gadget_unrealize(USBDevice *dev)
{
    ArtInChipUDC *s = ARTINCHIP_USB_GADGET(dev)->udc;

    s->peer = NULL;
}

static const Property gadget_properties[] = {
    DEFINE_PROP_LINK("udc", ArtInChipUSBGadget, udc,
                     TYPE_ARTINCHIP_UDC, ArtInChipUDC *),
};

static const VMStateDescription vmstate_gadget = {
    .name = TYPE_ARTINCHIP_USB_GADGET,
    .unmigratable = true,
};

static void gadget_class_init(ObjectClass *klass, const void *data)
{
    USBDeviceClass *uc = USB_DEVICE_CLASS(klass);
    DeviceClass *dc = DEVICE_CLASS(klass);

    uc->realize = gadget_realize;
    uc->unrealize = gadget_unrealize;
    uc->handle_reset = udc_bus_reset;
    uc->handle_token = udc_token;
    uc->cancel_packet = udc_cancel;
    uc->product_desc = "ArtInChip gadget connection";
    dc->vmsd = &vmstate_gadget;
    device_class_set_props(dc, gadget_properties);
}

static const TypeInfo udc_types[] = {
    {
        .name = TYPE_ARTINCHIP_UDC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipUDC),
        .instance_init = udc_init,
        .instance_finalize = udc_finalize,
        .class_init = udc_class_init,
    }, {
        .name = TYPE_ARTINCHIP_USB_GADGET,
        .parent = TYPE_USB_DEVICE,
        .instance_size = sizeof(ArtInChipUSBGadget),
        .class_init = gadget_class_init,
    },
};
DEFINE_TYPES(udc_types)
