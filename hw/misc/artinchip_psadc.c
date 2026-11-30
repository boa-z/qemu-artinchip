/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qapi/qapi-builtin-type-infos.h"
#include "qapi/visitor.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/misc/artinchip_psadc.h"
#include "migration/vmstate.h"

#define PSADC_MCR              0x000
#define PSADC_TCR              0x004
#define PSADC_NODE1            0x008
#define PSADC_NODE2            0x00c
#define PSADC_MSR              0x010
#define PSADC_CALCSR           0x014
#define PSADC_FILTER           0x01c
#define PSADC_Q1FCR            0x020
#define PSADC_Q2FCR            0x024
#define PSADC_VERSION          0xffc

#define PSADC_ENABLE           BIT(0)
#define PSADC_COMBINE          BIT(1)
#define PSADC_WRAP             BIT(2)
#define PSADC_QUEUE_RESET(q)   BIT(16 + 8 * (q))
#define PSADC_INT_MODE(q)      BIT(17 + 8 * (q))
#define PSADC_INT_ENABLE(q)    BIT(18 + 8 * (q))
#define PSADC_TRIGGER(q)       BIT(22 + 8 * (q))
#define PSADC_TRIGGER_A        BIT(20)
#define PSADC_TRIGGER_B        BIT(28)
#define PSADC_COMBINED_TRIG_B  BIT(23)
#define PSADC_CONTROL_MASK     0x16b6ff07
#define PSADC_INT(q)           BIT(4 * (q))
#define PSADC_READY(q)         BIT(1 + 4 * (q))
#define PSADC_ERROR(q)         BIT(2 + 4 * (q))
#define PSADC_BUSY(q)          BIT(8 + (q))
#define PSADC_EOQ(q)           BIT(10 + (q))

#define PSADC_FIFO_FLUSH       BIT(0)
#define PSADC_FIFO_READY_IE    BIT(1)
#define PSADC_FIFO_DMA         BIT(2)
#define PSADC_FIFO_ERROR_IE    BIT(3)
#define PSADC_FIFO_OVERFLOW    BIT(16)
#define PSADC_FIFO_UNDERFLOW   BIT(17)
#define PSADC_FIFO_ERRORS      (PSADC_FIFO_OVERFLOW | PSADC_FIFO_UNDERFLOW)
#define PSADC_FIFO_DEPTH       20
#define PSADC_QUEUES           2
#define PSADC_NODES            8
#define PSADC_CHANNELS         16
#define PSADC_SAMPLE_MASK      0xfff
#define PSADC_SAMPLE_DEFAULT   UINT16_MAX

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipPSADCState, ARTINCHIP_PSADC)

typedef struct PSADCFifo {
    uint32_t control;
    uint16_t samples[PSADC_FIFO_DEPTH];
    uint8_t head;
    uint8_t count;
} PSADCFifo;

struct ArtInChipPSADCState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *bus_clock;
    Clock *adc_clock;
    QEMUTimer timer;
    qemu_irq irq;
    qemu_irq drq[PSADC_QUEUES];
    uint32_t control;
    uint32_t trigger_count;
    uint32_t nodes[PSADC_QUEUES];
    uint32_t status;
    uint32_t calibration;
    uint32_t filter;
    PSADCFifo fifo[PSADC_QUEUES];
    uint8_t position[PSADC_QUEUES];
    uint8_t active;
    uint8_t remaining;
    uint16_t sample_code;
    uint16_t channel_code[PSADC_CHANNELS];
};

static unsigned psadc_depth(unsigned queue)
{
    return queue ? 12 : PSADC_FIFO_DEPTH;
}

static bool psadc_fifo_ready(const PSADCFifo *fifo)
{
    unsigned threshold = extract32(fifo->control, 8, 5);

    return threshold && fifo->count >= threshold;
}

static void psadc_update_lines(ArtInChipPSADCState *s)
{
    bool enabled = clock_is_enabled(s->bus_clock) &&
                   clock_is_enabled(s->adc_clock) &&
                   (s->control & PSADC_ENABLE);
    bool asserted = false;

    for (unsigned queue = 0; queue < PSADC_QUEUES; queue++) {
        const PSADCFifo *fifo = &s->fifo[queue];
        bool available = enabled && (!queue || !(s->control & PSADC_COMBINE));
        bool ready = psadc_fifo_ready(fifo);

        qemu_set_irq(s->drq[queue], available && ready &&
                     (fifo->control & PSADC_FIFO_DMA));
        if (available) {
            asserted |= ((s->status & PSADC_INT(queue)) &&
                         (s->control & PSADC_INT_ENABLE(queue))) ||
                        (ready && (fifo->control & PSADC_FIFO_READY_IE)) ||
                        ((fifo->control & PSADC_FIFO_ERRORS) &&
                         (fifo->control & PSADC_FIFO_ERROR_IE));
        }
    }
    qemu_set_irq(s->irq, asserted);
}

static void psadc_schedule(ArtInChipPSADCState *s)
{
    uint64_t ticks = extract32(s->control, 8, 8) + 18;

    if (s->active && clock_is_enabled(s->adc_clock)) {
        timer_mod(&s->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  clock_ticks_to_ns(s->adc_clock, ticks));
    } else {
        timer_del(&s->timer);
    }
}

static void psadc_sample(void *opaque)
{
    ArtInChipPSADCState *s = opaque;
    unsigned queue = s->active - 1;
    PSADCFifo *fifo = &s->fifo[queue];
    unsigned node = s->position[queue];
    unsigned depth = psadc_depth(queue);
    unsigned nodes = !queue && (s->control & PSADC_COMBINE) ? 16 : 8;
    unsigned channel = extract32(s->nodes[queue | (node / PSADC_NODES)],
                                  4 * (node % PSADC_NODES), 4);
    uint16_t code = s->channel_code[channel];

    if (fifo->count == depth) {
        fifo->control |= PSADC_FIFO_OVERFLOW;
    } else {
        fifo->samples[(fifo->head + fifo->count) % depth] =
            (channel << 12) |
            (code == PSADC_SAMPLE_DEFAULT ? s->sample_code : code);
        fifo->count++;
    }
    s->position[queue] = (node + 1) % nodes;
    if (!--s->remaining) {
        s->active = 0;
        if (!(s->control & PSADC_WRAP)) {
            s->position[queue] = 0;
        }
        if (s->control & PSADC_INT_MODE(queue)) {
            s->status ^= PSADC_EOQ(queue);
        }
        if (!(s->status & PSADC_EOQ(queue))) {
            s->status |= PSADC_INT(queue);
        }
    }
    psadc_schedule(s);
    psadc_update_lines(s);
}

static bool psadc_start(ArtInChipPSADCState *s, unsigned queue)
{
    bool combined = s->control & PSADC_COMBINE;

    if (s->active || !(s->control & PSADC_ENABLE) || (queue && combined) ||
        !clock_is_enabled(s->adc_clock)) {
        return false;
    }
    s->active = queue + 1;
    s->remaining = extract32(s->trigger_count, 4 * queue,
                              combined ? 4 : 3) + 1;
    psadc_schedule(s);
    return true;
}

static void psadc_hardware_trigger(void *opaque, int index, int level)
{
    ArtInChipPSADCState *s = opaque;
    bool combined = s->control & PSADC_COMBINE;
    uint32_t enable = index ? (combined ? PSADC_COMBINED_TRIG_B :
                              PSADC_TRIGGER_B) : PSADC_TRIGGER_A;

    if (level && (s->control & enable) && psadc_start(s, index && !combined)) {
        psadc_update_lines(s);
    }
}

static void psadc_control_write(ArtInChipPSADCState *s, uint32_t value)
{
    uint32_t old = s->control;

    s->control = value & PSADC_CONTROL_MASK;
    if ((old ^ s->control) & PSADC_COMBINE) {
        s->position[0] = s->position[1] = 0;
        s->active = s->remaining = 0;
    }
    if (!(value & PSADC_ENABLE)) {
        s->active = s->remaining = 0;
    }
    for (unsigned queue = 0; queue < PSADC_QUEUES; queue++) {
        if (!(s->control & PSADC_INT_MODE(queue))) {
            s->status &= ~PSADC_EOQ(queue);
        }
        if (value & PSADC_QUEUE_RESET(queue)) {
            s->position[queue] = 0;
            if (s->active == queue + 1) {
                s->active = s->remaining = 0;
            }
        }
    }
    if (!s->active) {
        timer_del(&s->timer);
    }
    for (unsigned queue = 0; queue < PSADC_QUEUES; queue++) {
        if ((value & PSADC_TRIGGER(queue)) && psadc_start(s, queue)) {
            break;
        }
    }
    if (!s->active || !timer_pending(&s->timer)) {
        psadc_schedule(s);
    }
}

static uint32_t psadc_status(ArtInChipPSADCState *s)
{
    uint32_t value = s->status;

    for (unsigned queue = 0; queue < PSADC_QUEUES; queue++) {
        const PSADCFifo *fifo = &s->fifo[queue];

        if (s->active == queue + 1) {
            value |= PSADC_BUSY(queue);
        }
        if (psadc_fifo_ready(fifo)) {
            value |= PSADC_READY(queue);
        }
        if (fifo->control & PSADC_FIFO_ERRORS) {
            value |= PSADC_ERROR(queue);
        }
        value |= s->position[queue] << (16 + 4 * queue);
    }
    return value;
}

static uint16_t psadc_pop(ArtInChipPSADCState *s, unsigned queue)
{
    PSADCFifo *fifo = &s->fifo[queue];
    uint16_t value = 0;

    if (!fifo->count) {
        fifo->control |= PSADC_FIFO_UNDERFLOW;
    } else {
        value = fifo->samples[fifo->head];
        fifo->head = (fifo->head + 1) % psadc_depth(queue);
        fifo->count--;
    }
    psadc_update_lines(s);
    return value;
}

static uint64_t psadc_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipPSADCState *s = opaque;

    if (!clock_is_enabled(s->bus_clock)) {
        return 0;
    }
    switch (offset) {
    case PSADC_MCR:
        return s->control | (s->active ? PSADC_TRIGGER(s->active - 1) : 0);
    case PSADC_TCR:
        return s->trigger_count;
    case PSADC_NODE1:
    case PSADC_NODE2:
        return s->nodes[(offset - PSADC_NODE1) / 4];
    case PSADC_MSR:
        return psadc_status(s);
    case PSADC_CALCSR:
        return s->calibration;
    case PSADC_FILTER:
        return s->filter;
    case PSADC_Q1FCR:
    case PSADC_Q2FCR: {
        const PSADCFifo *fifo = &s->fifo[(offset - PSADC_Q1FCR) / 4];

        return fifo->control | ((uint32_t)fifo->count << 24);
    }
    case ARTINCHIP_PSADC_Q1FDR:
    case ARTINCHIP_PSADC_Q2FDR:
        return psadc_pop(s, offset == ARTINCHIP_PSADC_Q2FDR);
    case PSADC_VERSION:
        return 0x100;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        return 0;
    }
}

static void psadc_write(void *opaque, hwaddr offset, uint64_t value,
                        unsigned size)
{
    ArtInChipPSADCState *s = opaque;

    if (!clock_is_enabled(s->bus_clock)) {
        return;
    }
    switch (offset) {
    case PSADC_MCR:
        psadc_control_write(s, value);
        break;
    case PSADC_TCR:
        s->trigger_count = value & 0x7f;
        break;
    case PSADC_NODE1:
    case PSADC_NODE2:
        s->nodes[(offset - PSADC_NODE1) / 4] = value;
        break;
    case PSADC_MSR:
        s->status &= ~(value & (PSADC_INT(0) | PSADC_INT(1)));
        break;
    case PSADC_CALCSR:
        if (value & BIT(0)) {
            qemu_log_mask(LOG_UNIMP,
                          "artinchip-psadc: automatic calibration\n");
        }
        s->calibration = (value & 0xff02) |
                         ((value & BIT(31) ? value : s->calibration) &
                          0x0fff0000);
        break;
    case PSADC_FILTER:
        s->filter = value & 0xffff;
        break;
    case PSADC_Q1FCR:
    case PSADC_Q2FCR: {
        unsigned queue = (offset - PSADC_Q1FCR) / 4;
        PSADCFifo *fifo = &s->fifo[queue];

        fifo->control = ((fifo->control & PSADC_FIFO_ERRORS) & ~value) |
                        (value & (queue ? 0x0f0e : 0x1f0e));
        if (value & PSADC_FIFO_FLUSH) {
            fifo->head = fifo->count = 0;
        }
        break;
    }
    case ARTINCHIP_PSADC_Q1FDR:
    case ARTINCHIP_PSADC_Q2FDR:
    case PSADC_VERSION:
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        break;
    }
    psadc_update_lines(s);
}

static const MemoryRegionOps psadc_ops = {
    .read = psadc_read,
    .write = psadc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

static void psadc_bus_update(void *opaque, ClockEvent event)
{
    psadc_update_lines(opaque);
}

static void psadc_clock_update(void *opaque, ClockEvent event)
{
    ArtInChipPSADCState *s = opaque;

    psadc_schedule(s);
    psadc_update_lines(s);
}

static void psadc_reset(Object *obj, ResetType type)
{
    ArtInChipPSADCState *s = ARTINCHIP_PSADC(obj);

    timer_del(&s->timer);
    s->control = 0x2f00;
    s->trigger_count = 0;
    s->status = 0;
    s->calibration = 0x08002f00;
    s->filter = 0;
    s->active = s->remaining = 0;
    memset(s->position, 0, sizeof(s->position));
    memset(s->nodes, 0, sizeof(s->nodes));
    memset(s->fifo, 0, sizeof(s->fifo));
    psadc_update_lines(s);
}

static void psadc_reset_in(void *opaque, int line, int level)
{
    if (level) {
        device_cold_reset(DEVICE(opaque));
    }
}

static void psadc_channel_get(Object *obj, Visitor *v, const char *name,
                              void *opaque, Error **errp)
{
    ArtInChipPSADCState *s = ARTINCHIP_PSADC(obj);
    uint16_t code = *(uint16_t *)opaque;

    if (code == PSADC_SAMPLE_DEFAULT) {
        code = s->sample_code;
    }
    visit_type_uint16(v, name, &code, errp);
}

static void psadc_channel_set(Object *obj, Visitor *v, const char *name,
                              void *opaque, Error **errp)
{
    uint16_t code;

    if (!visit_type_uint16(v, name, &code, errp)) {
        return;
    }
    if (code > PSADC_SAMPLE_MASK) {
        error_setg(errp, "%s must be a 12-bit value", name);
        return;
    }
    *(uint16_t *)opaque = code;
}

static void psadc_init(Object *obj)
{
    ArtInChipPSADCState *s = ARTINCHIP_PSADC(obj);

    for (unsigned channel = 0; channel < PSADC_CHANNELS; channel++) {
        g_autofree char *name = g_strdup_printf("channel%u-sample-code",
                                               channel);

        s->channel_code[channel] = PSADC_SAMPLE_DEFAULT;
        object_property_add(obj, name, "uint16", &uint16_type_info,
                            psadc_channel_get, psadc_channel_set, NULL,
                            &s->channel_code[channel]);
    }
    s->bus_clock = qdev_init_clock_in(DEVICE(s), "bus-clock", psadc_bus_update,
                                      s, ClockUpdate);
    s->adc_clock = qdev_init_clock_in(DEVICE(s), "adc-clock",
                                      psadc_clock_update, s, ClockUpdate);
    timer_init_ns(&s->timer, QEMU_CLOCK_VIRTUAL, psadc_sample, s);
    qdev_init_gpio_in_named(DEVICE(s), psadc_reset_in, "reset", 1);
    qdev_init_gpio_in_named(DEVICE(s), psadc_hardware_trigger,
                           "adc-trigger", 2);
    qdev_init_gpio_out_named(DEVICE(s), s->drq, "dma-request", PSADC_QUEUES);
    memory_region_init_io(&s->mmio, obj, &psadc_ops, s, TYPE_ARTINCHIP_PSADC,
                          0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
}

static void psadc_realize(DeviceState *dev, Error **errp)
{
    ArtInChipPSADCState *s = ARTINCHIP_PSADC(dev);

    if (s->sample_code > PSADC_SAMPLE_MASK) {
        error_setg(errp, "PSADC sample-code must be a 12-bit value");
    }
}

static int psadc_post_load(void *opaque, int version_id)
{
    ArtInChipPSADCState *s = opaque;
    bool combined = s->control & PSADC_COMBINE;

    if (s->active > PSADC_QUEUES || (combined && s->active == 2) ||
        !!s->active != !!s->remaining || s->remaining > (combined ? 16 : 8) ||
        s->sample_code > PSADC_SAMPLE_MASK ||
        (timer_pending(&s->timer) && !s->active)) {
        return -EINVAL;
    }
    for (unsigned queue = 0; queue < PSADC_QUEUES; queue++) {
        if (s->position[queue] >= (!queue && combined ? 16 : 8) ||
            s->fifo[queue].head >= psadc_depth(queue) ||
            s->fifo[queue].count > psadc_depth(queue)) {
            return -EINVAL;
        }
    }
    for (unsigned channel = 0; channel < PSADC_CHANNELS; channel++) {
        if (s->channel_code[channel] > PSADC_SAMPLE_MASK &&
            s->channel_code[channel] != PSADC_SAMPLE_DEFAULT) {
            return -EINVAL;
        }
    }
    psadc_update_lines(s);
    return 0;
}

static bool psadc_channel_codes_needed(void *opaque)
{
    const ArtInChipPSADCState *s = opaque;

    for (unsigned channel = 0; channel < PSADC_CHANNELS; channel++) {
        if (s->channel_code[channel] != PSADC_SAMPLE_DEFAULT) {
            return true;
        }
    }
    return false;
}

static const VMStateDescription vmstate_psadc_channel_codes = {
    .name = TYPE_ARTINCHIP_PSADC "/channel-codes",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = psadc_channel_codes_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT16_ARRAY(channel_code, ArtInChipPSADCState, PSADC_CHANNELS),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_psadc_fifo = {
    .name = "artinchip-psadc/fifo",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(control, PSADCFifo),
        VMSTATE_UINT16_ARRAY(samples, PSADCFifo, PSADC_FIFO_DEPTH),
        VMSTATE_UINT8(head, PSADCFifo),
        VMSTATE_UINT8(count, PSADCFifo),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_psadc = {
    .name = TYPE_ARTINCHIP_PSADC,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = psadc_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(control, ArtInChipPSADCState),
        VMSTATE_UINT32(trigger_count, ArtInChipPSADCState),
        VMSTATE_UINT32_ARRAY(nodes, ArtInChipPSADCState, PSADC_QUEUES),
        VMSTATE_UINT32(status, ArtInChipPSADCState),
        VMSTATE_UINT32(calibration, ArtInChipPSADCState),
        VMSTATE_UINT32(filter, ArtInChipPSADCState),
        VMSTATE_UINT8_ARRAY(position, ArtInChipPSADCState, PSADC_QUEUES),
        VMSTATE_UINT8(active, ArtInChipPSADCState),
        VMSTATE_UINT8(remaining, ArtInChipPSADCState),
        VMSTATE_UINT16(sample_code, ArtInChipPSADCState),
        VMSTATE_STRUCT_ARRAY(fifo, ArtInChipPSADCState, PSADC_QUEUES, 1,
                              vmstate_psadc_fifo, PSADCFifo),
        VMSTATE_CLOCK(bus_clock, ArtInChipPSADCState),
        VMSTATE_CLOCK(adc_clock, ArtInChipPSADCState),
        VMSTATE_TIMER(timer, ArtInChipPSADCState),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_psadc_channel_codes,
        NULL,
    },
};

static const Property psadc_properties[] = {
    DEFINE_PROP_UINT16("sample-code", ArtInChipPSADCState, sample_code, 0x800),
};

static void psadc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "ArtInChip Power System ADC v1.0";
    dc->realize = psadc_realize;
    dc->vmsd = &vmstate_psadc;
    device_class_set_props(dc, psadc_properties);
    RESETTABLE_CLASS(klass)->phases.hold = psadc_reset;
}

static const TypeInfo psadc_types[] = {
    {
        .name = TYPE_ARTINCHIP_PSADC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipPSADCState),
        .instance_init = psadc_init,
        .class_init = psadc_class_init,
    },
};

DEFINE_TYPES(psadc_types)
