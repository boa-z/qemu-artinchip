/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "qemu/error-report.h"
#include "qemu/units.h"
#include "qapi/error.h"
#include "hw/core/boards.h"
#include "hw/core/irq.h"
#include "hw/core/loader.h"
#include "hw/core/qdev-properties.h"
#include "hw/i2c/i2c.h"
#include "hw/input/gt911.h"
#include "hw/riscv/artinchip_d33x.h"
#include "hw/riscv/boot.h"
#include "system/address-spaces.h"
#include "system/device_tree.h"
#include "system/qtest.h"
#include "target/riscv/cpu-qom.h"

#define DEMO132_DDR_SIZE (D33X_DEMO132_DDR_MIB * MiB)
#define DEMO_DDR_SIZE (256 * MiB)
#define DEMO132_BACKLIGHT_GPIO (2 * 32 + 7)
#define DEMO_BACKLIGHT_GPIO 2
#define DEMO_TOUCH_RESET_GPIO 16
#define DEMO_TOUCH_IRQ_GPIO 17

#define TYPE_ARTINCHIP_D33X_DEMO132 \
    MACHINE_TYPE_NAME("artinchip-d33x-demo132-nand")
#define TYPE_ARTINCHIP_D33X_DEMO MACHINE_TYPE_NAME("artinchip-d33x-demo")
OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipD33xBoardState, ARTINCHIP_D33X_DEMO132)

struct ArtInChipD33xBoardState {
    MachineState parent_obj;
    CanBusState *canbus[D33X_MCAN_COUNT];
    bool demo;
};

static void d33x_direct_boot(MachineState *machine, RISCVHartArrayState *harts)
{
    RISCVBootInfo info;
    hwaddr firmware_entry = D33X_DRAM_BASE;
    hwaddr firmware_end, kernel_addr, fdt_addr;
    const char *firmware_name = riscv_default_firmware_name(harts);
    int fdt_size;

    machine->fdt = load_device_tree(machine->dtb, &fdt_size);
    if (!machine->fdt) {
        error_report("could not load D33x device tree '%s'", machine->dtb);
        exit(EXIT_FAILURE);
    }
    riscv_boot_info_init(&info, harts);
    firmware_end = riscv_find_and_load_firmware(machine, &info,
                                               firmware_name,
                                               &firmware_entry, NULL);
    kernel_addr = riscv_calc_kernel_start_addr(&info, firmware_end);
    riscv_load_kernel(machine, &info, kernel_addr, true, NULL);
    if (machine->firmware && g_str_equal(machine->firmware, "none")) {
        firmware_entry = info.image_low_addr;
    }
    fdt_addr = riscv_compute_fdt_addr(D33X_DRAM_BASE, machine->ram_size,
                                     machine, &info);
    riscv_load_fdt(fdt_addr, machine->fdt);
    riscv_setup_rom_reset_vec(machine, harts, firmware_entry,
                              D33X_BROM_BASE, D33X_BROM_SIZE,
                              info.image_low_addr, fdt_addr);
}

static void d33x_demo_connect_display(DeviceState *soc, DeviceState *gpio)
{
    DeviceState *rgb = DEVICE(object_resolve_path_component(OBJECT(soc),
                                                              "rgb0"));
    DeviceState *rt_gpio = DEVICE(object_resolve_path_component(OBJECT(soc),
                                                                 "rt-gpio"));
    DeviceState *i2c = DEVICE(object_resolve_path_component(OBJECT(soc),
                                                              "i2c1"));
    I2CSlave *touch = i2c_slave_new(TYPE_GT911, 0x5d);
    DeviceState *touch_dev = DEVICE(touch);

    qdev_connect_gpio_out_named(rt_gpio, "pin-out", DEMO_BACKLIGHT_GPIO,
                               qdev_get_gpio_in_named(rgb, "backlight", 0));
    object_property_add_child(OBJECT(soc), "touchscreen", OBJECT(touch));
    qdev_prop_set_uint16(touch_dev, "width", 1024);
    qdev_prop_set_uint16(touch_dev, "height", 600);
    qdev_prop_set_uint8(touch_dev, "default-irq-mode", 1);
    qdev_connect_gpio_out_named(gpio, "pin-drive", DEMO_TOUCH_RESET_GPIO,
                               qdev_get_gpio_in_named(touch_dev, "reset-drive", 0));
    qdev_connect_gpio_out_named(gpio, "pin-drive", DEMO_TOUCH_IRQ_GPIO,
                                qdev_get_gpio_in_named(touch_dev, "int-drive", 0));
    qdev_connect_gpio_out_named(touch_dev, "irq", 0,
                               qdev_get_gpio_in_named(gpio, "pin-in",
                                                      DEMO_TOUCH_IRQ_GPIO));
    i2c_slave_realize_and_unref(touch, I2C_BUS(qdev_get_child_bus(i2c, "i2c1")),
                               &error_fatal);
}

static void d33x_load_rom(MachineState *machine)
{
    uint8_t config[D33X_ROM_BOARD_SIZE];
    ssize_t size = load_image_targphys(machine->firmware, D33X_BROM_BASE,
                                      D33X_BROM_SIZE, &error_fatal);

    if (size <= 0) {
        error_report("could not load D33x ROM '%s'", machine->firmware);
        exit(EXIT_FAILURE);
    }
    if (size <= D33X_ROM_BOARD_ADDR - D33X_BROM_BASE) {
        stl_le_p(config, D33X_ROM_BOARD_MAGIC);
        stl_le_p(config + 4, machine->ram_size / MiB);
        rom_add_blob_fixed("d33x.rom-board-config", config, sizeof(config),
                           D33X_ROM_BOARD_ADDR);
    }
}

static void artinchip_d33x_board_init(MachineState *machine)
{
    MemoryRegion *sysmem = get_system_memory();
    MemoryRegion *rom = g_new0(MemoryRegion, 1);
    DeviceState *soc = qdev_new(TYPE_ARTINCHIP_D33X);
    const char *firmware = machine->firmware;
    DeviceState *gpio;
    ArtInChipD33xBoardState *board = ARTINCHIP_D33X_DEMO132(machine);

    if (board->demo) {
        if (machine->ram_size < 64 * MiB ||
            machine->ram_size > D33X_DDR_MAX_MIB * MiB ||
            machine->ram_size % MiB) {
            error_report("D33x Demo DDR size must be a whole number of MiB "
                         "between 64 and %d", D33X_DDR_MAX_MIB);
            exit(EXIT_FAILURE);
        }
    } else if (machine->ram_size != DEMO132_DDR_SIZE) {
        error_report("Demo132 requires 128 MiB of DDR");
        exit(EXIT_FAILURE);
    }
    if (!!machine->dtb != !!machine->kernel_filename ||
        (!machine->kernel_filename && (machine->initrd_filename ||
                                       machine->kernel_cmdline[0]))) {
        error_report("D33x direct boot requires both -dtb and -kernel");
        exit(EXIT_FAILURE);
    }

    object_property_add_child(OBJECT(machine), "soc", OBJECT(soc));
    qdev_prop_set_string(soc, "cpu-type", machine->cpu_type);
    qdev_prop_set_uint64(soc, "resetvec", D33X_BROM_BASE);
    qdev_prop_set_bit(soc, "experimental-rt", machine->smp.cpus > D33X_HARTS);
    qdev_prop_set_bit(soc, "rgb-output", board->demo);
    memcpy(ARTINCHIP_D33X(soc)->canbus, board->canbus,
           sizeof(ARTINCHIP_D33X(soc)->canbus));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(soc), &error_fatal);
    gpio = DEVICE(object_resolve_path_component(OBJECT(soc), "gpio"));
    if (board->demo) {
        d33x_demo_connect_display(soc, gpio);
    } else {
        DeviceState *dsi = DEVICE(object_resolve_path_component(OBJECT(soc),
                                                                "dsi0"));

        qdev_connect_gpio_out_named(gpio, "pin-out", DEMO132_BACKLIGHT_GPIO,
                                   qdev_get_gpio_in_named(dsi, "backlight", 0));
    }
    qemu_set_irq(ARTINCHIP_D33X(soc)->boot_strap, 1);
    memory_region_init_rom(rom, NULL, board->demo ? "demo.brom" : "demo132.brom",
                           D33X_BROM_SIZE,
                           &error_fatal);
    memory_region_add_subregion(sysmem, D33X_BROM_BASE, rom);
    memory_region_add_subregion(sysmem, D33X_DRAM_BASE, machine->ram);

    if (machine->kernel_filename) {
        d33x_direct_boot(machine, &ARTINCHIP_D33X(soc)->cpus);
    } else if (firmware && !g_str_equal(firmware, "none")) {
        d33x_load_rom(machine);
    } else if (!firmware && !qtest_enabled()) {
        error_report("D33x requires -bios for NAND boot, "
                     "or -kernel and -dtb for direct boot");
        exit(EXIT_FAILURE);
    }
}

static void artinchip_d33x_demo132_instance_init(Object *object)
{
    ArtInChipD33xBoardState *s = ARTINCHIP_D33X_DEMO132(object);

    for (unsigned index = 0; index < ARRAY_SIZE(s->canbus); index++) {
        g_autofree char *name = g_strdup_printf("canbus%u", index);

        object_property_add_link(object, name, TYPE_CAN_BUS,
                                 (Object **)&s->canbus[index],
                                 object_property_allow_set_link, 0);
    }
}

static void artinchip_d33x_demo132_class_init(ObjectClass *klass,
                                            const void *data)
{
    MachineClass *mc = MACHINE_CLASS(klass);

    mc->desc = "ArtInChip D33x Demo132 NAND (experimental)";
    mc->init = artinchip_d33x_board_init;
    mc->default_cpu_type = TYPE_RISCV_CPU_THEAD_C907FD;
    mc->default_cpus = D33X_HARTS;
    mc->min_cpus = D33X_HARTS;
    mc->max_cpus = D33X_HARTS + 1;
    mc->default_ram_size = DEMO132_DDR_SIZE;
    mc->default_ram_id = "demo132.ddr";
    mc->no_floppy = true;
    mc->no_cdrom = true;
    mc->no_parallel = true;
}

static const TypeInfo artinchip_d33x_demo132_type = {
    .name = TYPE_ARTINCHIP_D33X_DEMO132,
    .parent = TYPE_MACHINE,
    .instance_size = sizeof(ArtInChipD33xBoardState),
    .instance_init = artinchip_d33x_demo132_instance_init,
    .class_init = artinchip_d33x_demo132_class_init,
};

static void artinchip_d33x_demo_instance_init(Object *object)
{
    ARTINCHIP_D33X_DEMO132(object)->demo = true;
}

static void artinchip_d33x_demo_class_init(ObjectClass *klass, const void *data)
{
    MachineClass *mc = MACHINE_CLASS(klass);

    mc->desc = "ArtInChip D33x Demo NAND (experimental)";
    mc->default_ram_size = DEMO_DDR_SIZE;
    mc->default_ram_id = "demo.ddr";
}

static const TypeInfo artinchip_d33x_demo_type = {
    .name = TYPE_ARTINCHIP_D33X_DEMO,
    .parent = TYPE_ARTINCHIP_D33X_DEMO132,
    .instance_init = artinchip_d33x_demo_instance_init,
    .class_init = artinchip_d33x_demo_class_init,
};

static void artinchip_d33x_boards_register(void)
{
    type_register_static(&artinchip_d33x_demo132_type);
    type_register_static(&artinchip_d33x_demo_type);
}

type_init(artinchip_d33x_boards_register)
