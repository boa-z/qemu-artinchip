/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define D12P_CAN 0x102c0000
#define D12P_PEER 0x27000000
#define D12P_PEER_RAM 0x27001000
#define D12P_CAN_CLOCK 0x18020450
#define D12P_CAN_IRQ (0x20801000 + 106 * 4)
#define CLOCK_GATES (BIT(21) | BIT(17) | BIT(16))
#define CLOCK_RESET_N BIT(24)
#define D33X_CAN_MACHINE "-M artinchip-d33x-demo132-nand,canbus0=app," \
                         "canbus1=app,canbus2=rt,canbus3=rt -bios none " \
                         "-object can-bus,id=app -object can-bus,id=rt"

static void d12p_peer_send(QTestState *qts, uint32_t id, const uint8_t *data)
{
    qtest_writel(qts, D12P_PEER_RAM + 0x100, BIT(30) | id);
    qtest_writel(qts, D12P_PEER_RAM + 0x104, 0x3f << 16);
    qtest_memwrite(qts, D12P_PEER_RAM + 0x108, data, 64);
    qtest_writel(qts, D12P_PEER + 0xd0, 1);
    g_assert_cmphex(qtest_readl(qts, D12P_PEER + 0xd8), ==, 1);
}

static void test_d12p_canfd(void)
{
    const uint32_t extended_id = 0x1234567;
    uint8_t tx[64], rx[64];
    QTestState *qts = qtest_init("-M artinchip-d12p-d126-demo124-nor "
                                "-bios none "
                               "-object can-bus,id=canfd-test");

    for (unsigned index = 0; index < sizeof(tx); index++) {
        tx[index] = index ^ 0x5a;
    }

    qtest_writel(qts, D12P_CAN_CLOCK, CLOCK_GATES | CLOCK_RESET_N);
    g_assert_cmphex(qtest_readb(qts, D12P_CAN + 0xa0), ==, 0x80);
    g_assert_cmphex(qtest_readl(qts, D12P_PEER), ==, 0x33100000);
    qtest_writel(qts, D12P_PEER + 0x18, 3);
    qtest_writel(qts, D12P_PEER + 0x18, 0x303);
    qtest_writel(qts, D12P_PEER + 0xc0, BIT(16) | 0x100);
    qtest_writel(qts, D12P_PEER + 0xc8, 7);
    qtest_writel(qts, D12P_PEER + 0xa0, BIT(16));
    qtest_writel(qts, D12P_PEER + 0xbc, 7);
    qtest_writel(qts, D12P_PEER + 0x18, 0x300);

    qtest_writeb(qts, D12P_CAN + 0xa4, BIT(7) | BIT(3));
    qtest_writeb(qts, D12P_CAN + 0xa0, 0);
    qtest_writel(qts, D12P_CAN + 0x50, 0x1a3);
    qtest_writel(qts, D12P_CAN + 0x54, 0x3f);
    for (unsigned offset = 0; offset < sizeof(tx); offset += 4) {
        qtest_writel(qts, D12P_CAN + 0x58 + offset, ldl_le_p(tx + offset));
    }
    qtest_writeb(qts, D12P_CAN + 0xa1, BIT(4));
    g_assert_cmphex(qtest_readl(qts, D12P_PEER + 0xa4) & 0x7f, ==, 1);
    g_assert_cmphex(qtest_readl(qts, D12P_PEER_RAM), ==, 0x1a3 << 18);
    g_assert_cmphex(qtest_readl(qts, D12P_PEER_RAM + 4) & 0x3f0000, ==,
                    0x3f0000);
    qtest_memread(qts, D12P_PEER_RAM + 8, rx, sizeof(rx));
    g_assert_cmpmem(tx, sizeof(tx), rx, sizeof(rx));
    g_assert_cmphex(qtest_readb(qts, D12P_CAN + 0xa5), ==, BIT(3));
    g_assert_cmphex(qtest_readb(qts, D12P_CAN_IRQ), ==, 1);
    qtest_writeb(qts, D12P_CAN + 0xa5, BIT(3));
    g_assert_cmphex(qtest_readb(qts, D12P_CAN_IRQ), ==, 0);

    qtest_writeb(qts, D12P_CAN + 0xa0, BIT(7));
    qtest_writel(qts, D12P_CAN + 0xb4, 15);
    qtest_writel(qts, D12P_CAN + 0xb8, extended_id);
    qtest_writeb(qts, D12P_CAN + 0xb4, BIT(5) | 15);
    qtest_writel(qts, D12P_CAN + 0xb8, 0x1fffffff);
    qtest_writeb(qts, D12P_CAN + 0xb7, BIT(7));
    qtest_writeb(qts, D12P_CAN + 0xa0, 0);
    d12p_peer_send(qts, extended_id ^ 1, tx);
    g_assert_cmphex(qtest_readb(qts, D12P_CAN_IRQ), ==, 0);
    d12p_peer_send(qts, extended_id, tx);
    g_assert_cmphex(qtest_readl(qts, D12P_CAN), ==, extended_id);
    g_assert_cmphex(qtest_readl(qts, D12P_CAN + 4), ==, 0xbf);
    for (unsigned offset = 0; offset < sizeof(rx); offset += 4) {
        stl_le_p(rx + offset, qtest_readl(qts, D12P_CAN + 8 + offset));
    }
    g_assert_cmpmem(tx, sizeof(tx), rx, sizeof(rx));
    g_assert_cmphex(qtest_readb(qts, D12P_CAN + 0xa5), ==, BIT(7));
    g_assert_cmphex(qtest_readb(qts, D12P_CAN_IRQ), ==, 1);
    qtest_writel(qts, D12P_CAN_CLOCK, CLOCK_GATES);
    g_assert_cmphex(qtest_readl(qts, D12P_CAN + 0xa0), ==, BIT(7));
    g_assert_cmphex(qtest_readb(qts, D12P_CAN_IRQ), ==, 0);
    g_assert_cmphex(qtest_readl(qts, D12P_CAN + 0xb8), ==, 0);
    g_assert_cmphex(qtest_readl(qts, D12P_CAN), ==, 0);
    qtest_quit(qts);
}

static void mcan_configure(QTestState *qts, uint64_t base, uint32_t partition)
{
    g_assert_cmphex(qtest_readl(qts, base), ==, 0x33100000);
    qtest_writel(qts, base + 0x18, 3);
    qtest_writel(qts, base + 0x18, 0x303);
    qtest_writel(qts, base + 0xc0, BIT(24) | partition | 0x200);
    qtest_writel(qts, base + 0xc8, 7);
    qtest_writel(qts, base + 0xa0, BIT(16) | partition | 0x100);
    qtest_writel(qts, base + 0xbc, 7);
    qtest_writel(qts, base + 0xf0, BIT(16) | partition | 0x300);
    qtest_writel(qts, base + 0x18, 0x300);
}

static void test_d33x_dmu(void)
{
    const uint64_t controllers[] = { 0x102c0000, 0x012c0000 };
    const uint64_t cmu[] = { 0x18020000, 0x08020000 };
    uint8_t tx[64], rx[64];
    QTestState *qts = qtest_init(D33X_CAN_MACHINE);

    for (unsigned index = 0; index < sizeof(tx); index++) {
        tx[index] = index ^ 0xaf;
    }
    qtest_writel(qts, 0x08020ff0, BIT(29) | BIT(28) | 9);
    qtest_writel(qts, 0x18020f10, BIT(16) | BIT(18) | (49 << 8));
    for (unsigned domain = 0; domain < ARRAY_SIZE(controllers); domain++) {
        uint64_t source = controllers[domain];
        uint64_t peer = source + 0x1000;
        uint64_t ram = source + 0x8000;
        uint64_t clock = cmu[domain] + 0x450;
        const uint32_t id_header = BIT(30) | 0x1234567;

        qtest_writel(qts, clock, CLOCK_GATES | CLOCK_RESET_N);
        qtest_writel(qts, clock + 4, CLOCK_GATES | CLOCK_RESET_N);
        mcan_configure(qts, source, 0);
        mcan_configure(qts, peer, 0x1000);
        qtest_writel(qts, source + 0x3e0, BIT(10) | BIT(9));
        qtest_writel(qts, peer + 0x3e0, BIT(10) | BIT(9));
        g_assert_cmphex(qtest_readl(qts, source + 0x3c4), ==, 1);
        qtest_writel(qts, source + 0x200, id_header);
        qtest_writel(qts, source + 0x204, BIT(23) | (0x3f << 16));
        for (unsigned offset = 0; offset < sizeof(tx); offset += 4) {
            g_assert_cmphex(qtest_readl(qts, peer + 0xa4) & 0x7f, ==, 0);
            qtest_writel(qts, source + 0x208 + offset, ldl_le_p(tx + offset));
        }
        g_assert_cmphex(qtest_readl(qts, source + 0xd8), ==, 1);
        g_assert_cmphex(qtest_readl(qts, peer + 0xa4) & 0x7f, ==, 1);
        g_assert_cmphex(qtest_readl(qts, ram + 0x1100), ==, id_header);
        g_assert_cmphex(qtest_readl(qts, ram + 0x1104), ==,
                        BIT(31) | (0x3f << 16));
        g_assert_cmphex(qtest_readl(qts, ram + 0x300), ==, id_header);
        qtest_memread(qts, ram + 0x1108, rx, sizeof(rx));
        g_assert_cmpmem(tx, sizeof(tx), rx, sizeof(rx));
        g_assert_cmphex(qtest_readl(qts, peer + 0x3c4), ==, 3);
        g_assert_cmphex(qtest_readl(qts, source + 0x3c4), ==, 9);
        g_assert_cmphex(qtest_readl(qts, peer + 0x280), ==, id_header);
        g_assert_cmphex(qtest_readl(qts, peer + 0x284), ==,
                        BIT(31) | (0x3f << 16));
        qtest_writel(qts, peer + 0x50, UINT32_MAX);
        for (unsigned offset = 0; offset < sizeof(tx); offset += 4) {
            g_assert_cmphex(qtest_readl(qts, peer + 0x3c4), ==, 3);
            g_assert_cmphex(qtest_readl(qts, peer + 0x288 + offset), ==,
                            (uint32_t)ldl_le_p(tx + offset));
        }
        g_assert_cmphex(qtest_readl(qts, peer + 0x3c4), ==, 1);
        g_assert_cmphex(qtest_readl(qts, peer + 0xa4) & 0x7f, ==, 0);
        g_assert_cmphex(qtest_readl(qts, source + 0x380), ==, id_header);
        g_assert_cmphex(qtest_readl(qts, source + 0x3c4), ==, 9);
        g_assert_cmphex(qtest_readl(qts, source + 0x3c8), ==, 1);
        g_assert_cmphex(qtest_readl(qts, source + 0x384), ==,
                        BIT(22) | (0x3f << 16));
        g_assert_cmphex(qtest_readl(qts, source + 0x3c4), ==, 1);
        g_assert_cmphex(qtest_readl(qts, peer + 0x3c8), ==, 0x100);
        qtest_writel(qts, source + 0x3c8, 0x7f0000ff);
        g_assert_cmphex(qtest_readl(qts, source + 0x3c8), ==, 0x01000000);
        for (unsigned frame = 0; frame < 256; frame++) {
            qtest_writel(qts, source + 0x200, 0x321 << 18);
            qtest_writel(qts, source + 0x204, 0);
            qtest_writel(qts, peer + 0xa8, 0);
        }
        g_assert_cmphex(qtest_readl(qts, source + 0x3c8), ==, 0x01000000);
        g_assert_cmphex(qtest_readl(qts, peer + 0x3c8), ==, 0x100);

        qtest_writel(qts, source + 0x200, 0x321 << 18);
        qtest_writel(qts, source + 0x204, 5 << 16);
        qtest_writel(qts, clock, CLOCK_GATES);
        qtest_writel(qts, clock, CLOCK_GATES | CLOCK_RESET_N);
        g_assert_cmphex(qtest_readl(qts, source + 0x3e0), ==, 0);
        g_assert_cmphex(qtest_readl(qts, source + 0x3c8), ==, 0);
        mcan_configure(qts, source, 0);
        qtest_writel(qts, source + 0x3e0, BIT(10) | BIT(9));
        qtest_writel(qts, source + 0x208, 0x12345678);
        qtest_writel(qts, source + 0x20c, 0x87654321);
        g_assert_cmphex(qtest_readl(qts, peer + 0xa4) & 0x7f, ==, 0);
    }
    qtest_quit(qts);
}

static void wait_for_migration(QTestState *qts)
{
    int64_t deadline = g_get_monotonic_time() + 15 * G_TIME_SPAN_SECOND;

    do {
        g_autoptr(QDict) result = qtest_qmp_assert_success_ref(
            qts, "{'execute':'query-migrate'}");
        const char *status = qdict_get_try_str(result, "status");

        g_assert_cmpstr(status, !=, "failed");
        g_assert_cmpstr(status, !=, "cancelled");
        if (g_strcmp0(status, "completed") == 0) {
            return;
        }
        g_usleep(10000);
    } while (g_get_monotonic_time() < deadline);
    g_error("Timed out waiting for ArtInChip CAN migration");
}

static QTestState *migrate_d33x_can(QTestState *source)
{
    int64_t now = qtest_clock_step(source, 1);
    g_autofree char *filename = NULL;
    int fd = g_file_open_tmp("d33x-dmu-XXXXXX", &filename, NULL);
    g_autofree char *uri = NULL;
    QTestState *target;

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    uri = g_strdup_printf("file:%s", filename);
    qtest_qmp_assert_success(source, "{'execute':'migrate',"
                             "'arguments':{'uri':%s}}", uri);
    wait_for_migration(source);
    target = qtest_init(D33X_CAN_MACHINE " -incoming defer");
    qtest_qmp_assert_success(target, "{'execute':'migrate-incoming',"
                             "'arguments':{'uri':%s}}", uri);
    wait_for_migration(target);
    qtest_clock_set(target, now);
    qtest_quit(source);
    unlink(filename);
    return target;
}

static QTestState *d33x_can_dma_init(void)
{
    QTestState *qts = qtest_init(D33X_CAN_MACHINE);

    qtest_writel(qts, 0x08020ff0, BIT(29) | BIT(28) | 9);
    qtest_writel(qts, 0x18020f10, BIT(16) | BIT(18) | (49 << 8));
    qtest_writel(qts, 0x18020f80, 0x00052700);
    qtest_writel(qts, 0x18020400, BIT(24) | BIT(22) | BIT(21));
    qtest_writel(qts, 0x10000000, BIT(2));
    return qts;
}

static void d33x_can_dma_start(QTestState *qts, unsigned channel, uint32_t cfg,
                               uint32_t src, uint32_t dst, unsigned bytes)
{
    uint32_t desc = 0x40010000 + channel * 32;
    uint32_t base = 0x10000100 + channel * 0x80;
    uint32_t task[] = {
        cpu_to_le32(0xa1c86688), cpu_to_le32(cfg), cpu_to_le32(128),
        cpu_to_le32(src), cpu_to_le32(dst), cpu_to_le32(bytes), 0,
        cpu_to_le32(0xfffffffc),
    };

    qtest_memwrite(qts, desc, task, sizeof(task));
    qtest_writel(qts, base + 8, desc);
    qtest_writel(qts, base, 1);
}

static void test_d33x_dmu_rx_dma(void)
{
    const uint32_t dma = 0x10000000;
    const uint32_t dest = 0x40010100;
    QTestState *qts = d33x_can_dma_init();

    for (unsigned index = 0; index < 4; index++) {
        bool rt = index >= 2;
        unsigned port = index % 2;
        uint32_t recv = (rt ? 0x012c0000 : 0x102c0000) + port * 0x1000;
        uint32_t send = recv ^ 0x1000;
        uint32_t clock = rt ? 0x08020450 : 0x18020450;

        qtest_writel(qts, clock, CLOCK_GATES | CLOCK_RESET_N);
        qtest_writel(qts, clock + 4, CLOCK_GATES | CLOCK_RESET_N);
        mcan_configure(qts, recv, 0);
        mcan_configure(qts, send, 0x1000);
        qtest_writel(qts, send + 0x3e0, BIT(9) | BIT(10));
        for (unsigned fifo = 0; fifo < 2; fifo++) {
            unsigned request = (rt ? 12 : 25) + 5 * port + fifo;
            unsigned bytes = fifo ? 20 : 16;
            uint32_t cfg = BIT(26) | BIT(16) | BIT(13) | request;

            qtest_writel(qts, recv + 0x18, 0x301);
            qtest_writel(qts, recv + 0x18, 0x303);
            qtest_writel(qts, recv + 0x80, fifo << 4);
            qtest_writel(qts, recv + 0xb0, BIT(16) | 0x400);
            qtest_writel(qts, recv + 0xbc, 0x10);
            qtest_writel(qts, recv + 0x18, 0x300);
            qtest_writel(qts, recv + 0x3c4, BIT(17 + fifo));
            qtest_writel(qts, recv + 0x3e0, BIT(9));
            qtest_memset(qts, dest, 0xee, bytes * 2 + 4);
            d33x_can_dma_start(qts, 0, cfg, recv + 0x280 + 0x80 * fifo,
                               dest, 2 * bytes);
            for (unsigned frame = 0; frame < 2; frame++) {
                uint32_t id = (0x123 + frame + index) << 18;
                uint32_t format = frame ? 0x390000 : 0x40000;
                uint32_t address = dest + frame * bytes;

                qtest_clock_step(qts, 100000);
                g_assert_cmphex(qtest_readl(qts, address), ==, 0xeeeeeeee);
                qtest_writel(qts, send + 0x200, id);
                qtest_writel(qts, send + 0x204, format);
                qtest_writel(qts, send + 0x208, 0x55221100 | index);
                if (frame) {
                    qtest_writel(qts, send + 0x20c, 0xaa551100);
                    qtest_writel(qts, send + 0x210, 0x12345678);
                    if (index == 3 && fifo == 1) {
                        g_assert_cmpuint(qtest_readl(qts, dma + 0x11c), ==,
                                         bytes);
                        qts = migrate_d33x_can(qts);
                    }
                } else {
                    qtest_clock_step(qts, 100000);
                    g_assert_cmphex(qtest_readl(qts, address), ==, 0xeeeeeeee);
                    qtest_writel(qts, recv + 0x3e0,
                                 BIT(9) | (3 << (2 + 2 * fifo)));
                    qtest_writel(qts, clock + 4 * port, CLOCK_RESET_N);
                    qtest_clock_step(qts, 100000);
                    g_assert_cmphex(qtest_readl(qts, address), ==, 0xeeeeeeee);
                    qtest_writel(qts, clock + 4 * port,
                                 CLOCK_GATES | CLOCK_RESET_N);
                }
                qtest_clock_step(qts, 100000);
                g_assert_cmphex(qtest_readl(qts, address), ==, id);
                g_assert_cmphex(qtest_readl(qts, address + 4), ==,
                                BIT(31) | format);
                g_assert_cmphex(qtest_readl(qts, address + 8), ==,
                                0x55221100 | index);
                g_assert_cmphex(qtest_readl(qts, address + 12), ==,
                                frame ? 0xaa551100 : 0);
                if (fifo) {
                    g_assert_cmphex(qtest_readl(qts, address + 16), ==,
                                    frame ? 0x12345678 : 0);
                }
            }
            g_assert_cmphex(qtest_readl(qts, dest + 2 * bytes), ==, 0xeeeeeeee);
            g_assert_cmphex(qtest_readl(qts, dma + 0x40), ==, 7);
            qtest_writel(qts, dma + 0x40, 7);
        }
    }
    qtest_quit(qts);
}

static void test_d33x_dmu_tx_dma(void)
{
    const uint32_t data = 0x40010100, events = data + 0x100;
    QTestState *qts = d33x_can_dma_init();

    for (unsigned index = 0; index < 4; index++) {
        bool rt = index >= 2;
        unsigned port = index % 2;
        unsigned request = (rt ? 11 : 24) + 5 * port;
        uint32_t base = (rt ? 0x012c0000 : 0x102c0000) + port * 0x1000;
        uint32_t peer = base ^ 0x1000;
        uint32_t clock = rt ? 0x08020450 : 0x18020450;
        uint32_t rx = (rt ? 0x012c8000 : 0x102c8000) + 0x1100;
        uint32_t tx_cfg = BIT(29) | (request << 16) | BIT(10) | 1;
        uint32_t event_cfg = BIT(26) | BIT(16) | BIT(13) | (request + 3);

        qtest_writel(qts, clock, CLOCK_GATES | CLOCK_RESET_N);
        qtest_writel(qts, clock + 4, CLOCK_GATES | CLOCK_RESET_N);
        mcan_configure(qts, base, 0);
        mcan_configure(qts, peer, 0x1000);
        qtest_writel(qts, base + 0x3c4, BIT(16) | BIT(19));
        qtest_writel(qts, base + 0x3e0, BIT(9) | BIT(10));
        qtest_memset(qts, events, 0xee, 20);
        d33x_can_dma_start(qts, 1, event_cfg, base + 0x380, events, 16);

        for (unsigned frame = 0; frame < 2; frame++) {
            unsigned words = frame ? 16 : 1;
            uint32_t id = (0x123 + index + frame) << 18;
            uint32_t format = frame ? 0x3f0000 : 0x40000;
            uint32_t marker = (0x40 + index + frame) << 24;

            qtest_writel(qts, data, id);
            qtest_writel(qts, data + 4, marker | BIT(23) | format);
            for (unsigned word = 0; word < words; word++) {
                qtest_writel(qts, data + 8 + 4 * word, 0x12340000 | word);
            }
            d33x_can_dma_start(qts, 0, tx_cfg, data, base + 0x200,
                               8 + 4 * words);
            if (!frame) {
                qtest_clock_step(qts, 100000);
                g_assert_cmphex(qtest_readl(qts, peer + 0xa4) & 0x7f, ==, 0);
                qtest_writel(qts, base + 0x3e0, BIT(9) | BIT(10) | 3);
            }
            qtest_clock_step(qts, 100000);
            g_assert_cmphex(qtest_readl(qts, peer + 0xa4) & 0x7f, ==, 1);
            g_assert_cmphex(qtest_readl(qts, rx), ==, id);
            for (unsigned word = 0; word < words; word++) {
                g_assert_cmphex(qtest_readl(qts, rx + 8 + 4 * word), ==,
                                0x12340000 | word);
            }
            qtest_writel(qts, peer + 0xa8, 0);
            if (!frame) {
                g_assert_cmphex(qtest_readl(qts, events), ==, 0xeeeeeeee);
                qtest_writel(qts, base + 0x3e0, BIT(9) | BIT(10) | 0xc3);
                qtest_clock_step(qts, 100000);
            }
            g_assert_cmphex(qtest_readl(qts, events + 8 * frame), ==, id);
            g_assert_cmphex(qtest_readl(qts, events + 8 * frame + 4), ==,
                            marker | BIT(22) | format);
            g_assert_cmphex(qtest_readl(qts, base + 0xf4) & 0x3f, ==, 0);
            if (index == 3 && !frame) {
                g_assert_cmphex(qtest_readl(qts, 0x1000019c), ==, 8);
                qts = migrate_d33x_can(qts);
            }
        }
        g_assert_cmphex(qtest_readl(qts, events + 16), ==, 0xeeeeeeee);
        g_assert_cmphex(qtest_readl(qts, 0x10000040), ==, 0x707);
        qtest_writel(qts, 0x10000040, 0x707);
    }
    qtest_quit(qts);
}

static void test_d33x_dmu_migration(gconstpointer opaque)
{
    bool fifo1 = GPOINTER_TO_UINT(opaque);
    unsigned window = fifo1 ? 0x300 : 0x280;
    unsigned status = fifo1 ? 0xb4 : 0xa4;
    unsigned ready = fifo1 ? BIT(2) : BIT(1);
    unsigned auto_address = fifo1 ? BIT(18) : 0;
    unsigned tx_auto_address = fifo1 ? BIT(16) : 0;
    unsigned size = fifo1 ? 12 : 64;
    const uint64_t mcan = 0x102c0000;
    const uint64_t peer = 0x102c1000;
    const uint64_t clock = 0x18020450;
    const uint64_t ram = 0x102c8000;
    QTestState *source = qtest_init(D33X_CAN_MACHINE);
    QTestState *target;

    qtest_writel(source, 0x18020f10, BIT(16) | BIT(18) | (49 << 8));
    qtest_writel(source, clock, CLOCK_GATES | CLOCK_RESET_N);
    qtest_writel(source, clock + 4, CLOCK_GATES | CLOCK_RESET_N);
    mcan_configure(source, mcan, 0);
    mcan_configure(source, peer, 0x1000);
    if (fifo1) {
        qtest_writel(source, peer + 0x18, 0x301);
        qtest_writel(source, peer + 0x18, 0x303);
        qtest_writel(source, peer + 0x80, BIT(4));
        qtest_writel(source, peer + 0xb0, BIT(16) | 0x1400);
        qtest_writel(source, peer + 0xbc, 0x17);
        qtest_writel(source, peer + 0x18, 0x300);
    }
    qtest_writel(source, mcan + 0x3e0, BIT(10) | BIT(9));
    qtest_writel(source, peer + 0x3e0, BIT(10) | BIT(9));
    qtest_writel(source, peer + 0x3c4, auto_address);
    qtest_writel(source, mcan + 0x200, 0x123 << 18);
    qtest_writel(source, mcan + 0x204, BIT(23) | (1 << 16));
    qtest_writel(source, mcan + 0x208, 0x99);
    g_assert_cmphex(qtest_readl(source, mcan + 0x380), ==, 0x123 << 18);
    g_assert_cmphex(qtest_readl(source, peer + window), ==, 0x123 << 18);
    g_assert_cmphex(qtest_readl(source, peer + window + (fifo1 ? 0 : 4)), ==,
                    BIT(31) | BIT(16));
    qtest_writel(source, mcan + 0x3c4, tx_auto_address);
    qtest_writel(source, mcan + 0x200, 0x321 << 18);
    qtest_writel(source, mcan + (fifo1 ? 0x200 : 0x204), 5 << 16);
    qtest_writel(source, mcan + (fifo1 ? 0x200 : 0x208), 0x44332211);
    g_assert_cmphex(qtest_readl(source, peer + status) & 0x7f, ==, 1);

    target = migrate_d33x_can(source);
    g_assert_cmphex(qtest_readl(target, mcan + 0x3e0), ==, BIT(10) | BIT(9));
    g_assert_cmphex(qtest_readl(target, mcan + 0x3c8), ==, 1);
    g_assert_cmphex(qtest_readl(target, peer + 0x3c8), ==, 0);
    g_assert_cmphex(qtest_readl(target, mcan + 0x384), ==, BIT(22) | BIT(16));
    g_assert_cmphex(qtest_readl(target, mcan + 0x3c4), ==, tx_auto_address | 1);
    g_assert_cmphex(qtest_readl(target, peer + window + (fifo1 ? 0 : 8)), ==,
                    0x99);
    for (unsigned offset = 4; offset < size; offset += 4) {
        g_assert_cmphex(qtest_readl(target, peer + 0x3c4), ==,
                        auto_address | 1 | ready);
        g_assert_cmphex(qtest_readl(target, peer + window +
                                    (fifo1 ? 0 : 8 + offset)), ==, 0);
    }
    g_assert_cmphex(qtest_readl(target, peer + 0x3c4), ==, auto_address | 1);
    g_assert_cmphex(qtest_readl(target, peer + status) & 0x7f, ==, 0);
    g_assert_cmphex(qtest_readl(target, peer + 0x3c8), ==,
                    fifo1 ? 0x10000 : 0x100);
    qtest_writel(target, mcan + (fifo1 ? 0x200 : 0x20c), 0xffffff55);
    g_assert_cmphex(qtest_readl(target, peer + status) & 0x7f, ==, 1);
    g_assert_cmphex(qtest_readl(target, mcan + 0x3c8), ==, 0x01000002);
    uint64_t entry = ram + (fifo1 ? 0x1400 : 0x1100);
    g_assert_cmphex(qtest_readl(target, entry), ==, 0x321 << 18);
    g_assert_cmphex(qtest_readl(target, entry + 8), ==, 0x44332211);
    g_assert_cmphex(qtest_readl(target, entry + 12), ==, 0x55);

    qtest_quit(target);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    if (g_str_equal(qtest_get_arch(), "riscv32")) {
        qtest_add_func("/artinchip-d12p/canfd-v10", test_d12p_canfd);
    } else {
        qtest_add_func("/artinchip-d33x/mcan-dmu-pio", test_d33x_dmu);
        qtest_add_func("/artinchip-d33x/mcan-dmu-rx-dma", test_d33x_dmu_rx_dma);
        qtest_add_func("/artinchip-d33x/mcan-dmu-tx-dma", test_d33x_dmu_tx_dma);
        qtest_add_data_func("/artinchip-d33x/mcan-dmu-migration", NULL,
                            test_d33x_dmu_migration);
        qtest_add_data_func("/artinchip-d33x/mcan-dmu-rx1-migration",
                            GUINT_TO_POINTER(1), test_d33x_dmu_migration);
    }
    return g_test_run();
}
