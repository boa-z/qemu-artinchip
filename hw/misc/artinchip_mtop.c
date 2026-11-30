#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "hw/core/irq.h"
#include "hw/core/ptimer.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/sysbus.h"
#include "hw/misc/artinchip_mtop.h"
#include "migration/vmstate.h"

#define MTOP_CTL 0x000
#define MTOP_PERIOD 0x004
#define MTOP_IRQ_CTL 0x008
#define MTOP_IRQ_STATUS 0x00c
#define MTOP_COUNTER_BASE 0x100
#define MTOP_PORT_STRIDE 0x20
#define MTOP_PORTS (6 * ARTINCHIP_MTOP_PORTS_PER_GROUP)
#define MTOP_VERSION 0xffc
#define MTOP_EN BIT(0)
#define MTOP_MODE BIT(28)
#define MTOP_TRIG BIT(29)
#define MTOP_UPDATE BIT(0)
#define MTOP_OVERFLOW BIT(1)

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipMTOP, ARTINCHIP_MTOP)

struct ArtInChipMTOP {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clock;
    ptimer_state *timer;
    qemu_irq irq;
    uint32_t ctl;
    uint32_t period;
    uint32_t irq_enable;
    uint32_t irq_status;
    uint32_t pending[MTOP_PORTS * 2];
    uint32_t sample[MTOP_PORTS * 2];
    bool axi_enabled;
    bool triggered;
};

static bool mtop_enabled(ArtInChipMTOP *s)
{
    return clock_is_enabled(s->clock) && s->axi_enabled && (s->ctl & MTOP_EN);
}

static void mtop_update_irq(ArtInChipMTOP *s)
{
    qemu_set_irq(s->irq, clock_is_enabled(s->clock) &&
                 (s->irq_enable & s->irq_status));
}

static void mtop_sample(void *opaque)
{
    ArtInChipMTOP *s = opaque;

    memcpy(s->sample, s->pending, sizeof(s->sample));
    memset(s->pending, 0, sizeof(s->pending));
    s->irq_status |= MTOP_UPDATE;
    mtop_update_irq(s);
}

void artinchip_mtop_account(void *opaque, unsigned port, bool write,
                            size_t bytes)
{
    ArtInChipMTOP *s = opaque;
    unsigned counter = port * 2 + !write;

    assert(port < MTOP_PORTS);
    if (mtop_enabled(s) && (!(s->ctl & MTOP_MODE) || s->triggered)) {
        if (bytes > UINT32_MAX - s->pending[counter]) {
            s->irq_status |= MTOP_OVERFLOW;
            mtop_update_irq(s);
        }
        s->pending[counter] += bytes;
    }
}

static void mtop_timer_update(ArtInChipMTOP *s, bool reload)
{
    ptimer_transaction_begin(s->timer);
    if (mtop_enabled(s) && !(s->ctl & MTOP_MODE)) {
        ptimer_set_period_from_clock(s->timer, s->clock, 1);
        ptimer_run(s->timer, 0);
    } else {
        ptimer_stop(s->timer);
    }
    if (reload) {
        ptimer_set_limit(s->timer, (uint64_t)s->period + 1, 1);
    }
    ptimer_transaction_commit(s->timer);
}

static void mtop_clock_changed(void *opaque, ClockEvent event)
{
    ArtInChipMTOP *s = opaque;

    mtop_timer_update(s, false);
    mtop_update_irq(s);
}

static void mtop_axi_enable(void *opaque, int index, int level)
{
    ArtInChipMTOP *s = opaque;

    if (s->axi_enabled != !!level) {
        s->axi_enabled = level;
        mtop_timer_update(s, false);
    }
}

static uint64_t mtop_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipMTOP *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return 0;
    }
    switch (offset) {
    case MTOP_CTL:
        return s->ctl;
    case MTOP_PERIOD:
        return s->period;
    case MTOP_IRQ_CTL:
        return s->irq_enable;
    case MTOP_IRQ_STATUS:
        return s->irq_status;
    case MTOP_VERSION:
        return 0x400;
    case MTOP_COUNTER_BASE ... MTOP_COUNTER_BASE +
                               MTOP_PORTS * MTOP_PORT_STRIDE - 1: {
        unsigned relative = offset - MTOP_COUNTER_BASE;
        unsigned port = relative / MTOP_PORT_STRIDE;
        unsigned reg = relative % MTOP_PORT_STRIDE;

        if (reg == 0 || reg == 4) {
            return s->sample[port * 2 + reg / 4];
        }
        break;
    }
    }
    qemu_log_mask(LOG_UNIMP, "artinchip-mtop: read at 0x%" HWADDR_PRIx "\n",
                  offset);
    return 0;
}

static void mtop_write(void *opaque, hwaddr offset, uint64_t value,
                       unsigned size)
{
    ArtInChipMTOP *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    switch (offset) {
    case MTOP_CTL: {
        uint32_t ctl = value & (MTOP_EN | MTOP_MODE);

        if (ctl != s->ctl) {
            s->ctl = ctl;
            s->triggered = false;
            memset(s->pending, 0, sizeof(s->pending));
            mtop_timer_update(s, true);
        }
        if (mtop_enabled(s) && (ctl & MTOP_MODE) && (value & MTOP_TRIG)) {
            if (s->triggered) {
                mtop_sample(s);
            }
            s->triggered = true;
        }
        break;
    }
    case MTOP_PERIOD:
        s->period = value;
        mtop_timer_update(s, true);
        break;
    case MTOP_IRQ_CTL:
        s->irq_enable = value & (MTOP_UPDATE | MTOP_OVERFLOW);
        mtop_update_irq(s);
        break;
    case MTOP_IRQ_STATUS:
        s->irq_status &= ~value;
        mtop_update_irq(s);
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "artinchip-mtop: write at 0x%" HWADDR_PRIx
                      "\n", offset);
        break;
    }
}

static const MemoryRegionOps mtop_ops = {
    .read = mtop_read,
    .write = mtop_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static void mtop_reset(Object *obj, ResetType type)
{
    ArtInChipMTOP *s = ARTINCHIP_MTOP(obj);

    s->ctl = 0;
    s->period = 0x05f510ff;
    s->irq_enable = 0;
    s->irq_status = 0;
    s->triggered = false;
    memset(s->pending, 0, sizeof(s->pending));
    memset(s->sample, 0, sizeof(s->sample));
    mtop_timer_update(s, true);
    mtop_update_irq(s);
}

static void mtop_reset_in(void *opaque, int index, int level)
{
    if (level) {
        device_cold_reset(DEVICE(opaque));
    }
}

static void mtop_init(Object *obj)
{
    ArtInChipMTOP *s = ARTINCHIP_MTOP(obj);
    DeviceState *dev = DEVICE(obj);

    s->timer = ptimer_init(mtop_sample, s, PTIMER_POLICY_NO_COUNTER_ROUND_DOWN);
    s->clock = qdev_init_clock_in(dev, "clock", mtop_clock_changed, s,
                                 ClockUpdate);
    qdev_init_gpio_in_named(dev, mtop_axi_enable, "axi-enable", 1);
    qdev_init_gpio_in_named(dev, mtop_reset_in, "reset", 1);
    memory_region_init_io(&s->mmio, obj, &mtop_ops, s, TYPE_ARTINCHIP_MTOP,
                          0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(dev), &s->irq);
}

static void mtop_finalize(Object *obj)
{
    ArtInChipMTOP *s = ARTINCHIP_MTOP(obj);

    ptimer_free(s->timer);
}

static int mtop_post_load(void *opaque, int version)
{
    mtop_update_irq(opaque);
    return 0;
}

static const VMStateDescription mtop_vmstate = {
    .name = TYPE_ARTINCHIP_MTOP,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = mtop_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(ctl, ArtInChipMTOP),
        VMSTATE_UINT32(period, ArtInChipMTOP),
        VMSTATE_UINT32(irq_enable, ArtInChipMTOP),
        VMSTATE_UINT32(irq_status, ArtInChipMTOP),
        VMSTATE_UINT32_ARRAY(pending, ArtInChipMTOP, MTOP_PORTS * 2),
        VMSTATE_UINT32_ARRAY(sample, ArtInChipMTOP, MTOP_PORTS * 2),
        VMSTATE_BOOL(axi_enabled, ArtInChipMTOP),
        VMSTATE_BOOL(triggered, ArtInChipMTOP),
        VMSTATE_PTIMER(timer, ArtInChipMTOP),
        VMSTATE_CLOCK(clock, ArtInChipMTOP),
        VMSTATE_END_OF_LIST()
    },
};

static void mtop_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->user_creatable = false;
    dc->vmsd = &mtop_vmstate;
    RESETTABLE_CLASS(klass)->phases.hold = mtop_reset;
}

static const TypeInfo mtop_types[] = {
    {
        .name = TYPE_ARTINCHIP_MTOP,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipMTOP),
        .instance_init = mtop_init,
        .instance_finalize = mtop_finalize,
        .class_init = mtop_class_init,
    },
};

DEFINE_TYPES(mtop_types)
