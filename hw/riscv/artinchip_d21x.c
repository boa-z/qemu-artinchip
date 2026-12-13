/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/bitops.h"
#include "qapi/error.h"
#include "hw/audio/artinchip_codec.h"
#include "hw/audio/artinchip_i2s.h"
#include "hw/char/artinchip_uart.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/or-irq.h"
#include "hw/core/split-irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-properties-system.h"
#include "hw/display/artinchip_de.h"
#include "hw/display/artinchip_dvp.h"
#include "hw/display/artinchip_ge.h"
#include "hw/display/artinchip_rgb.h"
#include "hw/display/artinchip_ve.h"
#include "hw/dma/artinchip_dma.h"
#include "hw/gpio/artinchip_gpio.h"
#include "hw/i2c/artinchip_i2c.h"
#include "hw/intc/riscv_aclint.h"
#include "hw/intc/sifive_plic.h"
#include "hw/misc/artinchip_adcim.h"
#include "hw/misc/artinchip_gpai.h"
#include "hw/input/artinchip_rtp.h"
#include "hw/misc/artinchip_ce.h"
#include "hw/misc/artinchip_cmu.h"
#include "hw/misc/artinchip_psadc.h"
#include "hw/misc/artinchip_syscfg.h"
#include "hw/misc/artinchip_tsen.h"
#include "hw/misc/artinchip_wri.h"
#include "hw/net/artinchip_can.h"
#include "hw/net/artinchip_gmac.h"
#include "hw/nvram/artinchip_sid.h"
#include "hw/riscv/artinchip_d21x.h"
#include "hw/rtc/artinchip_rtc.h"
#include "hw/sd/artinchip_sdmc.h"
#include "hw/ssi/artinchip_qspi.h"
#include "hw/timer/artinchip_cap.h"
#include "hw/timer/artinchip_epwm.h"
#include "hw/timer/artinchip_pwm.h"
#include "hw/timer/artinchip_qep.h"
#include "hw/timer/artinchip_gtc.h"
#include "hw/usb/artinchip_usb.h"
#include "hw/usb/artinchip_udc.h"
#include "hw/watchdog/artinchip_wdt.h"
#include "net/net.h"
#include "system/address-spaces.h"
#include "system/system.h"
#include "target/riscv/cpu-qom.h"

#define D21X_DMA_BASE       0x10000000
#define D21X_DMA_IRQ        32
#define D21X_UART0_DMA      16
#define D21X_CE_BASE        0x10020000
#define D21X_CE_IRQ         33
#define D21X_USBH_BASE      0x10210000
#define D21X_USBD_BASE      0x10200000
#define D21X_USBD_IRQ       34
#define D21X_DVP_BASE       0x18830000
#define D21X_DVP_IRQ        57
#define D21X_USBH_STRIDE    0x10000
#define D21X_USBH_IRQ       35
#define D21X_GMAC_BASE      0x10280000
#define D21X_GMAC_STRIDE    0x10000
#define D21X_GMAC_IRQ       39
#define D21X_QSPI_BASE      0x10400000
#define D21X_QSPI_STRIDE    0x10000
#define D21X_SDMC_BASE      0x10440000
#define D21X_SDMC_STRIDE    0x10000
#define D21X_SDMC_COUNT     3
#define D21X_SDMC_IRQ       46
#define D21X_SYSCFG_BASE    0x18000000
#define D21X_CMU_BASE       0x18020000
#define D21X_EPWM_BASE      0x18200000
#define D21X_EPWM_GLB_BASE  0x1820f000
#define D21X_EPWM_IRQ       25
#define D21X_CAP_BASE       0x18201000
#define D21X_CAP_IRQ        26
#define D21X_PSADC_BASE     0x18210000
#define D21X_PSADC_IRQ      28
#define D21X_PSADC_Q1_DMA   4
#define D21X_PSADC_Q2_DMA   5
#define D21X_I2S_BASE       0x18600000
#define D21X_I2S_STRIDE     0x1000
#define D21X_I2S_IRQ        52
#define D21X_I2S_DMA        12
#define D21X_CODEC_BASE     0x18610000
#define D21X_CODEC_DMA      14
#define D21X_CODEC_ADC_DMA  15
#define D21X_GPIO_BASE      0x18700000
#define D21X_GPIO_IRQ       68
#define D21X_LVDS_BASE      0x18810000
#define D21X_RGB_BASE       0x18800000
#define D21X_DE_BASE        0x18a00000
#define D21X_DE_IRQ         59
#define D21X_GE_BASE        0x18b00000
#define D21X_GE_IRQ         60
#define D21X_VE_BASE        0x18c00000
#define D21X_VE_IRQ         61
#define D21X_WDT_BASE       0x19000000
#define D21X_WDT_IRQ        64
#define D21X_WRI_BASE       0x1900f000
#define D21X_SID_BASE       0x19010000
#define D21X_GTC_BASE       0x19050000
#define D21X_I2C_BASE       0x19220000
#define D21X_I2C_STRIDE     0x1000
#define D21X_I2C_IRQ        84
#define D21X_CAN_BASE       0x19230000
#define D21X_CAN_STRIDE     0x1000
#define D21X_CAN_IRQ        88
#define D21X_ADCIM_BASE     0x19250000
#define D21X_GPAI_BASE      0x19251000
#define D21X_GPAI_IRQ       92
#define D21X_TSEN_BASE      0x19253000
#define D21X_TSEN_IRQ       94
#define D21X_PLIC_PRIORITIES 31

static void artinchip_d21x_init(Object *obj)
{
    ArtInChipD21xState *soc = ARTINCHIP_D21X_SOC(obj);

    object_initialize_child(obj, "cpus", &soc->cpus, TYPE_RISCV_HART_ARRAY);
    qdev_prop_set_uint32(DEVICE(&soc->cpus), "num-harts", 1);
    qdev_prop_set_string(DEVICE(&soc->cpus), "cpu-type",
                         TYPE_RISCV_CPU_THEAD_C906);
    qdev_prop_set_uint64(DEVICE(&soc->cpus), "resetvec", D21X_BROM_BASE);
}

static void artinchip_d21x_realize(DeviceState *dev, Error **errp)
{
    static const ArtInChipGPIOInputMux qep_pins[] = {
        { 3, 17, 7 }, { 3, 18, 7 }, { 3, 19, 7 }, { 3, 20, 7 },
        { 4,  9, 7 }, { 4, 10, 7 }, { 4, 11, 7 }, { 4, 12, 7 },
    };
    static const ArtInChipGPIOInputMux cap_pins[][3] = {
        { { 3, 14, 5 }, { 4, 6, 8 }, { 4, 13, 7 } },
        { { 3, 15, 5 }, { 4, 7, 8 }, { 4, 14, 7 } },
        { { 3, 16, 5 }, { 4, 8, 8 }, { 4, 15, 7 } },
    };
    static const unsigned qspi_irqs[ARTINCHIP_D21X_QSPI_COUNT] = {
        44, 45, 42, 43,
    };
    static const ArtInChipGPIOInputMux fault_pins[] = {
        { 3, 21, 7 }, { 3, 22, 7 }, { 3, 23, 7 },
        { 3, 24, 7 }, { 3, 25, 7 }, { 3, 17, 5 },
    };
    static const unsigned qspi_dma_ports[ARTINCHIP_D21X_QSPI_COUNT] = {
        10, 11, 8, 9,
    };
    ArtInChipD21xState *soc = ARTINCHIP_D21X_SOC(dev);
    MemoryRegion *sysmem = get_system_memory();
    DeviceState *plic;
    DeviceState *cmu;
    DeviceState *ddr_phy;
    DeviceState *display;
    DeviceState *lvds;
    DeviceState *rgb;
    DeviceState *display_output;
    DeviceState *ge;
    DeviceState *ve;
    DeviceState *dma;
    DeviceState *ce;
    DeviceState *codec;
    DeviceState *syscfg;
    DeviceState *gpio;
    DeviceState *gtc;
    DeviceState *epwm;
    DeviceState *cap;
    DeviceState *pwm, *qep;
    DeviceState *pwmcs_reset;
    DeviceState *wdt;
    DeviceState *wri;
    DeviceState *sid;
    uint32_t feature;
    DeviceState *rtc;
    DeviceState *adcim;
    DeviceState *gpai;
    DeviceState *tsen;
    DeviceState *psadc;
    DeviceState *dvp;
    DeviceState *udc;
    DeviceState *usb_role;
    char plic_contexts[] = "MS";

    if (!sysbus_realize(SYS_BUS_DEVICE(&soc->cpus), errp)) {
        return;
    }

    memory_region_init_rom(&soc->brom, OBJECT(soc), "artinchip-d21x.brom",
                           D21X_BROM_SIZE, &error_fatal);
    memory_region_add_subregion(sysmem, D21X_BROM_BASE, &soc->brom);
    memory_region_init_ram(&soc->sram, OBJECT(soc), "artinchip-d21x.sram",
                           D21X_SRAM_SIZE, &error_fatal);
    memory_region_add_subregion(sysmem, D21X_SRAM_BASE, &soc->sram);

    plic = DEVICE(sifive_plic_create(sysmem, D21X_PLIC_BASE, plic_contexts,
                                    1, 0, D21X_PLIC_SOURCES,
                                    D21X_PLIC_PRIORITIES, 0x0, 0x1000,
                                    0x2000, 0x80, 0x200000, 0x1000,
                                    D21X_PLIC_SIZE));
    sifive_plic_enable_level_sensitive(plic);
    sifive_plic_enable_thead_delegation(plic);

    riscv_aclint_swi_create(sysmem, D21X_CLINT_BASE, 0, 1, false);
    riscv_aclint_mtimer_create(sysmem, D21X_CLINT_BASE + RISCV_ACLINT_SWI_SIZE,
                              RISCV_ACLINT_DEFAULT_MTIMER_SIZE, 0, 1,
                              RISCV_ACLINT_DEFAULT_MTIMECMP,
                              RISCV_ACLINT_DEFAULT_MTIME,
                              D21X_TIMEBASE_FREQ, true);

    cmu = qdev_new(TYPE_ARTINCHIP_CMU);
    qdev_prop_set_bit(cmu, "d21x", true);
    object_property_add_child(OBJECT(soc), "cmu", OBJECT(cmu));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(cmu), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(cmu), 0, D21X_CMU_BASE);

    ddr_phy = qdev_new("artinchip-d21x-ddr-phy");
    object_property_add_child(OBJECT(soc), "ddr-phy", OBJECT(ddr_phy));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(ddr_phy), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(ddr_phy), 0, 0x18500000);
    sysbus_mmio_map(SYS_BUS_DEVICE(ddr_phy), 1, 0x18400000);
    qdev_connect_gpio_out_named(cmu, "ddr-phy-clock-enable", 0,
                qdev_get_gpio_in_named(ddr_phy, "clock-enable", 0));
    qdev_connect_gpio_out_named(cmu, "ddr-phy-reset", 0,
                qdev_get_gpio_in_named(ddr_phy, "reset", 0));
    qdev_connect_gpio_out_named(cmu, "ddr-phy-apb-clock-enable", 0,
                qdev_get_gpio_in_named(ddr_phy, "apb-clock-enable", 0));
    qdev_connect_gpio_out_named(cmu, "ddr-phy-apb-reset", 0,
                qdev_get_gpio_in_named(ddr_phy, "apb-reset", 0));
    qdev_connect_gpio_out_named(cmu, "ddrc-apb-clock-enable", 0,
                qdev_get_gpio_in_named(ddr_phy, "ddrc-apb-clock-enable", 0));
    qdev_connect_gpio_out_named(cmu, "ddrc-apb-reset", 0,
                qdev_get_gpio_in_named(ddr_phy, "ddrc-apb-reset", 0));

    epwm = qdev_new(TYPE_ARTINCHIP_EPWM);
    object_property_add_child(OBJECT(soc), "epwm", OBJECT(epwm));
    qdev_prop_set_bit(epwm, "v1-0", true);
    qdev_connect_clock_in(epwm, "bus-clock",
                          qdev_get_clock_out(cmu, "pwmcs-bus-clock"));
    qdev_connect_clock_in(epwm, "clock",
                          qdev_get_clock_out(cmu, "pwmcs-module-clock"));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(epwm), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(epwm), 0, D21X_EPWM_BASE);
    sysbus_mmio_map(SYS_BUS_DEVICE(epwm), 1, D21X_EPWM_GLB_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(epwm), 0,
                       qdev_get_gpio_in(plic, D21X_EPWM_IRQ));
    qdev_connect_gpio_out_named(epwm, "fault-irq", 0,
                               qdev_get_gpio_in(plic, 24));

    cap = qdev_new(TYPE_ARTINCHIP_CAP);
    object_property_add_child(OBJECT(soc), "cap", OBJECT(cap));
    qdev_prop_set_bit(cap, "v1-0", true);
    qdev_connect_clock_in(cap, "bus-clock",
                          qdev_get_clock_out(cmu, "pwmcs-bus-clock"));
    qdev_connect_clock_in(cap, "clock",
                          qdev_get_clock_out(cmu, "pwmcs-module-clock"));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(cap), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(cap), 0, D21X_CAP_BASE);
    sysbus_mmio_map_overlap(SYS_BUS_DEVICE(cap), 1, D21X_EPWM_GLB_BASE, 1);
    sysbus_connect_irq(SYS_BUS_DEVICE(cap), 0,
                       qdev_get_gpio_in(plic, D21X_CAP_IRQ));
    for (unsigned index = 0; index < ARRAY_SIZE(cap_pins); index++) {
        qdev_connect_gpio_out_named(epwm, "cap-clock-enable", index,
                      qdev_get_gpio_in_named(cap, "clock-enable", index));
    }
    for (unsigned index = 0; index < ARTINCHIP_CAP_EPWM_INPUTS; index++) {
        qdev_connect_gpio_out_named(epwm, "pwm", index,
                                   qdev_get_gpio_in_named(cap, "epwm-in",
                                                          index));
    }

    qep = qdev_new(TYPE_ARTINCHIP_QEP);
    object_property_add_child(OBJECT(soc), "qep", OBJECT(qep));
    qdev_connect_clock_in(qep, "bus-clock",
                         qdev_get_clock_out(cmu, "pwmcs-bus-clock"));
    qdev_connect_clock_in(qep, "clock",
                         qdev_get_clock_out(cmu, "pwmcs-module-clock"));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(qep), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(qep), 0, D21X_EPWM_BASE + 0x2000);
    sysbus_mmio_map_overlap(SYS_BUS_DEVICE(qep), 1, D21X_EPWM_GLB_BASE, 1);
    sysbus_connect_irq(SYS_BUS_DEVICE(qep), 0, qdev_get_gpio_in(plic, 27));
    for (unsigned index = 0; index < 2; index++) {
        qdev_connect_gpio_out_named(epwm, "qep-clock-enable", index,
                         qdev_get_gpio_in_named(qep, "clock-enable", index));
    }

    pwmcs_reset = qdev_new(TYPE_SPLIT_IRQ);
    object_property_add_child(OBJECT(soc), "pwmcs-reset", OBJECT(pwmcs_reset));
    qdev_prop_set_uint16(pwmcs_reset, "num-lines", 3);
    if (!qdev_realize_and_unref(pwmcs_reset, NULL, errp)) {
        return;
    }
    qdev_connect_gpio_out_named(cmu, "pwmcs-reset", 0,
                               qdev_get_gpio_in(pwmcs_reset, 0));
    qdev_connect_gpio_out(pwmcs_reset, 0,
                         qdev_get_gpio_in_named(epwm, "reset", 0));
    qdev_connect_gpio_out(pwmcs_reset, 1,
                         qdev_get_gpio_in_named(cap, "reset", 0));
    qdev_connect_gpio_out(pwmcs_reset, 2,
                         qdev_get_gpio_in_named(qep, "reset", 0));

    pwm = qdev_new(TYPE_ARTINCHIP_PWM);

    object_property_add_child(OBJECT(soc), "pwm", OBJECT(pwm));
    qdev_connect_clock_in(pwm, "clock", qdev_get_clock_out(cmu, "pwm-clock"));
    qdev_connect_gpio_out_named(cmu, "pwm-reset", 0,
                               qdev_get_gpio_in_named(pwm, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(pwm), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(pwm), 0, 0x19240000);
    sysbus_connect_irq(SYS_BUS_DEVICE(pwm), 0, qdev_get_gpio_in(plic, 90));

    display = qdev_new(TYPE_ARTINCHIP_DE);
    object_property_add_child(OBJECT(soc), "de", OBJECT(display));
    qdev_connect_clock_in(display, "bus-clock",
                          qdev_get_clock_out(cmu, "de-bus-clock"));
    qdev_connect_clock_in(display, "pixel-clock",
                          qdev_get_clock_out(cmu, "de-pixel-clock"));
    qdev_connect_gpio_out_named(cmu, "de-reset", 0,
                                qdev_get_gpio_in_named(display, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(display), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(display), 0, D21X_DE_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(display), 0,
                       qdev_get_gpio_in(plic, D21X_DE_IRQ));

    display_output = qdev_new(TYPE_OR_IRQ);
    object_property_add_child(OBJECT(soc), "display-output",
                              OBJECT(display_output));
    qdev_prop_set_uint16(display_output, "num-lines", 2);
    if (!qdev_realize_and_unref(display_output, NULL, errp)) {
        return;
    }
    qdev_connect_gpio_out(display_output, 0,
                          qdev_get_gpio_in_named(display, "output-enable", 0));

    lvds = qdev_new(TYPE_ARTINCHIP_LVDS);
    object_property_add_child(OBJECT(soc), "lvds", OBJECT(lvds));
    qdev_connect_clock_in(lvds, "clock", qdev_get_clock_out(cmu, "lvds-clock"));
    qdev_connect_gpio_out_named(cmu, "lvds-reset", 0,
                                qdev_get_gpio_in_named(lvds, "reset", 0));
    qdev_connect_gpio_out_named(lvds, "output", 0,
                                qdev_get_gpio_in(display_output, 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(lvds), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(lvds), 0, D21X_LVDS_BASE);

    rgb = qdev_new(TYPE_ARTINCHIP_RGB);
    object_property_add_child(OBJECT(soc), "rgb", OBJECT(rgb));
    qdev_connect_clock_in(rgb, "clock", qdev_get_clock_out(cmu, "rgb-clock"));
    qdev_connect_gpio_out_named(cmu, "rgb-reset", 0,
                                qdev_get_gpio_in_named(rgb, "reset", 0));
    qdev_connect_gpio_out_named(rgb, "video", 0,
                                qdev_get_gpio_in(display_output, 1));
    soc->rgb = rgb;
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(rgb), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(rgb), 0, D21X_RGB_BASE);

    ge = qdev_new(TYPE_ARTINCHIP_GE);
    object_property_add_child(OBJECT(soc), "ge", OBJECT(ge));
    qdev_connect_clock_in(ge, "clock", qdev_get_clock_out(cmu, "ge-clock"));
    qdev_connect_gpio_out_named(cmu, "ge-reset", 0,
                                qdev_get_gpio_in_named(ge, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(ge), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(ge), 0, D21X_GE_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(ge), 0,
                       qdev_get_gpio_in(plic, D21X_GE_IRQ));

    ve = qdev_new(TYPE_ARTINCHIP_VE);
    object_property_add_child(OBJECT(soc), "ve", OBJECT(ve));
    qdev_connect_clock_in(ve, "clock", qdev_get_clock_out(cmu, "ve-clock"));
    qdev_connect_gpio_out_named(cmu, "ve-reset", 0,
                                qdev_get_gpio_in_named(ve, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(ve), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(ve), 0, D21X_VE_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(ve), 0,
                       qdev_get_gpio_in(plic, D21X_VE_IRQ));

    dma = qdev_new(TYPE_ARTINCHIP_DMA);
    object_property_add_child(OBJECT(soc), "dma", OBJECT(dma));
    qdev_connect_clock_in(dma, "clock", qdev_get_clock_out(cmu, "dma-clock"));
    qdev_connect_gpio_out_named(cmu, "dma-reset", 0,
                               qdev_get_gpio_in_named(dma, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(dma), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(dma), 0, D21X_DMA_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(dma), 0,
                       qdev_get_gpio_in(plic, D21X_DMA_IRQ));

    for (unsigned index = 0; index < 2; index++) {
        DeviceState *i2s = qdev_new(TYPE_ARTINCHIP_I2S);
        g_autofree char *name = g_strdup_printf("i2s%u", index);
        g_autofree char *bus = g_strdup_printf("i2s%u-bus-clock", index);
        g_autofree char *module = g_strdup_printf("i2s%u-module-clock", index);
        hwaddr base = D21X_I2S_BASE + index * D21X_I2S_STRIDE;
        unsigned port = D21X_I2S_DMA + index;

        object_property_add_child(OBJECT(soc), name, OBJECT(i2s));
        qdev_connect_clock_in(i2s, "bus-clock", qdev_get_clock_out(cmu, bus));
        qdev_connect_clock_in(i2s, "module-clock",
                              qdev_get_clock_out(cmu, module));
        qdev_connect_gpio_out_named(cmu, "i2s-reset", index,
                                    qdev_get_gpio_in_named(i2s, "reset", 0));
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(i2s), errp)) {
            return;
        }
        sysbus_mmio_map(SYS_BUS_DEVICE(i2s), 0, base);
        sysbus_connect_irq(SYS_BUS_DEVICE(i2s), 0,
                           qdev_get_gpio_in(plic, D21X_I2S_IRQ + index));
        artinchip_dma_connect_fifo(dma, port, i2s,
                                   base + ARTINCHIP_I2S_RX_DATA,
                                   base + ARTINCHIP_I2S_TX_DATA);
    }

    ce = qdev_new(TYPE_ARTINCHIP_CE);
    object_property_add_child(OBJECT(soc), "crypto-engine", OBJECT(ce));
    qdev_connect_clock_in(ce, "clock", qdev_get_clock_out(cmu, "ce-clock"));
    qdev_connect_gpio_out_named(cmu, "ce-reset", 0,
                                qdev_get_gpio_in_named(ce, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(ce), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(ce), 0, D21X_CE_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(ce), 0,
                       qdev_get_gpio_in(plic, D21X_CE_IRQ));

    codec = qdev_new(TYPE_ARTINCHIP_CODEC);
    object_property_add_child(OBJECT(soc), "codec", OBJECT(codec));
    qdev_connect_clock_in(codec, "bus-clock",
                          qdev_get_clock_out(cmu, "codec-bus-clock"));
    qdev_connect_clock_in(codec, "module-clock",
                          qdev_get_clock_out(cmu, "codec-module-clock"));
    qdev_connect_gpio_out_named(cmu, "codec-reset", 0,
                                qdev_get_gpio_in_named(codec, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(codec), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(codec), 0, D21X_CODEC_BASE);
    artinchip_dma_set_port(dma, D21X_CODEC_DMA,
                          D21X_CODEC_BASE + ARTINCHIP_CODEC_DMIC_DATA,
                          D21X_CODEC_BASE + ARTINCHIP_CODEC_TX_DATA);
    artinchip_dma_set_port(dma, D21X_CODEC_ADC_DMA,
                          D21X_CODEC_BASE + ARTINCHIP_CODEC_ADC_DATA, 0);
    qdev_connect_gpio_out_named(codec, "dma-request", ARTINCHIP_CODEC_TX_DRQ,
        qdev_get_gpio_in_named(dma, "tx-request", D21X_CODEC_DMA));
    qdev_connect_gpio_out_named(codec, "dma-request", ARTINCHIP_CODEC_DMIC_DRQ,
        qdev_get_gpio_in_named(dma, "rx-request", D21X_CODEC_DMA));
    qdev_connect_gpio_out_named(codec, "dma-request", ARTINCHIP_CODEC_ADC_DRQ,
        qdev_get_gpio_in_named(dma, "rx-request", D21X_CODEC_ADC_DMA));

    syscfg = qdev_new(TYPE_ARTINCHIP_SYSCFG);
    object_property_add_child(OBJECT(soc), "syscfg", OBJECT(syscfg));
    qdev_connect_clock_in(syscfg, "clock",
                          qdev_get_clock_out(cmu, "syscfg-clock"));
    qdev_connect_gpio_out_named(cmu, "syscfg-reset", 0,
                                qdev_get_gpio_in_named(syscfg, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(syscfg), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(syscfg), 0, D21X_SYSCFG_BASE);

    adcim = qdev_new(TYPE_ARTINCHIP_ADCIM);
    object_property_add_child(OBJECT(soc), "adcim", OBJECT(adcim));
    qdev_connect_clock_in(adcim, "bus-clock",
                          qdev_get_clock_out(cmu, "adcim-bus-clock"));
    qdev_connect_clock_in(adcim, "adc-clock",
                          qdev_get_clock_out(cmu, "adcim-clock"));
    qdev_connect_gpio_out_named(cmu, "adcim-reset", 0,
                                qdev_get_gpio_in_named(adcim, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(adcim), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(adcim), 0, D21X_ADCIM_BASE);

    gpai = qdev_new(TYPE_ARTINCHIP_GPAI);
    object_property_add_child(OBJECT(soc), "gpai", OBJECT(gpai));
    qdev_connect_clock_in(gpai, "clock", qdev_get_clock_out(cmu, "gpai-clock"));
    qdev_connect_gpio_out_named(cmu, "gpai-reset", 0,
                               qdev_get_gpio_in_named(gpai, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(gpai), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(gpai), 0, D21X_GPAI_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(gpai), 0,
                       qdev_get_gpio_in(plic, D21X_GPAI_IRQ));
    if (!artinchip_rtp_create(OBJECT(soc), cmu, "rtp-clock", plic, 93,
                             0x19252000, 0x100, errp)) {
        return;
    }

    tsen = qdev_new(TYPE_ARTINCHIP_TSEN);
    object_property_add_child(OBJECT(soc), "tsen", OBJECT(tsen));
    qdev_connect_clock_in(tsen, "clock", qdev_get_clock_out(cmu, "tsen-clock"));
    qdev_connect_gpio_out_named(cmu, "tsen-reset", 0,
                                qdev_get_gpio_in_named(tsen, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(tsen), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(tsen), 0, D21X_TSEN_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(tsen), 0,
                       qdev_get_gpio_in(plic, D21X_TSEN_IRQ));

    psadc = qdev_new(TYPE_ARTINCHIP_PSADC);
    object_property_add_child(OBJECT(soc), "psadc", OBJECT(psadc));
    qdev_connect_clock_in(psadc, "bus-clock",
                          qdev_get_clock_out(cmu, "psadc-bus-clock"));
    qdev_connect_clock_in(psadc, "adc-clock",
                          qdev_get_clock_out(cmu, "psadc-clock"));
    qdev_connect_gpio_out_named(cmu, "psadc-reset", 0,
                               qdev_get_gpio_in_named(psadc, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(psadc), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(psadc), 0, D21X_PSADC_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(psadc), 0,
                       qdev_get_gpio_in(plic, D21X_PSADC_IRQ));
    for (unsigned trigger = 0; trigger < 2; trigger++) {
        qdev_connect_gpio_out_named(epwm, "adc-trigger", trigger,
            qdev_get_gpio_in_named(psadc, "adc-trigger", trigger));
    }
    artinchip_dma_set_port(dma, D21X_PSADC_Q1_DMA,
                          D21X_PSADC_BASE + ARTINCHIP_PSADC_Q1FDR, 0);
    artinchip_dma_set_port(dma, D21X_PSADC_Q2_DMA,
                          D21X_PSADC_BASE + ARTINCHIP_PSADC_Q2FDR, 0);
    qdev_connect_gpio_out_named(psadc, "dma-request", 0,
        qdev_get_gpio_in_named(dma, "rx-request", D21X_PSADC_Q1_DMA));
    qdev_connect_gpio_out_named(psadc, "dma-request", 1,
        qdev_get_gpio_in_named(dma, "rx-request", D21X_PSADC_Q2_DMA));

    gtc = qdev_new(TYPE_ARTINCHIP_GTC);
    object_property_add_child(OBJECT(soc), "gtc", OBJECT(gtc));
    qdev_connect_clock_in(gtc, "clock", qdev_get_clock_out(cmu, "gtc-clock"));
    qdev_connect_gpio_out_named(cmu, "gtc-reset", 0,
                                qdev_get_gpio_in_named(gtc, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(gtc), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(gtc), 0, D21X_GTC_BASE);

    wri = qdev_new(TYPE_ARTINCHIP_WRI);
    object_property_add_child(OBJECT(soc), "wri", OBJECT(wri));
    qdev_prop_set_uint32(wri, "version", 0x100);
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(wri), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(wri), 0, D21X_WRI_BASE);

    wdt = qdev_new(TYPE_ARTINCHIP_WDT);
    object_property_add_child(OBJECT(soc), "wdt", OBJECT(wdt));
    qdev_connect_clock_in(wdt, "bus-clock",
                          qdev_get_clock_out(cmu, "wdt-bus-clock"));
    qdev_connect_clock_in(wdt, "clock", qdev_get_clock_out(cmu, "wdt-clock"));
    qdev_connect_gpio_out_named(cmu, "wdt-reset", 0,
                                qdev_get_gpio_in_named(wdt, "reset", 0));
    qdev_connect_gpio_out_named(wdt, "timeout", 0,
                               qdev_get_gpio_in_named(wri, "watchdog", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(wdt), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(wdt), 0, D21X_WDT_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(wdt), 0,
                       qdev_get_gpio_in(plic, D21X_WDT_IRQ));

    sid = qdev_new(TYPE_ARTINCHIP_SID);
    object_property_add_child(OBJECT(soc), "sid", OBJECT(sid));
    /* The board supplies DDR [23:20]. Preserve temperature trim [19:16]. */
    feature = object_property_get_uint(OBJECT(sid), "feature-word",
                                       &error_abort);
    feature = deposit32(feature, 20, 4, soc->sid_feature_word >> 20);
    qdev_prop_set_uint32(sid, "feature-word", feature);
    qdev_connect_clock_in(sid, "bus-clock",
                         qdev_get_clock_out(cmu, "sid-bus-clock"));
    qdev_connect_clock_in(sid, "module-clock",
                         qdev_get_clock_out(cmu, "sid-module-clock"));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(sid), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(sid), 0, D21X_SID_BASE);

    rtc = qdev_new(TYPE_ARTINCHIP_RTC);
    object_property_add_child(OBJECT(soc), "rtc", OBJECT(rtc));
    qdev_connect_gpio_out_named(cmu, "rtc-bus-enable", 0,
                                qdev_get_gpio_in_named(rtc, "bus-enable", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(rtc), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(rtc), 0, D21X_RTC_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(rtc), 0,
                       qdev_get_gpio_in(plic, D21X_RTC_IRQ));

    gpio = qdev_new(TYPE_ARTINCHIP_GPIO);
    object_property_add_child(OBJECT(soc), "gpio", OBJECT(gpio));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(gpio), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(gpio), 0, D21X_GPIO_BASE);
    soc->gpio = gpio;
    for (unsigned index = 0; index < ARRAY_SIZE(fault_pins); index++) {
        artinchip_gpio_connect_mux_input(gpio,
            qdev_get_gpio_in_named(epwm, "fault-in", index),
            &fault_pins[index], 1);
    }
    for (unsigned index = 0; index < ARRAY_SIZE(qep_pins); index++) {
        artinchip_gpio_connect_mux_input(gpio,
            qdev_get_gpio_in_named(qep, "encoder-in", index),
            &qep_pins[index], 1);
    }
    for (unsigned index = 0; index < ARRAY_SIZE(cap_pins); index++) {
        artinchip_gpio_connect_mux_input(gpio,
            qdev_get_gpio_in_named(cap, "capture-in", index),
            cap_pins[index], ARRAY_SIZE(cap_pins[index]));
    }
    for (unsigned int index = 0; index < ARTINCHIP_GPIO_IRQ_COUNT; index++) {
        sysbus_connect_irq(SYS_BUS_DEVICE(gpio), index,
                           qdev_get_gpio_in(plic, D21X_GPIO_IRQ + index));
    }

    for (unsigned int index = 0; index < D21X_UART_COUNT; index++) {
        g_autofree char *name = g_strdup_printf("uart[%u]", index);
        hwaddr addr = D21X_UART_BASE + index * D21X_UART_STRIDE;
        unsigned port = D21X_UART0_DMA + index;
        DeviceState *uart = qdev_new(TYPE_ARTINCHIP_UART);
        SysBusDevice *busdev = SYS_BUS_DEVICE(uart);

        object_property_add_child(OBJECT(soc), name, OBJECT(uart));
        qdev_prop_set_chr(uart, "chardev", serial_hd(index));
        qdev_prop_set_uint32(uart, "baudbase", D21X_UART_CLOCK_HZ / 16);
        if (!sysbus_realize_and_unref(busdev, errp)) {
            return;
        }
        sysbus_mmio_map(busdev, 0, addr);
        sysbus_connect_irq(busdev, 0, qdev_get_gpio_in(plic,
                                                    D21X_UART_IRQ + index));
        artinchip_dma_connect_fifo(dma, port, uart, addr, addr);
    }
    for (unsigned int index = 0; index < D21X_I2C_COUNT; index++) {
        g_autofree char *name = g_strdup_printf("i2c%u", index);
        DeviceState *i2c = qdev_new(TYPE_ARTINCHIP_I2C);
        SysBusDevice *busdev = SYS_BUS_DEVICE(i2c);

        object_property_add_child(OBJECT(soc), name, OBJECT(i2c));
        qdev_prop_set_string(i2c, "bus-name", name);
        if (!sysbus_realize_and_unref(busdev, errp)) {
            return;
        }
        sysbus_mmio_map(busdev, 0, D21X_I2C_BASE + index * D21X_I2C_STRIDE);
        sysbus_connect_irq(busdev, 0, qdev_get_gpio_in(plic,
                                                    D21X_I2C_IRQ + index));
        soc->i2c[index] = I2C_BUS(qdev_get_child_bus(i2c, name));
    }
    for (unsigned index = 0; index < D21X_SDMC_COUNT; index++) {
        g_autofree char *name = g_strdup_printf("sdmc%u", index);
        g_autofree char *clock = g_strdup_printf("%s-clock", name);
        DeviceState *sdmc = qdev_new(TYPE_ARTINCHIP_SDMC);
        SysBusDevice *busdev = SYS_BUS_DEVICE(sdmc);

        object_property_add_child(OBJECT(soc), name, OBJECT(sdmc));
        qdev_prop_set_string(sdmc, "bus-name", name);
        qdev_connect_clock_in(sdmc, "clock", qdev_get_clock_out(cmu, clock));
        qdev_connect_gpio_out_named(cmu, "sdmc-reset", index,
                                   qdev_get_gpio_in_named(sdmc, "reset", 0));
        if (!sysbus_realize_and_unref(busdev, errp)) {
            return;
        }
        sysbus_mmio_map(busdev, 0, D21X_SDMC_BASE + index * D21X_SDMC_STRIDE);
        sysbus_connect_irq(busdev, 0, qdev_get_gpio_in(plic,
                                                     D21X_SDMC_IRQ + index));
    }
    dvp = qdev_new(TYPE_ARTINCHIP_DVP);
    object_property_add_child(OBJECT(soc), "dvp", OBJECT(dvp));
    qdev_connect_clock_in(dvp, "clock", qdev_get_clock_out(cmu, "dvp-clock"));
    qdev_connect_gpio_out_named(cmu, "dvp-reset", 0,
                               qdev_get_gpio_in_named(dvp, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(dvp), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(dvp), 0, D21X_DVP_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(dvp), 0,
                       qdev_get_gpio_in(plic, D21X_DVP_IRQ));

    udc = qdev_new(TYPE_ARTINCHIP_UDC);
    object_property_add_child(OBJECT(soc), "udc", OBJECT(udc));
    qdev_connect_clock_in(udc, "clock", qdev_get_clock_out(cmu, "usbd-clock"));
    qdev_connect_clock_in(udc, "phy-clock",
                          qdev_get_clock_out(cmu, "usbphy0-clock"));
    qdev_connect_gpio_out_named(cmu, "usbd-reset", 0,
                               qdev_get_gpio_in_named(udc, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(udc), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(udc), 0, D21X_USBD_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(udc), 0,
                       qdev_get_gpio_in(plic, D21X_USBD_IRQ));
    usb_role = qdev_new(TYPE_SPLIT_IRQ);
    object_property_add_child(OBJECT(soc), "usb0-role", OBJECT(usb_role));
    qdev_prop_set_uint16(usb_role, "num-lines", 2);
    if (!qdev_realize_and_unref(usb_role, NULL, errp)) {
        return;
    }
    qdev_connect_gpio_out_named(syscfg, "usb-device", 0,
                               qdev_get_gpio_in(usb_role, 0));
    qdev_connect_gpio_out(usb_role, 0,
                         qdev_get_gpio_in_named(udc, "device-mode", 0));

    for (unsigned index = 0; index < 2; index++) {
        g_autofree char *name = g_strdup_printf("usbh%u", index);
        g_autofree char *host_clock = g_strdup_printf("usbh%u-clock", index);
        g_autofree char *phy_clock = g_strdup_printf("usbphy%u-clock", index);
        DeviceState *usb = qdev_new(TYPE_ARTINCHIP_USB_HOST);
        SysBusDevice *busdev = SYS_BUS_DEVICE(usb);
        unsigned irq = D21X_USBH_IRQ + index * 2;

        object_property_add_child(OBJECT(soc), name, OBJECT(usb));
        qdev_connect_clock_in(usb, "host-clock",
                              qdev_get_clock_out(cmu, host_clock));
        qdev_connect_clock_in(usb, "phy-clock",
                              qdev_get_clock_out(cmu, phy_clock));
        qdev_connect_gpio_out_named(cmu, "usb-host-reset", index,
                                   qdev_get_gpio_in_named(usb, "reset", 0));
        qdev_connect_gpio_out_named(cmu, "usb-phy-reset", index,
                                   qdev_get_gpio_in_named(usb, "reset", 1));
        if (!sysbus_realize_and_unref(busdev, errp)) {
            return;
        }
        if (!index) {
            qemu_irq role_in = qdev_get_gpio_in_named(usb, "device-mode", 0);

            qdev_connect_gpio_out(usb_role, 1, role_in);
        }
        sysbus_mmio_map(busdev, 0, D21X_USBH_BASE + index * D21X_USBH_STRIDE);
        sysbus_connect_irq(busdev, 0, qdev_get_gpio_in(plic, irq));
        sysbus_connect_irq(busdev, 1, qdev_get_gpio_in(plic, irq + 1));
    }
    for (unsigned index = 0; index < 2; index++) {
        g_autofree char *name = g_strdup_printf("gmac%u", index);
        g_autofree char *clock = g_strdup_printf("%s-clock", name);
        DeviceState *gmac = qdev_new(TYPE_ARTINCHIP_GMAC);
        SysBusDevice *busdev = SYS_BUS_DEVICE(gmac);

        object_property_add_child(OBJECT(soc), name, OBJECT(gmac));
        if (!index && soc->gmac0_rtl8201f) {
            qdev_prop_set_uint8(gmac, "phy-addr", 1);
            qemu_configure_nic_device(gmac, true, NULL);
        }
        qdev_connect_clock_in(gmac, "clock", qdev_get_clock_out(cmu, clock));
        qdev_connect_gpio_out_named(cmu, "gmac-reset", index,
                                   qdev_get_gpio_in_named(gmac, "reset", 0));
        if (!sysbus_realize_and_unref(busdev, errp)) {
            return;
        }
        sysbus_mmio_map(busdev, 0, D21X_GMAC_BASE + index * D21X_GMAC_STRIDE);
        sysbus_connect_irq(busdev, 0, qdev_get_gpio_in(plic,
                                                     D21X_GMAC_IRQ + index));
    }
    for (unsigned index = 0; index < ARRAY_SIZE(soc->canbus); index++) {
        g_autofree char *name = g_strdup_printf("can%u", index);
        g_autofree char *clock = g_strdup_printf("%s-clock", name);
        DeviceState *can = qdev_new(TYPE_ARTINCHIP_CAN);
        SysBusDevice *busdev = SYS_BUS_DEVICE(can);

        object_property_add_child(OBJECT(soc), name, OBJECT(can));
        if (soc->canbus[index]) {
            object_property_set_link(OBJECT(can), "canbus",
                                     OBJECT(soc->canbus[index]), &error_abort);
        }
        qdev_connect_clock_in(can, "clock", qdev_get_clock_out(cmu, clock));
        qdev_connect_gpio_out_named(cmu, "can-reset", index,
                                   qdev_get_gpio_in_named(can, "reset", 0));
        if (!sysbus_realize_and_unref(busdev, errp)) {
            return;
        }
        sysbus_mmio_map(busdev, 0, D21X_CAN_BASE + index * D21X_CAN_STRIDE);
        sysbus_connect_irq(busdev, 0, qdev_get_gpio_in(plic,
                                                     D21X_CAN_IRQ + index));
    }
    for (unsigned index = 0; index < ARTINCHIP_D21X_QSPI_COUNT; index++) {
        hwaddr addr = D21X_QSPI_BASE + index * D21X_QSPI_STRIDE;
        unsigned port = qspi_dma_ports[index];
        g_autofree char *name = g_strdup_printf("qspi%u", index);
        g_autofree char *clock = g_strdup_printf("%s-clock", name);
        DeviceState *qspi = qdev_new(TYPE_ARTINCHIP_QSPI);
        SysBusDevice *busdev = SYS_BUS_DEVICE(qspi);
        qemu_irq bus_enable = qdev_get_gpio_in_named(qspi, "bus-enable", 0);

        object_property_add_child(OBJECT(soc), name, OBJECT(qspi));
        qdev_prop_set_string(qspi, "bus-name", name);
        qdev_connect_clock_in(qspi, "clock", qdev_get_clock_out(cmu, clock));
        qdev_connect_gpio_out_named(cmu, "qspi-bus-enable", index, bus_enable);
        qdev_connect_gpio_out_named(cmu, "qspi-reset", index,
                                   qdev_get_gpio_in_named(qspi, "reset", 0));
        if (!sysbus_realize_and_unref(busdev, errp)) {
            return;
        }
        if (index == 0) {
            soc->boot_spi = (SSIBus *)qdev_get_child_bus(qspi, name);
        }
        sysbus_mmio_map(busdev, 0, addr);
        sysbus_connect_irq(busdev, 0, qdev_get_gpio_in(plic, qspi_irqs[index]));
        artinchip_dma_connect_fifo(dma, port, qspi,
                                   addr + ARTINCHIP_QSPI_RXD,
                                   addr + ARTINCHIP_QSPI_TXD);
    }
}

static void artinchip_d21x_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = artinchip_d21x_realize;
    dc->user_creatable = false;
}

static const TypeInfo artinchip_d21x_types[] = {
    {
        .name = TYPE_ARTINCHIP_D21X_SOC,
        .parent = TYPE_DEVICE,
        .instance_size = sizeof(ArtInChipD21xState),
        .instance_init = artinchip_d21x_init,
        .class_init = artinchip_d21x_class_init,
    },
};

DEFINE_TYPES(artinchip_d21x_types)
