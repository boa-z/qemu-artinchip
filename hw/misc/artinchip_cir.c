#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/fifo8.h"
#include "qemu/timer.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/sysbus.h"
#include "hw/misc/artinchip_cir.h"
#include "migration/vmstate.h"

#define CIR_CONTROL       0x000
#define CIR_STATUS        0x004
#define CIR_IRQ_ENABLE    0x008
#define CIR_TX_STATUS     0x00c
#define CIR_RX_STATUS     0x010
#define CIR_RX_DIVIDER    0x014
#define CIR_RX_THRESHOLD  0x018
#define CIR_RX_CONFIG     0x01c
#define CIR_TX_CONFIG     0x020
#define CIR_TX_IDLE       0x024
#define CIR_CARRIER       0x02c
#define CIR_RX_DATA       0x030
#define CIR_TX_DATA       0x080
#define CIR_VERSION       0xffc
#define CIR_RX_CAPACITY   64
#define CIR_TX_CAPACITY   128
#define CIR_RX_ENABLE     BIT(0)
#define CIR_TX_ENABLE     BIT(1)
#define CIR_TX_START      BIT(8)
#define CIR_TX_STOP       BIT(9)
#define CIR_RX_CLEAR      BIT(16)
#define CIR_TX_CLEAR      BIT(17)
#define CIR_RX_OVERFLOW   BIT(0)
#define CIR_RX_END        BIT(1)
#define CIR_RX_AVAILABLE  BIT(2)
#define CIR_TX_UNDERFLOW  BIT(4)
#define CIR_TX_END        BIT(5)
#define CIR_TX_AVAILABLE  BIT(6)
#define CIR_IRQ_MASK      0x77
#define CIR_FIFO_EMPTY    BIT(8)
#define CIR_FIFO_FULL     BIT(9)
#define CIR_FIFO_ERROR    BIT(10)
#define CIR_ACTIVE        BIT(11)
#define CIR_INVERT        BIT(0)
#define CIR_RX_IDLE_HIGH  BIT(1)
#define CIR_TX_RAW        BIT(1)
#define CIR_TX_REPEAT     BIT(2)
#define CIR_RLC_LEVEL     BIT(7)
#define CIR_RLC_LENGTH    0x7f

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipCIRState, ARTINCHIP_CIR)

struct ArtInChipCIRState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clock;
    qemu_irq irq;
    qemu_irq tx_out;
    Fifo8 rx;
    Fifo8 tx;
    QEMUTimer rx_timer;
    QEMUTimer rx_filter_timer;
    QEMUTimer tx_timer;
    uint32_t control;
    uint32_t status;
    uint32_t irq_enable;
    uint32_t rx_divider;
    uint32_t rx_threshold;
    uint32_t rx_config;
    uint32_t tx_config;
    uint32_t tx_idle;
    uint32_t carrier;
    int64_t rx_start;
    int64_t tx_end;
    uint32_t tx_cycles;
    uint32_t tx_high;
    uint32_t tx_low;
    uint16_t repeat_index;
    uint16_t repeat_count;
    uint8_t repeat_data[CIR_TX_CAPACITY];
    bool rx_level;
    bool rx_active;
    bool rx_candidate;
    bool rx_error;
    bool tx_error;
    bool tx_level;
    bool tx_modulated;
};

static void cir_update_irq(ArtInChipCIRState *s)
{
    qemu_set_irq(s->irq, clock_is_enabled(s->clock) &&
                 (s->status & s->irq_enable & CIR_IRQ_MASK));
}

static void cir_drive(ArtInChipCIRState *s)
{
    qemu_set_irq(s->tx_out, clock_is_enabled(s->clock) &&
                 (s->control & CIR_TX_ENABLE) &&
                 (s->tx_level ^ !!(s->tx_config & CIR_INVERT)));
}

static void cir_receive_duration(ArtInChipCIRState *s, unsigned samples)
{
    unsigned trigger = MAX(extract32(s->irq_enable, 8, 6), 1);
    unsigned old_count = fifo8_num_used(&s->rx);

    while (samples && !fifo8_is_full(&s->rx)) {
        unsigned width = MIN(samples, CIR_RLC_LENGTH);

        fifo8_push(&s->rx, (s->rx_level ? CIR_RLC_LEVEL : 0) | width);
        samples -= width;
    }
    if (samples) {
        s->rx_error = true;
        s->status |= CIR_RX_OVERFLOW;
    }
    if (old_count < trigger && fifo8_num_used(&s->rx) >= trigger) {
        s->status |= CIR_RX_AVAILABLE;
    }
    cir_update_irq(s);
}

static void cir_rx_schedule(ArtInChipCIRState *s)
{
    unsigned samples = s->rx_active ? extract32(s->rx_threshold, 0, 16) :
                       s->rx_threshold >> 16;
    uint64_t ticks = MAX(samples, 1) * (s->rx_divider + UINT64_C(1));

    timer_mod(&s->rx_timer, s->rx_start +
              MAX(clock_ticks_to_ns(s->clock, ticks), 1));
}

static void cir_rx_tick(void *opaque)
{
    ArtInChipCIRState *s = opaque;
    unsigned idle = MAX(extract32(s->rx_threshold, 0, 16), 1);

    if (s->rx_candidate && !s->rx_active) {
        s->rx_active = true;
        cir_rx_schedule(s);
        return;
    }
    if (s->rx_active) {
        cir_receive_duration(s, idle);
        s->status |= CIR_RX_END;
    }
    s->rx_active = false;
    s->rx_candidate = false;
    cir_update_irq(s);
}

static void cir_rx_accept(ArtInChipCIRState *s, bool next)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    if (clock_is_enabled(s->clock) && (s->control & CIR_RX_ENABLE)) {
        unsigned active = MAX(s->rx_threshold >> 16, 1);
        unsigned idle = MAX(extract32(s->rx_threshold, 0, 16), 1);
        uint64_t divider = s->rx_divider + 1;
        uint64_t ticks = clock_ns_to_ticks(s->clock, now - s->rx_start);
        uint64_t samples = ticks / divider;

        if (s->rx_active || (s->rx_candidate && samples >= active)) {
            s->rx_active = true;
            cir_receive_duration(s, MIN(samples, idle));
        }
        s->rx_candidate = next != !!(s->rx_config & CIR_RX_IDLE_HIGH);
        s->rx_start = now;
        if (s->rx_active || s->rx_candidate) {
            cir_rx_schedule(s);
        } else {
            timer_del(&s->rx_timer);
        }
    }
    s->rx_level = next;
}

static void cir_rx_filter_tick(void *opaque)
{
    ArtInChipCIRState *s = opaque;

    cir_rx_accept(s, !s->rx_level);
}

static void cir_rx_edge(void *opaque, int line, int level)
{
    ArtInChipCIRState *s = opaque;
    bool next = !!level ^ !!(s->rx_config & CIR_INVERT);
    unsigned noise = s->rx_config >> 16;

    if (next == s->rx_level) {
        timer_del(&s->rx_filter_timer);
    } else if (!noise || !(s->control & CIR_RX_ENABLE) ||
               !clock_is_enabled(s->clock)) {
        timer_del(&s->rx_filter_timer);
        cir_rx_accept(s, next);
    } else if (!timer_pending(&s->rx_filter_timer)) {
        int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        uint64_t delay = clock_ticks_to_ns(s->clock, noise + 1);

        timer_mod(&s->rx_filter_timer, now + MAX(delay, 1));
    }
}

static void cir_tx_complete(ArtInChipCIRState *s)
{
    s->control &= ~(CIR_TX_START | CIR_TX_STOP);
    s->repeat_count = 0;
    s->repeat_index = 0;
    s->tx_modulated = false;
    s->status |= CIR_TX_END;
    cir_update_irq(s);
}

static void cir_tx_tick(void *opaque)
{
    ArtInChipCIRState *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    int64_t next;
    uint8_t code;

    if (s->tx_modulated && now < s->tx_end) {
        s->tx_level = !s->tx_level;
        next = now + MAX(clock_ticks_to_ns(s->clock,
                        s->tx_level ? s->tx_high : s->tx_low), 1);
        cir_drive(s);
        timer_mod(&s->tx_timer, MIN(next, s->tx_end));
        return;
    }
    if (s->repeat_count && s->repeat_index == s->repeat_count) {
        if (s->control & CIR_TX_STOP) {
            cir_tx_complete(s);
            return;
        }
        s->repeat_index = 0;
        s->tx_modulated = false;
        timer_mod(&s->tx_timer, now + MAX(clock_ticks_to_ns(s->clock,
                  (uint64_t)s->tx_idle * s->tx_cycles), 1));
        return;
    }

    if (s->repeat_count) {
        code = s->repeat_data[s->repeat_index++];
    } else {
        unsigned trigger = MAX(extract32(s->irq_enable, 16, 8), 1);

        if (fifo8_is_empty(&s->tx)) {
            cir_tx_complete(s);
            return;
        }
        code = fifo8_pop(&s->tx);
        if (fifo8_num_free(&s->tx) == trigger) {
            s->status |= CIR_TX_AVAILABLE;
            cir_update_irq(s);
        }
    }
    s->tx_level = code & CIR_RLC_LEVEL;
    s->tx_modulated = s->tx_level && !(s->tx_config & CIR_TX_RAW);
    s->tx_end = now + MAX(clock_ticks_to_ns(s->clock, (uint64_t)s->tx_cycles *
                          MAX(code & CIR_RLC_LENGTH, 1)), 1);
    next = s->tx_modulated ?
           now + MAX(clock_ticks_to_ns(s->clock, s->tx_high), 1) : s->tx_end;
    cir_drive(s);
    timer_mod(&s->tx_timer, MIN(next, s->tx_end));
}

static void cir_tx_start(ArtInChipCIRState *s)
{
    if (fifo8_is_empty(&s->tx)) {
        s->status |= CIR_TX_UNDERFLOW;
        s->tx_error = true;
        return;
    }
    s->control |= CIR_TX_START;
    s->tx_high = (s->carrier >> 16) + 1;
    s->tx_low = (s->carrier & 0xffff) + 1;
    s->tx_cycles = s->tx_high + s->tx_low;
    if (s->tx_config & CIR_TX_REPEAT) {
        s->repeat_count = fifo8_peek_buf(&s->tx, s->repeat_data,
                                         fifo8_num_used(&s->tx));
    }
    cir_tx_tick(s);
}

static void cir_cancel(ArtInChipCIRState *s, uint32_t disabled)
{
    if (disabled & CIR_RX_ENABLE) {
        timer_del(&s->rx_timer);
        if (timer_pending(&s->rx_filter_timer)) {
            s->rx_level = !s->rx_level;
            timer_del(&s->rx_filter_timer);
        }
        s->rx_active = false;
        s->rx_candidate = false;
    }
    if (disabled & CIR_TX_ENABLE) {
        timer_del(&s->tx_timer);
        s->control &= ~(CIR_TX_START | CIR_TX_STOP);
        s->repeat_count = 0;
        s->repeat_index = 0;
        s->tx_modulated = false;
        s->tx_level = false;
    }
    cir_drive(s);
}

static void cir_clock_update(void *opaque, ClockEvent event)
{
    ArtInChipCIRState *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        cir_cancel(s, CIR_RX_ENABLE | CIR_TX_ENABLE);
    }
    cir_drive(s);
    cir_update_irq(s);
}

static uint64_t cir_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipCIRState *s = opaque;
    unsigned count;

    if (!clock_is_enabled(s->clock)) {
        return 0;
    }
    switch (offset) {
    case CIR_CONTROL:      return s->control;
    case CIR_STATUS:       return s->status;
    case CIR_IRQ_ENABLE:   return s->irq_enable;
    case CIR_TX_STATUS:
        count = fifo8_num_used(&s->tx);
        return (s->control & CIR_TX_START ? CIR_ACTIVE : 0) |
               (s->tx_error ? CIR_FIFO_ERROR : 0) |
               (count == CIR_TX_CAPACITY ? CIR_FIFO_FULL : 0) |
               (count ? count - 1 : CIR_FIFO_EMPTY | 0x7f);
    case CIR_RX_STATUS:
        count = fifo8_num_used(&s->rx);
        return (s->rx_active ? CIR_ACTIVE : 0) |
               (s->rx_error ? CIR_FIFO_ERROR : 0) |
               (count == CIR_RX_CAPACITY ? CIR_FIFO_FULL : 0) |
               (count ? count - 1 : CIR_FIFO_EMPTY);
    case CIR_RX_DIVIDER:   return s->rx_divider;
    case CIR_RX_THRESHOLD: return s->rx_threshold;
    case CIR_RX_CONFIG:    return s->rx_config;
    case CIR_TX_CONFIG:    return s->tx_config;
    case CIR_TX_IDLE:      return s->tx_idle;
    case CIR_CARRIER:      return s->carrier;
    case CIR_RX_DATA:
        return fifo8_is_empty(&s->rx) ? 0 : fifo8_pop(&s->rx);
    case CIR_VERSION:      return 0x101;
    default:               return 0;
    }
}

static void cir_write(void *opaque, hwaddr offset, uint64_t value,
                      unsigned size)
{
    ArtInChipCIRState *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    switch (offset) {
    case CIR_CONTROL:
        if (value & CIR_RX_CLEAR) {
            fifo8_reset(&s->rx);
            s->rx_error = false;
        }
        if (value & CIR_TX_CLEAR) {
            fifo8_reset(&s->tx);
            s->tx_error = false;
        }
        s->control = (s->control & (CIR_TX_START | CIR_TX_STOP)) |
                     (value & (CIR_RX_ENABLE | CIR_TX_ENABLE));
        cir_cancel(s, ~s->control);
        if (s->control & CIR_TX_ENABLE) {
            if (s->control & CIR_TX_START) {
                s->control |= value & CIR_TX_STOP;
            } else if (value & CIR_TX_START) {
                cir_tx_start(s);
            }
        }
        break;
    case CIR_STATUS:
        s->status &= ~value;
        break;
    case CIR_IRQ_ENABLE:
        s->irq_enable = value & (0x00ff3f00 | CIR_IRQ_MASK);
        break;
    case CIR_RX_DIVIDER:
        s->rx_divider = value & 0xffff;
        break;
    case CIR_RX_THRESHOLD:
        s->rx_threshold = value;
        break;
    case CIR_RX_CONFIG:
        s->rx_level ^= (s->rx_config ^ value) & CIR_INVERT;
        s->rx_config = value & 0xffff0003;
        break;
    case CIR_TX_CONFIG:
        s->tx_config = value & 7;
        cir_drive(s);
        break;
    case CIR_TX_IDLE:
        s->tx_idle = value & 0xffff;
        break;
    case CIR_CARRIER:
        s->carrier = value;
        break;
    case CIR_TX_DATA:
        if (fifo8_is_full(&s->tx)) {
            s->tx_error = true;
        } else {
            fifo8_push(&s->tx, value);
        }
        break;
    }
    cir_update_irq(s);
}

static const MemoryRegionOps cir_ops = {
    .read = cir_read,
    .write = cir_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

static void cir_reset(Object *obj, ResetType type)
{
    ArtInChipCIRState *s = ARTINCHIP_CIR(obj);

    s->control = 0;
    s->status = 0;
    s->irq_enable = 0x63;
    s->rx_divider = 0;
    s->rx_threshold = 0x000f00ff;
    s->rx_level ^= s->rx_config & CIR_INVERT;
    s->rx_config = 0x01ff0002;
    s->tx_config = 0;
    s->tx_idle = 0;
    s->carrier = 0x0003000b;
    s->rx_error = false;
    s->tx_error = false;
    fifo8_reset(&s->rx);
    fifo8_reset(&s->tx);
    cir_cancel(s, CIR_RX_ENABLE | CIR_TX_ENABLE);
    cir_update_irq(s);
}

static void cir_reset_in(void *opaque, int line, int level)
{
    if (level) {
        device_cold_reset(DEVICE(opaque));
    }
}

static void cir_init(Object *obj)
{
    ArtInChipCIRState *s = ARTINCHIP_CIR(obj);

    fifo8_create(&s->rx, CIR_RX_CAPACITY);
    fifo8_create(&s->tx, CIR_TX_CAPACITY);
    timer_init_ns(&s->rx_timer, QEMU_CLOCK_VIRTUAL, cir_rx_tick, s);
    timer_init_ns(&s->rx_filter_timer, QEMU_CLOCK_VIRTUAL,
                  cir_rx_filter_tick, s);
    timer_init_ns(&s->tx_timer, QEMU_CLOCK_VIRTUAL, cir_tx_tick, s);
    s->clock = qdev_init_clock_in(DEVICE(s), "clock", cir_clock_update, s,
                                  ClockUpdate);
    qdev_init_gpio_in_named(DEVICE(s), cir_reset_in, "reset", 1);
    qdev_init_gpio_in_named(DEVICE(s), cir_rx_edge, "rx", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->tx_out, "tx", 1);
    memory_region_init_io(&s->mmio, obj, &cir_ops, s, TYPE_ARTINCHIP_CIR,
                          0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
}

static void cir_finalize(Object *obj)
{
    ArtInChipCIRState *s = ARTINCHIP_CIR(obj);

    timer_del(&s->rx_timer);
    timer_del(&s->rx_filter_timer);
    timer_del(&s->tx_timer);
    fifo8_destroy(&s->rx);
    fifo8_destroy(&s->tx);
}

static int cir_post_load(void *opaque, int version_id)
{
    ArtInChipCIRState *s = opaque;

    if (s->repeat_count > CIR_TX_CAPACITY ||
        s->repeat_index > s->repeat_count) {
        return -EINVAL;
    }
    cir_drive(s);
    cir_update_irq(s);
    return 0;
}

static int cir_pre_load(void *opaque)
{
    ArtInChipCIRState *s = opaque;

    timer_del(&s->rx_filter_timer);
    return 0;
}

static bool cir_rx_filter_pending(void *opaque)
{
    return timer_pending(&ARTINCHIP_CIR(opaque)->rx_filter_timer);
}

static const VMStateDescription vmstate_cir_rx_filter = {
    .name = TYPE_ARTINCHIP_CIR "/rx-filter",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = cir_rx_filter_pending,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER(rx_filter_timer, ArtInChipCIRState),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_cir = {
    .name = TYPE_ARTINCHIP_CIR,
    .version_id = 1,
    .minimum_version_id = 1,
    .pre_load = cir_pre_load,
    .post_load = cir_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_CLOCK(clock, ArtInChipCIRState),
        VMSTATE_FIFO8(rx, ArtInChipCIRState),
        VMSTATE_FIFO8(tx, ArtInChipCIRState),
        VMSTATE_TIMER(rx_timer, ArtInChipCIRState),
        VMSTATE_TIMER(tx_timer, ArtInChipCIRState),
        VMSTATE_UINT32(control, ArtInChipCIRState),
        VMSTATE_UINT32(status, ArtInChipCIRState),
        VMSTATE_UINT32(irq_enable, ArtInChipCIRState),
        VMSTATE_UINT32(rx_divider, ArtInChipCIRState),
        VMSTATE_UINT32(rx_threshold, ArtInChipCIRState),
        VMSTATE_UINT32(rx_config, ArtInChipCIRState),
        VMSTATE_UINT32(tx_config, ArtInChipCIRState),
        VMSTATE_UINT32(tx_idle, ArtInChipCIRState),
        VMSTATE_UINT32(carrier, ArtInChipCIRState),
        VMSTATE_INT64(rx_start, ArtInChipCIRState),
        VMSTATE_INT64(tx_end, ArtInChipCIRState),
        VMSTATE_UINT32(tx_cycles, ArtInChipCIRState),
        VMSTATE_UINT32(tx_high, ArtInChipCIRState),
        VMSTATE_UINT32(tx_low, ArtInChipCIRState),
        VMSTATE_UINT16(repeat_index, ArtInChipCIRState),
        VMSTATE_UINT16(repeat_count, ArtInChipCIRState),
        VMSTATE_UINT8_ARRAY(repeat_data, ArtInChipCIRState, CIR_TX_CAPACITY),
        VMSTATE_BOOL(rx_level, ArtInChipCIRState),
        VMSTATE_BOOL(rx_active, ArtInChipCIRState),
        VMSTATE_BOOL(rx_candidate, ArtInChipCIRState),
        VMSTATE_BOOL(rx_error, ArtInChipCIRState),
        VMSTATE_BOOL(tx_error, ArtInChipCIRState),
        VMSTATE_BOOL(tx_level, ArtInChipCIRState),
        VMSTATE_BOOL(tx_modulated, ArtInChipCIRState),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_cir_rx_filter,
        NULL,
    },
};

static void cir_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "ArtInChip consumer infrared controller";
    dc->vmsd = &vmstate_cir;
    RESETTABLE_CLASS(klass)->phases.hold = cir_reset;
}

static const TypeInfo cir_types[] = {
    {
        .name = TYPE_ARTINCHIP_CIR,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipCIRState),
        .instance_init = cir_init,
        .instance_finalize = cir_finalize,
        .class_init = cir_class_init,
    },
};

DEFINE_TYPES(cir_types)
