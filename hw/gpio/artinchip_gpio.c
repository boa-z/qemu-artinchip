/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/gpio/artinchip_gpio.h"
#include "migration/vmstate.h"

#define GPIO_SIZE        0x1000
#define GPIO_BANK_STRIDE 0x100
#define GPIO_PINS        32
#define GPIO_BANKS       ARTINCHIP_GPIO_IRQ_COUNT
#define GPIO_BANK_PU     14
#define GPIO_INPUT       0x00
#define GPIO_OUTPUT      0x04
#define GPIO_IRQ_ENABLE  0x08
#define GPIO_IRQ_STATUS  0x0c
#define GPIO_OUTPUT_CLR  0x10
#define GPIO_OUTPUT_SET  0x14
#define GPIO_OUTPUT_TOG  0x18
#define GPIO_PIN_BASE    0x80
#define GPIO_INPUT_EN    BIT(16)
#define GPIO_OUTPUT_EN   BIT(17)
#define GPIO_FORCE_INPUT BIT(18)
#define GPIO_PIN_MASK    0xfff7737f
#define GPIO_GPIO_FUNC   1
#define GPIO_PULL_SHIFT  8
#define GPIO_PULL_UP     3
#define GPIO_DB_MASK     MAKE_64BIT_MASK(20, 12)
#define GPIO_DB_STAGES   2
#define GPIO_LINES       (GPIO_BANKS * GPIO_PINS)

enum {
    GPIO_FALLING,
    GPIO_RISING,
    GPIO_LOW,
    GPIO_HIGH,
    GPIO_BOTH,
};

typedef struct ArtInChipGPIOBank {
    uint32_t inputs;
    uint32_t outputs;
    uint32_t irq_enable;
    uint32_t irq_edges;
    uint32_t config[GPIO_PINS];
    uint32_t driven;
} ArtInChipGPIOBank;

typedef struct ArtInChipGPIOMuxRoute {
    const ArtInChipGPIOInputMux *pins;
    size_t count;
    qemu_irq sink;
} ArtInChipGPIOMuxRoute;

typedef struct ArtInChipGPIOMuxOutput {
    const ArtInChipGPIOInputMux *pins;
    size_t count;
    qemu_irq input;
    qemu_irq internal_sink;
    bool level;
} ArtInChipGPIOMuxOutput;

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipGPIOState, ARTINCHIP_GPIO)

struct ArtInChipGPIOState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    ArtInChipGPIOBank banks[GPIO_BANKS];
    qemu_irq irqs[GPIO_BANKS];
    qemu_irq pins[GPIO_BANKS * GPIO_PINS];
    qemu_irq pin_drive[GPIO_BANKS * GPIO_PINS];
    Clock *debounce_clock;
    QEMUTimer debounce_timer;
    uint64_t debounce_deadline[GPIO_DB_STAGES][GPIO_LINES];
    uint32_t debounce_levels[GPIO_DB_STAGES][GPIO_BANKS];
    bool debounce_loaded;
    GArray *routes;
    GArray *mux_outputs;
    bool contiguous_banks;
};

static bool gpio_is_input(uint32_t config)
{
    return extract32(config, 0, 4) == GPIO_GPIO_FUNC &&
           (config & GPIO_INPUT_EN);
}

static bool gpio_input_level(const ArtInChipGPIOBank *bank, unsigned int pin)
{
    if (bank->driven & BIT(pin)) {
        return bank->inputs & BIT(pin);
    }
    return extract32(bank->config[pin], GPIO_PULL_SHIFT, 2) == GPIO_PULL_UP;
}

static bool gpio_debounce_enabled(ArtInChipGPIOState *s, uint32_t config)
{
    return clock_has_source(s->debounce_clock) && gpio_is_input(config) &&
           (extract32(config, 20, 4) || extract32(config, 28, 4));
}

static bool gpio_read_level(ArtInChipGPIOState *s, unsigned bank, unsigned pin)
{
    if (gpio_debounce_enabled(s, s->banks[bank].config[pin])) {
        return s->debounce_levels[1][bank] & BIT(pin);
    }
    return gpio_input_level(&s->banks[bank], pin);
}

static void gpio_update_mux_inputs(ArtInChipGPIOState *s)
{
    for (unsigned index = 0; index < s->routes->len; index++) {
        const ArtInChipGPIOMuxRoute *route =
            &g_array_index(s->routes, ArtInChipGPIOMuxRoute, index);
        bool level = false;

        for (size_t input = 0; input < route->count; input++) {
            const ArtInChipGPIOInputMux *pin = &route->pins[input];
            const ArtInChipGPIOBank *bank = &s->banks[pin->bank];

            level |= extract32(bank->config[pin->pin], 0, 4) == pin->function &&
                     gpio_input_level(bank, pin->pin);
        }
        qemu_set_irq(route->sink, level);
    }
}

void artinchip_gpio_connect_mux_input(DeviceState *dev, qemu_irq sink,
                                    const ArtInChipGPIOInputMux *pins,
                                    size_t count)
{
    ArtInChipGPIOState *s = ARTINCHIP_GPIO(dev);
    ArtInChipGPIOMuxRoute route = { pins, count, sink };

    g_array_append_val(s->routes, route);
}

static uint32_t gpio_irq_status(ArtInChipGPIOState *s, unsigned index)
{
    const ArtInChipGPIOBank *bank = &s->banks[index];
    uint32_t status = bank->irq_edges;

    for (unsigned int pin = 0; pin < GPIO_PINS; pin++) {
        uint32_t config = bank->config[pin];
        uint32_t bit = BIT(pin);
        unsigned int mode = extract32(config, 12, 3);

        if (!gpio_is_input(config)) {
            status &= ~bit;
        } else if ((mode == GPIO_LOW && !gpio_read_level(s, index, pin)) ||
                   (mode == GPIO_HIGH && gpio_read_level(s, index, pin))) {
            status |= bit;
        }
    }
    return status & bank->irq_enable;
}

static void gpio_latch_edge(ArtInChipGPIOBank *bank, unsigned pin, bool level)
{
    uint32_t config = bank->config[pin];
    unsigned mode = extract32(config, 12, 3);

    if (gpio_is_input(config) && (bank->irq_enable & BIT(pin)) &&
        (mode == GPIO_BOTH || mode == (level ? GPIO_RISING : GPIO_FALLING))) {
        bank->irq_edges |= BIT(pin);
    }
}

static void gpio_debounce_pin(ArtInChipGPIOState *s, unsigned index,
                              unsigned pin, uint64_t now)
{
    ArtInChipGPIOBank *bank = &s->banks[index];
    uint32_t config = bank->config[pin];
    unsigned line = index * GPIO_PINS + pin;
    unsigned samples[] = { extract32(config, 20, 4),
                           extract32(config, 28, 4) };
    bool input = gpio_input_level(bank, pin);

    for (unsigned stage = 0; stage < GPIO_DB_STAGES; stage++) {
        uint64_t *deadline = &s->debounce_deadline[stage][line];
        uint32_t *levels = &s->debounce_levels[stage][index];
        bool previous = *levels & BIT(pin);

        if (input == previous) {
            *deadline = 0;
        } else if (!samples[stage] || (*deadline && *deadline <= now)) {
            *levels = deposit32(*levels, pin, 1, input);
            *deadline = 0;
            if (stage == GPIO_DB_STAGES - 1) {
                gpio_latch_edge(bank, pin, input);
            }
        } else if (!*deadline && clock_is_enabled(s->debounce_clock)) {
            unsigned cycles = samples[stage];

            if (stage == 1) {
                cycles <<= extract32(config, 24, 4) + 1;
            }
            *deadline = now + MAX(1, clock_ticks_to_ns(s->debounce_clock,
                                                      cycles));
        }
        input = *levels & BIT(pin);
    }
}

static void gpio_debounce_schedule(ArtInChipGPIOState *s)
{
    uint64_t next = INT64_MAX;

    for (unsigned stage = 0; stage < GPIO_DB_STAGES; stage++) {
        for (unsigned line = 0; line < GPIO_LINES; line++) {
            uint64_t deadline = s->debounce_deadline[stage][line];

            if (deadline && deadline < next) {
                next = deadline;
            }
        }
    }
    if (next == INT64_MAX) {
        timer_del(&s->debounce_timer);
    } else {
        timer_mod(&s->debounce_timer, next);
    }
}

static void gpio_debounce_expire(void *opaque)
{
    ArtInChipGPIOState *s = opaque;
    uint64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    for (unsigned line = 0; line < GPIO_LINES; line++) {
        uint64_t first = s->debounce_deadline[0][line];
        uint64_t second = s->debounce_deadline[1][line];

        if ((first && first <= now) || (second && second <= now)) {
            unsigned index = line / GPIO_PINS;

            gpio_debounce_pin(s, index, line % GPIO_PINS, now);
            qemu_set_irq(s->irqs[index], gpio_irq_status(s, index) != 0);
        }
    }
    gpio_debounce_schedule(s);
}

static void gpio_debounce_clock_update(void *opaque, ClockEvent event)
{
    ArtInChipGPIOState *s = opaque;
    uint64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    memset(s->debounce_deadline, 0, sizeof(s->debounce_deadline));
    for (unsigned index = 0; index < GPIO_BANKS; index++) {
        for (unsigned pin = 0; pin < GPIO_PINS; pin++) {
            if (gpio_debounce_enabled(s, s->banks[index].config[pin])) {
                gpio_debounce_pin(s, index, pin, now);
            }
        }
    }
    gpio_debounce_schedule(s);
}

static void gpio_debounce_seed(ArtInChipGPIOState *s, unsigned index,
                               unsigned pin)
{
    bool raw = gpio_input_level(&s->banks[index], pin);

    for (unsigned stage = 0; stage < GPIO_DB_STAGES; stage++) {
        uint32_t *levels = &s->debounce_levels[stage][index];

        *levels = deposit32(*levels, pin, 1, raw);
        s->debounce_deadline[stage][index * GPIO_PINS + pin] = 0;
    }
}

static void gpio_drive_pin(ArtInChipGPIOState *s, unsigned bank_idx,
                           unsigned pin_idx)
{
    const ArtInChipGPIOBank *bank = &s->banks[bank_idx];
    unsigned line = bank_idx * GPIO_PINS + pin_idx;
    unsigned function = extract32(bank->config[pin_idx], 0, 4);
    int drive = -1;

    if (function == GPIO_GPIO_FUNC) {
        if (bank->config[pin_idx] & GPIO_OUTPUT_EN) {
            drive = !!(bank->outputs & BIT(pin_idx));
        }
    } else {
        for (unsigned index = 0; index < s->mux_outputs->len; index++) {
            const ArtInChipGPIOMuxOutput *output =
                &g_array_index(s->mux_outputs, ArtInChipGPIOMuxOutput, index);

            for (size_t alt = 0; alt < output->count; alt++) {
                const ArtInChipGPIOInputMux *pin = &output->pins[alt];

                if (pin->bank == bank_idx && pin->pin == pin_idx &&
                    pin->function == function) {
                    drive = output->level;
                }
            }
        }
    }
    qemu_set_irq(s->pins[line], drive > 0);
    qemu_set_irq(s->pin_drive[line], drive);
}

static void gpio_update_outputs(ArtInChipGPIOState *s, unsigned int index)
{
    for (unsigned int pin = 0; pin < GPIO_PINS; pin++) {
        gpio_drive_pin(s, index, pin);
    }
}

static void gpio_set_mux_output(void *opaque, int index, int level)
{
    ArtInChipGPIOState *s = opaque;
    ArtInChipGPIOMuxOutput *output =
        &g_array_index(s->mux_outputs, ArtInChipGPIOMuxOutput, index);

    output->level = level > 0;
    qemu_set_irq(output->internal_sink, output->level);
    for (size_t alt = 0; alt < output->count; alt++) {
        gpio_drive_pin(s, output->pins[alt].bank, output->pins[alt].pin);
    }
}

qemu_irq artinchip_gpio_mux_output(DeviceState *dev,
                                  const ArtInChipGPIOInputMux *pins,
                                  size_t count, qemu_irq internal_sink)
{
    ArtInChipGPIOState *s = ARTINCHIP_GPIO(dev);
    ArtInChipGPIOMuxOutput output = {
        .pins = pins,
        .count = count,
        .input = qemu_allocate_irq(gpio_set_mux_output, s, s->mux_outputs->len),
        .internal_sink = internal_sink,
    };

    g_array_append_val(s->mux_outputs, output);
    return output.input;
}

static void gpio_set_input(void *opaque, int line, int level)
{
    ArtInChipGPIOState *s = opaque;
    unsigned int index = line / GPIO_PINS;
    unsigned int pin = line % GPIO_PINS;
    ArtInChipGPIOBank *bank = &s->banks[index];
    bool old = gpio_input_level(bank, pin);
    bool current;

    bank->driven = deposit32(bank->driven, pin, 1, level >= 0);
    bank->inputs = deposit32(bank->inputs, pin, 1, level > 0);
    current = gpio_input_level(bank, pin);
    if (old != current) {
        gpio_update_mux_inputs(s);
        if (gpio_debounce_enabled(s, bank->config[pin])) {
            gpio_debounce_pin(s, index, pin,
                              qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
            gpio_debounce_schedule(s);
        } else {
            gpio_latch_edge(bank, pin, current);
        }
    }
    qemu_set_irq(s->irqs[index], gpio_irq_status(s, index) != 0);
}

static unsigned int gpio_bank_index(ArtInChipGPIOState *s, hwaddr addr)
{
    unsigned int group = addr / GPIO_BANK_STRIDE;

    if (s->contiguous_banks) {
        return MIN(group, GPIO_BANKS);
    }
    return group == GPIO_BANK_PU ? GPIO_BANKS - 1 :
           group < GPIO_BANKS - 1 ? group : GPIO_BANKS;
}

static uint64_t artinchip_gpio_read(void *opaque, hwaddr addr, unsigned size)
{
    ArtInChipGPIOState *s = opaque;
    unsigned int index = gpio_bank_index(s, addr);
    unsigned int offset = addr % GPIO_BANK_STRIDE;
    const ArtInChipGPIOBank *bank;
    uint32_t mask = 0;

    if (index == GPIO_BANKS) {
        return 0;
    }
    bank = &s->banks[index];
    switch (offset) {
    case GPIO_INPUT:
        for (unsigned int pin = 0; pin < GPIO_PINS; pin++) {
            uint32_t config = bank->config[pin];

            if ((gpio_is_input(config) ||
                 (extract32(config, 0, 4) >= 2 &&
                  (config & GPIO_FORCE_INPUT))) &&
                gpio_read_level(s, index, pin)) {
                mask |= BIT(pin);
            }
        }
        return mask;
    case GPIO_OUTPUT:
        return bank->outputs;
    case GPIO_IRQ_ENABLE:
        return bank->irq_enable;
    case GPIO_IRQ_STATUS:
        return gpio_irq_status(s, index);
    case GPIO_PIN_BASE ... GPIO_BANK_STRIDE - 4:
        return bank->config[(offset - GPIO_PIN_BASE) / 4];
    default:
        return 0;
    }
}

static void artinchip_gpio_write(void *opaque, hwaddr addr, uint64_t value,
                                 unsigned size)
{
    ArtInChipGPIOState *s = opaque;
    unsigned int index = gpio_bank_index(s, addr);
    unsigned int offset = addr % GPIO_BANK_STRIDE;
    ArtInChipGPIOBank *bank;

    if (index == GPIO_BANKS) {
        return;
    }
    bank = &s->banks[index];
    switch (offset) {
    case GPIO_OUTPUT:
        bank->outputs = value;
        break;
    case GPIO_IRQ_ENABLE:
        bank->irq_enable = value;
        break;
    case GPIO_IRQ_STATUS:
        bank->irq_edges &= ~value;
        break;
    case GPIO_OUTPUT_CLR:
        bank->outputs &= ~value;
        break;
    case GPIO_OUTPUT_SET:
        bank->outputs |= value;
        break;
    case GPIO_OUTPUT_TOG:
        bank->outputs ^= value;
        break;
    case GPIO_PIN_BASE ... GPIO_BANK_STRIDE - 4: {
        unsigned pin = (offset - GPIO_PIN_BASE) / 4;
        uint32_t old = bank->config[pin];

        bank->config[pin] = value & GPIO_PIN_MASK;
        if ((gpio_debounce_enabled(s, old) ||
             gpio_debounce_enabled(s, bank->config[pin])) &&
            ((old ^ bank->config[pin]) &
             (GPIO_DB_MASK | GPIO_INPUT_EN | 0xf))) {
            gpio_debounce_seed(s, index, pin);
            gpio_debounce_schedule(s);
        } else if (gpio_debounce_enabled(s, bank->config[pin])) {
            gpio_debounce_pin(s, index, pin,
                              qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
            gpio_debounce_schedule(s);
        }
        gpio_update_mux_inputs(s);
        break;
    }
    default:
        qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                      __func__, addr);
        return;
    }
    gpio_update_outputs(s, index);
    qemu_set_irq(s->irqs[index], gpio_irq_status(s, index) != 0);
}

static const MemoryRegionOps artinchip_gpio_ops = {
    .read = artinchip_gpio_read,
    .write = artinchip_gpio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void artinchip_gpio_reset_in(void *opaque, int line, int level)
{
    if (level) {
        device_cold_reset(opaque);
    }
}

static void artinchip_gpio_init(Object *obj)
{
    ArtInChipGPIOState *s = ARTINCHIP_GPIO(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(s);

    timer_init_ns(&s->debounce_timer, QEMU_CLOCK_VIRTUAL,
                  gpio_debounce_expire, s);
    s->debounce_clock = qdev_init_clock_in(DEVICE(s), "debounce-clock",
                                         gpio_debounce_clock_update,
                                         s, ClockUpdate);
    s->routes = g_array_new(false, false, sizeof(ArtInChipGPIOMuxRoute));
    s->mux_outputs = g_array_new(false, false, sizeof(ArtInChipGPIOMuxOutput));
    memory_region_init_io(&s->iomem, obj, &artinchip_gpio_ops, s,
                          TYPE_ARTINCHIP_GPIO, GPIO_SIZE);
    sysbus_init_mmio(sbd, &s->iomem);
    for (unsigned int index = 0; index < GPIO_BANKS; index++) {
        sysbus_init_irq(sbd, &s->irqs[index]);
    }
    qdev_init_gpio_in_named(DEVICE(s), gpio_set_input, "pin-in",
                            GPIO_BANKS * GPIO_PINS);
    qdev_init_gpio_in_named(DEVICE(s), artinchip_gpio_reset_in, "reset", 1);
    qdev_init_gpio_out_named(DEVICE(s), s->pins, "pin-out",
                             GPIO_BANKS * GPIO_PINS);
    qdev_init_gpio_out_named(DEVICE(s), s->pin_drive, "pin-drive",
                             GPIO_BANKS * GPIO_PINS);
}

static void artinchip_gpio_finalize(Object *obj)
{
    ArtInChipGPIOState *s = ARTINCHIP_GPIO(obj);

    timer_del(&s->debounce_timer);
    g_array_unref(s->routes);
    for (unsigned index = 0; index < s->mux_outputs->len; index++) {
        qemu_free_irq(g_array_index(s->mux_outputs, ArtInChipGPIOMuxOutput,
                                    index).input);
    }
    g_array_unref(s->mux_outputs);
}

static void artinchip_gpio_reset(Object *obj, ResetType type)
{
    ArtInChipGPIOState *s = ARTINCHIP_GPIO(obj);

    timer_del(&s->debounce_timer);
    memset(s->debounce_deadline, 0, sizeof(s->debounce_deadline));
    memset(s->debounce_levels, 0, sizeof(s->debounce_levels));
    for (unsigned int index = 0; index < GPIO_BANKS; index++) {
        ArtInChipGPIOBank *bank = &s->banks[index];

        bank->outputs = 0;
        bank->irq_enable = 0;
        bank->irq_edges = 0;
        memset(bank->config, 0, sizeof(bank->config));
    }
    if (!s->contiguous_banks) {
        for (unsigned int pin = 8; pin <= 11; pin++) {
            s->banks[0].config[pin] = 0x336;
        }
    }
    for (unsigned int index = 0; index < GPIO_BANKS; index++) {
        gpio_update_outputs(s, index);
        qemu_irq_lower(s->irqs[index]);
    }
    gpio_update_mux_inputs(s);
}

static int artinchip_gpio_post_load(void *opaque, int version_id)
{
    ArtInChipGPIOState *s = opaque;

    for (unsigned int index = 0; index < GPIO_BANKS; index++) {
        if (version_id < 2) {
            s->banks[index].driven = s->banks[index].inputs;
        }
        if (!s->debounce_loaded && clock_has_source(s->debounce_clock)) {
            for (unsigned pin = 0; pin < GPIO_PINS; pin++) {
                gpio_debounce_seed(s, index, pin);
            }
        }
        gpio_update_outputs(s, index);
        qemu_set_irq(s->irqs[index], gpio_irq_status(s, index) != 0);
    }
    s->debounce_loaded = false;
    gpio_debounce_schedule(s);
    return 0;
}

static bool gpio_debounce_needed(void *opaque)
{
    return clock_has_source(ARTINCHIP_GPIO(opaque)->debounce_clock);
}

static int gpio_debounce_post_load(void *opaque, int version_id)
{
    ARTINCHIP_GPIO(opaque)->debounce_loaded = true;
    return 0;
}

static const VMStateDescription vmstate_artinchip_gpio_debounce = {
    .name = TYPE_ARTINCHIP_GPIO "/debounce",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = gpio_debounce_needed,
    .post_load = gpio_debounce_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT64_2DARRAY(debounce_deadline, ArtInChipGPIOState,
                               GPIO_DB_STAGES, GPIO_LINES),
        VMSTATE_UINT32_2DARRAY(debounce_levels, ArtInChipGPIOState,
                               GPIO_DB_STAGES, GPIO_BANKS),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_artinchip_gpio_bank = {
    .name = "artinchip-gpio/bank",
    .version_id = 2,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(inputs, ArtInChipGPIOBank),
        VMSTATE_UINT32(outputs, ArtInChipGPIOBank),
        VMSTATE_UINT32(irq_enable, ArtInChipGPIOBank),
        VMSTATE_UINT32(irq_edges, ArtInChipGPIOBank),
        VMSTATE_UINT32_ARRAY(config, ArtInChipGPIOBank, GPIO_PINS),
        VMSTATE_UINT32_V(driven, ArtInChipGPIOBank, 2),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_artinchip_gpio = {
    .name = TYPE_ARTINCHIP_GPIO,
    .version_id = 2,
    .minimum_version_id = 1,
    .post_load = artinchip_gpio_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT_ARRAY(banks, ArtInChipGPIOState, GPIO_BANKS, 1,
                             vmstate_artinchip_gpio_bank, ArtInChipGPIOBank),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_artinchip_gpio_debounce,
        NULL,
    },
};

static const Property gpio_properties[] = {
    DEFINE_PROP_BOOL("contiguous-banks", ArtInChipGPIOState, contiguous_banks,
                     false),
};

static void artinchip_gpio_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->vmsd = &vmstate_artinchip_gpio;
    device_class_set_props(dc, gpio_properties);
    dc->user_creatable = false;
    rc->phases.hold = artinchip_gpio_reset;
}

static const TypeInfo artinchip_gpio_types[] = {
    {
        .name = TYPE_ARTINCHIP_GPIO,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipGPIOState),
        .instance_init = artinchip_gpio_init,
        .instance_finalize = artinchip_gpio_finalize,
        .class_init = artinchip_gpio_class_init,
    },
};

DEFINE_TYPES(artinchip_gpio_types)
