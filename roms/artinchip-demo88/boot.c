/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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
#define TABLE_MAGIC 0x50434941
#define BOOT_MAGIC 0x20434941
#define BOOT_HEADER_BYTES 256
#define BOOT_HEADER_VERSION 0x00010001
#define PAGE_TABLE_ENTRIES 101
#define PAGE_TABLE_ADDR 0x30040000
#define IMAGE_BUFFER_ADDR 0x30040800
#define PSRAM_BASE 0x40000000
#if defined(ARTINCHIP_D33X_ROM)
#define PSRAM_END 0x48000000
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
#elif defined(ARTINCHIP_D126_ROM)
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
#else
#define PSRAM_END 0x40800000
#endif
#define NOR_SPL_PART_BYTES (512 * 1024)
#define BOOT_SPI0_NOR 0x44
#define BOOT_SPI0_NAND 0x45

#ifndef DEMO88_BOOT_NOR
#define DEMO88_BOOT_NOR 0
#endif

#define MMIO32(address) (*(volatile uint32_t *)(address))
#define MMIO8(address) (*(volatile uint8_t *)(address))

typedef struct NandPageEntry {
    uint32_t first;
    uint32_t second;
    uint32_t second_checksum;
    uint32_t reserved;
    uint32_t first_checksum;
} NandPageEntry;

typedef struct NandPageTable {
    uint32_t magic;
    uint32_t page_count;
    uint16_t page_bytes;
    uint8_t pages_per_block;
    uint8_t blocks;
    uint8_t planes;
    uint8_t reserved[7];
    NandPageEntry entries[PAGE_TABLE_ENTRIES];
    uint8_t trailer[8];
} NandPageTable;

_Static_assert(sizeof(NandPageTable) == NAND_PAGE_BYTES, "NAND page table layout");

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

static bool spi_wait(uintptr_t address, uint32_t mask, bool nonzero)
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
        if (!spi_wait(QSPI_FSTS, 0xff, true)) {
            return false;
        }
        data[index] = MMIO8(QSPI_RXD);
    }
    return spi_wait(QSPI_TCFG, QSPI_START, false);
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

static bool nand_read_table(NandPageTable *table)
{
    static const uint16_t blocks[] = {
        0, 1, 2, 3, 202, 32, 312, 296, 142,
        136, 392, 526, 452, 708, 810, 552, 906, 674,
    };
    size_t block_count = sizeof(blocks) / sizeof(blocks[0]);
    uint8_t marker[2];

    for (size_t index = 0; index < block_count; index++) {
        uint32_t page = blocks[index] * NAND_PAGES_PER_BLOCK;

        if (!nand_cache_page(page) ||
            !nand_read_cache(NAND_PAGE_BYTES, marker, sizeof(marker))) {
            return false;
        }
        if ((marker[0] == 0xff || marker[0] == 0xac) && marker[1] == 0xff) {
            return nand_read_cache(0, table, NAND_PAGE_BYTES) &&
                   table->entries[0].first == page;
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

static bool image_valid(const ImageHeader *image, size_t available)
{
    return available >= BOOT_HEADER_BYTES && image->magic == BOOT_MAGIC &&
           image->version == BOOT_HEADER_VERSION &&
           !image->signature && !image->encryption &&
           image->image_len >= BOOT_HEADER_BYTES &&
           image->image_len <= available && !(image->image_len & 3) &&
           checksum(image, image->image_len) == UINT32_MAX;
}

static bool spl_valid(const ImageHeader *spl, size_t length)
{
    return image_valid(spl, length) &&
           spl->load_address >= PSRAM_BASE && spl->load_address < PSRAM_END &&
           spl->image_len <= PSRAM_END - spl->load_address &&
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
    void (*entry)(uint32_t, void *);

    for (size_t offset = 0; offset < spl->image_len; offset++) {
        destination[offset] = ((const uint8_t *)spl)[offset];
    }
#if defined(ARTINCHIP_D33X_ROM)
    boot_print("D33x boot ROM: SPI NAND SPL\r\n");
#elif defined(ARTINCHIP_D126_ROM)
    boot_print("D126 boot ROM: SPI NOR SPL\r\n");
#else
    boot_print(boot_source == BOOT_SPI0_NOR ?
               "Demo88 boot ROM: SPI NOR SPL\r\n" :
               "Demo88 boot ROM: SPI NAND SPL\r\n");
#endif
    asm volatile ("fence.i" : : : "memory");
    entry = (void (*)(uint32_t, void *))(uintptr_t)spl->entry_point;
    entry(boot_source, spl->private_len ? destination + spl->private_offset
                                      : NULL);
}

#ifdef ARTINCHIP_D33X_ROM
static bool d33x_read_image(const NandPageTable *table, size_t length,
                           size_t offset, void *target, size_t size)
{
    uint8_t *page = (uint8_t *)IMAGE_BUFFER_ADDR;
    uint8_t *out = target;

    if (offset > length || size > length - offset ||
        (length + NAND_PAGE_BYTES - 1) / NAND_PAGE_BYTES !=
        table->page_count - 1) {
        return false;
    }
    while (size) {
        unsigned index = offset / NAND_PAGE_BYTES + 1;
        const NandPageEntry *item = &table->entries[index % PAGE_TABLE_ENTRIES];
        bool second = index >= PAGE_TABLE_ENTRIES;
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

static bool d33x_read_resource(const NandPageTable *table, size_t length,
                              size_t offset, size_t size, size_t capacity,
                              uint32_t *resource, uint32_t magic)
{
    return size > AUX_HEADER_LEN && size <= capacity && !(size & 3) &&
           d33x_read_image(table, length, offset, resource, size) &&
           resource[0] == magic && resource[2] == BOOT_HEADER_VERSION &&
           resource[3] == size && checksum(resource, size) == UINT32_MAX;
}

static void d33x_nand_boot(void)
{
    NandPageTable *table = (NandPageTable *)PAGE_TABLE_ADDR;
    ImageHeader header;
    uint32_t *pbp = (uint32_t *)(PBP_ENTRY - AUX_HEADER_LEN);
    uint32_t *private = (uint32_t *)PRIVATE_ADDR;
    void (*init_ddr)(uint32_t, void *) = (void *)PBP_ENTRY;
    ImageHeader *image;
    uint32_t ddr_mb;
    uintptr_t ddr_end;

    MMIO32(CMU_PLL_FRA0) |= 1U << 16;
    MMIO32(CMU_PLL_FRA0_STATUS) = 0x0c;
    if (!spi_wait(CMU_PLL_FRA0_STATUS, 0x10, true)) {
        boot_print("D33x boot ROM: QSPI PLL did not lock\r\n");
        return;
    }
    MMIO32(CMU_PLL_FRA0) |= 1U << 18;
    MMIO32(CMU_QSPI0) = 0x01230007;
    MMIO32(QSPI_CFG) = 0x83;
    if (!nand_read_table(table) || table->magic != TABLE_MAGIC ||
        table->page_bytes != NAND_PAGE_BYTES || table->page_count < 2 ||
        table->page_count > 2 * PAGE_TABLE_ENTRIES ||
        checksum(table, NAND_PAGE_BYTES) != UINT32_MAX) {
        boot_print("D33x boot ROM: invalid NAND page table\r\n");
        return;
    }
    if (!nand_cache_page(table->entries[1].first) ||
        !nand_read_cache(0, &header, sizeof(header))) {
        boot_print("D33x boot ROM: unreadable SPL header\r\n");
        return;
    }
    if (header.magic != BOOT_MAGIC || header.version != BOOT_HEADER_VERSION ||
        header.signature || header.encryption || header.loader_offset ||
        header.image_len < BOOT_HEADER_BYTES || (header.image_len & 3) ||
        header.load_address < PSRAM_BASE || header.load_address >= PSRAM_END ||
        header.image_len > PSRAM_END - header.load_address ||
        header.pbp_offset < BOOT_HEADER_BYTES ||
        header.pbp_offset > header.image_len ||
        header.pbp_len > header.image_len - header.pbp_offset ||
        header.private_offset < header.pbp_offset + header.pbp_len ||
        !d33x_read_resource(table, header.image_len, header.pbp_offset,
                            header.pbp_len, 0x8400, pbp, PBP_MAGIC) ||
        !d33x_read_resource(table, header.image_len, header.private_offset,
                            header.private_len, 0x800, private,
                            PRIVATE_MAGIC)) {
        boot_print("D33x boot ROM: invalid PBP2 or private data\r\n");
        return;
    }
    MMIO32(WRI_BOOT_INFO) = BOOT_SPI0_NAND & 0xf;
    MMIO32(WRI_DDR_SIZE) = 0;
    boot_print("D33x boot ROM: SPI NAND PBP2\r\n");
    asm volatile ("fence.i" : : : "memory");
    init_ddr(BOOT_SPI0_NAND, private);

    ddr_mb = MMIO32(WRI_DDR_SIZE);
    if (!ddr_mb || ddr_mb > (PSRAM_END - PSRAM_BASE) / DDR_MB_BYTES) {
        boot_print("D33x boot ROM: PBP2 did not report a usable DDR size\r\n");
        return;
    }
    ddr_end = PSRAM_BASE + ddr_mb * DDR_MB_BYTES;
    image = (ImageHeader *)(uintptr_t)header.load_address;
    if (header.load_address >= ddr_end ||
        header.image_len > ddr_end - header.load_address ||
        !d33x_read_image(table, header.image_len, 0, image, header.image_len) ||
        !spl_valid(image, header.image_len) ||
        image->load_address != (uintptr_t)image) {
        boot_print("D33x boot ROM: invalid NAND SPL\r\n");
        return;
    }
    start_spl(image, BOOT_SPI0_NAND);
}
#else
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
    if (!spl_valid(spl, length - pbp->loader_offset)) {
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

static void nand_boot(void)
{
    NandPageTable *table = (NandPageTable *)PAGE_TABLE_ADDR;
    uint8_t *buffer = (uint8_t *)IMAGE_BUFFER_ADDR;
    uint32_t last_checksum = 0;

    if (!nand_read_table(table) ||
        table->magic != TABLE_MAGIC ||
        table->page_bytes != NAND_PAGE_BYTES ||
        table->pages_per_block != NAND_PAGES_PER_BLOCK ||
        table->planes != 1 || table->page_count < 2 ||
        table->page_count > 2 * PAGE_TABLE_ENTRIES ||
        checksum(table, NAND_PAGE_BYTES) != UINT32_MAX) {
        boot_print("Demo88 boot ROM: invalid NAND page table\r\n");
        return;
    }

    for (unsigned index = 1; index < table->page_count; index++) {
        const NandPageEntry *item = &table->entries[index % PAGE_TABLE_ENTRIES];
        bool second = index >= PAGE_TABLE_ENTRIES;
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
    }
    nand_load_spl(buffer, (table->page_count - 1) * NAND_PAGE_BYTES,
                  last_checksum);
}

static bool nor_read(uint32_t address, void *data, size_t length)
{
    uint32_t command = 0x03 | (address >> 16) << 8 |
                       ((address >> 8) & 0xff) << 16 | (address & 0xff) << 24;

    return spi_transfer(command, 4, data, length);
}

static bool nor_read_image(uint32_t offset, uint8_t *buffer)
{
    const ImageHeader *image = (const ImageHeader *)buffer;
    size_t limit = NOR_SPL_PART_BYTES - offset;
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

static void nor_boot(void)
{
    uint8_t *buffer = (uint8_t *)IMAGE_BUFFER_ADDR;
    const ImageHeader *image = (const ImageHeader *)buffer;
    uint32_t offset;

    if (!nor_read_image(0, buffer) || !image_valid(image, NOR_SPL_PART_BYTES) ||
        image->firmware_len || image->loader_offset < image->image_len ||
        image->loader_offset > NOR_SPL_PART_BYTES - BOOT_HEADER_BYTES ||
        (image->loader_offset & 3)) {
        boot_print("Demo88 boot ROM: invalid PBP header\r\n");
        return;
    }

    offset = image->loader_offset;
    if (!nor_read_image(offset, buffer) ||
        !spl_valid(image, NOR_SPL_PART_BYTES - offset)) {
        boot_print("Demo88 boot ROM: invalid SPL image\r\n");
        return;
    }
    start_spl(image, BOOT_SPI0_NOR);
}

#endif

void demo88_boot(void)
{
#if defined(ARTINCHIP_D33X_ROM)
    d33x_nand_boot();
#elif defined(ARTINCHIP_D126_ROM)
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
        !spl_valid(spl, header->image_len) ||
        spl->load_address != (uintptr_t)spl) {
        boot_print("D126 boot ROM: invalid SPL image\r\n");
        return;
    }
    start_spl(spl, BOOT_SPI0_NOR);
#else
    MMIO32(CMU_QSPI0) = 0x3100;
    MMIO32(QSPI_CFG) = 0x83;
    if (DEMO88_BOOT_NOR) {
        nor_boot();
    } else {
        nand_boot();
    }
#endif
}
