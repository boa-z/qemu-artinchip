/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "qemu/log.h"
#include "qemu/units.h"
#include "hw/core/clock.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-properties-system.h"
#include "hw/core/sysbus.h"
#include "hw/net/artinchip_gmac.h"
#include "hw/net/mii.h"
#include "migration/vmstate.h"
#include "net/checksum.h"
#include "net/eth.h"
#include "net/net.h"
#include "system/address-spaces.h"
#include "system/dma.h"
#include "trace.h"

#define MAC_CONFIG      0x00
#define DMA_CONFIG      0x04
#define DMA_STATUS      0x0c
#define DMA_IEN         0x10
#define MAC_TX          0x1c
#define MAC_RX          0x20
#define DMA_TX          0x24
#define DMA_RX          0x28
#define MAC_FLOW        0x34
#define MAC_VLAN        0x38
#define MAC_VLAN_S_TAG  BIT(19)
#define MAC_VLAN_OVERRIDE BIT(18)
#define MAC_VLAN_MASK   0x000fffff
#define MAC_VLAN_FILTER 0x3c
#define VLAN_FILTER_HASH BIT(19)
#define VLAN_FILTER_S_TAG BIT(18)
#define VLAN_FILTER_INVERSE BIT(17)
#define VLAN_FILTER_VID BIT(16)
#define VLAN_FILTER_MASK 0x000fffff
#define MAC_FILTER      0x40
#define MAC_HASH_HIGH   0x44
#define MAC_HASH_LOW    0x48
#define MAC_ADDR_HIGH   0x50
#define MAC_ADDR_LOW    0x54
#define MAC_ADDR_COUNT  8
#define MAC_ADDR_ENABLE BIT(31)
#define MAC_ADDR_SOURCE BIT(30)
#define FILTER_ALL      BIT(31)
#define FILTER_VLAN     BIT(16)
#define FILTER_HASH_OR_PERFECT BIT(10)
#define FILTER_SOURCE   BIT(9)
#define FILTER_INV_SRC  BIT(8)
#define FILTER_NO_BCAST BIT(5)
#define FILTER_ALL_MCAST BIT(4)
#define FILTER_INV_DST  BIT(3)
#define FILTER_HASH_MCAST BIT(2)
#define FILTER_HASH_UCAST BIT(1)
#define FILTER_PROMISC  BIT(0)
#define MII_COMMAND     0x90
#define MII_DATA        0x94
#define TX_BASE         0xb0
#define RX_BASE         0xb4
#define MAC_VERSION     0xffc

#define DMA_ATDS        BIT(9)
#define DMA_START       BIT(0)
#define DMA_TX_FLUSH    BIT(4)
#define DMA_TX_POLL     BIT(7)
#define DMA_TI          BIT(0)
#define DMA_RI          BIT(6)
#define DMA_RU          BIT(7)
#define DMA_FBI         BIT(13)
#define DMA_AIS         BIT(15)
#define DMA_NIS         BIT(16)
#define DESC_OWN        BIT(31)
#define DESC_ERROR      BIT(15)
#define TX_DESC_VLAN    BIT(7)
#define RX_DESC_VLAN    BIT(10)
#define RX_DESC_FIRST   BIT(9)
#define RX_DESC_LAST    BIT(8)
#define DESC_BUDGET     1024
#define FRAME_MAX       9216

enum GMACVlanOperation {
    GMAC_VLAN_NONE,
    GMAC_VLAN_REMOVE,
    GMAC_VLAN_INSERT,
    GMAC_VLAN_REPLACE,
};

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipGMAC, ARTINCHIP_GMAC)

struct ArtInChipGMAC {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    Clock *clock;
    qemu_irq irq;
    NICConf conf;
    NICState *nic;
    uint32_t version;
    bool enhanced_descriptors;
    uint8_t phy_addr;
    uint16_t phy_control;
    uint16_t phy_adv;
    uint16_t phy_page;
    uint32_t regs[(RX_BASE + 4) / 4];
    uint32_t tx_desc;
    uint32_t rx_desc;
    uint32_t tx_len;
    uint8_t tx_checksum;
    uint8_t tx_vlan;
    bool tx_active;
    uint8_t tx_frame[FRAME_MAX];
};

static const MemTxAttrs gmac_dma_attrs = { .memory = true };

static void gmac_update_irq(ArtInChipGMAC *s)
{
    uint32_t pending = s->regs[DMA_STATUS / 4] & s->regs[DMA_IEN / 4];

    qemu_set_irq(s->irq, clock_is_enabled(s->clock) &&
                 (((pending & DMA_NIS) && (pending & (DMA_TI | DMA_RI))) ||
                  ((pending & DMA_AIS) && (pending & (DMA_RU | DMA_FBI)))));
}

static void gmac_raise(ArtInChipGMAC *s, uint32_t events)
{
    s->regs[DMA_STATUS / 4] |= events |
        (events & (DMA_TI | DMA_RI) ? DMA_NIS : DMA_AIS);
    gmac_update_irq(s);
}

static bool gmac_link_up(ArtInChipGMAC *s)
{
    NetClientState *nc = s->nic ? qemu_get_queue(s->nic) : NULL;

    return nc && nc->peer && !nc->link_down &&
           !(s->phy_control & (MII_BMCR_PDOWN | MII_BMCR_ISOLATE));
}

static void gmac_phy_reset(ArtInChipGMAC *s)
{
    s->phy_control = MII_BMCR_AUTOEN | MII_BMCR_SPEED100 | MII_BMCR_FD;
    s->phy_adv = MII_ANAR_CSMACD | MII_ANAR_10 | MII_ANAR_10FD |
                 MII_ANAR_TX | MII_ANAR_TXFD;
    s->phy_page = 0;
}

static uint16_t gmac_phy_read(ArtInChipGMAC *s, unsigned reg)
{
    switch (reg) {
    case MII_BMCR:
        return s->phy_control;
    case MII_BMSR:
        return MII_BMSR_EXTCAP | MII_BMSR_AUTONEG | MII_BMSR_10T_HD |
               MII_BMSR_10T_FD | MII_BMSR_100TX_HD | MII_BMSR_100TX_FD |
               (gmac_link_up(s) ? MII_BMSR_LINK_ST |
                (s->phy_control & MII_BMCR_AUTOEN ? MII_BMSR_AN_COMP : 0) : 0);
    case MII_PHYID1:
        return 0x001c;
    case MII_PHYID2:
        return 0xc816;
    case MII_ANAR:
        return s->phy_adv;
    case MII_ANLPAR:
        return gmac_link_up(s) ?
            MII_ANLPAR_ACK | MII_ANLPAR_CSMACD | MII_ANLPAR_TXFD |
            MII_ANLPAR_TX | MII_ANLPAR_10FD | MII_ANLPAR_10 : 0;
    case 31:
        return s->phy_page;
    default:
        return 0;
    }
}

static void gmac_phy_write(ArtInChipGMAC *s, unsigned reg, uint16_t value)
{
    switch (reg) {
    case MII_BMCR:
        if (value & MII_BMCR_RESET) {
            gmac_phy_reset(s);
        } else {
            s->phy_control = value & (MII_BMCR_SPEED100 | MII_BMCR_AUTOEN |
                MII_BMCR_PDOWN | MII_BMCR_ISOLATE | MII_BMCR_FD);
        }
        break;
    case MII_ANAR:
        s->phy_adv = value & 0x0dff;
        break;
    case 31:
        s->phy_page = value;
        break;
    }
}

static bool gmac_dma_range(uint32_t addr, size_t len)
{
    return (uint64_t)addr + len <= UINT64_C(0x100000000);
}

static bool gmac_dma_read(uint32_t addr, void *buf, size_t len)
{
    return gmac_dma_range(addr, len) &&
        dma_memory_read(&address_space_memory, addr, buf, len,
                        gmac_dma_attrs) == MEMTX_OK;
}

static bool gmac_dma_write(uint32_t addr, const void *buf, size_t len)
{
    return gmac_dma_range(addr, len) &&
        dma_memory_write(&address_space_memory, addr, buf, len,
                         gmac_dma_attrs) == MEMTX_OK;
}

static uint32_t gmac_next_desc(uint32_t addr, unsigned stride, uint32_t base,
                               uint32_t next, bool chained, bool end)
{
    if (chained) {
        return next & ~3U;
    }
    if (end) {
        return base;
    }
    return addr <= UINT32_MAX - stride ? addr + stride : 0;
}

static unsigned gmac_desc_stride(const ArtInChipGMAC *s)
{
    uint32_t config = s->regs[DMA_CONFIG / 4];

    return ((config & DMA_ATDS ? 8 : 4) + extract32(config, 4, 5)) * 4;
}

static bool gmac_vlan_tagged(const ArtInChipGMAC *s, const uint8_t *buf,
                             size_t len)
{
    uint32_t vlan_filter = s->regs[MAC_VLAN_FILTER / 4];
    uint16_t type;

    if (len < ETH_HLEN + sizeof(struct vlan_header)) {
        return false;
    }
    type = lduw_be_p(buf + offsetof(struct eth_header, h_proto));
    return type == ETH_P_VLAN ||
           ((vlan_filter & VLAN_FILTER_S_TAG) && type == ETH_P_DVLAN);
}

static unsigned gmac_tx_vlan_frame(const ArtInChipGMAC *s, uint8_t *frame)
{
    const unsigned proto = offsetof(struct eth_header, h_proto);
    uint32_t ctrl = s->regs[MAC_VLAN / 4];
    unsigned operation = ctrl & MAC_VLAN_OVERRIDE ? extract32(ctrl, 16, 2) :
                         s->tx_vlan;
    unsigned add = 0, remove = 0;

    switch (operation) {
    case GMAC_VLAN_REPLACE:
    case GMAC_VLAN_REMOVE:
        if (!gmac_vlan_tagged(s, s->tx_frame, s->tx_len)) {
            return 0;
        }
        remove = sizeof(struct vlan_header);
        add = operation == GMAC_VLAN_REPLACE ? remove : 0;
        break;
    case GMAC_VLAN_INSERT:
        add = sizeof(struct vlan_header);
        break;
    default:
        return 0;
    }

    memcpy(frame, s->tx_frame, proto);
    if (add) {
        stw_be_p(frame + proto, ctrl & MAC_VLAN_S_TAG ? ETH_P_DVLAN :
                 ETH_P_VLAN);
        stw_be_p(frame + proto + sizeof(uint16_t), ctrl);
    }
    memcpy(frame + proto + add, s->tx_frame + proto + remove,
           s->tx_len - proto - remove);
    return s->tx_len + add - remove;
}

static void gmac_transmit(ArtInChipGMAC *s)
{
    uint8_t vlan_frame[FRAME_MAX + sizeof(struct vlan_header)];
    bool enhanced = s->enhanced_descriptors ||
                    (s->regs[DMA_CONFIG / 4] & DMA_ATDS);

    if (!(s->regs[MAC_TX / 4] & 1) || !(s->regs[DMA_TX / 4] & DMA_START)) {
        return;
    }

    for (unsigned count = 0; count < DESC_BUDGET && s->tx_desc; count++) {
        uint32_t desc[4];
        uint32_t addr = s->tx_desc;
        uint32_t status, lengths, control, buffer, next;
        unsigned len1, len2, checksum;
        bool first, last, chained, end, interrupt, valid;
        uint8_t *frame = s->tx_frame;
        unsigned frame_len;

        if (!gmac_dma_read(addr, desc, sizeof(desc))) {
            gmac_raise(s, DMA_FBI);
            return;
        }
        status = le32_to_cpu(desc[0]);
        if (!(status & DESC_OWN)) {
            return;
        }
        lengths = le32_to_cpu(desc[1]);
        buffer = le32_to_cpu(desc[2]);
        next = le32_to_cpu(desc[3]);
        control = enhanced ? status : lengths;
        len1 = extract32(lengths, 0, enhanced ? 13 : 11);
        len2 = extract32(lengths, enhanced ? 16 : 11, enhanced ? 13 : 11);
        chained = control & BIT(enhanced ? 20 : 24);
        end = control & BIT(enhanced ? 21 : 25);
        checksum = extract32(control, enhanced ? 22 : 27, 2);
        first = control & BIT(enhanced ? 28 : 29);
        last = control & BIT(enhanced ? 29 : 30);
        interrupt = control & BIT(enhanced ? 30 : 31);
        if (chained) {
            len2 = 0;
        }
        if (first) {
            s->tx_len = 0;
            s->tx_checksum = checksum;
            s->tx_vlan = enhanced ? extract32(control, 18, 2) : GMAC_VLAN_NONE;
            s->tx_active = true;
        }
        valid = s->tx_active && len1 + len2 <= FRAME_MAX - s->tx_len;
        if (valid &&
            ((len1 && !gmac_dma_read(buffer, s->tx_frame + s->tx_len, len1)) ||
             (len2 && !gmac_dma_read(next, s->tx_frame + s->tx_len + len1,
                                     len2)))) {
            gmac_raise(s, DMA_FBI);
            return;
        }
        if (valid) {
            s->tx_len += len1 + len2;
        }
        valid = valid && (!last || s->tx_len >= ETH_HLEN);
        frame_len = s->tx_len;
        status &= enhanced ? MAKE_64BIT_MASK(20, 11) : 0;
        if (!valid || (last && !gmac_link_up(s))) {
            status |= DESC_ERROR;
        } else if (last) {
            unsigned vlan_len = gmac_tx_vlan_frame(s, vlan_frame);

            if (vlan_len) {
                frame = vlan_frame;
                frame_len = vlan_len;
            }
            if (gmac_vlan_tagged(s, frame, frame_len)) {
                status |= TX_DESC_VLAN;
            }
        }
        desc[0] = cpu_to_le32(status);
        if (!gmac_dma_write(addr, desc, sizeof(desc[0]))) {
            gmac_raise(s, DMA_FBI);
            return;
        }
        s->tx_desc = gmac_next_desc(addr, gmac_desc_stride(s),
                                    s->regs[TX_BASE / 4], next, chained, end);
        if (valid && last && gmac_link_up(s)) {
            if (s->tx_checksum) {
                net_checksum_calculate(frame, frame_len,
                    s->tx_checksum == 1 ? CSUM_IP : CSUM_ALL);
            }
            qemu_send_packet(qemu_get_queue(s->nic), frame, frame_len);
            trace_artinchip_gmac_packet(true, addr, frame_len);
        }
        if (!valid || last) {
            s->tx_active = false;
            s->tx_len = 0;
        }
        if (interrupt) {
            gmac_raise(s, DMA_TI);
        }
    }
}

static bool gmac_can_receive(NetClientState *nc)
{
    ArtInChipGMAC *s = qemu_get_nic_opaque(nc);

    return clock_is_enabled(s->clock) && gmac_link_up(s) && s->rx_desc &&
           (s->regs[MAC_RX / 4] & 1) && (s->regs[DMA_RX / 4] & DMA_START);
}

static bool gmac_address_match(const ArtInChipGMAC *s, const uint8_t *addr,
                               bool source)
{
    uint32_t addr_low = ldl_le_p(addr);
    uint16_t addr_high = lduw_le_p(addr + 4);

    for (unsigned slot = source; slot < MAC_ADDR_COUNT; slot++) {
        uint32_t high = s->regs[MAC_ADDR_HIGH / 4 + 2 * slot];
        uint32_t low = s->regs[MAC_ADDR_LOW / 4 + 2 * slot];

        if (slot && (!(high & MAC_ADDR_ENABLE) ||
                     !!(high & MAC_ADDR_SOURCE) != source)) {
            continue;
        }
        if (low == addr_low && (uint16_t)high == addr_high) {
            return true;
        }
    }
    return false;
}

static bool gmac_accept(const ArtInChipGMAC *s, const uint8_t *buf)
{
    uint32_t filter = s->regs[MAC_FILTER / 4];
    bool multicast = is_multicast_ether_addr(buf);

    if (filter & (FILTER_ALL | FILTER_PROMISC)) {
        return true;
    }
    if ((filter & FILTER_SOURCE) &&
        gmac_address_match(s, buf + ETH_ALEN, true) ==
        !!(filter & FILTER_INV_SRC)) {
        return false;
    }
    if (is_broadcast_ether_addr(buf)) {
        return !(filter & FILTER_NO_BCAST);
    }
    if (multicast && (filter & FILTER_ALL_MCAST)) {
        return true;
    }
    if (filter & (multicast ? FILTER_HASH_MCAST : FILTER_HASH_UCAST)) {
        uint32_t hash = ~net_crc32(buf, ETH_ALEN) >> 26;
        unsigned reg = hash >= 32 ? MAC_HASH_HIGH : MAC_HASH_LOW;

        if (s->regs[reg / 4] & BIT(hash % 32)) {
            return true;
        }
        if (!(filter & FILTER_HASH_OR_PERFECT)) {
            return false;
        }
    }
    return gmac_address_match(s, buf, false) != !!(filter & FILTER_INV_DST);
}

static bool gmac_vlan_accept(const ArtInChipGMAC *s, const uint8_t *buf)
{
    uint32_t vlan_filter = s->regs[MAC_VLAN_FILTER / 4];
    uint16_t mask = vlan_filter & VLAN_FILTER_VID ? VLAN_VID_MASK : UINT16_MAX;
    uint16_t tag = lduw_be_p(buf + ETH_HLEN);
    bool match = (tag & mask) == (vlan_filter & mask);

    return !(s->regs[MAC_FILTER / 4] & FILTER_VLAN) ||
           (vlan_filter & VLAN_FILTER_HASH) ||
           (match != !!(vlan_filter & VLAN_FILTER_INVERSE));
}

static ssize_t gmac_receive(NetClientState *nc, const uint8_t *buf, size_t len)
{
    ArtInChipGMAC *s = qemu_get_nic_opaque(nc);
    bool alternate_size = s->regs[DMA_CONFIG / 4] & DMA_ATDS;
    bool enhanced = s->enhanced_descriptors || alternate_size;
    uint32_t desc[4], addr = s->rx_desc;
    uint32_t control, buffer, next, status;
    unsigned len1, len2;
    bool chained, end, tagged;

    if (!gmac_can_receive(nc)) {
        return 0;
    }
    if (len < ETH_HLEN || len > FRAME_MAX || !gmac_accept(s, buf)) {
        return len;
    }
    tagged = gmac_vlan_tagged(s, buf, len);
    if (tagged && !gmac_vlan_accept(s, buf)) {
        return len;
    }
    if (!gmac_dma_read(addr, desc, sizeof(desc))) {
        gmac_raise(s, DMA_FBI);
        return len;
    }
    if (!(le32_to_cpu(desc[0]) & DESC_OWN)) {
        gmac_raise(s, DMA_RU);
        return len;
    }
    control = le32_to_cpu(desc[1]);
    buffer = le32_to_cpu(desc[2]);
    next = le32_to_cpu(desc[3]);
    chained = control & BIT(enhanced ? 14 : 24);
    end = control & BIT(enhanced ? 15 : 25);
    len1 = MIN(len, extract32(control, 0, enhanced ? 13 : 11));
    len2 = chained ? 0 : extract32(control, enhanced ? 16 : 11,
                                    enhanced ? 13 : 11);
    status = RX_DESC_FIRST | RX_DESC_LAST;
    if (len - len1 > len2) {
        status |= DESC_ERROR | BIT(14);
    } else if ((len1 && !gmac_dma_write(buffer, buf, len1)) ||
               (len > len1 && !gmac_dma_write(next, buf + len1, len - len1))) {
        gmac_raise(s, DMA_FBI);
        return len;
    } else {
        status |= len << 16;
        if (tagged) {
            status |= RX_DESC_VLAN;
        }
        if (lduw_be_p(buf + 12) >= 1536) {
            status |= BIT(5);
        }
    }
    if (alternate_size) {
        uint32_t extended[4] = {};

        if (!gmac_dma_range(addr, 32) ||
            !gmac_dma_write(addr + 16, extended, sizeof(extended))) {
            gmac_raise(s, DMA_FBI);
            return len;
        }
    }
    desc[0] = cpu_to_le32(status);
    if (!gmac_dma_write(addr, desc, sizeof(desc[0]))) {
        gmac_raise(s, DMA_FBI);
        return len;
    }
    s->rx_desc = gmac_next_desc(addr, gmac_desc_stride(s),
                                s->regs[RX_BASE / 4], next, chained, end);
    if (!(status & DESC_ERROR)) {
        trace_artinchip_gmac_packet(false, addr, len);
    }
    if (!(control & BIT(31))) {
        gmac_raise(s, DMA_RI);
    }
    return len;
}

static NetClientInfo gmac_net_info = {
    .type = NET_CLIENT_DRIVER_NIC,
    .size = sizeof(NICState),
    .can_receive = gmac_can_receive,
    .receive = gmac_receive,
};

static void gmac_mac_reset(ArtInChipGMAC *s)
{
    memset(s->regs, 0, sizeof(s->regs));
    s->regs[MAC_ADDR_LOW / 4] = ldl_le_p(s->conf.macaddr.a);
    s->regs[MAC_ADDR_HIGH / 4] = lduw_le_p(s->conf.macaddr.a + 4);
    s->tx_desc = 0;
    s->rx_desc = 0;
    s->tx_len = 0;
    s->tx_active = false;
    s->tx_checksum = 0;
    s->tx_vlan = GMAC_VLAN_NONE;
    memset(s->tx_frame, 0, sizeof(s->tx_frame));
    gmac_update_irq(s);
}

static uint64_t gmac_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipGMAC *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return 0;
    }
    if (offset == MAC_VERSION) {
        return s->version;
    }
    if (offset <= RX_BASE) {
        return s->regs[offset / 4];
    }
    return 0;
}

static void gmac_write(void *opaque, hwaddr offset, uint64_t value,
                       unsigned size)
{
    ArtInChipGMAC *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    switch (offset) {
    case MAC_CONFIG:
        if (value & BIT(0)) {
            gmac_mac_reset(s);
        } else {
            s->regs[offset / 4] = value;
        }
        break;
    case MII_COMMAND: {
        unsigned phy = extract32(value, 11, 5);
        unsigned reg = extract32(value, 6, 5);

        if (value & BIT(0)) {
            if (!(value & BIT(1))) {
                s->regs[MII_DATA / 4] = phy == s->phy_addr ?
                    gmac_phy_read(s, reg) : 0xffff;
            } else if (phy == s->phy_addr) {
                gmac_phy_write(s, reg, s->regs[MII_DATA / 4]);
            }
            trace_artinchip_gmac_mdio(!!(value & BIT(1)), phy, reg,
                                      s->regs[MII_DATA / 4]);
        }
        s->regs[offset / 4] = value & 0xfffe;
        break;
    }
    case MII_DATA:
        s->regs[offset / 4] = value & 0xffff;
        break;
    case DMA_STATUS:
        s->regs[offset / 4] &= ~(value & 0x1ffff);
        gmac_update_irq(s);
        break;
    case DMA_IEN:
        s->regs[offset / 4] = value & 0x1ffff;
        gmac_update_irq(s);
        break;
    case MAC_VLAN:
        s->regs[offset / 4] = value & MAC_VLAN_MASK;
        break;
    case MAC_VLAN_FILTER:
        if (value & VLAN_FILTER_HASH) {
            qemu_log_mask(LOG_UNIMP, "%s: VLAN hash filtering\n",
                          TYPE_ARTINCHIP_GMAC);
        }
        s->regs[offset / 4] = value & VLAN_FILTER_MASK;
        break;
    case TX_BASE:
        s->tx_desc = value & ~3U;
        s->regs[offset / 4] = s->tx_desc;
        s->tx_len = 0;
        s->tx_active = false;
        break;
    case RX_BASE:
        s->rx_desc = value & ~3U;
        s->regs[offset / 4] = s->rx_desc;
        break;
    case DMA_TX: {
        bool was_running = s->regs[offset / 4] & DMA_START;

        s->regs[offset / 4] = value & ~(DMA_TX_FLUSH | DMA_TX_POLL);
        if (value & DMA_TX_FLUSH) {
            s->tx_len = 0;
            s->tx_active = false;
        }
        if ((value & DMA_TX_POLL) || (!was_running && (value & DMA_START))) {
            gmac_transmit(s);
        }
        break;
    }
    case MAC_RX:
    case DMA_RX:
        s->regs[offset / 4] = value;
        if (s->nic && gmac_can_receive(qemu_get_queue(s->nic))) {
            qemu_flush_queued_packets(qemu_get_queue(s->nic));
        }
        break;
    case DMA_CONFIG:
    case MAC_TX:
    case MAC_FILTER:
    case MAC_FLOW:
    case MAC_HASH_HIGH:
    case MAC_HASH_LOW:
    case MAC_ADDR_HIGH ... MAC_ADDR_LOW + (MAC_ADDR_COUNT - 1) * 8:
        s->regs[offset / 4] = value;
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: write at 0x%" HWADDR_PRIx "\n",
                      TYPE_ARTINCHIP_GMAC, offset);
    }
}

static const MemoryRegionOps gmac_ops = {
    .read = gmac_read,
    .write = gmac_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void gmac_clock_changed(void *opaque, ClockEvent event)
{
    gmac_update_irq(opaque);
}

static void gmac_reset_in(void *opaque, int index, int level)
{
    if (level) {
        gmac_mac_reset(opaque);
    }
}

static void gmac_reset_hold(Object *obj, ResetType type)
{
    ArtInChipGMAC *s = ARTINCHIP_GMAC(obj);

    gmac_phy_reset(s);
    gmac_mac_reset(s);
}

static void gmac_init(Object *obj)
{
    ArtInChipGMAC *s = ARTINCHIP_GMAC(obj);

    s->clock = qdev_init_clock_in(DEVICE(obj), "clock", gmac_clock_changed, s,
                                  ClockUpdate);
    qdev_init_gpio_in_named(DEVICE(obj), gmac_reset_in, "reset", 1);
    memory_region_init_io(&s->iomem, obj, &gmac_ops, s, TYPE_ARTINCHIP_GMAC,
                          64 * KiB);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
}

static void gmac_realize(DeviceState *dev, Error **errp)
{
    ArtInChipGMAC *s = ARTINCHIP_GMAC(dev);

    if (s->phy_addr >= 32) {
        return;
    }
    qemu_macaddr_default_if_unset(&s->conf.macaddr);
    s->nic = qemu_new_nic(&gmac_net_info, &s->conf, TYPE_ARTINCHIP_GMAC,
                          dev->id, &dev->mem_reentrancy_guard, s);
    qemu_format_nic_info_str(qemu_get_queue(s->nic), s->conf.macaddr.a);
}

static void gmac_unrealize(DeviceState *dev)
{
    ArtInChipGMAC *s = ARTINCHIP_GMAC(dev);

    if (s->nic) {
        qemu_del_nic(s->nic);
        s->nic = NULL;
    }
}

static int gmac_post_load(void *opaque, int version)
{
    ArtInChipGMAC *s = opaque;

    if (version < 2) {
        s->tx_vlan = GMAC_VLAN_NONE;
    }
    if (s->tx_len > FRAME_MAX || s->tx_checksum > 3 ||
        s->tx_vlan > GMAC_VLAN_REPLACE ||
        ((s->tx_desc | s->rx_desc) & 3)) {
        return -EINVAL;
    }
    gmac_update_irq(s);
    return 0;
}

static const VMStateDescription vmstate_gmac = {
    .name = TYPE_ARTINCHIP_GMAC,
    .version_id = 2,
    .minimum_version_id = 1,
    .post_load = gmac_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_CLOCK(clock, ArtInChipGMAC),
        VMSTATE_UINT16(phy_control, ArtInChipGMAC),
        VMSTATE_UINT16(phy_adv, ArtInChipGMAC),
        VMSTATE_UINT16(phy_page, ArtInChipGMAC),
        VMSTATE_UINT32_ARRAY(regs, ArtInChipGMAC, (RX_BASE + 4) / 4),
        VMSTATE_UINT32(tx_desc, ArtInChipGMAC),
        VMSTATE_UINT32(rx_desc, ArtInChipGMAC),
        VMSTATE_UINT32(tx_len, ArtInChipGMAC),
        VMSTATE_UINT8(tx_checksum, ArtInChipGMAC),
        VMSTATE_BOOL(tx_active, ArtInChipGMAC),
        VMSTATE_UINT8_ARRAY(tx_frame, ArtInChipGMAC, FRAME_MAX),
        VMSTATE_UINT8_V(tx_vlan, ArtInChipGMAC, 2),
        VMSTATE_END_OF_LIST()
    },
};

static const Property gmac_properties[] = {
    DEFINE_NIC_PROPERTIES(ArtInChipGMAC, conf),
    DEFINE_PROP_UINT32("version", ArtInChipGMAC, version, 0),
    DEFINE_PROP_BOOL("enhanced-descriptors", ArtInChipGMAC,
                     enhanced_descriptors, false),
    DEFINE_PROP_UINT8("phy-addr", ArtInChipGMAC, phy_addr, UINT8_MAX),
};

static void gmac_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = gmac_realize;
    dc->unrealize = gmac_unrealize;
    dc->vmsd = &vmstate_gmac;
    dc->user_creatable = false;
    device_class_set_props(dc, gmac_properties);
    RESETTABLE_CLASS(klass)->phases.hold = gmac_reset_hold;
}

static const TypeInfo gmac_info = {
    .name = TYPE_ARTINCHIP_GMAC,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ArtInChipGMAC),
    .instance_init = gmac_init,
    .class_init = gmac_class_init,
};

static void gmac_register_types(void)
{
    type_register_static(&gmac_info);
}

type_init(gmac_register_types)
