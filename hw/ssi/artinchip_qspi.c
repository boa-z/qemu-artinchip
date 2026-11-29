/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/core/clock.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/ssi/artinchip_qspi.h"
#include "hw/ssi/ssi.h"
#include "migration/vmstate.h"
#include "qemu/fifo8.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "trace.h"

#define QSPI_VER       0x000
#define QSPI_CFG       0x004
#define QSPI_TCFG      0x008
#define QSPI_ICR       0x010
#define QSPI_ISTS      0x014
#define QSPI_FCTL      0x018
#define QSPI_FSTS      0x01c
#define QSPI_CCFG      0x024
#define QSPI_TBC       0x030
#define QSPI_TWC       0x034
#define QSPI_TMC       0x038
#define QSPI_BMTC      0x040
#define QSPI_DCR       0x088

#define CFG_ENABLE     BIT(0)
#define CFG_MASTER     BIT(1)
#define CFG_PAUSE      BIT(7)
#define CFG_RESET      BIT(31)
#define TCFG_CS_LOW    BIT(2)
#define TCFG_CS_SW     BIT(6)
#define TCFG_CS_LEVEL  BIT(7)
#define TCFG_DISCARD   BIT(8)
#define TCFG_DUMMY_FF  BIT(9)
#define TCFG_LSB       BIT(12)
#define TCFG_START     BIT(31)
#define FCTL_RX_DMA    BIT(8)
#define FCTL_TX_DMA    BIT(24)
#define TMC_DUAL       BIT(28)
#define TMC_QUAD       BIT(29)
#define IRQ_RX_READY   BIT(0)
#define IRQ_RX_EMPTY   BIT(1)
#define IRQ_RX_FULL    BIT(2)
#define IRQ_TX_READY   BIT(4)
#define IRQ_TX_EMPTY   BIT(5)
#define IRQ_TX_FULL    BIT(6)
#define IRQ_RX_OVERRUN BIT(8)
#define IRQ_RX_UNDERRUN BIT(9)
#define IRQ_TX_OVERRUN BIT(10)
#define IRQ_DONE       BIT(12)
#define IRQ_CS_IDLE    BIT(13)
#define IRQ_MASK       0x3f77
#define COUNT_MASK     0xffffff
#define FIFO_DEPTH     64
#define NUM_CS         4

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipQSPIState, ARTINCHIP_QSPI)

struct ArtInChipQSPIState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    SSIBus *ssi;
    char *bus_name;
    Clock *clock;
    qemu_irq irq;
    qemu_irq rx_request;
    qemu_irq tx_request;
    QEMUTimer *timer;
    Fifo8 tx;
    Fifo8 rx;
    bool bus_enabled;
    bool cs_active;
    bool irq_level;
    uint32_t cfg;
    uint32_t tcfg;
    uint32_t icr;
    uint32_t ists;
    uint32_t fctl;
    uint32_t ccfg;
    uint32_t tbc;
    uint32_t twc;
    uint32_t tmc;
    uint32_t bmtc;
    uint32_t dcr;
    uint32_t remaining;
    uint32_t tx_remaining;
    uint8_t dummy_remaining;
};

static void artinchip_qspi_update_irq(ArtInChipQSPIState *s)
{
    bool level = s->bus_enabled && (s->ists & s->icr);

    if (s->irq_level != level) {
        s->irq_level = level;
        qemu_set_irq(s->irq, level);
    }
}

static uint32_t artinchip_qspi_fifo_levels(ArtInChipQSPIState *s)
{
    unsigned rx = fifo8_num_used(&s->rx);
    unsigned tx = fifo8_num_used(&s->tx);

    return (rx ? IRQ_RX_READY : IRQ_RX_EMPTY) |
           (rx == FIFO_DEPTH ? IRQ_RX_FULL : 0) |
           (tx <= extract32(s->fctl, 16, 8) ? IRQ_TX_READY : 0) |
           (tx == 0 ? IRQ_TX_EMPTY : 0) |
           (tx == FIFO_DEPTH ? IRQ_TX_FULL : 0);
}

static void artinchip_qspi_update_requests(ArtInChipQSPIState *s)
{
    bool enabled = s->bus_enabled && clock_is_enabled(s->clock) &&
                   (s->cfg & CFG_ENABLE);
    unsigned rx = fifo8_num_used(&s->rx);
    unsigned tx = fifo8_num_used(&s->tx);

    qemu_set_irq(s->rx_request, enabled && (s->fctl & FCTL_RX_DMA) &&
                 rx && (rx > extract32(s->fctl, 0, 8) || !s->remaining));
    qemu_set_irq(s->tx_request, enabled && (s->fctl & FCTL_TX_DMA) &&
                 tx < MIN(extract32(s->fctl, 16, 8), FIFO_DEPTH));
}

static void artinchip_qspi_update_cs(ArtInChipQSPIState *s)
{
    unsigned cs = extract32(s->tcfg, 4, 2);
    bool active = false;

    if (s->cfg & CFG_ENABLE) {
        active = s->tcfg & TCFG_CS_SW ?
                 !!(s->tcfg & TCFG_CS_LEVEL) != !!(s->tcfg & TCFG_CS_LOW) :
                 s->remaining != 0;
    }
    if (s->cs_active && !active) {
        s->ists |= IRQ_CS_IDLE;
    }
    s->cs_active = active;

    for (unsigned index = 0; index < NUM_CS; index++) {
        DeviceState *dev = ssi_get_cs(s->ssi, index);

        if (dev && object_property_find(OBJECT(dev), SSI_GPIO_CS "[0]")) {
            bool level = (active && index == cs) ^ !!(s->tcfg & TCFG_CS_LOW);

            qemu_set_irq(qdev_get_gpio_in_named(dev, SSI_GPIO_CS, 0), level);
        }
    }
}

static uint8_t artinchip_qspi_reverse(uint8_t value)
{
    value = ((value & 0x55) << 1) | ((value >> 1) & 0x55);
    value = ((value & 0x33) << 2) | ((value >> 2) & 0x33);
    return (value << 4) | (value >> 4);
}

static bool artinchip_qspi_discard_rx(ArtInChipQSPIState *s)
{
    bool tx = s->tx_remaining != 0;
    bool multiline = (s->tmc & (TMC_DUAL | TMC_QUAD)) != 0;
    uint32_t single_len = s->tmc & COUNT_MASK;

    return ((s->tcfg & TCFG_DISCARD) && (tx || s->dummy_remaining)) ||
           (tx && multiline && s->tbc - s->remaining >= single_len);
}

static bool artinchip_qspi_can_shift(ArtInChipQSPIState *s)
{
    return (!s->tx_remaining || !fifo8_is_empty(&s->tx)) &&
           (artinchip_qspi_discard_rx(s) ||
            !fifo8_is_full(&s->rx) || !(s->cfg & CFG_PAUSE));
}

static void artinchip_qspi_run(void *opaque)
{
    ArtInChipQSPIState *s = opaque;
    unsigned budget = FIFO_DEPTH * 2 + 15;

    timer_del(s->timer);
    if (!(s->bus_enabled && clock_is_enabled(s->clock) &&
          (s->cfg & CFG_ENABLE) && s->remaining)) {
        artinchip_qspi_update_irq(s);
        artinchip_qspi_update_requests(s);
        return;
    }

    while (budget-- && s->remaining && artinchip_qspi_can_shift(s)) {
        uint32_t old_levels = artinchip_qspi_fifo_levels(s);
        bool discard = artinchip_qspi_discard_rx(s);
        uint8_t tx = s->tcfg & TCFG_DUMMY_FF ? 0xff : 0;
        uint8_t rx;

        if (s->tx_remaining) {
            tx = fifo8_pop(&s->tx);
            s->tx_remaining--;
        } else if (s->dummy_remaining) {
            s->dummy_remaining--;
        }
        if (s->tcfg & TCFG_LSB) {
            tx = artinchip_qspi_reverse(tx);
        }
        rx = ssi_transfer(s->ssi, tx);
        if (!discard) {
            if (fifo8_is_full(&s->rx)) {
                s->ists |= IRQ_RX_OVERRUN;
            } else {
                fifo8_push(&s->rx, s->tcfg & TCFG_LSB ?
                           artinchip_qspi_reverse(rx) : rx);
            }
        }
        s->ists |= artinchip_qspi_fifo_levels(s) & ~old_levels;
        s->remaining--;
    }
    if (!s->remaining) {
        trace_artinchip_qspi_done(s->bus_name);
        s->ists |= IRQ_DONE;
        artinchip_qspi_update_cs(s);
    } else if (artinchip_qspi_can_shift(s)) {
        timer_mod_ns(s->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                     SCALE_US);
    }
    artinchip_qspi_update_irq(s);
    artinchip_qspi_update_requests(s);
}

static void artinchip_qspi_clock_update(void *opaque, ClockEvent event)
{
    artinchip_qspi_run(opaque);
}

static void artinchip_qspi_bus_enable(void *opaque, int line, int level)
{
    ArtInChipQSPIState *s = opaque;

    s->bus_enabled = level;
    artinchip_qspi_run(s);
}

static uint64_t artinchip_qspi_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipQSPIState *s = opaque;
    uint32_t value = 0;
    uint32_t old_levels;

    if (!s->bus_enabled) {
        return 0;
    }
    switch (offset) {
    case QSPI_VER:
        return 0x00090001;
    case QSPI_CFG:
        return s->cfg;
    case QSPI_TCFG:
        return s->tcfg | (s->remaining ? TCFG_START : 0);
    case QSPI_ICR:
        return s->icr;
    case QSPI_ISTS:
        if (s->remaining && (s->fctl & (FCTL_RX_DMA | FCTL_TX_DMA))) {
            artinchip_qspi_update_requests(s);
        }
        return s->ists;
    case QSPI_FCTL:
        return s->fctl;
    case QSPI_FSTS:
        return fifo8_num_used(&s->tx) << 16 | fifo8_num_used(&s->rx);
    case QSPI_CCFG:
        return s->ccfg;
    case QSPI_TBC:
        return s->tbc;
    case QSPI_TWC:
        return s->twc;
    case QSPI_TMC:
        return s->tmc;
    case QSPI_BMTC:
        return s->bmtc;
    case QSPI_DCR:
        return s->dcr;
    case ARTINCHIP_QSPI_RXD:
        old_levels = artinchip_qspi_fifo_levels(s);
        for (unsigned index = 0; index < size; index++) {
            if (fifo8_is_empty(&s->rx)) {
                s->ists |= IRQ_RX_UNDERRUN;
                break;
            }
            value |= (uint32_t)fifo8_pop(&s->rx) << (8 * index);
        }
        s->ists |= artinchip_qspi_fifo_levels(s) & ~old_levels;
        artinchip_qspi_run(s);
        return value;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        return 0;
    }
}

static void artinchip_qspi_reset(Object *obj, ResetType type)
{
    ArtInChipQSPIState *s = ARTINCHIP_QSPI(obj);

    timer_del(s->timer);
    fifo8_reset(&s->rx);
    fifo8_reset(&s->tx);
    s->cfg = CFG_PAUSE;
    s->tcfg = 0x87;
    s->icr = 0;
    s->fctl = 0x00400001;
    s->ccfg = 2;
    s->tbc = 0;
    s->twc = 0;
    s->tmc = 0;
    s->bmtc = 0xa0;
    s->dcr = 0;
    s->remaining = 0;
    s->tx_remaining = 0;
    s->dummy_remaining = 0;
    artinchip_qspi_update_cs(s);
    s->ists = artinchip_qspi_fifo_levels(s);
    artinchip_qspi_update_irq(s);
    artinchip_qspi_update_requests(s);
}

static void artinchip_qspi_reset_input(void *opaque, int line, int level)
{
    if (level) {
        artinchip_qspi_reset(OBJECT(opaque), RESET_TYPE_COLD);
    }
}

static void artinchip_qspi_write(void *opaque, hwaddr offset, uint64_t value,
                                 unsigned size)
{
    ArtInChipQSPIState *s = opaque;
    uint32_t old_levels = artinchip_qspi_fifo_levels(s);

    if (!s->bus_enabled) {
        return;
    }
    switch (offset) {
    case QSPI_CFG:
        if (value & CFG_RESET) {
            artinchip_qspi_reset(OBJECT(s), RESET_TYPE_COLD);
        }
        s->cfg = value & (CFG_ENABLE | CFG_MASTER | CFG_PAUSE);
        artinchip_qspi_update_cs(s);
        break;
    case QSPI_TCFG:
        if (s->remaining) {
            return;
        }
        s->tcfg = value & 0x02007fff;
        if ((value & TCFG_START) && (s->cfg & CFG_ENABLE) &&
            (s->cfg & CFG_MASTER) && s->tbc) {
            if ((s->bmtc & 3) || (s->tcfg & BIT(25))) {
                qemu_log_mask(LOG_UNIMP, "%s: bit or 3-wire mode\n", __func__);
                break;
            }
            s->remaining = s->tbc;
            s->tx_remaining = MIN(s->remaining, s->twc);
            s->dummy_remaining = MIN(s->remaining - s->tx_remaining,
                                     extract32(s->tmc, 24, 4));
            trace_artinchip_qspi_start(s->bus_name, s->tbc, s->twc, s->tmc);
        }
        artinchip_qspi_update_cs(s);
        break;
    case QSPI_ICR:
        s->icr = value & IRQ_MASK;
        break;
    case QSPI_ISTS:
        s->ists &= ~(value & IRQ_MASK);
        break;
    case QSPI_FCTL:
        if (value & BIT(31)) {
            fifo8_reset(&s->tx);
        }
        if (value & BIT(15)) {
            fifo8_reset(&s->rx);
        }
        s->fctl = value & 0x01ff01ff;
        break;
    case QSPI_CCFG:
        s->ccfg = value & 0x1fff;
        break;
    case QSPI_TBC:
        s->tbc = value & COUNT_MASK;
        break;
    case QSPI_TWC:
        s->twc = value & COUNT_MASK;
        break;
    case QSPI_TMC:
        s->tmc = value & 0x3fffffff;
        break;
    case QSPI_BMTC:
        s->bmtc = value & 0x403f3fef;
        break;
    case QSPI_DCR:
        s->dcr = value & 0x1f;
        break;
    case ARTINCHIP_QSPI_TXD:
        for (unsigned index = 0; index < size; index++) {
            if (fifo8_is_full(&s->tx)) {
                s->ists |= IRQ_TX_OVERRUN;
                break;
            }
            fifo8_push(&s->tx, value >> (8 * index));
        }
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        return;
    }
    s->ists |= artinchip_qspi_fifo_levels(s) & ~old_levels;
    artinchip_qspi_run(s);
}

static bool artinchip_qspi_accepts(void *opaque, hwaddr offset, unsigned size,
                                  bool write, MemTxAttrs attrs)
{
    if (offset == ARTINCHIP_QSPI_TXD || offset == ARTINCHIP_QSPI_RXD) {
        return (write == (offset == ARTINCHIP_QSPI_TXD)) && size <= 4;
    }
    return size == 4;
}

static const MemoryRegionOps artinchip_qspi_ops = {
    .read = artinchip_qspi_read,
    .write = artinchip_qspi_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4,
               .accepts = artinchip_qspi_accepts },
    .impl = { .min_access_size = 1, .max_access_size = 4 },
};

static void artinchip_qspi_realize(DeviceState *dev, Error **errp)
{
    ArtInChipQSPIState *s = ARTINCHIP_QSPI(dev);

    s->ssi = ssi_create_bus(dev, s->bus_name);
}

static void artinchip_qspi_init(Object *obj)
{
    ArtInChipQSPIState *s = ARTINCHIP_QSPI(obj);
    DeviceState *dev = DEVICE(obj);

    fifo8_create(&s->tx, FIFO_DEPTH);
    fifo8_create(&s->rx, FIFO_DEPTH);
    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, artinchip_qspi_run, s);
    s->clock = qdev_init_clock_in(dev, "clock", artinchip_qspi_clock_update,
                                 s, ClockUpdate);
    qdev_init_gpio_in_named(dev, artinchip_qspi_bus_enable, "bus-enable", 1);
    qdev_init_gpio_in_named(dev, artinchip_qspi_reset_input, "reset", 1);
    qdev_init_gpio_out_named(dev, &s->rx_request, "rx-request", 1);
    qdev_init_gpio_out_named(dev, &s->tx_request, "tx-request", 1);
    memory_region_init_io(&s->mmio, obj, &artinchip_qspi_ops, s,
                          TYPE_ARTINCHIP_QSPI, 0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
}

static void artinchip_qspi_finalize(Object *obj)
{
    ArtInChipQSPIState *s = ARTINCHIP_QSPI(obj);

    timer_free(s->timer);
    fifo8_destroy(&s->tx);
    fifo8_destroy(&s->rx);
}

static int artinchip_qspi_post_load(void *opaque, int version_id)
{
    ArtInChipQSPIState *s = opaque;

    if (s->remaining > COUNT_MASK || s->tx_remaining > s->remaining ||
        s->dummy_remaining > 15 ||
        s->dummy_remaining > s->remaining - s->tx_remaining) {
        return -EINVAL;
    }
    s->irq_level = s->bus_enabled && (s->ists & s->icr);
    artinchip_qspi_update_requests(s);
    return 0;
}

static const VMStateDescription vmstate_artinchip_qspi = {
    .name = TYPE_ARTINCHIP_QSPI,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = artinchip_qspi_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_FIFO8(tx, ArtInChipQSPIState),
        VMSTATE_FIFO8(rx, ArtInChipQSPIState),
        VMSTATE_CLOCK(clock, ArtInChipQSPIState),
        VMSTATE_TIMER_PTR(timer, ArtInChipQSPIState),
        VMSTATE_BOOL(bus_enabled, ArtInChipQSPIState),
        VMSTATE_BOOL(cs_active, ArtInChipQSPIState),
        VMSTATE_UINT32(cfg, ArtInChipQSPIState),
        VMSTATE_UINT32(tcfg, ArtInChipQSPIState),
        VMSTATE_UINT32(icr, ArtInChipQSPIState),
        VMSTATE_UINT32(ists, ArtInChipQSPIState),
        VMSTATE_UINT32(fctl, ArtInChipQSPIState),
        VMSTATE_UINT32(ccfg, ArtInChipQSPIState),
        VMSTATE_UINT32(tbc, ArtInChipQSPIState),
        VMSTATE_UINT32(twc, ArtInChipQSPIState),
        VMSTATE_UINT32(tmc, ArtInChipQSPIState),
        VMSTATE_UINT32(bmtc, ArtInChipQSPIState),
        VMSTATE_UINT32(dcr, ArtInChipQSPIState),
        VMSTATE_UINT32(remaining, ArtInChipQSPIState),
        VMSTATE_UINT32(tx_remaining, ArtInChipQSPIState),
        VMSTATE_UINT8(dummy_remaining, ArtInChipQSPIState),
        VMSTATE_END_OF_LIST()
    },
};

static const Property artinchip_qspi_properties[] = {
    DEFINE_PROP_STRING("bus-name", ArtInChipQSPIState, bus_name),
};

static void artinchip_qspi_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = artinchip_qspi_realize;
    dc->vmsd = &vmstate_artinchip_qspi;
    dc->user_creatable = false;
    rc->phases.hold = artinchip_qspi_reset;
    device_class_set_props(dc, artinchip_qspi_properties);
}

static const TypeInfo artinchip_qspi_types[] = {
    {
        .name = TYPE_ARTINCHIP_QSPI,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipQSPIState),
        .instance_init = artinchip_qspi_init,
        .instance_finalize = artinchip_qspi_finalize,
        .class_init = artinchip_qspi_class_init,
    },
};

DEFINE_TYPES(artinchip_qspi_types)
