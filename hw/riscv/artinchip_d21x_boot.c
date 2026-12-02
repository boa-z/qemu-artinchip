/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "qapi/error.h"
#include "hw/block/w25n01gv.h"
#include "hw/intc/riscv_aclint.h"
#include "hw/riscv/artinchip_d21x.h"
#include "hw/riscv/artinchip_nand_boot.h"
#include "system/address-spaces.h"

#define NAND_DATA_SIZE W25N01GV_DATA_BYTES
#define AICP_MAX_PAGES (2 * AICP_ENTRY_COUNT)

QEMU_BUILD_BUG_ON(sizeof(ArtInChipNandPageTable) != NAND_DATA_SIZE);

#define AIC_HEADER_SIZE 256
#define AIC_VERSION 0x08
#define AIC_IMAGE_LENGTH 0x0c
#define AIC_LOADER_LENGTH 0x14
#define AIC_LOAD_ADDRESS 0x18
#define AIC_ENTRY_ADDRESS 0x1c
#define AIC_SIGN_ALGORITHM 0x20
#define AIC_ENCRYPTION 0x24
#define AIC_PRIVATE_OFFSET 0x40
#define AIC_PRIVATE_LENGTH 0x44
#define AIC_PBP_OFFSET 0x48
#define AIC_PBP_LENGTH 0x4c
#define AIC_EXTENSION_OFFSET 0x50
#define AIC_V1_HEADER_VERSION 0x00010001

#define AIC_BOOT_SPINAND 5
#define AIC_BOOT_SPI0 (4 << 4)
#define PBP_HEADER_SIZE 32
#define PBP_SRAM_BASE (D21X_SRAM_BASE + 0x3000)
#define PBP_ROM_VERIFY_MAGIC_ENTRY 0x09d2
#define PBP_ROM_VERIFY_MAGIC_CODE 0x8000
#define D21X_MTIMECMP (D21X_CLINT_BASE + RISCV_ACLINT_SWI_SIZE + \
                      RISCV_ACLINT_DEFAULT_MTIMECMP)

static uint32_t artinchip_boot_checksum(const uint8_t *bytes, size_t length)
{
    uint32_t sum = 0;

    while (length >= 4) {
        sum += ldl_le_p(bytes);
        bytes += 4;
        length -= 4;
    }
    for (size_t index = 0; index < length; index++) {
        sum += (uint32_t)bytes[index] << (8 * index);
    }
    return ~sum;
}

static bool artinchip_boot_page(DeviceState *nand, uint32_t row,
                                uint8_t *buffer)
{
    uint8_t raw_page[W25N01GV_PAGE_BYTES];
    uint32_t block_start = QEMU_ALIGN_DOWN(row, W25N01GV_PAGES_PER_BLOCK);

    if (!w25n01gv_read_media_page(nand, block_start, raw_page) ||
        raw_page[NAND_DATA_SIZE] != 0xff) {
        return false;
    }
    if (row != block_start && !w25n01gv_read_media_page(nand, row, raw_page)) {
        return false;
    }
    memcpy(buffer, raw_page, NAND_DATA_SIZE);
    return true;
}

static uint32_t artinchip_boot_image_length(const uint8_t *image, size_t size)
{
    uint32_t length;

    if (size < AIC_HEADER_SIZE || memcmp(image, "AIC ", 4) ||
        ldl_le_p(image + AIC_VERSION) != AIC_V1_HEADER_VERSION ||
        ldl_le_p(image + AIC_SIGN_ALGORITHM) ||
        ldl_le_p(image + AIC_ENCRYPTION)) {
        return 0;
    }

    length = ldl_le_p(image + AIC_IMAGE_LENGTH);
    return length >= AIC_HEADER_SIZE && length <= size ? length : 0;
}

static bool artinchip_d21x_load_spl(const uint8_t *image, size_t image_len,
                                    uint64_t ram_size, Error **errp)
{
    uint32_t load = ldl_le_p(image + AIC_LOAD_ADDRESS);
    uint32_t entry = ldl_le_p(image + AIC_ENTRY_ADDRESS);
    uint32_t loader = ldl_le_p(image + AIC_LOADER_LENGTH);
    uint32_t private = ldl_le_p(image + AIC_PRIVATE_OFFSET);
    uint32_t private_len = ldl_le_p(image + AIC_PRIVATE_LENGTH);
    uint32_t trampoline[] = {
        cpu_to_le32(D21X_MTIMECMP | 0x000002b7),
        cpu_to_le32(0xfff00313),
        cpu_to_le32(0x0062b023),
        cpu_to_le32(0x00000297),
        cpu_to_le32(0x00000513 | ((AIC_BOOT_SPINAND | AIC_BOOT_SPI0) << 20)),
        cpu_to_le32(0x0182a583),
        cpu_to_le32(0x0142a283),
        cpu_to_le32(0x00028067),
        cpu_to_le32(entry),
        cpu_to_le32(private_len ? load + private : 0),
    };

    if (load < D21X_DRAM_BASE ||
        (uint64_t)load + image_len > D21X_DRAM_BASE + ram_size ||
        loader > image_len - AIC_HEADER_SIZE || (entry & 1) ||
        entry < (uint64_t)load + AIC_HEADER_SIZE ||
        entry >= (uint64_t)load + AIC_HEADER_SIZE + loader ||
        (private_len && (private < AIC_HEADER_SIZE || private > image_len ||
                         private_len > image_len - private))) {
        error_setg(errp, "invalid SPL load, entry or private data range");
        return false;
    }

    if (address_space_write_rom(&address_space_memory, load,
                                MEMTXATTRS_UNSPECIFIED, image,
                                image_len) != MEMTX_OK ||
        address_space_write_rom(&address_space_memory, D21X_BROM_BASE,
                                MEMTXATTRS_UNSPECIFIED, trampoline,
                                sizeof(trampoline)) != MEMTX_OK) {
        error_setg(errp, "could not install SPL or its reset vector");
        return false;
    }
    return true;
}

static bool artinchip_d21x_load_pbp(const uint8_t *image, uint32_t length,
                                    Error **errp)
{
    uint32_t offset = ldl_le_p(image + AIC_PBP_OFFSET);
    uint32_t size = ldl_le_p(image + AIC_PBP_LENGTH);
    uint32_t private = ldl_le_p(image + AIC_PRIVATE_OFFSET);
    uint32_t private_size = ldl_le_p(image + AIC_PRIVATE_LENGTH);
    uint32_t verify_magic_entry = cpu_to_le32(0x62e0706f);
    uint32_t verify_magic[] = {
        cpu_to_le32(0x00054283), cpu_to_le32(0x00154303),
        cpu_to_le32(0x00831313), cpu_to_le32(0x0062e2b3),
        cpu_to_le32(0x00254303), cpu_to_le32(0x01031313),
        cpu_to_le32(0x0062e2b3), cpu_to_le32(0x00354303),
        cpu_to_le32(0x01831313), cpu_to_le32(0x0062e2b3),
        cpu_to_le32(0x02059593), cpu_to_le32(0x0205d593),
        cpu_to_le32(0x00b2c533), cpu_to_le32(0x00a03533),
        cpu_to_le32(0x40a00533), cpu_to_le32(0x00008067),
    };
    uint32_t trampoline[] = {
        cpu_to_le32(PBP_SRAM_BASE | 0x137),
        cpu_to_le32(D21X_MTIMECMP | 0x2b7),
        cpu_to_le32(0xfff00313),
        cpu_to_le32(0x0062b023),
        cpu_to_le32(0x180212b7),
        cpu_to_le32(0x00001337),
        cpu_to_le32(0x10030313),
        cpu_to_le32(0x9062a223),
        cpu_to_le32(0x00000297),
        cpu_to_le32(0x00000513 | ((AIC_BOOT_SPINAND | AIC_BOOT_SPI0) << 20)),
        cpu_to_le32(0x0242a583),
        cpu_to_le32(0x0282a603),
        cpu_to_le32(0x02c2a303),
        cpu_to_le32(0x0000100f),
        cpu_to_le32(0x000300e7),
        cpu_to_le32(0x10500073),
        cpu_to_le32(0xffdff06f),
        cpu_to_le32(private_size ? PBP_SRAM_BASE + private : 0),
        cpu_to_le32(private_size),
        cpu_to_le32(PBP_SRAM_BASE + offset + PBP_HEADER_SIZE),
    };

    if (length > D21X_SRAM_BASE + D21X_SRAM_SIZE - PBP_SRAM_BASE ||
        offset < AIC_HEADER_SIZE || (offset & 15) || offset > length ||
        size <= PBP_HEADER_SIZE || size > length - offset ||
        (private_size && (private < offset + size || private > length ||
                          private_size > length - private))) {
        error_setg(errp, "invalid PBP or private data SRAM range");
        return false;
    }
    if (memcmp(image + offset, "PBP ", 4) ||
        ldl_le_p(image + offset + AIC_VERSION) != AIC_V1_HEADER_VERSION ||
        artinchip_boot_checksum(image + offset, size) != 0) {
        error_setg(errp, "invalid legacy PBP header or checksum");
        return false;
    }
    if (address_space_write_rom(&address_space_memory, PBP_SRAM_BASE,
                                MEMTXATTRS_UNSPECIFIED, image,
                                length) != MEMTX_OK ||
        address_space_write_rom(&address_space_memory,
                                PBP_ROM_VERIFY_MAGIC_ENTRY,
                                MEMTXATTRS_UNSPECIFIED, &verify_magic_entry,
                                sizeof(verify_magic_entry)) != MEMTX_OK ||
        address_space_write_rom(&address_space_memory,
                                PBP_ROM_VERIFY_MAGIC_CODE,
                                MEMTXATTRS_UNSPECIFIED, verify_magic,
                                sizeof(verify_magic)) != MEMTX_OK ||
        address_space_write_rom(&address_space_memory, D21X_BROM_BASE,
                                MEMTXATTRS_UNSPECIFIED, trampoline,
                                sizeof(trampoline)) != MEMTX_OK) {
        error_setg(errp, "could not install PBP or its reset vector");
        return false;
    }
    return true;
}

bool artinchip_d21x_nand_boot(SSIBus *bus, uint64_t ram_size, bool run_pbp,
                             Error **errp)
{
    DeviceState *nand = ssi_get_cs(bus, 0);
    ArtInChipNandPageTable table;
    g_autofree uint8_t *image = NULL;
    uint32_t checksums[AICP_MAX_PAGES - 1];
    uint32_t pages, first_length, spl_offset, spl_length, total;
    size_t available;

    if (!nand || !object_dynamic_cast(OBJECT(nand), TYPE_W25N01GV)) {
        error_setg(errp, "SPI NAND boot requires w25n01gv on qspi0, CS0");
        return false;
    }
    if (!artinchip_boot_page(nand, 0, (uint8_t *)&table) ||
        ldl_le_p(&table.magic) != AICP_TABLE_MAGIC ||
        lduw_le_p(&table.page_bytes) != NAND_DATA_SIZE ||
        ldl_le_p(&table.entries[0].first) != 0 ||
        artinchip_boot_checksum((const uint8_t *)&table, sizeof(table)) != 0) {
        error_setg(errp, "invalid AICP NAND page table");
        return false;
    }
    pages = ldl_le_p(&table.page_count);
    if (pages < 2 || pages > AICP_MAX_PAGES) {
        error_setg(errp, "invalid AICP page count %u", pages);
        return false;
    }

    available = (pages - 1) * NAND_DATA_SIZE;
    image = g_malloc(available);
    for (uint32_t index = 1; index < pages; index++) {
        const ArtInChipNandPageEntry *entry =
            &table.entries[index % AICP_ENTRY_COUNT];
        bool second_bank = index >= AICP_ENTRY_COUNT;
        uint32_t row = ldl_le_p(second_bank ? &entry->second : &entry->first);

        checksums[index - 1] = ldl_le_p(second_bank ? &entry->second_checksum :
                                                      &entry->first_checksum);
        if (row == 0 || !artinchip_boot_page(nand, row,
                                             image + (index - 1) *
                                             NAND_DATA_SIZE)) {
            error_setg(errp, "could not read AICP page %u (NAND row %u)",
                       index, row);
            return false;
        }
    }

    first_length = artinchip_boot_image_length(image, available);
    if (!first_length || artinchip_boot_checksum(image, first_length) != 0) {
        error_setg(errp, "invalid unsigned AIC boot image");
        return false;
    }

    spl_offset = ldl_le_p(image + AIC_EXTENSION_OFFSET);
    if (spl_offset) {
        if (spl_offset < first_length || spl_offset >= available ||
            ldl_le_p(image + AIC_LOADER_LENGTH)) {
            error_setg(errp, "invalid AIC extended SPL offset");
            return false;
        }
        spl_length = artinchip_boot_image_length(image + spl_offset,
                                                  available - spl_offset);
        if (!spl_length ||
            artinchip_boot_checksum(image + spl_offset, spl_length) != 0) {
            error_setg(errp, "invalid unsigned AIC extended SPL image");
            return false;
        }
    } else {
        spl_length = first_length;
    }

    total = spl_offset + spl_length;
    if (DIV_ROUND_UP(total, NAND_DATA_SIZE) != pages - 1) {
        error_setg(errp, "AICP page count does not match AIC boot image");
        return false;
    }
    for (uint32_t offset = 0; offset < total; offset += NAND_DATA_SIZE) {
        size_t used = MIN(NAND_DATA_SIZE, total - offset);

        if (artinchip_boot_checksum(image + offset, used) !=
            checksums[offset / NAND_DATA_SIZE]) {
            error_setg(errp, "AICP page %u checksum mismatch",
                       offset / NAND_DATA_SIZE + 1);
            return false;
        }
    }

    if (run_pbp) {
        return artinchip_d21x_load_pbp(image, first_length, errp);
    }
    return artinchip_d21x_load_spl(image + spl_offset, spl_length, ram_size,
                                   errp);
}
