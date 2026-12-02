/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/datadir.h"
#include "qemu/error-report.h"
#include "qemu/units.h"
#include "qapi/error.h"
#include "hw/core/boards.h"
#include "hw/core/loader.h"
#include "hw/core/qdev-properties.h"
#include "hw/input/gt911.h"
#include "hw/riscv/artinchip_d12p.h"
#include "system/address-spaces.h"
#include "system/system.h"

#define TYPE_ARTINCHIP_D12P_BOARD \
    MACHINE_TYPE_NAME("artinchip-d12p-d126-demo124-nor")
#define D126_PSRAM_SIZE (16 * MiB)
#define D126_BACKLIGHT (5 * 32)
#define D126_TOUCH_RESET 10
#define D126_TOUCH_IRQ 11

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipD12PBoardState, ARTINCHIP_D12P_BOARD)

struct ArtInChipD12PBoardState {
    MachineState parent_obj;
    ArtInChipD12PState soc;
};

static void d12p_board_init(MachineState *machine)
{
    ArtInChipD12PBoardState *board = ARTINCHIP_D12P_BOARD(machine);
    const char *firmware = machine->firmware;
    I2CSlave *touch;

    if (machine->ram_size != D126_PSRAM_SIZE) {
        error_report("D126 Demo124 requires 16 MiB of PSRAM");
        exit(EXIT_FAILURE);
    }
    if (machine->kernel_filename || machine->dtb || machine->initrd_filename ||
        machine->kernel_cmdline[0]) {
        error_report("Use -bios for the D126 Demo124 boot ROM or the generic "
                     "loader for direct boot");
        exit(EXIT_FAILURE);
    }
    object_initialize_child(OBJECT(board), "soc", &board->soc,
                            TYPE_ARTINCHIP_D12P_SOC);
    for (unsigned index = 0; index < D12P_UART_COUNT; index++) {
        board->soc.uart[index] = serial_hd(index);
    }
    board->soc.psram = machine->ram;
    board->soc.psram_id = 0xdd8ddd8d;
    sysbus_realize(SYS_BUS_DEVICE(&board->soc), &error_fatal);
    memory_region_add_subregion(get_system_memory(), D12P_PSRAM_BASE,
                                machine->ram);
    qdev_connect_gpio_out_named(board->soc.gpio, "pin-drive", D126_BACKLIGHT,
                                qdev_get_gpio_in_named(board->soc.dsi,
                                                       "backlight", 0));

    touch = i2c_slave_new(TYPE_GT911, 0x5d);
    object_property_add_child(OBJECT(board), "touchscreen", OBJECT(touch));
    qdev_prop_set_uint16(DEVICE(touch), "width", 1024);
    qdev_prop_set_uint16(DEVICE(touch), "height", 600);
    qdev_prop_set_uint8(DEVICE(touch), "default-irq-mode", 1);
    qdev_connect_gpio_out_named(board->soc.gpio, "pin-drive", D126_TOUCH_RESET,
                                qdev_get_gpio_in_named(DEVICE(touch),
                                                       "reset-drive", 0));
    qdev_connect_gpio_out_named(board->soc.gpio, "pin-drive", D126_TOUCH_IRQ,
                                qdev_get_gpio_in_named(DEVICE(touch),
                                                       "int-drive", 0));
    qdev_connect_gpio_out_named(DEVICE(touch), "irq", 0,
                                qdev_get_gpio_in_named(board->soc.gpio,
                                                       "pin-in", D126_TOUCH_IRQ));
    i2c_slave_realize_and_unref(touch, board->soc.i2c0, &error_fatal);

    if (firmware && g_strcmp0(firmware, "none") != 0) {
        g_autofree char *path = qemu_find_file(QEMU_FILE_TYPE_BIOS, firmware);

        if (!path || load_image_mr(path, &board->soc.brom) <= 0) {
            error_report("Could not load D126 Demo124 boot ROM '%s'", firmware);
            exit(EXIT_FAILURE);
        }
    }
}

static void d12p_board_class_init(ObjectClass *klass, const void *data)
{
    MachineClass *mc = MACHINE_CLASS(klass);
    static const char *const cpus[] = { TYPE_RISCV_CPU_THEAD_E907F, NULL };

    mc->desc = "ArtInChip D126FxR-DEMO-V1-1 NOR (experimental)";
    mc->init = d12p_board_init;
    mc->max_cpus = 1;
    mc->default_cpu_type = TYPE_RISCV_CPU_THEAD_E907F;
    mc->valid_cpu_types = cpus;
    mc->default_ram_size = D126_PSRAM_SIZE;
    mc->default_ram_id = "artinchip-d126.psram";
    mc->no_floppy = true;
    mc->no_cdrom = true;
    mc->no_parallel = true;
}

static const TypeInfo d12p_board_types[] = {{
    .name = TYPE_ARTINCHIP_D12P_BOARD,
    .parent = TYPE_MACHINE,
    .instance_size = sizeof(ArtInChipD12PBoardState),
    .class_init = d12p_board_class_init,
} };

DEFINE_TYPES(d12p_board_types)
