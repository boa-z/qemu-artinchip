/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "qemu/error-report.h"
#include "qemu/units.h"
#include "qapi/error.h"
#include "hw/core/boards.h"
#include "hw/core/loader.h"
#include "hw/core/qdev-properties.h"
#include "hw/input/gt911.h"
#include "hw/riscv/artinchip_d21x.h"
#include "hw/riscv/boot.h"
#include "hw/riscv/fdt-common.h"
#include "system/address-spaces.h"
#include "system/device_tree.h"
#include "system/reset.h"
#include "target/riscv/cpu-qom.h"
#include "target/riscv/cpu_bits.h"
#include <libfdt.h>

#define TYPE_ARTINCHIP_D21X_BOARD \
    MACHINE_TYPE_NAME("artinchip-d21x-d213ecv-demo")
OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipD21xBoardState, ARTINCHIP_D21X_BOARD)

#define D213_DDR_SIZE (128 * MiB)
#define D213_SID_DDR3_128M (0xc << 20)
#define D213_TOUCH_RESET 8
#define D213_TOUCH_IRQ   9

struct ArtInChipD21xBoardState {
    MachineState parent_obj;
    ArtInChipD21xState soc;
    CanBusState *canbus[2];
    bool boot_nand;
    bool boot_pbp;
};

static void artinchip_d21x_board_create_fdt(MachineState *machine)
{
    ArtInChipD21xBoardState *board = ARTINCHIP_D21X_BOARD(machine);
    uint32_t phandle = 1;
    uint32_t intc;
    uint32_t plic;
    uint32_t apb_clk;
    int fdt_size;
    const char *const uart_compat[] = { "snps,dw-apb-uart", "ns16550a" };
    void *fdt = riscv_create_board_device_tree("ArtInChip D213ECV-DEMO-V4-0",
                                              "artinchip,d213ecv-demo128",
                                              &fdt_size);
    g_autofree char *plic_node = g_strdup_printf(
        "/soc/interrupt-controller@%x", D21X_PLIC_BASE);
    g_autofree char *rtc_node = g_strdup_printf("/soc/rtc@%x", D21X_RTC_BASE);

    riscv_fdt_create_cpu_socket_subnode(fdt, D21X_TIMEBASE_FREQ);
    riscv_create_fdt_socket_cpus(fdt, board->soc.cpus.harts, 0, 1, 0,
                                 &phandle, &intc, false, false);
    riscv_create_fdt_socket_memory(fdt, D21X_DRAM_BASE, machine->ram_size,
                                   0, false);
    riscv_create_fdt_socket_clint(fdt, D21X_CLINT_BASE, D21X_CLINT_SIZE,
                                  0, &intc, 1, false);

    plic = phandle++;
    qemu_fdt_add_subnode(fdt, plic_node);
    qemu_fdt_setprop_string(fdt, plic_node, "compatible", "thead,c900-plic");
    qemu_fdt_setprop_sized_cells(fdt, plic_node, "reg",
                                 2, D21X_PLIC_BASE, 2, D21X_PLIC_SIZE);
    qemu_fdt_setprop_cell(fdt, plic_node, "#address-cells", 0);
    qemu_fdt_setprop_cell(fdt, plic_node, "#interrupt-cells", 2);
    qemu_fdt_setprop_cell(fdt, plic_node, "phandle", plic);
    qemu_fdt_setprop_cell(fdt, plic_node, "riscv,ndev", D21X_PLIC_SOURCES - 1);
    qemu_fdt_setprop(fdt, plic_node, "interrupt-controller", NULL, 0);
    qemu_fdt_setprop_cells(fdt, plic_node, "interrupts-extended",
                           intc, IRQ_M_EXT, intc, IRQ_S_EXT);

    apb_clk = phandle++;
    qemu_fdt_add_subnode(fdt, "/apb-clock");
    qemu_fdt_setprop_string(fdt, "/apb-clock", "compatible", "fixed-clock");
    qemu_fdt_setprop_cell(fdt, "/apb-clock", "#clock-cells", 0);
    qemu_fdt_setprop_cell(fdt, "/apb-clock", "clock-frequency",
                          D21X_APB_CLOCK_HZ);
    qemu_fdt_setprop_cell(fdt, "/apb-clock", "phandle", apb_clk);

    qemu_fdt_add_subnode(fdt, rtc_node);
    qemu_fdt_setprop_string(fdt, rtc_node, "compatible",
                            "artinchip,aic-rtc-v1.0");
    qemu_fdt_setprop_sized_cells(fdt, rtc_node, "reg",
                                2, D21X_RTC_BASE, 2, 0x140,
                                2, D21X_RTC_BASE + 0x800, 2, 0x100);
    qemu_fdt_setprop_cell(fdt, rtc_node, "clocks", apb_clk);
    qemu_fdt_setprop_cell(fdt, rtc_node, "interrupt-parent", plic);
    qemu_fdt_setprop_cells(fdt, rtc_node, "interrupts", D21X_RTC_IRQ, 4);

    qemu_fdt_add_subnode(fdt, "/aliases");
    qemu_fdt_setprop_string(fdt, "/aliases", "rtc0", rtc_node);
    qemu_fdt_add_subnode(fdt, "/chosen");
    for (int index = D21X_UART_COUNT - 1; index >= 0; index--) {
        hwaddr addr = D21X_UART_BASE + index * D21X_UART_STRIDE;
        g_autofree char *uart = g_strdup_printf("/soc/serial@%" HWADDR_PRIx,
                                                addr);
        g_autofree char *alias = g_strdup_printf("serial%u", index);

        qemu_fdt_add_subnode(fdt, uart);
        qemu_fdt_setprop_string_array(fdt, uart, "compatible",
                                      (char **)&uart_compat,
                                      ARRAY_SIZE(uart_compat));
        qemu_fdt_setprop_sized_cells(fdt, uart, "reg", 2, addr, 2, 0x100);
        qemu_fdt_setprop_cell(fdt, uart, "reg-shift", 2);
        qemu_fdt_setprop_cell(fdt, uart, "reg-io-width", 4);
        qemu_fdt_setprop_cell(fdt, uart, "clock-frequency", D21X_UART_CLOCK_HZ);
        qemu_fdt_setprop_cell(fdt, uart, "interrupt-parent", plic);
        qemu_fdt_setprop_cells(fdt, uart, "interrupts",
                               D21X_UART_IRQ + index, 4);
        qemu_fdt_setprop_string(fdt, "/aliases", alias, uart);
        if (!index) {
            qemu_fdt_setprop_string(fdt, "/chosen", "stdout-path", uart);
        }
    }
    machine->fdt = fdt;
}

static void artinchip_d21x_board_init(MachineState *machine)
{
    ArtInChipD21xBoardState *board = ARTINCHIP_D21X_BOARD(machine);
    I2CSlave *touch;
    RISCVBootInfo boot_info;
    bool have_firmware = machine->firmware &&
                         !g_str_equal(machine->firmware, "none");
    hwaddr firmware_entry = D21X_DRAM_BASE;
    hwaddr firmware_end = D21X_DRAM_BASE;
    hwaddr kernel_entry = 0;
    hwaddr fdt_addr = 0;
    int fdt_size;

    if (machine->ram_size != D213_DDR_SIZE) {
        error_report("artinchip-d21x-d213ecv-demo requires 128 MiB of DDR");
        exit(EXIT_FAILURE);
    }
    if (board->boot_pbp && (!board->boot_nand || have_firmware)) {
        error_report("boot-pbp requires boot-nand=on with the built-in ROM");
        exit(EXIT_FAILURE);
    }
    if (board->boot_nand &&
        (machine->kernel_filename || machine->dtb ||
         machine->initrd_filename || machine->kernel_cmdline[0])) {
        error_report("boot-nand cannot be combined with direct boot options");
        exit(EXIT_FAILURE);
    }
    if ((machine->initrd_filename || machine->kernel_cmdline[0]) &&
        (!machine->kernel_filename || (!have_firmware && !machine->dtb))) {
        error_report("-initrd and -append require -kernel and -bios or -dtb");
        exit(EXIT_FAILURE);
    }

    object_initialize_child(OBJECT(board), "soc", &board->soc,
                            TYPE_ARTINCHIP_D21X_SOC);
    board->soc.sid_feature_word = D213_SID_DDR3_128M;
    board->soc.gmac0_rtl8201f = true;
    memcpy(board->soc.canbus, board->canbus, sizeof(board->canbus));
    qdev_realize(DEVICE(&board->soc), NULL, &error_fatal);
    touch = i2c_slave_new(TYPE_GT911, 0x5d);
    object_property_add_child(OBJECT(board), "touchscreen", OBJECT(touch));
    qdev_prop_set_uint16(DEVICE(touch), "width", 1024);
    qdev_prop_set_uint16(DEVICE(touch), "height", 600);
    qdev_prop_set_uint8(DEVICE(touch), "default-irq-mode", 1);
    qdev_connect_gpio_out_named(board->soc.gpio, "pin-drive", D213_TOUCH_RESET,
                                qdev_get_gpio_in_named(DEVICE(touch),
                                                       "reset-drive", 0));
    qdev_connect_gpio_out_named(board->soc.gpio, "pin-drive", D213_TOUCH_IRQ,
                                qdev_get_gpio_in_named(DEVICE(touch),
                                                       "int-drive", 0));
    qdev_connect_gpio_out_named(DEVICE(touch), "irq", 0,
                                qdev_get_gpio_in_named(board->soc.gpio,
                                                       "pin-in",
                                                       D213_TOUCH_IRQ));
    i2c_slave_realize_and_unref(touch, board->soc.i2c[3], &error_fatal);
    memory_region_add_subregion(get_system_memory(), D21X_DRAM_BASE,
                                machine->ram);
    if (board->boot_nand) {
        if (have_firmware &&
            load_image_mr(machine->firmware, &board->soc.brom) <= 0) {
            error_report("Could not load D21x boot ROM '%s'",
                         machine->firmware);
            exit(EXIT_FAILURE);
        }
        return;
    }
    riscv_boot_info_init(&boot_info, &board->soc.cpus);

    if (have_firmware) {
        firmware_end = riscv_find_and_load_firmware(machine, &boot_info,
            riscv_default_firmware_name(&board->soc.cpus), &firmware_entry,
            NULL);
    }
    if (machine->dtb) {
        machine->fdt = load_device_tree(machine->dtb, &fdt_size);
        if (!machine->fdt) {
            error_report("failed to load device tree '%s'", machine->dtb);
            exit(EXIT_FAILURE);
        }
        if (fdt_path_offset(machine->fdt, "/chosen") == -FDT_ERR_NOTFOUND) {
            qemu_fdt_add_subnode(machine->fdt, "/chosen");
        }
    } else {
        artinchip_d21x_board_create_fdt(machine);
    }
    if (machine->kernel_filename && !have_firmware && !machine->dtb) {
        riscv_load_firmware(machine, &boot_info, machine->kernel_filename,
                            &firmware_entry, NULL);
    } else if (machine->kernel_filename) {
        hwaddr kernel_addr = riscv_calc_kernel_start_addr(&boot_info,
                                                         firmware_end);

        riscv_load_kernel(machine, &boot_info, kernel_addr, true, NULL);
        kernel_entry = boot_info.image_low_addr;
        if (!have_firmware) {
            firmware_entry = kernel_entry;
        }
    }
    fdt_addr = riscv_compute_fdt_addr(D21X_DRAM_BASE, machine->ram_size,
                                     machine, &boot_info);
    riscv_load_fdt(fdt_addr, machine->fdt);

    riscv_setup_rom_reset_vec(machine, &board->soc.cpus, firmware_entry,
                              D21X_BROM_BASE, D21X_BROM_SIZE, kernel_entry,
                              fdt_addr);
}

static void artinchip_d21x_board_reset(MachineState *machine, ResetType type)
{
    static const uint32_t idle[] = {
        const_le32(0x10500073),
        const_le32(0xffdff06f),
    };
    ArtInChipD21xBoardState *board = ARTINCHIP_D21X_BOARD(machine);
    Error *err = NULL;

    qemu_devices_reset(type);
    if (!board->boot_nand || type != RESET_TYPE_COLD ||
        (machine->firmware && !g_str_equal(machine->firmware, "none"))) {
        return;
    }
    if (!artinchip_d21x_nand_boot(board->soc.boot_spi, machine->ram_size,
                                  board->boot_pbp, &err)) {
        address_space_write_rom(&address_space_memory, D21X_BROM_BASE,
                                MEMTXATTRS_UNSPECIFIED, idle, sizeof(idle));
        error_prepend(&err, "D213 boot ROM: ");
        error_report_err(err);
    }
}

static bool artinchip_d21x_board_get_boot_nand(Object *obj, Error **errp)
{
    return ARTINCHIP_D21X_BOARD(obj)->boot_nand;
}

static void artinchip_d21x_board_set_boot_nand(Object *obj, bool enable,
                                       Error **errp)
{
    ARTINCHIP_D21X_BOARD(obj)->boot_nand = enable;
}

static bool artinchip_d21x_board_get_boot_pbp(Object *obj, Error **errp)
{
    return ARTINCHIP_D21X_BOARD(obj)->boot_pbp;
}

static void artinchip_d21x_board_set_boot_pbp(Object *obj, bool enable,
                                            Error **errp)
{
    ARTINCHIP_D21X_BOARD(obj)->boot_pbp = enable;
}

static void artinchip_d21x_board_instance_init(Object *obj)
{
    ArtInChipD21xBoardState *board = ARTINCHIP_D21X_BOARD(obj);

    object_property_add_link(obj, "canbus0", TYPE_CAN_BUS,
                             (Object **)&board->canbus[0],
                             object_property_allow_set_link, 0);
    object_property_add_link(obj, "canbus1", TYPE_CAN_BUS,
                             (Object **)&board->canbus[1],
                             object_property_allow_set_link, 0);
}

static void artinchip_d21x_board_class_init(ObjectClass *klass,
                                          const void *data)
{
    MachineClass *mc = MACHINE_CLASS(klass);
    static GlobalProperty compat_defaults[] = {
        { TYPE_RISCV_CPU_THEAD_C906, "x-thead-maee-reset", "on" },
    };
    static const char *const valid_cpu_types[] = {
        TYPE_RISCV_CPU_THEAD_C906,
        NULL,
    };

    mc->desc = "ArtInChip D213ECV-DEMO-V4-0";
    mc->init = artinchip_d21x_board_init;
    mc->reset = artinchip_d21x_board_reset;
    mc->max_cpus = 1;
    mc->default_cpu_type = TYPE_RISCV_CPU_THEAD_C906;
    mc->valid_cpu_types = valid_cpu_types;
    compat_props_add(mc->compat_props, compat_defaults,
                     G_N_ELEMENTS(compat_defaults));
    mc->default_ram_size = D213_DDR_SIZE;
    mc->default_ram_id = "artinchip-d213.ddr";
    mc->no_floppy = true;
    mc->no_cdrom = true;
    mc->no_parallel = true;
    object_class_property_add_bool(klass, "boot-nand",
                                    artinchip_d21x_board_get_boot_nand,
                                    artinchip_d21x_board_set_boot_nand);
    object_class_property_set_description(klass, "boot-nand",
                                          "Boot from SPI NAND on QSPI0 CS0");
    object_class_property_add_bool(klass, "boot-pbp",
                                    artinchip_d21x_board_get_boot_pbp,
                                    artinchip_d21x_board_set_boot_pbp);
    object_class_property_set_description(klass, "boot-pbp",
                                          "Run NAND PBP for DDR diagnostics");
}

static const TypeInfo artinchip_d21x_board_types[] = {
    {
        .name = TYPE_ARTINCHIP_D21X_BOARD,
        .parent = TYPE_MACHINE,
        .instance_size = sizeof(ArtInChipD21xBoardState),
        .instance_init = artinchip_d21x_board_instance_init,
        .class_init = artinchip_d21x_board_class_init,
    },
};

DEFINE_TYPES(artinchip_d21x_board_types)
