/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "migration/migration-qmp.h"

#define SIFIVE_SPI2 0x10050000
#define MACHINE "-machine sifive_u -m 32M -bios none"
#define NAND "-device w25n01gv,id=nand,bus=spi,cs=1"
#define IMAGE_PAGES 65536
#define DATA_BYTES 2048
#define PAGE_BYTES 2112
#define BUSY 1
#define WEL 2
#define E_FAIL 4
#define P_FAIL 8
#define ECC_CORRECTED 0x10
#define ECC_FAILED 0x20

static void chip_select(QTestState *qts, bool select)
{
    qtest_set_irq_in(qts, "/machine/peripheral/nand", "ssi-gpio-cs", 0,
                     !select);
}

static uint8_t spi_byte(QTestState *qts, uint8_t tx)
{
    uint32_t rx;

    qtest_writel(qts, SIFIVE_SPI2 + 0x48, tx);
    rx = qtest_readl(qts, SIFIVE_SPI2 + 0x4c);
    g_assert_cmphex(rx, <=, UINT8_MAX);
    return rx;
}

static void spi_command(QTestState *qts, const uint8_t *tx, size_t count)
{
    chip_select(qts, true);
    for (size_t index = 0; index < count; index++) {
        spi_byte(qts, tx[index]);
    }
    chip_select(qts, false);
}

#define SEND(qts, ...) spi_command(qts, (const uint8_t[]){ __VA_ARGS__ }, \
                                   sizeof((const uint8_t[]){ __VA_ARGS__ }))

static uint8_t feature(QTestState *qts, uint8_t opcode, uint8_t address)
{
    uint8_t result;

    chip_select(qts, true);
    spi_byte(qts, opcode);
    spi_byte(qts, address);
    result = spi_byte(qts, 0xff);
    chip_select(qts, false);
    return result;
}

static uint8_t status(QTestState *qts)
{
    return feature(qts, 0x0f, 0xc0);
}

static void page_command(QTestState *qts, uint8_t opcode, uint16_t row)
{
    SEND(qts, opcode, 0xa5, row >> 8, row & 0xff);
    qtest_clock_step(qts, 10000000);
    g_assert_cmphex(status(qts) & BUSY, ==, 0);
}

static uint8_t cache_byte(QTestState *qts, uint8_t opcode, uint16_t column)
{
    uint8_t result;

    chip_select(qts, true);
    spi_byte(qts, opcode);
    spi_byte(qts, column >> 8);
    spi_byte(qts, column);
    spi_byte(qts, 0xff);
    if (opcode == 0xeb) {
        spi_byte(qts, 0xff);
    }
    result = spi_byte(qts, 0xff);
    chip_select(qts, false);
    return result;
}

static void test_commands(void)
{
    const uint8_t cache_ops[] = { 0x03, 0x0b, 0x3b, 0x6b, 0xbb, 0xeb };
    QTestState *qts = qtest_init(MACHINE " " NAND);

    chip_select(qts, true);
    spi_byte(qts, 0x9f);
    spi_byte(qts, 0xff);
    g_assert_cmphex(spi_byte(qts, 0xff), ==, 0xef);
    g_assert_cmphex(spi_byte(qts, 0xff), ==, 0xaa);
    g_assert_cmphex(spi_byte(qts, 0xff), ==, 0x21);
    chip_select(qts, false);
    g_assert_cmphex(feature(qts, 0x05, 0xaf), ==, 0x7c);
    SEND(qts, 0x01, 0xa4, 0);
    g_assert_cmphex(feature(qts, 0x0f, 0xa0), ==, 0);

    SEND(qts, 0x06);
    g_assert_cmphex(status(qts) & WEL, ==, WEL);
    SEND(qts, 0x02, 0x00, 0x00, 0xab);
    SEND(qts, 0x34, 0x08, 0x05, 0x8d);
    SEND(qts, 0x10, 0, 0, 0x80);
    g_assert_cmphex(status(qts) & (BUSY | WEL), ==, BUSY);
    SEND(qts, 0x06);
    qtest_clock_step(qts, 10000000);
    g_assert_cmphex(status(qts) & (BUSY | WEL | P_FAIL), ==, 0);
    SEND(qts, 0x06);
    page_command(qts, 0x13, 0x80);
    g_assert_cmphex(status(qts) & WEL, ==, 0);
    for (size_t index = 0; index < ARRAY_SIZE(cache_ops); index++) {
        g_assert_cmphex(cache_byte(qts, cache_ops[index], 0), ==, 0xab);
        g_assert_cmphex(cache_byte(qts, cache_ops[index], 2053), ==, 0x8d);
    }

    SEND(qts, 0x02, 0, 0, 0x11);
    g_assert_cmphex(cache_byte(qts, 0x03, 0), ==, 0xab);
    SEND(qts, 0x06);
    SEND(qts, 0x84, 0, 0, 0x3e);
    page_command(qts, 0x10, 0x80);
    page_command(qts, 0x13, 0x80);
    g_assert_cmphex(cache_byte(qts, 0x03, 0), ==, (0xab & 0x3e));
    SEND(qts, 0x06);
    page_command(qts, 0xd8, 0x80);
    page_command(qts, 0x13, 0x80);
    g_assert_cmphex(cache_byte(qts, 0x03, 0), ==, 0xff);
    g_assert_cmphex(cache_byte(qts, 0x03, 2053), ==, 0xff);
    qtest_quit(qts);
}

static void test_protection(void)
{
    const struct {
        uint8_t setting;
        uint16_t block;
        bool protected;
    } cases[] = {
        { 0x08, 1021, false }, { 0x08, 1022, true },
        { 0x0c, 1, true }, { 0x0c, 2, false },
        { 0x48, 511, false }, { 0x48, 512, true },
        { 0x50, 0, true }, { 0x50, 1023, true },
    };
    QTestState *qts = qtest_init(MACHINE " " NAND);

    for (size_t index = 0; index < ARRAY_SIZE(cases); index++) {
        SEND(qts, 0x1f, 0xa0, cases[index].setting);
        SEND(qts, 0x06);
        page_command(qts, 0xd8, cases[index].block * 64);
        g_assert_cmphex(status(qts) & E_FAIL, ==,
                        cases[index].protected ? E_FAIL : 0);
    }
    SEND(qts, 0x1f, 0xa0, 0x09);
    SEND(qts, 0x1f, 0xa0, 0);
    SEND(qts, 0xff);
    qtest_clock_step(qts, 10000000);
    g_assert_cmphex(feature(qts, 0x0f, 0xa0), ==, 0x09);
    qtest_system_reset(qts);
    g_assert_cmphex(feature(qts, 0x0f, 0xa0), ==, 0x7c);
    qtest_quit(qts);
}

static void test_cache_protocol(void)
{
    static const struct {
        uint8_t opcode;
        uint8_t buffered_header;
        uint8_t continuous_header;
    } reads[] = {
        { 0x03, 4, 4 }, { 0x0b, 4, 5 }, { 0x0c, 6, 6 },
        { 0x3b, 4, 5 }, { 0x3c, 6, 6 }, { 0x6b, 4, 5 },
        { 0x6c, 6, 6 }, { 0xbb, 4, 5 }, { 0xbc, 6, 6 },
        { 0xeb, 5, 7 }, { 0xec, 8, 8 },
    };
    QTestState *qts = qtest_init(MACHINE " " NAND);

    SEND(qts, 0x1f, 0xa0, 0);
    SEND(qts, 0x06);
    SEND(qts, 0x02, 0, 0, 0x21, 0x63);
    page_command(qts, 0x10, 100);
    for (size_t index = 0; index < ARRAY_SIZE(reads); index++) {
        for (unsigned mode = 0; mode < 2; mode++) {
            unsigned header = mode ? reads[index].buffered_header :
                                     reads[index].continuous_header;

            SEND(qts, 0x1f, 0xb0, mode ? 0x08 : 0);
            page_command(qts, 0x13, 100);
            chip_select(qts, true);
            spi_byte(qts, reads[index].opcode);
            spi_byte(qts, 0xa0);
            spi_byte(qts, 0x01);
            for (unsigned byte = 3; byte < header; byte++) {
                spi_byte(qts, 0xff);
            }
            g_assert_cmphex(spi_byte(qts, 0xff), ==, mode ? 0x63 : 0x21);
            chip_select(qts, false);
            qtest_clock_step(qts, 10000);
        }
    }
    SEND(qts, 0x1f, 0xa0, 2);
    page_command(qts, 0x13, 100);
    g_assert_cmphex(cache_byte(qts, 0x6b, 0), ==, 0xff);
    SEND(qts, 0x06);
    SEND(qts, 0x32, 0, 0, 0x55);
    g_assert_cmphex(cache_byte(qts, 0x03, 0), ==, 0x21);
    qtest_quit(qts);
}

static void test_framing(void)
{
    QTestState *qts = qtest_init(MACHINE " " NAND);

    SEND(qts, 0x06, 0);
    g_assert_cmphex(status(qts) & WEL, ==, 0);
    SEND(qts, 0x1f, 0xa0);
    g_assert_cmphex(feature(qts, 0x0f, 0xa0), ==, 0x7c);
    SEND(qts, 0x1f, 0xa0, 0, 0);
    g_assert_cmphex(feature(qts, 0x0f, 0xa0), ==, 0x7c);
    SEND(qts, 0x1f, 0xa0, 0x54);
    SEND(qts, 0x1f, 0xb0, 0x48);
    SEND(qts, 0x06);
    SEND(qts, 0xff);
    qtest_clock_step(qts, 10000000);
    g_assert_cmphex(feature(qts, 0x0f, 0xb0), ==, 0x08);
    g_assert_cmphex(feature(qts, 0x0f, 0xa0), ==, 0x54);
    g_assert_cmphex(status(qts), ==, 0);
    qtest_quit(qts);
}

static void test_factory_pages(void)
{
    const uint8_t id[] = {
        0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
        0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff,
    };
    QTestState *qts = qtest_init(MACHINE " " NAND
        ",unique-id=00112233-4455-6677-8899-aabbccddeeff");
    uint8_t page[3 * 256];

    SEND(qts, 0x1f, 0xb0, 0x40);
    page_command(qts, 0x13, 0);
    chip_select(qts, true);
    spi_byte(qts, 0x0b);
    spi_byte(qts, 0);
    spi_byte(qts, 0);
    spi_byte(qts, 0xff);
    for (unsigned copy = 0; copy < 16; copy++) {
        for (unsigned byte = 0; byte < 32; byte++) {
            unsigned expected = id[byte % sizeof(id)] ^ (byte >= 16 ? 255 : 0);

            g_assert_cmphex(spi_byte(qts, 0xff), ==, expected);
        }
    }
    chip_select(qts, false);
    page_command(qts, 0x13, 1);
    chip_select(qts, true);
    spi_byte(qts, 0x03);
    spi_byte(qts, 0);
    spi_byte(qts, 0);
    spi_byte(qts, 0xff);
    for (size_t index = 0; index < sizeof(page); index++) {
        page[index] = spi_byte(qts, 0xff);
    }
    chip_select(qts, false);
    g_assert_cmpmem(page, 256, page + 256, 256);
    g_assert_cmpmem(page, 256, page + 512, 256);
    g_assert_cmpmem(page, 4, "ONFI", 4);
    g_assert_cmpmem(page + 44, 8, "W25N01GV", 8);
    g_assert_cmphex(page[110], ==, 4);
    g_assert_cmphex(page[254], ==, 0x86);
    g_assert_cmphex(page[255], ==, 0x06);
    qtest_quit(qts);
}

static void link_blocks(QTestState *qts, unsigned logical, unsigned physical)
{
    SEND(qts, 0x06);
    SEND(qts, 0xa1, logical >> 8, logical, physical >> 8, physical);
    qtest_clock_step(qts, 10000000);
    g_assert_cmphex(status(qts) & (P_FAIL | WEL | BUSY), ==, 0);
}

static void test_ecc_pages(void)
{
    QTestState *qts = qtest_init(MACHINE " " NAND
        ",ecc-corrected-page=0,ecc-failed-page=65535");

    g_assert_cmphex(status(qts), ==, 0);
    SEND(qts, 0x1f, 0xa0, 0);
    SEND(qts, 0x06);
    SEND(qts, 0x02, 0, 0, 0x71);
    page_command(qts, 0x10, 0);
    SEND(qts, 0x06);
    SEND(qts, 0x02, 0x07, 0xff, 0x35, 0xa1);
    page_command(qts, 0x10, IMAGE_PAGES - 1);

    page_command(qts, 0x13, 0);
    g_assert_cmphex(cache_byte(qts, 0x03, 0), ==, 0x71);
    g_assert_cmphex(status(qts), ==, ECC_CORRECTED);
    page_command(qts, 0x13, IMAGE_PAGES - 1);
    g_assert_cmphex(status(qts), ==, ECC_FAILED);
    g_assert_cmphex(cache_byte(qts, 0x03, 2047), ==, 0x35);
    g_assert_cmphex(cache_byte(qts, 0x03, 2048), ==, 0xa1);
    page_command(qts, 0x13, 1);
    g_assert_cmphex(status(qts), ==, 0);

    /* Swapping blocks must move the bytes but not the injection point. */
    link_blocks(qts, 0, 2);
    page_command(qts, 0x13, 0);
    g_assert_cmphex(cache_byte(qts, 0x03, 0), ==, 0xff);
    g_assert_cmphex(status(qts), ==, ECC_CORRECTED);
    page_command(qts, 0x13, 128);
    g_assert_cmphex(cache_byte(qts, 0x03, 0), ==, 0x71);
    g_assert_cmphex(status(qts), ==, 0);
    qtest_quit(qts);
}

static void test_ecc_modes(void)
{
    QTestState *qts = qtest_init(MACHINE " " NAND ",ecc-failed-page=1");

    page_command(qts, 0x13, 1);
    g_assert_cmphex(status(qts), ==, ECC_FAILED);
    SEND(qts, 0xff);
    qtest_clock_step(qts, 10000000);
    g_assert_cmphex(status(qts), ==, 0);
    page_command(qts, 0x13, 1);
    g_assert_cmphex(status(qts), ==, ECC_FAILED);
    qtest_system_reset(qts);
    g_assert_cmphex(status(qts), ==, 0);
    page_command(qts, 0x13, 1);
    g_assert_cmphex(status(qts), ==, ECC_FAILED);

    SEND(qts, 0x1f, 0xb0, 0x08); /* ECC disabled */
    page_command(qts, 0x13, 1);
    g_assert_cmphex(status(qts), ==, 0);
    SEND(qts, 0x1f, 0xb0, 0x10); /* Continuous read */
    page_command(qts, 0x13, 1);
    g_assert_cmphex(status(qts), ==, 0);
    SEND(qts, 0x1f, 0xb0, 0x58); /* OTP parameter page */
    page_command(qts, 0x13, 1);
    g_assert_cmphex(cache_byte(qts, 0x03, 0), ==, 'O');
    g_assert_cmphex(status(qts), ==, 0);
    qtest_quit(qts);
}

static void check_lut(QTestState *qts, const uint8_t expected[80])
{
    chip_select(qts, true);
    spi_byte(qts, 0xa5);
    spi_byte(qts, 0xff);
    for (unsigned index = 0; index < 80; index++) {
        g_assert_cmphex(spi_byte(qts, 0xff), ==, expected[index]);
    }
    chip_select(qts, false);
}

static void test_bbm(void)
{
    QTestState *qts = qtest_init(MACHINE " " NAND);
    uint8_t lut[80] = { 0 };

    check_lut(qts, lut);
    SEND(qts, 0xa1, 0, 2, 3, 0xec);
    check_lut(qts, lut);
    SEND(qts, 0x1f, 0xa0, 0);
    SEND(qts, 0x06);
    SEND(qts, 0x02, 0, 0, 0x13);
    page_command(qts, 0x10, 2 * 64 + 17);
    SEND(qts, 0x06);
    SEND(qts, 0x02, 0, 0, 0x8e);
    page_command(qts, 0x10, 1004 * 64 + 17);
    link_blocks(qts, 2, 1004);
    page_command(qts, 0x13, 2 * 64 + 17);
    g_assert_cmphex(cache_byte(qts, 0x03, 0), ==, 0x8e);
    page_command(qts, 0x13, 1004 * 64 + 17);
    g_assert_cmphex(cache_byte(qts, 0x03, 0), ==, 0x13);
    for (unsigned index = 0; index < 20; index++) {
        unsigned physical = 1004 + index;

        if (index) {
            g_assert_cmphex(status(qts) & 0x40, ==, 0);
            link_blocks(qts, 2, physical);
            lut[4 * index - 4] = 0xc0;
        }
        lut[4 * index] = 0x80;
        lut[4 * index + 1] = 2;
        lut[4 * index + 2] = physical >> 8;
        lut[4 * index + 3] = physical;
        check_lut(qts, lut);
    }
    qtest_system_reset(qts);
    g_assert_cmphex(status(qts) & 0x40, ==, 0x40);
    check_lut(qts, lut);
    qtest_quit(qts);
}

static void test_otp_reopen(void)
{
    g_autofree char *main_path = NULL;
    g_autofree char *aux_path = NULL;
    int main_fd = g_file_open_tmp("qtest-w25n-main-XXXXXX", &main_path, NULL);
    int aux_fd = g_file_open_tmp("qtest-w25n-aux-XXXXXX", &aux_path, NULL);
    uint8_t erased[21504];
    QTestState *qts;
    g_autofree char *args = g_strdup_printf(MACHINE
        " -drive if=none,id=flash,format=raw,file=%s "
        " -drive if=none,id=aux,format=raw,file=%s "
        NAND ",drive=flash,aux-drive=aux", main_path, aux_path);

    g_assert_cmpint(main_fd, >=, 0);
    g_assert_cmpint(aux_fd, >=, 0);
    g_assert_cmpint(ftruncate(main_fd, (int64_t)IMAGE_PAGES * DATA_BYTES),
                    ==, 0);
    memset(erased, 0xff, sizeof(erased));
    g_assert_cmpint(write(aux_fd, erased, sizeof(erased)), ==, sizeof(erased));
    close(main_fd);
    close(aux_fd);
    qts = qtest_init(args);
    SEND(qts, 0x1f, 0xa0, 0);
    link_blocks(qts, 2, 1004);
    SEND(qts, 0x1f, 0xb0, 0x40);
    SEND(qts, 0x06);
    SEND(qts, 0x02, 0x08, 0x3f, 0xed);
    page_command(qts, 0x10, 11);
    g_assert_cmphex(status(qts) & P_FAIL, ==, 0);
    SEND(qts, 0x06);
    SEND(qts, 0x02, 0x08, 0x3f, 0xb7);
    page_command(qts, 0x10, 11);
    g_assert_cmphex(status(qts) & P_FAIL, ==, 0);
    SEND(qts, 0x1f, 0xb0, 0xc0);
    SEND(qts, 0x06);
    SEND(qts, 0x10);
    qtest_clock_step(qts, 10000000);
    g_assert_cmphex(status(qts) & P_FAIL, ==, 0);
    qtest_quit(qts);

    qts = qtest_init(args);
    check_lut(qts, (const uint8_t[80]) { 0x80, 2, 3, 0xec });
    g_assert_cmphex(feature(qts, 0x0f, 0xb0) & 0xc0, ==, 0x80);
    SEND(qts, 0x1f, 0xa0, 0);
    SEND(qts, 0x1f, 0xb0, 0x40);
    SEND(qts, 0x06);
    SEND(qts, 0x02, 0x08, 0x3f, 0);
    page_command(qts, 0x10, 11);
    g_assert_cmphex(status(qts) & P_FAIL, ==, P_FAIL);
    page_command(qts, 0x13, 11);
    g_assert_cmphex(cache_byte(qts, 0x03, PAGE_BYTES - 1), ==, 0xed & 0xb7);
    qtest_quit(qts);
    unlink(main_path);
    unlink(aux_path);
}

static void test_continuous(void)
{
    QTestState *qts = qtest_init(MACHINE " " NAND);

    SEND(qts, 0x1f, 0xa0, 0);
    SEND(qts, 0x06);
    SEND(qts, 0x02, 0x07, 0xff, 0x23, 0x7c);
    page_command(qts, 0x10, 63);
    SEND(qts, 0x06);
    SEND(qts, 0x02, 0, 0, 0x91, 0xe4);
    page_command(qts, 0x10, 64);
    SEND(qts, 0x1f, 0xb0, 0x10);
    page_command(qts, 0x13, 63);
    chip_select(qts, true);
    spi_byte(qts, 0x03);
    for (unsigned index = 0; index < 3; index++) {
        spi_byte(qts, 0xff);
    }
    for (unsigned index = 0; index < DATA_BYTES - 1; index++) {
        g_assert_cmphex(spi_byte(qts, 0xff), ==, 0xff);
    }
    g_assert_cmphex(spi_byte(qts, 0xff), ==, 0x23);
    g_assert_cmphex(spi_byte(qts, 0xff), ==, 0x91);
    g_assert_cmphex(spi_byte(qts, 0xff), ==, 0xe4);
    chip_select(qts, false);
    g_assert_cmphex(status(qts) & BUSY, ==, BUSY);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(status(qts) & BUSY, ==, 0);
    qtest_quit(qts);
}

static void test_migration(void)
{
    g_autofree char *directory = g_dir_make_tmp("w25n-migrate-XXXXXX", NULL);
    g_autofree char *path = g_build_filename(directory, "socket", NULL);
    g_autofree char *uri = g_strdup_printf("unix:%s", path);
    QTestState *source = qtest_init(MACHINE " " NAND);
    QTestState *target = qtest_init(MACHINE " " NAND " -incoming defer");
    int64_t source_clock;

    SEND(source, 0x1f, 0xa0, 0);
    link_blocks(source, 3, 1004);
    SEND(source, 0x06);
    SEND(source, 0x02, 0x07, 0xff, 0x45, 0x83, 0xe1);
    page_command(source, 0x10, 128);
    page_command(source, 0x13, 128);
    chip_select(source, true);
    spi_byte(source, 0x03);
    spi_byte(source, 0x07);
    spi_byte(source, 0xff);
    spi_byte(source, 0xff);
    g_assert_cmphex(spi_byte(source, 0xff), ==, 0x45);

    source_clock = qtest_clock_step(source, 1);
    migrate_incoming_qmp(target, uri, NULL, "{}");
    migrate_qmp(source, NULL, uri, NULL, "{}");
    wait_for_migration_complete(target);
    qtest_clock_set(target, source_clock);
    g_assert_cmphex(spi_byte(target, 0xff), ==, 0x83);
    g_assert_cmphex(spi_byte(target, 0xff), ==, 0xe1);
    chip_select(target, false);
    g_assert_cmphex(status(target) & BUSY, ==, 0);
    check_lut(target, (const uint8_t[80]) { 0x80, 3, 3, 0xec });
    qtest_system_reset(target);
    page_command(target, 0x13, 128);
    g_assert_cmphex(cache_byte(target, 0x03, 2047), ==, 0x45);
    g_assert_cmphex(cache_byte(target, 0x03, 2048), ==, 0x83);
    qtest_quit(target);
    qtest_quit(source);
    unlink(path);
    g_assert_cmpint(rmdir(directory), ==, 0);
}

static void test_image(gconstpointer opaque)
{
    unsigned stride = GPOINTER_TO_UINT(opaque);
    const unsigned row = IMAGE_PAGES - 1;
    g_autofree char *path = NULL;
    int fd = g_file_open_tmp("qtest-w25n01gv-XXXXXX", &path, NULL);
    QTestState *qts;

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, (int64_t)IMAGE_PAGES * stride), ==, 0);
    close(fd);
    qts = qtest_initf(MACHINE " -drive if=none,format=raw,id=flash,file=%s "
                      NAND ",drive=flash", path);
    SEND(qts, 0x1f, 0xa0, 0);
    SEND(qts, 0x06);
    page_command(qts, 0xd8, row);
    g_assert_cmphex(status(qts) & E_FAIL, ==, 0);
    SEND(qts, 0x06);
    SEND(qts, 0x02, 0x07, 0xff, 0x4a, 0xb3);
    page_command(qts, 0x10, row);
    g_assert_cmphex(status(qts) & P_FAIL, ==, stride == DATA_BYTES ? P_FAIL : 0);
    if (stride == DATA_BYTES) {
        page_command(qts, 0x13, row);
        g_assert_cmphex(cache_byte(qts, 0x03, 2047), ==, 0xff);
        SEND(qts, 0x06);
        SEND(qts, 0x02, 0x07, 0xff, 0x4a);
        page_command(qts, 0x10, row);
        g_assert_cmphex(status(qts) & P_FAIL, ==, 0);
    }
    qtest_quit(qts);

    qts = qtest_initf(MACHINE " -drive if=none,format=raw,id=flash,file=%s,"
                      "readonly=on " NAND ",drive=flash", path);
    SEND(qts, 0x1f, 0xa0, 0);
    SEND(qts, 0x06);
    page_command(qts, 0xd8, row);
    g_assert_cmphex(status(qts) & E_FAIL, ==, E_FAIL);
    page_command(qts, 0x13, row);
    g_assert_cmphex(cache_byte(qts, 0x03, 2047), ==, 0x4a);
    g_assert_cmphex(cache_byte(qts, 0x03, 2048), ==,
                    stride == DATA_BYTES ? 0xff : 0xb3);
    page_command(qts, 0x13, row - 64);
    g_assert_cmphex(cache_byte(qts, 0x03, 2047), ==, 0);
    qtest_quit(qts);
    unlink(path);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    if (qtest_has_machine("sifive_u") && qtest_has_device("w25n01gv")) {
        qtest_add_func("/w25n01gv/ecc/pages", test_ecc_pages);
        qtest_add_func("/w25n01gv/ecc/modes", test_ecc_modes);
        qtest_add_func("/w25n01gv/commands", test_commands);
        qtest_add_func("/w25n01gv/cache-protocol", test_cache_protocol);
        qtest_add_func("/w25n01gv/framing", test_framing);
        qtest_add_func("/w25n01gv/factory-pages", test_factory_pages);
        qtest_add_func("/w25n01gv/otp-reopen", test_otp_reopen);
        qtest_add_func("/w25n01gv/bbm", test_bbm);
        qtest_add_func("/w25n01gv/protection", test_protection);
        qtest_add_func("/w25n01gv/continuous", test_continuous);
        qtest_add_func("/w25n01gv/migration", test_migration);
        qtest_add_data_func("/w25n01gv/image/data", GUINT_TO_POINTER(DATA_BYTES),
                            test_image);
        qtest_add_data_func("/w25n01gv/image/interleaved",
                            GUINT_TO_POINTER(PAGE_BYTES), test_image);
    }
    return g_test_run();
}
