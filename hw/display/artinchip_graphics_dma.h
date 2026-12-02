/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef ARTINCHIP_GRAPHICS_DMA_H
#define ARTINCHIP_GRAPHICS_DMA_H

#include "qemu/rcu.h"
#include "system/dma.h"

static inline bool artinchip_graphics_ram_range(hwaddr addr, hwaddr len,
                                                bool write, hwaddr limit)
{
    hwaddr offset, translated = len;
    MemoryRegion *region;

    if (!len || addr >= limit || len > limit - addr) {
        return false;
    }
    RCU_READ_LOCK_GUARD();
    region = address_space_translate(&address_space_memory, addr, &offset,
                                     &translated, write,
                                     MEMTXATTRS_UNSPECIFIED);
    return translated >= len && memory_region_is_ram(region) &&
           !memory_region_is_ram_device(region) &&
           !memory_region_is_rom(region);
}

static inline bool artinchip_graphics_ram(hwaddr addr, hwaddr len, bool write)
{
    return artinchip_graphics_ram_range(addr, len, write, UINT64_C(1) << 40);
}

static inline bool artinchip_graphics_ram32(hwaddr addr, hwaddr len, bool write)
{
    return artinchip_graphics_ram_range(addr, len, write, UINT64_C(1) << 32);
}

#endif
