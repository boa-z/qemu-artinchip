/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "qemu/datadir.h"
#include "qemu/error-report.h"
#include "qemu/units.h"
#include "qapi/error.h"
#include "hw/core/boards.h"
#include "hw/core/loader.h"
#include "hw/core/qdev-properties.h"
#include "hw/input/gt911.h"
#include "hw/riscv/artinchip_d13x.h"
#include "system/address-spaces.h"

#define TYPE_ARTINCHIP_D13X_BOARD MACHINE_TYPE_NAME("artinchip-d13x-board")
OBJECT_DECLARE_TYPE(ArtInChipD13xBoardState, ArtInChipD13xBoardClass,
                    ARTINCHIP_D13X_BOARD)

#define D13X_PSRAM_SIZE (8 * MiB)
#define D13X_TOUCH_RESET 10
#define D13X_TOUCH_IRQ 11
#define D13X_NAND_ROM "artinchip-d13x-nand-rom.bin"
#define D13X_NOR_ROM "artinchip-d13x-nor-rom.bin"
#define D13X_ROM_RUN_PBP 0x3003fffc

typedef struct ArtInChipD13xBoardBootConfig {
    const char *machine_desc;
    const char *property;
    const char *property_desc;
    const char *rom;
    bool gmac0_rtl8201f;
} ArtInChipD13xBoardBootConfig;

static const ArtInChipD13xBoardBootConfig demo88_nand_boot = {
    .machine_desc = "ArtInChip D13x Demo88 NAND (experimental)",
    .property = "boot-nand",
    .property_desc = "Boot from SPI NAND on QSPI0 CS0",
    .rom = D13X_NAND_ROM,
};

static const ArtInChipD13xBoardBootConfig d133cbv_nor_boot = {
    .machine_desc = "ArtInChip D133CBV-QFN88-V1-0 NOR (experimental)",
    .property = "boot-nor",
    .property_desc = "Boot from SPI NOR on QSPI0 CS0",
    .rom = D13X_NOR_ROM,
    .gmac0_rtl8201f = true,
};

struct ArtInChipD13xBoardClass {
    MachineClass parent_class;
    const ArtInChipD13xBoardBootConfig *boot;
};

struct ArtInChipD13xBoardState {
    MachineState parent_obj;
    ArtInChipD13xState soc;
    bool boot_flash;
    bool run_pbp;
};

static void artinchip_d13x_board_init(MachineState *machine)
{
    ArtInChipD13xBoardState *board = ARTINCHIP_D13X_BOARD(machine);
    ArtInChipD13xBoardClass *bc = ARTINCHIP_D13X_BOARD_GET_CLASS(board);
    const char *firmware = machine->firmware;
    I2CSlave *touch;

    if (machine->ram_size != D13X_PSRAM_SIZE) {
        error_report("This D13x board requires 8 MiB of PSRAM");
        exit(EXIT_FAILURE);
    }
    if (g_strcmp0(firmware, "none") == 0) {
        firmware = NULL;
    }
    if (board->run_pbp && !board->boot_flash) {
        error_report("run-pbp requires %s=on", bc->boot->property);
        exit(EXIT_FAILURE);
    }
    if (board->boot_flash) {
        if (firmware || machine->kernel_filename || machine->dtb ||
            machine->initrd_filename || machine->kernel_cmdline[0]) {
            error_report("%s cannot be combined with direct boot options",
                         bc->boot->property);
            exit(EXIT_FAILURE);
        }
        firmware = bc->boot->rom;
    }
    if (machine->kernel_filename) {
        error_report("Use -bios for the D13x boot ROM or the generic loader "
                     "for direct boot");
        exit(EXIT_FAILURE);
    }

    object_initialize_child(OBJECT(board), "soc", &board->soc,
                            TYPE_ARTINCHIP_D13X_SOC);
    board->soc.gmac0_rtl8201f = bc->boot->gmac0_rtl8201f;
    board->soc.psram = board->run_pbp ? machine->ram : NULL;
    sysbus_realize(SYS_BUS_DEVICE(&board->soc), &error_fatal);
    touch = i2c_slave_new(TYPE_GT911, 0x5d);
    object_property_add_child(OBJECT(board), "touchscreen", OBJECT(touch));
    qdev_prop_set_uint16(DEVICE(touch), "width", 1024);
    qdev_prop_set_uint16(DEVICE(touch), "height", 600);
    qdev_prop_set_uint8(DEVICE(touch), "default-irq-mode", 1);
    qdev_connect_gpio_out_named(board->soc.gpio, "pin-drive",
                                D13X_TOUCH_RESET,
                                qdev_get_gpio_in_named(DEVICE(touch),
                                                       "reset-drive", 0));
    qdev_connect_gpio_out_named(board->soc.gpio, "pin-drive", D13X_TOUCH_IRQ,
                                qdev_get_gpio_in_named(DEVICE(touch),
                                                       "int-drive", 0));
    qdev_connect_gpio_out_named(DEVICE(touch), "irq", 0,
                                qdev_get_gpio_in_named(board->soc.gpio,
                                                       "pin-in",
                                                       D13X_TOUCH_IRQ));
    i2c_slave_realize_and_unref(touch, board->soc.i2c[2], &error_fatal);
    memory_region_add_subregion(get_system_memory(), D13X_PSRAM_BASE,
                                machine->ram);

    if (firmware) {
        g_autofree char *filename = qemu_find_file(QEMU_FILE_TYPE_BIOS,
                                                   firmware);

        if (!filename || load_image_mr(filename, &board->soc.brom) <= 0) {
            error_report("Could not load D13x boot ROM '%s'", firmware);
            exit(EXIT_FAILURE);
        }
    }
    if (board->run_pbp) {
        const uint32_t run_pbp = cpu_to_le32(1);

        rom_add_blob_fixed("demo88-rom-run-pbp", &run_pbp, sizeof(run_pbp),
                           D13X_ROM_RUN_PBP);
    }
}

static bool artinchip_d13x_board_get_boot_flash(Object *obj, Error **errp)
{
    return ARTINCHIP_D13X_BOARD(obj)->boot_flash;
}

static void artinchip_d13x_board_set_boot_flash(Object *obj, bool enable,
                                          Error **errp)
{
    ARTINCHIP_D13X_BOARD(obj)->boot_flash = enable;
}

static bool artinchip_d13x_board_get_run_pbp(Object *obj, Error **errp)
{
    return ARTINCHIP_D13X_BOARD(obj)->run_pbp;
}

static void artinchip_d13x_board_set_run_pbp(Object *obj, bool enable,
                                           Error **errp)
{
    ARTINCHIP_D13X_BOARD(obj)->run_pbp = enable;
}

static void artinchip_d13x_board_class_init(ObjectClass *klass,
                                          const void *data)
{
    MachineClass *mc = MACHINE_CLASS(klass);
    static const char *const valid_cpu_types[] = {
        TYPE_RISCV_CPU_THEAD_E907FD,
        NULL,
    };

    mc->init = artinchip_d13x_board_init;
    mc->max_cpus = 1;
    mc->default_cpu_type = TYPE_RISCV_CPU_THEAD_E907FD;
    mc->valid_cpu_types = valid_cpu_types;
    mc->default_ram_size = D13X_PSRAM_SIZE;
    mc->default_ram_id = "artinchip-demo88.psram";
    mc->no_floppy = true;
    mc->no_cdrom = true;
    mc->no_parallel = true;
    object_class_property_add_bool(klass, "run-pbp",
                                  artinchip_d13x_board_get_run_pbp,
                                  artinchip_d13x_board_set_run_pbp);
    object_class_property_set_description(klass, "run-pbp",
                                          "Run the original PBP from flash");
}

static void artinchip_d13x_board_flash_class_init(ObjectClass *klass,
                                             const void *data)
{
    MachineClass *mc = MACHINE_CLASS(klass);
    ArtInChipD13xBoardClass *bc = ARTINCHIP_D13X_BOARD_CLASS(klass);
    const ArtInChipD13xBoardBootConfig *boot = data;

    mc->desc = boot->machine_desc;
    bc->boot = boot;
    object_class_property_add_bool(klass, boot->property,
                                   artinchip_d13x_board_get_boot_flash,
                                   artinchip_d13x_board_set_boot_flash);
    object_class_property_set_description(klass, boot->property,
                                          boot->property_desc);
}

static const TypeInfo artinchip_d13x_board_types[] = {
    {
        .name = TYPE_ARTINCHIP_D13X_BOARD,
        .parent = TYPE_MACHINE,
        .abstract = true,
        .class_size = sizeof(ArtInChipD13xBoardClass),
        .instance_size = sizeof(ArtInChipD13xBoardState),
        .class_init = artinchip_d13x_board_class_init,
    },
    {
        .name = MACHINE_TYPE_NAME("artinchip-d13x-demo88-nand"),
        .parent = TYPE_ARTINCHIP_D13X_BOARD,
        .class_init = artinchip_d13x_board_flash_class_init,
        .class_data = &demo88_nand_boot,
    },
    {
        .name = MACHINE_TYPE_NAME("artinchip-d13x-d133cbv-nor"),
        .parent = TYPE_ARTINCHIP_D13X_BOARD,
        .class_init = artinchip_d13x_board_flash_class_init,
        .class_data = &d133cbv_nor_boot,
    },
};

DEFINE_TYPES(artinchip_d13x_board_types)
