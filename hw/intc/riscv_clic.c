/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/intc/riscv_clic.h"
#include "migration/vmstate.h"

#define CLIC_IRQ_BASE 0x1000
#define CLIC_MAX_IRQS 1024
#define CLIC_SHV BIT(0)
#define CLIC_EDGE BIT(1)
#define CLIC_INVERTED BIT(2)
#define CLIC_MACHINE_MODE (3u << 6)

struct RISCVCLICState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    qemu_irq irq;
    uint16_t num_sources;
    uint8_t control_bits;
    uint8_t level_bits;
    uint8_t threshold;
    uint8_t pending[CLIC_MAX_IRQS];
    uint8_t enable[CLIC_MAX_IRQS];
    uint8_t attr[CLIC_MAX_IRQS];
    uint8_t control[CLIC_MAX_IRQS];
    uint8_t input[CLIC_MAX_IRQS];
    int best_irq;
    uint8_t best_level;
};

static uint8_t clic_low_mask(unsigned int bits)
{
    return 0xff >> bits;
}

static bool clic_pending(const RISCVCLICState *s, unsigned int irq)
{
    if (s->attr[irq] & CLIC_EDGE) {
        return s->pending[irq];
    }
    return s->input[irq] ^ !!(s->attr[irq] & CLIC_INVERTED);
}

static int clic_select_irq(const RISCVCLICState *s, uint8_t min_level,
                           bool include_shv, uint8_t *level)
{
    uint8_t level_mask = clic_low_mask(MIN(s->level_bits, s->control_bits));
    uint8_t best_control = 0;
    int best_irq = -1;

    min_level = MAX(min_level, s->threshold);
    for (unsigned int irq = 0; irq < s->num_sources; irq++) {
        if (s->enable[irq] && (include_shv || !(s->attr[irq] & CLIC_SHV)) &&
            clic_pending(s, irq) &&
            (s->control[irq] | level_mask) > min_level &&
            s->control[irq] >= best_control) {
            best_control = s->control[irq];
            best_irq = irq;
        }
    }
    *level = best_control | level_mask;
    return best_irq;
}

static void clic_update(RISCVCLICState *s)
{
    s->best_irq = clic_select_irq(s, 0, true, &s->best_level);
    qemu_set_irq(s->irq, s->best_irq >= 0);
}

bool riscv_clic_get_irq(RISCVCLICState *s, uint8_t active_level,
                        unsigned int *irq, uint8_t *level, bool *vector)
{
    if (s->best_irq < 0 || s->best_level <= active_level) {
        return false;
    }
    *irq = s->best_irq;
    *level = s->best_level;
    *vector = s->attr[s->best_irq] & CLIC_SHV;
    return true;
}

int riscv_clic_next_irq(const RISCVCLICState *s, uint8_t previous_level,
                       uint8_t *level)
{
    return clic_select_irq(s, previous_level, false, level);
}

void riscv_clic_ack_irq(RISCVCLICState *s, unsigned int irq)
{
    if (s->attr[irq] & CLIC_EDGE) {
        s->pending[irq] = 0;
        clic_update(s);
    }
}

static void clic_set_input(void *opaque, int irq, int level)
{
    RISCVCLICState *s = opaque;
    bool next = !!level;

    if ((s->attr[irq] & CLIC_EDGE) && s->input[irq] != next &&
        (next ^ !!(s->attr[irq] & CLIC_INVERTED))) {
        s->pending[irq] = 1;
    }
    s->input[irq] = next;
    clic_update(s);
}

static uint64_t clic_read(void *opaque, hwaddr addr, unsigned int size)
{
    RISCVCLICState *s = opaque;
    unsigned int irq;

    switch (addr) {
    case 0:
        return 1 | (s->level_bits << 1);
    case 4 ... 7:
        return ((s->control_bits << 21) | s->num_sources) >> (8 * (addr - 4));
    case 11:
        return s->threshold;
    }
    if (addr < CLIC_IRQ_BASE) {
        return 0;
    }
    irq = (addr - CLIC_IRQ_BASE) / 4;
    if (irq >= s->num_sources) {
        return 0;
    }
    switch (addr & 3) {
    case 0:
        return clic_pending(s, irq);
    case 1:
        return s->enable[irq];
    case 2:
        return CLIC_MACHINE_MODE | s->attr[irq];
    case 3:
        return s->control[irq] | clic_low_mask(s->control_bits);
    }
    g_assert_not_reached();
}

static void clic_write(void *opaque, hwaddr addr, uint64_t value,
                       unsigned int size)
{
    RISCVCLICState *s = opaque;

    if (addr == 0) {
        unsigned int level_bits = extract32(value, 1, 4);

        if (level_bits <= 8) {
            s->level_bits = level_bits;
        }
    } else if (addr == 11) {
        s->threshold = value;
    } else if (addr >= CLIC_IRQ_BASE) {
        unsigned int irq = (addr - CLIC_IRQ_BASE) / 4;

        if (irq >= s->num_sources) {
            return;
        }
        switch (addr & 3) {
        case 0:
            if (s->attr[irq] & CLIC_EDGE) {
                s->pending[irq] = value & 1;
            }
            break;
        case 1:
            s->enable[irq] = value & 1;
            break;
        case 2:
            if ((s->attr[irq] ^ value) & CLIC_EDGE) {
                s->pending[irq] = 0;
            }
            s->attr[irq] = value & 7;
            break;
        case 3:
            s->control[irq] = value & ~clic_low_mask(s->control_bits);
            break;
        }
    } else {
        return;
    }
    clic_update(s);
}

static const MemoryRegionOps clic_ops = {
    .read = clic_read,
    .write = clic_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .impl.min_access_size = 1,
    .impl.max_access_size = 1,
};

static int clic_post_load(void *opaque, int version_id)
{
    RISCVCLICState *s = opaque;

    if (s->level_bits > 8) {
        return -EINVAL;
    }
    clic_update(s);
    return 0;
}

static const VMStateDescription vmstate_clic = {
    .name = TYPE_RISCV_CLIC,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = clic_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT16_EQUAL(num_sources, RISCVCLICState),
        VMSTATE_UINT8_EQUAL(control_bits, RISCVCLICState),
        VMSTATE_UINT8(level_bits, RISCVCLICState),
        VMSTATE_UINT8(threshold, RISCVCLICState),
        VMSTATE_UINT8_ARRAY(pending, RISCVCLICState, CLIC_MAX_IRQS),
        VMSTATE_UINT8_ARRAY(enable, RISCVCLICState, CLIC_MAX_IRQS),
        VMSTATE_UINT8_ARRAY(attr, RISCVCLICState, CLIC_MAX_IRQS),
        VMSTATE_UINT8_ARRAY(control, RISCVCLICState, CLIC_MAX_IRQS),
        VMSTATE_UINT8_ARRAY(input, RISCVCLICState, CLIC_MAX_IRQS),
        VMSTATE_END_OF_LIST()
    },
};

static void clic_reset_hold(Object *obj, ResetType type)
{
    RISCVCLICState *s = RISCV_CLIC(obj);

    s->level_bits = 0;
    s->threshold = 0;
    memset(s->pending, 0, sizeof(s->pending));
    memset(s->enable, 0, sizeof(s->enable));
    memset(s->attr, 0, sizeof(s->attr));
    memset(s->control, 0, sizeof(s->control));
    clic_update(s);
}

static void clic_realize(DeviceState *dev, Error **errp)
{
    RISCVCLICState *s = RISCV_CLIC(dev);

    if (!s->num_sources || s->num_sources > CLIC_MAX_IRQS ||
        !s->control_bits || s->control_bits > 8) {
        error_setg(errp, "Invalid CLIC source count or control width");
        return;
    }
    s->best_irq = -1;
    memory_region_init_io(&s->mmio, OBJECT(s), &clic_ops, s, TYPE_RISCV_CLIC,
                          CLIC_IRQ_BASE + 4 * s->num_sources);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
    qdev_init_gpio_in(dev, clic_set_input, s->num_sources);
}

static const Property clic_properties[] = {
    DEFINE_PROP_UINT16("num-sources", RISCVCLICState, num_sources, 0),
    DEFINE_PROP_UINT8("control-bits", RISCVCLICState, control_bits, 3),
};

static void clic_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = clic_realize;
    dc->vmsd = &vmstate_clic;
    rc->phases.hold = clic_reset_hold;
    device_class_set_props(dc, clic_properties);
}

static const TypeInfo clic_type_info = {
    .name = TYPE_RISCV_CLIC,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(RISCVCLICState),
    .class_init = clic_class_init,
};

static void clic_register_types(void)
{
    type_register_static(&clic_type_info);
}

type_init(clic_register_types)
