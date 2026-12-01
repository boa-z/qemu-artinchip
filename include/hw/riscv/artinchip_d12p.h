/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef HW_RISCV_ARTINCHIP_D12P_H
#define HW_RISCV_ARTINCHIP_D12P_H

#include "hw/i2c/i2c.h"
#include "hw/riscv/riscv_hart.h"

#define TYPE_ARTINCHIP_D12P_SOC "artinchip-d12p-soc"
OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipD12PState, ARTINCHIP_D12P_SOC)

#define D12P_PSRAM_BASE 0x40000000
#define D12P_UART_COUNT 5

struct ArtInChipD12PState {
    SysBusDevice parent_obj;
    RISCVHartArrayState cpus;
    MemoryRegion brom;
    MemoryRegion sram;
    MemoryRegion axicfg;
    MemoryRegion *psram;
    uint32_t psram_id;
    uint32_t axi_config[7][4];
    Chardev *uart[D12P_UART_COUNT];
    DeviceState *gpio;
    DeviceState *dsi;
    I2CBus *i2c0;
};

#endif
