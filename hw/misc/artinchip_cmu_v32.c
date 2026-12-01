/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/sysbus.h"
#include "hw/misc/artinchip_cmu_v32.h"
#include "migration/vmstate.h"

#define CMU_SIZE 0x1000
#define CMU_WRITE_CONFIG 0xfe8
#define CMU_WRITE_DISABLED 0xfec
#define CMU_VERSION 0xffc
#define CMU_CPU 0x180
#define CMU_PLL_FRA1 0x024
#define CMU_PLL_FRA1_CFG 0x064
#define CMU_PLL_FRAC_ENABLE BIT(20)
#define CMU_PLL_FRAC_MASK 0x1ffff
#define CMU_AUTHORIZED BIT(16)
#define CMU_RESET_N BIT(24)
#define CMU_MODULE BIT(16)
#define CMU_PRE BIT(17)
#define CMU_APB BIT(20)
#define CMU_AHB BIT(21)
#define CMU_AXI BIT(22)
#define CMU_PLL_LOCK BIT(17)
#define HOSC 24000000ULL

typedef struct CMUClock {
    const char *name;
    unsigned offset;
    unsigned gates;
    unsigned pll;
    unsigned divider_width;
    unsigned reset_offset;
    bool ahb1;
} CMUClock;

static const CMUClock clocks[] = {
    { "dma", 0x400, CMU_AHB | CMU_AXI },
    { "udc", 0x41c, CMU_AHB },
    { "usbh0", 0x420, CMU_AHB },
    { "usbphy0", 0x430, CMU_MODULE },
    { "canfd0", 0x450, CMU_PRE | CMU_MODULE | CMU_AHB, 4, 6 },
    { "xspi", 0x45c, CMU_PRE | CMU_MODULE | CMU_AHB | CMU_AXI, 0x20, 4 },
    { "qspi0", 0x460, CMU_PRE | CMU_MODULE | CMU_AHB | CMU_AXI, 0x20, 4 },
    { "qspi1", 0x464, CMU_PRE | CMU_MODULE | CMU_AHB | CMU_AXI, 0x20, 4 },
    { "qspi2", 0x468, CMU_PRE | CMU_MODULE | CMU_AHB | CMU_AXI, 0x20, 4,
      0x460 },
    { "qspi3", 0x46c, CMU_PRE | CMU_MODULE | CMU_AHB | CMU_AXI, 0x20, 4,
      0x464 },
    { "qspi4", 0x470, CMU_PRE | CMU_MODULE | CMU_AHB | CMU_AXI, 0x20, 4,
      0x460 },
    { "qspi5", 0x474, CMU_PRE | CMU_MODULE | CMU_AHB | CMU_AXI, 0x20, 4,
      0x464 },
    { "sdmc0", 0x480, CMU_PRE | CMU_MODULE | CMU_AHB, 0x20, 4 },
    { "sdmc1", 0x484, CMU_PRE | CMU_MODULE | CMU_AHB, 0x20, 4 },
    { "syscfg", 0x800, CMU_APB },
    { "pwmcs", 0x814, CMU_AHB | CMU_RESET_N, .ahb1 = true },
    { "i2s0-bus", 0x820, CMU_APB },
    { "i2s0-module", 0x820, CMU_PRE | CMU_MODULE, CMU_PLL_FRA1, 6 },
    { "codec-bus", 0x830, CMU_APB },
    { "codec-module", 0x830, CMU_PRE | CMU_MODULE, CMU_PLL_FRA1, 6 },
    { "gpio", 0x83c, CMU_AHB },
    { "uart0", 0x840, CMU_PRE | CMU_MODULE | CMU_APB, 4, 6 },
    { "uart1", 0x844, CMU_PRE | CMU_MODULE | CMU_APB, 4, 6 },
    { "uart2", 0x848, CMU_PRE | CMU_MODULE | CMU_APB, 4, 6 },
    { "uart3", 0x84c, CMU_PRE | CMU_MODULE | CMU_APB, 4, 6 },
    { "uart4", 0x850, CMU_PRE | CMU_MODULE | CMU_APB, 4, 6 },
    { "dsi", 0x888, CMU_PRE | CMU_MODULE | CMU_APB, 0x28, 3 },
    { "dvp", 0x890, CMU_PRE | CMU_MODULE | CMU_APB | CMU_AXI | CMU_RESET_N,
      4, 4 },
    { "de", 0x8c0, CMU_PRE | CMU_MODULE | CMU_APB | CMU_AXI, 4, 4 },
    { "ge", 0x8c4, CMU_PRE | CMU_MODULE | CMU_APB | CMU_AXI, 4, 4 },
    { "ve", 0x8c8, CMU_PRE | CMU_MODULE | CMU_APB | CMU_AXI, 4, 4 },
    { "sid-bus", 0x904, CMU_APB },
    { "sid-module", 0x904, CMU_MODULE },
    { "rtc", 0x908, CMU_APB },
    { "gtc", 0x90c, CMU_APB },
    { "i2c0", 0x960, CMU_APB },
    { "i2c1", 0x964, CMU_APB },
    { "xpwm0", 0x990, CMU_AHB, .ahb1 = true },
    { "xpwm1", 0x994, CMU_AHB, .ahb1 = true },
    { "xpwm2", 0x998, CMU_AHB, .ahb1 = true },
    { "xpwm3", 0x99c, CMU_AHB, .ahb1 = true },
    { "adcim-bus", 0x9a0, CMU_APB },
    { "adcim", 0x9a0, CMU_PRE | CMU_MODULE | CMU_APB, 4, 6 },
    { "gpai", 0x9a4, CMU_APB },
    { "rtp", 0x9a8, CMU_APB, .ahb1 = true },
    { "tsen", 0x9ac, CMU_APB },
    { "xpwm4", 0x9c0, CMU_AHB, .ahb1 = true },
    { "xpwm5", 0x9c4, CMU_AHB, .ahb1 = true },
    { "xpwm6", 0x9c8, CMU_AHB, .ahb1 = true },
    { "xpwm7", 0x9cc, CMU_AHB, .ahb1 = true },
};

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipCMUV32State, ARTINCHIP_CMU_V32)

struct ArtInChipCMUV32State {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *outputs[ARRAY_SIZE(clocks)];
    Clock *pixel;
    qemu_irq reset[ARRAY_SIZE(clocks)];
    qemu_irq enable[ARRAY_SIZE(clocks)];
    uint32_t regs[CMU_SIZE / 4];
    bool locked[CMU_SIZE / 4];
};

static bool cmu_pll_gen(hwaddr offset)
{
    return offset == 0 || offset == 4 ||
           (offset >= 0x20 && offset <= 0x28);
}

static bool cmu_protected(hwaddr offset)
{
    return offset <= 0xa4 || offset == 0xe0 || offset == CMU_CPU ||
           offset == 0x20c;
}

static uint64_t cmu_pll_rate(ArtInChipCMUV32State *s, unsigned offset)
{
    uint32_t gen = s->regs[offset / 4];
    unsigned n = extract32(gen, 8, 8) + 1;
    unsigned m = extract32(gen, 4, 2) + 1;
    unsigned p = extract32(gen, 0, 1) + 1;
    uint64_t rate;

    if (!(gen & BIT(20))) {
        return HOSC;
    }
    if (!(gen & BIT(16))) {
        return 0;
    }
    if (offset < 0x20 && !(gen & BIT(19))) {
        m = 1;
    }
    rate = HOSC * n / (m * p);
    if (offset == CMU_PLL_FRA1) {
        uint32_t cfg = s->regs[CMU_PLL_FRA1_CFG / 4];

        if (cfg & CMU_PLL_FRAC_ENABLE) {
            rate += HOSC * (cfg & CMU_PLL_FRAC_MASK) /
                    (m * p * CMU_PLL_FRAC_MASK);
        }
    }
    return rate;
}

static void cmu_update(ArtInChipCMUV32State *s)
{
    uint32_t disp = s->regs[0x220 / 4];
    unsigned pixel_div = extract32(s->regs[0x224 / 4], 0, 8) + 1;
    uint32_t cpu = s->regs[CMU_CPU / 4];
    unsigned cpu_source = extract32(cpu, 12, 2);
    uint64_t ahb1 = cpu_source == 0 ? HOSC / 2 :
                    cpu_source == 1 ? cmu_pll_rate(s, 0) /
                    (extract32(cpu, 0, 3) + 1) / 2 : 0;

    for (unsigned index = 0; index < ARRAY_SIZE(clocks); index++) {
        const CMUClock *clock = &clocks[index];
        uint32_t reg = s->regs[clock->offset / 4];
        bool enabled = (reg & clock->gates) == clock->gates;
        uint64_t rate = clock->ahb1 ? ahb1 : HOSC;

        if (clock->divider_width) {
            rate = cmu_pll_rate(s, clock->pll) /
                   (extract32(reg, 0, clock->divider_width) + 1);
        }
        clock_update_hz(s->outputs[index], enabled ? rate : 0);
        qemu_set_irq(s->enable[index], enabled);
    }
    clock_update_hz(s->pixel, disp & CMU_PRE ? cmu_pll_rate(s, 0x28) /
                    (extract32(disp, 0, 6) + 1) / pixel_div : 0);
}

static uint64_t cmu_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipCMUV32State *s = opaque;
    uint32_t reg = s->regs[offset / 4];

    if (cmu_pll_gen(offset) && (reg & BIT(16))) {
        reg |= CMU_PLL_LOCK;
    }
    return offset == CMU_VERSION ? 0x302 : reg;
}

static void cmu_write(void *opaque, hwaddr offset, uint64_t value,
                      unsigned size)
{
    ArtInChipCMUV32State *s = opaque;
    uint32_t *reg = &s->regs[offset / 4];
    uint32_t old = *reg;
    uint32_t *auth = &s->regs[CMU_WRITE_CONFIG / 4];

    switch (offset) {
    case CMU_WRITE_CONFIG: {
        unsigned target = extract32(value, 0, 12);
        unsigned key = extract32(value, 20, 12);
        bool valid = !(target & 3) && target < CMU_WRITE_CONFIG;

        *auth = target;
        s->regs[CMU_WRITE_DISABLED / 4] = 0;
        if (valid && key == 0xa1c && !s->locked[target / 4]) {
            *auth |= CMU_AUTHORIZED;
        } else if (valid && key == 0xd15) {
            s->locked[target / 4] = true;
            s->regs[CMU_WRITE_DISABLED / 4] = 1;
        }
        return;
    }
    case CMU_WRITE_DISABLED:
    case CMU_VERSION:
        return;
    }
    if (s->locked[offset / 4] ||
        (cmu_protected(offset) && *auth != (offset | CMU_AUTHORIZED))) {
        return;
    }
    if (*auth == (offset | CMU_AUTHORIZED)) {
        *auth = offset;
    }
    *reg = cmu_pll_gen(offset) ? value & ~CMU_PLL_LOCK : value;
    cmu_update(s);
    if ((old & CMU_RESET_N) && !(value & CMU_RESET_N)) {
        for (unsigned index = 0; index < ARRAY_SIZE(clocks); index++) {
            const CMUClock *clock = &clocks[index];

            if ((clock->reset_offset ?: clock->offset) == offset) {
                qemu_irq_pulse(s->reset[index]);
            }
        }
    }
}

static const MemoryRegionOps cmu_ops = {
    .read = cmu_read,
    .write = cmu_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void cmu_init(Object *obj)
{
    ArtInChipCMUV32State *s = ARTINCHIP_CMU_V32(obj);
    DeviceState *dev = DEVICE(obj);

    memory_region_init_io(&s->mmio, obj, &cmu_ops, s, TYPE_ARTINCHIP_CMU_V32,
                          CMU_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->mmio);
    for (unsigned index = 0; index < ARRAY_SIZE(clocks); index++) {
        const char *name = clocks[index].name;
        g_autofree char *reset = g_strdup_printf("%s-reset", name);
        g_autofree char *enable = g_strdup_printf("%s-enable", name);

        s->outputs[index] = qdev_init_clock_out(dev, clocks[index].name);
        qdev_init_gpio_out_named(dev, &s->reset[index], reset, 1);
        qdev_init_gpio_out_named(dev, &s->enable[index], enable, 1);
    }
    s->pixel = qdev_init_clock_out(dev, "pixel");
}

static void cmu_reset(Object *obj, ResetType type)
{
    ArtInChipCMUV32State *s = ARTINCHIP_CMU_V32(obj);

    memset(s->regs, 0, sizeof(s->regs));
    memset(s->locked, 0, sizeof(s->locked));
    s->regs[0x908 / 4] = CMU_APB;
    cmu_update(s);
}

static int cmu_post_load(void *opaque, int version)
{
    cmu_update(opaque);
    return 0;
}

static const VMStateDescription vmstate_cmu = {
    .name = TYPE_ARTINCHIP_CMU_V32,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = cmu_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, ArtInChipCMUV32State, CMU_SIZE / 4),
        VMSTATE_BOOL_ARRAY(locked, ArtInChipCMUV32State, CMU_SIZE / 4),
        VMSTATE_END_OF_LIST()
    },
};

static void cmu_class_init(ObjectClass *klass, const void *data)
{
    DEVICE_CLASS(klass)->vmsd = &vmstate_cmu;
    RESETTABLE_CLASS(klass)->phases.hold = cmu_reset;
}

static const TypeInfo cmu_types[] = {{
    .name = TYPE_ARTINCHIP_CMU_V32,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ArtInChipCMUV32State),
    .instance_init = cmu_init,
    .class_init = cmu_class_init,
} };

module_obj(TYPE_ARTINCHIP_CMU_V32);
DEFINE_TYPES(cmu_types)
