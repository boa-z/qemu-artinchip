/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qapi/error.h"
#include "hw/audio/artinchip_codec.h"
#include "hw/audio/artinchip_i2s.h"
#include "hw/char/artinchip_uart.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/split-irq.h"
#include "hw/display/artinchip_artvg.h"
#include "hw/display/artinchip_de_v20.h"
#include "hw/display/artinchip_dphy.h"
#include "hw/display/artinchip_dsi.h"
#include "hw/display/artinchip_dvp.h"
#include "hw/display/artinchip_rgb.h"
#include "hw/display/artinchip_ve.h"
#include "hw/dma/artinchip_dma.h"
#include "hw/gpio/artinchip_gpio.h"
#include "hw/i2c/artinchip_i2c.h"
#include "hw/intc/riscv_aclint.h"
#include "hw/intc/riscv_clic.h"
#include "hw/intc/sifive_plic.h"
#include "hw/misc/artinchip_adcim.h"
#include "hw/misc/artinchip_gpai.h"
#include "hw/input/artinchip_rtp.h"
#include "hw/misc/artinchip_tsen.h"
#include "hw/misc/artinchip_axicfg.h"
#include "hw/misc/artinchip_ce.h"
#include "hw/misc/artinchip_cmu_v31.h"
#include "hw/misc/artinchip_d33x_ddr.h"
#include "hw/misc/artinchip_mbox.h"
#include "hw/misc/artinchip_mtop.h"
#include "hw/misc/artinchip_syscfg.h"
#include "hw/misc/artinchip_wri.h"
#include "hw/net/artinchip_gmac.h"
#include "hw/net/bosch_mcan.h"
#include "hw/nvram/artinchip_sid.h"
#include "hw/riscv/artinchip_d33x.h"
#include "hw/riscv/riscv_thead_sysmap.h"
#include "hw/rtc/artinchip_rtc.h"
#include "hw/sd/artinchip_sdmc.h"
#include "hw/ssi/artinchip_qspi.h"
#include "hw/timer/artinchip_cap.h"
#include "hw/timer/artinchip_gtc.h"
#include "hw/timer/artinchip_gpt.h"
#include "hw/timer/artinchip_epwm.h"
#include "hw/timer/artinchip_qep.h"
#include "hw/timer/artinchip_xpwm.h"
#include "hw/usb/artinchip_udc.h"
#include "hw/usb/artinchip_usb.h"
#include "hw/watchdog/artinchip_wdt.h"
#include "net/net.h"
#include "system/address-spaces.h"
#include "system/system.h"
#include "target/riscv/cpu-qom.h"

#define D33X_PLIC_BASE 0x20000000
#define D33X_PLIC_SIZE 0x300000
#define D33X_PLIC_SOURCES 160
#define D33X_CLINT_BASE 0x24000000
#define D33X_TIMEBASE_HZ 4000000
#define D33X_RT_CLIC_BASE 0x20800000
#define D33X_RT_CLIC_SOURCES 156
#define D33X_RT_CORET_BASE 0x20004000
#define D33X_RT_CORET_MTIME 0x7ff8
#define D33X_RT_SYSMAP_BASE 0x2ffff000
#define D33X_RT_HARTID D33X_HARTS
#define D33X_UART0_BASE 0x18710000
#define D33X_UART0_IRQ 120
#define D33X_UART0_DMA 37
#define D33X_RT_UART0_BASE 0x08710000
#define D33X_RT_UART0_IRQ 22
#define D33X_RT_UART0_DMA 8
#define D33X_UART_COUNT 8
#define D33X_RT_UART_COUNT 2
#define D33X_UART_STRIDE 0x1000
#define D33X_UART_CLOCK_HZ 60000000
#define D33X_QSPI0_BASE 0x10400000
#define D33X_QSPI0_IRQ 80
#define D33X_QSPI0_DMA 49
#define D33X_QSPI_COUNT 4
#define D33X_QSPI_STRIDE 0x1000
#define D33X_RT_SPI_BASE 0x01400000
#define D33X_RT_SPI_DMA 20
#define D33X_I2S_BASE 0x18600000
#define D33X_I2S_COUNT 3
#define D33X_I2S_IRQ 112
#define D33X_I2S_DMA 113
#define D33X_MBOX_APP_BASE 0x104f0000
#define D33X_MBOX_RT_BASE 0x104f1000
#define D33X_MBOX_APP_IRQ 88
#define D33X_MBOX_RT_IRQ 89
#define D33X_DMA0_BASE 0x10000000
#define D33X_DMA_STRIDE 0x1000
#define D33X_DMA0_IRQ 64
#define D33X_RT_DMA_BASE 0x01000000
#define D33X_RT_DMA_IRQ 16
#define D33X_CE_BASE 0x10020000
#define D33X_CE_IRQ 67
#define D33X_SID_BASE 0x19010000
#define D33X_SDMC0_BASE 0x10440000
#define D33X_SDMC_STRIDE 0x10000
#define D33X_SDMC_COUNT 3
#define D33X_SDMC0_IRQ 84
#define D33X_CMU_BASE 0x18020000
#define D33X_PRCM_BASE 0x08020000
#define D33X_GPIO_BASE 0x10700000
#define D33X_RT_GPIO_BASE 0x01700000
#define D33X_SYSCFG_BASE 0x18000000
#define D33X_DDRC_BASE 0x18400000
#define D33X_AXICFG_BASE 0x184fe000
#define D33X_MTOP_BASE 0x184ff000
#define D33X_MTOP_IRQ 111
#define D33X_DDR_PHY_BASE 0x18500000
#define D33X_ADCIM_BASE 0x19250000
#define D33X_GPAI_BASE 0x19251000
#define D33X_GPAI_IRQ 148
#define D33X_THS_BASE 0x19253000
#define D33X_THS_IRQ 150
#define D33X_GPAI_DMA_FIRST 80
#define D33X_GPAI_CHANNELS 16
#define D33X_GPAI_DATA0 0x124
#define D33X_GPAI_CHANNEL_STRIDE 0x40
#define D33X_CODEC_BASE 0x18610000
#define D33X_CODEC_DMA 111
#define D33X_CODEC_ADC_DMA 112
#define D33X_VE_BASE 0x18c00000
#define D33X_VE_IRQ 138
#define D33X_DVP_BASE 0x18830000
#define D33X_DVP_IRQ 131
#define D33X_ARTVG_BASE 0x18b00000
#define D33X_ARTVG_IRQ 137
#define D33X_DE_BASE 0x18a00000
#define D33X_DE_TOP_IRQ 134
#define D33X_DE_PORT0_IRQ 135
#define D33X_RGB0_BASE 0x18800000
#define D33X_DSI0_BASE 0x18820000
#define D33X_DSI0_IRQ 130
#define D33X_DPHY0_BASE 0x18828000
#define D33X_I2C_BASE 0x19220000
#define D33X_I2C_IRQ 140
#define D33X_RT_I2C_BASE 0x08720000
#define D33X_RT_I2C_IRQ 24
#define D33X_I2C_STRIDE 0x1000
#define D33X_I2C_DMA 33
#define D33X_RT_I2C_DMA 6
#define D33X_EPWM_BASE 0x11200000
#define D33X_EPWM_GLOBAL_BASE 0x1120f000
#define D33X_EPWM_IRQ 51
#define D33X_QEP_IRQ 53
#define D33X_CAP_BASE 0x11201000
#define D33X_CAP_IRQ 52
#define D33X_RTC_BASE 0x09030000
#define D33X_RTC_IRQ 33
#define D33X_GTC_BASE 0x09050000
#define D33X_GPT_BASE 0x11300000
#define D33X_GPT_STRIDE 0x100
#define D33X_GPT_COUNT 4
#define D33X_GPT0_IRQ 56
#define D33X_WRI_BASE 0x0900f000
#define D33X_WDT_BASE 0x19000000
#define D33X_WDT_IRQ 139
#define D33X_RPWM_BASE 0x01240000
#define D33X_XPWM_BASE 0x11240000
#define D33X_XPWM_STRIDE 0x100
#define D33X_XPWM_IRQ 144
#define D33X_XPWM4_IRQ 152
#define D33X_RPWM_IRQ 28
#define D33X_XPWM_AP_COUNT 8
#define D33X_XPWM_RT_COUNT 4
#define D33X_USB_DEV_BASE 0x10200000
#define D33X_USB_DEV_IRQ 68
#define D33X_USB_HOST0_BASE 0x10210000
#define D33X_USB_HOST_STRIDE 0x10000
#define D33X_USB_HOST0_IRQ 69
#define D33X_GMAC0_BASE 0x10280000
#define D33X_GMAC_STRIDE 0x10000
#define D33X_GMAC_COUNT 3
#define D33X_GMAC0_IRQ 73
#define D33X_APP_MCAN_RAM_BASE 0x102c8000
#define D33X_RT_MCAN_RAM_BASE 0x012c8000
#define D33X_MCAN_RAM_SIZE (8 * KiB)

static void artinchip_d33x_uart(ArtInChipD33xState *soc, DeviceState *intc,
                               DeviceState *dma, DeviceState *cmu, bool rt)
{
    hwaddr base = rt ? D33X_RT_UART0_BASE : D33X_UART0_BASE;
    unsigned irq = rt ? D33X_RT_UART0_IRQ : D33X_UART0_IRQ;
    unsigned port = rt ? D33X_RT_UART0_DMA : D33X_UART0_DMA;
    unsigned count = rt ? D33X_RT_UART_COUNT : D33X_UART_COUNT;

    for (unsigned index = 0; index < count; index++) {
        g_autofree char *name = g_strdup_printf("%suart%u", rt ? "rt-" : "",
                                               index);
        DeviceState *uart = qdev_new(TYPE_ARTINCHIP_UART);
        SysBusDevice *busdev = SYS_BUS_DEVICE(uart);
        hwaddr address = base + index * D33X_UART_STRIDE;
        unsigned request = port + index;
        unsigned backend = rt ? (index ? D33X_UART_COUNT + index : 1) :
                                (index ? index + 1 : 0);
        g_autofree char *clock = g_strdup_printf("uart%u", index);

        object_property_add_child(OBJECT(soc), name, OBJECT(uart));
        qdev_prop_set_chr(uart, "chardev", serial_hd(backend));
        qdev_prop_set_uint32(uart, "baudbase", D33X_UART_CLOCK_HZ / 16);
        qdev_connect_clock_in(uart, "clock", qdev_get_clock_out(cmu, clock));
        sysbus_realize_and_unref(busdev, &error_fatal);
        qdev_connect_gpio_out_named(cmu, "uart-reset", index,
                                   qdev_get_gpio_in_named(uart, "reset", 0));
        sysbus_mmio_map(busdev, 0, address);
        sysbus_connect_irq(busdev, 0, qdev_get_gpio_in(intc, irq + index));
        artinchip_dma_set_port(dma, request, address, address);
        qdev_connect_gpio_out_named(uart, "rx-request", 0,
                                   qdev_get_gpio_in_named(dma, "rx-request",
                                                          request));
        qdev_connect_gpio_out_named(uart, "tx-request", 0,
                                   qdev_get_gpio_in_named(dma, "tx-request",
                                                          request));
    }
}

static void artinchip_d33x_gpai_dma(DeviceState *gpai, DeviceState *dma)
{
    for (unsigned channel = 0; channel < D33X_GPAI_CHANNELS; channel++) {
        unsigned request = D33X_GPAI_DMA_FIRST + channel;
        hwaddr data = D33X_GPAI_BASE + D33X_GPAI_DATA0 +
                      channel * D33X_GPAI_CHANNEL_STRIDE;

        artinchip_dma_set_port(dma, request, data, 0);
        qdev_connect_gpio_out_named(gpai, "dma-request", channel,
                                   qdev_get_gpio_in_named(dma, "rx-request",
                                                          request));
    }
}

static DeviceState *artinchip_d33x_gpio(ArtInChipD33xState *soc,
                                      DeviceState *plic, const char *name,
                                      hwaddr base, unsigned irq,
                                      unsigned banks)
{
    DeviceState *gpio = qdev_new(TYPE_ARTINCHIP_GPIO);

    object_property_add_child(OBJECT(soc), name, OBJECT(gpio));
    qdev_prop_set_bit(gpio, "contiguous-banks", true);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(gpio), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(gpio), 0, base);
    for (unsigned bank = 0; bank < banks; bank++) {
        sysbus_connect_irq(SYS_BUS_DEVICE(gpio), bank,
                           qdev_get_gpio_in(plic, irq + bank));
    }
    return gpio;
}

static void artinchip_d33x_i2c(ArtInChipD33xState *soc, DeviceState *clock,
                              DeviceState *plic, DeviceState *dma, bool rt)
{
    unsigned count = rt ? 2 : 4;
    hwaddr base = rt ? D33X_RT_I2C_BASE : D33X_I2C_BASE;
    unsigned irq = rt ? D33X_RT_I2C_IRQ : D33X_I2C_IRQ;

    for (unsigned index = 0; index < count; index++) {
        g_autofree char *name = g_strdup_printf("%si2c%u", rt ? "rt-" : "",
                                               index);
        g_autofree char *gate = g_strdup_printf("i2c%u", index);
        DeviceState *i2c = qdev_new(TYPE_ARTINCHIP_I2C);
        SysBusDevice *busdev = SYS_BUS_DEVICE(i2c);
        hwaddr address = base + index * D33X_I2C_STRIDE;
        unsigned port = (rt ? D33X_RT_I2C_DMA : D33X_I2C_DMA) + index;

        object_property_add_child(OBJECT(soc), name, OBJECT(i2c));
        qdev_prop_set_string(i2c, "bus-name", name);
        qdev_prop_set_bit(i2c, "v20", true);
        qdev_connect_clock_in(i2c, "clock", qdev_get_clock_out(clock, gate));
        qdev_connect_gpio_out_named(clock, "i2c-reset", index,
                                   qdev_get_gpio_in_named(i2c, "reset", 0));
        sysbus_realize_and_unref(busdev, &error_fatal);
        sysbus_mmio_map(busdev, 0, address);
        sysbus_connect_irq(busdev, 0, qdev_get_gpio_in(plic, irq + index));
        artinchip_dma_set_port(dma, port, address + 0x10, address + 0x10);
        qdev_connect_gpio_out_named(i2c, "dma-tx", 0,
                                   qdev_get_gpio_in_named(dma, "tx-request",
                                                          port));
        qdev_connect_gpio_out_named(i2c, "dma-rx", 0,
                                   qdev_get_gpio_in_named(dma, "rx-request",
                                                          port));
    }
}

static void artinchip_d33x_qspi(ArtInChipD33xState *soc, DeviceState *cmu,
                               DeviceState *plic, DeviceState *dma, bool rt)
{
    for (unsigned index = 0; index < (rt ? 1 : D33X_QSPI_COUNT); index++) {
        g_autofree char *name = g_strdup_printf("qspi%u", index);
        DeviceState *qspi = qdev_new(TYPE_ARTINCHIP_QSPI);
        SysBusDevice *busdev = SYS_BUS_DEVICE(qspi);
        hwaddr base = rt ? D33X_RT_SPI_BASE :
                      D33X_QSPI0_BASE + index * D33X_QSPI_STRIDE;
        unsigned port = rt ? D33X_RT_SPI_DMA : D33X_QSPI0_DMA + index;

        object_property_add_child(OBJECT(soc), rt ? "r-spi" : name,
                                  OBJECT(qspi));
        qdev_prop_set_string(qspi, "bus-name", rt ? "r-spi" : name);
        qdev_prop_set_bit(qspi, "v34", true);
        qdev_connect_clock_in(qspi, "clock", qdev_get_clock_out(cmu, name));
        qdev_connect_gpio_out_named(cmu, "qspi-enable", index,
                                   qdev_get_gpio_in_named(qspi, "bus-enable",
                                                          0));
        qdev_connect_gpio_out_named(cmu, "qspi-reset", index,
                                   qdev_get_gpio_in_named(qspi, "reset", 0));
        sysbus_realize_and_unref(busdev, &error_fatal);
        sysbus_mmio_map(busdev, 0, base);
        if (!rt) {
            sysbus_connect_irq(busdev, 0,
                               qdev_get_gpio_in(plic, D33X_QSPI0_IRQ + index));
        }
        artinchip_dma_set_port(dma, port, base + ARTINCHIP_QSPI_RXD,
                              base + ARTINCHIP_QSPI_TXD);
        qdev_connect_gpio_out_named(qspi, "rx-request", 0,
                                   qdev_get_gpio_in_named(dma, "rx-request",
                                                          port));
        qdev_connect_gpio_out_named(qspi, "tx-request", 0,
                                   qdev_get_gpio_in_named(dma, "tx-request",
                                                          port));
    }
}

static void artinchip_d33x_i2s(ArtInChipD33xState *soc, DeviceState *cmu,
                              DeviceState *plic, DeviceState *dma)
{
    for (unsigned index = 0; index < D33X_I2S_COUNT; index++) {
        DeviceState *i2s = qdev_new(TYPE_ARTINCHIP_I2S);
        g_autofree char *name = g_strdup_printf("i2s%u", index);
        g_autofree char *bus = g_strdup_printf("%s-bus", name);
        g_autofree char *module = g_strdup_printf("%s-module", name);
        hwaddr base = D33X_I2S_BASE + index * 0x1000;
        unsigned port = D33X_I2S_DMA + index;

        object_property_add_child(OBJECT(soc), name, OBJECT(i2s));
        qdev_connect_clock_in(i2s, "bus-clock", qdev_get_clock_out(cmu, bus));
        qdev_connect_clock_in(i2s, "module-clock",
                              qdev_get_clock_out(cmu, module));
        qdev_connect_gpio_out_named(cmu, "i2s-reset", index,
                                   qdev_get_gpio_in_named(i2s, "reset", 0));
        sysbus_realize_and_unref(SYS_BUS_DEVICE(i2s), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(i2s), 0, base);
        sysbus_connect_irq(SYS_BUS_DEVICE(i2s), 0,
                           qdev_get_gpio_in(plic, D33X_I2S_IRQ + index));
        artinchip_dma_set_port(dma, port, base + ARTINCHIP_I2S_RX_DATA,
                              base + ARTINCHIP_I2S_TX_DATA);
        qdev_connect_gpio_out_named(i2s, "tx-request", 0,
                                    qdev_get_gpio_in_named(dma, "tx-request",
                                                           port));
        qdev_connect_gpio_out_named(i2s, "rx-request", 0,
                                    qdev_get_gpio_in_named(dma, "rx-request",
                                                           port));
    }
}

static DeviceState *artinchip_d33x_xpwm(ArtInChipD33xState *soc,
                                       DeviceState *cmu, unsigned channel,
                                       DeviceState *intc, DeviceState *dma,
                                       bool rt)
{
    g_autofree char *clock_name = g_strdup_printf("xpwm%u", channel);
    g_autofree char *name = rt ? NULL : g_strdup_printf("app-%s", clock_name);
    DeviceState *xpwm = qdev_new(TYPE_ARTINCHIP_XPWM);
    SysBusDevice *busdev = SYS_BUS_DEVICE(xpwm);
    hwaddr base = (rt ? D33X_RPWM_BASE : D33X_XPWM_BASE) +
                  channel * D33X_XPWM_STRIDE;
    unsigned request = (rt ? 2 : 56) + channel;
    unsigned irq = rt ? D33X_RPWM_IRQ + channel :
                   channel < 4 ? D33X_XPWM_IRQ + channel :
                   D33X_XPWM4_IRQ + channel - 4;

    object_property_add_child(OBJECT(soc), name ?: clock_name, OBJECT(xpwm));
    qdev_connect_clock_in(xpwm, "clock", qdev_get_clock_out(cmu, clock_name));
    qdev_connect_gpio_out_named(cmu, "xpwm-reset", channel,
                               qdev_get_gpio_in_named(xpwm, "reset", 0));
    sysbus_realize_and_unref(busdev, &error_fatal);
    sysbus_mmio_map(busdev, 0, base);
    artinchip_dma_set_port(dma, request, 0, base + ARTINCHIP_XPWM_FIFO);
    qdev_connect_gpio_out_named(xpwm, "tx-request", 0,
                           qdev_get_gpio_in_named(dma, "tx-request", request));
    sysbus_connect_irq(busdev, 0, qdev_get_gpio_in(intc, irq));
    return xpwm;
}

static DeviceState *artinchip_d33x_rt_init(ArtInChipD33xState *soc,
                                        DeviceState *prcm)
{
    DeviceState *hart = DEVICE(&soc->rt_cpu);
    DeviceState *clic = qdev_new(TYPE_RISCV_CLIC);
    DeviceState *sysmap = qdev_new(TYPE_RISCV_THEAD_SYSMAP);
    DeviceState *coret;
    MemoryRegion *clic_mmio;
    MemoryRegion *sysmap_mmio;
    RISCVCPU *cpu;

    memory_region_init(&soc->rt_memory, OBJECT(soc), "d33x.rt-memory", 4 * GiB);
    memory_region_init_alias(&soc->rt_shared, OBJECT(soc), "d33x.rt-shared",
                             get_system_memory(), 0, 4 * GiB);
    memory_region_add_subregion_overlap(&soc->rt_memory, 0,
                                        &soc->rt_shared, -1);
    object_property_set_link(OBJECT(hart), "memory", OBJECT(&soc->rt_memory),
                             &error_abort);
    qdev_prop_set_string(hart, "cpu-type", TYPE_RISCV_CPU_THEAD_E907F);
    qdev_prop_set_uint32(hart, "hartid-base", D33X_RT_HARTID);
    object_property_add_child(OBJECT(soc), "rt-clic", OBJECT(clic));
    qdev_prop_set_uint16(clic, "num-sources", D33X_RT_CLIC_SOURCES);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(clic), &error_fatal);
    object_property_set_link(OBJECT(hart), "clic", OBJECT(clic), &error_abort);
    sysbus_realize(SYS_BUS_DEVICE(hart), &error_fatal);
    cpu = &soc->rt_cpu.harts[0];
    CPU(cpu)->start_powered_off = true;
    object_property_set_link(OBJECT(prcm), "cpu1", OBJECT(cpu), &error_abort);

    clic_mmio = sysbus_mmio_get_region(SYS_BUS_DEVICE(clic), 0);
    memory_region_add_subregion(&soc->rt_memory, D33X_RT_CLIC_BASE, clic_mmio);
    sysbus_connect_irq(SYS_BUS_DEVICE(clic), 0,
                       qdev_get_gpio_in_named(DEVICE(cpu), "clic", 0));
    coret = riscv_aclint_mtimer_create(&soc->rt_memory, D33X_RT_CORET_BASE,
                                      32 * KiB, D33X_RT_HARTID, 1, 0,
                                      D33X_RT_CORET_MTIME, D33X_TIMEBASE_HZ,
                                      true);
    qdev_connect_gpio_out(coret, 0, qdev_get_gpio_in(clic, IRQ_M_TIMER));
    object_property_add_child(OBJECT(soc), "rt-sysmap", OBJECT(sysmap));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(sysmap), &error_fatal);
    sysmap_mmio = sysbus_mmio_get_region(SYS_BUS_DEVICE(sysmap), 0);
    memory_region_add_subregion(&soc->rt_memory, D33X_RT_SYSMAP_BASE,
                                sysmap_mmio);
    return clic;
}

static void artinchip_d33x_realize(DeviceState *dev, Error **errp)
{
    static const ArtInChipGPIOInputMux xpwm_pins[][11] = {
        { { 2, 6, 8 }, { 3, 0, 8 }, { 3, 8, 8 }, { 3, 16, 8 }, { 3, 24, 8 },
          { 4, 18, 8 }, { 5, 4, 8 }, { 5, 12, 8 }, { 5, 20, 8 }, { 7, 0, 8 } },
        { { 2, 7, 8 }, { 3, 1, 8 }, { 3, 9, 8 }, { 3, 17, 8 }, { 3, 25, 8 },
          { 4, 19, 8 }, { 5, 5, 8 }, { 5, 13, 8 }, { 5, 21, 8 }, { 7, 1, 8 } },
        { { 1, 6, 8 }, { 3, 2, 8 }, { 3, 10, 8 }, { 3, 18, 8 }, { 3, 26, 8 },
          { 4, 20, 8 }, { 5, 6, 8 }, { 5, 14, 8 }, { 5, 22, 8 }, { 6, 0, 8 } },
        { { 1, 7, 8 }, { 3, 3, 8 }, { 3, 11, 8 }, { 3, 19, 8 }, { 3, 27, 8 },
          { 4, 21, 8 }, { 5, 7, 8 }, { 5, 15, 8 }, { 5, 23, 8 }, { 6, 1, 8 } },
        { { 1, 8, 8 }, { 3, 4, 8 }, { 3, 12, 8 }, { 3, 20, 8 }, { 3, 28, 8 },
          { 4, 12, 8 }, { 5, 0, 8 }, { 5, 8, 8 }, { 5, 16, 8 }, { 5, 24, 8 },
          { 6, 2, 8 } },
        { { 1, 9, 8 }, { 3, 5, 8 }, { 3, 13, 8 }, { 3, 21, 8 }, { 3, 29, 8 },
          { 4, 13, 8 }, { 5, 1, 8 }, { 5, 9, 8 }, { 5, 17, 8 }, { 5, 25, 8 },
          { 6, 3, 8 } },
        { { 1, 10, 8 }, { 3, 6, 8 }, { 3, 14, 8 }, { 3, 22, 8 }, { 3, 30, 8 },
          { 4, 14, 8 }, { 5, 2, 8 }, { 5, 10, 8 }, { 5, 18, 8 }, { 5, 26, 8 },
          { 7, 0, 9 } },
        { { 1, 11, 8 }, { 3, 7, 8 }, { 3, 15, 8 }, { 3, 23, 8 }, { 3, 31, 8 },
          { 4, 15, 8 }, { 5, 3, 8 }, { 5, 11, 8 }, { 5, 19, 8 }, { 5, 27, 8 },
          { 7, 1, 9 } },
    };
    static const ArtInChipGPIOInputMux rt_pwm_pins[D33X_XPWM_RT_COUNT] = {
        [0] = { 0, 8, 8 },
        [2] = { 0, 6, 8 },
    };
    static const ArtInChipGPIOInputMux cap_pins[][5] = {
        { { 3, 0, 10 }, { 3, 3, 10 }, { 4, 4, 7 }, { 5, 0, 9 }, { 5, 25, 7 } },
        { { 3, 1, 10 }, { 3, 4, 10 }, { 4, 5, 7 }, { 5, 1, 9 }, { 5, 26, 7 } },
        { { 3, 2, 10 }, { 3, 5, 10 }, { 4, 6, 7 }, { 5, 2, 9 }, { 5, 27, 7 } },
    };
    static const ArtInChipGPIOInputMux qep0_pins[][2] = {
        { { 3, 6, 10 }, { 4, 0, 10 } },
        { { 3, 7, 10 }, { 4, 1, 10 } },
        { { 3, 8, 10 }, { 4, 2, 10 } },
    };
    static const ArtInChipGPIOInputMux gpt_pins[][3][3] = {
        { { { 4,  0, 8 }, { 5,  4, 10 }, { 5, 16, 10 } },
          { { 4,  1, 8 }, { 5,  5, 10 }, { 5, 17, 10 } },
          { { 4,  2, 8 }, { 5,  6, 10 }, { 5, 18, 10 } } },
        { { { 4,  5, 8 }, { 5,  9, 10 }, { 5, 21, 10 } },
          { { 4,  4, 8 }, { 5,  8, 10 }, { 5, 20, 10 } },
          { { 4,  3, 8 }, { 5,  7, 10 }, { 5, 19, 10 } } },
        { { { 4,  6, 8 }, { 5, 10, 10 }, { 5, 22, 10 } },
          { { 4,  7, 8 }, { 5, 11, 10 }, { 5, 23, 10 } },
          { { 4,  8, 8 }, { 5, 12, 10 }, { 5, 24, 10 } } },
        { { { 4, 11, 8 }, { 5, 15, 10 }, { 5, 27, 10 } },
          { { 4, 10, 8 }, { 5, 14, 10 }, { 5, 26, 10 } },
          { { 4,  9, 8 }, { 5, 13, 10 }, { 5, 25, 10 } } },
    };
    ArtInChipD33xState *soc = ARTINCHIP_D33X(dev);
    MemoryRegion *sysmem = get_system_memory();
    DeviceState *plic;
    DeviceState *cmu = qdev_new(TYPE_ARTINCHIP_CMU_V31);
    DeviceState *sid = qdev_new(TYPE_ARTINCHIP_SID);
    DeviceState *ce = qdev_new(TYPE_ARTINCHIP_CE);
    DeviceState *dma0 = qdev_new(TYPE_ARTINCHIP_DMA);
    DeviceState *epwm = qdev_new(TYPE_ARTINCHIP_EPWM);
    DeviceState *cap = qdev_new(TYPE_ARTINCHIP_CAP);
    DeviceState *qep = qdev_new(TYPE_ARTINCHIP_QEP);
    DeviceState *pwmcs_reset = qdev_new(TYPE_SPLIT_IRQ);
    DeviceState *axicfg = qdev_new(TYPE_ARTINCHIP_AXICFG);
    DeviceState *mtop = qdev_new(TYPE_ARTINCHIP_MTOP);
    DeviceState *mbox = qdev_new(TYPE_ARTINCHIP_MBOX);
    DeviceState *udc = qdev_new(TYPE_ARTINCHIP_UDC);
    DeviceState *usb_role = qdev_new(TYPE_SPLIT_IRQ);
    DeviceState *prcm = qdev_new(TYPE_ARTINCHIP_CMU_V31);
    DeviceState *syscfg = qdev_new(TYPE_ARTINCHIP_SYSCFG);
    DeviceState *ddr = qdev_new(TYPE_ARTINCHIP_D33X_DDR);
    DeviceState *adcim = qdev_new(TYPE_ARTINCHIP_ADCIM);
    DeviceState *gpai = qdev_new(TYPE_ARTINCHIP_GPAI);
    DeviceState *rtp;
    DeviceState *tsen = qdev_new(TYPE_ARTINCHIP_TSEN);
    DeviceState *codec = qdev_new(TYPE_ARTINCHIP_CODEC);
    DeviceState *ve = qdev_new(TYPE_ARTINCHIP_VE);
    DeviceState *dvp = qdev_new(TYPE_ARTINCHIP_DVP);
    DeviceState *artvg = qdev_new(TYPE_ARTINCHIP_ARTVG);
    DeviceState *de = qdev_new(TYPE_ARTINCHIP_DE_V20);
    DeviceState *dsi = qdev_new(TYPE_ARTINCHIP_DSI);
    DeviceState *dphy = qdev_new(TYPE_ARTINCHIP_DPHY);
    DeviceState *rtc = qdev_new(TYPE_ARTINCHIP_RTC);
    DeviceState *gtc = qdev_new(TYPE_ARTINCHIP_GTC);
    DeviceState *wri = qdev_new(TYPE_ARTINCHIP_WRI);
    DeviceState *wdt = qdev_new(TYPE_ARTINCHIP_WDT);
    DeviceState *gpio;
    DeviceState *rt_gpio;
    DeviceState *rt_clic = NULL;
    DeviceState *pwm_dma[2] = { NULL };
    char plic_contexts[] = "MS,MS";
    Object *app_parent = OBJECT(soc);

    object_property_add_child(OBJECT(soc), "dma0", OBJECT(dma0));
    if (soc->experimental_rt) {
        object_initialize_child(OBJECT(soc), "app-cluster", &soc->app_cluster,
                                TYPE_CPU_CLUSTER);
        qdev_prop_set_uint32(DEVICE(&soc->app_cluster), "cluster-id", 0);
        app_parent = OBJECT(&soc->app_cluster);
    }
    object_initialize_child(app_parent, "cpus", &soc->cpus,
                            TYPE_RISCV_HART_ARRAY);
    qdev_prop_set_string(DEVICE(&soc->cpus), "cpu-type", soc->cpu_type);
    qdev_prop_set_uint32(DEVICE(&soc->cpus), "num-harts", D33X_HARTS);
    qdev_prop_set_uint64(DEVICE(&soc->cpus), "resetvec", soc->resetvec);
    sysbus_realize(SYS_BUS_DEVICE(&soc->cpus), &error_fatal);
    CPU(&soc->cpus.harts[1])->start_powered_off = true;
    if (soc->experimental_rt) {
        object_initialize_child(OBJECT(soc), "rt-cluster", &soc->rt_cluster,
                                TYPE_CPU_CLUSTER);
        qdev_prop_set_uint32(DEVICE(&soc->rt_cluster), "cluster-id", 1);
        object_initialize_child(OBJECT(&soc->rt_cluster), "rt-cpu", &soc->rt_cpu,
                                TYPE_RISCV_HART_ARRAY);
        rt_clic = artinchip_d33x_rt_init(soc, prcm);
        qdev_realize(DEVICE(&soc->app_cluster), NULL, &error_fatal);
        qdev_realize(DEVICE(&soc->rt_cluster), NULL, &error_fatal);
    }

    memory_region_init_ram(&soc->sram, OBJECT(soc), "d33x.sram",
                           D33X_SRAM_SIZE, &error_fatal);
    memory_region_add_subregion(sysmem, D33X_SRAM_BASE, &soc->sram);
    memory_region_init_ram(&soc->app_mcan_ram, OBJECT(soc), "d33x.app-mcan-ram",
                           D33X_MCAN_RAM_SIZE, &error_fatal);
    memory_region_add_subregion(sysmem, D33X_APP_MCAN_RAM_BASE,
                                &soc->app_mcan_ram);
    memory_region_init_ram(&soc->rt_mcan_ram, OBJECT(soc), "d33x.rt-mcan-ram",
                           D33X_MCAN_RAM_SIZE, &error_fatal);
    memory_region_add_subregion(sysmem, D33X_RT_MCAN_RAM_BASE,
                                &soc->rt_mcan_ram);

    plic = DEVICE(sifive_plic_create(sysmem, D33X_PLIC_BASE, plic_contexts,
                                    D33X_HARTS, 0, D33X_PLIC_SOURCES,
                                    7, 0, 0x1000, 0x2000, 0x80, 0x200000,
                                    0x1000, D33X_PLIC_SIZE));
    sifive_plic_enable_level_sensitive(plic);
    riscv_aclint_swi_create(sysmem, D33X_CLINT_BASE, 0, D33X_HARTS, false);
    riscv_aclint_mtimer_create(sysmem, D33X_CLINT_BASE + RISCV_ACLINT_SWI_SIZE,
                             RISCV_ACLINT_DEFAULT_MTIMER_SIZE, 0, D33X_HARTS,
                             RISCV_ACLINT_DEFAULT_MTIMECMP,
                             RISCV_ACLINT_DEFAULT_MTIME, D33X_TIMEBASE_HZ,
                             true);


    gpio = artinchip_d33x_gpio(soc, plic, "gpio", D33X_GPIO_BASE, 100, 8);
    rt_gpio = artinchip_d33x_gpio(soc, plic, "rt-gpio", D33X_RT_GPIO_BASE,
                                  20, 2);
    soc->boot_strap = qdev_get_gpio_in_named(rt_gpio, "pin-in", 4);

    object_property_add_child(OBJECT(soc), "cmu", OBJECT(cmu));
    object_property_set_link(OBJECT(cmu), "cpu1", OBJECT(&soc->cpus.harts[1]),
                             &error_abort);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(cmu), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(cmu), 0, D33X_CMU_BASE);
    object_property_add_child(OBJECT(soc), "prcm", OBJECT(prcm));
    qdev_prop_set_bit(prcm, "rt-domain", true);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(prcm), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(prcm), 0, D33X_PRCM_BASE);
    for (unsigned index = 0; index < D33X_MCAN_COUNT; index++) {
        bool rt = index >= 2;
        unsigned port = index % 2;
        unsigned irq = (rt ? 36 : 42) + 3 * port;
        DeviceState *controller = rt ? prcm : cmu;
        MemoryRegion *ram = rt ? &soc->rt_mcan_ram : &soc->app_mcan_ram;
        hwaddr base = rt ? 0x012c0000 : 0x102c0000;
        g_autofree char *clock_name = g_strdup_printf("mcan%u", port);
        g_autofree char *name = g_strdup_printf("%s%s", rt ? "r-" : "",
                                                clock_name);
        DeviceState *mcan = qdev_new(TYPE_BOSCH_MCAN);
        SysBusDevice *busdev = SYS_BUS_DEVICE(mcan);

        object_property_add_child(OBJECT(soc), name, OBJECT(mcan));
        object_property_set_link(OBJECT(mcan), "message-ram", OBJECT(ram),
                                 &error_abort);
        if (soc->canbus[index]) {
            object_property_set_link(OBJECT(mcan), "canbus",
                                     OBJECT(soc->canbus[index]), &error_abort);
        }
        qdev_prop_set_bit(mcan, "d33x-dmu", true);
        qdev_connect_clock_in(mcan, "clock",
                              qdev_get_clock_out(controller, clock_name));
        qdev_connect_gpio_out_named(controller, "mcan-reset", port,
                                   qdev_get_gpio_in_named(mcan, "reset", 0));
        sysbus_realize_and_unref(busdev, &error_fatal);
        sysbus_mmio_map(busdev, 0, base + port * 0x1000);
        sysbus_connect_irq(busdev, 0, qdev_get_gpio_in(plic, irq));
        sysbus_connect_irq(busdev, 1, qdev_get_gpio_in(plic, irq + 1));
        for (unsigned fifo = 0; fifo < 2; fifo++) {
            unsigned request = (rt ? 12 : 25) + 5 * port + fifo;
            hwaddr window = base + port * 0x1000 + 0x280 + 0x80 * fifo;

            artinchip_dma_set_port(dma0, request, window, 0);
            qdev_connect_gpio_out_named(mcan, "rx-request", fifo,
                qdev_get_gpio_in_named(dma0, "rx-request", request));
        }
    }
    for (unsigned index = 0; index < D33X_GMAC_COUNT; index++) {
        g_autofree char *name = g_strdup_printf("gmac%u", index);
        DeviceState *gmac = qdev_new(TYPE_ARTINCHIP_GMAC);
        SysBusDevice *busdev = SYS_BUS_DEVICE(gmac);

        object_property_add_child(OBJECT(soc), name, OBJECT(gmac));
        qdev_prop_set_uint32(gmac, "version", 0x101);
        qdev_prop_set_bit(gmac, "enhanced-descriptors", true);
        if (qemu_configure_nic_device(gmac, false, NULL)) {
            qdev_prop_set_uint8(gmac, "phy-addr", 1);
        }
        qdev_connect_clock_in(gmac, "clock", qdev_get_clock_out(cmu, name));
        qdev_connect_gpio_out_named(cmu, "gmac-reset", index,
                                   qdev_get_gpio_in_named(gmac, "reset", 0));
        sysbus_realize_and_unref(busdev, &error_fatal);
        sysbus_mmio_map(busdev, 0, D33X_GMAC0_BASE + index * D33X_GMAC_STRIDE);
        sysbus_connect_irq(busdev, 0, qdev_get_gpio_in(plic, D33X_GMAC0_IRQ +
                                                    index));
    }

    object_property_add_child(OBJECT(soc), "ddr", OBJECT(ddr));
    qdev_connect_clock_in(ddr, "controller-clock", qdev_get_clock_out(cmu, "ddrc"));
    qdev_connect_clock_in(ddr, "phy-clock", qdev_get_clock_out(cmu, "ddr-phy"));
    qdev_connect_gpio_out_named(cmu, "ddr-apb-reset", 0,
                               qdev_get_gpio_in_named(ddr, "apb-reset", 0));
    qdev_connect_gpio_out_named(cmu, "ddr-apb-reset", 1,
                               qdev_get_gpio_in_named(ddr, "apb-reset", 1));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(ddr), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(ddr), 0, D33X_DDRC_BASE);
    sysbus_mmio_map(SYS_BUS_DEVICE(ddr), 1, D33X_DDR_PHY_BASE);

    object_property_add_child(OBJECT(soc), "adcim", OBJECT(adcim));
    qdev_prop_set_bit(adcim, "v13", true);
    qdev_connect_clock_in(adcim, "bus-clock", qdev_get_clock_out(cmu, "adcim-bus"));
    qdev_connect_clock_in(adcim, "adc-clock", qdev_get_clock_out(cmu, "adcim"));
    qdev_connect_gpio_out_named(cmu, "adcim-reset", 0,
                               qdev_get_gpio_in_named(adcim, "reset", 0));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(adcim), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(adcim), 0, D33X_ADCIM_BASE);

    object_property_add_child(OBJECT(soc), "gpai", OBJECT(gpai));
    qdev_prop_set_bit(gpai, "v22", true);
    qdev_connect_clock_in(gpai, "clock", qdev_get_clock_out(cmu, "gpai"));
    qdev_connect_gpio_out_named(cmu, "gpai-reset", 0,
                               qdev_get_gpio_in_named(gpai, "reset", 0));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(gpai), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(gpai), 0, D33X_GPAI_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(gpai), 0,
                       qdev_get_gpio_in(plic, D33X_GPAI_IRQ));
    rtp = artinchip_rtp_create(OBJECT(soc), cmu, "rtp", plic, 149,
                              0x19252000, 0x200, &error_fatal);

    object_property_add_child(OBJECT(soc), "tsen", OBJECT(tsen));
    qdev_prop_set_bit(tsen, "v121", true);
    qdev_connect_clock_in(tsen, "clock", qdev_get_clock_out(cmu, "ths"));
    qdev_connect_gpio_out_named(cmu, "ths-reset", 0,
                               qdev_get_gpio_in_named(tsen, "reset", 0));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(tsen), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(tsen), 0, D33X_THS_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(tsen), 0,
                       qdev_get_gpio_in(plic, D33X_THS_IRQ));

    object_property_add_child(OBJECT(soc), "codec", OBJECT(codec));
    qdev_connect_clock_in(codec, "bus-clock",
                          qdev_get_clock_out(cmu, "audio-bus"));
    qdev_connect_clock_in(codec, "module-clock",
                          qdev_get_clock_out(cmu, "audio"));
    qdev_connect_gpio_out_named(cmu, "audio-reset", 0,
                               qdev_get_gpio_in_named(codec, "reset", 0));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(codec), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(codec), 0, D33X_CODEC_BASE);

    object_property_add_child(OBJECT(soc), "ve", OBJECT(ve));
    qdev_prop_set_bit(ve, "v30", true);
    qdev_prop_set_uint32(ve, "version", 0x501);
    qdev_connect_clock_in(ve, "clock", qdev_get_clock_out(cmu, "ve"));
    qdev_connect_gpio_out_named(cmu, "ve-reset", 0,
                               qdev_get_gpio_in_named(ve, "reset", 0));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(ve), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(ve), 0, D33X_VE_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(ve), 0,
                       qdev_get_gpio_in(plic, D33X_VE_IRQ));

    object_property_add_child(OBJECT(soc), "dvp", OBJECT(dvp));
    qdev_prop_set_uint8(dvp, "layout", 21);
    qdev_prop_set_uint32(dvp, "version", 0);
    qdev_connect_clock_in(dvp, "clock", qdev_get_clock_out(cmu, "dvp"));
    qdev_connect_gpio_out_named(cmu, "dvp-reset", 0,
                               qdev_get_gpio_in_named(dvp, "reset", 0));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dvp), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(dvp), 0, D33X_DVP_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(dvp), 0,
                       qdev_get_gpio_in(plic, D33X_DVP_IRQ));

    object_property_add_child(OBJECT(soc), "artvg", OBJECT(artvg));
    qdev_connect_clock_in(artvg, "clock", qdev_get_clock_out(cmu, "artvg"));
    qdev_connect_gpio_out_named(cmu, "artvg-reset", 0,
                               qdev_get_gpio_in_named(artvg, "reset", 0));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(artvg), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(artvg), 0, D33X_ARTVG_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(artvg), 0,
                       qdev_get_gpio_in(plic, D33X_ARTVG_IRQ));

    object_property_add_child(OBJECT(soc), "de", OBJECT(de));
    qdev_connect_clock_in(de, "clock", qdev_get_clock_out(cmu, "de"));
    qdev_connect_clock_in(de, "pixel-clock",
                          qdev_get_clock_out(cmu, "disp0-pixel"));
    qdev_connect_gpio_out_named(cmu, "de-reset", 0,
                               qdev_get_gpio_in_named(de, "reset", 0));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(de), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(de), 0, D33X_DE_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(de), 0,
                       qdev_get_gpio_in(plic, D33X_DE_TOP_IRQ));
    sysbus_connect_irq(SYS_BUS_DEVICE(de), 1,
                       qdev_get_gpio_in(plic, D33X_DE_PORT0_IRQ));

    if (soc->rgb_output) {
        DeviceState *rgb = qdev_new(TYPE_ARTINCHIP_RGB);

        object_property_add_child(OBJECT(soc), "rgb0", OBJECT(rgb));
        qdev_connect_clock_in(rgb, "clock", qdev_get_clock_out(cmu, "lcd0"));
        qdev_connect_gpio_out_named(cmu, "lcd0-reset", 0,
                                   qdev_get_gpio_in_named(rgb, "reset", 0));
        qdev_connect_gpio_out_named(rgb, "video", 0,
                                  qdev_get_gpio_in_named(de, "output-enable", 0));
        sysbus_realize_and_unref(SYS_BUS_DEVICE(rgb), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(rgb), 0, D33X_RGB0_BASE);
    } else {
        qdev_connect_gpio_out_named(dsi, "video", 0,
                                  qdev_get_gpio_in_named(de, "output-enable", 0));
    }

    object_property_add_child(OBJECT(soc), "dsi0", OBJECT(dsi));
    qdev_prop_set_bit(dsi, "external-phy", true);
    qdev_connect_clock_in(dsi, "clock", qdev_get_clock_out(cmu, "dsi0"));
    qdev_connect_gpio_out_named(cmu, "dsi0-reset", 0,
                               qdev_get_gpio_in_named(dsi, "reset", 0));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dsi), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(dsi), 0, D33X_DSI0_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(dsi), 0,
                       qdev_get_gpio_in(plic, D33X_DSI0_IRQ));

    object_property_add_child(OBJECT(soc), "dphy0", OBJECT(dphy));
    qdev_connect_clock_in(dphy, "clock", qdev_get_clock_out(cmu, "dphy0"));
    qdev_connect_gpio_out_named(cmu, "dphy0-reset", 0,
                               qdev_get_gpio_in_named(dphy, "reset", 0));
    qdev_connect_gpio_out_named(dphy, "ready", 0,
                               qdev_get_gpio_in_named(dsi, "phy-ready", 0));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dphy), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(dphy), 0, D33X_DPHY0_BASE);

    object_property_add_child(OBJECT(soc), "epwm", OBJECT(epwm));
    qdev_connect_clock_in(epwm, "clock", qdev_get_clock_out(cmu, "pwmcs"));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(epwm), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(epwm), 0, D33X_EPWM_BASE);
    sysbus_mmio_map(SYS_BUS_DEVICE(epwm), 1, D33X_EPWM_GLOBAL_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(epwm), 0,
                       qdev_get_gpio_in(plic, D33X_EPWM_IRQ));
    qdev_connect_gpio_out_named(epwm, "fault-irq", 0,
                               qdev_get_gpio_in(plic, 50));

    object_property_add_child(OBJECT(soc), "cap", OBJECT(cap));
    qdev_connect_clock_in(cap, "clock", qdev_get_clock_out(cmu, "pwmcs"));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(cap), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(cap), 0, D33X_CAP_BASE);
    sysbus_mmio_map_overlap(SYS_BUS_DEVICE(cap), 1, D33X_EPWM_GLOBAL_BASE, 1);
    sysbus_connect_irq(SYS_BUS_DEVICE(cap), 0,
                       qdev_get_gpio_in(plic, D33X_CAP_IRQ));
    for (unsigned index = 0; index < ARRAY_SIZE(cap_pins); index++) {
        artinchip_gpio_connect_mux_input(gpio,
            qdev_get_gpio_in_named(cap, "capture-in", index),
            cap_pins[index], ARRAY_SIZE(cap_pins[index]));
    }

    object_property_add_child(OBJECT(soc), "qep", OBJECT(qep));
    qdev_prop_set_uint8(qep, "layout", 33);
    qdev_prop_set_uint8(qep, "channels", 10);
    qdev_prop_set_uint32(qep, "version", 0x230);
    qdev_connect_clock_in(qep, "clock", qdev_get_clock_out(cmu, "pwmcs"));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(qep), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(qep), 0, D33X_EPWM_BASE + 0x2000);
    sysbus_mmio_map_overlap(SYS_BUS_DEVICE(qep), 1, D33X_EPWM_GLOBAL_BASE, 1);
    sysbus_connect_irq(SYS_BUS_DEVICE(qep), 0, qdev_get_gpio_in(plic,
                                                             D33X_QEP_IRQ));
    for (unsigned index = 0; index < ARTINCHIP_CAP_EPWM_INPUTS; index++) {
        DeviceState *split = qdev_new(TYPE_SPLIT_IRQ);
        g_autofree char *name = g_strdup_printf("epwm-output-%u", index);

        object_property_add_child(OBJECT(soc), name, OBJECT(split));
        qdev_prop_set_uint16(split, "num-lines", 2);
        qdev_realize_and_unref(split, NULL, &error_fatal);
        qdev_connect_gpio_out(split, 0,
                              qdev_get_gpio_in_named(cap, "epwm-in", index));
        qdev_connect_gpio_out(split, 1,
                              qdev_get_gpio_in_named(qep, "epwm-in", index));
        qdev_connect_gpio_out_named(epwm, "pwm", index,
                                    qdev_get_gpio_in(split, 0));
    }
    for (unsigned signal = 0; signal < ARRAY_SIZE(qep0_pins); signal++) {
        artinchip_gpio_connect_mux_input(gpio,
            qdev_get_gpio_in_named(qep, "encoder-in", signal),
            qep0_pins[signal], ARRAY_SIZE(qep0_pins[signal]));
    }

    object_property_add_child(OBJECT(soc), "pwmcs-reset", OBJECT(pwmcs_reset));
    qdev_prop_set_uint16(pwmcs_reset, "num-lines", 3);
    qdev_realize_and_unref(pwmcs_reset, NULL, &error_fatal);
    qdev_connect_gpio_out_named(cmu, "pwmcs-reset", 0,
                               qdev_get_gpio_in(pwmcs_reset, 0));
    qdev_connect_gpio_out(pwmcs_reset, 0,
                         qdev_get_gpio_in_named(epwm, "reset", 0));
    qdev_connect_gpio_out(pwmcs_reset, 1,
                         qdev_get_gpio_in_named(cap, "reset", 0));
    qdev_connect_gpio_out(pwmcs_reset, 2,
                         qdev_get_gpio_in_named(qep, "reset", 0));

    object_property_add_child(OBJECT(soc), "mtop", OBJECT(mtop));
    qdev_connect_clock_in(mtop, "clock", qdev_get_clock_out(cmu, "mtop"));
    qdev_connect_gpio_out_named(cmu, "mtop-axi-enable", 0,
                               qdev_get_gpio_in_named(mtop, "axi-enable", 0));
    qdev_connect_gpio_out_named(cmu, "mtop-reset", 0,
                               qdev_get_gpio_in_named(mtop, "reset", 0));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(axicfg), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(axicfg), 0, D33X_AXICFG_BASE);

    sysbus_realize_and_unref(SYS_BUS_DEVICE(mtop), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(mtop), 0, D33X_MTOP_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(mtop), 0,
                       qdev_get_gpio_in(plic, D33X_MTOP_IRQ));

    object_property_add_child(OBJECT(soc), "mbox", OBJECT(mbox));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(mbox), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(mbox), 0, D33X_MBOX_APP_BASE);
    sysbus_mmio_map(SYS_BUS_DEVICE(mbox), 1, D33X_MBOX_RT_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(mbox), 0,
                       qdev_get_gpio_in(plic, D33X_MBOX_APP_IRQ));
    if (rt_clic) {
        sysbus_connect_irq(SYS_BUS_DEVICE(mbox), 1,
                           qdev_get_gpio_in(rt_clic, D33X_MBOX_RT_IRQ));
    }

    object_property_add_child(OBJECT(soc), "sid", OBJECT(sid));
    qdev_prop_set_bit(sid, "v21", true);
    qdev_connect_clock_in(sid, "bus-clock", qdev_get_clock_out(cmu, "sid-bus"));
    qdev_connect_clock_in(sid, "module-clock",
                          qdev_get_clock_out(cmu, "sid-module"));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(sid), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(sid), 0, D33X_SID_BASE);

    object_property_add_child(OBJECT(soc), "ce", OBJECT(ce));
    qdev_connect_clock_in(ce, "clock", qdev_get_clock_out(cmu, "ce"));
    qdev_connect_gpio_out_named(cmu, "ce-reset", 0,
                               qdev_get_gpio_in_named(ce, "reset", 0));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(ce), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(ce), 0, D33X_CE_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(ce), 0,
                       qdev_get_gpio_in(plic, D33X_CE_IRQ));

    for (unsigned index = 0; index < 3; index++) {
        DeviceState *dma = index ? qdev_new(TYPE_ARTINCHIP_DMA) : dma0;
        bool rt = index == 2;
        unsigned gate = rt ? 0 : index;
        DeviceState *clock_controller = rt ? prcm : cmu;
        g_autofree char *clock_name = g_strdup_printf("dma%u", gate);
        hwaddr base = rt ? D33X_RT_DMA_BASE :
                      D33X_DMA0_BASE + D33X_DMA_STRIDE * index;
        unsigned irq = rt ? D33X_RT_DMA_IRQ : D33X_DMA0_IRQ + index;
        unsigned mtop_port = (rt ? 2 : 1) * ARTINCHIP_MTOP_PORTS_PER_GROUP +
                             (rt ? 1 : index + 1);
        qemu_irq axi_enable = qdev_get_gpio_in_named(dma, "axi-enable", 0);

        if (index) {
            object_property_add_child(OBJECT(soc), rt ? "r-dma" : clock_name,
                                      OBJECT(dma));
        }
        qdev_prop_set_bit(dma, "v30", true);
        qdev_prop_set_uint8(dma, "v32-channels", index ? 4 : 12);
        artinchip_dma_set_accounting(dma, artinchip_mtop_account, mtop,
                                     mtop_port);
        qdev_connect_clock_in(dma, "clock",
                              qdev_get_clock_out(clock_controller, clock_name));
        qdev_connect_gpio_out_named(clock_controller, "dma-axi-enable", gate,
                                   axi_enable);
        qdev_connect_gpio_out_named(clock_controller, "dma-reset", gate,
                                   qdev_get_gpio_in_named(dma, "reset", 0));
        sysbus_realize_and_unref(SYS_BUS_DEVICE(dma), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(dma), 0, base);
        sysbus_connect_irq(SYS_BUS_DEVICE(dma), 0,
                           qdev_get_gpio_in(plic, irq));
        if (index != 1) {
            artinchip_d33x_i2c(soc, clock_controller, plic, dma, rt);
        }
        if (rt) {
            artinchip_d33x_qspi(soc, prcm, plic, dma, true);
            pwm_dma[1] = dma;
        }
        if (index == 0) {
            pwm_dma[0] = dma;
            artinchip_d33x_i2s(soc, cmu, plic, dma);
            artinchip_d33x_qspi(soc, cmu, plic, dma, false);
            artinchip_d33x_uart(soc, plic, dma, cmu, false);
            artinchip_d33x_uart(soc, rt_clic ?: plic, dma, prcm, true);
            artinchip_d33x_gpai_dma(gpai, dma);
            artinchip_dma_set_port(dma, 79, 0x19252000 + ARTINCHIP_RTP_DATA, 0);
            qdev_connect_gpio_out_named(rtp, "rx-request", 0,
                qdev_get_gpio_in_named(dma, "rx-request", 79));
            artinchip_dma_set_port(dma, D33X_CODEC_DMA,
                                  D33X_CODEC_BASE + ARTINCHIP_CODEC_DMIC_DATA,
                                  D33X_CODEC_BASE + ARTINCHIP_CODEC_TX_DATA);
            artinchip_dma_set_port(dma, D33X_CODEC_ADC_DMA,
                                  D33X_CODEC_BASE + ARTINCHIP_CODEC_ADC_DATA,
                                  0);
            qdev_connect_gpio_out_named(codec, "dma-request",
                ARTINCHIP_CODEC_TX_DRQ,
                qdev_get_gpio_in_named(dma, "tx-request", D33X_CODEC_DMA));
            qdev_connect_gpio_out_named(codec, "dma-request",
                ARTINCHIP_CODEC_DMIC_DRQ,
                qdev_get_gpio_in_named(dma, "rx-request", D33X_CODEC_DMA));
            qdev_connect_gpio_out_named(codec, "dma-request",
                ARTINCHIP_CODEC_ADC_DRQ,
                qdev_get_gpio_in_named(dma, "rx-request", D33X_CODEC_ADC_DMA));
        }
    }

    for (unsigned channel = 0; channel < D33X_XPWM_RT_COUNT; channel++) {
        DeviceState *xpwm = artinchip_d33x_xpwm(soc, prcm, channel,
                                                rt_clic ?: plic,
                                                pwm_dma[1], true);

        if (rt_pwm_pins[channel].function) {
            qemu_irq route = artinchip_gpio_mux_output(rt_gpio,
                                       &rt_pwm_pins[channel], 1, NULL);

            qdev_connect_gpio_out_named(xpwm, "pwm", 0, route);
        }
    }
    for (unsigned channel = 0; channel < D33X_XPWM_AP_COUNT; channel++) {
        DeviceState *xpwm = artinchip_d33x_xpwm(soc, cmu, channel, plic,
                                                pwm_dma[0], false);
        const ArtInChipGPIOInputMux *pins = xpwm_pins[channel];
        size_t count = ARRAY_SIZE(xpwm_pins[channel]);
        qemu_irq route = artinchip_gpio_mux_output(gpio, pins,
                                   count - !pins[count - 1].function, NULL);

        qdev_connect_gpio_out_named(xpwm, "pwm", 0, route);
    }
    for (unsigned channel = 0; channel < D33X_GPT_COUNT; channel++) {
        g_autofree char *name = g_strdup_printf("gpt%u", channel);
        DeviceState *gpt = qdev_new(TYPE_ARTINCHIP_GPT);
        SysBusDevice *busdev = SYS_BUS_DEVICE(gpt);

        object_property_add_child(OBJECT(soc), name, OBJECT(gpt));
        qdev_connect_clock_in(gpt, "clock", qdev_get_clock_out(cmu, name));
        qdev_connect_gpio_out_named(cmu, "gpt-reset", channel,
                                   qdev_get_gpio_in_named(gpt, "reset", 0));
        sysbus_realize_and_unref(busdev, &error_fatal);
        sysbus_mmio_map(busdev, 0, D33X_GPT_BASE + channel * D33X_GPT_STRIDE);
        sysbus_connect_irq(busdev, 0, qdev_get_gpio_in(plic,
                                                    D33X_GPT0_IRQ + channel));
        for (unsigned output = 0; output < 2; output++) {
            const ArtInChipGPIOInputMux *pins = gpt_pins[channel][output];
            qemu_irq route = artinchip_gpio_mux_output(gpio, pins,
                                ARRAY_SIZE(gpt_pins[channel][output]), NULL);

            qdev_connect_gpio_out_named(gpt, "compare-out", output, route);
        }
        artinchip_gpio_connect_mux_input(gpio,
            qdev_get_gpio_in_named(gpt, "trigger-in", 0), gpt_pins[channel][2],
            ARRAY_SIZE(gpt_pins[channel][2]));
    }

    object_property_add_child(OBJECT(soc), "syscfg", OBJECT(syscfg));
    qdev_prop_set_bit(syscfg, "v21", true);
    qdev_connect_clock_in(syscfg, "clock", qdev_get_clock_out(cmu, "syscfg"));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(syscfg), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(syscfg), 0, D33X_SYSCFG_BASE);
    qdev_connect_gpio_out_named(syscfg, "usb-pll", 0,
                               qdev_get_gpio_in_named(cmu, "usb-pll", 0));

    object_property_add_child(OBJECT(soc), "udc", OBJECT(udc));
    qdev_prop_set_bit(udc, "v30", true);
    qdev_connect_clock_in(udc, "clock", qdev_get_clock_out(cmu, "usbd"));
    qdev_connect_clock_in(udc, "phy-clock", qdev_get_clock_out(cmu, "usbphy0"));
    qdev_connect_gpio_out_named(cmu, "usb-dev-reset", 0,
                               qdev_get_gpio_in_named(udc, "reset", 0));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(udc), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(udc), 0, D33X_USB_DEV_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(udc), 0,
                       qdev_get_gpio_in(plic, D33X_USB_DEV_IRQ));

    object_property_add_child(OBJECT(soc), "usb0-role", OBJECT(usb_role));
    qdev_prop_set_uint16(usb_role, "num-lines", 2);
    qdev_realize_and_unref(usb_role, NULL, &error_fatal);
    qdev_connect_gpio_out_named(syscfg, "usb-device", 0,
                               qdev_get_gpio_in(usb_role, 0));
    qdev_connect_gpio_out(usb_role, 0,
                         qdev_get_gpio_in_named(udc, "device-mode", 0));

    for (unsigned index = 0; index < 2; index++) {
        g_autofree char *name = g_strdup_printf("usbh%u", index);
        g_autofree char *phy = g_strdup_printf("usbphy%u", index);
        DeviceState *usb = qdev_new(TYPE_ARTINCHIP_USB_HOST);
        SysBusDevice *usb_bus = SYS_BUS_DEVICE(usb);
        unsigned irq = D33X_USB_HOST0_IRQ + index * 2;

        object_property_add_child(OBJECT(soc), name, OBJECT(usb));
        qdev_connect_clock_in(usb, "host-clock", qdev_get_clock_out(cmu, name));
        qdev_connect_clock_in(usb, "phy-clock", qdev_get_clock_out(cmu, phy));
        qdev_connect_gpio_out_named(cmu, "usb-host-reset", index,
                                   qdev_get_gpio_in_named(usb, "reset", 0));
        qdev_connect_gpio_out_named(cmu, "usb-phy-reset", index,
                                   qdev_get_gpio_in_named(usb, "reset", 1));
        sysbus_realize_and_unref(usb_bus, &error_fatal);
        if (!index) {
            qdev_connect_gpio_out(usb_role, 1,
                                 qdev_get_gpio_in_named(usb, "device-mode", 0));
        }
        sysbus_mmio_map(usb_bus, 0,
                        D33X_USB_HOST0_BASE + index * D33X_USB_HOST_STRIDE);
        sysbus_connect_irq(usb_bus, 0, qdev_get_gpio_in(plic, irq));
        sysbus_connect_irq(usb_bus, 1, qdev_get_gpio_in(plic, irq + 1));
    }

    object_property_add_child(OBJECT(soc), "rtc", OBJECT(rtc));
    qdev_connect_gpio_out_named(prcm, "rtc-enable", 0,
                               qdev_get_gpio_in_named(rtc, "bus-enable", 0));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(rtc), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(rtc), 0, D33X_RTC_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(rtc), 0,
                       qdev_get_gpio_in(plic, D33X_RTC_IRQ));

    object_property_add_child(OBJECT(soc), "gtc", OBJECT(gtc));
    qdev_connect_clock_in(gtc, "clock", qdev_get_clock_out(prcm, "gtc"));
    qdev_connect_gpio_out_named(prcm, "gtc-reset", 0,
                               qdev_get_gpio_in_named(gtc, "reset", 0));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(gtc), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(gtc), 0, D33X_GTC_BASE);

    object_property_add_child(OBJECT(soc), "wri", OBJECT(wri));
    qdev_prop_set_uint32(wri, "version", 0x201);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(wri), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(wri), 0, D33X_WRI_BASE);

    object_property_add_child(OBJECT(soc), "wdt", OBJECT(wdt));
    qdev_connect_gpio_out_named(wdt, "timeout", 0,
                               qdev_get_gpio_in_named(wri, "watchdog", 0));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(wdt), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(wdt), 0, D33X_WDT_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(wdt), 0,
                       qdev_get_gpio_in(plic, D33X_WDT_IRQ));

    for (unsigned index = 0; index < D33X_SDMC_COUNT; index++) {
        g_autofree char *name = g_strdup_printf("sdmc%u", index);
        DeviceState *sdmc = qdev_new(TYPE_ARTINCHIP_SDMC);
        SysBusDevice *sdmc_bus = SYS_BUS_DEVICE(sdmc);

        object_property_add_child(OBJECT(soc), name, OBJECT(sdmc));
        qdev_prop_set_string(sdmc, "bus-name", name);
        qdev_connect_clock_in(sdmc, "clock", qdev_get_clock_out(cmu, name));
        qdev_connect_gpio_out_named(cmu, "sdmc-reset", index,
                                   qdev_get_gpio_in_named(sdmc, "reset", 0));
        sysbus_realize_and_unref(sdmc_bus, &error_fatal);
        sysbus_mmio_map(sdmc_bus, 0,
                        D33X_SDMC0_BASE + index * D33X_SDMC_STRIDE);
        sysbus_connect_irq(sdmc_bus, 0,
                           qdev_get_gpio_in(plic, D33X_SDMC0_IRQ + index));
    }
}

static const Property artinchip_d33x_properties[] = {
    DEFINE_PROP_BOOL("rgb-output", ArtInChipD33xState, rgb_output, false),
    DEFINE_PROP_STRING("cpu-type", ArtInChipD33xState, cpu_type),
    DEFINE_PROP_UINT64("resetvec", ArtInChipD33xState, resetvec, 0),
    DEFINE_PROP_BOOL("experimental-rt", ArtInChipD33xState, experimental_rt,
                     false),
};

static void artinchip_d33x_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = artinchip_d33x_realize;
    dc->user_creatable = false;
    device_class_set_props(dc, artinchip_d33x_properties);
}

static const TypeInfo artinchip_d33x_info = {
    .name = TYPE_ARTINCHIP_D33X,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ArtInChipD33xState),
    .class_init = artinchip_d33x_class_init,
};

static void artinchip_d33x_register_types(void)
{
    type_register_static(&artinchip_d33x_info);
}

type_init(artinchip_d33x_register_types)
