#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qapi/error.h"
#include "hw/audio/artinchip_codec.h"
#include "hw/char/artinchip_uart.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-properties-system.h"
#include "hw/display/artinchip_de.h"
#include "hw/display/artinchip_ge.h"
#include "hw/display/artinchip_rgb.h"
#include "hw/display/artinchip_ve.h"
#include "hw/dma/artinchip_dma.h"
#include "hw/gpio/artinchip_gpio.h"
#include "hw/i2c/artinchip_i2c.h"
#include "hw/input/artinchip_rtp.h"
#include "hw/intc/riscv_aclint.h"
#include "hw/intc/riscv_clic.h"
#include "hw/misc/artinchip_adcim.h"
#include "hw/misc/artinchip_axicfg.h"
#include "hw/misc/artinchip_cir.h"
#include "hw/misc/artinchip_cmu.h"
#include "hw/misc/artinchip_dce.h"
#include "hw/misc/artinchip_gpai.h"
#include "hw/misc/artinchip_mtop.h"
#include "hw/misc/artinchip_syscfg.h"
#include "hw/misc/artinchip_tsen.h"
#include "hw/misc/artinchip_wri.h"
#include "hw/net/artinchip_can.h"
#include "hw/nvram/artinchip_sid.h"
#include "hw/riscv/artinchip_d12x.h"
#include "hw/sd/artinchip_sdmc.h"
#include "hw/ssi/artinchip_qspi.h"
#include "hw/ssi/artinchip_spienc.h"
#include "hw/ssi/artinchip_xspi.h"
#include "hw/timer/artinchip_gtc.h"
#include "hw/timer/artinchip_pwm.h"
#include "hw/watchdog/artinchip_wdt.h"
#include "system/address-spaces.h"
#include "system/system.h"

#define D12X_BROM_BASE 0x30000000
#define D12X_SRAM_BASE 0x30040000
#define D12X_SRAM_VE_BASE 0x30048000
#define D12X_CORET_BASE 0x20004000
#define D12X_CLIC_BASE 0x20800000
#define D12X_CMU_BASE 0x18020000
#define D12X_XSPI_BASE 0x10300000
#define D12X_XSPI_DMA 24
#define D12X_FLASH_XIP_BASE 0x60000000
#define D12X_UART0_BASE 0x18710000
#define D12X_UART0_IRQ 76
#define D12X_UART0_DMA 16
#define D12X_QSPI0_BASE 0x10400000
#define D12X_QSPI0_IRQ 44
#define D12X_QSPI0_DMA 10
#define D12X_CODEC_BASE 0x18610000
#define D12X_CODEC_IRQ 54
#define D12X_CODEC_DMA 14
#define D12X_MTOP_DMA_PORT (2 * ARTINCHIP_MTOP_PORTS_PER_GROUP + 1)

typedef struct D12xPeripheral {
    const char *name;
    const char *type;
    hwaddr address;
    unsigned irq;
    const char *clock_input;
} D12xPeripheral;

static const D12xPeripheral peripherals[] = {
    { "dma", TYPE_ARTINCHIP_DMA, 0x10000000, 32, "clock" },
    { "dce", TYPE_ARTINCHIP_DCE, 0x10010000, 31, "clock" },
    { "syscfg", TYPE_ARTINCHIP_SYSCFG, 0x18000000, 0, "clock" },
    { "spienc", TYPE_ARTINCHIP_SPIENC, 0x18100000, 41, "clock" },
    { "adcim", TYPE_ARTINCHIP_ADCIM, 0x19250000, 0, "adc-clock" },
    { "gpai", TYPE_ARTINCHIP_GPAI, 0x19251000, 92, "clock" },
    { "tsen", TYPE_ARTINCHIP_TSEN, 0x19253000, 94, "clock" },
    { "cir", TYPE_ARTINCHIP_CIR, 0x19260000, 95, "clock" },
    { "pwm", TYPE_ARTINCHIP_PWM, 0x19240000, 90, "clock" },
    { "rgb", TYPE_ARTINCHIP_RGB, 0x18800000, 0, "clock" },
    { "de", TYPE_ARTINCHIP_DE, 0x18a00000, 59, "bus-clock" },
    { "ge", TYPE_ARTINCHIP_GE, 0x18b00000, 60, "clock" },
    { "ve", TYPE_ARTINCHIP_VE, 0x18c00000, 61, "clock" },
    { "axicfg", TYPE_ARTINCHIP_AXICFG, 0x184fe000 },
    { "mtop", TYPE_ARTINCHIP_MTOP, 0x184ff000, 51, "clock" },
    { "gtc", TYPE_ARTINCHIP_GTC, 0x19050000, 0, "clock" },
    { "sid", TYPE_ARTINCHIP_SID, 0x19010000 },
    { "wri", TYPE_ARTINCHIP_WRI, 0x1900f000 },
    { "wdt", TYPE_ARTINCHIP_WDT, 0x19000000, 64, "clock" },
    { "gpio", TYPE_ARTINCHIP_GPIO, 0x18700000 },
    { "codec", TYPE_ARTINCHIP_CODEC, D12X_CODEC_BASE, D12X_CODEC_IRQ },
};

static const ArtInChipGPIOInputMux pwm_pins[][3] = {
    { { 2, 4, 3 }, { 3, 6, 4 }, { 4, 13, 3 } },
    { { 2, 5, 3 }, { 3, 7, 4 }, { 3, 25, 6 } },
    { { 2, 6, 3 }, { 3, 8, 4 }, { 3, 26, 6 } },
    { { 2, 7, 3 }, { 3, 27, 6 }, { 4, 12, 3 } },
};

static const ArtInChipGPIOInputMux cir_rx_pins[] = {
    { 0, 1, 3 }, { 0, 10, 3 }, { 2, 6, 8 },
};

static const ArtInChipGPIOInputMux cir_tx_pins[] = {
    { 0, 0, 3 }, { 0, 11, 3 }, { 2, 7, 8 },
};

static DeviceState *soc_device(ArtInChipD12xState *soc, const char *name,
                               const char *type)
{
    DeviceState *device = qdev_new(type);

    object_property_add_child(OBJECT(soc), name, OBJECT(device));
    return device;
}

static DeviceState *soc_child(ArtInChipD12xState *soc, const char *name)
{
    return DEVICE(object_resolve_path_component(OBJECT(soc), name));
}

static void soc_clock(DeviceState *cmu, const char *output,
                      DeviceState *device, const char *input)
{
    qdev_connect_clock_in(device, input, qdev_get_clock_out(cmu, output));
}

static void soc_reset(DeviceState *cmu, const char *output, unsigned index,
                      DeviceState *device)
{
    qdev_connect_gpio_out_named(cmu, output, index,
                               qdev_get_gpio_in_named(device, "reset", 0));
}

static bool soc_map(DeviceState *device, hwaddr address, DeviceState *clic,
                    unsigned irq, Error **errp)
{
    SysBusDevice *sysbus = SYS_BUS_DEVICE(device);

    if (!sysbus_realize_and_unref(sysbus, errp)) {
        return false;
    }
    sysbus_mmio_map(sysbus, 0, address);
    if (irq) {
        sysbus_connect_irq(sysbus, 0, qdev_get_gpio_in(clic, irq));
    }
    return true;
}

static void d12x_init(Object *obj)
{
    ArtInChipD12xState *soc = ARTINCHIP_D12X_SOC(obj);
    DeviceState *cpus;

    object_initialize_child(obj, "cpus", &soc->cpus, TYPE_RISCV_HART_ARRAY);
    cpus = DEVICE(&soc->cpus);
    qdev_prop_set_uint32(cpus, "num-harts", 1);
    qdev_prop_set_string(cpus, "cpu-type", TYPE_RISCV_CPU_THEAD_E907F);
    qdev_prop_set_uint64(cpus, "resetvec", D12X_BROM_BASE);
}

static void d12x_realize(DeviceState *dev, Error **errp)
{
    ArtInChipD12xState *soc = ARTINCHIP_D12X_SOC(dev);
    MemoryRegion *sysmem = get_system_memory();
    DeviceState *clic = soc_device(soc, "clic", TYPE_RISCV_CLIC);
    DeviceState *cmu, *coret, *dma, *de, *xspi, *codec, *mtop, *pwm, *cir;

    qdev_prop_set_uint16(clic, "num-sources", 96);
    if (!soc_map(clic, D12X_CLIC_BASE, NULL, 0, errp)) {
        return;
    }
    object_property_set_link(OBJECT(&soc->cpus), "clic", OBJECT(clic),
                             &error_abort);
    if (!sysbus_realize(SYS_BUS_DEVICE(&soc->cpus), errp)) {
        return;
    }
    sysbus_connect_irq(SYS_BUS_DEVICE(clic), 0,
        qdev_get_gpio_in_named(DEVICE(&soc->cpus.harts[0]), "clic", 0));

    if (!memory_region_init_rom(&soc->brom, OBJECT(soc), "artinchip-d12x.brom",
                                32 * KiB, errp) ||
        !memory_region_init_ram(&soc->sram, OBJECT(soc), "artinchip-d12x.sram",
                                32 * KiB, errp) ||
        !memory_region_init_ram(&soc->sram_ve, OBJECT(soc),
                                "artinchip-d12x.sram-ve", 16 * KiB, errp)) {
        return;
    }
    memory_region_add_subregion(sysmem, D12X_BROM_BASE, &soc->brom);
    memory_region_add_subregion(sysmem, D12X_SRAM_BASE, &soc->sram);
    memory_region_add_subregion(sysmem, D12X_SRAM_VE_BASE, &soc->sram_ve);
    coret = riscv_aclint_mtimer_create(sysmem, D12X_CORET_BASE, 32 * KiB,
                                      0, 1, 0, 0x7ff8, 4000000, true);
    qdev_connect_gpio_out(coret, 0, qdev_get_gpio_in(clic, IRQ_M_TIMER));

    cmu = soc_device(soc, "cmu", TYPE_ARTINCHIP_CMU);
    qdev_prop_set_bit(cmu, "d12x", true);
    if (!soc_map(cmu, D12X_CMU_BASE, NULL, 0, errp)) {
        return;
    }

    for (unsigned index = 0; index < ARRAY_SIZE(peripherals); index++) {
        const D12xPeripheral *desc = &peripherals[index];
        DeviceState *device = soc_device(soc, desc->name, desc->type);

        if (desc->clock_input) {
            g_autofree char *clock = g_strdup_printf("%s-clock", desc->name);
            g_autofree char *reset = g_strdup_printf("%s-reset", desc->name);

            soc_clock(cmu, !strcmp(desc->name, "de") ? "de-bus-clock" : clock,
                      device, desc->clock_input);
            soc_reset(cmu, reset, 0, device);
        }

        if (!strcmp(desc->name, "de")) {
            soc_clock(cmu, "de-pixel-clock", device, "pixel-clock");
            qdev_prop_set_bit(device, "color-correction", true);
        } else if (!strcmp(desc->name, "wdt")) {
            soc_clock(cmu, "wdt-bus-clock", device, "bus-clock");
        } else if (!strcmp(desc->name, "adcim")) {
            soc_clock(cmu, "adcim-bus-clock", device, "bus-clock");
        } else if (!strcmp(desc->name, "gpio")) {
            soc_clock(cmu, "gpio-clock", device, "debounce-clock");
            soc_reset(cmu, "gpio-reset", 0, device);
        } else if (!strcmp(desc->name, "sid")) {
            qdev_prop_set_uint32(device, "mark-word", 0x08);
            soc_clock(cmu, "sid-bus-clock", device, "bus-clock");
            soc_clock(cmu, "sid-module-clock", device, "module-clock");
        } else if (!strcmp(desc->name, "spienc")) {
            soc_clock(cmu, "spienc-bus-clock", device, "bus-clock");
            if (soc->spienc_key_secret) {
                qdev_prop_set_string(device, "key-secret",
                                     soc->spienc_key_secret);
            }
        } else if (!strcmp(desc->name, "wri")) {
            qdev_prop_set_uint32(device, "version", 0x102);
        } else if (!strcmp(desc->name, "ge")) {
            qdev_prop_set_bit(device, "rgb-bilinear", true);
        } else if (!strcmp(desc->name, "ve")) {
            qdev_prop_set_bit(device, "v30", true);
            qdev_prop_set_uint32(device, "version", 0x400);
        } else if (!strcmp(desc->name, "codec")) {
            qdev_prop_set_bit(device, "tx-fifo-irq", true);
            soc_clock(cmu, "codec-bus-clock", device, "bus-clock");
            soc_clock(cmu, "codec-module-clock", device, "module-clock");
            soc_reset(cmu, "codec-reset", 0, device);
        } else if (!strcmp(desc->name, "dma")) {
            qdev_prop_set_bit(device, "v12", true);
        } else if (!strcmp(desc->name, "syscfg")) {
            qdev_prop_set_bit(device, "v12", true);
        } else if (!strcmp(desc->name, "tsen")) {
            qdev_prop_set_bit(device, "v20", true);
        } else if (!strcmp(desc->name, "axicfg")) {
            qdev_prop_set_bit(device, "v11", true);
        }
        if (!soc_map(device, desc->address, clic, desc->irq, errp)) {
            return;
        }
    }

    dma = soc_child(soc, "dma");
    de = soc_child(soc, "de");
    codec = soc_child(soc, "codec");
    mtop = soc_child(soc, "mtop");
    qdev_connect_gpio_out_named(cmu, "mtop-enable", 0,
                                qdev_get_gpio_in_named(mtop, "axi-enable", 0));
    artinchip_dma_set_accounting(dma, artinchip_mtop_account, mtop,
                                 D12X_MTOP_DMA_PORT);
    artinchip_dma_set_port(dma, D12X_CODEC_DMA,
                          D12X_CODEC_BASE + ARTINCHIP_CODEC_DMIC_DATA,
                          D12X_CODEC_BASE + ARTINCHIP_CODEC_TX_DATA);
    qdev_connect_gpio_out_named(codec, "dma-request", ARTINCHIP_CODEC_TX_DRQ,
        qdev_get_gpio_in_named(dma, "tx-request", D12X_CODEC_DMA));
    qdev_connect_gpio_out_named(codec, "dma-request", ARTINCHIP_CODEC_DMIC_DRQ,
        qdev_get_gpio_in_named(dma, "rx-request", D12X_CODEC_DMA));
    if (!artinchip_rtp_create(OBJECT(soc), cmu, "rtp-clock", clic, 93,
                             0x19252000, 0x100, errp)) {
        return;
    }
    soc->rgb = soc_child(soc, "rgb");
    soc->gpio = soc_child(soc, "gpio");
    pwm = soc_child(soc, "pwm");
    for (unsigned index = 0; index < ARRAY_SIZE(pwm_pins); index++) {
        qdev_connect_gpio_out_named(pwm, "pwm", index,
            artinchip_gpio_mux_output(soc->gpio, pwm_pins[index],
                                     ARRAY_SIZE(pwm_pins[index]), NULL));
    }
    cir = soc_child(soc, "cir");
    artinchip_gpio_connect_mux_input(soc->gpio,
        qdev_get_gpio_in_named(cir, "rx", 0), cir_rx_pins,
        ARRAY_SIZE(cir_rx_pins));
    qdev_connect_gpio_out_named(cir, "tx", 0,
        artinchip_gpio_mux_output(soc->gpio, cir_tx_pins,
                                 ARRAY_SIZE(cir_tx_pins), NULL));
    qdev_connect_gpio_out_named(soc->rgb, "video", 0,
                                qdev_get_gpio_in_named(de, "output-enable", 0));
    qdev_connect_gpio_out_named(soc_child(soc, "wdt"), "timeout", 0,
        qdev_get_gpio_in_named(soc_child(soc, "wri"), "watchdog", 0));
    qdev_connect_gpio_out_named(soc_child(soc, "tsen"), "overtemp-reset", 0,
        qdev_get_gpio_in_named(soc_child(soc, "wri"), "overtemp", 0));
    for (unsigned bank = 0; bank < 5; bank++) {
        sysbus_connect_irq(SYS_BUS_DEVICE(soc->gpio), bank,
                           qdev_get_gpio_in(clic, 68 + bank));
    }

    xspi = soc_device(soc, "xspi", TYPE_ARTINCHIP_XSPI);
    object_property_set_link(OBJECT(xspi), "psram", OBJECT(soc->psram),
                             &error_abort);
    qdev_prop_set_uint32(xspi, "device-id", 0xc98dc98d);
    qdev_prop_set_bit(xspi, "psram-always-mapped", soc->psram_always_mapped);
    qdev_prop_set_uint64(xspi, "interleaved-psram-base",
                         ARTINCHIP_D12X_PSRAM_BASE);
    soc_clock(cmu, "xspi-clock", xspi, "clock");
    soc_clock(cmu, "xspi-bus-clock", xspi, "bus-clock");
    soc_reset(cmu, "xspi-reset", 0, xspi);
    if (!soc_map(xspi, D12X_XSPI_BASE, clic, 49, errp)) {
        return;
    }
    artinchip_dma_connect_fifo(dma, D12X_XSPI_DMA, xspi,
                               D12X_XSPI_BASE + ARTINCHIP_XSPI_RX,
                               D12X_XSPI_BASE + ARTINCHIP_XSPI_TX);

    for (unsigned index = 0; index < 2; index++) {
        g_autofree char *qspi_name = g_strdup_printf("qspi%u", index);
        g_autofree char *sdmc_name = g_strdup_printf("sdmc%u", index);
        g_autofree char *i2c_name = g_strdup_printf("i2c%u", index);
        g_autofree char *can_name = g_strdup_printf("can%u", index);
        g_autofree char *qspi_clock = g_strdup_printf("%s-clock", qspi_name);
        g_autofree char *sdmc_clock = g_strdup_printf("%s-clock", sdmc_name);
        g_autofree char *sdmc_module = g_strdup_printf("%s-module-clock",
                                                      sdmc_name);
        g_autofree char *can_clock = g_strdup_printf("%s-clock", can_name);
        g_autofree char *i2c_clock = g_strdup_printf("%s-clock", i2c_name);
        DeviceState *qspi = soc_device(soc, qspi_name, TYPE_ARTINCHIP_QSPI);
        DeviceState *sdmc = soc_device(soc, sdmc_name, TYPE_ARTINCHIP_SDMC);
        DeviceState *i2c = soc_device(soc, i2c_name, TYPE_ARTINCHIP_I2C);
        DeviceState *can = soc_device(soc, can_name, TYPE_ARTINCHIP_CAN);
        hwaddr qspi_base = D12X_QSPI0_BASE + index * 0x10000;

        qdev_prop_set_string(qspi, "bus-name", qspi_name);
        qdev_prop_set_bit(qspi, "bit-mode", true);
        qdev_prop_set_uint8(qspi, "spienc-bus", index);
        object_property_set_link(OBJECT(qspi), "spienc",
                                 OBJECT(soc_child(soc, "spienc")),
                                 &error_abort);
        if (index == 0) {
            qdev_prop_set_uint64(qspi, "xip-size", 512 * MiB);
        } else {
            qdev_prop_set_bit(qspi, "internal-dma", true);
        }
        soc_clock(cmu, qspi_clock, qspi, "clock");
        soc_reset(cmu, "qspi-reset", index, qspi);
        qdev_connect_gpio_out_named(cmu, "qspi-bus-enable", index,
            qdev_get_gpio_in_named(qspi, "bus-enable", 0));
        if (!soc_map(qspi, qspi_base, clic, D12X_QSPI0_IRQ + index, errp)) {
            return;
        }
        if (index == 0) {
            sysbus_mmio_map(SYS_BUS_DEVICE(qspi), 1, D12X_FLASH_XIP_BASE);
        }
        artinchip_dma_connect_fifo(dma, D12X_QSPI0_DMA + index, qspi,
                                   qspi_base + ARTINCHIP_QSPI_RXD,
                                   qspi_base + ARTINCHIP_QSPI_TXD);

        qdev_prop_set_string(sdmc, "bus-name", sdmc_name);
        soc_clock(cmu, sdmc_clock, sdmc, "clock");
        soc_clock(cmu, sdmc_module, sdmc, "module-clock");
        soc_reset(cmu, "sdmc-reset", index, sdmc);
        if (!soc_map(sdmc, 0x10440000 + index * 0x10000,
                     clic, 46 + index, errp)) {
            return;
        }

        qdev_prop_set_string(i2c, "bus-name", i2c_name);
        soc_clock(cmu, i2c_clock, i2c, "clock");
        soc_reset(cmu, "i2c-reset", index, i2c);
        if (!soc_map(i2c, 0x19220000 + index * 0x1000,
                     clic, 84 + index, errp)) {
            return;
        }
        if (index == 0) {
            soc->i2c0 = I2C_BUS(qdev_get_child_bus(i2c, i2c_name));
        }

        soc_clock(cmu, can_clock, can, "clock");
        soc_reset(cmu, "can-reset", index, can);
        if (soc->canbus[index]) {
            object_property_set_link(OBJECT(can), "canbus", soc->canbus[index],
                                     &error_abort);
        }
        if (!soc_map(can, 0x19230000 + index * 0x1000,
                     clic, 88 + index, errp)) {
            return;
        }
    }

    for (unsigned index = 0; index < 4; index++) {
        g_autofree char *name = g_strdup_printf("uart%u", index);
        g_autofree char *clock = g_strdup_printf("%s-clock", name);
        DeviceState *uart = soc_device(soc, name, TYPE_ARTINCHIP_UART);
        hwaddr address = D12X_UART0_BASE + index * 0x1000;

        qdev_prop_set_chr(uart, "chardev", serial_hd(index));
        qdev_prop_set_uint32(uart, "baudbase", 48000000 / 16);
        qdev_prop_set_bit(uart, "rs485-registers", true);
        soc_clock(cmu, clock, uart, "clock");
        if (!soc_map(uart, address, clic, D12X_UART0_IRQ + index, errp)) {
            return;
        }
        soc_reset(cmu, "uart-reset", index, uart);
        artinchip_dma_connect_fifo(dma, D12X_UART0_DMA + index, uart,
                                   address, address);
    }
}

static void d12x_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = d12x_realize;
    dc->user_creatable = false;
}

static const TypeInfo d12x_types[] = {
    {
        .name = TYPE_ARTINCHIP_D12X_SOC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipD12xState),
        .instance_init = d12x_init,
        .class_init = d12x_class_init,
    },
};

DEFINE_TYPES(d12x_types)
