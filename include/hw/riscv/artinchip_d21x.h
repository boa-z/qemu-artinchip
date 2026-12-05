/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_RISCV_ARTINCHIP_D21X_H
#define HW_RISCV_ARTINCHIP_D21X_H

#include "hw/riscv/riscv_hart.h"
#include "hw/i2c/i2c.h"
#include "hw/ssi/ssi.h"
#include "net/can_emu.h"
#include "qemu/units.h"

#define TYPE_ARTINCHIP_D21X_SOC "artinchip-d21x-soc"
OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipD21xState, ARTINCHIP_D21X_SOC)

#define D21X_BROM_BASE       0x00000000
#define D21X_BROM_SIZE       (64 * KiB)
#define D21X_SRAM_BASE       0x00100000
#define D21X_SRAM_SIZE       (96 * KiB)
#define D21X_DRAM_BASE       0x40000000
#define D21X_RTC_BASE        0x19030000
#define D21X_RTC_IRQ         50
#define D21X_APB_CLOCK_HZ    24000000
#define D21X_UART_BASE       0x18710000
#define D21X_UART_STRIDE     0x1000
#define D21X_UART_COUNT      8
#define D21X_UART_IRQ        76
#define D21X_UART_CLOCK_HZ   48000000
#define D21X_PLIC_BASE       0x20000000
#define D21X_PLIC_SIZE       0x400000
#define D21X_PLIC_SOURCES    160
#define D21X_CLINT_BASE      0x24000000
#define D21X_CLINT_SIZE      0x10000
#define D21X_TIMEBASE_FREQ   4000000
#define D21X_I2C_COUNT       4

struct ArtInChipD21xState {
    DeviceState parent_obj;
    RISCVHartArrayState cpus;
    MemoryRegion brom;
    MemoryRegion sram;
    uint32_t sid_feature_word;
    bool gmac0_rtl8201f;
    CanBusState *canbus[2];
    I2CBus *i2c[D21X_I2C_COUNT];
    DeviceState *gpio;
    DeviceState *rgb;
    SSIBus *boot_spi;
};

bool artinchip_d21x_nand_boot(SSIBus *bus, uint64_t ram_size, bool run_pbp,
                             Error **errp);

#endif
