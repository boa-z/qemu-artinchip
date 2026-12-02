/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARTINCHIP_NAND_BOOT_H
#define ARTINCHIP_NAND_BOOT_H

#include <stdint.h>

#define AICP_TABLE_MAGIC 0x50434941
#define AICP_ENTRY_COUNT 101

typedef struct ArtInChipNandPageEntry {
    uint32_t first;
    uint32_t second;
    uint32_t second_checksum;
    uint32_t reserved;
    uint32_t first_checksum;
} ArtInChipNandPageEntry;

typedef struct ArtInChipNandPageTable {
    uint32_t magic;
    uint32_t page_count;
    uint16_t page_bytes;
    uint8_t pages_per_block;
    uint8_t blocks;
    uint8_t planes;
    uint8_t reserved[7];
    ArtInChipNandPageEntry entries[AICP_ENTRY_COUNT];
    uint8_t trailer[8];
} ArtInChipNandPageTable;

#endif
