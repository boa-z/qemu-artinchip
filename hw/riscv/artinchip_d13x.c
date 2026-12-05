/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "hw/audio/artinchip_i2s.h"
#include "qemu/units.h"
#include "qapi/error.h"
#include "hw/audio/artinchip_codec.h"
#include "hw/char/artinchip_uart.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/or-irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-properties-system.h"
#include "hw/core/split-irq.h"
#include "hw/display/artinchip_de.h"
#include "hw/display/artinchip_dvp.h"
#include "hw/display/artinchip_ge.h"
#include "hw/display/artinchip_rgb.h"
#include "hw/display/artinchip_ve.h"
#include "hw/dma/artinchip_dma.h"
#include "hw/gpio/artinchip_gpio.h"
#include "hw/i2c/artinchip_i2c.h"
#include "hw/intc/riscv_aclint.h"
#include "hw/intc/riscv_clic.h"
#include "hw/misc/artinchip_adcim.h"
#include "hw/misc/artinchip_ce.h"
#include "hw/misc/artinchip_cmu.h"
#include "hw/misc/artinchip_gpai.h"
#include "hw/input/artinchip_rtp.h"
#include "hw/misc/artinchip_psadc.h"
#include "hw/misc/artinchip_syscfg.h"
#include "hw/misc/artinchip_tsen.h"
#include "hw/misc/artinchip_wri.h"
#include "hw/net/artinchip_can.h"
#include "hw/net/artinchip_gmac.h"
#include "hw/nvram/artinchip_sid.h"
#include "hw/riscv/artinchip_d13x.h"
#include "hw/rtc/artinchip_rtc.h"
#include "hw/sd/artinchip_sdmc.h"
#include "hw/ssi/artinchip_qspi.h"
#include "hw/ssi/artinchip_xspi.h"
#include "hw/timer/artinchip_cap.h"
#include "hw/timer/artinchip_epwm.h"
#include "hw/timer/artinchip_gtc.h"
#include "hw/timer/artinchip_pwm.h"
#include "hw/timer/artinchip_qep.h"
#include "hw/usb/artinchip_udc.h"
#include "hw/usb/artinchip_usb.h"
#include "hw/watchdog/artinchip_wdt.h"
#include "net/net.h"
#include "system/address-spaces.h"
#include "system/system.h"

#define D13X_BROM_BASE 0x30000000
#define D13X_BROM_SIZE (256 * KiB)
#define D13X_SRAM_BASE 0x30040000
#define D13X_SRAM_SIZE (1 * MiB)
#define D13X_CLIC_BASE 0x20800000
#define D13X_CLIC_SOURCES 96
#define D13X_CORET_BASE 0x20004000
#define D13X_CORET_MTIME 0x7ff8
#define D13X_CORET_FREQ 4000000
#define D13X_UART0_BASE 0x18710000
#define D13X_UART_STRIDE 0x1000
#define D13X_UART_COUNT 8
#define D13X_UART0_IRQ 76
#define D13X_UART0_DMA 16
#define D13X_UART_CLK 24000000
#define D13X_CMU_BASE 0x18020000
#define D13X_XSPI_BASE 0x10300000
#define D13X_XSPI_IRQ 49
#define D13X_DEMO88_PSRAM_ID 0xc98dc98d
#define D13X_SYSCFG_BASE 0x18000000
#define D13X_CODEC_BASE 0x18610000
#define D13X_CODEC_DMA 14
#define D13X_DMA_BASE 0x10000000
#define D13X_DMA_IRQ 32
#define D13X_CE_BASE 0x10020000
#define D13X_CE_IRQ 33
#define D13X_USBD_BASE 0x10200000
#define D13X_USBD_IRQ 34
#define D13X_USB_HOST_BASE 0x10210000
#define D13X_USB_HOST_STRIDE 0x10000
#define D13X_USB_HOST_COUNT 2
#define D13X_USB_HOST_IRQ 35
#define D13X_GMAC0_BASE 0x10280000
#define D13X_GMAC0_IRQ 39
#define D13X_QSPI0_BASE 0x10400000
#define D13X_QSPI_STRIDE 0x10000
#define D13X_FLASH_XIP_BASE 0x60000000
#define D13X_FLASH_XIP_SIZE (512 * MiB)
#define D13X_SDMC_BASE 0x10440000
#define D13X_SDMC_STRIDE 0x10000
#define D13X_SDMC_IRQ 46
#define D13X_SDMC_COUNT 2
#define D13X_GPIO_BASE 0x18700000
#define D13X_GPIO_IRQ 68
#define D13X_GPIO_IRQ_BANKS 5
#define D13X_RGB_BASE 0x18800000
#define D13X_LVDS_BASE 0x18810000
#define D13X_DE_BASE 0x18a00000
#define D13X_DE_IRQ 59
#define D13X_DVP_BASE 0x18830000
#define D13X_DVP_IRQ 57
#define D13X_GE_BASE 0x18b00000
#define D13X_GE_IRQ 60
#define D13X_VE_BASE 0x18c00000
#define D13X_VE_IRQ 61
#define D13X_SID_BASE 0x19010000
#define D13X_GTC_BASE 0x19050000
#define D13X_WRI_BASE 0x1900f000
#define D13X_WDT_BASE 0x19000000
#define D13X_WDT_IRQ 64
#define D13X_RTC_BASE 0x19030000
#define D13X_RTC_IRQ 50
#define D13X_I2C_BASE 0x19220000
#define D13X_I2C_STRIDE 0x1000
#define D13X_I2C_IRQ 84
#define D13X_CAN_BASE 0x19230000
#define D13X_CAN_STRIDE 0x1000
#define D13X_CAN_COUNT 2
#define D13X_CAN_IRQ 88
#define D13X_ADCIM_BASE 0x19250000
#define D13X_GPAI_BASE 0x19251000
#define D13X_GPAI_IRQ 92
#define D13X_TSEN_BASE 0x19253000
#define D13X_TSEN_IRQ 94
#define D13X_PSADC_BASE 0x18210000
#define D13X_PSADC_IRQ 28
#define D13X_PSADC_Q1_DMA 4
#define D13X_PSADC_Q2_DMA 5

static void artinchip_d13x_init(Object *obj)
{
    ArtInChipD13xState *soc = ARTINCHIP_D13X_SOC(obj);

    object_initialize_child(obj, "cpus", &soc->cpus, TYPE_RISCV_HART_ARRAY);
    qdev_prop_set_uint32(DEVICE(&soc->cpus), "num-harts", 1);
    qdev_prop_set_string(DEVICE(&soc->cpus), "cpu-type",
                         TYPE_RISCV_CPU_THEAD_E907FD);
    qdev_prop_set_uint64(DEVICE(&soc->cpus), "resetvec", D13X_BROM_BASE);
}

static void artinchip_d13x_realize(DeviceState *dev, Error **errp)
{
    static const ArtInChipGPIOInputMux fault_pins[] = {
        { 2, 8, 6 }, { 2, 9, 6 }, { 0, 2, 6 },
        { 0, 3, 6 }, { 0, 10, 6 }, { 0, 11, 6 },
    };
    static const ArtInChipGPIOInputMux epwm_pins[][2] = {
        { { 3, 27, 7 }, { 3, 26, 7 } }, { { 3, 25, 7 }, { 3, 24, 7 } },
        { { 3, 23, 7 }, { 3, 22, 7 } }, { { 3, 21, 7 }, { 3, 20, 7 } },
        { { 3, 19, 7 }, { 3, 18, 7 } }, { { 3, 17, 7 }, { 3, 16, 7 } },
        { { 3, 15, 7 }, { 3, 14, 7 } }, { { 3, 13, 7 }, { 3, 12, 7 } },
        { { 3, 11, 7 }, { 3, 10, 7 } }, { { 3,  9, 7 }, { 3,  8, 7 } },
        { { 3,  3, 7 }, { 3,  2, 7 } }, { { 3,  1, 7 }, { 3,  0, 7 } },
    };
    static const ArtInChipGPIOInputMux pwm_pins[][2] = {
        { { 3,  6, 4 }, { 4,  0, 4 } }, { { 3,  7, 4 }, { 4,  1, 4 } },
        { { 3,  8, 4 }, { 4, 11, 3 } }, { { 3, 16, 3 }, { 4, 12, 3 } },
        { { 3, 17, 3 }, { 4, 13, 3 } }, { { 3, 25, 6 }, { 4, 15, 3 } },
        { { 3, 26, 6 }, { 4, 16, 3 } }, { { 3, 27, 6 }, { 4, 17, 3 } },
    };
    static const ArtInChipGPIOInputMux qep_pins[10][4][2] = {
        [0] = { [3] = { { 4, 12, 7 } } },
        [1] = { [3] = { { 4, 13, 7 } } },
        [2] = { { { 3, 10, 5 }, { 4, 2, 6 } },
                { { 3, 11, 5 }, { 4, 3, 6 } }, { { 3, 12, 5 } } },
        [3] = { { { 3, 13, 5 }, { 4, 4, 6 } },
                { { 3, 14, 5 }, { 4, 5, 6 } }, { { 3, 15, 5 } } },
        [4] = { { { 3, 20, 5 }, { 4,  8, 6 } },
                { { 3, 21, 5 }, { 4,  9, 6 } } },
        [5] = { { { 3, 22, 5 }, { 4, 10, 6 } },
                { { 3, 23, 5 }, { 4, 11, 6 } } },
        [6] = { { { 3, 24, 5 }, { 4, 12, 6 } } },
        [7] = { { { 3, 25, 5 }, { 4, 13, 6 } } },
        [8] = { { { 3, 26, 5 }, { 4, 14, 6 } } },
        [9] = { { { 3, 27, 5 }, { 4, 15, 6 } } },
    };
    static const struct {
        unsigned irq;
        unsigned dma;
    } qspi_routes[] = {
        { 44, 10 }, { 45, 11 }, { 42, 8 }, { 43, 9 },
    };
    ArtInChipD13xState *soc = ARTINCHIP_D13X_SOC(dev);
    MemoryRegion *sysmem = get_system_memory();
    DeviceState *clic, *coret;
    DeviceState *cmu, *gtc, *gpio, *sid;
    DeviceState *cap;
    DeviceState *epwm, *pwm, *pwmcs_reset, *qep;
    static const ArtInChipGPIOInputMux cap_pins[][1] = {
        { { 2, 6, 3 } }, { { 2, 7, 3 } }, { { 2, 8, 3 } },
        { { 2, 9, 3 } }, { { 2, 10, 3 } }, { { 2, 11, 3 } },
    };
    DeviceState *dma, *i2s, *udc, *usb_role;
    const hwaddr i2s_base = 0x18600000;
    const unsigned i2s_port = 12;
    DeviceState *gmac;
    DeviceState *display, *display_output, *rgb, *lvds, *ge, *ve, *dvp;
    DeviceState *codec;
    DeviceState *syscfg, *adcim, *tsen, *psadc, *gpai, *ce;
    DeviceState *rtc, *wdt, *wri;
    RISCVCPU *cpu;

    clic = qdev_new(TYPE_RISCV_CLIC);
    object_property_add_child(OBJECT(soc), "clic", OBJECT(clic));
    qdev_prop_set_uint16(clic, "num-sources", D13X_CLIC_SOURCES);
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(clic), errp)) {
        return;
    }
    object_property_set_link(OBJECT(&soc->cpus), "clic", OBJECT(clic),
                             &error_abort);
    if (!sysbus_realize(SYS_BUS_DEVICE(&soc->cpus), errp)) {
        return;
    }
    cpu = &soc->cpus.harts[0];

    memory_region_init_rom(&soc->brom, OBJECT(soc), "artinchip-d13x.brom",
                           D13X_BROM_SIZE, &error_fatal);
    memory_region_add_subregion(sysmem, D13X_BROM_BASE, &soc->brom);
    memory_region_init_ram(&soc->sram, OBJECT(soc), "artinchip-d13x.sram",
                           D13X_SRAM_SIZE, &error_fatal);
    memory_region_add_subregion(sysmem, D13X_SRAM_BASE, &soc->sram);

    sysbus_mmio_map(SYS_BUS_DEVICE(clic), 0, D13X_CLIC_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(clic), 0,
                       qdev_get_gpio_in_named(DEVICE(cpu), "clic", 0));

    coret = riscv_aclint_mtimer_create(sysmem, D13X_CORET_BASE, 32 * KiB,
                                      0, 1, 0, D13X_CORET_MTIME,
                                      D13X_CORET_FREQ, true);
    qdev_connect_gpio_out(coret, 0, qdev_get_gpio_in(clic, IRQ_M_TIMER));

    cmu = qdev_new(TYPE_ARTINCHIP_CMU);
    qdev_prop_set_bit(cmu, "d13x-audio-clock", true);
    qdev_prop_set_bit(cmu, "pwmcs-v1-1", true);
    object_property_add_child(OBJECT(soc), "cmu", OBJECT(cmu));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(cmu), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(cmu), 0, D13X_CMU_BASE);

    ce = qdev_new(TYPE_ARTINCHIP_CE);
    object_property_add_child(OBJECT(soc), "ce", OBJECT(ce));
    qdev_connect_clock_in(ce, "clock", qdev_get_clock_out(cmu, "ce-clock"));
    qdev_connect_gpio_out_named(cmu, "ce-reset", 0,
                               qdev_get_gpio_in_named(ce, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(ce), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(ce), 0, D13X_CE_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(ce), 0,
                       qdev_get_gpio_in(clic, D13X_CE_IRQ));

    if (soc->psram) {
        DeviceState *xspi = qdev_new(TYPE_ARTINCHIP_XSPI);

        object_property_add_child(OBJECT(soc), "xspi", OBJECT(xspi));
        object_property_set_link(OBJECT(xspi), "psram", OBJECT(soc->psram),
                                 &error_abort);
        qdev_prop_set_uint32(xspi, "device-id",
                             soc->psram_id ?: D13X_DEMO88_PSRAM_ID);
        qdev_connect_clock_in(xspi, "clock",
                              qdev_get_clock_out(cmu, "xspi-clock"));
        qdev_connect_clock_in(xspi, "bus-clock",
                              qdev_get_clock_out(cmu, "xspi-bus-clock"));
        qdev_connect_gpio_out_named(cmu, "xspi-reset", 0,
                                   qdev_get_gpio_in_named(xspi, "reset", 0));
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(xspi), errp)) {
            return;
        }
        sysbus_mmio_map(SYS_BUS_DEVICE(xspi), 0, D13X_XSPI_BASE);
        sysbus_connect_irq(SYS_BUS_DEVICE(xspi), 0,
                           qdev_get_gpio_in(clic, D13X_XSPI_IRQ));
    }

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
    sysbus_mmio_map(SYS_BUS_DEVICE(adcim), 0, D13X_ADCIM_BASE);

    gpai = qdev_new(TYPE_ARTINCHIP_GPAI);
    object_property_add_child(OBJECT(soc), "gpai", OBJECT(gpai));
    qdev_connect_clock_in(gpai, "clock", qdev_get_clock_out(cmu, "gpai-clock"));
    qdev_connect_gpio_out_named(cmu, "gpai-reset", 0,
                               qdev_get_gpio_in_named(gpai, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(gpai), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(gpai), 0, D13X_GPAI_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(gpai), 0,
                       qdev_get_gpio_in(clic, D13X_GPAI_IRQ));
    if (!artinchip_rtp_create(OBJECT(soc), cmu, "rtp-clock", clic, 93,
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
    sysbus_mmio_map(SYS_BUS_DEVICE(tsen), 0, D13X_TSEN_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(tsen), 0,
                       qdev_get_gpio_in(clic, D13X_TSEN_IRQ));

    for (unsigned index = 0; index < D13X_CAN_COUNT; index++) {
        g_autofree char *name = g_strdup_printf("can%u", index);
        g_autofree char *clock = g_strdup_printf("%s-clock", name);
        DeviceState *can = qdev_new(TYPE_ARTINCHIP_CAN);
        SysBusDevice *busdev = SYS_BUS_DEVICE(can);

        object_property_add_child(OBJECT(soc), name, OBJECT(can));
        qdev_connect_clock_in(can, "clock", qdev_get_clock_out(cmu, clock));
        qdev_connect_gpio_out_named(cmu, "can-reset", index,
                                   qdev_get_gpio_in_named(can, "reset", 0));
        if (!sysbus_realize_and_unref(busdev, errp)) {
            return;
        }
        sysbus_mmio_map(busdev, 0, D13X_CAN_BASE + index * D13X_CAN_STRIDE);
        sysbus_connect_irq(busdev, 0,
                           qdev_get_gpio_in(clic, D13X_CAN_IRQ + index));
    }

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
    sysbus_mmio_map(SYS_BUS_DEVICE(display), 0, D13X_DE_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(display), 0,
                       qdev_get_gpio_in(clic, D13X_DE_IRQ));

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
    sysbus_mmio_map(SYS_BUS_DEVICE(lvds), 0, D13X_LVDS_BASE);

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
    sysbus_mmio_map(SYS_BUS_DEVICE(rgb), 0, D13X_RGB_BASE);

    dvp = qdev_new(TYPE_ARTINCHIP_DVP);
    object_property_add_child(OBJECT(soc), "dvp", OBJECT(dvp));
    qdev_prop_set_uint32(dvp, "version", 0x101);
    qdev_connect_clock_in(dvp, "clock", qdev_get_clock_out(cmu, "dvp-clock"));
    qdev_connect_gpio_out_named(cmu, "dvp-reset", 0,
                               qdev_get_gpio_in_named(dvp, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(dvp), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(dvp), 0, D13X_DVP_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(dvp), 0,
                       qdev_get_gpio_in(clic, D13X_DVP_IRQ));

    ge = qdev_new(TYPE_ARTINCHIP_GE);
    object_property_add_child(OBJECT(soc), "ge", OBJECT(ge));
    qdev_prop_set_bit(ge, "rgb-bilinear", true);
    qdev_connect_clock_in(ge, "clock", qdev_get_clock_out(cmu, "ge-clock"));
    qdev_connect_gpio_out_named(cmu, "ge-reset", 0,
                                qdev_get_gpio_in_named(ge, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(ge), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(ge), 0, D13X_GE_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(ge), 0,
                       qdev_get_gpio_in(clic, D13X_GE_IRQ));

    ve = qdev_new(TYPE_ARTINCHIP_VE);
    object_property_add_child(OBJECT(soc), "ve", OBJECT(ve));
    qdev_prop_set_bit(ve, "v30", true);
    qdev_connect_clock_in(ve, "clock", qdev_get_clock_out(cmu, "ve-clock"));
    qdev_connect_gpio_out_named(cmu, "ve-reset", 0,
                                qdev_get_gpio_in_named(ve, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(ve), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(ve), 0, D13X_VE_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(ve), 0,
                       qdev_get_gpio_in(clic, D13X_VE_IRQ));

    syscfg = qdev_new(TYPE_ARTINCHIP_SYSCFG);
    object_property_add_child(OBJECT(soc), "syscfg", OBJECT(syscfg));
    qdev_prop_set_bit(syscfg, "v11", true);
    qdev_connect_clock_in(syscfg, "clock", qdev_get_clock_out(cmu,
                                                             "syscfg-clock"));
    qdev_connect_gpio_out_named(cmu, "syscfg-reset", 0,
                                qdev_get_gpio_in_named(syscfg, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(syscfg), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(syscfg), 0, D13X_SYSCFG_BASE);

    dma = qdev_new(TYPE_ARTINCHIP_DMA);
    object_property_add_child(OBJECT(soc), "dma", OBJECT(dma));
    qdev_connect_clock_in(dma, "clock", qdev_get_clock_out(cmu, "dma-clock"));
    qdev_connect_gpio_out_named(cmu, "dma-reset", 0,
                               qdev_get_gpio_in_named(dma, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(dma), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(dma), 0, D13X_DMA_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(dma), 0,
                       qdev_get_gpio_in(clic, D13X_DMA_IRQ));

    i2s = qdev_new(TYPE_ARTINCHIP_I2S);
    object_property_add_child(OBJECT(soc), "i2s0", OBJECT(i2s));
    qdev_connect_clock_in(i2s, "bus-clock",
                          qdev_get_clock_out(cmu, "i2s0-bus-clock"));
    qdev_connect_clock_in(i2s, "module-clock",
                          qdev_get_clock_out(cmu, "i2s0-module-clock"));
    qdev_connect_gpio_out_named(cmu, "i2s-reset", 0,
                               qdev_get_gpio_in_named(i2s, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(i2s), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(i2s), 0, i2s_base);
    sysbus_connect_irq(SYS_BUS_DEVICE(i2s), 0, qdev_get_gpio_in(clic, 52));
    artinchip_dma_connect_fifo(dma, i2s_port, i2s,
                               i2s_base + ARTINCHIP_I2S_RX_DATA,
                               i2s_base + ARTINCHIP_I2S_TX_DATA);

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
    sysbus_mmio_map(SYS_BUS_DEVICE(psadc), 0, D13X_PSADC_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(psadc), 0,
                       qdev_get_gpio_in(clic, D13X_PSADC_IRQ));
    artinchip_dma_set_port(dma, D13X_PSADC_Q1_DMA,
                          D13X_PSADC_BASE + ARTINCHIP_PSADC_Q1FDR, 0);
    artinchip_dma_set_port(dma, D13X_PSADC_Q2_DMA,
                          D13X_PSADC_BASE + ARTINCHIP_PSADC_Q2FDR, 0);
    qdev_connect_gpio_out_named(psadc, "dma-request", 0,
        qdev_get_gpio_in_named(dma, "rx-request", D13X_PSADC_Q1_DMA));
    qdev_connect_gpio_out_named(psadc, "dma-request", 1,
        qdev_get_gpio_in_named(dma, "rx-request", D13X_PSADC_Q2_DMA));

    udc = qdev_new(TYPE_ARTINCHIP_UDC);
    object_property_add_child(OBJECT(soc), "udc", OBJECT(udc));
    qdev_prop_set_bit(udc, "np-tx-fifo", true);
    qdev_connect_clock_in(udc, "clock", qdev_get_clock_out(cmu, "usbd-clock"));
    qdev_connect_clock_in(udc, "phy-clock",
                          qdev_get_clock_out(cmu, "usbphy0-clock"));
    qdev_connect_gpio_out_named(cmu, "usbd-reset", 0,
                               qdev_get_gpio_in_named(udc, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(udc), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(udc), 0, D13X_USBD_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(udc), 0,
                       qdev_get_gpio_in(clic, D13X_USBD_IRQ));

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

    for (unsigned index = 0; index < D13X_USB_HOST_COUNT; index++) {
        g_autofree char *name = g_strdup_printf("usbh%u", index);
        g_autofree char *host_clock = g_strdup_printf("usbh%u-clock", index);
        g_autofree char *phy_clock = g_strdup_printf("usbphy%u-clock", index);
        DeviceState *usb = qdev_new(TYPE_ARTINCHIP_USB_HOST);
        SysBusDevice *busdev = SYS_BUS_DEVICE(usb);
        unsigned irq = D13X_USB_HOST_IRQ + index * 2;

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
            qdev_connect_gpio_out(usb_role, 1,
                                 qdev_get_gpio_in_named(usb, "device-mode", 0));
        }
        sysbus_mmio_map(busdev, 0,
                        D13X_USB_HOST_BASE + index * D13X_USB_HOST_STRIDE);
        sysbus_connect_irq(busdev, 0, qdev_get_gpio_in(clic, irq));
        sysbus_connect_irq(busdev, 1, qdev_get_gpio_in(clic, irq + 1));
    }

    gmac = qdev_new(TYPE_ARTINCHIP_GMAC);
    object_property_add_child(OBJECT(soc), "gmac0", OBJECT(gmac));
    if (soc->gmac0_rtl8201f) {
        qdev_prop_set_uint8(gmac, "phy-addr", 1);
        qemu_configure_nic_device(gmac, true, NULL);
    }
    qdev_connect_clock_in(gmac, "clock",
                          qdev_get_clock_out(cmu, "gmac0-clock"));
    qdev_connect_gpio_out_named(cmu, "gmac-reset", 0,
                               qdev_get_gpio_in_named(gmac, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(gmac), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(gmac), 0, D13X_GMAC0_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(gmac), 0,
                       qdev_get_gpio_in(clic, D13X_GMAC0_IRQ));

    codec = qdev_new(TYPE_ARTINCHIP_CODEC);
    object_property_add_child(OBJECT(soc), "codec", OBJECT(codec));
    qdev_prop_set_bit(codec, "v11", true);
    qdev_connect_clock_in(codec, "bus-clock",
                          qdev_get_clock_out(cmu, "codec-bus-clock"));
    qdev_connect_clock_in(codec, "module-clock",
                          qdev_get_clock_out(cmu, "codec-module-clock"));
    qdev_connect_gpio_out_named(cmu, "codec-reset", 0,
                                qdev_get_gpio_in_named(codec, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(codec), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(codec), 0, D13X_CODEC_BASE);
    artinchip_dma_set_port(dma, D13X_CODEC_DMA,
                          D13X_CODEC_BASE + ARTINCHIP_CODEC_DMIC_DATA,
                          D13X_CODEC_BASE + ARTINCHIP_CODEC_TX_DATA);
    qdev_connect_gpio_out_named(codec, "dma-request", ARTINCHIP_CODEC_TX_DRQ,
        qdev_get_gpio_in_named(dma, "tx-request", D13X_CODEC_DMA));
    qdev_connect_gpio_out_named(codec, "dma-request", ARTINCHIP_CODEC_DMIC_DRQ,
        qdev_get_gpio_in_named(dma, "rx-request", D13X_CODEC_DMA));

    for (unsigned index = 0; index < ARRAY_SIZE(qspi_routes); index++) {
        g_autofree char *name = g_strdup_printf("qspi%u", index);
        g_autofree char *clock = g_strdup_printf("%s-clock", name);
        DeviceState *qspi = qdev_new(TYPE_ARTINCHIP_QSPI);
        SysBusDevice *busdev = SYS_BUS_DEVICE(qspi);
        hwaddr base = D13X_QSPI0_BASE + index * D13X_QSPI_STRIDE;
        unsigned port = qspi_routes[index].dma;

        object_property_add_child(OBJECT(soc), name, OBJECT(qspi));
        qdev_prop_set_string(qspi, "bus-name", name);
        qdev_prop_set_bit(qspi, "internal-dma", true);
        qdev_prop_set_bit(qspi, "bit-mode", true);
        if (index == 0) {
            qdev_prop_set_uint64(qspi, "xip-size", D13X_FLASH_XIP_SIZE);
        }
        qdev_connect_clock_in(qspi, "clock", qdev_get_clock_out(cmu, clock));
        qdev_connect_gpio_out_named(cmu, "qspi-bus-enable", index,
            qdev_get_gpio_in_named(qspi, "bus-enable", 0));
        qdev_connect_gpio_out_named(cmu, "qspi-reset", index,
            qdev_get_gpio_in_named(qspi, "reset", 0));
        if (!sysbus_realize_and_unref(busdev, errp)) {
            return;
        }
        sysbus_mmio_map(busdev, 0, base);
        if (index == 0) {
            sysbus_mmio_map(busdev, 1, D13X_FLASH_XIP_BASE);
        }
        sysbus_connect_irq(busdev, 0,
                           qdev_get_gpio_in(clic, qspi_routes[index].irq));
        artinchip_dma_connect_fifo(dma, port, qspi,
                                   base + ARTINCHIP_QSPI_RXD,
                                   base + ARTINCHIP_QSPI_TXD);
    }

    for (unsigned index = 0; index < D13X_SDMC_COUNT; index++) {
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
        sysbus_mmio_map(busdev, 0, D13X_SDMC_BASE + index * D13X_SDMC_STRIDE);
        sysbus_connect_irq(busdev, 0,
                           qdev_get_gpio_in(clic, D13X_SDMC_IRQ + index));
    }

    gtc = qdev_new(TYPE_ARTINCHIP_GTC);
    object_property_add_child(OBJECT(soc), "gtc", OBJECT(gtc));
    qdev_connect_clock_in(gtc, "clock", qdev_get_clock_out(cmu, "gtc-clock"));
    qdev_connect_gpio_out_named(cmu, "gtc-reset", 0,
                                qdev_get_gpio_in_named(gtc, "reset", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(gtc), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(gtc), 0, D13X_GTC_BASE);

    gpio = qdev_new(TYPE_ARTINCHIP_GPIO);
    object_property_add_child(OBJECT(soc), "gpio", OBJECT(gpio));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(gpio), errp)) {
        return;
    }
    soc->gpio = gpio;
    sysbus_mmio_map(SYS_BUS_DEVICE(gpio), 0, D13X_GPIO_BASE);
    for (unsigned bank = 0; bank < D13X_GPIO_IRQ_BANKS; bank++) {
        sysbus_connect_irq(SYS_BUS_DEVICE(gpio), bank,
                           qdev_get_gpio_in(clic, D13X_GPIO_IRQ + bank));
    }

    cap = qdev_new(TYPE_ARTINCHIP_CAP);
    object_property_add_child(OBJECT(soc), "cap", OBJECT(cap));
    qdev_prop_set_bit(cap, "v1-1", true);
    qdev_connect_clock_in(cap, "bus-clock",
                         qdev_get_clock_out(cmu, "pwmcs-bus-clock"));
    qdev_connect_clock_in(cap, "clock",
                         qdev_get_clock_out(cmu, "pwmcs-module-clock"));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(cap), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(cap), 0, 0x18201000);
    sysbus_mmio_map(SYS_BUS_DEVICE(cap), 1, 0x1820f000);
    sysbus_connect_irq(SYS_BUS_DEVICE(cap), 0, qdev_get_gpio_in(clic, 26));
    for (unsigned channel = 0; channel < ARRAY_SIZE(cap_pins); channel++) {
        artinchip_gpio_connect_mux_input(
            gpio, qdev_get_gpio_in_named(cap, "capture-in", channel),
            cap_pins[channel], ARRAY_SIZE(cap_pins[channel]));
    }

    epwm = qdev_new(TYPE_ARTINCHIP_EPWM);
    object_property_add_child(OBJECT(soc), "epwm", OBJECT(epwm));
    qdev_prop_set_bit(epwm, "v1-1", true);
    qdev_connect_clock_in(epwm, "bus-clock",
                         qdev_get_clock_out(cmu, "pwmcs-bus-clock"));
    qdev_connect_clock_in(epwm, "clock",
                         qdev_get_clock_out(cmu, "pwmcs-module-clock"));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(epwm), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(epwm), 0, 0x18200000);
    sysbus_mmio_map_overlap(SYS_BUS_DEVICE(epwm), 1, 0x1820f000, 1);
    sysbus_connect_irq(SYS_BUS_DEVICE(epwm), 0, qdev_get_gpio_in(clic, 25));
    qdev_connect_gpio_out_named(epwm, "fault-irq", 0,
                               qdev_get_gpio_in(clic, 24));
    for (unsigned index = 0; index < ARRAY_SIZE(fault_pins); index++) {
        artinchip_gpio_connect_mux_input(gpio,
            qdev_get_gpio_in_named(epwm, "fault-in", index),
            &fault_pins[index], 1);
    }
    for (unsigned channel = 0; channel < ARRAY_SIZE(epwm_pins); channel++) {
        for (unsigned output = 0; output < 2; output++) {
            unsigned index = 2 * channel + output;
            qemu_irq capture = qdev_get_gpio_in_named(cap, "epwm-in", index);

            qdev_connect_gpio_out_named(epwm, "pwm", index,
                artinchip_gpio_mux_output(gpio, &epwm_pins[channel][output],
                                         1, capture));
        }
    }
    for (unsigned index = 0; index < 2; index++) {
        qdev_connect_gpio_out_named(epwm, "adc-trigger", index,
                         qdev_get_gpio_in_named(psadc, "adc-trigger", index));
    }

    qep = qdev_new(TYPE_ARTINCHIP_QEP);
    object_property_add_child(OBJECT(soc), "qep", OBJECT(qep));
    qdev_prop_set_uint8(qep, "layout", 11);
    qdev_prop_set_uint8(qep, "channels", ARRAY_SIZE(qep_pins));
    qdev_connect_clock_in(qep, "bus-clock",
                         qdev_get_clock_out(cmu, "pwmcs-bus-clock"));
    qdev_connect_clock_in(qep, "clock",
                         qdev_get_clock_out(cmu, "pwmcs-module-clock"));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(qep), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(qep), 0, 0x18202000);
    sysbus_mmio_map_overlap(SYS_BUS_DEVICE(qep), 1, 0x1820f000, 1);
    sysbus_connect_irq(SYS_BUS_DEVICE(qep), 0, qdev_get_gpio_in(clic, 27));
    for (unsigned channel = 0; channel < ARRAY_SIZE(qep_pins); channel++) {
        for (unsigned signal = 0; signal < ARRAY_SIZE(qep_pins[0]); signal++) {
            const ArtInChipGPIOInputMux *pins = qep_pins[channel][signal];

            if (pins[0].function) {
                artinchip_gpio_connect_mux_input(gpio,
                    qdev_get_gpio_in_named(qep, "encoder-in",
                                           4 * channel + signal),
                    pins, pins[1].function ? 2 : 1);
            }
        }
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
                         qdev_get_gpio_in_named(cap, "reset", 0));
    qdev_connect_gpio_out(pwmcs_reset, 1,
                         qdev_get_gpio_in_named(epwm, "reset", 0));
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
    sysbus_connect_irq(SYS_BUS_DEVICE(pwm), 0, qdev_get_gpio_in(clic, 90));
    for (unsigned index = 0; index < ARRAY_SIZE(pwm_pins); index++) {
        qdev_connect_gpio_out_named(pwm, "pwm", index,
            artinchip_gpio_mux_output(gpio, pwm_pins[index],
                                     ARRAY_SIZE(pwm_pins[index]), NULL));
    }

    sid = qdev_new(TYPE_ARTINCHIP_SID);
    qdev_prop_set_uint32(sid, "mark-word", soc->sid_mark_word);
    qdev_prop_set_uint32(sid, "feature-word", soc->sid_feature_word);
    object_property_add_child(OBJECT(soc), "sid", OBJECT(sid));
    qdev_connect_clock_in(sid, "bus-clock",
                          qdev_get_clock_out(cmu, "sid-bus-clock"));
    qdev_connect_clock_in(sid, "module-clock",
                          qdev_get_clock_out(cmu, "sid-module-clock"));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(sid), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(sid), 0, D13X_SID_BASE);

    wri = qdev_new(TYPE_ARTINCHIP_WRI);
    object_property_add_child(OBJECT(soc), "wri", OBJECT(wri));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(wri), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(wri), 0, D13X_WRI_BASE);

    wdt = qdev_new(TYPE_ARTINCHIP_WDT);
    object_property_add_child(OBJECT(soc), "wdt", OBJECT(wdt));
    qdev_connect_gpio_out_named(wdt, "timeout", 0,
                                qdev_get_gpio_in_named(wri, "watchdog", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(wdt), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(wdt), 0, D13X_WDT_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(wdt), 0,
                       qdev_get_gpio_in(clic, D13X_WDT_IRQ));

    rtc = qdev_new(TYPE_ARTINCHIP_RTC);
    object_property_add_child(OBJECT(soc), "rtc", OBJECT(rtc));
    qdev_connect_gpio_out_named(cmu, "rtc-bus-enable", 0,
                                qdev_get_gpio_in_named(rtc, "bus-enable", 0));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(rtc), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(rtc), 0, D13X_RTC_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(rtc), 0,
                       qdev_get_gpio_in(clic, D13X_RTC_IRQ));

    for (unsigned index = 0; index < D13X_I2C_COUNT; index++) {
        g_autofree char *name = g_strdup_printf("i2c%u", index);
        DeviceState *i2c = qdev_new(TYPE_ARTINCHIP_I2C);
        SysBusDevice *busdev = SYS_BUS_DEVICE(i2c);

        object_property_add_child(OBJECT(soc), name, OBJECT(i2c));
        qdev_prop_set_string(i2c, "bus-name", name);
        if (!sysbus_realize_and_unref(busdev, errp)) {
            return;
        }
        sysbus_mmio_map(busdev, 0, D13X_I2C_BASE + index * D13X_I2C_STRIDE);
        sysbus_connect_irq(busdev, 0,
                           qdev_get_gpio_in(clic, D13X_I2C_IRQ + index));
        soc->i2c[index] = I2C_BUS(qdev_get_child_bus(i2c, name));
    }

    for (unsigned index = 0; index < D13X_UART_COUNT; index++) {
        g_autofree char *name = g_strdup_printf("uart%u", index);
        hwaddr address = D13X_UART0_BASE + index * D13X_UART_STRIDE;
        unsigned port = D13X_UART0_DMA + index;
        DeviceState *uart = qdev_new(TYPE_ARTINCHIP_UART);
        SysBusDevice *busdev = SYS_BUS_DEVICE(uart);

        object_property_add_child(OBJECT(soc), name, OBJECT(uart));
        qdev_prop_set_chr(uart, "chardev", serial_hd(index));
        qdev_prop_set_uint32(uart, "baudbase", D13X_UART_CLK / 16);
        if (!sysbus_realize_and_unref(busdev, errp)) {
            return;
        }
        sysbus_mmio_map(busdev, 0, address);
        sysbus_connect_irq(busdev, 0,
                           qdev_get_gpio_in(clic, D13X_UART0_IRQ + index));
        artinchip_dma_connect_fifo(dma, port, uart, address, address);
    }
}

static void artinchip_d13x_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = artinchip_d13x_realize;
    dc->user_creatable = false;
}

static const TypeInfo artinchip_d13x_types[] = {
    {
        .name = TYPE_ARTINCHIP_D13X_SOC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipD13xState),
        .instance_init = artinchip_d13x_init,
        .class_init = artinchip_d13x_class_init,
    },
};

DEFINE_TYPES(artinchip_d13x_types)
