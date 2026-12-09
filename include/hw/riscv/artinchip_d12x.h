#ifndef HW_RISCV_ARTINCHIP_D12X_H
#define HW_RISCV_ARTINCHIP_D12X_H

#include "hw/i2c/i2c.h"
#include "hw/riscv/riscv_hart.h"

#define TYPE_ARTINCHIP_D12X_SOC "artinchip-d12x-soc"
OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipD12xState, ARTINCHIP_D12X_SOC)

#define ARTINCHIP_D12X_PSRAM_BASE 0x40000000
#define ARTINCHIP_D12X_CAN_COUNT 2

struct ArtInChipD12xState {
    SysBusDevice parent_obj;
    RISCVHartArrayState cpus;
    MemoryRegion brom;
    MemoryRegion sram;
    MemoryRegion sram_ve;
    MemoryRegion *psram;
    bool psram_always_mapped;
    DeviceState *gpio;
    DeviceState *rgb;
    I2CBus *i2c0;
    const char *spienc_key_secret;
    Object *canbus[ARTINCHIP_D12X_CAN_COUNT];
};

#endif
