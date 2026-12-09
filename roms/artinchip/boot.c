/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "boot-config.h"
#include "../../include/hw/riscv/artinchip_nand_boot.h"

#ifdef ARTINCHIP_ROM_D33X
#include "../../include/hw/riscv/artinchip_d33x_boot.h"
#endif

#define CMU_QSPI0 0x18020460
#define UART0 0x18710000
#define QSPI_CFG 0x10400004
#define QSPI_TCFG 0x10400008
#define QSPI_FSTS 0x1040001c
#define QSPI_TBC 0x10400030
#define QSPI_TWC 0x10400034
#define QSPI_TXD 0x10400200
#define QSPI_RXD 0x10400300
#define QSPI_START (1U << 31)
#define QSPI_AUTO_CS 0x104
#define POLL_LIMIT 100000

#define NAND_PAGE_BYTES 2048
#define NAND_PAGES_PER_BLOCK 64
#define NAND_PAGE_COUNT 65536
#define BOOT_MAGIC 0x20434941
#define BOOT_HEADER_BYTES 256
#define BOOT_HEADER_VERSION 0x00010001
#define PAGE_TABLE_ADDR 0x30040000
#define IMAGE_BUFFER_ADDR 0x30040800
#if defined(ARTINCHIP_ROM_D33X)
#define PSRAM_BASE D33X_DRAM_BASE
#define PBP_ENTRY 0x30044000
#define PRIVATE_ADDR 0x3004e000
#define PBP_MAGIC 0x32504250
#define PRIVATE_MAGIC 0x54414450
#define AUX_HEADER_LEN 32
#define CMU_PLL_FRA0 0x18020f80
#define CMU_PLL_FRA0_STATUS 0x18020f8c
#define WRI_BOOT_INFO 0x0900f100
#define WRI_DDR_SIZE 0x0900f10c
#define DDR_MB_BYTES (1024 * 1024)
#define D33X_SPL_SLOT_BYTES (256 * 1024)
#define D33X_BOOT_IMAGE_ID_SHIFT 12
#define MMC_SECTOR_BYTES 512
#define D33X_MMC_SPL_LBA (0x4400 / MMC_SECTOR_BYTES)
#define CMU_SDMC0 0x18020470
#define SDMC0 0x10440000
#define SDMC_BLOCKS (SDMC0 + 0x00)
#define SDMC_BLKSIZE (SDMC0 + 0x04)
#define SDMC_ARG (SDMC0 + 0x08)
#define SDMC_CMD (SDMC0 + 0x0c)
#define SDMC_RESP (SDMC0 + 0x10)
#define SDMC_TIMEOUT (SDMC0 + 0x20)
#define SDMC_STATUS (SDMC0 + 0x2c)
#define SDMC_CONTROL (SDMC0 + 0x30)
#define SDMC_CLK (SDMC0 + 0x34)
#define SDMC_IRQ (SDMC0 + 0x44)
#define SDMC_FIFO (SDMC0 + 0x200)
#define SDMC_START (1U << 31)
#define SDMC_HOLD (1U << 29)
#define SDMC_UPDATE_CLOCK (1U << 21)
#define SDMC_INIT (1U << 15)
#define SDMC_WAIT_DATA (1U << 13)
#define SDMC_DATA (1U << 9)
#define SDMC_RESP_CRC (1U << 8)
#define SDMC_RESP_LONG (1U << 7)
#define SDMC_RESP_SHORT (1U << 6)
#define SDMC_CMD_DONE (1U << 2)
#define SDMC_DATA_DONE (1U << 3)
#define SDMC_FIFO_EMPTY (1U << 2)
#define SDMC_IRQ_ERRORS 0xbfc2
#define EMMC_OCR_READY (1U << 31)
#define EMMC_OCR_SECTORS (1U << 30)
#define EMMC_OCR_VOLTAGE 0x00ff8080
#define EMMC_RCA (1U << 16)
#define EMMC_R1_ERRORS 0xfdff0000
#define BOOT_SDMC0 0x11
#elif defined(ARTINCHIP_ROM_D12P)
#define PSRAM_BASE 0x40000000
#define PSRAM_END 0x41000000
#define PBP_ENTRY 0x30043000
#define PRIVATE_ADDR 0x30040000
#define PBP_MAGIC 0x32504250
#define PRIVATE_MAGIC 0x54414450
#define AUX_HEADER_LEN 32
#define CMU_GTC 0x1802090c
#define GTC_CONTROL 0x19050000
#define XSPI_CONTROL 0x10300000
#define XSPI_XIP_ENABLED 5
#elif defined(ARTINCHIP_ROM_D12X)
#define PSRAM_BASE 0x40000000
#define PSRAM_END 0x40800000
#define NOR_ROM_NAME "Demo68"
#define D12X_ROM_RUN_PBP 0x30007ffc
#define D12X_PBP_STAGING 0x30040000
#define D12X_PBP_PRIVATE 0x30041400
#define D12X_PBP_ENTRY 0x30043000
#define D12X_PBP_LIMIT 0x3004b000
#define D12X_PRIVATE_LIMIT 0x30042000
#define D12X_PBP_HEADER_SIZE 8
#define D12X_PBP_MAGIC 0x20504250
#define D12X_DMA_DESCRIPTOR 0x300401d0
#define D12X_ROM_NOR_ERROR 0x3004b004
#define D12X_NOR_BACKUP_OFFSET 0x20000
#define D12X_BOOT_IMAGE_ID_SHIFT 12
#define ROM_DMA_CHANNEL 0x3004b000
#elif defined(ARTINCHIP_ROM_D21X)
#define PSRAM_BASE 0x40000000
#define D21X_TABLE 0x100000
#define D21X_IMAGE 0x103000
#define D21X_IMAGE_MAX (0x118000 - D21X_IMAGE)
#define D21X_DDR_END 0x48000000
#define D21X_SPL_BUFFER (D21X_DDR_END - 512 * 1024)
#define D21X_PBP_MAGIC 0x20504250
#define D21X_PBP_HEADER_BYTES 32
#define D21X_CMU_SID 0x18020904
#else
#define PSRAM_BASE 0x40000000
#define PSRAM_END 0x40800000
#define NOR_ROM_NAME "Demo88"
#define D13X_PSRAM_16M_END 0x41000000
#define D13X_PBP_BUFFER 0x30055000
#define D13X_PBP_ENTRY 0x30044000
#define D13X_PBP_HEADER_SIZE 8
#define D13X_PBP_MAGIC 0x20504250
#define D13X_ROM_RUN_PBP 0x3003fffc
#define D13X_ROM_PSRAM_END 0x3003fff8
#define D13X_XSPI_CONTROL 0x10300000
#define D13X_XSPI_XIP_ENABLED 5
#define ROM_DMA_CHANNEL 0x3013df00
#define D13X_ROM_SPI_INDEX 0x3013df04
#define D13X_ROM_CAPABILITIES 0x3013df08
#define D13X_ROM_NOR_ERROR 0x3013df0c
#define D13X_ROM_CHECKSUM (1U << 0)
#define D13X_ROM_MD5 (1U << 1)
#define D13X_ROM_SECURE_BOOT (1U << 2)
#define D13X_ROM_ENCRYPTED_BOOT (1U << 3)
#define D13X_ROM_SPI_ENCRYPTION (1U << 4)
#define D13X_NAND_SCRATCH 0x30043000
#endif
#define CMU_DMA 0x18020410
#define CMU_DMA_ENABLE 0x3100
#define DMA_IRQ_STATUS 0x10000010
#define DMA_CHANNEL_BASE 0x10000100
#define DMA_CHANNEL_STRIDE 0x40
#define DMA_CHANNEL_COUNT 8
#define DMA_ENABLE 0x00
#define DMA_PAUSE 0x04
#define DMA_TASK 0x08
#define DMA_MODE 0x28
#define DMA_SRC_REQUEST (1U << 2)
#define DMA_CHAIN_DONE 4
#define DMA_ERROR 8
#define NOR_SPL_PART_BYTES (512 * 1024)
#define BOOT_SPI0_NOR 0x44
#define BOOT_SPI0_NAND 0x45
#define PRIVATE_END 0x4149ffff

#define MMIO32(address) (*(volatile uint32_t *)(address))
#define MMIO8(address) (*(volatile uint8_t *)(address))

_Static_assert(sizeof(ArtInChipNandPageTable) == NAND_PAGE_BYTES,
               "NAND page table layout");

typedef struct ImageHeader {
    uint32_t magic;
    uint32_t checksum;
    uint32_t version;
    uint32_t image_len;
    uint32_t fw_version;
    uint32_t firmware_len;
    uint32_t load_address;
    uint32_t entry_point;
    uint32_t signature;
    uint32_t encryption;
    uint32_t authentication[6];
    uint32_t private_offset;
    uint32_t private_len;
    uint32_t pbp_offset;
    uint32_t pbp_len;
    uint32_t loader_offset;
} ImageHeader;

static void boot_print(const char *message)
{
    for (; *message; message++) {
        MMIO32(UART0) = *message;
    }
}

static bool wait_bit(uintptr_t address, uint32_t mask, bool nonzero)
{
    for (unsigned retry = 0; retry < POLL_LIMIT; retry++) {
        if (!!(MMIO32(address) & mask) == nonzero) {
            return true;
        }
    }
    return false;
}

static bool spi_transfer(uint32_t command, unsigned send, uint8_t *data,
                         unsigned receive)
{
    MMIO32(QSPI_TBC) = send + receive;
    MMIO32(QSPI_TWC) = send;
    MMIO32(QSPI_TCFG) = QSPI_START | QSPI_AUTO_CS;
    for (unsigned index = 0; index < send; index++) {
        MMIO8(QSPI_TXD) = command;
        command >>= 8;
    }
    for (unsigned index = 0; index < receive; index++) {
        if (!wait_bit(QSPI_FSTS, 0xff, true)) {
            return false;
        }
        data[index] = MMIO8(QSPI_RXD);
    }
    return wait_bit(QSPI_TCFG, QSPI_START, false);
}

static bool nor_read(uint32_t address, void *data, size_t length)
{
    uint32_t command = 0x03 | (address >> 16) << 8 |
                       ((address >> 8) & 0xff) << 16 | (address & 0xff) << 24;

    return spi_transfer(command, 4, data, length);
}

static bool nand_cache_page(uint32_t page)
{
    uint32_t command = 0x13 | (page & 0xff) << 24 | (page >> 8) << 16;

    if (page >= NAND_PAGE_COUNT || !spi_transfer(command, 4, NULL, 0)) {
        return false;
    }
    for (unsigned retry = 0; retry < POLL_LIMIT; retry++) {
        uint8_t status;

        if (!spi_transfer(0xc00f, 2, &status, 1)) {
            return false;
        }
        if (!(status & 1)) {
            return !(status & 0x20);
        }
    }
    return false;
}

static bool nand_read_cache(uint16_t column, void *data, size_t size)
{
    uint32_t command = 0x03 | (column >> 8) << 8 | (column & 0xff) << 16;

    return spi_transfer(command, 4, data, size);
}

static bool nand_read_page(uint32_t page, void *data)
{
    return nand_cache_page(page) && nand_read_cache(0, data, NAND_PAGE_BYTES);
}

static const uint32_t nand_boot_blocks[]
#if defined(ARTINCHIP_ROM_D13X) && !ARTINCHIP_BOOT_NOR
    __attribute__((section(".pbp_blocks"), used))
#endif
    = {
    0, 1, 2, 3, 202, 32, 312, 296, 142,
    136, 392, 526, 452, 708, 810, 552, 906, 674,
};

static bool nand_table_valid(const ArtInChipNandPageTable *table);

static bool nand_read_table(ArtInChipNandPageTable *table)
{
    size_t block_count = sizeof(nand_boot_blocks) / sizeof(nand_boot_blocks[0]);
    uint8_t marker[2];

    for (size_t index = 0; index < block_count; index++) {
        uint32_t page = nand_boot_blocks[index] * NAND_PAGES_PER_BLOCK;

        if (!nand_cache_page(page) ||
            !nand_read_cache(NAND_PAGE_BYTES, marker, sizeof(marker))) {
#ifdef ARTINCHIP_ROM_D33X
            continue;
#else
            return false;
#endif
        }
        if ((marker[0] == 0xff || marker[0] == 0xac) && marker[1] == 0xff) {
#ifdef ARTINCHIP_ROM_D33X
            if (nand_read_cache(0, table, NAND_PAGE_BYTES) &&
                table->entries[0].first == page && nand_table_valid(table)) {
                return true;
            }
#else
            return nand_read_cache(0, table, NAND_PAGE_BYTES) &&
                   table->entries[0].first == page;
#endif
        }
    }
    return false;
}

static uint32_t checksum(const void *data, size_t length)
{
    const uint32_t *words = data;
    uint32_t sum = 0;

    for (size_t index = 0; index < length / sizeof(*words); index++) {
        sum += words[index];
    }
    return sum;
}

static bool nand_table_valid(const ArtInChipNandPageTable *table)
{
    return table->magic == AICP_TABLE_MAGIC &&
           table->page_bytes == NAND_PAGE_BYTES && table->page_count >= 2 &&
           table->page_count <= 2 * AICP_ENTRY_COUNT &&
           checksum(table, NAND_PAGE_BYTES) == UINT32_MAX;
}

static bool image_valid(const ImageHeader *image, size_t available)
{
    return available >= BOOT_HEADER_BYTES && image->magic == BOOT_MAGIC &&
           image->version == BOOT_HEADER_VERSION &&
           !image->signature && !image->encryption &&
           image->image_len >= BOOT_HEADER_BYTES &&
           image->image_len <= available && !(image->image_len & 3) &&
           checksum(image, image->image_len) == UINT32_MAX;
}

#if defined(ARTINCHIP_ROM_D12X) || defined(ARTINCHIP_ROM_D13X)
static bool pbp_private_valid(const uint32_t *data, size_t size)
{
    while (size >= 2 * sizeof(*data)) {
        uint32_t type = data[0];
        size_t length = data[1];

        size -= 2 * sizeof(*data);
        if (type == PRIVATE_END) {
            return length == 0;
        }
        if ((type >> 16) != 0x4149 || (length & 3) || length > size) {
            return false;
        }
        data += 2 + length / sizeof(*data);
        size -= length;
    }
    return false;
}
#endif

static bool spl_valid(const ImageHeader *spl, size_t length, uintptr_t memory_end)
{
    return image_valid(spl, length) &&
           spl->load_address >= PSRAM_BASE && spl->load_address < memory_end &&
           spl->image_len <= memory_end - spl->load_address &&
           spl->firmware_len &&
           spl->firmware_len <= spl->image_len - BOOT_HEADER_BYTES &&
           spl->entry_point >= spl->load_address + BOOT_HEADER_BYTES &&
           spl->entry_point < spl->load_address + BOOT_HEADER_BYTES +
                              spl->firmware_len &&
           !(spl->entry_point & 1) &&
           spl->private_offset <= spl->image_len &&
           spl->private_len <= spl->image_len - spl->private_offset &&
           !(spl->private_offset & 3);
}

static void start_spl(const ImageHeader *spl, uint32_t boot_source)
{
    uint8_t *destination = (uint8_t *)(uintptr_t)spl->load_address;
    const uint8_t *private_base = destination;
    void (*entry)(uint32_t, void *);

    for (size_t offset = 0; offset < spl->image_len; offset++) {
        destination[offset] = ((const uint8_t *)spl)[offset];
    }
#if defined(ARTINCHIP_ROM_D33X)
    uint32_t device = boot_source & 0xf;

    if (device == (BOOT_SDMC0 & 0xf)) {
        boot_print("D33x boot ROM: MMC SPL\r\n");
    } else {
        boot_print(device == (BOOT_SPI0_NOR & 0xf) ?
                   "D33x boot ROM: SPI NOR SPL\r\n" :
                   "D33x boot ROM: SPI NAND SPL\r\n");
    }
#elif defined(ARTINCHIP_ROM_D12P)
    boot_print("D126 boot ROM: SPI NOR SPL\r\n");
#elif defined(ARTINCHIP_ROM_D12X)
    private_base = (const uint8_t *)spl;
    boot_print(NOR_ROM_NAME " boot ROM: SPI NOR SPL\r\n");
#elif defined(ARTINCHIP_ROM_D21X)
    boot_print("D21x boot ROM: SPI NAND SPL\r\n");
#else
    boot_print(boot_source == BOOT_SPI0_NOR ?
               "Demo88 boot ROM: SPI NOR SPL\r\n" :
               "Demo88 boot ROM: SPI NAND SPL\r\n");
#endif
    asm volatile ("fence.i" : : : "memory");
    entry = (void (*)(uint32_t, void *))(uintptr_t)spl->entry_point;
    entry(boot_source, spl->private_len ?
          (void *)(private_base + spl->private_offset) : NULL);
}

#ifdef ARTINCHIP_ROM_D33X
static bool d33x_mmc_wait(uint32_t done)
{
    for (unsigned retry = 0; retry < POLL_LIMIT; retry++) {
        uint32_t status = MMIO32(SDMC_IRQ);

        if (status & SDMC_IRQ_ERRORS) {
            return false;
        }
        if (status & done) {
            return true;
        }
    }
    return false;
}

static bool d33x_mmc_command(uint32_t command, uint32_t arg)
{
    MMIO32(SDMC_IRQ) = UINT32_MAX;
    MMIO32(SDMC_ARG) = arg;
    MMIO32(SDMC_CMD) = SDMC_START | SDMC_HOLD | SDMC_WAIT_DATA | command;
    return d33x_mmc_wait(SDMC_CMD_DONE);
}

static bool d33x_mmc_init(void)
{
    uint32_t response = SDMC_RESP_SHORT | SDMC_RESP_CRC;

    MMIO32(CMU_SDMC0) = 0x01230007;
    MMIO32(SDMC_CONTROL) = 7;
    if (!wait_bit(SDMC_CONTROL, 7, false)) {
        return false;
    }
    MMIO32(SDMC_TIMEOUT) = UINT32_MAX;
    MMIO32(SDMC_CLK) = (150U << 8) | 1;
    MMIO32(SDMC_CMD) = SDMC_START | SDMC_WAIT_DATA | SDMC_UPDATE_CLOCK;
    if (!wait_bit(SDMC_CMD, SDMC_START, false) ||
        !d33x_mmc_command(SDMC_INIT, 0)) {
        return false;
    }
    for (unsigned retry = 0; retry < POLL_LIMIT; retry++) {
        uint32_t ocr;

        if (!d33x_mmc_command(1 | SDMC_RESP_SHORT,
                             EMMC_OCR_SECTORS | EMMC_OCR_VOLTAGE)) {
            return false;
        }
        ocr = MMIO32(SDMC_RESP);
        if (ocr & EMMC_OCR_READY) {
            return (ocr & EMMC_OCR_SECTORS) &&
                   d33x_mmc_command(2 | response | SDMC_RESP_LONG, 0) &&
                   d33x_mmc_command(3 | response, EMMC_RCA) &&
                   !(MMIO32(SDMC_RESP) & EMMC_R1_ERRORS) &&
                   d33x_mmc_command(7 | response, EMMC_RCA) &&
                   !(MMIO32(SDMC_RESP) & EMMC_R1_ERRORS);
        }
    }
    return false;
}

static bool d33x_mmc_read(size_t offset, void *target, size_t size)
{
    uint32_t *sector = (uint32_t *)IMAGE_BUFFER_ADDR;
    uint8_t *out = target;

    MMIO32(SDMC_BLOCKS) = 1;
    MMIO32(SDMC_BLKSIZE) = MMC_SECTOR_BYTES;
    while (size) {
        unsigned column = offset % MMC_SECTOR_BYTES;
        size_t count = MMC_SECTOR_BYTES - column;
        uint32_t lba = D33X_MMC_SPL_LBA + offset / MMC_SECTOR_BYTES;

        if (!d33x_mmc_command(17 | SDMC_RESP_SHORT | SDMC_RESP_CRC |
                             SDMC_DATA, lba) ||
            (MMIO32(SDMC_RESP) & EMMC_R1_ERRORS)) {
            return false;
        }
        for (unsigned word = 0; word < MMC_SECTOR_BYTES / 4; word++) {
            if (!wait_bit(SDMC_STATUS, SDMC_FIFO_EMPTY, false)) {
                return false;
            }
            sector[word] = MMIO32(SDMC_FIFO);
        }
        if (!d33x_mmc_wait(SDMC_DATA_DONE)) {
            return false;
        }
        if (count > size) {
            count = size;
        }
        for (size_t byte = 0; byte < count; byte++) {
            out[byte] = ((uint8_t *)sector)[column + byte];
        }
        out += count;
        offset += count;
        size -= count;
    }
    return true;
}

typedef struct D33xBootSlot {
    uint32_t source;
    size_t offset;
    const ArtInChipNandPageTable *table;
} D33xBootSlot;

static bool d33x_read_image(const D33xBootSlot *slot,
                           size_t length, size_t offset, void *target,
                           size_t size)
{
    const ArtInChipNandPageTable *table = slot->table;
    uint8_t *page = (uint8_t *)IMAGE_BUFFER_ADDR;
    uint8_t *out = target;

    if (offset > length || size > length - offset) {
        return false;
    }
    if (slot->source == BOOT_SDMC0) {
        return length <= D33X_SPL_SLOT_BYTES &&
               d33x_mmc_read(slot->offset + offset, target, size);
    }
    if (slot->source == BOOT_SPI0_NOR) {
        return length <= D33X_SPL_SLOT_BYTES &&
               nor_read(slot->offset + offset, target, size);
    }
    if ((length + NAND_PAGE_BYTES - 1) / NAND_PAGE_BYTES !=
        table->page_count - 1) {
        return false;
    }
    while (size) {
        unsigned index = offset / NAND_PAGE_BYTES + 1;
        const ArtInChipNandPageEntry *item =
            &table->entries[index % AICP_ENTRY_COUNT];
        bool second = index >= AICP_ENTRY_COUNT;
        uint32_t row = second ? item->second : item->first;
        uint32_t expected = second ? item->second_checksum :
                                     item->first_checksum;
        size_t column = offset % NAND_PAGE_BYTES;
        size_t used = length - (index - 1) * NAND_PAGE_BYTES;
        size_t count = NAND_PAGE_BYTES - column;

        if (row == table->entries[0].first || !nand_read_page(row, page)) {
            return false;
        }
        if (used > NAND_PAGE_BYTES) {
            used = NAND_PAGE_BYTES;
        }
        if (checksum(page, used) + expected != UINT32_MAX &&
            checksum(page, NAND_PAGE_BYTES) + expected != UINT32_MAX) {
            return false;
        }
        if (count > size) {
            count = size;
        }
        for (size_t byte = 0; byte < count; byte++) {
            out[byte] = page[column + byte];
        }
        out += count;
        offset += count;
        size -= count;
    }
    return true;
}

static bool d33x_read_resource(const D33xBootSlot *slot,
                              size_t length, size_t offset, size_t size,
                              size_t capacity, uint32_t *resource,
                              uint32_t magic)
{
    return size > AUX_HEADER_LEN && size <= capacity && !(size & 3) &&
           d33x_read_image(slot, length, offset, resource, size) &&
           resource[0] == magic && resource[2] == BOOT_HEADER_VERSION &&
           resource[3] == size && checksum(resource, size) == UINT32_MAX;
}

static void d33x_boot(uint32_t boot_source)
{
    bool mmc = boot_source == BOOT_SDMC0;
    bool nor = boot_source == BOOT_SPI0_NOR;
    ArtInChipNandPageTable *table = boot_source == BOOT_SPI0_NAND ?
                           (ArtInChipNandPageTable *)PAGE_TABLE_ADDR : NULL;
    D33xBootSlot slot = { .source = boot_source, .table = table };
    ImageHeader header;
    uint32_t *pbp = (uint32_t *)(PBP_ENTRY - AUX_HEADER_LEN);
    uint32_t *private = (uint32_t *)PRIVATE_ADDR;
    void (*init_ddr)(uint32_t, void *) = (void *)PBP_ENTRY;
    ImageHeader *image;
    uint32_t board_mb = MMIO32(D33X_ROM_BOARD_ADDR) == D33X_ROM_BOARD_MAGIC ?
                        MMIO32(D33X_ROM_BOARD_ADDR + 4) : D33X_DEMO132_DDR_MIB;
    uint32_t ddr_mb;
    uintptr_t board_end;
    uintptr_t ddr_end;

    if (!board_mb || board_mb > D33X_DDR_MAX_MIB) {
        boot_print("D33x boot ROM: invalid board DDR configuration\r\n");
        return;
    }
    board_end = PSRAM_BASE + board_mb * DDR_MB_BYTES;

    MMIO32(CMU_PLL_FRA0) |= 1U << 16;
    MMIO32(CMU_PLL_FRA0_STATUS) = 0x0c;
    if (!wait_bit(CMU_PLL_FRA0_STATUS, 0x10, true)) {
        boot_print(mmc ? "D33x boot ROM: MMC PLL did not lock\r\n" :
                         "D33x boot ROM: QSPI PLL did not lock\r\n");
        return;
    }
    MMIO32(CMU_PLL_FRA0) |= 1U << 18;
    if (mmc) {
        if (!d33x_mmc_init()) {
            boot_print("D33x boot ROM: unreadable MMC SPL header\r\n");
            return;
        }
    } else {
        MMIO32(CMU_QSPI0) = 0x01230007;
        MMIO32(QSPI_CFG) = 0x83;
    }
read_slot:
    if (table) {
        if (!nand_read_table(table)) {
            boot_print("D33x boot ROM: invalid NAND page table\r\n");
            return;
        }
        if (!nand_cache_page(table->entries[1].first) ||
            !nand_read_cache(0, &header, sizeof(header))) {
            boot_print("D33x boot ROM: unreadable SPL header\r\n");
            return;
        }
    } else if (!d33x_read_image(&slot, sizeof(header), 0, &header,
                                sizeof(header))) {
        boot_print(mmc ? "D33x boot ROM: unreadable MMC SPL header\r\n" :
                         "D33x boot ROM: unreadable NOR SPL header\r\n");
        goto invalid_slot;
    }
    if (header.magic != BOOT_MAGIC || header.version != BOOT_HEADER_VERSION ||
        header.signature || header.encryption || header.loader_offset ||
        header.image_len < BOOT_HEADER_BYTES || (header.image_len & 3) ||
        header.load_address < PSRAM_BASE || header.load_address >= board_end ||
        header.image_len > board_end - header.load_address ||
        header.pbp_offset < BOOT_HEADER_BYTES ||
        header.pbp_offset > header.image_len ||
        header.pbp_len > header.image_len - header.pbp_offset ||
        header.private_offset < header.pbp_offset + header.pbp_len ||
        !d33x_read_resource(&slot, header.image_len,
                            header.pbp_offset, header.pbp_len, 0x8400, pbp,
                            PBP_MAGIC) ||
        !d33x_read_resource(&slot, header.image_len,
                            header.private_offset, header.private_len, 0x800,
                            private, PRIVATE_MAGIC)) {
        boot_print("D33x boot ROM: invalid PBP2 or private data\r\n");
        goto invalid_slot;
    }
    MMIO32(WRI_BOOT_INFO) = boot_source & 0xf;
    MMIO32(WRI_DDR_SIZE) = 0;
    if (mmc) {
        boot_print("D33x boot ROM: MMC PBP2\r\n");
    } else {
        boot_print(nor ? "D33x boot ROM: SPI NOR PBP2\r\n" :
                         "D33x boot ROM: SPI NAND PBP2\r\n");
    }
    asm volatile ("fence.i" : : : "memory");
    init_ddr(boot_source, private);

    ddr_mb = MMIO32(WRI_DDR_SIZE);
    if (!ddr_mb || ddr_mb > board_mb) {
        boot_print("D33x boot ROM: PBP2 did not report a usable DDR size\r\n");
        return;
    }
    ddr_end = PSRAM_BASE + ddr_mb * DDR_MB_BYTES;
    image = (ImageHeader *)(uintptr_t)header.load_address;
    if (header.load_address >= ddr_end ||
        header.image_len > ddr_end - header.load_address ||
        !d33x_read_image(&slot, header.image_len, 0, image,
                         header.image_len) ||
        !spl_valid(image, header.image_len, ddr_end) ||
        image->load_address != (uintptr_t)image) {
        if (mmc) {
            boot_print("D33x boot ROM: invalid MMC SPL\r\n");
        } else {
            boot_print(nor ? "D33x boot ROM: invalid NOR SPL\r\n" :
                             "D33x boot ROM: invalid NAND SPL\r\n");
        }
        goto invalid_slot;
    }
    start_spl(image, boot_source | ((slot.offset != 0) <<
                                   D33X_BOOT_IMAGE_ID_SHIFT));
    return;

invalid_slot:
    if (!table && !slot.offset) {
        slot.offset = D33X_SPL_SLOT_BYTES;
        boot_print("D33x boot ROM: trying backup SPL\r\n");
        goto read_slot;
    }
}
#elif defined(ARTINCHIP_ROM_D21X)
static void d21x_print_hex(uintptr_t value)
{
    for (int shift = sizeof(value) * 8 - 4; shift >= 0; shift -= 4) {
        uint8_t digit = (value >> shift) & 15;

        MMIO32(UART0) = digit < 10 ? '0' + digit : 'a' + digit - 10;
    }
}

void d21x_report_trap(uintptr_t cause, uintptr_t pc)
{
    boot_print("D21x boot ROM trap: mcause=");
    d21x_print_hex(cause);
    boot_print(" mepc=");
    d21x_print_hex(pc);
    boot_print("\r\n");
}

void d21x_report_clock_query(void)
{
    boot_print("D21x boot ROM: unresolved PBP clock query at 0x5ea\r\n");
}

int d21x_verify_magic(const uint8_t *bytes, uint32_t magic)
{
    for (unsigned index = 0; index < sizeof(magic); index++) {
        if (bytes[index] != (uint8_t)magic) {
            return -1;
        }
        magic >>= 8;
    }
    return 0;
}

static bool d21x_good_block(uint32_t row)
{
    uint8_t marker;

    return nand_cache_page(row & ~(NAND_PAGES_PER_BLOCK - 1U)) &&
           nand_read_cache(NAND_PAGE_BYTES, &marker, 1) && marker == 0xff;
}

static bool d21x_outer_header_valid(const ImageHeader *image, uint32_t capacity)
{
    if (image->image_len < BOOT_HEADER_BYTES || (image->image_len & 3) ||
        image->image_len > capacity) {
        return false;
    }
    return !image->loader_offset ||
           (!image->firmware_len && image->loader_offset >= image->image_len &&
            !(image->loader_offset & 3) &&
            image->loader_offset <= capacity - BOOT_HEADER_BYTES);
}

static bool d21x_boot(void)
{
    ArtInChipNandPageTable *table = (void *)D21X_TABLE;
#ifdef ARTINCHIP_D21X_RUN_PBP
    uint8_t *buffer = (void *)D21X_IMAGE;
    const uint32_t *program;
    void (*entry)(uint32_t, void *, uint32_t);
#else
    uint8_t *buffer = (void *)D21X_SPL_BUFFER;
    const ImageHeader *spl;
#endif
    ImageHeader *image = (void *)buffer;
    uint32_t length = NAND_PAGE_BYTES;
    uint32_t last_block = 0;
    uint32_t available;

    if (!d21x_good_block(0) || !nand_read_page(0, table) ||
        !nand_table_valid(table) || table->entries[0].first != 0) {
        return false;
    }
    available = (table->page_count - 1) * NAND_PAGE_BYTES;
    for (uint32_t offset = 0; offset < length; offset += NAND_PAGE_BYTES) {
        uint32_t index = offset / NAND_PAGE_BYTES + 1;
        uint32_t used = NAND_PAGE_BYTES;
        uint8_t *page = buffer + offset;
        const ArtInChipNandPageEntry *slot =
            &table->entries[index % AICP_ENTRY_COUNT];
        bool second = index >= AICP_ENTRY_COUNT;
        uint32_t row = second ? slot->second : slot->first;
        uint32_t expected = second ? slot->second_checksum :
                                     slot->first_checksum;
        uint32_t block = row / NAND_PAGES_PER_BLOCK;

        if (index >= table->page_count || !row ||
            (block != last_block && !d21x_good_block(row)) ||
            !nand_read_page(row, page)) {
            return false;
        }
        last_block = block;
        if (!offset) {
            if (!d21x_outer_header_valid(image, available)) {
                return false;
            }
#ifdef ARTINCHIP_D21X_RUN_PBP
            length = image->image_len;
            if (length > D21X_IMAGE_MAX || !image->loader_offset) {
                return false;
            }
#else
            length = available;
#endif
        }
        if (index + 1 == table->page_count) {
            const ImageHeader *inner;
            uint32_t loaded = offset + NAND_PAGE_BYTES;
            uint32_t capacity;

            if (image->loader_offset > loaded - BOOT_HEADER_BYTES) {
                return false;
            }
            inner = (void *)(buffer + image->loader_offset);
            capacity = loaded - image->loader_offset;
            if (!image_valid(inner, capacity) || capacity - inner->image_len >=
                NAND_PAGE_BYTES) {
                return false;
            }
            used -= capacity - inner->image_len;
        }
        if (~checksum(page, used) != expected) {
            return false;
        }
    }
    if (!image_valid(image, length)) {
        return false;
    }
#ifdef ARTINCHIP_D21X_RUN_PBP
    length = image->image_len;
    if (image->pbp_offset < BOOT_HEADER_BYTES ||
        image->pbp_offset > length || (image->pbp_offset & 15) ||
        image->pbp_len <= D21X_PBP_HEADER_BYTES || (image->pbp_len & 3) ||
        image->pbp_len > length - image->pbp_offset ||
        (image->private_len &&
         (image->private_offset < image->pbp_offset + image->pbp_len ||
          image->private_offset > length ||
          image->private_len > length - image->private_offset))) {
        return false;
    }
    program = (void *)(buffer + image->pbp_offset);
    if (program[0] != D21X_PBP_MAGIC || program[2] != BOOT_HEADER_VERSION ||
        checksum(program, image->pbp_len) != UINT32_MAX) {
        return false;
    }
    MMIO32(D21X_CMU_SID) = 0x1100;
    boot_print("D21x boot ROM: SPI NAND PBP\r\n");
    asm volatile ("fence.i" : : : "memory");
    entry = (void *)(buffer + image->pbp_offset + D21X_PBP_HEADER_BYTES);
    entry(BOOT_SPI0_NAND, image->private_len ? buffer + image->private_offset :
                                               NULL, image->private_len);
#else
    spl = (void *)(buffer + image->loader_offset);
    if (!spl_valid(spl, length - image->loader_offset, D21X_SPL_BUFFER)) {
        return false;
    }
    start_spl(spl, BOOT_SPI0_NAND);
#endif
    return true;
}
#elif defined(ARTINCHIP_ROM_D13X)
unsigned d13x_pbp_spi_index(void)
{
    return MMIO32(D13X_ROM_SPI_INDEX);
}

bool d13x_pbp_spi_encryption(void)
{
    return MMIO32(D13X_ROM_CAPABILITIES) & D13X_ROM_SPI_ENCRYPTION;
}

bool d13x_pbp_use_checksum(void)
{
    return MMIO32(D13X_ROM_CAPABILITIES) & D13X_ROM_CHECKSUM;
}

bool d13x_pbp_use_md5(void)
{
    return MMIO32(D13X_ROM_CAPABILITIES) & D13X_ROM_MD5;
}

bool d13x_pbp_secure_boot(void)
{
    return MMIO32(D13X_ROM_CAPABILITIES) & D13X_ROM_SECURE_BOOT;
}

bool d13x_pbp_encrypted_boot(void)
{
    return MMIO32(D13X_ROM_CAPABILITIES) & D13X_ROM_ENCRYPTED_BOOT;
}

static uint32_t d13x_psram_end(void)
{
    return MMIO32(D13X_ROM_PSRAM_END) == D13X_PSRAM_16M_END ?
           D13X_PSRAM_16M_END : PSRAM_END;
}
#endif

#if defined(ARTINCHIP_ROM_D13X) || defined(ARTINCHIP_ROM_D12X)
int artinchip_pbp_check_header(const ImageHeader *image, uint32_t magic)
{
    uint32_t load = image->load_address;
#ifdef ARTINCHIP_ROM_D13X
    uint32_t end = d13x_psram_end();
#else
    uint32_t end = PSRAM_END;
#endif
    size_t image_length = image->image_len;
    size_t firmware_length = image->firmware_len;
    size_t padded_length = (image_length + NAND_PAGE_BYTES - 1) &
                          ~(NAND_PAGE_BYTES - 1);

    if (image->magic != magic || image->version != BOOT_HEADER_VERSION ||
        image->signature || image->encryption ||
        image_length < BOOT_HEADER_BYTES || (image_length & 3) ||
        image->private_offset > image_length ||
        image->private_len > image_length - image->private_offset ||
        ((image->private_len | image->private_offset | load) & 3)) {
        return -1;
    }
    if (!firmware_length) {
        return load || image->entry_point || image->loader_offset < image_length ||
               image->loader_offset > NOR_SPL_PART_BYTES - BOOT_HEADER_BYTES ||
               (image->loader_offset & 3);
    }
    return load < PSRAM_BASE || load >= end ||
           image_length > end - load || padded_length > end - load ||
           firmware_length > image_length - BOOT_HEADER_BYTES ||
           image->entry_point < load + BOOT_HEADER_BYTES ||
           image->entry_point >= load + BOOT_HEADER_BYTES + firmware_length ||
           (image->entry_point & 1) || image->private_len > load - PSRAM_BASE;
}

uint32_t artinchip_pbp_checksum(const void *data, size_t length)
{
    return checksum(data, length);
}

int artinchip_pbp_init_dma(void)
{
    MMIO32(CMU_DMA) |= CMU_DMA_ENABLE;
    return (MMIO32(CMU_DMA) & CMU_DMA_ENABLE) != CMU_DMA_ENABLE;
}

static uintptr_t dma_channel(unsigned index)
{
    return DMA_CHANNEL_BASE + index * DMA_CHANNEL_STRIDE;
}

int artinchip_pbp_alloc_dma(void)
{
    for (unsigned index = 0; index < DMA_CHANNEL_COUNT; index++) {
        if (!MMIO32(dma_channel(index) + DMA_ENABLE)) {
            MMIO32(ROM_DMA_CHANNEL) = index;
            return index;
        }
    }
    return -1;
}

void artinchip_pbp_release_dma(void)
{
    unsigned index = MMIO32(ROM_DMA_CHANNEL);

    if (index < DMA_CHANNEL_COUNT) {
        MMIO32(dma_channel(index) + DMA_ENABLE) = 0;
        MMIO32(DMA_IRQ_STATUS) = 0xfU << (4 * index);
        MMIO32(ROM_DMA_CHANNEL) = UINT32_MAX;
    }
}

int artinchip_pbp_submit_dma(unsigned index, const uint32_t *descriptor)
{
    uintptr_t channel;

    if (index >= DMA_CHANNEL_COUNT || index != MMIO32(ROM_DMA_CHANNEL) ||
        descriptor[1] != QSPI_RXD) {
        return -1;
    }
    channel = dma_channel(index);
    MMIO32(DMA_IRQ_STATUS) = 0xfU << (4 * index);
    MMIO32(channel + DMA_PAUSE) = 0;
    MMIO32(channel + DMA_MODE) = DMA_SRC_REQUEST;
    MMIO32(channel + DMA_TASK) = (uintptr_t)descriptor;
    asm volatile ("fence w,o" : : : "memory");
    MMIO32(channel + DMA_ENABLE) = 1;
    return 0;
}

bool artinchip_pbp_poll_dma(unsigned index)
{
    return index < DMA_CHANNEL_COUNT &&
           (MMIO32(DMA_IRQ_STATUS) >> (4 * index) &
            (DMA_CHAIN_DONE | DMA_ERROR)) == DMA_CHAIN_DONE;
}
#endif

#ifdef ARTINCHIP_ROM_D13X
void d13x_pbp_nor_prepare(uint32_t address, unsigned command, size_t length)
{
    MMIO32(D13X_ROM_NOR_ERROR) = d13x_pbp_spi_encryption() || command != 5 ||
                               address >= NOR_SPL_PART_BYTES ||
                               length > NOR_SPL_PART_BYTES - address;
}

void d13x_pbp_nor_finish(void)
{
    MMIO32(D13X_ROM_NOR_ERROR) = 0;
}

bool d13x_pbp_nor_failed(void)
{
    return MMIO32(D13X_ROM_NOR_ERROR) || (MMIO32(QSPI_TCFG) & QSPI_START);
}

int d13x_pbp_read_nand(uint32_t page, void *buffer, size_t length)
{
    uintptr_t address = (uintptr_t)buffer;
    uint32_t end = d13x_psram_end();

    if (page >= NAND_PAGE_COUNT || !length || length > NAND_PAGE_BYTES ||
        (address != D13X_NAND_SCRATCH &&
         (address < PSRAM_BASE || address >= end || length > end - address))) {
        return -1;
    }
    return !(nand_cache_page(page) && nand_read_cache(0, buffer, length));
}

static void d13x_run_pbp(const ImageHeader *image, uint32_t boot_source)
{
    uint8_t *destination = (uint8_t *)(D13X_PBP_ENTRY - D13X_PBP_HEADER_SIZE);
    void (*entry)(uint32_t, const void *) = (void *)D13X_PBP_ENTRY;
    const uint8_t *source = (const uint8_t *)image;
    uint32_t offset = image->pbp_offset;
    uint32_t length = image->pbp_len;
    uint32_t private_offset = image->private_offset;
    const uint32_t *private;

    if (offset < BOOT_HEADER_BYTES || offset > image->image_len ||
        length <= D13X_PBP_HEADER_SIZE || length > image->image_len - offset ||
        length > D13X_PBP_BUFFER - (uintptr_t)destination ||
        private_offset < offset + length || private_offset > image->image_len ||
        private_offset >= 0x10000 ||
        image->private_len > image->image_len - private_offset ||
        ((offset | length | private_offset | image->private_len) & 3) ||
        *(const uint32_t *)(source + offset) != D13X_PBP_MAGIC ||
        checksum(source + offset, length) != UINT32_MAX) {
        boot_print("Demo88 boot ROM: invalid PBP resources\r\n");
        return;
    }
    private = (const uint32_t *)(source + private_offset);
    if (!pbp_private_valid(private, image->private_len)) {
        boot_print("Demo88 boot ROM: invalid PBP resources\r\n");
        return;
    }

    for (size_t index = 0; index < length; index++) {
        destination[index] = source[offset + index];
    }
    MMIO32(ROM_DMA_CHANNEL) = UINT32_MAX;
    MMIO32(D13X_ROM_SPI_INDEX) = ((boot_source >> 4) & 0xf) - 4;
    MMIO32(D13X_ROM_CAPABILITIES) = D13X_ROM_CHECKSUM;
    MMIO32(D13X_ROM_NOR_ERROR) = 0;
    boot_print(boot_source == BOOT_SPI0_NOR ?
               "Demo88 boot ROM: SPI NOR PBP\r\n" :
               "Demo88 boot ROM: SPI NAND PBP\r\n");
    asm volatile ("fence.i" : : : "memory");
    entry(boot_source, private);
    if ((MMIO32(D13X_XSPI_CONTROL) & D13X_XSPI_XIP_ENABLED) !=
        D13X_XSPI_XIP_ENABLED) {
        boot_print("Demo88 boot ROM: PSRAM XIP is disabled\r\n");
    } else {
        boot_print("Demo88 boot ROM: PBP returned\r\n");
    }
}
static void nand_load_spl(const uint8_t *buffer, size_t length,
                          uint32_t last_checksum)
{
    const ImageHeader *pbp = (const ImageHeader *)buffer;
    const ImageHeader *spl;
    size_t final_page = length - NAND_PAGE_BYTES;
    size_t image_end;

    if (!image_valid(pbp, length) || pbp->firmware_len ||
        pbp->loader_offset < pbp->image_len || pbp->loader_offset > length ||
        (pbp->loader_offset & 3)) {
        boot_print("Demo88 boot ROM: invalid PBP header\r\n");
        return;
    }

    spl = (const ImageHeader *)(buffer + pbp->loader_offset);
    if (!spl_valid(spl, length - pbp->loader_offset, d13x_psram_end())) {
        boot_print("Demo88 boot ROM: invalid SPL image\r\n");
        return;
    }

    image_end = pbp->loader_offset + spl->image_len;
    if (image_end <= final_page ||
        (checksum(buffer + final_page, NAND_PAGE_BYTES) + last_checksum !=
             UINT32_MAX &&
         checksum(buffer + final_page, image_end - final_page) +
             last_checksum != UINT32_MAX)) {
        boot_print("Demo88 boot ROM: invalid NAND image tail\r\n");
        return;
    }

    start_spl(spl, BOOT_SPI0_NAND);
}

static void nand_boot(uint8_t *buffer, bool run_pbp)
{
    ArtInChipNandPageTable *table = (ArtInChipNandPageTable *)PAGE_TABLE_ADDR;
    const ImageHeader *pbp = (const ImageHeader *)buffer;
    uint32_t last_checksum = 0;

    if (!nand_read_table(table) ||
        table->magic != AICP_TABLE_MAGIC ||
        table->page_bytes != NAND_PAGE_BYTES ||
        table->pages_per_block != NAND_PAGES_PER_BLOCK ||
        table->planes != 1 || table->page_count < 2 ||
        table->page_count > 2 * AICP_ENTRY_COUNT ||
        checksum(table, NAND_PAGE_BYTES) != UINT32_MAX) {
        boot_print("Demo88 boot ROM: invalid NAND page table\r\n");
        return;
    }

    for (unsigned index = 1; index < table->page_count; index++) {
        const ArtInChipNandPageEntry *item =
            &table->entries[index % AICP_ENTRY_COUNT];
        bool second = index >= AICP_ENTRY_COUNT;
        uint32_t page = second ? item->second : item->first;
        uint32_t expected = second ? item->second_checksum :
                                     item->first_checksum;
        uint8_t *data = buffer + (index - 1) * NAND_PAGE_BYTES;

        if (page == table->entries[0].first || !nand_read_page(page, data)) {
            boot_print("Demo88 boot ROM: unreadable NAND image page\r\n");
            return;
        }
        if (index + 1 == table->page_count) {
            last_checksum = expected;
        } else if (checksum(data, NAND_PAGE_BYTES) + expected != UINT32_MAX) {
            boot_print("Demo88 boot ROM: invalid NAND image page\r\n");
            return;
        }
        if (run_pbp && pbp->image_len <= index * NAND_PAGE_BYTES) {
            if (!image_valid(pbp, index * NAND_PAGE_BYTES) || pbp->firmware_len ||
                pbp->loader_offset < pbp->image_len ||
                pbp->loader_offset > (table->page_count - 1) * NAND_PAGE_BYTES -
                                     BOOT_HEADER_BYTES ||
                (pbp->loader_offset & 3)) {
                boot_print("Demo88 boot ROM: invalid PBP header\r\n");
                return;
            }
            d13x_run_pbp(pbp, BOOT_SPI0_NAND);
            return;
        }
    }
    if (run_pbp) {
        boot_print("Demo88 boot ROM: invalid PBP header\r\n");
        return;
    }
    nand_load_spl(buffer, (table->page_count - 1) * NAND_PAGE_BYTES,
                  last_checksum);
}
#endif

#if defined(ARTINCHIP_ROM_D13X) || defined(ARTINCHIP_ROM_D12X)
static bool nor_read_image(uint32_t offset, uint8_t *buffer, size_t limit)
{
    const ImageHeader *image = (const ImageHeader *)buffer;
    size_t length;

    if (limit < BOOT_HEADER_BYTES ||
        !nor_read(offset, buffer, BOOT_HEADER_BYTES)) {
        return false;
    }
    length = image->image_len;
    if (image->magic != BOOT_MAGIC || length < BOOT_HEADER_BYTES ||
        length > limit) {
        return false;
    }
    return length == BOOT_HEADER_BYTES ||
           nor_read(offset + BOOT_HEADER_BYTES, buffer + BOOT_HEADER_BYTES,
                    length - BOOT_HEADER_BYTES);
}

static bool nor_pbp_header_valid(const ImageHeader *image, size_t limit)
{
    return image_valid(image, limit) && !image->firmware_len &&
           image->loader_offset >= image->image_len &&
           image->loader_offset <= NOR_SPL_PART_BYTES - BOOT_HEADER_BYTES &&
           !(image->loader_offset & 3);
}

#ifdef ARTINCHIP_ROM_D12X
void d12x_pbp_nor_prepare(uint32_t address, unsigned command, size_t length)
{
    MMIO32(D12X_ROM_NOR_ERROR) = command != 5 || address >= NOR_SPL_PART_BYTES ||
                               length > NOR_SPL_PART_BYTES - address;
}

void d12x_pbp_nor_finish(void)
{
    MMIO32(D12X_ROM_NOR_ERROR) = 0;
}

bool d12x_pbp_nor_failed(void)
{
    return MMIO32(D12X_ROM_NOR_ERROR) || (MMIO32(QSPI_TCFG) & QSPI_START);
}

static bool d12x_load_pbp(uint32_t slot)
{
    uint8_t *buffer = (uint8_t *)D12X_PBP_STAGING;
    uint8_t *destination = (uint8_t *)(D12X_PBP_ENTRY - D12X_PBP_HEADER_SIZE);
    uint8_t *private = (uint8_t *)D12X_PBP_PRIVATE;
    const ImageHeader *image = (const ImageHeader *)buffer;
    const size_t limit = D12X_PBP_LIMIT - D12X_PBP_STAGING;
    uint32_t offset, length, private_offset, private_len;

    if (!nor_read_image(slot, buffer, limit) ||
        !nor_pbp_header_valid(image, limit) ||
        image->loader_offset > NOR_SPL_PART_BYTES - slot - BOOT_HEADER_BYTES) {
        boot_print(NOR_ROM_NAME " boot ROM: invalid PBP header\r\n");
        return false;
    }

    offset = image->pbp_offset;
    length = image->pbp_len;
    private_offset = image->private_offset;
    private_len = image->private_len;
    if (offset < BOOT_HEADER_BYTES || offset > image->image_len ||
        offset > D12X_PBP_ENTRY - D12X_PBP_HEADER_SIZE - D12X_PBP_STAGING ||
        length <= D12X_PBP_HEADER_SIZE || length > image->image_len - offset ||
        length > D12X_PBP_LIMIT - (uintptr_t)destination ||
        private_offset < offset + length || private_offset > image->image_len ||
        private_len > image->image_len - private_offset ||
        private_len > D12X_PRIVATE_LIMIT - D12X_PBP_PRIVATE -
                      BOOT_HEADER_BYTES ||
        ((offset | length | private_offset | private_len) & 3) ||
        *(const uint32_t *)(buffer + offset) != D12X_PBP_MAGIC ||
        checksum(buffer + offset, length) != UINT32_MAX ||
        !pbp_private_valid((const uint32_t *)(buffer + private_offset),
                          private_len)) {
        boot_print(NOR_ROM_NAME " boot ROM: invalid PBP resources\r\n");
        return false;
    }

    for (size_t index = length; index > 0; index--) {
        destination[index - 1] = buffer[offset + index - 1];
    }
    if (!nor_read(slot + private_offset, private, private_len)) {
        boot_print(NOR_ROM_NAME " boot ROM: cannot read PBP private data\r\n");
        return false;
    }
    for (size_t index = 0; index < BOOT_HEADER_BYTES; index++) {
        private[private_len + index] = buffer[index];
    }
    return true;
}

static void d12x_run_pbp(void)
{
    void (*entry)(uint32_t, const void *) = (void *)D12X_PBP_ENTRY;
    uint32_t source = BOOT_SPI0_NOR;

    if (!d12x_load_pbp(0)) {
        boot_print(NOR_ROM_NAME " boot ROM: trying backup NOR PBP\r\n");
        if (!d12x_load_pbp(D12X_NOR_BACKUP_OFFSET)) {
            return;
        }
        source |= 1U << D12X_BOOT_IMAGE_ID_SHIFT;
    }

    MMIO32(D12X_DMA_DESCRIPTOR) = 0;
    MMIO32(ROM_DMA_CHANNEL) = UINT32_MAX;
    MMIO32(D12X_ROM_NOR_ERROR) = 0;
    boot_print(NOR_ROM_NAME " boot ROM: SPI NOR PBP\r\n");
    asm volatile ("fence.i" : : : "memory");
    entry(source, (const void *)D12X_PBP_PRIVATE);
    boot_print(NOR_ROM_NAME " boot ROM: PBP returned\r\n");
}
#endif

static void nor_boot(uint8_t *buffer, bool run_pbp, uintptr_t memory_end)
{
    const ImageHeader *image = (const ImageHeader *)buffer;
    uint32_t offset;

    if (!nor_read_image(0, buffer, NOR_SPL_PART_BYTES) ||
        !nor_pbp_header_valid(image, NOR_SPL_PART_BYTES)) {
        boot_print(NOR_ROM_NAME " boot ROM: invalid PBP header\r\n");
        return;
    }

#ifdef ARTINCHIP_ROM_D13X
    if (run_pbp) {
        d13x_run_pbp(image, BOOT_SPI0_NOR);
        return;
    }
#endif
    offset = image->loader_offset;
    if (!nor_read_image(offset, buffer, NOR_SPL_PART_BYTES - offset) ||
        !spl_valid(image, NOR_SPL_PART_BYTES - offset, memory_end)) {
        boot_print(NOR_ROM_NAME " boot ROM: invalid SPL image\r\n");
        return;
    }
    start_spl(image, BOOT_SPI0_NOR);
}

#endif

void artinchip_boot(void)
{
#if defined(ARTINCHIP_ROM_D33X)
    d33x_boot(ARTINCHIP_BOOT_MMC ? BOOT_SDMC0 :
              ARTINCHIP_BOOT_NOR ? BOOT_SPI0_NOR : BOOT_SPI0_NAND);
#elif defined(ARTINCHIP_ROM_D21X)
    MMIO32(CMU_QSPI0) = 0x3100;
    MMIO32(QSPI_CFG) = 0x83;
    if (!d21x_boot()) {
        boot_print("D21x boot ROM: invalid NAND boot image\r\n");
    }
#elif defined(ARTINCHIP_ROM_D12P)
    ImageHeader *header = (ImageHeader *)IMAGE_BUFFER_ADDR;
    uint32_t *private = (uint32_t *)PRIVATE_ADDR;
    uint32_t *pbp = (uint32_t *)(PBP_ENTRY - AUX_HEADER_LEN);
    ImageHeader *spl;
    void (*init_psram)(uint32_t, void *) =
        (void (*)(uint32_t, void *))PBP_ENTRY;

    MMIO32(CMU_GTC) = 0x1100000;
    MMIO32(GTC_CONTROL) = 1;
    MMIO32(CMU_QSPI0) = 0x1630000;
    MMIO32(QSPI_CFG) = 0x83;
    if (!nor_read(0, header, BOOT_HEADER_BYTES) ||
        header->magic != BOOT_MAGIC || header->version != BOOT_HEADER_VERSION ||
        header->signature || header->encryption ||
        header->image_len < BOOT_HEADER_BYTES ||
        header->image_len > NOR_SPL_PART_BYTES ||
        !header->firmware_len ||
        header->firmware_len > header->image_len - BOOT_HEADER_BYTES ||
        header->pbp_len <= AUX_HEADER_LEN || header->pbp_len > 0x4800 ||
        header->private_len <= AUX_HEADER_LEN || header->private_len > 0x800 ||
        header->pbp_offset < BOOT_HEADER_BYTES + header->firmware_len ||
        header->pbp_offset > header->image_len ||
        header->pbp_len > header->image_len - header->pbp_offset ||
        header->private_offset < header->pbp_offset + header->pbp_len ||
        header->private_offset > header->image_len ||
        header->private_len > header->image_len - header->private_offset ||
        ((header->image_len | header->private_len | header->pbp_len |
          header->private_offset | header->pbp_offset) & 3) ||
        !nor_read(header->pbp_offset, pbp, header->pbp_len) ||
        !nor_read(header->private_offset, private, header->private_len) ||
        pbp[0] != PBP_MAGIC || pbp[2] != BOOT_HEADER_VERSION ||
        pbp[3] != header->pbp_len ||
        checksum(pbp, header->pbp_len) != UINT32_MAX ||
        private[0] != PRIVATE_MAGIC || private[2] != BOOT_HEADER_VERSION ||
        private[3] != header->private_len ||
        checksum(private, header->private_len) != UINT32_MAX) {
        boot_print("D126 boot ROM: invalid NOR boot resources\r\n");
        return;
    }
    boot_print("D126 boot ROM: SPI NOR PBP2\r\n");
    asm volatile ("fence.i" : : : "memory");
    init_psram(BOOT_SPI0_NOR, private);
    if ((MMIO32(XSPI_CONTROL) & XSPI_XIP_ENABLED) != XSPI_XIP_ENABLED) {
        boot_print("D126 boot ROM: PSRAM XIP is disabled\r\n");
        return;
    }

    if (header->load_address < PSRAM_BASE ||
        header->load_address >= PSRAM_END ||
        (header->load_address & 3) ||
        header->image_len > PSRAM_END - header->load_address) {
        boot_print("D126 boot ROM: invalid SPL load address\r\n");
        return;
    }
    spl = (ImageHeader *)header->load_address;
    if (!nor_read(0, spl, header->image_len) ||
        !spl_valid(spl, header->image_len, PSRAM_END) ||
        spl->load_address != (uintptr_t)spl) {
        boot_print("D126 boot ROM: invalid SPL image\r\n");
        return;
    }
    start_spl(spl, BOOT_SPI0_NOR);
#elif defined(ARTINCHIP_ROM_D12X)
    uintptr_t buffer = PSRAM_END - NOR_SPL_PART_BYTES;

    MMIO32(CMU_QSPI0) = 0x3100;
    MMIO32(QSPI_CFG) = 0x83;
    if (MMIO32(D12X_ROM_RUN_PBP) == 1) {
        d12x_run_pbp();
    } else {
        nor_boot((uint8_t *)buffer, false, buffer);
    }
#else
    bool run_pbp = MMIO32(D13X_ROM_RUN_PBP) == 1;
    uintptr_t buffer_addr = run_pbp ? D13X_PBP_BUFFER : IMAGE_BUFFER_ADDR;
    uint8_t *buffer = (uint8_t *)buffer_addr;

    MMIO32(CMU_QSPI0) = 0x3100;
    MMIO32(QSPI_CFG) = 0x83;
    if (ARTINCHIP_BOOT_NOR) {
        nor_boot(buffer, run_pbp, d13x_psram_end());
    } else {
        nand_boot(buffer, run_pbp);
    }
#endif
}
