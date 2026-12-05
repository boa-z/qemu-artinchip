/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef HW_RISCV_ARTINCHIP_D13X_H
#define HW_RISCV_ARTINCHIP_D13X_H

#include "hw/i2c/i2c.h"
#include "hw/riscv/riscv_hart.h"

#define TYPE_ARTINCHIP_D13X_SOC "artinchip-d13x-soc"
OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipD13xState, ARTINCHIP_D13X_SOC)

#define D13X_PSRAM_BASE 0x40000000
#define D13X_I2C_COUNT 4

struct ArtInChipD13xState {
    SysBusDevice parent_obj;
    RISCVHartArrayState cpus;
    MemoryRegion brom;
    MemoryRegion sram;
    MemoryRegion *psram;
    uint32_t psram_id;
    uint32_t sid_mark_word;
    uint32_t sid_feature_word;
    bool gmac0_rtl8201f;
    DeviceState *gpio;
    DeviceState *rgb;
    I2CBus *i2c[D13X_I2C_COUNT];
};

#endif
