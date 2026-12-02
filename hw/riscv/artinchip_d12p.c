/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qapi/error.h"
#include "hw/audio/artinchip_codec.h"
#include "hw/audio/artinchip_i2s.h"
#include "hw/char/artinchip_uart.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-properties-system.h"
#include "hw/core/split-irq.h"
#include "hw/display/artinchip_de.h"
#include "hw/display/artinchip_dsi.h"
#include "hw/display/artinchip_dvp.h"
#include "hw/display/artinchip_ge.h"
#include "hw/display/artinchip_ve.h"
#include "hw/dma/artinchip_dma.h"
#include "hw/gpio/artinchip_gpio.h"
#include "hw/i2c/artinchip_i2c.h"
#include "hw/intc/riscv_aclint.h"
#include "hw/intc/riscv_clic.h"
#include "hw/misc/artinchip_adcim.h"
#include "hw/misc/artinchip_cmu_v32.h"
#include "hw/misc/artinchip_gpai.h"
#include "hw/input/artinchip_rtp.h"
#include "hw/misc/artinchip_syscfg.h"
#include "hw/misc/artinchip_tsen.h"
#include "hw/misc/artinchip_wri.h"
#include "hw/net/bosch_mcan.h"
#include "hw/nvram/artinchip_sid.h"
#include "hw/riscv/artinchip_d12p.h"
#include "hw/rtc/artinchip_rtc.h"
#include "hw/sd/artinchip_sdmc.h"
#include "hw/ssi/artinchip_qspi.h"
#include "hw/ssi/artinchip_xspi.h"
#include "hw/timer/artinchip_gtc.h"
#include "hw/timer/artinchip_cap.h"
#include "hw/timer/artinchip_epwm.h"
#include "hw/timer/artinchip_qep.h"
#include "hw/timer/artinchip_xpwm.h"
#include "hw/usb/artinchip_udc.h"
#include "hw/usb/artinchip_usb.h"
#include "hw/watchdog/artinchip_wdt.h"
#include "migration/vmstate.h"
#include "net/can_emu.h"
#include "system/address-spaces.h"
#include "system/qtest.h"

#define D12P_CANFD0_BASE 0x102c0000
#define D12P_CANFD0_IRQ 106
#define TYPE_D12P_CANFD "artinchip-canfd-v10"
#define D12P_BROM_BASE 0x30000000
#define D12P_SRAM_BASE 0x30040000
#define D12P_UART0_BASE 0x18710000
#define D12P_UART_STRIDE 0x1000
#define D12P_UART0_IRQ 78
#define D12P_QSPI0_BASE 0x10400000
#define D12P_QSPI_STRIDE 0x1000
#define D12P_QSPI0_IRQ 42
#define D12P_QSPI_COUNT 6
#define D12P_UART0_DMA 8
#define D12P_QSPI0_DMA 16
#define D12P_I2S0_BASE 0x18600000
#define D12P_I2S0_IRQ 52
#define D12P_I2S0_DMA 34
#define D12P_CODEC_BASE 0x18610000
#define D12P_CODEC_DMA 35
#define D12P_XPWM0_BASE 0x110c0000
#define D12P_XPWM0_IRQ 96
#define D12P_XPWM_COUNT 8
#define D12P_CAP0_BASE 0x11041000
#define D12P_PWMCS_GLOBAL 0x1104f000
#define D12P_CAP0_IRQ 113
#define D12P_CAP_COUNT 2
#define D12P_EPWM_COUNT 3

typedef struct D12PPeripheral {
    const char *name;
    const char *type;
    hwaddr address;
    unsigned irq;
    unsigned irq_count;
    const char *clock;
} D12PPeripheral;

static const D12PPeripheral peripherals[] = {
    { "dma", TYPE_ARTINCHIP_DMA, 0x10000000, 32, 1, "clock" },
    { "udc", TYPE_ARTINCHIP_UDC, 0x10200000, 34, 1, "clock" },
    { "usbh0", TYPE_ARTINCHIP_USB_HOST, 0x10210000, 35, 2, "host-clock" },
    { "canfd0", TYPE_D12P_CANFD, D12P_CANFD0_BASE, D12P_CANFD0_IRQ, 1, "clock" },
    { "xspi", TYPE_ARTINCHIP_XSPI, 0x10300000, 0, 0, "clock" },
    { "sdmc0", TYPE_ARTINCHIP_SDMC, 0x10440000, 38, 1, "clock" },
    { "sdmc1", TYPE_ARTINCHIP_SDMC, 0x10450000, 39, 1, "clock" },
    { "gpio", TYPE_ARTINCHIP_GPIO, 0x10700000, 68, 8 },
    { "syscfg", TYPE_ARTINCHIP_SYSCFG, 0x18000000, 0, 0, "clock" },
    { "adcim", TYPE_ARTINCHIP_ADCIM, 0x18400000, 0, 0, "adc-clock" },
    { "gpai", TYPE_ARTINCHIP_GPAI, 0x18401000, 92, 1, "clock" },
    { "tsen", TYPE_ARTINCHIP_TSEN, 0x18402000, 94, 1, "clock" },
    { "rtp", TYPE_ARTINCHIP_RTP, 0x18403000, 93, 1, "clock" },
    { "i2s0", TYPE_ARTINCHIP_I2S, D12P_I2S0_BASE, D12P_I2S0_IRQ, 1 },
    { "codec", TYPE_ARTINCHIP_CODEC, D12P_CODEC_BASE, 0, 0 },
    { "i2c0", TYPE_ARTINCHIP_I2C, 0x18720000, 126, 1, "clock" },
    { "i2c1", TYPE_ARTINCHIP_I2C, 0x18721000, 127, 1, "clock" },
    { "dsi", TYPE_ARTINCHIP_DSI, 0x18820000, 56, 1, "clock" },
    { "dvp", TYPE_ARTINCHIP_DVP, 0x18830000, 57, 1, "clock" },
    { "de", TYPE_ARTINCHIP_DE, 0x18a00000, 59, 1, "bus-clock" },
    { "ge", TYPE_ARTINCHIP_GE, 0x18b00000, 60, 1, "clock" },
    { "ve", TYPE_ARTINCHIP_VE, 0x18c00000, 61, 1, "clock" },
    { "wdt", TYPE_ARTINCHIP_WDT, 0x19000000, 64, 1 },
    { "wri", TYPE_ARTINCHIP_WRI, 0x1900f000 },
    { "sid", TYPE_ARTINCHIP_SID, 0x19010000 },
    { "rtc", TYPE_ARTINCHIP_RTC, 0x19030000, 50, 1 },
    { "gtc", TYPE_ARTINCHIP_GTC, 0x19050000, 0, 0, "clock" },
};

static DeviceState *soc_device(ArtInChipD12PState *soc, const char *name,
                               const char *type)
{
    DeviceState *device = qdev_new(type);

    object_property_add_child(OBJECT(soc), name, OBJECT(device));
    return device;
}

static void canfd_qtest_peer(ArtInChipD12PState *soc, Object *bus)
{
    DeviceState *peer = soc_device(soc, "canfd-peer", TYPE_BOSCH_MCAN);
    SysBusDevice *sysbus = SYS_BUS_DEVICE(peer);
    MemoryRegion *message_ram = g_new0(MemoryRegion, 1);
    Clock *clock = clock_new(OBJECT(peer), "test-clock");

    memory_region_init_ram(message_ram, OBJECT(peer), "canfd-peer-ram",
                           0x1000, &error_abort);
    memory_region_add_subregion(get_system_memory(), 0x27001000, message_ram);
    object_property_set_link(OBJECT(peer), "message-ram", OBJECT(message_ram),
                             &error_abort);
    object_property_set_link(OBJECT(peer), "canbus", bus, &error_abort);
    clock_set_hz(clock, 24000000);
    qdev_connect_clock_in(peer, "clock", clock);
    sysbus_realize_and_unref(sysbus, &error_abort);
    sysbus_mmio_map(sysbus, 0, 0x27000000);
}

static DeviceState *soc_child(ArtInChipD12PState *soc, const char *name)
{
    return DEVICE(object_resolve_path_component(OBJECT(soc), name));
}

static void soc_connect(DeviceState *source, const char *output,
                        DeviceState *target, const char *input, unsigned index)
{
    qdev_connect_gpio_out_named(source, output, 0,
                                qdev_get_gpio_in_named(target, input, index));
}

static void soc_clock(DeviceState *cmu, const char *output,
                      DeviceState *device, const char *input)
{
    qdev_connect_clock_in(device, input, qdev_get_clock_out(cmu, output));
}

static void soc_dma_port(DeviceState *device, DeviceState *dma, unsigned port,
                         hwaddr read_addr, hwaddr write_addr)
{
    artinchip_dma_set_port(dma, port, read_addr, write_addr);
    soc_connect(device, "rx-request", dma, "rx-request", port);
    soc_connect(device, "tx-request", dma, "tx-request", port);
}

static uint32_t *axicfg_reg(ArtInChipD12PState *soc, hwaddr offset)
{
    unsigned port = offset / 0x20;
    unsigned mode = (offset >> 4) & 1;
    unsigned reg = (offset & 0xf) / 4;

    return port < ARRAY_SIZE(soc->axi_config) && reg < 2 ?
           &soc->axi_config[port][mode * 2 + reg] : NULL;
}

static uint64_t axicfg_read(void *opaque, hwaddr offset, unsigned size)
{
    uint32_t *reg = axicfg_reg(opaque, offset);

    return reg ? *reg : 0;
}

static void axicfg_write(void *opaque, hwaddr offset, uint64_t value,
                         unsigned size)
{
    uint32_t *reg = axicfg_reg(opaque, offset);

    if (reg) {
        *reg = value & (offset & 4 ? 0x0fff0fff : 0x0f01ff03);
    }
}

static const MemoryRegionOps axicfg_ops = {
    .read = axicfg_read,
    .write = axicfg_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void d12p_reset(Object *obj, ResetType type)
{
    ArtInChipD12PState *soc = ARTINCHIP_D12P_SOC(obj);

    memset(soc->axi_config, 0, sizeof(soc->axi_config));
}

static void d12p_init(Object *obj)
{
    ArtInChipD12PState *soc = ARTINCHIP_D12P_SOC(obj);
    DeviceState *cpus;

    object_initialize_child(obj, "cpus", &soc->cpus, TYPE_RISCV_HART_ARRAY);
    cpus = DEVICE(&soc->cpus);
    qdev_prop_set_uint32(cpus, "num-harts", 1);
    qdev_prop_set_string(cpus, "cpu-type", TYPE_RISCV_CPU_THEAD_E907F);
    qdev_prop_set_uint64(cpus, "resetvec", D12P_BROM_BASE);
}

static void d12p_realize(DeviceState *dev, Error **errp)
{
    ArtInChipD12PState *soc = ARTINCHIP_D12P_SOC(dev);
    MemoryRegion *sysmem = get_system_memory();
    DeviceState *clic, *coret, *cmu, *dma, *role;
    DeviceState *cap;
    DeviceState *epwm, *pwmcs_reset, *qep;
    RISCVCPU *cpu;

    clic = soc_device(soc, "clic", TYPE_RISCV_CLIC);
    qdev_prop_set_uint16(clic, "num-sources", 128);
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(clic), errp)) {
        return;
    }
    object_property_set_link(OBJECT(&soc->cpus), "clic", OBJECT(clic),
                             &error_abort);
    if (!sysbus_realize(SYS_BUS_DEVICE(&soc->cpus), errp)) {
        return;
    }
    cpu = &soc->cpus.harts[0];
    memory_region_init_rom(&soc->brom, OBJECT(soc), "artinchip-d12p.brom",
                           32 * KiB, &error_fatal);
    memory_region_add_subregion(sysmem, D12P_BROM_BASE, &soc->brom);
    memory_region_init_ram(&soc->sram, OBJECT(soc), "artinchip-d12p.sram",
                           32 * KiB, &error_fatal);
    memory_region_add_subregion(sysmem, D12P_SRAM_BASE, &soc->sram);
    memory_region_init_io(&soc->axicfg, OBJECT(soc), &axicfg_ops, soc,
                          "artinchip-d12p.axicfg", 4 * KiB);
    memory_region_add_subregion(sysmem, 0x184fe000, &soc->axicfg);

    sysbus_mmio_map(SYS_BUS_DEVICE(clic), 0, 0x20800000);
    sysbus_connect_irq(SYS_BUS_DEVICE(clic), 0,
                       qdev_get_gpio_in_named(DEVICE(cpu), "clic", 0));
    coret = riscv_aclint_mtimer_create(sysmem, 0x20004000, 32 * KiB,
                                      0, 1, 0, 0x7ff8, 4000000, true);
    qdev_connect_gpio_out(coret, 0, qdev_get_gpio_in(clic, IRQ_M_TIMER));

    cmu = soc_device(soc, "cmu", TYPE_ARTINCHIP_CMU_V32);
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(cmu), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(cmu), 0, 0x18020000);

    cap = soc_device(soc, "cap", TYPE_ARTINCHIP_CAP);
    qdev_prop_set_bit(cap, "v1-2", true);
    soc_clock(cmu, "pwmcs", cap, "clock");
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(cap), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(cap), 0, D12P_CAP0_BASE);
    sysbus_mmio_map(SYS_BUS_DEVICE(cap), 1, D12P_PWMCS_GLOBAL);
    for (unsigned index = 0; index < D12P_CAP_COUNT; index++) {
        sysbus_connect_irq(SYS_BUS_DEVICE(cap), index,
                          qdev_get_gpio_in(clic, D12P_CAP0_IRQ + index));
    }

    epwm = soc_device(soc, "epwm", TYPE_ARTINCHIP_EPWM);
    qdev_prop_set_bit(epwm, "v1-2", true);
    soc_clock(cmu, "pwmcs", epwm, "clock");
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(epwm), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(epwm), 0, 0x11040000);
    sysbus_mmio_map_overlap(SYS_BUS_DEVICE(epwm), 1, D12P_PWMCS_GLOBAL, 1);
    for (unsigned index = 0; index < D12P_EPWM_COUNT; index++) {
        sysbus_connect_irq(SYS_BUS_DEVICE(epwm), index,
                          qdev_get_gpio_in(clic, 108 + index));
    }
    for (unsigned index = 0; index < 2 * D12P_EPWM_COUNT; index++) {
        qdev_connect_gpio_out_named(epwm, "pwm", index,
                          qdev_get_gpio_in_named(cap, "epwm-in", index));
    }

    qep = soc_device(soc, "qep", TYPE_ARTINCHIP_QEP);
    qdev_prop_set_uint8(qep, "layout", 12);
    qdev_prop_set_uint32(qep, "version", 0);
    soc_clock(cmu, "pwmcs", qep, "clock");
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(qep), errp)) {
        return;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(qep), 0, 0x11042000);
    sysbus_mmio_map_overlap(SYS_BUS_DEVICE(qep), 1, D12P_PWMCS_GLOBAL, 1);
    for (unsigned index = 0; index < 2; index++) {
        sysbus_connect_irq(SYS_BUS_DEVICE(qep), index,
                          qdev_get_gpio_in(clic, 119 + index));
    }

    pwmcs_reset = soc_device(soc, "pwmcs-reset", TYPE_SPLIT_IRQ);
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

    for (unsigned index = 0; index < ARRAY_SIZE(peripherals); index++) {
        const D12PPeripheral *p = &peripherals[index];
        DeviceState *device = soc_device(soc, p->name, p->type);
        SysBusDevice *busdev = SYS_BUS_DEVICE(device);

        if (p->clock) {
            g_autofree char *reset = g_strdup_printf("%s-reset", p->name);

            soc_clock(cmu, p->name, device, p->clock);
            soc_connect(cmu, reset, device, "reset", 0);
        }
        switch (p->address) {
        case 0x18403000:
            qdev_prop_set_uint32(device, "version", 0x201);
            break;
        case 0x18830000:
            qdev_prop_set_uint8(device, "layout", 22);
            qdev_prop_set_uint32(device, "version", 0);
            break;
        case 0x10000000:
            qdev_prop_set_bit(device, "v30", true);
            break;
        case D12P_CANFD0_BASE: {
            Object *test_bus = qtest_enabled() ?
                object_resolve_path_type("/objects/canfd-test",
                                         TYPE_CAN_BUS, NULL) : NULL;
            Object *bus = test_bus ?: object_resolve_path_type(
                "/objects/canfd0", TYPE_CAN_BUS, NULL);

            if (bus) {
                object_property_set_link(OBJECT(device), "canbus", bus,
                                         &error_abort);
            }
            if (test_bus) {
                canfd_qtest_peer(soc, test_bus);
            }
            break;
        }
        case 0x10300000:
            object_property_set_link(OBJECT(device), "psram",
                                     OBJECT(soc->psram), &error_abort);
            qdev_prop_set_uint32(device, "device-id", soc->psram_id);
            break;
        case 0x10440000:
        case 0x10450000:
        case 0x18720000:
        case 0x18721000:
            qdev_prop_set_string(device, "bus-name", p->name);
            break;
        case 0x10210000:
            soc_connect(cmu, "usbphy0-reset", device, "reset", 1);
            /* fall through */
        case 0x10200000:
            soc_clock(cmu, "usbphy0", device, "phy-clock");
            break;
        case 0x18000000:
            qdev_prop_set_bit(device, "v11", true);
            break;
        case 0x18400000:
            soc_clock(cmu, "adcim-bus", device, "bus-clock");
            break;
        case D12P_I2S0_BASE:
            soc_clock(cmu, "i2s0-bus", device, "bus-clock");
            soc_clock(cmu, "i2s0-module", device, "module-clock");
            soc_connect(cmu, "i2s0-bus-reset", device, "reset", 0);
            break;
        case D12P_CODEC_BASE:
            qdev_prop_set_bit(device, "v11", true);
            soc_clock(cmu, "codec-bus", device, "bus-clock");
            soc_clock(cmu, "codec-module", device, "module-clock");
            soc_connect(cmu, "codec-bus-reset", device, "reset", 0);
            break;
        case 0x18a00000:
            soc_clock(cmu, "pixel", device, "pixel-clock");
            break;
        case 0x18c00000:
            qdev_prop_set_bit(device, "v30", true);
            break;
        case 0x1900f000:
            qdev_prop_set_uint32(device, "version", 0x106);
            break;
        case 0x19010000:
            soc_clock(cmu, "sid-bus", device, "bus-clock");
            soc_clock(cmu, "sid-module", device, "module-clock");
            break;
        case 0x19030000:
            qdev_prop_set_bit(device, "v121", true);
            soc_connect(cmu, "rtc-enable", device, "bus-enable", 0);
            break;
        }
        if (!sysbus_realize_and_unref(busdev, errp)) {
            return;
        }
        sysbus_mmio_map(busdev, 0, p->address);
        for (unsigned irq = 0; irq < p->irq_count; irq++) {
            sysbus_connect_irq(busdev, irq,
                               qdev_get_gpio_in(clic, p->irq + irq));
        }
    }

    soc->gpio = soc_child(soc, "gpio");
    soc->dsi = soc_child(soc, "dsi");
    soc_connect(soc->dsi, "video", soc_child(soc, "de"), "output-enable", 0);
    soc->i2c0 = I2C_BUS(qdev_get_child_bus(soc_child(soc, "i2c0"), "i2c0"));
    dma = soc_child(soc, "dma");
    artinchip_dma_set_port(dma, 49, 0x18403000 + ARTINCHIP_RTP_DATA, 0);
    soc_connect(soc_child(soc, "rtp"), "rx-request", dma, "rx-request", 49);
    soc_dma_port(soc_child(soc, "i2s0"), dma, D12P_I2S0_DMA,
                 D12P_I2S0_BASE + ARTINCHIP_I2S_RX_DATA,
                 D12P_I2S0_BASE + ARTINCHIP_I2S_TX_DATA);
    artinchip_dma_set_port(dma, D12P_CODEC_DMA,
                          D12P_CODEC_BASE + ARTINCHIP_CODEC_DMIC_DATA,
                          D12P_CODEC_BASE + ARTINCHIP_CODEC_TX_DATA);
    soc_connect(soc_child(soc, "codec"), "dma-request", dma, "tx-request",
                D12P_CODEC_DMA);
    qdev_connect_gpio_out_named(soc_child(soc, "codec"), "dma-request",
                                ARTINCHIP_CODEC_DMIC_DRQ,
                                qdev_get_gpio_in_named(dma, "rx-request",
                                                       D12P_CODEC_DMA));
    for (unsigned index = 0; index < D12P_UART_COUNT; index++) {
        g_autofree char *name = g_strdup_printf("uart%u", index);
        g_autofree char *reset = g_strdup_printf("%s-reset", name);
        DeviceState *uart = soc_device(soc, name, TYPE_ARTINCHIP_UART);
        SysBusDevice *busdev = SYS_BUS_DEVICE(uart);
        hwaddr base = D12P_UART0_BASE + index * D12P_UART_STRIDE;

        qdev_prop_set_chr(uart, "chardev", soc->uart[index]);
        qdev_prop_set_uint32(uart, "baudbase", 24000000 / 16);
        soc_clock(cmu, name, uart, "clock");
        if (!sysbus_realize_and_unref(busdev, errp)) {
            return;
        }
        soc_connect(cmu, reset, uart, "reset", 0);
        sysbus_mmio_map(busdev, 0, base);
        sysbus_connect_irq(busdev, 0,
                           qdev_get_gpio_in(clic, D12P_UART0_IRQ + index));
        soc_dma_port(uart, dma, D12P_UART0_DMA + index, base, base);
    }
    for (unsigned index = 0; index < D12P_QSPI_COUNT; index++) {
        g_autofree char *name = g_strdup_printf("qspi%u", index);
        g_autofree char *reset = g_strdup_printf("%s-reset", name);
        g_autofree char *enable = g_strdup_printf("%s-enable", name);
        DeviceState *qspi = soc_device(soc, name, TYPE_ARTINCHIP_QSPI);
        SysBusDevice *busdev = SYS_BUS_DEVICE(qspi);
        hwaddr base = D12P_QSPI0_BASE + index * D12P_QSPI_STRIDE;

        qdev_prop_set_bit(qspi, "v34", true);
        qdev_prop_set_string(qspi, "bus-name", name);
        soc_clock(cmu, name, qspi, "clock");
        soc_connect(cmu, reset, qspi, "reset", 0);
        soc_connect(cmu, enable, qspi, "bus-enable", 0);
        if (!sysbus_realize_and_unref(busdev, errp)) {
            return;
        }
        sysbus_mmio_map(busdev, 0, base);
        sysbus_connect_irq(busdev, 0,
                           qdev_get_gpio_in(clic, D12P_QSPI0_IRQ + index));
        soc_dma_port(qspi, dma, D12P_QSPI0_DMA + index,
                     base + ARTINCHIP_QSPI_RXD, base + ARTINCHIP_QSPI_TXD);
    }
    for (unsigned index = 0; index < D12P_XPWM_COUNT; index++) {
        g_autofree char *name = g_strdup_printf("xpwm%u", index);
        g_autofree char *reset = g_strdup_printf("%s-reset", name);
        DeviceState *xpwm = soc_device(soc, name, TYPE_ARTINCHIP_XPWM);
        SysBusDevice *busdev = SYS_BUS_DEVICE(xpwm);
        hwaddr base = D12P_XPWM0_BASE + index * 0x100;
        unsigned request = 40 + index;

        qdev_prop_set_bit(xpwm, "v11", true);
        soc_clock(cmu, name, xpwm, "clock");
        soc_connect(cmu, reset, xpwm, "reset", 0);
        if (!sysbus_realize_and_unref(busdev, errp)) {
            return;
        }
        sysbus_mmio_map(busdev, 0, base);
        sysbus_connect_irq(busdev, 0,
                           qdev_get_gpio_in(clic, D12P_XPWM0_IRQ + index));
        artinchip_dma_set_port(dma, request, 0, base + ARTINCHIP_XPWM_FIFO);
        soc_connect(xpwm, "tx-request", dma, "tx-request", request);
    }
    soc_connect(soc_child(soc, "wdt"), "timeout", soc_child(soc, "wri"),
                "watchdog", 0);

    role = soc_device(soc, "usb0-role", TYPE_SPLIT_IRQ);
    qdev_prop_set_uint16(role, "num-lines", 2);
    if (!qdev_realize_and_unref(role, NULL, errp)) {
        return;
    }
    qdev_connect_gpio_out_named(soc_child(soc, "syscfg"), "usb-device", 0,
                                qdev_get_gpio_in(role, 0));
    qdev_connect_gpio_out(role, 0, qdev_get_gpio_in_named(soc_child(soc, "udc"),
                                                         "device-mode", 0));
    qdev_connect_gpio_out(role, 1,
                          qdev_get_gpio_in_named(soc_child(soc, "usbh0"),
                                                "device-mode", 0));
}

static const VMStateDescription vmstate_d12p = {
    .name = TYPE_ARTINCHIP_D12P_SOC,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_2DARRAY(axi_config, ArtInChipD12PState, 7, 4),
        VMSTATE_END_OF_LIST()
    },
};

static void d12p_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = d12p_realize;
    dc->user_creatable = false;
    dc->vmsd = &vmstate_d12p;
    RESETTABLE_CLASS(klass)->phases.hold = d12p_reset;
}

static const TypeInfo d12p_types[] = {{
    .name = TYPE_ARTINCHIP_D12P_SOC,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ArtInChipD12PState),
    .instance_init = d12p_init,
    .class_init = d12p_class_init,
} };

DEFINE_TYPES(d12p_types)
