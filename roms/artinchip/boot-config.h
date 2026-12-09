/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef ARTINCHIP_BOOT_CONFIG_H
#define ARTINCHIP_BOOT_CONFIG_H

#if (defined(ARTINCHIP_ROM_D12P) + defined(ARTINCHIP_ROM_D12X) + \
     defined(ARTINCHIP_ROM_D13X) + defined(ARTINCHIP_ROM_D21X) + \
     defined(ARTINCHIP_ROM_D33X)) != 1
#error "Select exactly one ArtInChip ROM SoC"
#endif

#ifndef ARTINCHIP_BOOT_NOR
#define ARTINCHIP_BOOT_NOR 0
#endif

#ifndef ARTINCHIP_BOOT_MMC
#define ARTINCHIP_BOOT_MMC 0
#endif

#if ARTINCHIP_BOOT_MMC && (!defined(ARTINCHIP_ROM_D33X) || ARTINCHIP_BOOT_NOR)
#error "MMC is available only on D33x and cannot be combined with NOR"
#endif

#if (defined(ARTINCHIP_ROM_D12P) || defined(ARTINCHIP_ROM_D12X)) && \
    !ARTINCHIP_BOOT_NOR
#error "The D12P and D12x ROM profiles require the NOR boot transport"
#endif

#if defined(ARTINCHIP_ROM_D21X) && ARTINCHIP_BOOT_NOR
#error "D21x requires the NAND boot transport"
#endif

#endif
