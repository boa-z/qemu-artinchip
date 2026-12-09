#include "qemu/osdep.h"
#include "qemu/datadir.h"
#include "qemu/error-report.h"
#include "qemu/units.h"
#include "qapi/error.h"
#include "hw/core/boards.h"
#include "hw/core/loader.h"
#include "hw/core/qdev-properties.h"
#include "hw/input/gt911.h"
#include "hw/riscv/artinchip_d12x.h"
#include "net/can_emu.h"
#include "system/address-spaces.h"

#define TYPE_ARTINCHIP_DEMO68 MACHINE_TYPE_NAME("artinchip-d12x-demo68-nor")
#define DEMO68_PSRAM_SIZE (8 * MiB)
#define DEMO68_PANEL_ENABLE (4 * 32 + 13)
#define DEMO68_TOUCH_RESET 10
#define DEMO68_TOUCH_IRQ 11
#define DEMO68_ROM "artinchip-d12x-nor-rom.bin"
#define DEMO68_ROM_RUN_PBP 0x30007ffc

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipDemo68State, ARTINCHIP_DEMO68)

struct ArtInChipDemo68State {
    MachineState parent_obj;
    ArtInChipD12xState soc;
    bool boot_nor;
    bool run_pbp;
    char *spienc_key_secret;
    Object *canbus[ARTINCHIP_D12X_CAN_COUNT];
};

static void demo68_init(MachineState *machine)
{
    ArtInChipDemo68State *board = ARTINCHIP_DEMO68(machine);
    const char *firmware = machine->firmware;
    I2CSlave *touch;

    if (machine->ram_size != DEMO68_PSRAM_SIZE) {
        error_report("D12x Demo68 requires 8 MiB of PSRAM");
        exit(EXIT_FAILURE);
    }
    if (machine->kernel_filename || machine->dtb || machine->initrd_filename ||
        machine->kernel_cmdline[0]) {
        error_report("Use -bios for the D12x boot ROM or the generic loader "
                     "for direct boot");
        exit(EXIT_FAILURE);
    }
    if (board->run_pbp && !board->boot_nor) {
        error_report("run-pbp=on requires boot-nor=on");
        exit(EXIT_FAILURE);
    }
    if (board->boot_nor) {
        if (firmware) {
            error_report("boot-nor=on cannot be combined with -bios");
            exit(EXIT_FAILURE);
        }
        firmware = DEMO68_ROM;
    }
    object_initialize_child(OBJECT(board), "soc", &board->soc,
                            TYPE_ARTINCHIP_D12X_SOC);
    board->soc.psram = machine->ram;
    board->soc.psram_always_mapped = !board->run_pbp;
    board->soc.spienc_key_secret = board->spienc_key_secret;
    memcpy(board->soc.canbus, board->canbus, sizeof(board->canbus));
    sysbus_realize(SYS_BUS_DEVICE(&board->soc), &error_fatal);
    memory_region_add_subregion(get_system_memory(), ARTINCHIP_D12X_PSRAM_BASE,
                                machine->ram);

    qdev_connect_gpio_out_named(board->soc.gpio, "pin-drive",
        DEMO68_PANEL_ENABLE, qdev_get_gpio_in_named(board->soc.rgb,
                                                   "backlight", 0));
    touch = i2c_slave_new(TYPE_GT911, 0x5d);
    object_property_add_child(OBJECT(board), "touchscreen", OBJECT(touch));
    qdev_prop_set_uint16(DEVICE(touch), "width", 480);
    qdev_prop_set_uint16(DEVICE(touch), "height", 272);
    qdev_prop_set_uint8(DEVICE(touch), "default-irq-mode", 1);
    qdev_connect_gpio_out_named(board->soc.gpio, "pin-drive",
        DEMO68_TOUCH_RESET, qdev_get_gpio_in_named(DEVICE(touch),
                                                 "reset-drive", 0));
    qdev_connect_gpio_out_named(board->soc.gpio, "pin-drive", DEMO68_TOUCH_IRQ,
        qdev_get_gpio_in_named(DEVICE(touch), "int-drive", 0));
    qdev_connect_gpio_out_named(DEVICE(touch), "irq", 0,
        qdev_get_gpio_in_named(board->soc.gpio, "pin-in", DEMO68_TOUCH_IRQ));
    i2c_slave_realize_and_unref(touch, board->soc.i2c0, &error_fatal);

    if (firmware && strcmp(firmware, "none")) {
        g_autofree char *path = qemu_find_file(QEMU_FILE_TYPE_BIOS, firmware);

        if (!path || load_image_mr(path, &board->soc.brom) <= 0) {
            error_report("Could not load D12x boot ROM '%s'", firmware);
            exit(EXIT_FAILURE);
        }
    }
    if (board->run_pbp) {
        const uint32_t run_pbp = cpu_to_le32(1);

        rom_add_blob_fixed("demo68-rom-run-pbp", &run_pbp, sizeof(run_pbp),
                           DEMO68_ROM_RUN_PBP);
    }
}

static bool demo68_get_boot_nor(Object *obj, Error **errp)
{
    return ARTINCHIP_DEMO68(obj)->boot_nor;
}

static void demo68_instance_init(Object *obj)
{
    ArtInChipDemo68State *board = ARTINCHIP_DEMO68(obj);

    for (unsigned index = 0; index < ARRAY_SIZE(board->canbus); index++) {
        g_autofree char *name = g_strdup_printf("canbus%u", index);

        object_property_add_link(obj, name, TYPE_CAN_BUS, &board->canbus[index],
                                 object_property_allow_set_link, 0);
    }
}

static void demo68_set_boot_nor(Object *obj, bool value, Error **errp)
{
    ARTINCHIP_DEMO68(obj)->boot_nor = value;
}

static bool demo68_get_run_pbp(Object *obj, Error **errp)
{
    return ARTINCHIP_DEMO68(obj)->run_pbp;
}

static void demo68_set_run_pbp(Object *obj, bool value, Error **errp)
{
    ARTINCHIP_DEMO68(obj)->run_pbp = value;
}

static char *demo68_get_spienc_key_secret(Object *obj, Error **errp)
{
    return g_strdup(ARTINCHIP_DEMO68(obj)->spienc_key_secret);
}

static void demo68_set_spienc_key_secret(Object *obj, const char *value,
                                        Error **errp)
{
    ArtInChipDemo68State *board = ARTINCHIP_DEMO68(obj);

    g_free(board->spienc_key_secret);
    board->spienc_key_secret = g_strdup(value);
}

static void demo68_finalize(Object *obj)
{
    g_free(ARTINCHIP_DEMO68(obj)->spienc_key_secret);
}

static void demo68_class_init(ObjectClass *klass, const void *data)
{
    MachineClass *mc = MACHINE_CLASS(klass);
    static const char *const cpus[] = { TYPE_RISCV_CPU_THEAD_E907F, NULL };

    mc->desc = "ArtInChip D12x Demo68 NOR (experimental)";
    mc->init = demo68_init;
    mc->max_cpus = 1;
    mc->default_cpu_type = TYPE_RISCV_CPU_THEAD_E907F;
    mc->valid_cpu_types = cpus;
    mc->default_ram_size = DEMO68_PSRAM_SIZE;
    mc->default_ram_id = "artinchip-demo68.psram";
    mc->no_floppy = true;
    mc->no_cdrom = true;
    mc->no_parallel = true;
    object_class_property_add_bool(klass, "boot-nor", demo68_get_boot_nor,
                                   demo68_set_boot_nor);
    object_class_property_set_description(klass, "boot-nor",
                                          "Boot from SPI NOR on QSPI0 CS0");
    object_class_property_add_bool(klass, "run-pbp", demo68_get_run_pbp,
                                  demo68_set_run_pbp);
    object_class_property_set_description(klass, "run-pbp",
                                          "Run the original NOR PBP");
    object_class_property_add_str(klass, "spienc-key-secret",
                                  demo68_get_spienc_key_secret,
                                  demo68_set_spienc_key_secret);
    object_class_property_set_description(klass, "spienc-key-secret",
        "Secret ID containing the SPI ENC AES-128 key and 8-byte nonce");
}

static const TypeInfo demo68_types[] = {
    {
        .name = TYPE_ARTINCHIP_DEMO68,
        .parent = TYPE_MACHINE,
        .instance_size = sizeof(ArtInChipDemo68State),
        .instance_init = demo68_instance_init,
        .instance_finalize = demo68_finalize,
        .class_init = demo68_class_init,
    },
};

DEFINE_TYPES(demo68_types)
