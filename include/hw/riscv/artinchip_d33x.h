/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef HW_RISCV_ARTINCHIP_D33X_H
#define HW_RISCV_ARTINCHIP_D33X_H

#include "hw/core/sysbus.h"
#include "hw/cpu/cluster.h"
#include "hw/riscv/riscv_hart.h"
#include "net/can_emu.h"

#define TYPE_ARTINCHIP_D33X "artinchip-d33x-soc"
OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipD33xState, ARTINCHIP_D33X)

#define D33X_DRAM_BASE 0x40000000
#define D33X_BROM_BASE 0x30000000
#define D33X_BROM_SIZE 0xc000
#define D33X_SRAM_BASE 0x30040000
#define D33X_SRAM_SIZE 0x20000
#define D33X_HARTS 2
#define D33X_MCAN_COUNT 4

struct ArtInChipD33xState {
    SysBusDevice parent_obj;
    CPUClusterState app_cluster;
    CPUClusterState rt_cluster;
    RISCVHartArrayState cpus;
    RISCVHartArrayState rt_cpu;
    MemoryRegion sram;
    MemoryRegion app_mcan_ram;
    MemoryRegion rt_mcan_ram;
    CanBusState *canbus[D33X_MCAN_COUNT];
    MemoryRegion rt_memory;
    MemoryRegion rt_shared;
    qemu_irq boot_strap;
    uint64_t resetvec;
    char *cpu_type;
    bool experimental_rt;
};

#endif
