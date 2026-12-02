/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "hw/audio/artinchip_codec.h"
#include "hw/block/w25n01gv.h"
#include "hw/riscv/artinchip_d33x_boot.h"
#include "hw/ssi/artinchip_qspi.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define MACHINE "-M artinchip-d33x-demo132-nand -bios none"
#define DEMO_MACHINE "-M artinchip-d33x-demo"
#define CMU 0x18020000
#define PRCM 0x08020000
#define QSPI 0x10400000
#define SRAM 0x30040000
#define PLIC_PENDING_80 0x20001008
#define GPIO 0x10700000
#define RT_GPIO 0x01700000
#define SYSCFG 0x18000000
#define RTC 0x09030000
#define SID 0x19010000
#define GTC 0x09050000
#define WRI 0x0900f000
#define WDT 0x19000000
#define SDMC1 0x10450000
#define PLIC 0x20000000
#define RT_XPWM2 0x01240200
#define APP_XPWM0 0x11240000
#define APP_XPWM2 0x11240200
#define APP_XPWM2_IRQ 146
#define USB_HOST0 0x10210000
#define USB_HOST1 0x10220000
#define USB_DEV 0x10200000
#define GMAC0 0x10280000
#define GMAC0_IRQ 73
#define ADCIM 0x19250000
#define GPAI 0x19251000
#define TSEN 0x19253000
#define CAP 0x11201000
#define CODEC 0x18610000
#define VE 0x18c00000
#define VE_PNG (VE + 0x100)
#define VE_PIC (VE + 0x600)
#define VE_IRQ 138
#define ARTVG 0x18b00000
#define ARTVG_IRQ 137
#define DE 0x18a00000
#define DE_PORT0_IRQ 135
#define RGB0 0x18800000
#define DSI0 0x18820000
#define DPHY0 0x18828000
#define GPIO_C (GPIO + 0x200)
#define EPWM 0x11200000
#define EPWM_GLOBAL 0x1120f000
#define DMA0 0x10000000
#define CE 0x10020000
#define CE_IRQ 67
#define RT_DMA 0x01000000
#define DDR 0x40000000
#define RT_UART0 0x08710000
#define AP_UART0 0x18710000
#define MTOP 0x184ff000
#define AXICFG 0x184fe000
#define I2C3 0x19223000
#define RT_I2C0 0x08720000
#define MBOX_APP 0x104f0000
#define MBOX_RT 0x104f1000
#define MCAN_APP_RAM 0x102c8000
#define MCAN_RT_RAM 0x012c8000

static void test_mcan_message_ram(void)
{
    uint32_t offsets[] = { 0, 0xffc, 0x1000, 0x1ffc };
    QTestState *qts = qtest_init(MACHINE);

    for (unsigned index = 0; index < ARRAY_SIZE(offsets); index++) {
        qtest_writel(qts, MCAN_RT_RAM + offsets[index], 0x45000000 | index);
        qtest_writel(qts, MCAN_APP_RAM + offsets[index], 0xc3000000 | index);
    }
    for (unsigned index = 0; index < ARRAY_SIZE(offsets); index++) {
        g_assert_cmphex(qtest_readl(qts, MCAN_RT_RAM + offsets[index]), ==,
                        0x45000000 | index);
        g_assert_cmphex(qtest_readl(qts, MCAN_APP_RAM + offsets[index]), ==,
                        0xc3000000 | index);
    }
    qtest_quit(qts);
}

#ifndef _WIN32
static void test_gmac_packets(void)
{
    const uint32_t descriptor = DDR + 0x1000;
    const uint32_t payload = DDR + 0x2000;
    const uint32_t clock_reg = CMU + 0x440;
    const uint32_t clock_on = BIT(24) | BIT(21) | BIT(17) | BIT(16);
    const uint32_t pending = PLIC + 0x1000 + (GMAC0_IRQ / 32) * 4;
    const uint32_t claim = PLIC + 0x200004;
    const uint32_t irq = BIT(GMAC0_IRQ % 32);
    const uint32_t tx_done = BIT(16) | BIT(0);
    const uint32_t rx_done = BIT(16) | BIT(6);
    uint8_t wire[64] = {}, received[sizeof(wire)];
    const unsigned length = sizeof(wire) - 4;
    uint32_t status = 0;
    int sockets[2];
    GPollFD ready;
    QTestState *qts;

    g_assert_cmpint(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), ==, 0);
    qts = qtest_initf(MACHINE " -nic socket,fd=%d,model=artinchip-gmac",
                      sockets[1]);
    close(sockets[1]);
    ready = (GPollFD) { .fd = sockets[0], .events = G_IO_IN };
    stl_be_p(wire, length);
    memset(wire + 4, 0xff, 6);
    stw_be_p(wire + 16, 0x0800);
    wire[18] = 0x42;

    g_assert_cmphex(qtest_readl(qts, GMAC0 + 0xffc), ==, 0);
    qtest_writel(qts, CMU + 0xf10, 0x08053100);
    for (unsigned index = 0; index < 3; index++) {
        qtest_writel(qts, clock_reg + index * 4, clock_on);
        g_assert_cmphex(qtest_readl(qts, GMAC0 + index * 0x10000 + 0xffc),
                        ==, 0x101);
    }
    qtest_writel(qts, PLIC + GMAC0_IRQ * 4, 1);
    qtest_writel(qts, PLIC + 0x2000 + (GMAC0_IRQ / 32) * 4, irq);
    qtest_writel(qts, GMAC0 + 0x04, 4 << 4);
    qtest_writel(qts, GMAC0 + 0x10, tx_done | rx_done);
    qtest_writel(qts, GMAC0 + 0x1c, 1);
    qtest_memwrite(qts, payload, wire + 4, length);
    qtest_writel(qts, descriptor, 0xf0000000);
    qtest_writel(qts, descriptor + 4, length);
    qtest_writel(qts, descriptor + 8, payload);
    qtest_writel(qts, descriptor + 16, 0xdeadbeef);
    qtest_writel(qts, GMAC0 + 0xb0, descriptor);
    qtest_writel(qts, GMAC0 + 0x24, 0x81);
    g_assert_cmphex(qtest_readl(qts, descriptor), ==, 0x70000000);
    g_assert_cmpint(g_poll(&ready, 1, 1000), ==, 1);
    g_assert_cmpint(recv(sockets[0], received, sizeof(received), MSG_WAITALL),
                    ==, sizeof(received));
    g_assert_cmpmem(received, sizeof(received), wire, sizeof(wire));
    g_assert_cmphex(qtest_readl(qts, pending) & irq, ==, irq);
    g_assert_cmphex(qtest_readl(qts, claim), ==, GMAC0_IRQ);
    qtest_writel(qts, GMAC0 + 0x0c, tx_done);
    qtest_writel(qts, claim, GMAC0_IRQ);

    wire[18] = 0x43;
    qtest_memwrite(qts, payload, wire + 4, length);
    qtest_writel(qts, descriptor + 32, 0xf0200000);
    qtest_writel(qts, descriptor + 36, length);
    qtest_writel(qts, descriptor + 40, payload);
    qtest_writel(qts, GMAC0 + 0x24, 0x81);
    g_assert_cmphex(qtest_readl(qts, descriptor + 32), ==, 0x70200000);
    g_assert_cmphex(qtest_readl(qts, descriptor + 16), ==, 0xdeadbeef);
    g_assert_cmpint(g_poll(&ready, 1, 1000), ==, 1);
    g_assert_cmpint(recv(sockets[0], received, sizeof(received), MSG_WAITALL),
                    ==, sizeof(received));
    g_assert_cmpmem(received, sizeof(received), wire, sizeof(wire));
    g_assert_cmphex(qtest_readl(qts, claim), ==, GMAC0_IRQ);
    qtest_writel(qts, GMAC0 + 0x0c, tx_done);
    qtest_writel(qts, claim, GMAC0_IRQ);

    qtest_writel(qts, descriptor, BIT(31));
    qtest_writel(qts, descriptor + 4, BIT(15) | 2048);
    qtest_writel(qts, descriptor + 8, payload + 0x1000);
    qtest_writel(qts, GMAC0 + 0xb4, descriptor);
    qtest_writel(qts, GMAC0 + 0x20, 1);
    qtest_writel(qts, GMAC0 + 0x28, 1);
    g_assert_cmpint(send(sockets[0], wire, sizeof(wire), 0), ==, sizeof(wire));
    for (unsigned attempt = 0; attempt < 1000; attempt++) {
        status = qtest_readl(qts, descriptor);
        if (!(status & BIT(31))) {
            break;
        }
    }
    g_assert_cmphex(status, ==, (length << 16) | 0x320);
    g_assert_cmphex(qtest_readl(qts, descriptor + 16), ==, 0xdeadbeef);
    qtest_memread(qts, payload + 0x1000, received, length);
    g_assert_cmpmem(received, length, wire + 4, length);
    g_assert_cmphex(qtest_readl(qts, pending) & irq, ==, irq);
    g_assert_cmphex(qtest_readl(qts, claim), ==, GMAC0_IRQ);
    qtest_writel(qts, clock_reg, clock_on & ~BIT(24));
    qtest_writel(qts, clock_reg, clock_on);
    qtest_writel(qts, claim, GMAC0_IRQ);
    g_assert_cmphex(qtest_readl(qts, GMAC0 + 0xb4), ==, 0);
    g_assert_cmphex(qtest_readl(qts, pending) & irq, ==, 0);
    qtest_quit(qts);
    close(sockets[0]);
}
#endif

static void test_cmu(void)
{
    QTestState *qts = qtest_init(MACHINE);

    g_assert_cmphex(qtest_readl(qts, CMU + 0xffc), ==, 0x301);
    g_assert_cmphex(qtest_readl(qts, PRCM + 0xffc), ==, 0x201);
    g_assert_cmphex(qtest_readl(qts, PRCM + 0x184), ==, 0x30040000);
    qtest_writel(qts, PRCM + 0x184, 0x40100000);
    g_assert_cmphex(qtest_readl(qts, PRCM + 0x184), ==, 0x40100000);
    qtest_writel(qts, CMU + 0x210, BIT(24));
    g_assert_cmphex(qtest_readl(qts, CMU + 0x210), ==, 0);
    qtest_writel(qts, CMU + 0xfe8, 0xa1c00210);
    g_assert_cmphex(qtest_readl(qts, CMU + 0xfe8), ==, BIT(16) | 0x210);
    g_assert_cmphex(qtest_readl(qts, PRCM + 0xfe8), ==, 0);
    qtest_writel(qts, CMU + 0x210, BIT(24));
    g_assert_cmphex(qtest_readl(qts, CMU + 0x210), ==, BIT(24));
    g_assert_cmphex(qtest_readl(qts, CMU + 0xfe8), ==, 0x210);
    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x800, BIT(20));
    qtest_writel(qts, CMU + 0x214, BIT(24));
    g_assert_cmphex(qtest_readl(qts, CMU + 0x214), ==, 0);
    qtest_writel(qts, CMU + 0xf0c, BIT(2) | BIT(4));
    g_assert_cmphex(qtest_readl(qts, CMU + 0xf0c), ==, BIT(2));
    qtest_writel(qts, CMU + 0xf00, BIT(16));
    g_assert_cmphex(qtest_readl(qts, CMU + 0xf0c), ==, BIT(2) | BIT(4));
    qtest_writel(qts, CMU + 0xf00, 0);
    g_assert_cmphex(qtest_readl(qts, CMU + 0xf0c), ==, BIT(2));
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, PRCM + 0x184), ==, 0x30040000);
    qtest_quit(qts);
}

static void test_nand_idma(void)
{
    g_autofree char *path = NULL;
    int fd = g_file_open_tmp("qemu-d33x-nand-XXXXXX", &path, NULL);
    QTestState *qts;
    const uint32_t interrupts = BIT(12) | BIT(22) | BIT(23);
    const uint8_t command[] = { 0x9f, 0 };
    const uint8_t jedec[] = { 0xef, 0xaa, 0x21 };
    uint8_t response[sizeof(jedec)];

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, 65536 * W25N01GV_PAGE_BYTES), ==, 0);
    close(fd);
    qts = qtest_initf(MACHINE " -drive if=none,format=raw,id=nand,file=%s "
                      "-device w25n01gv,bus=qspi0,drive=nand", path);
    qtest_writel(qts, QSPI + 0x04, 0x9b);
    g_assert_cmphex(qtest_readl(qts, QSPI + 0x04), ==, 0);
    qtest_writel(qts, CMU + 0xf80, 0x00052700);
    qtest_writel(qts, CMU + 0x460, 0x01230007);
    qtest_memwrite(qts, SRAM, command, sizeof(command));
    qtest_writel(qts, QSPI + 0x04, 0x9b);
    qtest_writel(qts, QSPI + 0x10, interrupts);
    qtest_writel(qts, QSPI + 0x8c, sizeof(command));
    qtest_writel(qts, QSPI + 0x90, sizeof(jedec));
    qtest_writel(qts, QSPI + 0x94, SRAM);
    qtest_writel(qts, QSPI + 0x98, SRAM + 0x100);
    qtest_writel(qts, QSPI + 0x30, sizeof(command) + sizeof(jedec));
    qtest_writel(qts, QSPI + 0x34, sizeof(command));
    qtest_writel(qts, QSPI + 0x08, 0x80000104);
    qtest_memread(qts, SRAM + 0x100, response, sizeof(response));
    g_assert_cmpmem(response, sizeof(response), jedec, sizeof(jedec));
    g_assert_cmphex(qtest_readl(qts, QSPI + 0x14) & interrupts, ==, interrupts);
    g_assert_cmphex(qtest_readl(qts, PLIC_PENDING_80) & BIT(16), ==, BIT(16));
    qtest_writel(qts, QSPI + 0x14, interrupts);
    qtest_writel(qts, CMU + 0x460, 0);
    qtest_writel(qts, CMU + 0x460, 0x01230007);
    g_assert_cmphex(qtest_readl(qts, QSPI + 0x04), ==, 0x80);
    qtest_quit(qts);
    unlink(path);
}

static void qspi_start(QTestState *qts, hwaddr base, unsigned count,
                       unsigned tx_count)
{
    qtest_writel(qts, base + 0x30, count);
    qtest_writel(qts, base + 0x34, tx_count);
    qtest_writel(qts, base + 0x08, BIT(31) | 0x144);
}

static void test_qspi_nor_idma(void)
{
    g_autofree char *path = NULL;
    int fd = g_file_open_tmp("qemu-d33x-nor-XXXXXX", &path, NULL);
    const unsigned done = BIT(22) | BIT(12);
    const unsigned error = BIT(20);
    const hwaddr ddr_end = DDR + (D33X_DEMO132_DDR_MIB << 20);
    const unsigned ddr_prefix = 4099;
    uint8_t expected[8192];
    uint8_t received[sizeof(expected)];
    QTestState *qts;

    g_assert_cmpint(fd, >=, 0);
    for (unsigned index = 0; index < sizeof(expected); index++) {
        expected[index] = index ^ (index >> 8);
    }
    g_assert_cmpint(write(fd, expected, sizeof(expected)), ==,
                    sizeof(expected));
    g_assert_cmpint(ftruncate(fd, 8 << 20), ==, 0);
    close(fd);
    qts = qtest_initf(MACHINE " -drive if=none,format=raw,id=nor,file=%s "
                      "-device w25q64,bus=qspi0,drive=nor", path);
    qtest_writel(qts, CMU + 0xf80, 0x00052700);
    qtest_writel(qts, CMU + 0x460, 0x01230007);
    qtest_writel(qts, QSPI + 0x04, 0x8b);
    qtest_writel(qts, QSPI + 0x10, done | error);
    qtest_writel(qts, QSPI + 0x90, sizeof(expected));
    qtest_writel(qts, QSPI + 0x98, DDR);
    qtest_writel(qts, QSPI + 0x30, sizeof(expected) + 4);
    qtest_writel(qts, QSPI + 0x34, 4);
    qtest_writel(qts, QSPI + 0x08, 0x80000104);
    qtest_writel(qts, QSPI + 0x200, 0x03);
    g_assert_cmphex(qtest_readl(qts, QSPI + 0x14) & (done | error), ==, 0);
    qtest_clock_step(qts, 4000);
    g_assert_cmphex(qtest_readl(qts, QSPI + 0x14) & (done | error), ==,
                    done);
    g_assert_cmpuint(qtest_readl(qts, QSPI + 0x90), ==, 0);
    qtest_memread(qts, DDR, received, sizeof(received));
    g_assert_cmpmem(received, sizeof(received), expected, sizeof(expected));

    qtest_writel(qts, QSPI + 0x14, done);
    qtest_writel(qts, QSPI + 0x90, sizeof(expected));
    qtest_writel(qts, QSPI + 0x98, 0);
    qtest_writel(qts, QSPI + 0x08, 0x80000104);
    qtest_writel(qts, QSPI + 0x200, 0x03);
    qtest_clock_step(qts, 4000);
    g_assert_cmphex(qtest_readl(qts, QSPI + 0x14) & (done | error), ==,
                    error);
    g_assert_cmpuint(qtest_readl(qts, QSPI + 0x90), ==, sizeof(expected));

    qtest_writel(qts, QSPI + 0x14, error);
    qtest_writel(qts, QSPI + 0x90, sizeof(expected));
    qtest_writel(qts, QSPI + 0x98, ddr_end - ddr_prefix);
    qtest_writel(qts, QSPI + 0x08, 0x80000104);
    qtest_writel(qts, QSPI + 0x200, 0x03);
    qtest_clock_step(qts, 40000);
    g_assert_cmphex(qtest_readl(qts, QSPI + 0x14) & (done | error), ==,
                    error);
    g_assert_cmpuint(qtest_readl(qts, QSPI + 0x90), ==,
                     sizeof(expected) - ddr_prefix);
    g_assert_cmphex(qtest_readl(qts, QSPI + 0x98), ==, ddr_end);
    qtest_memread(qts, ddr_end - ddr_prefix, received, ddr_prefix);
    g_assert_cmpmem(received, ddr_prefix, expected, ddr_prefix);

    qtest_writel(qts, QSPI + 0x14, error);
    memset(received, 0xcc, sizeof(received));
    qtest_memwrite(qts, DDR, received, sizeof(received));
    qtest_writel(qts, QSPI + 0x90, 4097);
    qtest_writel(qts, QSPI + 0x98, DDR);
    qtest_writel(qts, QSPI + 0x08, 0x80000104);
    qtest_writel(qts, QSPI + 0x200, 0x03);
    qtest_clock_step(qts, 40000);
    g_assert_cmphex(qtest_readl(qts, QSPI + 0x14) & (done | error), ==,
                    BIT(22) | error);
    g_assert_cmpuint(qtest_readl(qts, QSPI + 0x90), ==, 0);
    g_assert_cmphex(qtest_readl(qts, QSPI + 0x98), ==, DDR + 4097);
    qtest_memread(qts, DDR, received, 4098);
    g_assert_cmpmem(received, 4097, expected, 4097);
    g_assert_cmphex(received[4097], ==, 0xcc);
    qtest_quit(qts);
    unlink(path);
}

static void test_qspi_dma(gconstpointer opaque)
{
    bool rt = GPOINTER_TO_UINT(opaque);
    const uint32_t gates = BIT(24) | BIT(21) | BIT(17) | BIT(16);
    const hwaddr cmu = rt ? PRCM : CMU;
    const hwaddr dma = rt ? 0x01000000 : DMA0;
    const uint32_t desc = SRAM + 0x200;
    const uint32_t source = DDR + 0x1000;
    const uint32_t dest = DDR + 0x2000;
    uint8_t payload[128], response[sizeof(payload)];
    QTestState *qts = qtest_init(rt ? MACHINE " -device w25q64,bus=r-spi" :
                               MACHINE
                               " -device w25q64,bus=qspi0"
                               " -device w25q64,bus=qspi1"
                               " -device w25q64,bus=qspi2"
                               " -device w25q64,bus=qspi3");

    qtest_writel(qts, CMU + 0xf80, 0x00052700);
    if (rt) {
        qtest_writel(qts, PRCM + 0xff0, BIT(27) | 9);
    }
    qtest_writel(qts, cmu + 0x400, BIT(24) | BIT(22) | BIT(21));
    qtest_writel(qts, dma, BIT(2));
    for (unsigned index = 0; index < (rt ? 1 : 4); index++) {
        hwaddr base = rt ? 0x01400000 : QSPI + index * 0x1000;
        hwaddr clock = cmu + 0x460 + index * 4;
        uint32_t port = rt ? 20 : 49 + index;
        uint32_t tx_task[] = {
            cpu_to_le32(0xa1c86688), cpu_to_le32((port << 16) | BIT(10) | 1),
            cpu_to_le32(128), cpu_to_le32(source),
            cpu_to_le32(base + ARTINCHIP_QSPI_TXD),
            cpu_to_le32(sizeof(payload)), 0, cpu_to_le32(0xfffffffc),
        };
        uint32_t rx_task[] = {
            cpu_to_le32(0xa1c86688), cpu_to_le32(BIT(26) | BIT(16) | port),
            cpu_to_le32(128), cpu_to_le32(base + ARTINCHIP_QSPI_RXD),
            cpu_to_le32(dest), cpu_to_le32(sizeof(response)), 0,
            cpu_to_le32(0xfffffffc),
        };

        for (unsigned byte = 0; byte < sizeof(payload); byte++) {
            payload[byte] = byte ^ (0xac + index);
        }
        qtest_memwrite(qts, source, payload, sizeof(payload));
        qtest_memset(qts, dest, 0, sizeof(response));
        g_assert_cmphex(qtest_readl(qts, base + 0x04), ==, 0);
        qtest_writel(qts, clock, gates);
        qtest_writel(qts, base + 0x04, 0x83);
        qtest_writel(qts, base + 0x08, 0x1c4);
        qspi_start(qts, base, 1, 1);
        qtest_writeb(qts, base + ARTINCHIP_QSPI_TXD, 0x06);
        qtest_writel(qts, base + 0x08, 0x1c4);
        qspi_start(qts, base, 4, 4);
        qtest_writel(qts, base + ARTINCHIP_QSPI_TXD, 0x00000002);
        qspi_start(qts, base, sizeof(payload), sizeof(payload));
        qtest_memwrite(qts, desc, tx_task, sizeof(tx_task));
        qtest_writel(qts, dma + 0x108, desc);
        qtest_writel(qts, dma + 0x100, 1);
        qtest_clock_step(qts, 10000);
        g_assert_cmphex(qtest_readl(qts, dma + 0x40), ==, 0);
        qtest_writel(qts, base + 0x18, BIT(24) | (16 << 16));
        qtest_clock_step(qts, 100000);
        g_assert_cmphex(qtest_readl(qts, dma + 0x40), ==, 7);
        qtest_writel(qts, dma + 0x40, 7);
        qtest_writel(qts, base + 0x08, 0x1c4);

        qspi_start(qts, base, 4, 4);
        qtest_writel(qts, base + ARTINCHIP_QSPI_TXD, 0x00000003);
        qtest_writel(qts, base + 0x14, BIT(12));
        qtest_writel(qts, base + 0x10, BIT(12));
        qtest_writel(qts, base + 0x18, BIT(8) | 48);
        qspi_start(qts, base, sizeof(response), 0);
        qtest_memwrite(qts, desc, rx_task, sizeof(rx_task));
        qtest_writel(qts, dma + 0x108, desc);
        qtest_writel(qts, dma + 0x100, 1);
        qtest_clock_step(qts, 100000);
        g_assert_cmphex(qtest_readl(qts, dma + 0x40), ==, 7);
        g_assert_cmphex(qtest_readl(qts, base + 0x14) & BIT(12), ==, BIT(12));
        if (!rt) {
            g_assert_true(qtest_readl(qts, PLIC_PENDING_80) & BIT(16 + index));
        }
        qtest_writel(qts, dma + 0x40, 7);
        qtest_writel(qts, base + 0x08, 0x1c4);
        qtest_memread(qts, dest, response, sizeof(response));
        g_assert_cmpmem(response, sizeof(response), payload, sizeof(payload));
        qtest_writel(qts, clock, gates & ~BIT(21));
        g_assert_cmphex(qtest_readl(qts, base + 0x04), ==, 0);
        qtest_writel(qts, clock, gates);
        g_assert_cmphex(qtest_readl(qts, base + 0x04), ==, 0x83);
        qtest_writel(qts, clock, 0);
        qtest_writel(qts, clock, gates);
        g_assert_cmphex(qtest_readl(qts, base + 0x04), ==, 0x80);
    }
    qtest_quit(qts);
}

static void test_i2s_dma(gconstpointer opaque)
{
    unsigned index = GPOINTER_TO_UINT(opaque);
    const hwaddr base = 0x18600000 + index * 0x1000;
    const hwaddr gate = CMU + 0x820 + index * 4;
    const unsigned port = 113 + index;
    const uint32_t clocks = BIT(24) | BIT(20) | BIT(17) | BIT(16);
    const uint32_t source = DDR + 0x1000;
    const uint32_t dest = DDR + 0x2000;
    const uint32_t desc = SRAM + 0x200;
    const uint32_t width = (2 << 28) | (2 << 12);
    const uint32_t tx[] = {
        0xa1c86688, width | BIT(25) | (port << 16) | BIT(10) | 1, 128,
        source, base + 0x20, 32, 0, 0xfffffffc,
    };
    const uint32_t rx[] = {
        0xa1c86688, width | BIT(26) | BIT(16) | BIT(9) | port, 128,
        base + 0x10, dest, 28, 0, 0xfffffffc,
    };
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, CMU + 0x400, BIT(24) | BIT(22) | BIT(21));
    qtest_writel(qts, CMU + 0xf90, 0x00052700);
    qtest_writel(qts, gate, clocks);
    g_assert_cmphex(qtest_readl(qts, base + 0x74), ==, 0x100);
    qtest_writel(qts, base + 0x04, 0x1f77);
    qtest_writel(qts, base + 0x14, 0x40005);
    qtest_writel(qts, base + 0x24, 0x20);
    qtest_writel(qts, base + 0x30, 0x11);
    qtest_writel(qts, base + 0x34, 0x110003);
    qtest_writel(qts, base + 0x48, 0x76543210);
    qtest_writel(qts, base + 0x64, 0x110000);
    qtest_writel(qts, base + 0x6c, 0x76543210);
    for (unsigned sample = 0; sample < 8; sample++) {
        qtest_writel(qts, source + sample * 4, 0x87654320 + sample);
    }
    for (unsigned word = 0; word < ARRAY_SIZE(tx); word++) {
        qtest_writel(qts, desc + word * 4, tx[word]);
        qtest_writel(qts, desc + 0x20 + word * 4, rx[word]);
    }
    qtest_writel(qts, DMA0 + 0x108, desc);
    qtest_writel(qts, DMA0 + 0x100, 1);
    qtest_writel(qts, DMA0 + 0x188, desc + 0x20);
    qtest_writel(qts, DMA0 + 0x180, 1);
    qtest_writel(qts, base + 0x1c, 0x89);
    qtest_writel(qts, gate, clocks & ~BIT(16));
    qtest_writel(qts, base, 0x6011f);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, base + 0x2c), ==, 0);
    qtest_writel(qts, gate, clocks);
    qtest_clock_step(qts, 1000000);
    g_assert_cmpuint(qtest_readl(qts, base + 0x2c), ==, 8);
    for (unsigned sample = 0; sample < 7; sample++) {
        g_assert_cmphex(qtest_readl(qts, dest + sample * 4), ==,
                        0x87654320 + sample);
    }
    g_assert_cmphex(qtest_readl(qts, base + 0x10), ==, 0x87654327);
    g_assert_true(qtest_readl(qts, PLIC + 0x100c) & BIT(16 + index));
    qtest_writel(qts, gate, clocks & ~BIT(24));
    qtest_writel(qts, gate, clocks);
    g_assert_cmphex(qtest_readl(qts, base), ==, 0x60000);
    g_assert_cmphex(qtest_readl(qts, base + 0x2c), ==, 0);
    qtest_quit(qts);
}

static void test_ce_aes(void)
{
    const unsigned gates = BIT(24) | BIT(22) | BIT(21) | BIT(17) | BIT(16);
    const unsigned pending = PLIC + 0x1000 + CE_IRQ / 32 * 4;
    const unsigned enable = PLIC + 0x2000 + CE_IRQ / 32 * 4;
    const unsigned claim = PLIC + 0x200004;
    const uint32_t desc = DDR + 0x1000;
    const uint32_t key_addr = desc + 0x100;
    const uint32_t src = desc + 0x200;
    const uint32_t dst = desc + 0x300;
    const uint32_t counter_in = desc + 0x400;
    const uint32_t counter_out = desc + 0x500;
    const uint8_t key[] = {
        0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6,
        0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c,
    };
    const uint8_t plain[] = {
        0x6b, 0xc1, 0xbe, 0xe2, 0x2e, 0x40, 0x9f, 0x96,
        0xe9, 0x3d, 0x7e, 0x11, 0x73, 0x93, 0x17, 0x2a,
    };
    const uint8_t cipher[] = {
        0x3a, 0xd7, 0x7b, 0xb4, 0x0d, 0x7a, 0x36, 0x60,
        0xa8, 0x9e, 0xca, 0xf3, 0x24, 0x66, 0xef, 0x97,
    };
    const uint8_t ctr_cipher[] = {
        0x87, 0x4d, 0x61, 0x91, 0xb6, 0x20, 0xe3, 0x26,
        0x1b, 0xef, 0x68, 0x64, 0x99, 0x0d, 0xb6, 0xce,
    };
    const uint8_t counter[] = {
        0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7,
        0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff,
    };
    const uint8_t xts_cipher[] = {
        0xc4, 0x54, 0x18, 0x5e, 0x6a, 0x16, 0x93, 0x6e,
        0x39, 0x33, 0x40, 0x38, 0xac, 0xef, 0x83, 0x8b,
        0xfb, 0x18, 0x6f, 0xff, 0x74, 0x80, 0xad, 0xc4,
        0x28, 0x93, 0x82, 0xec, 0xd6, 0xd3, 0x94, 0xf0,
    };
    const uint8_t xts_tweak[16] = { 0x33, 0x33, 0x33, 0x33, 0x33 };
    uint8_t xts_key[32], xts_plain[32], xts_actual[32];
    uint32_t tail[16];
    uint8_t next_counter[sizeof(counter)];
    uint32_t task[] = {
        [0] = cpu_to_le32(BIT(20)), [1] = cpu_to_le32(key_addr),
        [9] = cpu_to_le32(3), [10] = cpu_to_le32(sizeof(plain)),
        [11] = cpu_to_le32(src), [12] = cpu_to_le32(sizeof(plain)),
        [13] = cpu_to_le32(dst), [14] = cpu_to_le32(sizeof(plain)), [15] = 0,
    };
    uint8_t actual[sizeof(cipher)];
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, CMU + 0xf10, BIT(16) | BIT(18) | (49 << 8));
    qtest_writel(qts, CMU + 0x418, gates & ~BIT(22));
    qtest_writel(qts, CE, 1);
    g_assert_cmphex(qtest_readl(qts, CE), ==, 0);
    qtest_writel(qts, CMU + 0x418, gates);
    qtest_writel(qts, PLIC + CE_IRQ * 4, 1);
    qtest_writel(qts, enable, BIT(CE_IRQ % 32));
    qtest_memwrite(qts, key_addr, key, sizeof(key));
    qtest_memwrite(qts, src, plain, sizeof(plain));
    qtest_memwrite(qts, desc, task, sizeof(task));
    qtest_writel(qts, CE, 1);
    qtest_writel(qts, CE + 8, desc);
    qtest_writel(qts, CE + 12, BIT(31));
    g_assert_cmphex(qtest_readl(qts, CE + 20), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CE + 4), ==, 1);
    qtest_memread(qts, dst, actual, sizeof(actual));
    g_assert_cmpmem(actual, sizeof(actual), cipher, sizeof(cipher));
    g_assert_true(qtest_readl(qts, pending) & BIT(CE_IRQ % 32));
    g_assert_cmpuint(qtest_readl(qts, claim), ==, CE_IRQ);
    qtest_writel(qts, CE + 4, 1);
    qtest_writel(qts, claim, CE_IRQ);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);

    qtest_memwrite(qts, counter_in, counter, sizeof(counter));
    qtest_writel(qts, desc, BIT(20) | 2);
    qtest_writel(qts, desc + 8, counter_in);
    qtest_writel(qts, desc + 12, counter_out);
    qtest_writel(qts, CE + 12, BIT(31) | 2);
    g_assert_cmphex(qtest_readl(qts, CE + 20), ==, 0);
    qtest_memread(qts, dst, actual, sizeof(actual));
    g_assert_cmpmem(actual, sizeof(actual), ctr_cipher, sizeof(ctr_cipher));
    memcpy(next_counter, counter, sizeof(counter));
    next_counter[14] = 0xff;
    next_counter[15] = 0;
    qtest_memread(qts, counter_out, actual, sizeof(actual));
    g_assert_cmpmem(actual, sizeof(actual), next_counter, sizeof(next_counter));
    qtest_memread(qts, counter_in, actual, sizeof(actual));
    g_assert_cmpmem(actual, sizeof(actual), counter, sizeof(counter));

    qtest_writel(qts, CE + 12, BIT(31) | 0x04);
    g_assert_cmphex(qtest_readl(qts, CE + 20), ==, 1);
    qtest_memread(qts, dst, actual, sizeof(actual));
    g_assert_cmpmem(actual, sizeof(actual), ctr_cipher, sizeof(ctr_cipher));

    memset(xts_key, 0x11, 16);
    memset(xts_key + 16, 0x22, 16);
    memset(xts_plain, 0x44, sizeof(xts_plain));
    qtest_memwrite(qts, key_addr, xts_key, sizeof(xts_key));
    qtest_memwrite(qts, counter_in, xts_tweak, sizeof(xts_tweak));
    qtest_memwrite(qts, src, xts_plain, sizeof(xts_plain));
    task[0] = cpu_to_le32(BIT(20) | 3);
    task[2] = cpu_to_le32(counter_in);
    task[9] = cpu_to_le32(1);
    task[15] = cpu_to_le32(desc + sizeof(task));
    memcpy(tail, task, sizeof(tail));
    tail[9] = cpu_to_le32(2);
    tail[11] = cpu_to_le32(src + 16);
    tail[13] = cpu_to_le32(dst + 16);
    tail[15] = 0;
    qtest_memwrite(qts, desc, task, sizeof(task));
    qtest_memwrite(qts, desc + sizeof(task), tail, sizeof(tail));
    qtest_writel(qts, CE + 12, BIT(31) | 3);
    g_assert_cmphex(qtest_readl(qts, CE + 20), ==, 0);
    qtest_memread(qts, dst, xts_actual, sizeof(xts_actual));
    g_assert_cmpmem(xts_actual, sizeof(xts_actual),
                    xts_cipher, sizeof(xts_cipher));

    qtest_writel(qts, desc, BIT(20) | BIT(8) | 3);
    qtest_writel(qts, desc + 36, 3);
    qtest_writel(qts, desc + 44, dst);
    qtest_writel(qts, desc + 48, sizeof(xts_cipher));
    qtest_writel(qts, desc + 52, dst);
    qtest_writel(qts, desc + 56, sizeof(xts_cipher));
    qtest_writel(qts, desc + 60, 0);
    qtest_writel(qts, CE + 12, BIT(31) | 3);
    g_assert_cmphex(qtest_readl(qts, CE + 20), ==, 0);
    qtest_memread(qts, dst, xts_actual, sizeof(xts_actual));
    g_assert_cmpmem(xts_actual, sizeof(xts_actual),
                    xts_plain, sizeof(xts_plain));
    qtest_writel(qts, desc + 36, 2);
    qtest_writel(qts, CE + 12, BIT(31) | 3);
    g_assert_cmphex(qtest_readl(qts, CE + 20), ==, 2);

    qtest_writel(qts, CE + 8, desc + 4);
    qtest_writel(qts, CE + 12, BIT(31));
    g_assert_cmphex(qtest_readl(qts, CE + 20), ==, 8);
    qtest_writel(qts, CMU + 0x418, gates & ~BIT(24));
    qtest_writel(qts, CMU + 0x418, gates);
    g_assert_cmphex(qtest_readl(qts, CE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CE + 4), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CE + 20), ==, 0);
    qtest_quit(qts);
}

static void test_sid_v21(void)
{
    const uint32_t feature = 0x13579bdf;
    const uint32_t timing[] = {
        0x02020100, 0x01204833, 0x000c2248,
        0x20010040, 0x32181803, 0x00003312,
    };
    QTestState *qts = qtest_init(MACHINE
                                " -global artinchip-sid.feature-word=0x13579bdf");

    g_assert_cmphex(qtest_readl(qts, SID + 0xfc), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SID + 0x224), ==, 0);
    qtest_writel(qts, CMU + 0x904, BIT(20));
    g_assert_cmphex(qtest_readl(qts, SID + 0xfc), ==, 0x201);
    g_assert_cmphex(qtest_readl(qts, SID + 0x00), ==, 0);
    for (unsigned index = 0; index < ARRAY_SIZE(timing); index++) {
        qtest_writel(qts, SID + 0x10 + index * 4, timing[index]);
        g_assert_cmphex(qtest_readl(qts, SID + 0x10 + index * 4), ==,
                        timing[index]);
    }
    g_assert_cmphex(qtest_readl(qts, SID + 0x224), ==, feature);
    qtest_writel(qts, CMU + 0x904, BIT(20) | BIT(16));
    qtest_writel(qts, SID + 0x04, 0x24);
    qtest_writel(qts, SID + 0x00, 0x0a1c0010);
    g_assert_cmphex(qtest_readl(qts, SID + 0x00), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SID + 0x0c), ==, feature);
    qtest_writel(qts, SID + 0x04, 0x124);
    qtest_writel(qts, SID + 0x00, 0x0a1c0010);
    g_assert_cmphex(qtest_readl(qts, SID + 0x0c), ==, 0);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, SID + 0xfc), ==, 0);
    qtest_writel(qts, CMU + 0x904, BIT(20) | BIT(16));
    g_assert_cmphex(qtest_readl(qts, SID + 0x1c), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SID + 0x224), ==, feature);
    qtest_quit(qts);
}

static void test_ddr_apb(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint64_t controller = 0x18400000;
    const uint64_t phy = 0x18500000;
    const uint32_t apb = BIT(25) | BIT(20);

    g_assert_cmphex(qtest_readl(qts, phy + 0x288), ==, 0);
    qtest_writel(qts, CMU + 0xfe8, 0xa1c00210);
    qtest_writel(qts, CMU + 0x210, apb);
    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, apb);

    qtest_writel(qts, controller + 0x320, 0);
    g_assert_cmphex(qtest_readl(qts, controller + 0x324), ==, 0);
    qtest_writel(qts, controller + 0x324, 1);
    g_assert_cmphex(qtest_readl(qts, controller + 0x324), ==, 0);
    qtest_writel(qts, controller, 0x1040401);
    qtest_writel(qts, controller + 0x1b0, BIT(5) | BIT(0));
    qtest_writel(qts, controller + 0x320, 1);
    g_assert_cmphex(qtest_readl(qts, controller + 0x324), ==, 1);
    g_assert_cmphex(qtest_readl(qts, controller + 0x1bc), ==, 0);
    g_assert_cmphex(qtest_readl(qts, controller), ==, 0x1040401);

    qtest_writel(qts, phy + 0xc0, 0x01234567);
    qtest_writew(qts, phy + 0xc0, 0x89ab);
    g_assert_cmphex(qtest_readl(qts, phy + 0xc0), ==, 0x012389ab);
    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, BIT(20));
    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, apb);
    g_assert_cmphex(qtest_readl(qts, phy + 0xc0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, controller), ==, 0x1040401);
    qtest_writel(qts, CMU + 0xfe8, 0xa1c00210);
    qtest_writel(qts, CMU + 0x210, BIT(20));
    qtest_writel(qts, CMU + 0xfe8, 0xa1c00210);
    qtest_writel(qts, CMU + 0x210, apb);
    g_assert_cmphex(qtest_readl(qts, controller), ==, 0);
    g_assert_cmphex(qtest_readl(qts, controller + 0x1b0), ==, 0);
    qtest_quit(qts);
}

static void test_ddr_dfi(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint64_t controller = 0x18400000;
    const uint64_t phy = 0x18500000;
    const uint32_t gate = BIT(25) | BIT(24) | BIT(20) | BIT(16);

    qtest_writel(qts, CMU + 0xfe8, 0xa1c00210);
    qtest_writel(qts, CMU + 0x210, gate);
    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, gate);
    qtest_writel(qts, controller + 0x320, 0);
    qtest_writel(qts, controller + 0x1b0, BIT(5) | BIT(0));
    g_assert_cmphex(qtest_readl(qts, controller + 0x1bc), ==, 0);
    qtest_writel(qts, controller + 0x320, 1);
    g_assert_cmphex(qtest_readl(qts, controller + 0x1bc), ==, 0);
    g_assert_cmphex(qtest_readl(qts, phy + 0x15c), ==, 0);

    qtest_writel(qts, CMU + 0xf80, 0x00052700);
    g_assert_cmphex(qtest_readl(qts, controller + 0x1bc), ==, 1);
    g_assert_cmphex(qtest_readl(qts, controller + 0x04), ==, 0);
    qtest_writel(qts, controller + 0x320, 0);
    qtest_writel(qts, controller + 0x1b0, BIT(0));
    g_assert_cmphex(qtest_readl(qts, controller + 0x04), ==, 0);
    qtest_writel(qts, controller + 0x320, 1);
    g_assert_cmphex(qtest_readl(qts, controller + 0x04), ==, 1);
    g_assert_cmphex(qtest_readl(qts, phy + 0x15c), ==, 1);

    qtest_writel(qts, controller + 0x320, 0);
    qtest_writel(qts, controller + 0x1b0, 0);
    qtest_writel(qts, controller + 0x320, 1);
    g_assert_cmphex(qtest_readl(qts, controller + 0x04), ==, 1);

    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, gate & ~BIT(24));
    g_assert_cmphex(qtest_readl(qts, controller + 0x1bc), ==, 0);
    g_assert_cmphex(qtest_readl(qts, controller + 0x04), ==, 0);
    g_assert_cmphex(qtest_readl(qts, phy + 0x15c), ==, 0);
    qtest_quit(qts);
}

static void test_ddr_zq_pending(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const hwaddr phy = 0x18500000;
    const uint32_t apb = BIT(25) | BIT(20);

    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, apb);
    g_assert_cmphex(qtest_readl(qts, phy + 0x164), ==, 0);

    qtest_writel(qts, phy + 0x98, 0x80db);
    qtest_writel(qts, phy + 0x9c, 0x80aa);
    qtest_writel(qts, phy + 0x94, 0x1ff0fc00);
    qtest_writew(qts, phy + 0x94, 0xfc01);
    g_assert_cmphex(qtest_readl(qts, phy + 0x94), ==, 0x1ff0fc01);
    g_assert_cmphex(qtest_readl(qts, phy + 0x98), ==, 0x80db);
    g_assert_cmphex(qtest_readl(qts, phy + 0x9c), ==, 0x80aa);
    g_assert_cmphex(qtest_readl(qts, phy + 0x164), ==, 0);
    g_assert_cmphex(qtest_readw(qts, phy + 0x166), ==, 0);

    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, BIT(20));
    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, apb);
    g_assert_cmphex(qtest_readl(qts, phy + 0x94), ==, 0);
    g_assert_cmphex(qtest_readl(qts, phy + 0x164), ==, 0);
    qtest_quit(qts);
}

static void test_ddr_training_registers(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const hwaddr phy = 0x18500000;
    const uint32_t apb = BIT(25) | BIT(20);

    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, apb);
    qtest_writew(qts, phy + 0xc6, BIT(1));
    g_assert_cmphex(qtest_readl(qts, phy + 0xc4), ==, BIT(17));
    qtest_writel(qts, phy + 0x04, 0x40444690);
    g_assert_cmphex(qtest_readl(qts, phy + 0x174), ==, 0);
    qtest_writel(qts, phy + 0x04, 0x40444609);
    g_assert_cmphex(qtest_readw(qts, phy + 0x174), ==, 0);
    qtest_writel(qts, phy + 0x258, 0x1f000000);
    qtest_writel(qts, phy + 0x358, 0x1f000000);
    g_assert_cmphex(qtest_readl(qts, phy + 0x258), ==, 0x1f000000);
    g_assert_cmphex(qtest_readl(qts, phy + 0x358), ==, 0x1f000000);
    qtest_writel(qts, phy + 0xa4, 0x201);
    g_assert_cmphex(qtest_readl(qts, phy + 0x158), ==, 0);
    qtest_writel(qts, phy + 0xb0, BIT(1));
    g_assert_cmphex(qtest_readl(qts, phy + 0xb0), ==, BIT(1));
    g_assert_cmphex(qtest_readl(qts, phy + 0x158), ==, 0);
    qtest_writel(qts, phy + 0x22c, 0x141c262c);
    qtest_writel(qts, phy + 0x32c, 0x18202a30);
    qtest_writew(qts, phy + 0x32e, 0x1f24);
    g_assert_cmphex(qtest_readl(qts, phy + 0x22c), ==, 0x141c262c);
    g_assert_cmphex(qtest_readl(qts, phy + 0x32c), ==, 0x1f242a30);

    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, BIT(20));
    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, apb);
    g_assert_cmphex(qtest_readl(qts, phy + 0xc4), ==, 0);
    g_assert_cmphex(qtest_readl(qts, phy + 0x22c), ==, 0);
    g_assert_cmphex(qtest_readl(qts, phy + 0x32c), ==, 0);
    g_assert_cmphex(qtest_readl(qts, phy + 0x358), ==, 0);
    g_assert_cmphex(qtest_readl(qts, phy + 0xb0), ==, 0);
    qtest_quit(qts);
}

static void test_ddr_demo132_training_replay(void)
{
    QTestState *qts = qtest_init(MACHINE " -global artinchip-d33x-ddr."
                                 "experimental-demo132-training=on");
    const hwaddr controller = 0x18400000;
    const hwaddr phy = 0x18500000;
    const uint32_t gate = BIT(25) | BIT(24) | BIT(20) | BIT(16);

    qtest_writel(qts, CMU + 0xfe8, 0xa1c00210);
    qtest_writel(qts, CMU + 0x210, gate);
    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, gate);
    qtest_writel(qts, CMU + 0xf80, 0x00052700);
    qtest_writel(qts, controller + 0x320, 0);
    qtest_writel(qts, controller + 0x1b0, BIT(5) | BIT(0));
    qtest_writel(qts, controller + 0x320, 1);
    qtest_writel(qts, controller + 0x320, 0);
    qtest_writel(qts, controller + 0x1b0, BIT(0));
    qtest_writel(qts, controller + 0x320, 1);
    g_assert_cmphex(qtest_readl(qts, controller + 0x04), ==, 1);

    qtest_writel(qts, phy + 0x98, 0x80db);
    qtest_writel(qts, phy + 0x94, 0x1ff0fc01);
    g_assert_cmphex(qtest_readl(qts, phy + 0x164), ==, 0);
    qtest_writel(qts, phy + 0x94, 0x1ff0fc00);
    qtest_writel(qts, phy + 0x9c, 0x80aa);
    qtest_writew(qts, phy + 0x94, 0xfc01);
    g_assert_cmphex(qtest_readw(qts, phy + 0x166), ==, 0x1000);
    qtest_writel(qts, phy + 0x94, 0x1ff0fc00);
    g_assert_cmphex(qtest_readl(qts, phy + 0x164), ==, 0);
    g_assert_cmphex(qtest_readl(qts, phy + 0x160), ==, 0x0f0f0505);

    qtest_writel(qts, phy + 0x04, 0x40444609);
    g_assert_cmphex(qtest_readl(qts, phy + 0x174), ==, 0);
    qtest_writel(qts, phy + 0x04, 0x40444690);
    g_assert_cmphex(qtest_readl(qts, phy + 0x174), ==, 0x30800);
    qtest_writel(qts, phy + 0x04, 0x40444680);
    g_assert_cmphex(qtest_readl(qts, phy + 0x174), ==, 0);
    g_assert_cmphex(qtest_readl(qts, phy + 0x380), ==, 0x00210000);
    qtest_writel(qts, phy + 0x04, 0x40444609);
    g_assert_cmphex(qtest_readl(qts, phy + 0x174), ==, 0x403);
    qtest_writel(qts, phy + 0x04, 0x40444608);
    g_assert_cmphex(qtest_readl(qts, phy + 0x384), ==, 0x33445566);
    qtest_writel(qts, phy + 0xa4, 0x201);
    g_assert_cmphex(qtest_readl(qts, phy + 0x158), ==, 1);
    qtest_writel(qts, phy + 0xa4, 0x200);
    g_assert_cmphex(qtest_readl(qts, phy + 0x158), ==, 0);
    qtest_writel(qts, phy + 0xb0, 0x183);
    g_assert_cmphex(qtest_readl(qts, phy + 0x158), ==, 0);
    qtest_writel(qts, phy + 0xb0, 0x02000183);
    g_assert_cmphex(qtest_readl(qts, phy + 0x158), ==, 0xc0);
    qtest_writel(qts, phy + 0xb0, 0x02000181);
    g_assert_cmphex(qtest_readl(qts, phy + 0x158), ==, 0);
    g_assert_cmphex(qtest_readl(qts, phy + 0x3e4), ==, 0x1a1a1a);

    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, BIT(20));
    qtest_writel(qts, CMU + 0xfe8, 0xa1c00214);
    qtest_writel(qts, CMU + 0x214, gate);
    g_assert_cmphex(qtest_readl(qts, phy + 0x94), ==, 0);
    g_assert_cmphex(qtest_readl(qts, phy + 0x158), ==, 0);
    qtest_writel(qts, phy + 0x04, 0x40444690);
    g_assert_cmphex(qtest_readl(qts, phy + 0x174), ==, 0);
    qtest_quit(qts);
}

static void test_board_registers(void)
{
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, GPIO + 0x780, 0x33b);
    g_assert_cmphex(qtest_readl(qts, GPIO + 0x780), ==, 0x33b);
    qtest_writel(qts, RT_GPIO + 0x90, 0x10321);
    g_assert_cmphex(qtest_readl(qts, RT_GPIO) & BIT(4), ==, BIT(4));
    g_assert_cmphex(qtest_readl(qts, RTC + 0x50), ==, 0x43);
    qtest_writel(qts, PRCM + 0x908, 0);
    g_assert_cmphex(qtest_readl(qts, RTC + 0x50), ==, 0);

    qtest_writel(qts, CMU + 0x800, 0);
    qtest_writel(qts, SYSCFG + 0x400, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, SYSCFG + 0x400), ==, 0);
    qtest_writel(qts, CMU + 0x800, BIT(20));
    qtest_writel(qts, SYSCFG + 0x400, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, SYSCFG + 0x400), ==, 0x1f0dff31);
    g_assert_cmphex(qtest_readl(qts, SYSCFG + 0x44), ==, 0x136);
    qtest_writel(qts, SYSCFG + 0x44, 0xfffffe36);
    g_assert_cmphex(qtest_readl(qts, SYSCFG + 0x44), ==, 0x36);
    qtest_writel(qts, SYSCFG + 0x44, 0x136);
    g_assert_cmphex(qtest_readl(qts, SYSCFG + 0x44), ==, 0x136);
    g_assert_cmphex(qtest_readl(qts, WRI + 0xffc), ==, 0x201);
    g_assert_cmphex(qtest_readl(qts, WRI + 0x10c), ==, 0);
    qtest_writel(qts, WRI + 0x10c, 128);
    g_assert_cmphex(qtest_readl(qts, WRI + 0x10c), ==, 128);
    g_assert_cmphex(qtest_readl(qts, WRI + 0x108), ==, 0);
    qtest_quit(qts);
}

static void test_adcim(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint32_t apb = BIT(20);
    const uint32_t reset_n = BIT(24);

    qtest_writel(qts, CMU + 0x9a0, apb);
    g_assert_cmphex(qtest_readl(qts, ADCIM + 0xffc), ==, 0);
    qtest_writel(qts, CMU + 0x9a0, apb | reset_n);
    g_assert_cmphex(qtest_readl(qts, ADCIM + 0xffc), ==, 0x103);
    g_assert_cmphex(qtest_readl(qts, ADCIM + 4), ==, 0x08002f00);
    g_assert_cmphex(qtest_readl(qts, ADCIM + 8), ==, BIT(6));
    qtest_writel(qts, ADCIM, BIT(6) | BIT(5));
    g_assert_cmphex(qtest_readl(qts, ADCIM), ==, BIT(6));
    qtest_writel(qts, ADCIM + 4, 0x3100ff02);
    g_assert_cmphex(qtest_readl(qts, ADCIM + 4), ==, 0x0800ff02);
    qtest_writel(qts, ADCIM + 4, 0xb100ff02);
    g_assert_cmphex(qtest_readl(qts, ADCIM + 4), ==, 0x3100ff02);

    qtest_writel(qts, CMU + 0x9a0, reset_n);
    qtest_writel(qts, ADCIM, 0);
    g_assert_cmphex(qtest_readl(qts, ADCIM + 0xffc), ==, 0);
    qtest_writel(qts, CMU + 0x9a0, apb | reset_n);
    g_assert_cmphex(qtest_readl(qts, ADCIM), ==, BIT(6));
    qtest_writel(qts, CMU + 0x9a0, apb);
    qtest_writel(qts, CMU + 0x9a0, apb | reset_n);
    g_assert_cmphex(qtest_readl(qts, ADCIM), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ADCIM + 4), ==, 0x08002f00);
    qtest_quit(qts);
}

static void test_gpai(void)
{
    QTestState *qts = qtest_init(MACHINE
                               " -global artinchip-gpai.input-code=0x537");
    const hwaddr channel = GPAI + 0x4c0;
    const hwaddr pending = PLIC + 0x1010;
    const uint32_t apb = BIT(20);
    const uint32_t reset_n = BIT(24);
    const uint32_t channel_irq = BIT(15);
    const uint32_t channel_enable = BIT(23);

    g_assert_cmphex(qtest_readl(qts, GPAI + 0xffc), ==, 0);
    qtest_writel(qts, CMU + 0x9a4, apb | reset_n);
    g_assert_cmphex(qtest_readl(qts, GPAI + 0xffc), ==, 0x202);
    g_assert_cmphex(qtest_readl(qts, GPAI), ==, 16 << 2);
    qtest_writel(qts, GPAI, channel_enable | BIT(0));
    qtest_writel(qts, GPAI + 8, channel_irq);
    qtest_writel(qts, channel + 0x20, BIT(8));
    qtest_writel(qts, channel + 4, BIT(0));
    qtest_writel(qts, channel, 0x2f01);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, GPAI + 0x10), ==, channel_irq);
    g_assert_cmphex(qtest_readl(qts, pending) & BIT(20), ==, BIT(20));
    g_assert_cmphex(qtest_readl(qts, channel + 0x20) >> 24, ==, 1);
    g_assert_cmphex(qtest_readl(qts, channel + 0x24), ==, 0x537);
    g_assert_cmphex(qtest_readl(qts, channel + 0x20) >> 24, ==, 0);
    qtest_writel(qts, GPAI + 0xc, channel_irq);
    g_assert_cmphex(qtest_readl(qts, GPAI + 0x10), ==, 0);
    qtest_writel(qts, GPAI + 8, channel_irq);
    qtest_writel(qts, channel + 4, BIT(16) | BIT(0));
    g_assert_cmphex(qtest_readl(qts, GPAI + 0x10), ==, 0);
    qtest_writel(qts, GPAI + 4, channel_enable);
    g_assert_cmphex(qtest_readl(qts, GPAI), ==, (16 << 2) | BIT(0));
    qtest_writel(qts, CMU + 0x9a4, apb);
    qtest_writel(qts, CMU + 0x9a4, apb | reset_n);
    g_assert_cmphex(qtest_readl(qts, GPAI), ==, 16 << 2);
    g_assert_cmphex(qtest_readl(qts, GPAI + 8), ==, 0);
    qtest_quit(qts);
}

static void test_gpai_dma(void)
{
    const uint32_t channel = GPAI + 0x4c0;
    const uint32_t desc = SRAM + 0x200;
    const uint32_t enable = BIT(15);
    const uint32_t gate = BIT(24) | BIT(20);
    const uint32_t task[] = {
        cpu_to_le32(0xa1c86688),
        cpu_to_le32((2u << 25) | (2u << 12) | 95),
        cpu_to_le32(0x100), cpu_to_le32(channel + 0x24), cpu_to_le32(DDR),
        cpu_to_le32(8), 0, cpu_to_le32(0xfffffffc),
    };
    QTestState *qts = qtest_init(MACHINE
                               " -global artinchip-gpai.input-code=0x537");

    qtest_writel(qts, CMU + 0x400, BIT(24) | BIT(22) | BIT(21));
    qtest_writel(qts, CMU + 0x9a4, gate);
    qtest_writel(qts, GPAI, BIT(23) | BIT(0));
    qtest_writel(qts, channel + 0x20, 2 << 8);
    qtest_writel(qts, GPAI + 0x14, enable);
    qtest_memset(qts, DDR, 0xff, 8);
    qtest_memwrite(qts, desc, task, sizeof(task));
    qtest_writel(qts, DMA0, BIT(2));
    qtest_writel(qts, DMA0 + 0x108, desc);
    qtest_writel(qts, DMA0 + 0x100, 1);

    qtest_writel(qts, channel, 0x2f01);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, GPAI + 0x14), ==, enable);
    g_assert_cmphex(qtest_readl(qts, DDR), ==, UINT32_MAX);
    qtest_writel(qts, GPAI + 0x18, enable);
    qtest_writel(qts, channel, 0x2f01);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, channel + 0x20) >> 24, ==, 2);
    g_assert_cmphex(qtest_readl(qts, DDR), ==, UINT32_MAX);

    qtest_writel(qts, GPAI + 0x14, enable);
    g_assert_cmphex(qtest_readl(qts, GPAI + 0x14), ==, enable | BIT(31));
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, GPAI + 0x14), ==, enable);
    g_assert_cmphex(qtest_readl(qts, DDR), ==, 0x537);
    g_assert_cmphex(qtest_readl(qts, DDR + 4), ==, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, DMA0 + 0x40), ==, 1);

    qtest_writel(qts, channel + 0x20, 1 << 8);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, DDR + 4), ==, 0x537);
    g_assert_cmphex(qtest_readl(qts, channel + 0x20), ==, 1 << 8);
    g_assert_cmphex(qtest_readl(qts, DMA0 + 0x40), ==, 7);
    g_assert_true(qtest_readl(qts, PLIC + 0x1008) & BIT(0));

    qtest_writel(qts, channel, 0x2f01);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, GPAI + 0x14), ==, enable | BIT(31));
    qtest_writel(qts, CMU + 0x9a4, BIT(24));
    g_assert_cmphex(qtest_readl(qts, GPAI + 0x14), ==, 0);
    qtest_writel(qts, CMU + 0x9a4, gate);
    g_assert_cmphex(qtest_readl(qts, GPAI + 0x14), ==, enable | BIT(31));
    qtest_writel(qts, channel + 0x20, BIT(8) | BIT(0));
    g_assert_cmphex(qtest_readl(qts, GPAI + 0x14), ==, enable);
    qtest_writel(qts, CMU + 0x9a4, BIT(20));
    qtest_writel(qts, CMU + 0x9a4, gate);
    g_assert_cmphex(qtest_readl(qts, GPAI + 0x14), ==, 0);
    qtest_quit(qts);
}

static void gpai_set_sample(QTestState *qts, unsigned value)
{
    qtest_qmp_assert_success(qts, "{'execute':'qom-set','arguments':{"
                             "'path':'/machine/soc/gpai',"
                             "'property':'channel15-sample-code',"
                             "'value':%u}}", value);
}

static void test_gpai_alarms(void)
{
    const uint32_t channel = GPAI + 0x4c0;
    const uint32_t claim = PLIC + 0x200004;
    const uint32_t irq_enable = BIT(4) | BIT(5) | BIT(6) | BIT(7);
    const uint32_t channel_mask = BIT(15);
    const uint32_t gate = BIT(24) | BIT(20);
    const struct {
        uint16_t sample;
        uint32_t event;
        unsigned queued;
    } conversions[] = {
        { 0x800, 0,       1 },
        { 0xa00, 0,       2 },
        { 0xa01, BIT(20), 2 },
        { 0x900, 0,       2 },
        { 0x8ff, BIT(21), 3 },
        { 0x2ff, BIT(22), 3 },
        { 0x400, 0,       3 },
        { 0x401, BIT(23), 4 },
    };
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, CMU + 0x9a4, gate);
    qtest_writel(qts, PLIC + 148 * 4, 1);
    qtest_writel(qts, PLIC + 0x2010, BIT(20));
    qtest_writel(qts, GPAI, BIT(23) | BIT(0));
    qtest_writel(qts, GPAI + 8, channel_mask);
    qtest_writel(qts, channel + 4, irq_enable);
    qtest_writel(qts, channel + 8, 1200);
    qtest_writel(qts, channel + 0x10, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, channel + 0x10), ==, 0x3fff3fff);
    qtest_writel(qts, channel + 0x10, 0x09000a00);
    qtest_writel(qts, channel + 0x14, 0x04000300);
    qtest_writel(qts, channel + 0x18, BIT(5) | BIT(4) | BIT(1) | BIT(0));
    qtest_writel(qts, channel, 0x2f02);

    for (unsigned index = 0; index < ARRAY_SIZE(conversions); index++) {
        uint32_t event = conversions[index].event;

        gpai_set_sample(qts, conversions[index].sample);
        qtest_clock_step(qts, 100000);
        g_assert_cmphex(qtest_readl(qts, channel + 4), ==, irq_enable | event);
        g_assert_cmphex(qtest_readl(qts, GPAI + 0x10), ==,
                        event ? channel_mask : 0);
        g_assert_cmpuint(qtest_readl(qts, claim), ==, event ? 148 : 0);
        g_assert_cmpuint(qtest_readl(qts, channel + 0x20) >> 24, ==,
                         conversions[index].queued);
        if (event) {
            qtest_writel(qts, channel + 4, irq_enable | event);
            qtest_writel(qts, claim, 148);
        }
    }

    qtest_writel(qts, channel, 0x2f00);
    g_assert_cmphex(qtest_readl(qts, channel + 0x24), ==, 0x800);
    g_assert_cmphex(qtest_readl(qts, channel + 0x24), ==, 0xa00);
    g_assert_cmphex(qtest_readl(qts, channel + 0x24), ==, 0x8ff);
    g_assert_cmphex(qtest_readl(qts, channel + 0x24), ==, 0x401);
    qtest_writel(qts, CMU + 0x9a4, BIT(20));
    qtest_writel(qts, CMU + 0x9a4, gate);
    g_assert_cmphex(qtest_readl(qts, channel + 0x10), ==, 0);
    g_assert_cmphex(qtest_readl(qts, channel + 0x14), ==, 0);
    g_assert_cmphex(qtest_readl(qts, channel + 0x18), ==, 0);
    qtest_quit(qts);
}

static void test_tsen(void)
{
    const unsigned irq = 150;
    const uint32_t claim = PLIC + 0x200004;
    const uint32_t gate = BIT(24) | BIT(20);
    QTestState *qts = qtest_init(MACHINE);

    g_assert_cmphex(qtest_readl(qts, TSEN + 0xffc), ==, 0);
    qtest_writel(qts, CMU + 0x9ac, gate);
    g_assert_cmphex(qtest_readl(qts, TSEN + 0xffc), ==, 0x121);
    g_assert_cmphex(qtest_readl(qts, TSEN), ==, 0x2f30);
    g_assert_cmphex(qtest_readl(qts, TSEN + 0x10), ==, 0x100);
    g_assert_cmphex(qtest_readl(qts, TSEN + 0x100), ==, 0x82f00);
    g_assert_cmphex(qtest_readl(qts, TSEN + 0x124), ==, 0x016effff);
    qtest_writel(qts, PLIC + irq * 4, 1);
    qtest_writel(qts, PLIC + 0x2010, BIT(22));
    qtest_writel(qts, TSEN, BIT(16) | BIT(17) | BIT(0));
    qtest_writel(qts, TSEN + 4, 3);
    qtest_writel(qts, TSEN + 0x10, 0x30199);
    qtest_writel(qts, TSEN + 0x110, BIT(0));
    qtest_writel(qts, TSEN + 0x100, 0x2f01);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, TSEN + 0x100), ==, 0x82f05);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);
    qtest_clock_step(qts, 50000);
    g_assert_cmphex(qtest_readl(qts, TSEN + 0x100), ==, 0x82f00);
    g_assert_cmpuint(qtest_readl(qts, TSEN + 0x10c), ==, 1930);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, irq);
    qtest_writel(qts, TSEN + 0x110, BIT(16) | BIT(0));
    qtest_writel(qts, claim, irq);

    qtest_writel(qts, TSEN + 0x124, (2 << 16) | 599);
    qtest_writel(qts, TSEN + 0x130, BIT(0));
    qtest_writel(qts, TSEN + 0x120, 0x2f02);
    qtest_clock_step(qts, 90000);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);
    qtest_clock_step(qts, 20000);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, irq);
    g_assert_cmpuint(qtest_readl(qts, TSEN + 0x12c), ==, 1932);
    qtest_writel(qts, TSEN + 0x130, BIT(16) | BIT(0));
    qtest_writel(qts, claim, irq);

    qtest_writel(qts, CMU + 0x9ac, BIT(24));
    qtest_clock_step(qts, 200000);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);
    qtest_writel(qts, CMU + 0x9ac, BIT(20));
    qtest_writel(qts, CMU + 0x9ac, gate);
    g_assert_cmphex(qtest_readl(qts, TSEN + 0x10), ==, 0x100);
    g_assert_cmphex(qtest_readl(qts, TSEN + 0x120), ==, 0x92f00);
    g_assert_cmpuint(qtest_readl(qts, TSEN + 0x12c), ==, 0);
    qtest_quit(qts);
}

static void tsen_set_sample(QTestState *qts, unsigned code)
{
    qtest_qmp_assert_success(qts, "{'execute':'qom-set','arguments':"
                             "{'path':'/machine/soc/tsen',"
                             "'property':'channel0-sample-code','value':%u}}",
                             code);
}

static void test_tsen_alarms(void)
{
    const unsigned irq = 150;
    const uint32_t claim = PLIC + 0x200004;
    const uint32_t channel_irq = TSEN + 0x110;
    const uint32_t alarm_enable = 0xf00;
    const uint32_t alarm_flags = 0xf000000;
    static const struct {
        unsigned code;
        uint32_t flags;
    } samples[] = {
        { 1930, 0 },
        { 2500, BIT(24) },
        { 2100, 0 },
        { 1900, BIT(25) },
        { 1000, BIT(26) },
        { 1300, 0 },
        { 1500, BIT(27) },
    };
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, CMU + 0x9ac, BIT(24) | BIT(20));
    qtest_writel(qts, PLIC + irq * 4, 1);
    qtest_writel(qts, PLIC + 0x2010, BIT(22));
    qtest_writel(qts, TSEN, BIT(16) | BIT(0));
    qtest_writel(qts, TSEN + 4, 1);
    qtest_writel(qts, TSEN + 0x114, BIT(31) | (2000 << 16) | 2200);
    qtest_writel(qts, TSEN + 0x118, BIT(31) | (1400 << 16) | 1200);
    qtest_writel(qts, channel_irq, alarm_enable);
    tsen_set_sample(qts, 2500);
    qtest_writel(qts, TSEN + 0x100, 0x2f01);
    qtest_clock_step(qts, 55000);
    g_assert_cmpuint(qtest_readl(qts, TSEN + 0x10c), ==, 2500);
    g_assert_cmphex(qtest_readl(qts, channel_irq) & alarm_flags, ==, 0);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);

    qtest_writel(qts, TSEN + 0x104, (1 << 16) | 599);
    qtest_writel(qts, TSEN + 0x100, 0x2f02);
    for (unsigned index = 0; index < ARRAY_SIZE(samples); index++) {
        uint32_t flags = samples[index].flags;

        tsen_set_sample(qts, samples[index].code);
        qtest_clock_step(qts, 55000);
        g_assert_cmpuint(qtest_readl(qts, TSEN + 0x10c), ==,
                         samples[index].code);
        g_assert_cmphex(qtest_readl(qts, channel_irq) & alarm_flags, ==, flags);
        g_assert_cmpuint(qtest_readl(qts, claim), ==, flags ? irq : 0);
        qtest_writel(qts, channel_irq,
                     alarm_enable | flags | BIT(16) | BIT(17));
        g_assert_cmphex(qtest_readl(qts, channel_irq), ==, alarm_enable);
        if (flags) {
            qtest_writel(qts, claim, irq);
        }
    }
    qtest_quit(qts);
}

static void test_codec(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint32_t apb = BIT(20);
    const uint32_t reset_n = BIT(24);

    g_assert_cmphex(qtest_readl(qts, CODEC + 0xfc), ==, 0);
    qtest_writel(qts, CMU + 0x830, apb | reset_n);
    g_assert_cmphex(qtest_readl(qts, CODEC + 0xfc), ==, 0x100);
    g_assert_cmphex(qtest_readl(qts, CODEC + 0x84), ==, 0x4000);
    qtest_writel(qts, CODEC + 0x34, BIT(0));
    qtest_writel(qts, CODEC + ARTINCHIP_CODEC_TX_DATA, 0x1234);
    g_assert_cmpuint(qtest_readl(qts, CODEC + 0x3c) >> 16, ==, 127);
    qtest_writel(qts, CMU + 0x830, reset_n);
    qtest_writel(qts, CODEC + ARTINCHIP_CODEC_TX_DATA, 0x4321);
    g_assert_cmphex(qtest_readl(qts, CODEC + 0xfc), ==, 0);
    qtest_writel(qts, CMU + 0x830, apb | reset_n);
    g_assert_cmpuint(qtest_readl(qts, CODEC + 0x3c) >> 16, ==, 127);
    qtest_writel(qts, CMU + 0x830, apb);
    qtest_writel(qts, CMU + 0x830, apb | reset_n);
    g_assert_cmpuint(qtest_readl(qts, CODEC + 0x3c) >> 16, ==, 128);
    qtest_quit(qts);
}

static void codec_dma_start(QTestState *qts, uint32_t config,
                            uint32_t source, uint32_t destination,
                            unsigned length, bool linked)
{
    uint32_t task_address = SRAM + 0x200;
    unsigned chunk = linked ? length / 2 : length;
    uint32_t task[] = {
        cpu_to_le32(0xa1c86688), cpu_to_le32(config), cpu_to_le32(0x100),
        cpu_to_le32(source), cpu_to_le32(destination), cpu_to_le32(chunk),
        cpu_to_le32(0xff0000), cpu_to_le32(0xfffffffc),
    };

    qtest_writel(qts, CMU + 0xf10, 0x08053100);
    qtest_writel(qts, CMU + 0x230, BIT(12));
    qtest_writel(qts, CMU + 0x830, BIT(24) | BIT(20) | BIT(17) | BIT(16));
    qtest_writel(qts, CMU + 0x400, BIT(24) | BIT(22) | BIT(21));
    qtest_memwrite(qts, task_address, task, sizeof(task));
    if (linked) {
        task[3] = cpu_to_le32(source + chunk);
        qtest_memwrite(qts, task_address + sizeof(task), task, sizeof(task));
        qtest_writel(qts, task_address + 28, task_address + sizeof(task));
    }
    qtest_writel(qts, DMA0, 7);
    qtest_writel(qts, DMA0 + 0x108, task_address);
    qtest_writel(qts, DMA0 + 0x100, 1);
    qtest_clock_step(qts, 2000);
    g_assert_cmpuint(qtest_readl(qts, DMA0 + 0x11c), ==, chunk);
    g_assert_cmphex(qtest_readl(qts, DMA0 + 0x40), ==, 0);
}

static void test_codec_dma_playback(void)
{
    g_autofree char *path = NULL;
    g_autofree char *option = NULL;
    g_autofree char *quoted = NULL;
    g_autofree char *wav = NULL;
    uint32_t samples[64];
    gsize size;
    int fd = g_file_open_tmp("d33x-dma-audio-XXXXXX", &path, NULL);
    QTestState *qts;

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    option = g_strdup_printf("wav,id=pcm,path=%s,out.channels=2,"
                             "out.frequency=48000", path);
    quoted = g_shell_quote(option);
    qts = qtest_initf(MACHINE " -audiodev %s"
                      " -global artinchip-codec.audiodev=pcm", quoted);
    for (unsigned index = 0; index < ARRAY_SIZE(samples); index++) {
        samples[index] = cpu_to_le32(0xe0004000);
    }
    qtest_memwrite(qts, DDR, samples, sizeof(samples));
    codec_dma_start(qts, (2u << 28) | (111u << 16) | (2u << 9) | 1,
                    DDR, CODEC + ARTINCHIP_CODEC_TX_DATA, sizeof(samples),
                    true);
    qtest_writel(qts, CODEC + 0x24, 0x30);
    qtest_writel(qts, CODEC + 0x34, 3);
    qtest_writel(qts, CODEC + 0x60, 2);
    qtest_writel(qts, CODEC + 0x38, BIT(7));
    qtest_clock_step(qts, 2000);
    qtest_clock_step(qts, 2000);
    g_assert_cmphex(qtest_readl(qts, DMA0 + 0x40), ==, 7);
    g_assert_cmphex(qtest_readl(qts, PLIC_PENDING_80) & BIT(0), ==, BIT(0));
    qtest_clock_step(qts, 30000000);
    g_assert_cmpuint(qtest_readl(qts, CODEC + 0x4c), ==, ARRAY_SIZE(samples));
    qtest_qmp_assert_success(qts, "{'execute':'quit'}");
    qtest_wait_qemu(qts);
    qtest_quit(qts);

    g_assert_true(g_file_get_contents(path, &wav, &size, NULL));
    g_assert_cmpint(unlink(path), ==, 0);
    g_assert_cmpuint(size, ==, 44 + sizeof(samples));
    g_assert_cmpmem(wav, 4, "RIFF", 4);
    g_assert_cmpmem(wav + 36, 4, "data", 4);
    for (unsigned index = 0; index < ARRAY_SIZE(samples); index++) {
        g_assert_cmpint(abs(lduw_le_p(wav + 44 + index * 4) - 0x4000), <=, 1);
        g_assert_cmpint(abs(lduw_le_p(wav + 46 + index * 4) - 0xe000), <=, 1);
    }
}

static void test_codec_dma_capture(gconstpointer opaque)
{
    bool adc = GPOINTER_TO_INT(opaque);
    unsigned port = adc ? 112 : 111;
    unsigned data = adc ? ARTINCHIP_CODEC_ADC_DATA : ARTINCHIP_CODEC_DMIC_DATA;
    QTestState *qts = qtest_init(MACHINE " -audio driver=none");

    qtest_writel(qts, DDR, UINT32_MAX);
    codec_dma_start(qts, (2u << 25) | (1u << 16) | (1u << 12) | port,
                    CODEC + data, DDR, 4, false);
    qtest_writel(qts, CODEC + (adc ? 0x88 : 0x38), BIT(3));
    qtest_writel(qts, CODEC + (adc ? 0x84 : 0x30), 1);
    qtest_writel(qts, CODEC + (adc ? 0x70 : 0), adc ? BIT(6) : BIT(4));
    qtest_writel(qts, CODEC + 0x60, 1);
    qtest_clock_step(qts, 10000000);
    qtest_clock_step(qts, 2000);
    g_assert_cmphex(qtest_readl(qts, DMA0 + 0x40), ==, 7);
    g_assert_cmphex(qtest_readl(qts, DDR), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, CODEC + (adc ? 0x94 : 0x44)), ==, 2);
    qtest_quit(qts);
}

static void test_codec_dma_ahb_error(gconstpointer opaque)
{
    bool read = GPOINTER_TO_UINT(opaque);
    const uint32_t error = read ? BIT(5) : BIT(6);
    const uint32_t tx_data = CODEC + ARTINCHIP_CODEC_TX_DATA;
    const uint32_t rx_data = CODEC + ARTINCHIP_CODEC_DMIC_DATA;
    QTestState *qts = qtest_init(MACHINE " -audio driver=none");

    qtest_writel(qts, DDR, 0x193a5b7c);
    codec_dma_start(qts, read ? (2u << 25) | BIT(16) | 111 :
                    (111u << 16) | BIT(10) | 1,
                    read ? rx_data : DDR, read ? DDR : tx_data, 4, false);
    qtest_writel(qts, DMA0, error);
    qtest_writel(qts, CODEC + 0x38, read ? BIT(3) : BIT(7));
    qtest_writel(qts, CODEC + (read ? 0x30 : 0x34), read ? 1 : 3);
    if (read) {
        qtest_writel(qts, CODEC, BIT(4));
    } else {
        qtest_writel(qts, CODEC + 0x24, 0x30);
    }
    qtest_writel(qts, CODEC + 0x60, read ? 1 : 2);
    qtest_clock_step(qts, 10000000);
    qtest_clock_step(qts, 2000);
    g_assert_cmphex(qtest_readl(qts, DMA0 + 0x40), ==, error);
    g_assert_cmphex(qtest_readl(qts, DMA0 + 0xa0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DMA0 + 0x11c), ==, 4);
    g_assert_cmphex(qtest_readl(qts, DDR), ==, 0x193a5b7c);
    g_assert_true(qtest_readl(qts, PLIC + 0x1008) & BIT(0));
    qtest_quit(qts);
}

static void test_gtc(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint32_t apb = BIT(20);
    const uint32_t reset_n = BIT(24);

    g_assert_cmphex(qtest_readl(qts, PRCM + 0x90c), ==, apb | reset_n);
    g_assert_cmphex(qtest_readl(qts, GTC + 0xffc), ==, 0x100);
    g_assert_cmphex(qtest_readl(qts, GTC + 0xc0), ==, 0x600);
    qtest_writel(qts, GTC, BIT(0));
    qtest_clock_step(qts, 1000000);
    g_assert_cmpuint(qtest_readl(qts, GTC + 8), ==, 4000);
    qtest_writel(qts, PRCM + 0x90c, reset_n);
    qtest_clock_step(qts, 1000000);
    g_assert_cmpuint(qtest_readl(qts, GTC + 8), ==, 4000);
    qtest_writel(qts, PRCM + 0x90c, apb | reset_n);
    qtest_clock_step(qts, 1000000);
    g_assert_cmpuint(qtest_readl(qts, GTC + 8), ==, 8000);
    qtest_writel(qts, PRCM + 0x90c, apb);
    qtest_writel(qts, PRCM + 0x90c, apb | reset_n);
    g_assert_cmpuint(qtest_readl(qts, GTC + 8), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, GTC), ==, 0);
    qtest_quit(qts);
}

static void test_sdmc(void)
{
    g_autofree char *path = NULL;
    int fd = g_file_open_tmp("qemu-d33x-sd-XXXXXX", &path, NULL);
    QTestState *qts;
    const uint32_t gate = BIT(24) | BIT(21) | BIT(17) | BIT(16) | 7;
    const uint32_t irq = 85;
    const hwaddr claim = PLIC + 0x200004;

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, 4 << 20), ==, 0);
    close(fd);
    qts = qtest_initf(MACHINE " -drive if=none,format=raw,id=card,file=%s "
                      "-device sd-card,bus=sdmc1,drive=card", path);
    qtest_writel(qts, CMU + 0x474, gate);
    g_assert_cmphex(qtest_readl(qts, SDMC1 + 0x50), ==, 0);
    qtest_writel(qts, CMU + 0xf80, 0x00052700);
    g_assert_cmphex(qtest_readl(qts, SDMC1 + 0x50), ==, BIT(7));
    qtest_writel(qts, SDMC1 + 0x34, 1);
    qtest_writel(qts, SDMC1 + 0x08, 0x1aa);
    qtest_writel(qts, SDMC1 + 0x0c, BIT(31) | BIT(6) | 8);
    g_assert_cmphex(qtest_readl(qts, SDMC1 + 0x44), ==, BIT(8) | BIT(2));
    qtest_writel(qts, SDMC1 + 0x44, BIT(8) | BIT(2));
    qtest_writel(qts, SDMC1 + 0x0c, BIT(31) | BIT(21));
    g_assert_cmphex(qtest_readl(qts, SDMC1 + 0x0c), ==, BIT(21));
    qtest_writel(qts, SDMC1 + 0x34, 0);
    qtest_writel(qts, SDMC1 + 0x30, BIT(4));
    qtest_writel(qts, SDMC1 + 0x3c, BIT(2));
    qtest_writel(qts, PLIC + irq * 4, 1);
    qtest_writel(qts, PLIC + 0x2008, BIT(irq % 32));
    qtest_writel(qts, SDMC1 + 0x0c, BIT(31) | BIT(6) | 8);
    g_assert_cmphex(qtest_readl(qts, SDMC1 + 0x10), ==, 0x1aa);
    g_assert_cmphex(qtest_readl(qts, PLIC_PENDING_80) & BIT(21), ==, BIT(21));
    g_assert_cmpuint(qtest_readl(qts, claim), ==, irq);
    qtest_writel(qts, claim, irq);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, irq);
    qtest_writel(qts, SDMC1 + 0x44, BIT(2));
    qtest_writel(qts, claim, irq);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);
    qtest_writel(qts, SDMC1 + 0x0c, BIT(31) | BIT(21));
    qtest_writel(qts, SDMC1 + 0x0c, BIT(31) | BIT(6) | 8);
    g_assert_cmphex(qtest_readl(qts, SDMC1 + 0x44), ==, BIT(8) | BIT(2));
    qtest_writel(qts, SDMC1 + 0x34, 1);
    qtest_writel(qts, SDMC1 + 0x0c, BIT(31) | BIT(21));
    qtest_writel(qts, CMU + 0x474, gate & ~BIT(24));
    qtest_writel(qts, CMU + 0x474, gate);
    g_assert_cmphex(qtest_readl(qts, SDMC1 + 0x34), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SDMC1 + 0x44), ==, 0);
    qtest_writel(qts, SDMC1 + 0x08, 0x1aa);
    qtest_writel(qts, SDMC1 + 0x0c, BIT(31) | BIT(6) | 8);
    g_assert_cmphex(qtest_readl(qts, SDMC1 + 0x44), ==, BIT(8) | BIT(2));
    qtest_quit(qts);
    unlink(path);
}

static void test_watchdog(void)
{
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, WRI, 1);
    qtest_writel(qts, WDT + 0x44, 2);
    qtest_writel(qts, WDT + 0x48, 7);
    qtest_writel(qts, WDT + 0x08, 1);
    qtest_writel(qts, WDT, 1);
    qtest_clock_step(qts, 3 * 31250);
    g_assert_cmphex(qtest_readl(qts, WDT + 0x0c), ==, 1);
    g_assert_cmphex(qtest_readl(qts, PLIC + 0x1010) & BIT(11), ==, BIT(11));
    qtest_clock_step(qts, 5 * 31250);
    qtest_qmp_eventwait(qts, "WATCHDOG");
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(qtest_readl(qts, WDT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, WRI), ==, BIT(10));
    qtest_quit(qts);
}

static void test_rt_pwm(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint32_t gate = BIT(24) | BIT(21);
    const unsigned pad = 6;

    qtest_irq_intercept_out_named(qts, "/machine/soc/rt-gpio", "pin-out");
    qtest_writel(qts, 0x01700098, 8);
    g_assert_cmphex(qtest_readl(qts, RT_XPWM2), ==, 0);
    qtest_writel(qts, PRCM + 0x998, gate);
    g_assert_cmphex(qtest_readl(qts, RT_XPWM2), ==, 0xc00);
    qtest_writel(qts, RT_XPWM2 + 0x50, 8);
    qtest_writel(qts, RT_XPWM2 + 0x60, 3);
    qtest_writel(qts, RT_XPWM2 + 0x08, UINT32_MAX);
    qtest_writel(qts, RT_XPWM2, (7 << 16) | BIT(0));
    g_assert_true(qtest_get_irq(qts, pad));
    qtest_clock_step(qts, 2500);
    g_assert_cmpuint(qtest_readl(qts, RT_XPWM2 + 0x28), ==, 2);
    qtest_writel(qts, RT_XPWM2 + 0x60, 1);
    qtest_clock_step(qts, 500);
    g_assert_false(qtest_get_irq(qts, pad));
    g_assert_cmphex(qtest_readl(qts, RT_XPWM2 + 0x08), ==, BIT(8));
    qtest_writel(qts, RT_XPWM2 + 0x08, BIT(8));
    qtest_writel(qts, PRCM + 0x998, BIT(24));
    qtest_clock_step(qts, 10000);
    qtest_writel(qts, PRCM + 0x998, gate);
    g_assert_cmpuint(qtest_readl(qts, RT_XPWM2 + 0x28), ==, 3);
    qtest_clock_step(qts, 5000);
    g_assert_true(qtest_get_irq(qts, pad));
    g_assert_cmphex(qtest_readl(qts, RT_XPWM2 + 0x08), ==, 7);
    qtest_clock_step(qts, 1000);
    g_assert_false(qtest_get_irq(qts, pad));
    qtest_writel(qts, RT_XPWM2 + 0x04, BIT(1));
    g_assert_true(qtest_get_irq(qts, pad));
    qtest_writel(qts, PRCM + 0x998, 0);
    qtest_writel(qts, PRCM + 0x998, gate);
    g_assert_false(qtest_get_irq(qts, pad));
    g_assert_cmphex(qtest_readl(qts, RT_XPWM2 + 0x50), ==, 0);
    qtest_quit(qts);
}

static void test_app_pwm(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint32_t gate = BIT(24) | BIT(21);
    const hwaddr claim = PLIC + 0x200004;

    qtest_irq_intercept_out_named(qts, "/machine/soc/app-xpwm2", "pwm");
    qtest_writel(qts, PLIC + APP_XPWM2_IRQ * 4, 1);
    qtest_writel(qts, PLIC + 0x2010, BIT(APP_XPWM2_IRQ % 32));
    qtest_writel(qts, CMU + 0x998, gate);
    qtest_writel(qts, APP_XPWM2 + 0x50, 8);
    qtest_writel(qts, APP_XPWM2 + 0x60, 3);
    qtest_writel(qts, APP_XPWM2 + 0x08, UINT32_MAX);
    qtest_writel(qts, APP_XPWM2 + 0x0c, BIT(8));
    qtest_writel(qts, APP_XPWM2, (23 << 16) | BIT(0));
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_clock_step(qts, 2000);
    g_assert_cmphex(qtest_readl(qts, APP_XPWM2 + 0x28), ==, 2);
    g_assert_cmphex(qtest_readl(qts, APP_XPWM0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RT_XPWM2), ==, 0);

    qtest_writel(qts, CMU + 0x998, BIT(24));
    qtest_clock_step(qts, 10000);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);
    qtest_writel(qts, CMU + 0x998, gate);
    qtest_clock_step(qts, 1000);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmpuint(qtest_readl(qts, claim), ==, APP_XPWM2_IRQ);
    qtest_writel(qts, APP_XPWM2 + 0x08, BIT(8));
    qtest_writel(qts, claim, APP_XPWM2_IRQ);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);
    qtest_clock_step(qts, 5000);
    g_assert_true(qtest_get_irq(qts, 0));

    qtest_writel(qts, CMU + 0x998, 0);
    qtest_writel(qts, CMU + 0x998, gate);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmphex(qtest_readl(qts, APP_XPWM2 + 0x50), ==, 0);
    qtest_quit(qts);
}

static void test_additional_pwm(void)
{
    static const struct {
        const char *path;
        hwaddr base;
        hwaddr control;
        unsigned divider;
    } instances[] = {
        { "/machine/soc/app-xpwm4", 0x11240400, CMU + 0x9c0, 23 },
        { "/machine/soc/app-xpwm5", 0x11240500, CMU + 0x9c4, 23 },
        { "/machine/soc/app-xpwm6", 0x11240600, CMU + 0x9c8, 23 },
        { "/machine/soc/app-xpwm7", 0x11240700, CMU + 0x9cc, 23 },
        { "/machine/soc/xpwm1", 0x01240100, PRCM + 0x994, 7 },
        { "/machine/soc/xpwm3", 0x01240300, PRCM + 0x99c, 7 },
    };
    const uint32_t gate = BIT(24) | BIT(21);

    for (unsigned index = 0; index < G_N_ELEMENTS(instances); index++) {
        QTestState *qts = qtest_init(MACHINE);
        hwaddr base = instances[index].base;
        hwaddr control = instances[index].control;

        qtest_irq_intercept_out_named(qts, instances[index].path, "pwm");
        g_assert_cmphex(qtest_readl(qts, base), ==, 0);
        qtest_writel(qts, control, gate);
        g_assert_cmphex(qtest_readl(qts, base), ==, 0xc00);
        qtest_writel(qts, base + 0x50, 8);
        qtest_writel(qts, base + 0x60, 3);
        qtest_writel(qts, base + 0x08, UINT32_MAX);
        qtest_writel(qts, base, (instances[index].divider << 16) | BIT(0));
        g_assert_true(qtest_get_irq(qts, 0));
        qtest_clock_step(qts, 2500);
        g_assert_cmpuint(qtest_readl(qts, base + 0x28), ==, 2);
        qtest_writel(qts, control, BIT(24));
        qtest_clock_step(qts, 10000);
        g_assert_true(qtest_get_irq(qts, 0));
        qtest_writel(qts, control, gate);
        qtest_clock_step(qts, 1000);
        g_assert_false(qtest_get_irq(qts, 0));
        g_assert_cmphex(qtest_readl(qts, base + 0x08), ==, BIT(8));
        qtest_writel(qts, control, 0);
        qtest_writel(qts, control, gate);
        g_assert_cmphex(qtest_readl(qts, base + 0x50), ==, 0);
        qtest_quit(qts);
    }
}

static void test_gpt(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const hwaddr gpt = 0x11300000;
    const hwaddr cmu = CMU + 0xa00;
    const hwaddr claim = PLIC + 0x200004;
    const uint32_t gate = BIT(24) | BIT(21);
    const unsigned irq = 56;

    for (unsigned channel = 0; channel < 4; channel++) {
        hwaddr base = gpt + channel * 0x100;
        hwaddr control = cmu + channel * 4;

        g_assert_cmphex(qtest_readl(qts, base + 0xfc), ==, 0);
        qtest_writel(qts, control, gate);
        g_assert_cmphex(qtest_readl(qts, base + 0xfc), ==, 0x100);
        qtest_writel(qts, base + 0x04, 23);
        qtest_writel(qts, base + 0x14, UINT32_MAX);
        qtest_writel(qts, base, BIT(4) | BIT(0));
        qtest_clock_step(qts, 2500);
        g_assert_cmpuint(qtest_readl(qts, base + 0x10), ==, 2);
        qtest_writel(qts, base + 0x10, UINT32_MAX - 2);
        qtest_clock_step(qts, 3500);
        g_assert_cmpuint(qtest_readl(qts, base + 0x10), ==, 0);
        g_assert_cmphex(qtest_readl(qts, base + 0x0c), ==, 1);
        qtest_writel(qts, control, 0);
        qtest_writel(qts, control, gate);
        g_assert_cmphex(qtest_readl(qts, base + 0x14), ==, 0);
    }

    qtest_writel(qts, PLIC + irq * 4, 1);
    qtest_writel(qts, PLIC + 0x2004, BIT(irq % 32));
    qtest_writel(qts, gpt + 0x04, 23);
    qtest_writel(qts, gpt + 0x08, 1);
    qtest_writel(qts, gpt + 0x14, 5);
    qtest_writel(qts, gpt, BIT(0));
    qtest_clock_step(qts, 2500);
    qtest_writel(qts, cmu, BIT(24));
    qtest_clock_step(qts, 12000);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);
    qtest_writel(qts, cmu, gate);
    g_assert_cmpuint(qtest_readl(qts, gpt + 0x10), ==, 2);
    qtest_clock_step(qts, 5000);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, irq);
    g_assert_cmphex(qtest_readl(qts, gpt), ==, BIT(24) | BIT(0));
    g_assert_cmpuint(qtest_readl(qts, gpt + 0x10), ==, 0);
    qtest_writel(qts, gpt + 0x0c, 1);
    qtest_writel(qts, claim, irq);
    qtest_clock_step(qts, 12000);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);
    qtest_writel(qts, gpt, 0);
    qtest_writel(qts, gpt + 0x10, 2);
    qtest_writel(qts, gpt + 0x1c, 1);
    g_assert_cmphex(qtest_readl(qts, gpt + 0x10), ==, 0);
    qtest_writel(qts, gpt, BIT(0));
    qtest_clock_step(qts, 7000);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, irq);
    qtest_system_reset(qts);
    qtest_writel(qts, cmu, gate);
    g_assert_cmphex(qtest_readl(qts, gpt), ==, 0);
    g_assert_cmphex(qtest_readl(qts, gpt + 0x08), ==, 0);
    g_assert_cmphex(qtest_readl(qts, gpt + 0x0c), ==, 0);
    qtest_quit(qts);
}

static void test_usb_host(void)
{
    g_autofree char *path = NULL;
    int fd = g_file_open_tmp("qemu-d33x-usb-XXXXXX", &path, NULL);
    QTestState *qts;
    const uint32_t host_gate = BIT(24) | BIT(21);
    const uint32_t phy_gate = BIT(24) | BIT(16);

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, 1 << 20), ==, 0);
    close(fd);
    qts = qtest_initf(MACHINE " -drive if=none,format=raw,id=stick,file=%s "
                      "-device usb-storage,bus=usb-bus.0,drive=stick", path);
    qtest_writel(qts, CMU + 0x420, host_gate);
    g_assert_cmphex(qtest_readl(qts, USB_HOST0), ==, 0);
    qtest_writel(qts, SYSCFG + 0x40c, 0);
    g_assert_cmphex(qtest_readb(qts, USB_HOST0), ==, 0x10);
    g_assert_cmphex(qtest_readl(qts, USB_HOST0 + 0x400), ==, 0x10);
    qtest_writel(qts, CMU + 0x430, phy_gate);
    qtest_writel(qts, USB_HOST0 + 0x800, 1);
    g_assert_cmphex(qtest_readl(qts, USB_HOST0 + 0x800), ==, 0);
    qtest_writel(qts, SYSCFG + 0x400, 0x08051400);
    qtest_writel(qts, USB_HOST0 + 0x800, 1);
    g_assert_cmphex(qtest_readl(qts, USB_HOST0 + 0x800), ==, 1);
    qtest_writel(qts, CMU + 0x424, host_gate);
    qtest_writel(qts, CMU + 0x434, BIT(24));
    qtest_writel(qts, USB_HOST1 + 0x800, 1);
    g_assert_cmphex(qtest_readl(qts, USB_HOST1 + 0x800), ==, 1);
    qtest_writel(qts, CMU + 0x430, BIT(24));
    g_assert_cmphex(qtest_readl(qts, USB_HOST1 + 0x800), ==, 0);
    qtest_writel(qts, CMU + 0x430, phy_gate);

    qtest_writel(qts, USB_HOST0 + 0x18, BIT(2));
    qtest_writel(qts, USB_HOST0 + 0x10, BIT(0));
    qtest_writel(qts, USB_HOST0 + 0x50, BIT(0));
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, USB_HOST0 + 0x14) & BIT(12), ==, 0);
    g_assert_cmphex(qtest_readl(qts, USB_HOST0 + 0x54) & BIT(0), ==, BIT(0));
    g_assert_cmphex(qtest_readl(qts, PLIC + 0x1008) & BIT(5), ==, BIT(5));
    qtest_writel(qts, CMU + 0x420, BIT(21));
    qtest_writel(qts, CMU + 0x420, host_gate);
    g_assert_cmphex(qtest_readl(qts, USB_HOST0 + 0x18), ==, 0);
    qtest_quit(qts);
    unlink(path);
}

static void test_epwm(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint32_t clock_enable = BIT(21) | BIT(24);

    qtest_irq_intercept_out_named(qts, "/machine/soc/epwm", "pwm");
    g_assert_cmphex(qtest_readl(qts, EPWM + 0x0c), ==, 0);
    qtest_writel(qts, CMU + 0xf10, (24 << 8) | BIT(16) | BIT(18));
    qtest_writel(qts, CMU + 0x110, BIT(12) | 5);
    qtest_writel(qts, CMU + 0x814, clock_enable);
    g_assert_cmphex(qtest_readl(qts, EPWM + 0x0c), ==, 0x83);
    qtest_writel(qts, EPWM, 9);
    qtest_writel(qts, EPWM + 0x14, 3);
    qtest_writel(qts, EPWM + 0x18, 6);
    qtest_writel(qts, EPWM + 0x20, 2 | (1 << 4));
    qtest_writel(qts, EPWM + 0x24, 2 | (1 << 8));
    qtest_writel(qts, EPWM + 0x0c, 0);
    qtest_writel(qts, EPWM_GLOBAL + 0x20, 1);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_writel(qts, EPWM_GLOBAL + 0x14, 1);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_true(qtest_get_irq(qts, 1));
    qtest_clock_step(qts, 21);
    g_assert_cmpuint(qtest_readl(qts, EPWM + 0x08), ==, 2);
    qtest_writel(qts, EPWM + 0x14, 5);
    g_assert_cmphex(qtest_readl(qts, EPWM + 0x1c), ==, BIT(8));
    qtest_clock_step(qts, 9);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_true(qtest_get_irq(qts, 1));

    qtest_writel(qts, CMU + 0x814, BIT(24));
    qtest_clock_step(qts, 100);
    g_assert_true(qtest_get_irq(qts, 1));
    qtest_writel(qts, CMU + 0x814, clock_enable);
    g_assert_cmpuint(qtest_readl(qts, EPWM + 0x08), ==, 3);
    qtest_clock_step(qts, 30);
    g_assert_false(qtest_get_irq(qts, 1));
    qtest_clock_step(qts, 40);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_true(qtest_get_irq(qts, 1));
    g_assert_cmphex(qtest_readl(qts, EPWM + 0x1c), ==, 0);
    qtest_clock_step(qts, 40);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_clock_step(qts, 10);
    g_assert_false(qtest_get_irq(qts, 0));

    qtest_writel(qts, EPWM_GLOBAL + 0x30, 0x3e);
    g_assert_false(qtest_get_irq(qts, 1));
    qtest_writel(qts, EPWM_GLOBAL + 0x30, 0x3f);
    g_assert_cmphex(qtest_readl(qts, EPWM + 0x0c), ==, 0x83);
    qtest_writel(qts, CMU + 0x814, BIT(21));
    qtest_writel(qts, CMU + 0x814, clock_enable);
    g_assert_cmphex(qtest_readl(qts, EPWM_GLOBAL + 0x14), ==, 0);
    qtest_quit(qts);
}

static void test_epwm_count_modes(void)
{
    const hwaddr down = EPWM;
    const hwaddr up_down = EPWM + 0x100;
    const hwaddr claim = PLIC + 0x200004;
    const unsigned irq = 51;
    QTestState *qts = qtest_init(MACHINE);

    qtest_irq_intercept_out_named(qts, "/machine/soc/epwm", "pwm");
    qtest_writel(qts, CMU + 0xf10, (24 << 8) | BIT(16) | BIT(18));
    qtest_writel(qts, CMU + 0x110, BIT(12) | 5);
    qtest_writel(qts, CMU + 0x814, BIT(21) | BIT(24));
    qtest_writel(qts, PLIC + irq * 4, 1);
    qtest_writel(qts, PLIC + 0x2004, BIT(irq % 32));

    qtest_writel(qts, down, 9);
    qtest_writel(qts, down + 0x14, 3);
    qtest_writel(qts, down + 0x20, (2 << 2) | (1 << 6));
    qtest_writel(qts, down + 0x0c, 1);
    qtest_writel(qts, down + 0x58, BIT(4) | 3);
    qtest_writel(qts, down + 0x5c, 1);

    qtest_writel(qts, up_down, 9);
    qtest_writel(qts, up_down + 0x14, 3);
    qtest_writel(qts, up_down + 0x20, (2 << 4) | (1 << 6));
    qtest_writel(qts, up_down + 0x0c, 2);
    qtest_writel(qts, EPWM_GLOBAL + 0x20, BIT(0) | BIT(1));
    qtest_writel(qts, EPWM_GLOBAL + 0x14, 1);

    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_false(qtest_get_irq(qts, 2));
    qtest_clock_step(qts, 31);
    g_assert_cmpuint(qtest_readl(qts, down + 0x08), ==, 6);
    g_assert_cmpuint(qtest_readl(qts, up_down + 0x08), ==, 3);
    g_assert_true(qtest_get_irq(qts, 2));
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);

    qtest_clock_step(qts, 30);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmpuint(qtest_readl(qts, claim), ==, irq);
    qtest_writel(qts, down + 0x64, 1);
    qtest_writel(qts, claim, irq);
    qtest_clock_step(qts, 40);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmpuint(qtest_readl(qts, down + 0x08), ==, 9);
    g_assert_cmpuint(qtest_readl(qts, up_down + 0x08), ==, 8);
    qtest_clock_step(qts, 50);
    g_assert_cmpuint(qtest_readl(qts, up_down + 0x08), ==, 3);
    g_assert_false(qtest_get_irq(qts, 2));
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);
    qtest_quit(qts);
}

static void test_epwm_interrupt(void)
{
    const hwaddr claim = PLIC + 0x200004;
    const unsigned irq = 51;
    const uint32_t gate = BIT(21) | BIT(24);
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, CMU + 0xf10, (24 << 8) | BIT(16) | BIT(18));
    qtest_writel(qts, CMU + 0x110, BIT(12) | 5);
    qtest_writel(qts, CMU + 0x814, gate);
    qtest_writel(qts, PLIC + irq * 4, 1);
    qtest_writel(qts, PLIC + 0x2004, BIT(irq % 32));
    qtest_writel(qts, EPWM, 9);
    qtest_writel(qts, EPWM + 0x14, 3);
    qtest_writel(qts, EPWM + 0x0c, 0);
    qtest_writel(qts, EPWM + 0x58, BIT(4) | 2);
    qtest_writel(qts, EPWM + 0x5c, 4);
    qtest_writel(qts, EPWM_GLOBAL + 0x20, 1);
    qtest_writel(qts, EPWM_GLOBAL + 0x14, 1);
    qtest_clock_step(qts, 30);
    g_assert_cmphex(qtest_readl(qts, EPWM + 0x5c), ==, 0x14);
    qtest_writel(qts, EPWM + 0x5c, 0xf4);
    g_assert_cmphex(qtest_readl(qts, EPWM + 0x5c), ==, 0x14);
    qtest_clock_step(qts, 200);
    g_assert_cmphex(qtest_readl(qts, EPWM + 0x5c), ==, 0x34);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);
    qtest_clock_step(qts, 100);
    g_assert_cmphex(qtest_readl(qts, EPWM + 0x5c), ==, 4);
    g_assert_cmphex(qtest_readl(qts, EPWM + 0x60), ==, 1);
    g_assert_cmphex(qtest_readl(qts, EPWM_GLOBAL + 0x04), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, irq);
    qtest_writel(qts, EPWM + 0x64, 1);
    qtest_writel(qts, claim, irq);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);

    qtest_writel(qts, EPWM + 0x68, 1);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, irq);
    qtest_writel(qts, EPWM_GLOBAL + 0x30, 0x3e);
    qtest_writel(qts, claim, irq);
    g_assert_cmphex(qtest_readl(qts, EPWM_GLOBAL + 0x04), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);
    qtest_quit(qts);
}

static void test_pwm_capture(void)
{
    const hwaddr cap = CAP;
    const hwaddr claim = PLIC + 0x200004;
    const unsigned irq = 52;
    const uint32_t cmu_gate = BIT(21) | BIT(24);
    QTestState *qts = qtest_init(MACHINE);

    g_assert_cmphex(qtest_readl(qts, cap + 0xfc), ==, 0);
    qtest_writel(qts, CMU + 0xf10, (24 << 8) | BIT(16) | BIT(18));
    qtest_writel(qts, CMU + 0x110, BIT(12) | 5);
    qtest_writel(qts, CMU + 0x814, cmu_gate);
    g_assert_cmphex(qtest_readl(qts, cap + 0xfc), ==, 0x230);
    g_assert_cmphex(qtest_readl(qts, cap + 0x3fc), ==, 0);
    qtest_writel(qts, PLIC + irq * 4, 1);
    qtest_writel(qts, PLIC + 0x2004, BIT(irq % 32));

    qtest_writel(qts, EPWM_GLOBAL + 0x24, BIT(0) | BIT(1));
    qtest_writel(qts, cap + 0x18, BIT(8) | BIT(6) | BIT(2) | BIT(1));
    qtest_writel(qts, cap + 0x20, BIT(4));
    qtest_writel(qts, cap + 0x34, 1);
    qtest_writel(qts, cap + 0x1c, BIT(4) | (3 << 1) | 1);
    qtest_writel(qts, cap + 0x11c, BIT(4));
    qtest_writel(qts, EPWM, 9);
    qtest_writel(qts, EPWM + 0x14, 3);
    qtest_writel(qts, EPWM + 0x20, 2 | (1 << 4));
    qtest_writel(qts, EPWM + 0x0c, 0);
    qtest_writel(qts, EPWM_GLOBAL + 0x20, 1);
    qtest_writel(qts, EPWM_GLOBAL + 0x14, 1);
    g_assert_cmphex(qtest_readl(qts, cap + 0x34), ==, 0x10001);
    qtest_clock_step(qts, 30);
    g_assert_cmpuint(qtest_readl(qts, cap + 0x0c), ==, 3);
    qtest_clock_step(qts, 70);
    g_assert_cmpuint(qtest_readl(qts, cap + 0x10), ==, 10);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);
    qtest_clock_step(qts, 30);
    g_assert_cmpuint(qtest_readl(qts, cap + 0x14), ==, 13);
    g_assert_cmpuint(qtest_readl(qts, cap + 0x100), ==, 13);
    g_assert_cmphex(qtest_readl(qts, EPWM_GLOBAL + 0x0c), ==, 1);
    g_assert_cmphex(qtest_readl(qts, cap + 0x24), ==, 0x1f);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, irq);
    qtest_writel(qts, cap + 0x28, 0x1e);
    qtest_writel(qts, claim, irq);
    qtest_clock_step(qts, 100);
    g_assert_cmphex(qtest_readl(qts, cap + 0x24), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, cap + 0x14), ==, 13);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);

    qtest_writel(qts, EPWM_GLOBAL + 0x24, 1);
    qtest_clock_step(qts, 100);
    g_assert_cmpuint(qtest_readl(qts, cap + 0x100), ==, 23);
    qtest_writel(qts, EPWM_GLOBAL + 0x34, 6);
    g_assert_cmpuint(qtest_readl(qts, cap + 0xfc), ==, 0);
    qtest_writel(qts, EPWM_GLOBAL + 0x34, 7);
    g_assert_cmpuint(qtest_readl(qts, cap + 0x14), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, cap + 0x100), ==, 23);
    g_assert_cmpuint(qtest_readl(qts, EPWM_GLOBAL + 0x20), ==, 1);
    qtest_writel(qts, CMU + 0x814, 0);
    qtest_writel(qts, CMU + 0x814, cmu_gate);
    g_assert_cmpuint(qtest_readl(qts, cap + 0x100), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, EPWM_GLOBAL + 0x24), ==, 0);
    qtest_quit(qts);
}

static void test_pwm_capture_pins(void)
{
    const char *gpio = "/machine/soc/gpio";
    const unsigned pd3 = 3 * 32 + 3;
    const unsigned pe5 = 4 * 32 + 5;
    const unsigned pf27 = 5 * 32 + 27;
    const hwaddr pd3_config = GPIO + 0x38c;
    const hwaddr pe5_config = GPIO + 0x494;
    const hwaddr pf27_config = GPIO + 0x5ec;
    const hwaddr cap1 = CAP + 0x100;
    const hwaddr cap2 = CAP + 0x200;
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, CMU + 0xf10, (24 << 8) | BIT(16) | BIT(18));
    qtest_writel(qts, CMU + 0x110, BIT(12) | 5);
    qtest_writel(qts, CMU + 0x814, BIT(21) | BIT(24));
    qtest_writel(qts, EPWM_GLOBAL + 0x24, BIT(0) | BIT(1));
    qtest_writel(qts, CAP + 0x18, BIT(8) | BIT(2) | BIT(1));
    qtest_writel(qts, CAP + 0x30, 0xffff0103);
    g_assert_cmphex(qtest_readl(qts, CAP + 0x30), ==, 0x0103);
    qtest_writel(qts, cap1 + 0x18, BIT(8));
    qtest_writel(qts, cap1 + 0x30, 0x30);
    qtest_writel(qts, pe5_config, 7);
    qtest_writel(qts, cap1 + 0x1c, BIT(4));
    qtest_writel(qts, pd3_config, 9);
    qtest_writel(qts, CAP + 0x1c, BIT(4));

    qtest_set_irq_in(qts, gpio, "pin-in", pd3, 1);
    qtest_clock_step(qts, 100);
    g_assert_cmphex(qtest_readl(qts, CAP + 0x24), ==, 0);
    qtest_set_irq_in(qts, gpio, "pin-in", pd3, 0);
    qtest_writel(qts, pd3_config, 10);
    qtest_set_irq_in(qts, gpio, "pin-in", pd3, 1);
    qtest_clock_step(qts, 25);
    qtest_set_irq_in(qts, gpio, "pin-in", pd3, 0);
    qtest_clock_step(qts, 40);
    g_assert_cmphex(qtest_readl(qts, CAP + 0x24), ==, 0);

    qtest_set_irq_in(qts, gpio, "pin-in", pd3, 1);
    qtest_clock_step(qts, 59);
    g_assert_cmphex(qtest_readl(qts, CAP + 0x24), ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmpuint(qtest_readl(qts, CAP + 0x08), ==, 22);
    g_assert_cmphex(qtest_readl(qts, CAP + 0x24), ==, BIT(1));
    g_assert_cmphex(qtest_readl(qts, cap1 + 0x24), ==, 0);
    qtest_set_irq_in(qts, gpio, "pin-in", pd3, 0);
    qtest_clock_step(qts, 60);
    g_assert_cmpuint(qtest_readl(qts, CAP + 0x0c), ==, 6);

    qtest_set_irq_in(qts, gpio, "pin-in", pe5, 1);
    qtest_clock_step(qts, 19);
    qtest_set_irq_in(qts, gpio, "pin-in", pe5, 0);
    qtest_clock_step(qts, 21);
    g_assert_cmphex(qtest_readl(qts, cap1 + 0x24), ==, 0);
    qtest_set_irq_in(qts, gpio, "pin-in", pe5, 1);
    qtest_clock_step(qts, 30);
    g_assert_cmpuint(qtest_readl(qts, cap1 + 0x08), ==, 35);

    qtest_writel(qts, CAP + 0x34, 1);
    qtest_set_irq_in(qts, gpio, "pin-in", pd3, 1);
    qtest_clock_step(qts, 60);
    g_assert_cmphex(qtest_readl(qts, CAP + 0x24), ==, BIT(1) | BIT(2));
    qtest_writel(qts, EPWM_GLOBAL + 0x34, 5);
    qtest_writel(qts, EPWM_GLOBAL + 0x34, 7);
    g_assert_cmphex(qtest_readl(qts, cap1 + 0x30), ==, 0);
    g_assert_cmphex(qtest_readl(qts, cap1 + 0x24), ==, 0);

    qtest_writel(qts, pf27_config, 7);
    qtest_writel(qts, cap2 + 0x18, BIT(8));
    qtest_writel(qts, cap2 + 0x30, 0x0122);
    qtest_writel(qts, cap2 + 0x1c, BIT(4));
    qtest_writel(qts, EPWM_GLOBAL + 0x24, BIT(2));
    qtest_set_irq_in(qts, gpio, "pin-in", pf27, 1);
    qtest_clock_step(qts, 29);
    g_assert_cmphex(qtest_readl(qts, cap2 + 0x24), ==, 0);
    qtest_writel(qts, EPWM_GLOBAL + 0x24, 0);
    qtest_clock_step(qts, 80);
    qtest_writel(qts, EPWM_GLOBAL + 0x24, BIT(2));
    qtest_clock_step(qts, 40);
    g_assert_cmphex(qtest_readl(qts, cap2 + 0x24), ==, 0);
    qtest_set_irq_in(qts, gpio, "pin-in", pf27, 0);
    qtest_clock_step(qts, 40);
    qtest_set_irq_in(qts, gpio, "pin-in", pf27, 1);
    qtest_clock_step(qts, 40);
    g_assert_cmphex(qtest_readl(qts, cap2 + 0x24), ==, BIT(1));
    g_assert_cmpuint(qtest_readl(qts, cap2 + 0x08), ==, 14);
    qtest_quit(qts);
}

static void test_dma_concurrent_errors(void)
{
    const struct {
        unsigned channel;
        uint32_t link_id;
        uint32_t destination;
        uint32_t event;
    } tasks[] = {
        { 0, 0, DDR + 4, BIT(3) },
        { 4, 0xa1c86688, CMU + 0x400, BIT(4) },
        { 11, 0xa1c86688, DDR, 7u << 24 },
    };
    const uint32_t payload = 0x1629384b;
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, CMU + 0x400, BIT(24) | BIT(22) | BIT(21));
    qtest_writel(qts, SRAM, payload);
    for (unsigned index = 0; index < ARRAY_SIZE(tasks); index++) {
        hwaddr descriptor = SRAM + 0x100 + index * 0x20;
        hwaddr channel = DMA0 + 0x100 + tasks[index].channel * 0x80;
        const uint32_t words[] = {
            cpu_to_le32(tasks[index].link_id), cpu_to_le32(0x45814581),
            cpu_to_le32(128), cpu_to_le32(SRAM),
            cpu_to_le32(tasks[index].destination), cpu_to_le32(4),
            cpu_to_le32(0x00ff0000), cpu_to_le32(0xfffffffc),
        };

        qtest_memwrite(qts, descriptor, words, sizeof(words));
        qtest_writel(qts, channel + 8, descriptor);
        qtest_writel(qts, channel, 1);
    }
    qtest_writel(qts, DMA0 + 4, 0xff);
    qtest_writel(qts, DMA0 + 0x24, BIT(4));
    g_assert_cmphex(qtest_readl(qts, DMA0 + 4), ==, 0xef);
    g_assert_cmphex(qtest_readl(qts, DMA0 + 0xa0), ==,
                    BIT(0) | BIT(4) | BIT(11));
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, DMA0 + 0xa0), ==, 0);
    for (unsigned index = 0; index < ARRAY_SIZE(tasks); index++) {
        g_assert_cmphex(qtest_readl(qts, DMA0 + 0x40 + index * 4), ==,
                        tasks[index].event);
    }
    g_assert_cmphex(qtest_readl(qts, DDR), ==, payload);
    g_assert_cmphex(qtest_readl(qts, DDR + 4), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CMU + 0x400), ==,
                    BIT(24) | BIT(22) | BIT(21));
    g_assert_false(qtest_readl(qts, PLIC + 0x1008) & BIT(0));
    qtest_writel(qts, DMA0 + 4, BIT(4));
    g_assert_true(qtest_readl(qts, PLIC + 0x1008) & BIT(0));
    qtest_writel(qts, DMA0 + 0x44, BIT(4));
    g_assert_cmphex(qtest_readl(qts, DMA0 + 0x44), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DMA0 + 0x40), ==, BIT(3));
    g_assert_cmphex(qtest_readl(qts, DMA0 + 0x48), ==, 7u << 24);
    qtest_system_reset(qts);
    qtest_writel(qts, CMU + 0x400, BIT(24) | BIT(22) | BIT(21));
    g_assert_cmphex(qtest_readl(qts, DMA0 + 4), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DMA0 + 0x40), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DMA0 + 0x48), ==, 0);
    qtest_quit(qts);
}

static void test_dma(gconstpointer opaque)
{
    unsigned instance = GPOINTER_TO_UINT(opaque);
    bool rt = instance == 2;
    unsigned channel = instance ? 3 : 11;
    unsigned irq = rt ? 16 : 64 + instance;
    hwaddr base = rt ? RT_DMA : DMA0 + instance * 0x1000;
    hwaddr channel_base = base + 0x100 + channel * 0x80;
    hwaddr group = (channel / 4) * 4;
    hwaddr gate = (rt ? PRCM : CMU + instance * 4) + 0x400;
    hwaddr mtop_counter = MTOP + (rt ? 0x320 : 0x220 + instance * 0x20);
    uint32_t mtop_gate = BIT(24) | BIT(22) | BIT(20);
    uint32_t mtop_mode = instance ? BIT(28) : 0;
    uint32_t enable_bus = BIT(21) | BIT(24);
    const uint32_t irq_mask = 7u << 24;
    const uint8_t source[] = "Demo132 DMA data";
    uint8_t result[sizeof(source)];
    const uint32_t task[] = {
        cpu_to_le32(0xa1c86688), cpu_to_le32(0x45814581),
        cpu_to_le32(0x100), cpu_to_le32(SRAM), cpu_to_le32(DDR),
        cpu_to_le32(sizeof(source)), cpu_to_le32(0xff0000),
        cpu_to_le32(0xfffffffc),
    };
    QTestState *qts = qtest_init(MACHINE);

    g_assert_cmphex(qtest_readl(qts, MTOP + 0xffc), ==, 0);
    qtest_writel(qts, CMU + 0x81c, mtop_gate);
    g_assert_cmphex(qtest_readl(qts, MTOP + 0xffc), ==, 0x400);
    qtest_writel(qts, MTOP + 0x04, 1199);
    qtest_writel(qts, MTOP + 0x08, BIT(0));
    qtest_writel(qts, MTOP, mtop_mode | BIT(29) | BIT(0));
    g_assert_cmphex(qtest_readl(qts, MTOP + 0x0c), ==, 0);
    g_assert_cmphex(qtest_readl(qts, base + 0xfc), ==, 0);
    qtest_writel(qts, gate, enable_bus);
    g_assert_cmphex(qtest_readl(qts, base + 0xfc), ==, 0x302);
    qtest_memwrite(qts, SRAM, source, sizeof(source));
    qtest_memwrite(qts, SRAM + 0x200, task, sizeof(task));
    qtest_writel(qts, base + group, 3u << 24);
    qtest_writel(qts, base + group, 4u << 24);
    g_assert_cmphex(qtest_readl(qts, base + group), ==, irq_mask);
    qtest_writel(qts, base + 0x20 + group, 1u << 24);
    g_assert_cmphex(qtest_readl(qts, base + group), ==, 6u << 24);
    qtest_writel(qts, channel_base + 0x08, SRAM + 0x200);
    qtest_writel(qts, channel_base, 1);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, base + 0xa0), ==, BIT(channel));
    g_assert_cmphex(qtest_readl(qts, base + 0x40 + group), ==, 0);
    qtest_writel(qts, gate, enable_bus | BIT(22));
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, base + 0xa0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, base + 0x40 + group), ==, irq_mask);
    g_assert_cmphex(qtest_readl(qts, PLIC + 0x1000 + (irq / 32) * 4) &
                    BIT(irq % 32), ==, BIT(irq % 32));
    qtest_memread(qts, DDR, result, sizeof(result));
    g_assert_cmpmem(result, sizeof(result), source, sizeof(source));
    g_assert_cmphex(qtest_readl(qts, mtop_counter), ==, 0);
    if (mtop_mode) {
        qtest_writel(qts, MTOP, mtop_mode | BIT(29) | BIT(0));
    } else {
        qtest_clock_step(qts, 80001);
    }
    g_assert_cmphex(qtest_readl(qts, mtop_counter), ==, sizeof(source));
    g_assert_cmphex(qtest_readl(qts, mtop_counter + 4), ==,
                    sizeof(source) + sizeof(task));
    g_assert_cmphex(qtest_readl(qts, MTOP + 0x0c), ==, BIT(0));
    g_assert_cmphex(qtest_readl(qts, PLIC + 0x100c) & BIT(15), ==, BIT(15));
    qtest_writel(qts, MTOP + 0x0c, BIT(0));
    g_assert_cmphex(qtest_readl(qts, MTOP + 0x0c), ==, 0);
    qtest_writel(qts, CMU + 0x81c, mtop_gate & ~BIT(20));
    g_assert_cmphex(qtest_readl(qts, MTOP + 0xffc), ==, 0);
    qtest_writel(qts, CMU + 0x81c, mtop_gate & ~BIT(24));
    qtest_writel(qts, CMU + 0x81c, mtop_gate);
    g_assert_cmphex(qtest_readl(qts, mtop_counter), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MTOP + 0x04), ==, 0x05f510ff);
    qtest_writel(qts, base + 0x40 + group, irq_mask);
    g_assert_cmphex(qtest_readl(qts, base + 0x40 + group), ==, 0);
    qtest_writel(qts, gate, BIT(21) | BIT(22));
    qtest_writel(qts, gate, enable_bus);
    g_assert_cmphex(qtest_readl(qts, base + group), ==, 0);
    qtest_quit(qts);
}

static void test_usb_device(void)
{
    QTestState *qts = qtest_init(MACHINE);
    uint32_t gate = BIT(24) | BIT(21);

    g_assert_cmphex(qtest_readl(qts, USB_DEV), ==, 0);
    qtest_writel(qts, CMU + 0x41c, gate);
    g_assert_cmphex(qtest_readl(qts, USB_DEV), ==, BIT(2));
    qtest_writel(qts, USB_DEV + 0x78, 0x00800429);
    g_assert_cmphex(qtest_readl(qts, USB_DEV + 0x78), ==, 0x00800429);
    qtest_writel(qts, USB_DEV + 0x8000, 0x12345678);
    g_assert_cmpuint(qtest_readl(qts, USB_DEV + 0x43c), ==, 127);
    qtest_writel(qts, USB_DEV + 0x8018, 0xf03);
    g_assert_cmphex(qtest_readl(qts, USB_DEV + 0x8018), ==, 0xf03);
    g_assert_cmpuint(qtest_readl(qts, USB_DEV + 0x43c), ==, 127);
    qtest_writel(qts, USB_DEV + 0x004, BIT(9) | BIT(2) | (7 << 3));
    g_assert_cmpuint(qtest_readl(qts, USB_DEV + 0x43c), ==, 128);
    qtest_writel(qts, USB_DEV + 0x3bc, 0x40001000);
    qtest_writel(qts, USB_DEV + 0x3fc, 0x40002000);
    qtest_writel(qts, USB_DEV + 0x39c, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, USB_DEV + 0x39c), ==, 0);
    g_assert_cmphex(qtest_readl(qts, USB_DEV + 0x3bc), ==, 0x40001000);
    g_assert_cmphex(qtest_readl(qts, USB_DEV + 0x3fc), ==, 0x40002000);
    qtest_writel(qts, USB_DEV + 0x014, BIT(18));
    qtest_writel(qts, USB_DEV + 0x20c, BIT(1));
    qtest_writel(qts, USB_DEV + 0x218, BIT(7));
    qtest_writel(qts, USB_DEV + 0x23c, BIT(31) | BIT(15) | 512);
    qtest_writel(qts, USB_DEV + 0x23c, BIT(30) | BIT(15) | 512);
    g_assert_cmphex(qtest_readl(qts, USB_DEV + 0x23c), ==, BIT(15) | 512);
    g_assert_cmphex(qtest_readl(qts, USB_DEV + 0x2bc), ==, BIT(1));
    g_assert_cmphex(qtest_readl(qts, PLIC_PENDING_80) & BIT(4), ==, BIT(4));
    qtest_writel(qts, USB_DEV + 0x2bc, BIT(1));
    g_assert_cmphex(qtest_readl(qts, USB_DEV + 0x214), ==, 0);
    qtest_writel(qts, CMU + 0x41c, BIT(21));
    qtest_writel(qts, CMU + 0x41c, gate);
    g_assert_cmphex(qtest_readl(qts, USB_DEV + 0x23c), ==, 0);
    g_assert_cmphex(qtest_readl(qts, USB_DEV + 0x78), ==, 0);
    qtest_quit(qts);
}

static void test_i2c(void)
{
    const uint32_t gate = BIT(24) | BIT(20);
    QTestState *qts;

    if (!qtest_has_device("at24c-eeprom")) {
        g_test_skip("AT24C EEPROM model is unavailable");
        return;
    }
    qts = qtest_init(MACHINE
                     " -device at24c-eeprom,bus=i2c3,address=0x50,rom-size=256");
    g_assert_cmphex(qtest_readl(qts, I2C3 + 0xfc), ==, 0);
    qtest_writel(qts, CMU + 0x96c, gate);
    g_assert_cmphex(qtest_readl(qts, I2C3 + 0xfc), ==, 0x200);
    g_assert_cmphex(qtest_readl(qts, RT_I2C0 + 0xfc), ==, 0);
    qtest_writel(qts, PRCM + 0x960, gate);
    g_assert_cmphex(qtest_readl(qts, RT_I2C0 + 0xfc), ==, 0x200);
    g_assert_cmphex(qtest_readl(qts, I2C3 + 0x04), ==, 0x5a);
    qtest_writel(qts, I2C3, 0x53);
    qtest_writel(qts, I2C3 + 0x04, 0x50);
    qtest_writel(qts, I2C3 + 0x38, BIT(9));
    qtest_writel(qts, I2C3 + 0x48, 1);
    qtest_writel(qts, I2C3 + 0x10, 0x23);
    qtest_writel(qts, I2C3 + 0x10, BIT(9) | 0xaf);
    g_assert_cmphex(qtest_readl(qts, PLIC + 0x1010) & BIT(15), ==, BIT(15));
    qtest_writel(qts, I2C3 + 0x3c, BIT(9));
    qtest_writel(qts, I2C3 + 0x10, 0x23);
    qtest_writel(qts, I2C3 + 0x10, BIT(10) | BIT(9) | BIT(8));
    g_assert_cmphex(qtest_readb(qts, I2C3 + 0x10), ==, 0xaf);
    qtest_writel(qts, CMU + 0x96c, BIT(24));
    g_assert_cmphex(qtest_readl(qts, I2C3 + 0x48), ==, 0);
    qtest_writel(qts, CMU + 0x96c, gate);
    g_assert_cmphex(qtest_readl(qts, I2C3 + 0x48), ==, 1);
    qtest_writel(qts, CMU + 0x96c, BIT(20));
    qtest_writel(qts, CMU + 0x96c, gate);
    g_assert_cmphex(qtest_readl(qts, I2C3 + 0x48), ==, 0);
    g_assert_cmphex(qtest_readl(qts, I2C3 + 0x04), ==, 0x5a);
    qtest_quit(qts);
}

static void test_uart_dma(gconstpointer opaque)
{
    unsigned instance = GPOINTER_TO_UINT(opaque);
    bool rt = instance >= 8;
    unsigned index = rt ? instance - 8 : instance;
    const uint32_t uart = (rt ? RT_UART0 : AP_UART0) + index * 0x1000;
    const uint32_t gate = (rt ? PRCM : CMU) + 0x840 + index * 4;
    const uint32_t peer = rt ? AP_UART0 : RT_UART0;
    const uint32_t gates = BIT(24) | BIT(20) | BIT(17) | BIT(16);
    const unsigned port = (rt ? 8 : 37) + index;
    const unsigned irq = (rt ? 22 : 120) + index;
    const hwaddr tx_desc = SRAM + 0x200;
    const hwaddr rx_desc = SRAM + 0x220;
    const uint32_t payload = 0x193a5b7c;
    const uint32_t tx_task[] = {
        cpu_to_le32(0xa1c86688), cpu_to_le32((port << 16) | BIT(10) | 1),
        cpu_to_le32(128), cpu_to_le32(DDR), cpu_to_le32(uart),
        cpu_to_le32(4), 0, cpu_to_le32(0xfffffffc),
    };
    const uint32_t rx_task[] = {
        cpu_to_le32(0xa1c86688), cpu_to_le32((2 << 25) | BIT(16) | port),
        cpu_to_le32(128), cpu_to_le32(uart), cpu_to_le32(DDR + 4),
        cpu_to_le32(4), 0, cpu_to_le32(0xfffffffc),
    };
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, CMU + 0x400, BIT(24) | BIT(22) | BIT(21));
    qtest_writel(qts, uart + 0x08, 1);
    qtest_writel(qts, uart + 0x10, BIT(4));
    qtest_writel(qts, DDR, payload);
    qtest_memwrite(qts, tx_desc, tx_task, sizeof(tx_task));
    qtest_memwrite(qts, rx_desc, rx_task, sizeof(rx_task));
    qtest_writel(qts, DMA0, BIT(2) | BIT(10));
    qtest_writel(qts, DMA0 + 0x108, tx_desc);
    qtest_writel(qts, DMA0 + 0x188, rx_desc);
    qtest_writel(qts, DMA0 + 0x100, 1);
    qtest_writel(qts, DMA0 + 0x180, 1);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, DMA0 + 0xa0), ==, 3);
    g_assert_cmphex(qtest_readl(qts, DMA0 + 0x40), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DDR + 4), ==, 0);
    qtest_writel(qts, uart + 0x88, 0xe5);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, DDR + 4), ==, payload);
    g_assert_cmphex(qtest_readl(qts, DMA0 + 0xa0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DMA0 + 0x40), ==, 0x707);
    g_assert_true(qtest_readl(qts, PLIC + 0x1008) & BIT(0));
    qtest_writel(qts, uart + 0x04, BIT(0));
    qtest_writel(qts, uart, 0x63);
    qtest_clock_step(qts, 1000000);
    g_assert_true(qtest_readl(qts, PLIC + 0x1000 + irq / 32 * 4) &
                  BIT(irq % 32));
    g_assert_cmphex(qtest_readl(qts, uart), ==, 0x63);

    qtest_writel(qts, gate, gates | 7);
    qtest_writel(qts, peer + 0x1c, 0x6f);
    qtest_writel(qts, uart, 0x7d);
    qtest_writel(qts, uart + 0xa4, BIT(0) | BIT(6) | BIT(7));
    qtest_writel(qts, uart, 0x8e);
    g_assert_cmphex(qtest_readl(qts, uart + 0x84), ==, 1);
    g_assert_cmphex(qtest_readl(qts, uart + 0x80), ==, 1);
    g_assert_cmphex(qtest_readl(qts, uart + 0x88), ==, 0xe5);

    qtest_writel(qts, gate, gates & ~BIT(24));
    qtest_writel(qts, gate, gates | 7);
    g_assert_cmphex(qtest_readl(qts, gate), ==, gates | 7);
    g_assert_cmphex(qtest_readl(qts, peer + 0x1c), ==, 0x6f);
    g_assert_cmphex(qtest_readl(qts, uart + 0x04), ==, 0);
    g_assert_cmphex(qtest_readl(qts, uart + 0x08), ==, 1);
    g_assert_cmphex(qtest_readl(qts, uart + 0x80), ==, 0);
    g_assert_cmphex(qtest_readl(qts, uart + 0x84), ==, 0);
    g_assert_cmphex(qtest_readl(qts, uart + 0x88), ==, 0xa5);
    g_assert_cmphex(qtest_readl(qts, uart + 0xa4), ==, 0);

    qtest_writel(qts, uart + 0x10, BIT(4));
    qtest_writel(qts, uart, 0x9f);
    g_assert_cmphex(qtest_readl(qts, uart), ==, 0x9f);
    qtest_quit(qts);
}

static void test_i2c_dma(void)
{
    const uint32_t data = I2C3 + 0x10;
    const uint32_t tx_desc = SRAM + 0x200;
    const uint32_t rx_desc = SRAM + 0x220;
    const uint32_t port = 36;
    const unsigned bytes = 12;
    const uint32_t tx_task[] = {
        cpu_to_le32(0xa1c86688),
        cpu_to_le32((1u << 28) | (port << 16) | (2u << 9) | 1),
        cpu_to_le32(0x100), cpu_to_le32(DDR), cpu_to_le32(data),
        cpu_to_le32(2 * (bytes + 1)), 0, cpu_to_le32(0xfffffffc),
    };
    const uint32_t rx_task[] = {
        cpu_to_le32(0xa1c86688),
        cpu_to_le32((2u << 25) | (1u << 16) | (1u << 12) | port),
        cpu_to_le32(0x100), cpu_to_le32(data), cpu_to_le32(DDR + 0x100),
        cpu_to_le32(2 * bytes), 0, cpu_to_le32(0xfffffffc),
    };
    QTestState *qts;

    if (!qtest_has_device("at24c-eeprom")) {
        g_test_skip("AT24C EEPROM model is unavailable");
        return;
    }
    qts = qtest_init(MACHINE
                     " -device at24c-eeprom,bus=i2c3,address=0x50,rom-size=256");
    qtest_writel(qts, CMU + 0x400, BIT(24) | BIT(22) | BIT(21));
    qtest_writel(qts, CMU + 0x96c, BIT(24) | BIT(20));
    qtest_writel(qts, I2C3, 0x53);
    qtest_writel(qts, I2C3 + 0x04, 0x50);
    qtest_writel(qts, I2C3 + 0x38, BIT(9));
    qtest_writel(qts, I2C3 + 0x48, 1);
    qtest_writel(qts, data, 0x20);
    qtest_writew(qts, DDR, 0x20);
    for (unsigned index = 0; index < bytes; index++) {
        bool last = index + 1 == bytes;

        qtest_writel(qts, data, (0x80 + index) | (last ? BIT(9) : 0));
        qtest_writew(qts, DDR + 2 * (index + 1), BIT(8) |
                     (!index ? BIT(10) : 0) | (last ? BIT(9) : 0));
    }
    qtest_writel(qts, I2C3 + 0x3c, BIT(9));
    qtest_writel(qts, I2C3 + 0x88, 3);
    qtest_memset(qts, DDR + 0x100, 0x5a, 2 * bytes);
    qtest_memwrite(qts, tx_desc, tx_task, sizeof(tx_task));
    qtest_memwrite(qts, rx_desc, rx_task, sizeof(rx_task));
    qtest_writel(qts, DMA0, 0x707);
    qtest_writel(qts, DMA0 + 0x108, tx_desc);
    qtest_writel(qts, DMA0 + 0x188, rx_desc);
    qtest_writel(qts, DMA0 + 0x100, 1);
    qtest_writel(qts, DMA0 + 0x180, 1);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, DMA0 + 0x40), ==, 0);
    g_assert_cmphex(qtest_readw(qts, DDR + 0x100), ==, 0x5a5a);
    qtest_writel(qts, I2C3 + 0x84, BIT(0) | BIT(1));
    qtest_clock_step(qts, 100000);
    g_assert_cmphex(qtest_readl(qts, DMA0 + 0x40), ==, 0x707);
    g_assert_cmphex(qtest_readl(qts, PLIC + 0x1008) & BIT(0), ==, BIT(0));
    g_assert_cmphex(qtest_readl(qts, PLIC + 0x1010) & BIT(15), ==, BIT(15));
    g_assert_cmphex(qtest_readl(qts, I2C3 + 0x3c), ==, BIT(9));
    g_assert_cmphex(qtest_readl(qts, I2C3 + 0x40) & 3, ==, 0);
    g_assert_cmpuint(qtest_readl(qts, I2C3 + 0x9c), ==, 0);
    for (unsigned index = 0; index < bytes; index++) {
        g_assert_cmphex(qtest_readw(qts, DDR + 0x100 + 2 * index), ==,
                        0x80 + index);
    }
    qtest_quit(qts);
}

static void test_mbox(void)
{
    QTestState *qts = qtest_init(MACHINE);

    g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0xffc), ==, 0x101);
    g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0x04), ==, 0x10001000);
    g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0x0c), ==, 0x101);
    qtest_writel(qts, MBOX_APP + 0x0c, 0x101);
    qtest_writel(qts, MBOX_APP + 0x04, 0x02001000);
    qtest_writel(qts, MBOX_APP + 0x08, BIT(11) | BIT(9));
    qtest_writel(qts, MBOX_RT + 0x10, 0x01234567);
    g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0x0c), ==, 0);
    qtest_writel(qts, MBOX_RT + 0x14, 0x89abcdef);
    g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0x0c), ==, BIT(11) | BIT(9));
    g_assert_cmphex(qtest_readl(qts, PLIC_PENDING_80) & BIT(24), ==, BIT(24));
    g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0x04), ==, 0x02021000);
    g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0x18), ==, 0x01234567);
    g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0x1c), ==, 0x89abcdef);
    g_assert_cmphex(qtest_readl(qts, MBOX_RT + 0x0c) & BIT(3), ==, BIT(3));
    qtest_writel(qts, MBOX_APP + 0x0c, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0x0c), ==, 0);
    qtest_writel(qts, MBOX_APP, BIT(1));
    qtest_writel(qts, MBOX_APP + 0x14, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, MBOX_RT + 0x0c) & BIT(11), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MBOX_RT + 0x1c), ==, 0x12345678);
    qtest_readl(qts, MBOX_RT + 0x18);
    g_assert_cmphex(qtest_readl(qts, MBOX_RT + 0x0c) & BIT(10), ==, BIT(10));
    qtest_writel(qts, MBOX_APP + 0x04, 0x10005000);
    for (uint32_t word = 0; word <= 32; word++) {
        qtest_writel(qts, MBOX_APP + 0x10, word);
    }
    g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0x0c) & BIT(2), ==, BIT(2));
    g_assert_cmphex(qtest_readl(qts, MBOX_RT + 0x18), ==, 0);
    qtest_writel(qts, MBOX_RT + 0x04, BIT(31) | 0x10001000);
    g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0x04) & 0xff, ==, 0);
    qtest_quit(qts);
}

static void test_mbox_completion_queue(const void *opaque)
{
    bool replay = GPOINTER_TO_INT(opaque);
    const uint32_t complete = BIT(11);
    const uint32_t thresholds = 0x10001000;
    QTestState *qts = qtest_initf(MACHINE " -global driver=artinchip-mbox-v1.1,"
        "property=experimental-replay-completions,value=%s",
        replay ? "on" : "off");

    qtest_irq_intercept_out_named(qts, "/machine/soc/mbox", "sysbus-irq");
    qtest_writel(qts, MBOX_APP + 8, complete);
    for (unsigned batch = 0; batch < 8; batch++) {
        for (unsigned word = 0; word < 5; word++) {
            qtest_writel(qts, MBOX_RT + 0x14, batch * 5 + word);
        }
        for (unsigned word = 0; word < 4; word++) {
            g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0x18), ==,
                            batch * 5 + word);
        }
        qtest_writel(qts, MBOX_APP + 0xc, complete);
        g_assert_cmphex(qtest_readl(qts, MBOX_APP + 4), ==,
                        thresholds | BIT(16));
        g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0xc) & complete, ==,
                        replay ? complete : 0);
        g_assert_cmpint(qtest_get_irq(qts, 0), ==, replay);
        g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0x1c), ==, batch * 5 + 4);
        qtest_writel(qts, MBOX_APP + 0xc, complete);
        g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0xc) & complete, ==, 0);
    }

    qtest_writel(qts, MBOX_RT + 0x14, 0x11223344);
    qtest_writel(qts, MBOX_RT + 0x10, 0x55667788);
    qtest_writel(qts, MBOX_RT, BIT(1));
    qtest_writel(qts, MBOX_RT + 0x14, 0x99aabbcc);
    g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0x18), ==, 0x11223344);
    qtest_writel(qts, MBOX_APP + 0xc, complete);
    g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0xc) & complete, ==, 0);
    g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0x18), ==, 0x55667788);
    g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0x18), ==, 0x99aabbcc);
    qtest_writel(qts, MBOX_RT, 0);

    qtest_writel(qts, MBOX_RT + 0x14, UINT32_MAX);
    for (unsigned word = 0; word < 32; word++) {
        qtest_writel(qts, MBOX_RT + 0x10, word);
    }
    qtest_writel(qts, MBOX_APP + 0xc, complete);
    g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0xc) & complete, ==, 0);
    for (unsigned word = 0; word < 32; word++) {
        g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0x18), ==, word);
    }

    qtest_writel(qts, MBOX_RT + 0x14, 0xaabbccdd);
    qtest_writel(qts, MBOX_APP + 4, thresholds | BIT(31));
    qtest_writel(qts, MBOX_APP + 0xc, complete);
    g_assert_cmphex(qtest_readl(qts, MBOX_APP + 4), ==, thresholds);
    g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0xc) & complete, ==, 0);

    qtest_writel(qts, MBOX_RT + 0x14, 0xd00dfeed);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, MBOX_APP + 4), ==, thresholds);
    g_assert_cmphex(qtest_readl(qts, MBOX_APP + 8), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0xc), ==, 0x101);
    qtest_writel(qts, MBOX_APP + 8, complete);
    qtest_writel(qts, MBOX_RT + 0x14, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0x1c), ==, 0x12345678);
    qtest_writel(qts, MBOX_APP + 0xc, complete);
    g_assert_cmphex(qtest_readl(qts, MBOX_APP + 0xc) & complete, ==, 0);
    qtest_quit(qts);
}

static void test_mcan_frames(void)
{
    const hwaddr bases[] = { 0x102c0000, 0x012c0000 };
    const hwaddr clocks[] = { CMU, PRCM };
    const unsigned interrupts[] = { 42, 36 };
    const uint32_t gates = BIT(24) | BIT(21) | BIT(17) | BIT(16);
    const uint32_t event_and_rx = BIT(12) | BIT(0);
    QTestState *qts = qtest_init(
        "-M artinchip-d33x-demo132-nand,canbus0=app,canbus1=app,"
        "canbus2=rt,canbus3=rt -bios none"
        " -object can-bus,id=app -object can-bus,id=rt");

    qtest_writel(qts, PRCM + 0xff0, BIT(29) | BIT(28) | 9);
    qtest_writel(qts, CMU + 0xf10, BIT(16) | BIT(18) | (49 << 8));
    for (unsigned domain = 0; domain < ARRAY_SIZE(bases); domain++) {
        hwaddr base = bases[domain];
        hwaddr ram = base + 0x8000;
        hwaddr clock = clocks[domain] + 0x450;

        for (unsigned port = 0; port < 2; port++) {
            hwaddr regs = base + 0x1000 * port;
            uint32_t partition = 0x1000 * port;

            g_assert_cmphex(qtest_readl(qts, regs), ==, 0);
            qtest_writel(qts, clock + 4 * port, gates);
            g_assert_cmphex(qtest_readl(qts, regs), ==, 0x33100000);
            g_assert_cmphex(qtest_readl(qts, regs + 4), ==, 0x87654321);
            qtest_writel(qts, regs + 0x18, 3);
            qtest_writel(qts, regs + 0xbc, 7);
            qtest_writel(qts, regs + 0xc8, 7);
            qtest_writel(qts, regs + 0xa0, BIT(16) | partition | 0x100);
            qtest_writel(qts, regs + 0xc0, BIT(24) | partition | 0x200);
            qtest_writel(qts, regs + 0xf0, BIT(16) | partition | 0x300);
            qtest_writel(qts, regs + 0x54, event_and_rx);
            qtest_writel(qts, regs + 0x58, BIT(12));
            qtest_writel(qts, regs + 0x5c, 3);
            qtest_writel(qts, regs + 0x18, 0x303);
            qtest_writel(qts, regs + 0x18, 0x300);
        }
        for (unsigned sender = 0; sender < 2; sender++) {
            unsigned receiver = 1 - sender;
            hwaddr tx = base + sender * 0x1000;
            hwaddr rx = base + receiver * 0x1000;
            hwaddr tx_data = ram + sender * 0x1000 + 0x200;
            hwaddr rx_data = ram + receiver * 0x1000 + 0x100;
            hwaddr event = ram + sender * 0x1000 + 0x300;
            uint32_t id = sender ? BIT(30) | 0x1234567 : 0x321 << 18;
            uint32_t format = sender ? 0x003f0000 : 0x00080000;
            unsigned words = sender ? 16 : 2;
            unsigned tx_irq = interrupts[domain] + 3 * sender + 1;
            unsigned rx_irq = interrupts[domain] + 3 * receiver;

            qtest_writel(qts, tx_data, id);
            qtest_writel(qts, tx_data + 4, 0x5a800000 | format);
            for (unsigned word = 0; word < words; word++) {
                qtest_writel(qts, tx_data + 8 + 4 * word, 0xa1b2c300 + word);
            }
            qtest_writel(qts, tx + 0xd0, 1);
            g_assert_cmphex(qtest_readl(qts, tx + 0xd8), ==, 1);
            g_assert_cmphex(qtest_readl(qts, rx + 0xa4), ==, BIT(24) | 1);
            g_assert_cmphex(qtest_readl(qts, tx + 0xf4), ==, BIT(24) | 1);
            g_assert_cmphex(qtest_readl(qts, rx_data), ==, id);
            g_assert_cmphex(qtest_readl(qts, rx_data + 4), ==,
                            BIT(31) | format);
            g_assert_cmphex(qtest_readl(qts, event), ==, id);
            g_assert_cmphex(qtest_readl(qts, event + 4), ==,
                            0x5a400000 | format);
            for (unsigned word = 0; word < words; word++) {
                g_assert_cmphex(qtest_readl(qts, rx_data + 8 + 4 * word), ==,
                                0xa1b2c300 + word);
            }
            g_assert_true(qtest_readl(qts, PLIC + 0x1004) & BIT(tx_irq - 32));
            g_assert_true(qtest_readl(qts, PLIC + 0x1004) & BIT(rx_irq - 32));
            qtest_writel(qts, tx + 0x50, UINT32_MAX);
            qtest_writel(qts, rx + 0x50, UINT32_MAX);
            qtest_writel(qts, tx + 0xf8, 0);
            qtest_writel(qts, rx + 0xa8, 0);
            g_assert_cmphex(qtest_readl(qts, tx + 0xf4), ==, 0);
            g_assert_cmphex(qtest_readl(qts, rx + 0xa4), ==, 0);
        }
        qtest_writel(qts, base + 0x18, 0x301);
        qtest_writel(qts, base + 0x18, 0x303);
        qtest_writel(qts, base + 0xc0, BIT(24) | 0x1ffc);
        qtest_writel(qts, base + 0x18, 0x300);
        qtest_writel(qts, base + 0xd0, 1);
        g_assert_cmphex(qtest_readl(qts, base + 0x50), ==, BIT(17));
        g_assert_cmphex(qtest_readl(qts, base + 0xd8), ==, 0);
        qtest_writel(qts, clock, gates & ~BIT(16));
        g_assert_cmphex(qtest_readl(qts, base), ==, 0);
        qtest_writel(qts, clock, gates);
        g_assert_cmphex(qtest_readl(qts, base + 0x50), ==, BIT(17));
        qtest_writel(qts, clock, 0);
        qtest_writel(qts, clock, gates);
        g_assert_cmphex(qtest_readl(qts, base + 0x18), ==, 1);
        g_assert_cmphex(qtest_readl(qts, base + 0x50), ==, 0);
    }
    qtest_quit(qts);
}

static void uart_setup_timeout_loopback(QTestState *qts, hwaddr uart)
{
    qtest_writel(qts, uart + 0x0c, BIT(7) | 3);
    qtest_writel(qts, uart, 1);
    qtest_writel(qts, uart + 0x04, 0);
    qtest_writel(qts, uart + 0x0c, 3);
    qtest_writel(qts, uart + 0x08, BIT(6) | 1);
    qtest_writel(qts, uart + 0x10, BIT(4));
    qtest_writel(qts, uart + 0x04, 1);
}

#ifndef _WIN32
static void test_peripheral_migration(void)
{
    const char *machine = MACHINE " -global driver=artinchip-mbox-v1.1,"
                          "property=experimental-replay-completions,value=on"
                          " -blockdev driver=null-co,node-name=sdmc-card"
                          " -device sd-card,bus=sdmc1,drive=sdmc-card";
    g_autofree char *directory = g_dir_make_tmp("d33x-migrate-XXXXXX", NULL);
    g_autofree char *socket_path = g_build_filename(directory, "stream", NULL);
    g_autofree char *uri = g_strdup_printf("unix:%s", socket_path);
    const hwaddr can = 0x102c0000;
    const hwaddr ram = 0x102c8000;
    const hwaddr dma_channel = DMA0 + 0x100 + 11 * 0x80;
    const hwaddr error_channel = DMA0 + 0x100 + 10 * 0x80;
    const hwaddr gpai_channel = GPAI + 0x4c0;
    const hwaddr gpt = 0x11300100;
    const hwaddr gpt_clock = CMU + 0xa04;
    const uint32_t gpt_gate = BIT(24) | BIT(21);
    const uint32_t gpai_irq = BIT(4) | BIT(5);
    const uint32_t fill = 0x193a5b7c;
    const uint32_t fill_task[] = {
        cpu_to_le32(0xa1c86688), cpu_to_le32(0x47814781), cpu_to_le32(128),
        cpu_to_le32(DDR), cpu_to_le32(DDR), cpu_to_le32(4101),
        cpu_to_le32(0x00ff0000), cpu_to_le32(0xfffffffc),
    };
    QTestState *source = qtest_init(machine);
    QTestState *target = qtest_initf("%s -incoming defer", machine);
    int64_t source_time;
    int64_t de_start;
    bool complete = false;

    g_assert_nonnull(directory);
    qtest_writel(source, CMU + 0xf10, BIT(16) | BIT(18) | (49 << 8));
    qtest_writel(source, CMU + 0x418,
                 BIT(24) | BIT(22) | BIT(21) | BIT(17) | BIT(16));
    qtest_writel(source, CE + 8, DDR + 4);
    qtest_writel(source, CE + 12, BIT(31));
    g_assert_cmphex(qtest_readl(source, CE + 20), ==, 8);
    qtest_writel(source, CMU + 0x904, BIT(20) | BIT(16));
    qtest_writel(source, SID + 0x24, 0x3312);
    qtest_writel(source, MBOX_RT + 0x14, 0x23456789);
    qtest_writel(source, CMU + 0x450, BIT(24) | BIT(21) | BIT(17) | BIT(16));
    qtest_writel(source, can + 0x18, 3);
    qtest_writel(source, can + 0xa0, BIT(16) | 0x100);
    qtest_writel(source, can + 0xc0, BIT(24) | 0x200);
    qtest_writel(source, can + 0xf0, BIT(16) | 0x300);
    qtest_writel(source, can + 0x18, 0x83);
    qtest_writel(source, can + 0x10, BIT(4));
    qtest_writel(source, can + 0x18, 0x80);
    qtest_writel(source, ram + 0x200, 0x321 << 18);
    qtest_writel(source, ram + 0x204, 0x00840000);
    qtest_writel(source, ram + 0x208, 0x76543210);
    qtest_writel(source, can + 0xd0, 1);
    qtest_writel(source, CMU + 0x400, BIT(21) | BIT(22) | BIT(24));
    qtest_memwrite(source, SRAM + 0x200, fill_task, sizeof(fill_task));
    qtest_writel(source, DMA0 + 8, BIT(26));
    qtest_writel(source, dma_channel + 0x18, fill);
    qtest_writel(source, dma_channel + 8, SRAM + 0x200);
    qtest_writel(source, dma_channel, 1);
    qtest_writel(source, error_channel + 8, SRAM + 1);
    qtest_writel(source, error_channel, 1);
    qtest_clock_step(source, 1000);
    g_assert_cmphex(qtest_readl(source, DMA0 + 0x48), ==, BIT(24) | BIT(20));
    g_assert_cmphex(qtest_readl(source, dma_channel + 0x1c), ==, 5);
    g_assert_cmphex(qtest_readl(source, DDR + 4092), ==, fill);
    g_assert_cmphex(qtest_readl(source, DDR + 4096), ==, 0);
    qtest_writel(source, dma_channel + 4, BIT(1));
    qtest_writel(source, CMU + 0x9a4, BIT(24) | BIT(20));
    qtest_writel(source, GPAI, BIT(23) | BIT(0));
    qtest_writel(source, GPAI + 8, BIT(15));
    qtest_writel(source, gpai_channel + 4, gpai_irq);
    qtest_writel(source, gpai_channel + 8, 1200);
    qtest_writel(source, gpai_channel + 0x10, 0x05000600);
    qtest_writel(source, gpai_channel + 0x18, BIT(0));
    gpai_set_sample(source, 0x123);
    qtest_writel(source, gpai_channel, 0x2f02);
    qtest_writel(source, CMU + 0x9ac, BIT(24) | BIT(20));
    qtest_writel(source, TSEN, BIT(16) | BIT(0));
    qtest_writel(source, TSEN + 0x104, (1 << 16) | 1199);
    qtest_writel(source, TSEN + 0x114, BIT(31) | (2000 << 16) | 2200);
    qtest_writel(source, TSEN + 0x100, 0x2f02);
    tsen_set_sample(source, 2300);
    qtest_clock_step(source, 100000);
    gpai_set_sample(source, 0x700);
    source_time = qtest_clock_step(source, 100000);
    g_assert_cmphex(qtest_readl(source, GPAI + 0x10), ==, BIT(15));
    qtest_writel(source, CMU + 0x840,
                 BIT(24) | BIT(20) | BIT(17) | BIT(16) | 9);
    uart_setup_timeout_loopback(source, AP_UART0);
    qtest_writel(source, AP_UART0, 0x6d);
    qtest_writel(source, CMU + 0x110, BIT(12) | 5);
    qtest_writel(source, gpt_clock, gpt_gate);
    qtest_writel(source, gpt + 0x04, 199);
    qtest_writel(source, gpt + 0x14, 9);
    qtest_writel(source, gpt, 1);
    qtest_writel(source, CMU + 0x814, BIT(24) | BIT(21));
    qtest_writel(source, EPWM, 1800);
    qtest_writel(source, EPWM + 0x14, 750);
    qtest_writel(source, EPWM + 0x0c, 1);
    qtest_writel(source, EPWM + 0x58, BIT(4) | 3);
    qtest_writel(source, EPWM + 0x5c, 1);
    qtest_writel(source, EPWM_GLOBAL + 0x20, BIT(0));
    qtest_writel(source, EPWM_GLOBAL + 0x14, 1);
    qtest_writel(source, EPWM_GLOBAL + 0x24, BIT(0) | BIT(1));
    qtest_writel(source, CAP + 0x18, BIT(8) | BIT(2) | BIT(1));
    qtest_writel(source, CAP + 0x1c, BIT(4));
    qtest_writel(source, GPIO + 0x38c, 10);
    qtest_set_irq_in(source, "/machine/soc/gpio", "pin-in", 3 * 32 + 3, 1);
    g_assert_cmphex(qtest_readl(source, CAP + 0x34), ==, BIT(16));
    qtest_writel(source, GPIO + 0x494, 7);
    qtest_writel(source, CAP + 0x118, BIT(8));
    qtest_writel(source, CAP + 0x130, (200 << 8) | 6);
    qtest_writel(source, CAP + 0x11c, BIT(4));
    qtest_set_irq_in(source, "/machine/soc/gpio", "pin-in", 4 * 32 + 5, 1);
    de_start = qtest_clock_step(source, 4500);
    g_assert_cmpuint(qtest_readl(source, gpt + 0x10), ==, 4);
    qtest_writel(source, gpt_clock, BIT(24));
    g_assert_cmphex(qtest_readl(source, EPWM + 0x60), ==, 0);
    g_assert_cmphex(qtest_readl(source, CAP + 0x124), ==, 0);
    qtest_writel(source, CMU + 0xfa0, BIT(16) | BIT(18) | (3 << 8));
    qtest_writel(source, CMU + 0x220, BIT(17) | 1);
    qtest_writel(source, CMU + 0x224, 1);
    qtest_writel(source, CMU + 0x8c0,
                 BIT(16) | BIT(17) | BIT(20) | BIT(22) | BIT(24));
    qtest_writel(source, DE, 1);
    qtest_writel(source, DE + 0x10110, 3 << 16);
    qtest_writel(source, DE + 0x1010c, 2);
    qtest_writel(source, DE + 0x10100, 1);
    g_assert_cmphex(qtest_readl(source, DE + 0x10108), ==, 0);

    qtest_writel(source, CMU + 0xf80, 0x00052700);
    qtest_writel(source, CMU + 0x474,
                BIT(24) | BIT(21) | BIT(17) | BIT(16) | 7);
    qtest_writel(source, SDMC1 + 0x34, 1);
    qtest_writel(source, SDMC1 + 0x0c, BIT(31) | BIT(21));
    qtest_writel(source, SDMC1 + 0x34, 0);

    qtest_qmp_assert_success(target, "{'execute':'migrate-incoming',"
                             "'arguments':{'uri':%s}}", uri);
    qtest_qmp_assert_success(source, "{'execute':'migrate',"
                             "'arguments':{'uri':%s}}", uri);
    for (unsigned attempt = 0; attempt < 300; attempt++) {
        QDict *result = qtest_qmp_assert_success_ref(target,
                                      "{'execute':'query-migrate'}");
        const char *status = qdict_get_try_str(result, "status");

        g_assert_cmpstr(status, !=, "failed");
        g_assert_cmpstr(status, !=, "cancelled");
        complete = g_strcmp0(status, "completed") == 0;
        qobject_unref(result);
        if (complete) {
            break;
        }
        g_usleep(50000);
    }
    g_assert_true(complete);

    g_assert_cmphex(qtest_readl(target, SDMC1 + 0x34), ==, 0);
    qtest_writel(target, SDMC1 + 0x08, 0x1aa);
    qtest_writel(target, SDMC1 + 0x0c, BIT(31) | BIT(6) | 8);
    g_assert_cmphex(qtest_readl(target, SDMC1 + 0x10), ==, 0x1aa);

    qtest_clock_set(target, source_time + 5000);
    g_assert_cmphex(qtest_readl(target, EPWM + 0x60), ==, 0);
    qtest_writel(target, gpt_clock, gpt_gate);
    g_assert_cmpuint(qtest_readl(target, gpt + 0x10), ==, 4);
    qtest_set_irq_in(target, "/machine/soc/gpio", "pin-in", 3 * 32 + 3, 1);
    g_assert_cmphex(qtest_readl(target, CAP + 0x34), ==, BIT(16));
    qtest_set_irq_in(target, "/machine/soc/gpio", "pin-in", 3 * 32 + 3, 0);
    g_assert_cmphex(qtest_readl(target, CAP + 0x34), ==, BIT(17));
    g_assert_cmpuint(qtest_readl(target, CAP + 0x0c), ==, 1000);
    g_assert_cmphex(qtest_readl(target, AP_UART0 + 0x08) & 0xf, ==, 1);
    qtest_clock_step(target, 1000);
    g_assert_cmphex(qtest_readl(target, AP_UART0 + 0x08) & 0xf, ==, 0xc);
    g_assert_cmphex(qtest_readl(target, AP_UART0), ==, 0x6d);
    g_assert_cmphex(qtest_readl(target, CAP + 0x124), ==, 0);
    qtest_clock_set(target, source_time + 12000);
    g_assert_cmphex(qtest_readl(target, EPWM + 0x60), ==, BIT(0));
    g_assert_cmphex(qtest_readl(target, gpt + 0x0c), ==, 1);
    g_assert_cmphex(qtest_readl(target, gpt), ==, BIT(24) | BIT(0));
    g_assert_cmphex(qtest_readl(target, CAP + 0x124), ==, BIT(1));
    g_assert_cmpuint(qtest_readl(target, CAP + 0x108), ==, 2400);
    qtest_writel(target, AP_UART0, 0x72);
    qtest_clock_step(target, 5000);
    g_assert_cmphex(qtest_readl(target, AP_UART0 + 0x08) & 0xf, ==, 1);
    qtest_clock_step(target, 1000);
    g_assert_cmphex(qtest_readl(target, AP_UART0 + 0x08) & 0xf, ==, 0xc);
    g_assert_cmphex(qtest_readl(target, AP_UART0), ==, 0x72);

    g_assert_cmphex(qtest_readl(target, gpai_channel + 0x10), ==, 0x05000600);
    g_assert_cmphex(qtest_readl(target, GPAI + 0x10), ==, BIT(15));
    g_assert_cmphex(qtest_readl(target, gpai_channel + 0x24), ==, 0x123);
    g_assert_cmphex(qtest_readl(target, gpai_channel + 0x24), ==, 0x700);
    qtest_writel(target, gpai_channel + 4, gpai_irq | BIT(20));
    qtest_clock_set(target, source_time + 100000);
    g_assert_cmphex(qtest_readl(target, gpai_channel + 4), ==, gpai_irq);
    g_assert_cmphex(qtest_readl(target, gpai_channel + 0x24), ==, 0x700);
    gpai_set_sample(target, 0x400);
    qtest_clock_step(target, 100000);
    g_assert_cmphex(qtest_readl(target, gpai_channel + 4), ==,
                    gpai_irq | BIT(21));
    g_assert_cmphex(qtest_readl(target, TSEN + 0x110) & 0xf000000, ==, BIT(24));
    qtest_writel(target, TSEN + 0x110, BIT(24));
    qtest_clock_step(target, 100000);
    g_assert_cmpuint(qtest_readl(target, TSEN + 0x10c), ==, 2300);
    g_assert_cmphex(qtest_readl(target, TSEN + 0x110) & 0xf000000, ==, 0);
    tsen_set_sample(target, 1900);
    qtest_clock_step(target, 100000);
    g_assert_cmphex(qtest_readl(target, TSEN + 0x110) & 0xf000000, ==, BIT(25));

    g_assert_cmphex(qtest_readl(target, CE + 8), ==, DDR + 4);
    g_assert_cmphex(qtest_readl(target, CE + 4), ==, 1);
    g_assert_cmphex(qtest_readl(target, CE + 20), ==, 8);
    g_assert_cmphex(qtest_readl(target, SID + 0x24), ==, 0x3312);
    qtest_writel(target, MBOX_APP + 0xc, BIT(11));
    g_assert_true(qtest_readl(target, MBOX_APP + 0xc) & BIT(11));
    g_assert_cmphex(qtest_readl(target, MBOX_APP + 0x18), ==, 0x23456789);
    qtest_writel(target, MBOX_APP + 0xc, BIT(11));
    g_assert_false(qtest_readl(target, MBOX_APP + 0xc) & BIT(11));
    g_assert_cmphex(qtest_readl(target, can + 0xa4), ==, BIT(24) | 1);
    g_assert_cmphex(qtest_readl(target, can + 0xf4), ==, BIT(24) | 1);
    g_assert_cmphex(qtest_readl(target, ram + 0x108), ==, 0x76543210);
    qtest_writel(target, can + 0xa8, 0);
    qtest_writel(target, can + 0xf8, 0);
    g_assert_cmphex(qtest_readl(target, can + 0xa4), ==, 0);
    g_assert_cmphex(qtest_readl(target, can + 0xf4), ==, 0);
    g_assert_cmphex(qtest_readl(target, dma_channel + 0x18), ==, fill);
    g_assert_cmphex(qtest_readl(target, dma_channel + 0x1c), ==, 5);
    g_assert_cmphex(qtest_readl(target, DMA0 + 0x48), ==, BIT(24) | BIT(20));
    g_assert_false(qtest_readl(target, PLIC + 0x1008) & BIT(0));
    qtest_writel(target, DMA0 + 0x48, BIT(20));
    g_assert_cmphex(qtest_readl(target, DMA0 + 0x48), ==, BIT(24));
    qtest_writel(target, dma_channel + 4, 0);
    qtest_clock_step(target, 1000);
    g_assert_cmphex(qtest_readl(target, DDR + 4096), ==, fill);
    g_assert_cmphex(qtest_readl(target, DDR + 4100), ==, 0x7c);
    g_assert_cmphex(qtest_readl(target, DMA0 + 0x48), ==, 7u << 24);
    g_assert_true(qtest_readl(target, PLIC + 0x1008) & BIT(0));
    qtest_writel(target, DMA0 + 0x48, 7u << 24);
    g_assert_cmphex(qtest_readl(target, DMA0 + 0x48), ==, 0);
    qtest_clock_set(target, de_start + 499999);
    g_assert_cmphex(qtest_readl(target, DE + 0x10108), ==, 0);
    qtest_clock_step(target, 1);
    g_assert_cmphex(qtest_readl(target, DE + 0x10108), ==, BIT(1));
    qtest_quit(source);
    qtest_quit(target);
    unlink(socket_path);
    g_assert_cmpint(rmdir(directory), ==, 0);
}
#endif

static void test_axicfg(void)
{
    QTestState *qts = qtest_init(MACHINE);

    g_assert_cmphex(qtest_readl(qts, AXICFG + 0xffc), ==, 0x201);
    qtest_writel(qts, AXICFG + 0xffc, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, AXICFG + 0xffc), ==, 0x201);
    qtest_writel(qts, AXICFG + 0x020, UINT32_MAX);
    qtest_writel(qts, AXICFG + 0x030, 0x04010000);
    qtest_writel(qts, AXICFG + 0x100, 0x07010000);
    g_assert_cmphex(qtest_readl(qts, AXICFG + 0x020), ==, 0x0f010000);
    g_assert_cmphex(qtest_readl(qts, AXICFG + 0x030), ==, 0x04010000);
    g_assert_cmphex(qtest_readl(qts, AXICFG + 0x100), ==, 0x07010000);
    g_assert_cmphex(qtest_readl(qts, AXICFG + 0x040), ==, 0);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, AXICFG + 0x020), ==, 0);
    g_assert_cmphex(qtest_readl(qts, AXICFG + 0x030), ==, 0);
    g_assert_cmphex(qtest_readl(qts, AXICFG + 0x100), ==, 0);
    qtest_quit(qts);
}

static void test_rt_uart(void)
{
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, RT_UART0 + 0x0c, 3);
    qtest_writel(qts, RT_UART0 + 0x10, BIT(4));
    qtest_writel(qts, RT_UART0 + 0x04, BIT(0));
    qtest_writel(qts, RT_UART0, 0x5a);
    g_assert_cmphex(qtest_readl(qts, RT_UART0 + 0x14) & BIT(0), ==, BIT(0));
    g_assert_cmphex(qtest_readl(qts, PLIC + 0x1000) & BIT(22), ==, BIT(22));
    g_assert_cmphex(qtest_readl(qts, RT_UART0), ==, 0x5a);
    g_assert_cmphex(qtest_readl(qts, RT_UART0 + 0x14) & BIT(0), ==, 0);
    qtest_quit(qts);
}

static void test_uart_clock(gconstpointer opaque)
{
    bool rt = GPOINTER_TO_INT(opaque);
    const uint32_t uart = rt ? RT_UART0 : AP_UART0;
    const uint32_t gate = (rt ? PRCM : CMU) + 0x840;
    const uint32_t pll = rt ? PRCM + 0xf00 : CMU + 0xf10;
    const uint32_t gates = BIT(24) | BIT(20) | BIT(17) | BIT(16);
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, pll, 0x08053100);
    qtest_writel(qts, gate, gates | 19);
    uart_setup_timeout_loopback(qts, uart);
    qtest_writel(qts, uart, 0x4b);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, uart + 0x08) & 0xf, ==, 1);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, uart + 0x08) & 0xf, ==, 0xc);
    g_assert_cmphex(qtest_readl(qts, uart), ==, 0x4b);

    if (rt) {
        qtest_writel(qts, PRCM + 0xff0, BIT(30) | 9);
        qtest_writel(qts, gate, gates);
    } else {
        qtest_writel(qts, gate, gates | 9);
    }
    qtest_writel(qts, uart, 0x65);
    qtest_clock_step(qts, rt ? 26000 : 5000);
    g_assert_cmphex(qtest_readl(qts, uart + 0x08) & 0xf, ==, 1);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, uart + 0x08) & 0xf, ==, 0xc);
    g_assert_cmphex(qtest_readl(qts, uart), ==, 0x65);
    qtest_quit(qts);
}

#ifdef CONFIG_ARTINCHIP_VE_AVC
static void test_ve_avc(void)
{
    const uint32_t luma_addr = DDR + 0x1000;
    const uint32_t chroma_addr = DDR + 0x2000;
    const uint32_t predicted_luma = DDR + 0x3000;
    const uint32_t predicted_chroma = DDR + 0x4000;
    uint8_t slice[2 + 256 + 128 + 1] = { 0x01, 0xa0 };
    uint8_t luma[256], chroma[128];
    uint8_t predicted[256];
    QTestState *qts = qtest_init(MACHINE);

    for (unsigned index = 0; index < sizeof(luma); index++) {
        slice[2 + index] = 32 + index % 64;
    }
    memset(slice + 2 + sizeof(luma), 0x58, sizeof(chroma) / 2);
    memset(slice + 2 + sizeof(luma) + sizeof(chroma) / 2, 0xa0,
           sizeof(chroma) / 2);
    slice[sizeof(slice) - 1] = 0x80;
    qtest_memwrite(qts, DDR, slice, sizeof(slice));
    qtest_writel(qts, CMU + 0xf10, BIT(16) | BIT(18) | (49 << 8));
    qtest_writel(qts, CMU + 0x8c8, BIT(16) | BIT(17) | BIT(20) | BIT(22) |
                 BIT(24));
    qtest_writel(qts, VE, 1);
    qtest_writel(qts, VE + 0x08, 1);
    qtest_writel(qts, VE + 0x0c, 1);
    qtest_writel(qts, VE + 0x10, 1);
    qtest_writel(qts, PLIC + VE_IRQ * 4, 1);
    qtest_writel(qts, PLIC + 0x2000 + (VE_IRQ / 32) * 4, BIT(VE_IRQ % 32));
    qtest_writel(qts, VE_PIC + 20, BIT(16) | 16);
    qtest_writel(qts, VE_PIC + 24, (16 << 16) | 16);
    qtest_writel(qts, VE_PIC + 28, luma_addr);
    qtest_writel(qts, VE_PIC + 32, chroma_addr);
    qtest_writel(qts, VE + 0x1020, 0x003d0000);
    qtest_writel(qts, VE + 0x1028, 0x1200);
    qtest_writel(qts, VE + 0x102c, BIT(31));
    qtest_writel(qts, VE + 0x1038, 0x100);
    qtest_writel(qts, VE + 0x1044, 26);
    qtest_writel(qts, VE + 0x1c4c, 0x10c);
    qtest_writel(qts, VE + 0x1c50, 1);
    for (unsigned index = 0; index < 96; index++) {
        qtest_writel(qts, VE + 0x1610, 0xc0000010 | (index << 16));
    }
    qtest_writel(qts, VE + 0x1004, 7);
    qtest_writel(qts, VE + 0x1010, 2);
    g_assert_cmphex(qtest_readl(qts, VE + 0x1008), ==, 0);
    qtest_writel(qts, VE + 0x1200, 3);
    qtest_writel(qts, VE + 0x1204, DDR);
    qtest_writel(qts, VE + 0x120c, DDR + sizeof(slice) - 1);
    qtest_writel(qts, VE + 0x1214, 3);
    qtest_writel(qts, VE + 0x1218, sizeof(slice) * 8 - 3);
    qtest_writel(qts, VE + 0x121c, 0x80000003);
    g_assert_cmphex(qtest_readl(qts, VE + 0x1008), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, VE + 0x14e0), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, PLIC + 0x200004), ==, VE_IRQ);
    qtest_writel(qts, VE + 0x1008, 0x37);
    qtest_writel(qts, PLIC + 0x200004, VE_IRQ);
    g_assert_cmpuint(qtest_readl(qts, PLIC + 0x200004), ==, 0);
    qtest_memread(qts, luma_addr, luma, sizeof(luma));
    qtest_memread(qts, chroma_addr, chroma, sizeof(chroma));
    g_assert_cmpmem(luma, sizeof(luma), slice + 2, sizeof(luma));
    for (unsigned index = 0; index < sizeof(chroma); index++) {
        g_assert_cmphex(chroma[index], ==, index % 2 ? 0x58 : 0xa0);
    }

    qtest_writel(qts, VE + 0x1208, 1);
    qtest_writel(qts, VE + 0x14e0, 0);
    qtest_writel(qts, VE + 0x1010, 2);
    qtest_writel(qts, VE + 0x121c, 0x80000003);
    g_assert_cmphex(qtest_readl(qts, VE + 0x1008), ==, 2);
    g_assert_cmpuint(qtest_readl(qts, VE + 0x14e0), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, PLIC + 0x200004), ==, VE_IRQ);
    qtest_writel(qts, VE + 0x1008, 2);
    qtest_writel(qts, PLIC + 0x200004, VE_IRQ);

    qtest_writeb(qts, DDR, 0x50);
    qtest_writel(qts, VE_PIC, BIT(16) | 16);
    qtest_writel(qts, VE_PIC + 4, (16 << 16) | 16);
    qtest_writel(qts, VE_PIC + 8, predicted_luma);
    qtest_writel(qts, VE_PIC + 12, predicted_chroma);
    qtest_writel(qts, VE + 0x1208, 0);
    qtest_writel(qts, VE + 0x120c, DDR);
    qtest_writel(qts, VE + 0x1214, 0);
    qtest_writel(qts, VE + 0x1218, 8);
    qtest_writel(qts, VE + 0x1028, BIT(12));
    qtest_writel(qts, VE + 0x1034, 1);
    qtest_writel(qts, VE + 0x1038, 0x100);
    qtest_writel(qts, VE + 0x1c50, 0);
    qtest_writel(qts, VE + 0x1054, BIT(31) | BIT(1));
    qtest_writel(qts, VE + 0x1010, 2);
    qtest_writel(qts, VE + 0x121c, 0x80000003);
    g_assert_cmphex(qtest_readl(qts, VE + 0x1008), ==, 2);
    g_assert_cmpuint(qtest_readl(qts, PLIC + 0x200004), ==, VE_IRQ);
    qtest_writel(qts, VE + 0x1008, 2);
    qtest_writel(qts, PLIC + 0x200004, VE_IRQ);

    qtest_writel(qts, VE + 0x1054, BIT(31) | BIT(30) | BIT(1));
    qtest_writel(qts, VE + 0x1054, 0);
    qtest_writel(qts, VE + 0x10c0, 1);
    g_assert_cmphex(qtest_readl(qts, VE + 0x10c0), ==, 0x01);
    qtest_writel(qts, VE + 0x10c4, 0x42143213);
    qtest_writel(qts, VE + 0x10c8, 0x00401010);
    qtest_writel(qts, VE + 0x10cc, BIT(16) | BIT(4) | BIT(2));
    qtest_writel(qts, VE + 0x10c0, 1);
    g_assert_cmphex(qtest_readl(qts, VE + 0x10c0), ==, 0x21);
    qtest_writel(qts, VE + 0x1010, 2);
    qtest_writel(qts, VE + 0x121c, 0x80000003);
    g_assert_cmphex(qtest_readl(qts, VE + 0x1008), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, VE + 0x14e0), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, PLIC + 0x200004), ==, VE_IRQ);
    qtest_memread(qts, predicted_luma, predicted, sizeof(luma));
    g_assert_cmpmem(predicted, sizeof(luma), luma, sizeof(luma));
    qtest_memread(qts, predicted_chroma, predicted, sizeof(chroma));
    g_assert_cmpmem(predicted, sizeof(chroma), chroma, sizeof(chroma));
    qtest_writel(qts, VE + 0x1008, 1);
    qtest_writel(qts, PLIC + 0x200004, VE_IRQ);

    qtest_writel(qts, VE + 0x1024, BIT(4));
    qtest_writel(qts, VE + 0x103c, (1 << 4) | 2);
    qtest_writel(qts, VE + 0x1040, 0xc0000211);
    qtest_writel(qts, VE + 0x1040, 0x80000280);
    qtest_writel(qts, VE + 0x1040, 0xc2000400);
    qtest_writel(qts, VE + 0x1040, 0xc40004f5);
    qtest_writel(qts, VE + 0x1010, 2);
    qtest_writel(qts, VE + 0x121c, 0x80000003);
    g_assert_cmphex(qtest_readl(qts, VE + 0x1008), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, PLIC + 0x200004), ==, VE_IRQ);
    qtest_memread(qts, predicted_luma, predicted, sizeof(luma));
    for (unsigned index = 0; index < sizeof(luma); index++) {
        g_assert_cmpuint(predicted[index], ==, luma[index] + 17);
    }
    qtest_memread(qts, predicted_chroma, predicted, sizeof(chroma));
    for (unsigned index = 0; index < sizeof(chroma); index++) {
        g_assert_cmpuint(predicted[index], ==, index % 2 ? 0x58 : 0x95);
    }
    qtest_writel(qts, VE + 0x10c0, 0);
    g_assert_cmphex(qtest_readl(qts, VE + 0x10c0), ==, 0);
    qtest_writel(qts, VE + 0x1008, 1);
    qtest_writel(qts, PLIC + 0x200004, VE_IRQ);

    qtest_memset(qts, luma_addr, 0xde, 32 * 16);
    qtest_memset(qts, chroma_addr, 0xad, 32 * 8);
    qtest_writel(qts, VE_PIC + 20, BIT(16) | 32);
    qtest_writel(qts, VE_PIC + 24, (32 << 16) | 16);
    qtest_writel(qts, VE + 0x1020, 0x003d0100);
    qtest_writel(qts, VE + 0x1024, 0);
    qtest_writel(qts, VE + 0x1028, 0x1200);
    qtest_writel(qts, VE + 0x1c50, 1);
    qtest_writel(qts, VE + 0x14e0, 0);
    qtest_memwrite(qts, DDR, slice, sizeof(slice));

    for (unsigned column = 0; column < 2; column++) {
        uint8_t row_pixels[32];

        qtest_writel(qts, VE + 0x102c, column ? BIT(16) : BIT(31));
        qtest_writel(qts, VE + 0x120c, DDR + sizeof(slice) - 1);
        qtest_writel(qts, VE + 0x1214, 3);
        qtest_writel(qts, VE + 0x1218, sizeof(slice) * 8 - 3);
        qtest_writel(qts, VE + 0x1010, 2);
        qtest_writel(qts, VE + 0x121c, 0x80000003);
        g_assert_cmphex(qtest_readl(qts, VE + 0x1008), ==, 1);
        g_assert_cmpuint(qtest_readl(qts, VE + 0x14e0), ==, column + 1);
        g_assert_cmpuint(qtest_readl(qts, VE + 0x1214), ==, sizeof(slice) * 8);
        g_assert_cmpuint(qtest_readl(qts, PLIC + 0x200004), ==, VE_IRQ);
        qtest_writel(qts, VE + 0x1008, 1);
        qtest_writel(qts, PLIC + 0x200004, VE_IRQ);

        for (unsigned row = 0; row < 16; row++) {
            qtest_memread(qts, luma_addr + row * 32, row_pixels, 32);
            g_assert_cmpmem(row_pixels, 16, luma + row * 16, 16);
            for (unsigned index = 16; index < 32; index++) {
                g_assert_cmphex(row_pixels[index], ==, column ? 0x88 : 0xde);
            }
        }
        for (unsigned row = 0; row < 8; row++) {
            qtest_memread(qts, chroma_addr + row * 32, row_pixels, 32);
            g_assert_cmpmem(row_pixels, 16, chroma + row * 16, 16);
            for (unsigned index = 16; index < 32; index++) {
                g_assert_cmphex(row_pixels[index], ==, column ? 0x66 : 0xad);
            }
        }
        memset(slice + 2, 0x88, sizeof(luma));
        memset(slice + 2 + sizeof(luma), 0x66, sizeof(chroma));
        qtest_memwrite(qts, DDR, slice, sizeof(slice));
    }
    qtest_writel(qts, VE + 0x1214, 3);
    qtest_writel(qts, VE + 0x1010, 2);
    qtest_writel(qts, VE + 0x121c, 0x80000003);
    g_assert_cmphex(qtest_readl(qts, VE + 0x1008), ==, 2);
    g_assert_cmpuint(qtest_readl(qts, VE + 0x14e0), ==, 2);
    qtest_quit(qts);
}
#endif

static void test_ve_png(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const hwaddr output = DDR + 0x1000;
    const uint32_t output_extent = 20;
    const uint32_t invalid_limits[] = { output + output_extent - 1, 24 };
    const uint32_t gate = BIT(24) | BIT(22) | BIT(20) | BIT(17) | BIT(16);
    const uint8_t deflate[] = {
        1, 14, 0, 0xf1, 0xff,
        1, 255, 0, 0, 1, 255, 0,
        2, 1, 0, 255, 255, 0, 255,
    };
    const struct {
        unsigned offset;
        uint8_t byte;
        unsigned length;
        uint32_t detail;
    } errors[] = {
        { 0, 7, sizeof(deflate), BIT(25) },
        { 0, 1, sizeof(deflate) - 1, BIT(24) },
        { 12, 5, sizeof(deflate), BIT(26) },
    };

    qtest_memwrite(qts, DDR, deflate, sizeof(deflate));
    qtest_memset(qts, output, 0x5a, 24);
    qtest_writel(qts, CMU + 0xf10, BIT(16) | BIT(18) | (49 << 8));
    qtest_writel(qts, CMU + 0x8c8, gate | 1);
    g_assert_cmphex(qtest_readl(qts, VE + 0xfc), ==, 0x501);
    qtest_writel(qts, PLIC + VE_IRQ * 4, 1);
    qtest_writel(qts, PLIC + 0x2000 + (VE_IRQ / 32) * 4, BIT(VE_IRQ % 32));
    qtest_writel(qts, VE, 1);
    qtest_writel(qts, VE + 0x08, 1);
    qtest_writel(qts, VE + 0x0c, 1);
    qtest_writel(qts, VE + 0x18, 1);
    qtest_writel(qts, VE_PNG, 3);
    qtest_writel(qts, VE_PNG + 0x10, 0x201);
    qtest_writel(qts, VE_PNG + 0x14, (2 << 16) | 2);
    qtest_writel(qts, VE_PNG + 0x18, 12);
    qtest_writel(qts, VE_PNG + 0x20, DDR);
    qtest_writel(qts, VE_PNG + 0x24, DDR + sizeof(deflate) - 1);
    qtest_writel(qts, VE_PNG + 0x2c, sizeof(deflate) * 8);
    qtest_writel(qts, VE_PNG + 0x30, output);
    qtest_writel(qts, VE_PNG + 0x34, output + output_extent);
    qtest_writel(qts, VE_PNG + 0x08, 7);
    qtest_writel(qts, VE_PNG + 0x48, BIT(31) | 3);

    qtest_writel(qts, CMU + 0x8c8, (gate & ~BIT(22)) | 1);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, output), ==, 0x5a5a5a5a);
    g_assert_cmpuint(qtest_readl(qts, PLIC + 0x200004), ==, 0);
    qtest_writel(qts, CMU + 0x8c8, gate | 1);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, VE_PNG + 0x04), ==, 1);
    g_assert_cmphex(qtest_readl(qts, output), ==, 0xffff0000);
    g_assert_cmphex(qtest_readl(qts, output + 4), ==, 0xff00ff00);
    g_assert_cmphex(qtest_readl(qts, output + 8), ==, 0x5a5a5a5a);
    g_assert_cmphex(qtest_readl(qts, output + 12), ==, 0xff0000ff);
    g_assert_cmphex(qtest_readl(qts, output + 16), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, output + 20), ==, 0x5a5a5a5a);
    g_assert_cmpuint(qtest_readl(qts, PLIC + 0x200004), ==, VE_IRQ);
    qtest_writel(qts, VE_PNG + 0x04, 1);
    qtest_writel(qts, PLIC + 0x200004, VE_IRQ);
    g_assert_cmpuint(qtest_readl(qts, PLIC + 0x200004), ==, 0);

    for (unsigned index = 0; index < G_N_ELEMENTS(invalid_limits); index++) {
        uint8_t expected[24], actual[24];

        memset(expected, 0xa5, sizeof(expected));
        qtest_memwrite(qts, output, expected, sizeof(expected));
        qtest_writel(qts, VE_PNG + 0x34, invalid_limits[index]);
        qtest_writel(qts, VE_PNG + 0x08, 7);
        qtest_writel(qts, VE_PNG + 0x48, BIT(31) | 3);
        qtest_clock_step(qts, 10000);

        g_assert_cmphex(qtest_readl(qts, VE_PNG + 0x04), ==, BIT(4) | BIT(1));
        g_assert_cmphex(qtest_readl(qts, VE_PNG + 0x38), ==, 0);
        qtest_memread(qts, output, actual, sizeof(actual));
        g_assert_cmpmem(actual, sizeof(actual), expected, sizeof(expected));
        g_assert_cmpuint(qtest_readl(qts, PLIC + 0x200004), ==, VE_IRQ);
        qtest_writel(qts, VE_PNG + 0x04, BIT(1));
        qtest_writel(qts, PLIC + 0x200004, VE_IRQ);
        g_assert_cmpuint(qtest_readl(qts, PLIC + 0x200004), ==, 0);
    }

    qtest_writel(qts, VE_PNG + 0x34, output + output_extent);
    for (unsigned index = 0; index < ARRAY_SIZE(errors); index++) {
        qtest_memwrite(qts, DDR, deflate, sizeof(deflate));
        qtest_writeb(qts, DDR + errors[index].offset, errors[index].byte);
        qtest_writel(qts, VE_PNG + 0x2c, errors[index].length * 8);
        qtest_writel(qts, VE_PNG + 0x08, 1);
        g_assert_cmphex(qtest_readl(qts, VE_PNG + 0x0c), ==, 0);
        qtest_writel(qts, VE_PNG + 0x48, BIT(31) | 3);
        qtest_clock_step(qts, 10000);
        g_assert_cmphex(qtest_readl(qts, VE_PNG + 0x04), ==, BIT(4) | BIT(1));
        g_assert_cmphex(qtest_readl(qts, VE_PNG + 0x0c), ==,
                        errors[index].detail);
        g_assert_cmphex(qtest_readl(qts, output), ==, 0xa5a5a5a5);
        g_assert_cmphex(qtest_readl(qts, VE_PNG + 0x38), ==, 0);
        qtest_writel(qts, VE_PNG + 0x04, BIT(4) | BIT(1));
        g_assert_cmphex(qtest_readl(qts, VE_PNG + 0x04), ==, BIT(4));
    }

    qtest_writel(qts, CMU + 0x8c8, (gate & ~BIT(24)) | 1);
    qtest_writel(qts, CMU + 0x8c8, gate | 1);
    g_assert_cmphex(qtest_readl(qts, VE_PNG + 0x0c), ==, 0);
    g_assert_cmphex(qtest_readl(qts, VE + 0x18), ==, 0);
    g_assert_cmphex(qtest_readl(qts, VE_PNG + 0x30), ==, 0);
    qtest_quit(qts);
}

static void artvg_submit(QTestState *qts, const uint32_t *words,
                         size_t count, unsigned offset)
{
    uint8_t commands[256];
    unsigned length = count * sizeof(uint32_t);
    unsigned first = MIN(length, sizeof(commands) - offset);

    g_assert_cmpuint(length, <=, sizeof(commands));
    for (unsigned index = 0; index < count; index++) {
        stl_le_p(commands + index * 4, words[index]);
    }
    qtest_memwrite(qts, DDR + offset, commands, first);
    if (first < length) {
        qtest_memwrite(qts, DDR, commands + first, length - first);
    }
    qtest_writel(qts, ARTVG + 0x138, offset);
    qtest_writel(qts, ARTVG + 0x13c, length);
    qtest_writel(qts, ARTVG + 0x008, 1);
}

static void artvg_complete(QTestState *qts, unsigned status)
{
    g_assert_cmphex(qtest_readl(qts, ARTVG + 0x004), ==, status);
    g_assert_cmpuint(qtest_readl(qts, PLIC + 0x200004), ==, ARTVG_IRQ);
    qtest_writel(qts, ARTVG + 0x004, status);
    qtest_writel(qts, PLIC + 0x200004, ARTVG_IRQ);
    g_assert_cmpuint(qtest_readl(qts, PLIC + 0x200004), ==, 0);
}

static void test_artvg(const void *opaque)
{
    bool affine_clip = GPOINTER_TO_INT(opaque);
    QTestState *qts = qtest_init(affine_clip ? MACHINE
        " -global artinchip-artvg.experimental-affine-clip=on" : MACHINE);
    const uint32_t output = DDR + 0x1000;
    const uint32_t input = DDR + 0x2000;
    const uint32_t lut = DDR + 0x3000;
    const uint32_t gate = BIT(16) | BIT(17) | BIT(20) | BIT(22) | BIT(24);
    const uint32_t fill[] = {
        0x00300004, 0xff0000ff,
        0x00100020, 0, 0, 0, BIT(14), 0, 0, 0, 0,
        0x00b00004, 0,
        0x01000020, 0, 0x00020002, 16, 1, output, 0, 0, 0,
        0x00d00005, 0,
    };
    const uint32_t copy[] = {
        0x00100020, 1, 0x00020002, 8, 0, input, 0, 0, 0,
        0x00d00005, 0, 0,
    };
    const uint32_t blend[] = {
        0x00100004, BIT(20) | 1,
        0x00b00020, BIT(20) | 1, 0x00020002, 16, 1, output, 0, 0, 0,
        0x00d00009, BIT(16) | (3 << 11) | (1 << 8) | 1, 0,
    };
    const uint32_t keyed_blend[] = {
        0x00d00009, BIT(16) | (3 << 11) | (1 << 8) | BIT(1) | 1,
        0x00ff0000, 0,
    };
    const uint32_t invalid[] = { 0x00080005, 1 };
    const uint32_t rotate[] = {
        0x00100020, 1, 0x00020003, 12, BIT(7) | BIT(4), input, 0, 0, 0,
        0x01000020, 0, 0x00030002, 16, 1, output, 0, 0, 0,
        0x00d00005, 0,
    };
    const uint32_t rotated[] = {
        0xff000006, 0xff000003,
        0xff000005, 0xff000002,
        0xff000004, 0xff000001,
    };
    const uint32_t affine[] = {
        0x00100020, 1, 0x00020003, 12, BIT(16), input, 0, 0, 0,
        0x00580018, 0x03fe0000, 0, 0x200, 0, 0x10000, 0,
        0x01000020, 0, 0x00020002, 16, 1, output, 0, 0, 0,
        0x00d00005, 0, 0,
    };
    const uint32_t affine_outside[] = {
        0x00600004, 0x1fffff00,
        0x00d00005, 0,
    };
    const uint32_t affine_partial[] = {
        0x0058000c, 0x10000, 0, 0x1fffff00,
        0x00d00005, 0,
    };
    const uint32_t affine_pad[] = {
        0x001c0004, BIT(16) | BIT(11),
        0x00300004, 0xff123456,
        0x00580018, 0x20000, 0, 0x1fffff00, 0, 0x10000, 0x100,
        0x00d00005, 0, 0,
    };
    const uint32_t affine_replicate[] = {
        0x001c0004, BIT(16) | BIT(12) | BIT(11),
        0x00d00005, 0,
    };
    const uint32_t projective[] = {
        0x001c0004, BIT(17) | BIT(11),
        0x00480008, lut, 0,
        0x00d00005, 0, 0,
    };
    const uint32_t projective_invalid[] = {
        0x00480004, CMU,
        0x00d00005, 0,
    };
    const uint32_t mask_a8[] = {
        0x00100020, 1, 0x00020002, 12, BIT(8), input, 0, 0, 0,
        0x00500008, lut, 8,
        0x00d00005, 0,
    };
    const uint32_t mask_invalid[] = {
        0x00500004, CMU,
        0x00d00005, 0,
    };
    const uint32_t nv12[] = {
        0x00100020, (0x21 << 8) | BIT(6) | 1, 0x00020002,
        0x0008000c, 0, input, lut, 0, 0,
        0x00d00005, 0, 0,
    };
    const uint32_t nv21[] = {
        0x00100005, (0x22 << 8) | BIT(6) | 1,
    };
    const uint32_t invalid_chroma[] = {
        0x00240005, CMU,
    };
    uint32_t planar[] = {
        0x00100020, 0, 0x00020002, 0x0008000c, 0, input, lut, lut + 0x100, 0,
        0x00d00005, 0, 0,
    };
    const struct {
        unsigned format;
        uint32_t top_right, bottom_left, bottom_right;
    } planar_cases[] = {
        { 0x20, 0xff7c1e00, 0xffab4d0b, 0xffffeaa8 },
        { 0x23, 0xff7c1e00, 0xff616161, 0xfffefefe },
        { 0x2b, 0xff333333, 0xff616161, 0xfffefefe },
    };
    const uint32_t gradient[] = {
        0x08000040, 0xff000000, 0xff000001, 0xff000002, 0xff000003,
        0xff000004, 0xff000005, 0xff000006, 0xff000007,
        0xff000008, 0xff000009, 0xff00000a, 0xff00000b,
        0xff00000c, 0xff00000d, 0xff00000e, 0xff00000f,
        0x0034000c, 0x3fffc000, 0x8000, 0x10000,
        0x001c0005, BIT(14) | 7, 0,
    };
    const uint32_t reflect[] = { 0x001c0005, BIT(14) | 11 };
    const uint32_t repeat[] = { 0x001c0005, BIT(14) | 15 };

    qtest_memset(qts, output, 0x5a, 32);
    qtest_writel(qts, CMU + 0xf10, BIT(16) | BIT(18) | (49 << 8));
    qtest_writel(qts, CMU + 0x8c4, gate);
    g_assert_cmphex(qtest_readl(qts, ARTVG + 0xffc), ==, 0x100);
    qtest_writel(qts, PLIC + ARTVG_IRQ * 4, 1);
    qtest_writel(qts, PLIC + 0x2000 + (ARTVG_IRQ / 32) * 4,
                 BIT(ARTVG_IRQ % 32));
    qtest_writel(qts, ARTVG, 3);
    qtest_writel(qts, ARTVG + 0x130, DDR);
    qtest_writel(qts, ARTVG + 0x134, 256);

    artvg_submit(qts, fill, ARRAY_SIZE(fill), 240);
    artvg_complete(qts, 1);
    g_assert_cmphex(qtest_readl(qts, output), ==, 0x5a5a5a5a);
    g_assert_cmphex(qtest_readl(qts, output + 4), ==, 0xff0000ff);
    g_assert_cmphex(qtest_readl(qts, output + 24), ==, 0xff0000ff);
    g_assert_cmphex(qtest_readl(qts, output + 28), ==, 0x5a5a5a5a);

    qtest_writel(qts, input, 0xff00ff00);
    qtest_writel(qts, input + 4, 0xff0000ff);
    qtest_writel(qts, input + 8, 0xff12ab34);
    qtest_writel(qts, input + 12, 0xff0000ff);
    artvg_submit(qts, copy, ARRAY_SIZE(copy), 0);
    artvg_complete(qts, 1);
    g_assert_cmphex(qtest_readl(qts, output + 4), ==, 0xff00ff00);
    g_assert_cmphex(qtest_readl(qts, output + 20), ==, 0xff12ab34);

    qtest_writel(qts, input + 4, 0x80ff0000);
    artvg_submit(qts, blend, ARRAY_SIZE(blend), 0);
    artvg_complete(qts, 1);
    g_assert_cmphex(qtest_readl(qts, output + 8), ==, 0xff80007f);

    artvg_submit(qts, invalid, ARRAY_SIZE(invalid), 0);
    artvg_complete(qts, 2);
    g_assert_cmphex(qtest_readl(qts, output + 8), ==, 0xff80007f);

    qtest_writel(qts, output + 4, 0xff0000ff);
    qtest_writel(qts, output + 8, 0xff0000ff);
    qtest_writel(qts, input, 0x8000ff00);
    artvg_submit(qts, keyed_blend, ARRAY_SIZE(keyed_blend), 0);
    artvg_complete(qts, 1);
    g_assert_cmphex(qtest_readl(qts, output + 4), ==, 0xff00807f);
    g_assert_cmphex(qtest_readl(qts, output + 8), ==, 0xff0000ff);

    qtest_memset(qts, output, 0x5a, 48);
    for (unsigned index = 0; index < ARRAY_SIZE(rotated); index++) {
        qtest_writel(qts, input + index * 4, 0xff000001 + index);
    }
    artvg_submit(qts, rotate, ARRAY_SIZE(rotate), 0);
    artvg_complete(qts, 1);
    for (unsigned row = 0; row < 3; row++) {
        unsigned addr = output + row * 16;

        g_assert_cmphex(qtest_readl(qts, addr), ==, 0x5a5a5a5a);
        g_assert_cmphex(qtest_readl(qts, addr + 4), ==, rotated[row * 2]);
        g_assert_cmphex(qtest_readl(qts, addr + 8), ==, rotated[row * 2 + 1]);
        g_assert_cmphex(qtest_readl(qts, addr + 12), ==, 0x5a5a5a5a);
    }
    artvg_submit(qts, affine, ARRAY_SIZE(affine), 0);
    artvg_complete(qts, 1);
    g_assert_cmphex(qtest_readl(qts, output + 4), ==, 0xff000003);
    g_assert_cmphex(qtest_readl(qts, output + 8), ==, 0xff000001);
    g_assert_cmphex(qtest_readl(qts, output + 20), ==, 0xff000006);
    g_assert_cmphex(qtest_readl(qts, output + 24), ==, 0xff000004);
    artvg_submit(qts, affine_outside, ARRAY_SIZE(affine_outside), 0);
    artvg_complete(qts, affine_clip ? 1 : 2);
    g_assert_cmphex(qtest_readl(qts, output + 4), ==, 0xff000003);
    if (affine_clip) {
        qtest_writel(qts, output + 8, 0x5a5a5a5a);
        qtest_writel(qts, output + 24, 0x5a5a5a5a);
        artvg_submit(qts, affine_partial, ARRAY_SIZE(affine_partial), 0);
        artvg_complete(qts, 1);
        g_assert_cmphex(qtest_readl(qts, output + 4), ==, 0xff000003);
        g_assert_cmphex(qtest_readl(qts, output + 8), ==, 0xff000001);
        g_assert_cmphex(qtest_readl(qts, output + 20), ==, 0xff000006);
        g_assert_cmphex(qtest_readl(qts, output + 24), ==, 0xff000004);
    }
    artvg_submit(qts, affine_pad, ARRAY_SIZE(affine_pad), 0);
    artvg_complete(qts, 1);
    g_assert_cmphex(qtest_readl(qts, output + 4), ==, 0xff123456);
    g_assert_cmphex(qtest_readl(qts, output + 8), ==, 0xff000005);
    g_assert_cmphex(qtest_readl(qts, output + 20), ==, 0xff123456);
    g_assert_cmphex(qtest_readl(qts, output + 24), ==, 0xff123456);
    artvg_submit(qts, affine_replicate, ARRAY_SIZE(affine_replicate), 0);
    artvg_complete(qts, 1);
    g_assert_cmphex(qtest_readl(qts, output + 4), ==, 0xff000004);
    g_assert_cmphex(qtest_readl(qts, output + 8), ==, 0xff000005);
    g_assert_cmphex(qtest_readl(qts, output + 20), ==, 0xff000004);
    g_assert_cmphex(qtest_readl(qts, output + 24), ==, 0xff000005);
    g_assert_cmphex(qtest_readl(qts, output + 28), ==, 0x5a5a5a5a);
    for (unsigned row = 0; row < 3; row++) {
        for (unsigned col = 0; col < 3; col++) {
            uint16_t x = 512 * col - 64;
            uint16_t y = 512 * row;

            qtest_writel(qts, lut + (row * 3 + col) * 4,
                         ((uint32_t)y << 16) | x);
        }
    }
    artvg_submit(qts, projective, ARRAY_SIZE(projective), 0);
    artvg_complete(qts, 1);
    g_assert_cmphex(qtest_readl(qts, output + 4), ==, 0xff123456);
    g_assert_cmphex(qtest_readl(qts, output + 8), ==, 0xff000001);
    g_assert_cmphex(qtest_readl(qts, output + 20), ==, 0xff123456);
    g_assert_cmphex(qtest_readl(qts, output + 24), ==, 0xff000004);
    artvg_submit(qts, projective_invalid, ARRAY_SIZE(projective_invalid), 0);
    artvg_complete(qts, 2);
    g_assert_cmphex(qtest_readl(qts, output + 24), ==, 0xff000004);

    qtest_writel(qts, input, 0x80123456);
    qtest_writel(qts, lut, 0x0000ff80);
    qtest_writel(qts, lut + 8, 0x00008000);
    artvg_submit(qts, mask_a8, ARRAY_SIZE(mask_a8), 0);
    artvg_complete(qts, 1);
    g_assert_cmphex(qtest_readl(qts, output + 4), ==, 0x40123456);
    g_assert_cmphex(qtest_readl(qts, output + 8), ==, 0xff000002);
    g_assert_cmphex(qtest_readl(qts, output + 20), ==, 0x00000004);
    g_assert_cmphex(qtest_readl(qts, output + 24), ==, 0x80000005);

    artvg_submit(qts, mask_invalid, ARRAY_SIZE(mask_invalid), 0);
    artvg_complete(qts, 2);
    g_assert_cmphex(qtest_readl(qts, output + 24), ==, 0x80000005);

    qtest_writel(qts, input, 0x00003c10);
    qtest_writel(qts, input + 12, 0x0000eb64);
    qtest_writel(qts, lut, 0x0000ae55);
    artvg_submit(qts, nv12, ARRAY_SIZE(nv12), 0);
    artvg_complete(qts, 1);
    g_assert_cmphex(qtest_readl(qts, output + 4), ==, 0xff490000);
    g_assert_cmphex(qtest_readl(qts, output + 8), ==, 0xff7c1e00);
    g_assert_cmphex(qtest_readl(qts, output + 20), ==, 0xffab4d0b);
    g_assert_cmphex(qtest_readl(qts, output + 24), ==, 0xffffeaa8);

    qtest_writel(qts, lut, 0x000055ae);
    artvg_submit(qts, nv21, ARRAY_SIZE(nv21), 0);
    artvg_complete(qts, 1);
    g_assert_cmphex(qtest_readl(qts, output + 24), ==, 0xffffeaa8);
    artvg_submit(qts, invalid_chroma, ARRAY_SIZE(invalid_chroma), 0);
    artvg_complete(qts, 2);
    g_assert_cmphex(qtest_readl(qts, output + 24), ==, 0xffffeaa8);

    qtest_writew(qts, lut, 0x8055);
    qtest_writew(qts, lut + 8, 0x8080);
    qtest_writew(qts, lut + 0x100, 0x80ae);
    qtest_writew(qts, lut + 0x108, 0x8080);
    for (unsigned idx = 0; idx < ARRAY_SIZE(planar_cases); idx++) {
        planar[1] = (planar_cases[idx].format << 8) | BIT(6) | 1;
        artvg_submit(qts, planar, ARRAY_SIZE(planar), 0);
        artvg_complete(qts, 1);
        g_assert_cmphex(qtest_readl(qts, output + 4), ==, 0xff490000);
        g_assert_cmphex(qtest_readl(qts, output + 8), ==,
                        planar_cases[idx].top_right);
        g_assert_cmphex(qtest_readl(qts, output + 20), ==,
                        planar_cases[idx].bottom_left);
        g_assert_cmphex(qtest_readl(qts, output + 24), ==,
                        planar_cases[idx].bottom_right);
    }
    planar[7] = CMU;
    qtest_writel(qts, output + 4, 0x12345678);
    artvg_submit(qts, planar, ARRAY_SIZE(planar), 0);
    artvg_complete(qts, 2);
    g_assert_cmphex(qtest_readl(qts, output + 4), ==, 0x12345678);

    artvg_submit(qts, gradient, ARRAY_SIZE(gradient), 0);
    artvg_complete(qts, 1);
    g_assert_cmphex(qtest_readl(qts, output + 4), ==, 0xff000000);
    g_assert_cmphex(qtest_readl(qts, output + 8), ==, 0xff000004);
    g_assert_cmphex(qtest_readl(qts, output + 20), ==, 0xff00000c);
    g_assert_cmphex(qtest_readl(qts, output + 24), ==, 0xff00000f);

    artvg_submit(qts, reflect, ARRAY_SIZE(reflect), 0);
    artvg_complete(qts, 1);
    g_assert_cmphex(qtest_readl(qts, output + 4), ==, 0xff000004);
    g_assert_cmphex(qtest_readl(qts, output + 24), ==, 0xff00000c);
    artvg_submit(qts, repeat, ARRAY_SIZE(repeat), 0);
    artvg_complete(qts, 1);
    g_assert_cmphex(qtest_readl(qts, output + 4), ==, 0xff00000c);
    g_assert_cmphex(qtest_readl(qts, output + 24), ==, 0xff000004);
    qtest_writel(qts, CMU + 0x8c4, gate & ~BIT(22));
    g_assert_cmphex(qtest_readl(qts, ARTVG + 0xffc), ==, 0);
    qtest_writel(qts, CMU + 0x8c4, gate & ~BIT(24));
    qtest_writel(qts, CMU + 0x8c4, gate);
    g_assert_cmphex(qtest_readl(qts, ARTVG + 0x130), ==, 0);
    qtest_quit(qts);
}

#ifdef CONFIG_PIXMAN
static void de_check_image(QTestState *qts, const uint8_t *expected)
{
    static const char header[] = "P6\n2 1\n255\n";
    g_autofree char *filename = NULL;
    g_autofree char *image = NULL;
    size_t len;
    int fd = g_file_open_tmp("d33x-scanout-XXXXXX", &filename, NULL);

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    qtest_qmp_assert_success(qts, "{'execute':'screendump',"
                            "'arguments': {'filename': %s}}", filename);
    g_assert_true(g_file_get_contents(filename, &image, &len, NULL));
    g_assert_cmpint(unlink(filename), ==, 0);
    g_assert_cmpuint(len, >=, sizeof(header) - 1 + 6);
    g_assert_cmpmem(image, sizeof(header) - 1, header, sizeof(header) - 1);
    g_assert_cmpmem(image + sizeof(header) - 1, 6, expected, 6);
}
#endif

static void test_demo_ddr(gconstpointer data)
{
    unsigned mib = GPOINTER_TO_UINT(data);
    uint64_t end = DDR + ((uint64_t)mib << 20);
    g_autofree char *filename = NULL;
    int fd = g_file_open_tmp("d33x-demo-rom-XXXXXX", &filename, NULL);
    QTestState *qts;

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    g_assert_true(g_file_set_contents(filename, "\x6f\0\0\0", 4, NULL));
    qts = qtest_initf(DEMO_MACHINE " -m %uM -bios %s", mib, filename);
    g_assert_cmpint(unlink(filename), ==, 0);

    g_assert_cmphex(qtest_readl(qts, 0x30000000), ==, 0x6f);
    g_assert_cmphex(qtest_readl(qts, 0x3000bff8), ==, 0x42333344);
    g_assert_cmpuint(qtest_readl(qts, 0x3000bffc), ==, mib);
    qtest_writel(qts, DDR, 0xabcdef01);
    qtest_writel(qts, end - 4, 0x12345678);
    qtest_writel(qts, end, 0x87654321);
    g_assert_cmphex(qtest_readl(qts, DDR), ==, 0xabcdef01);
    g_assert_cmphex(qtest_readl(qts, end - 4), ==, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, end), ==, 0);
    qtest_quit(qts);
}

static void test_demo_rgb_scanout(void)
{
    QTestState *qts = qtest_init(DEMO_MACHINE " -bios none");
    const uint32_t lcd_gate = BIT(16) | BIT(17) | BIT(20) | BIT(24);
    const uint32_t frame = DDR + 0x1000;

    qtest_writel(qts, CMU + 0xf10, BIT(16) | BIT(18) | (49 << 8));
    qtest_writel(qts, CMU + 0xfa0, BIT(16) | BIT(18) | (3 << 8));
    qtest_writel(qts, CMU + 0x220, BIT(17) | 1);
    qtest_writel(qts, CMU + 0x224, 1);
    qtest_writel(qts, CMU + 0x8c0, lcd_gate | BIT(22));
    qtest_writel(qts, RGB0, 1);
    g_assert_cmphex(qtest_readl(qts, RGB0), ==, 0);
    qtest_writel(qts, CMU + 0x880, lcd_gate);
    g_assert_cmphex(qtest_readl(qts, RGB0), ==, 0);
    qtest_writel(qts, RGB0, 1);
    qtest_writel(qts, RT_GPIO + 0x88, BIT(17) | 1);
    qtest_writel(qts, RT_GPIO + 0x14, BIT(2));

    qtest_writel(qts, frame, 0xff102030);
    qtest_writel(qts, frame + 4, 0xff405060);
    qtest_writel(qts, DE, 1);
    qtest_writel(qts, DE + 0x10, 1);
    qtest_writel(qts, DE + 0x1000, 1);
    qtest_writel(qts, DE + 0x1014, 0x32100001);
    qtest_writel(qts, DE + 0x1020, 1);
    qtest_writel(qts, DE + 0x1028, 8);
    qtest_writel(qts, DE + 0x1060, frame);
    qtest_writel(qts, DE + 0x10110, 1);
    qtest_writel(qts, DE + 0x1010c, 0x1fff);
    qtest_writel(qts, DE + 0x10130, BIT(0));
    qtest_writel(qts, DE + 0x28, BIT(31));
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, DE + 0x28), ==, BIT(31));
    g_assert_cmphex(qtest_readl(qts, DE + 0x10130), ==, BIT(0));
    qtest_writel(qts, DE + 0x10100, 1);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, DE + 0x10108), ==, BIT(4) | 1);
    g_assert_cmphex(qtest_readl(qts, DE + 0x28), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DE + 0x10130), ==, 0);
#ifdef CONFIG_PIXMAN
    static const uint8_t pixels[] = { 0x10, 0x20, 0x30, 0x40, 0x50, 0x60 };
    static const uint8_t dark[] = { 0, 0, 0, 0, 0, 0 };
    de_check_image(qts, pixels);
#endif
    qtest_writel(qts, DE + 0x10108, BIT(4) | 1);
    qtest_writel(qts, DE + 0x28, BIT(31));
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, DE + 0x10108), ==, BIT(5) | 1);
    qtest_writel(qts, DE + 0x10108, BIT(5) | 1);
    qtest_writel(qts, DE + 0x10130, BIT(0));
    qtest_writel(qts, DE + 0x28, BIT(31));
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, DE + 0x10108), ==, BIT(4) | 1);
    g_assert_cmphex(qtest_readl(qts, DE + 0x10130), ==, 0);
    qtest_writel(qts, CMU + 0x880, lcd_gate & ~BIT(17));
#ifdef CONFIG_PIXMAN
    de_check_image(qts, dark);
#endif
    qtest_writel(qts, CMU + 0x880, lcd_gate & ~BIT(24));
    qtest_writel(qts, CMU + 0x880, lcd_gate);
    g_assert_cmphex(qtest_readl(qts, RGB0), ==, 0);
    qtest_quit(qts);
}

static void test_de_line_interrupt(void)
{
    QTestState *qts = qtest_init(DEMO_MACHINE " -bios none");
    const uint32_t gate = BIT(16) | BIT(17) | BIT(20) | BIT(22) | BIT(24);

    qtest_writel(qts, CMU + 0xf10, BIT(16) | BIT(18) | (49 << 8));
    qtest_writel(qts, CMU + 0xfa0, BIT(16) | BIT(18) | (3 << 8));
    qtest_writel(qts, CMU + 0x220, BIT(17) | 1);
    qtest_writel(qts, CMU + 0x224, 1);
    qtest_writel(qts, CMU + 0x8c0, gate);
    qtest_writel(qts, PLIC + DE_PORT0_IRQ * 4, 1);
    qtest_writel(qts, PLIC + 0x2010, BIT(DE_PORT0_IRQ % 32));
    qtest_writel(qts, DE, 1);
    qtest_writel(qts, DE + 0x10110, 3 << 16);
    qtest_writel(qts, DE + 0x1010c, 2);
    qtest_writel(qts, DE + 0x10100, 1);
    qtest_clock_step(qts, 499999);
    g_assert_cmphex(qtest_readl(qts, DE + 0x10108), ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(qtest_readl(qts, DE + 0x10108), ==, BIT(1));
    g_assert_cmpuint(qtest_readl(qts, PLIC + 0x200004), ==, 0);

    qtest_writel(qts, DE + 0x10104, BIT(1));
    g_assert_cmpuint(qtest_readl(qts, PLIC + 0x200004), ==, DE_PORT0_IRQ);
    qtest_writel(qts, DE + 0x10108, BIT(1));
    qtest_writel(qts, PLIC + 0x200004, DE_PORT0_IRQ);
    qtest_clock_step(qts, 500000);
    g_assert_cmphex(qtest_readl(qts, DE + 0x10108), ==, BIT(0));
    g_assert_cmpuint(qtest_readl(qts, PLIC + 0x200004), ==, 0);

    qtest_writel(qts, DE + 0x10108, BIT(0));
    qtest_writel(qts, DE + 0x1010c, 0);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, DE + 0x10108), ==, BIT(1) | BIT(0));
    g_assert_cmpuint(qtest_readl(qts, PLIC + 0x200004), ==, DE_PORT0_IRQ);
    qtest_writel(qts, CMU + 0x8c0, gate & ~BIT(24));
    qtest_writel(qts, CMU + 0x8c0, gate);
    qtest_writel(qts, PLIC + 0x200004, DE_PORT0_IRQ);
    qtest_clock_step(qts, 2000000);
    g_assert_cmphex(qtest_readl(qts, DE + 0x10108), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, PLIC + 0x200004), ==, 0);
    qtest_quit(qts);
}

static void test_de_page_flip(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint32_t gate = BIT(16) | BIT(17) | BIT(20) | BIT(22) | BIT(24);
    const uint32_t first = DDR + 0x1000;
    const uint32_t second = DDR + 0x2000;
    const uint32_t payload = DDR + 0x3000;

    qtest_writel(qts, CMU + 0xf10, BIT(16) | BIT(18) | (49 << 8));
    qtest_writel(qts, CMU + 0xfa0, BIT(16) | BIT(18) | (3 << 8));
    qtest_writel(qts, CMU + 0x220, BIT(17) | 1);
    qtest_writel(qts, CMU + 0x224, 1);
    qtest_writel(qts, CMU + 0x8c0, gate);
    qtest_writel(qts, CMU + 0x8c4, gate);
    qtest_writel(qts, CMU + 0x888, gate & ~BIT(22));
    qtest_writel(qts, CMU + 0x8b8, BIT(16) | BIT(20) | BIT(24));
    qtest_writel(qts, DSI0 + 0x80, 0x73);
    qtest_writel(qts, DPHY0 + 0x130, 0x8000001c);
    g_assert_cmphex(qtest_readl(qts, DPHY0 + 0x110), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DSI0 + 0x84), ==, 0);
    qtest_writel(qts, DPHY0 + 0x11c, 0x1f1f);
    qtest_writel(qts, DPHY0 + 0x130, 0x8fffffff);
    g_assert_cmphex(qtest_readl(qts, DPHY0 + 0x110), ==, BIT(16));
    g_assert_cmphex(qtest_readl(qts, DSI0 + 0x84) & 0x15, ==, 0x15);
    qtest_writel(qts, DSI0, 3);
    qtest_writel(qts, DSI0 + 0x20, 0x0105);
    qtest_writel(qts, DSI0 + 0x20, 0x1105);
    qtest_writel(qts, DSI0 + 0x20, 0x2905);
    qtest_writel(qts, DSI0 + 0x80, 0x77);
    qtest_writel(qts, DSI0, 1);
    qtest_writel(qts, GPIO_C + 0x9c, BIT(17) | 1);
    qtest_writel(qts, GPIO_C + 0x14, BIT(7));

    const uint32_t fill[] = {
        0x00300004, 0xffff0000,
        0x001c0004, BIT(14),
        0x01000020, 0, 0x00010002, 8, 0, first, 0, 0, 0,
        0x00d00005, 0, 0,
    };
    qtest_writel(qts, ARTVG + 0x130, DDR);
    qtest_writel(qts, ARTVG + 0x134, 256);
    artvg_submit(qts, fill, ARRAY_SIZE(fill), 0);
    g_assert_cmphex(qtest_readl(qts, ARTVG + 4), ==, 1);
    qtest_writel(qts, second, 0xff00ff00);
    qtest_writel(qts, second + 4, 0xff0000ff);

    qtest_writel(qts, PLIC + DE_PORT0_IRQ * 4, 1);
    qtest_writel(qts, PLIC + 0x2010, BIT(DE_PORT0_IRQ % 32));
    qtest_writel(qts, DE, 1);
    g_assert_cmphex(qtest_readl(qts, DE + 8), ==, BIT(31));
    qtest_writel(qts, DE + 8, BIT(31));
    qtest_writel(qts, DE + 0x10, 1);
    qtest_writel(qts, DE + 0x1000, 1);
    qtest_writel(qts, DE + 0x1014, 0x32100001);
    qtest_writel(qts, DE + 0x1020, 1);
    qtest_writel(qts, DE + 0x1028, 8);
    qtest_writel(qts, DE + 0x1060, first);
    qtest_writel(qts, DE + 0x10110, 1);
    qtest_writel(qts, DE + 0x1010c, 0x1fff);
    qtest_writel(qts, DE + 0x10100, 1);
    qtest_writel(qts, DE + 0x10104, BIT(5) | BIT(4));
    qtest_clock_step(qts, 1000000);

#ifdef CONFIG_PIXMAN
    static const uint8_t red[] = { 255, 0, 0, 255, 0, 0 };
    static const uint8_t green_blue[] = { 0, 255, 0, 0, 0, 255 };
    de_check_image(qts, red);
#endif

    qtest_writel(qts, payload, second);
    qtest_writel(qts, DDR, payload);
    qtest_writel(qts, DDR + 4, 4);
    qtest_writel(qts, DDR + 8, DE + 0x1060);
    qtest_writel(qts, DDR + 12, 1);
    qtest_writel(qts, DE + 0x20, DDR);
    qtest_writel(qts, DE + 0x28, BIT(31) | 16);
    g_assert_cmphex(qtest_readl(qts, DE + 0x1060), ==, first);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, DE + 0x1060), ==, second);
    g_assert_cmphex(qtest_readl(qts, DE + 0x10108), ==, BIT(4) | 1);
    g_assert_cmpuint(qtest_readl(qts, PLIC + 0x200004), ==, DE_PORT0_IRQ);
    qtest_writel(qts, DE + 0x10108, BIT(4) | 1);
    qtest_writel(qts, PLIC + 0x200004, DE_PORT0_IRQ);
    g_assert_cmpuint(qtest_readl(qts, PLIC + 0x200004), ==, 0);
#ifdef CONFIG_PIXMAN
    de_check_image(qts, green_blue);
#endif

    qtest_writel(qts, DDR + 8, CMU + 0x8c0);
    qtest_writel(qts, DE + 0x28, BIT(31) | 16);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, DE + 0x10108), ==, BIT(5) | 1);
    g_assert_cmphex(qtest_readl(qts, CMU + 0x8c0), ==, gate);
    g_assert_cmphex(qtest_readl(qts, DE + 0x1060), ==, second);

    qtest_writel(qts, DE + 0x10108, BIT(5) | 1);
    qtest_writel(qts, CMU + 0x220, BIT(17) | BIT(12));
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, DE + 0x10108), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DSI0 + 0x84), ==, 0);
    qtest_writel(qts, CMU + 0xe00, 0x00038000);
    qtest_writel(qts, CMU + 0xe04, 0xf00000e0);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, DE + 0x10108), ==, 1);
#ifdef CONFIG_PIXMAN
    de_check_image(qts, green_blue);
#endif
    qtest_writel(qts, CMU + 0xe04, 0x40000000);
    qtest_writel(qts, DE + 0x10108, 1);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, DE + 0x10108), ==, 0);
    qtest_writel(qts, CMU + 0x220, BIT(17) | 1);

    qtest_writew(qts, first, 0x9151);
    qtest_writew(qts, second, 0xf05a);
    qtest_writel(qts, DE + 0x1000, BIT(16) | (0x21 << 8) | 1);
    qtest_writel(qts, DE + 0x1028, 0x00020002);
    qtest_writel(qts, DE + 0x1060, first);
    qtest_writel(qts, DE + 0x1064, second);
    qtest_writel(qts, DE + 0x10a0, 1192);
    qtest_writel(qts, DE + 0x10a4, (1192 << 16) | 1634);
    qtest_writel(qts, DE + 0x10a8, (0x3cc0 << 16) | 0x3e6f);
    qtest_writel(qts, DE + 0x10ac, (2065 << 16) | 1192);
    qtest_writel(qts, DE + 0x10b0, 16 << 16);
    qtest_writel(qts, DE + 0x10b4, (128 << 16) | 128);
    qtest_writel(qts, DE + 0x1100, 1);
    qtest_writel(qts, DE + 0x1104, 1);
    qtest_writel(qts, DE + 0x110c, 0x10000);
    qtest_writel(qts, DE + 0x1114, 0x10000);
    qtest_writel(qts, DE + 0x111c, 0x8000);
    qtest_writel(qts, DE + 0x1124, 0x8000);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, DE + 0x10108), ==, 1);
#ifdef CONFIG_PIXMAN
    static const uint8_t yuv[] = { 254, 0, 0, 255, 74, 73 };
    de_check_image(qts, yuv);
#endif
    qtest_writew(qts, second, 0x5af0);
    qtest_writel(qts, DE + 0x1000, BIT(16) | (0x22 << 8) | 1);
    qtest_clock_step(qts, 1000000);
#ifdef CONFIG_PIXMAN
    de_check_image(qts, yuv);
#endif
    qtest_writeb(qts, second, 90);
    qtest_writeb(qts, payload, 240);
    qtest_writel(qts, DE + 0x1068, payload);
    qtest_writel(qts, DE + 0x1000, BIT(16) | (0x20 << 8) | 1);
    qtest_clock_step(qts, 1000000);
#ifdef CONFIG_PIXMAN
    de_check_image(qts, yuv);
#endif
    qtest_writel(qts, DE + 0x1068, CMU);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, DE + 0x10108), ==, BIT(2) | 1);

    qtest_writew(qts, second, 0x8080);
    qtest_writew(qts, second + 2, 0xf05a);
    qtest_writel(qts, DE + 0x1020, BIT(16) | 1);
    qtest_writel(qts, DE + 0x1120, 0x10000);
    qtest_writel(qts, DE + 0x1000, BIT(16) | (0x24 << 8) | 1);
    qtest_writel(qts, DE + 0x10108, BIT(2) | 1);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, DE + 0x10108), ==, 1);
#ifdef CONFIG_PIXMAN
    de_check_image(qts, yuv);
#endif

    qtest_writel(qts, first, 0x80808080);
    qtest_writel(qts, first + 4, 0x91f0515a);
    qtest_writel(qts, DE + 0x1028, 4);
    qtest_writel(qts, DE + 0x1064, CMU);
    qtest_writel(qts, DE + 0x1110, 0x10000);
    qtest_writel(qts, DE + 0x1000, BIT(16) | (0x28 << 8) | 1);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, DE + 0x10108), ==, 1);
#ifdef CONFIG_PIXMAN
    de_check_image(qts, yuv);
#endif

    qtest_writel(qts, GPIO_C + 0x10, BIT(7));
#ifdef CONFIG_PIXMAN
    static const uint8_t dark[] = { 0, 0, 0, 0, 0, 0 };
    de_check_image(qts, dark);
#endif
    qtest_writel(qts, CMU + 0x8b8, BIT(16) | BIT(20));
    g_assert_cmphex(qtest_readl(qts, DSI0 + 0x84), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/artinchip-d33x/cmu", test_cmu);
    qtest_add_func("/artinchip-d33x/ddr-apb", test_ddr_apb);
    qtest_add_func("/artinchip-d33x/ddr-dfi", test_ddr_dfi);
    qtest_add_func("/artinchip-d33x/ddr-zq-pending", test_ddr_zq_pending);
    qtest_add_func("/artinchip-d33x/ddr-training-registers",
                   test_ddr_training_registers);
    qtest_add_func("/artinchip-d33x/ddr-demo132-training-replay",
                   test_ddr_demo132_training_replay);
    qtest_add_func("/artinchip-d33x/adcim", test_adcim);
    qtest_add_func("/artinchip-d33x/nand-idma", test_nand_idma);
    qtest_add_func("/artinchip-d33x/board-registers", test_board_registers);
    qtest_add_func("/artinchip-d33x/axicfg", test_axicfg);
    qtest_add_func("/artinchip-d33x/sdmc", test_sdmc);
    qtest_add_func("/artinchip-d33x/watchdog", test_watchdog);
    qtest_add_func("/artinchip-d33x/rt-pwm", test_rt_pwm);
    qtest_add_func("/artinchip-d33x/additional-pwm", test_additional_pwm);
    qtest_add_func("/artinchip-d33x/gpt", test_gpt);
    qtest_add_func("/artinchip-d33x/app-pwm", test_app_pwm);
    qtest_add_func("/artinchip-d33x/rt-uart", test_rt_uart);
    qtest_add_data_func("/artinchip-d33x/ap-uart-clock", GINT_TO_POINTER(0),
                        test_uart_clock);
    qtest_add_data_func("/artinchip-d33x/rt-uart-clock", GINT_TO_POINTER(1),
                        test_uart_clock);
    qtest_add_func("/artinchip-d33x/epwm", test_epwm);
    qtest_add_func("/artinchip-d33x/epwm-interrupt", test_epwm_interrupt);
    qtest_add_func("/artinchip-d33x/epwm-count-modes", test_epwm_count_modes);
    qtest_add_func("/artinchip-d33x/pwm-capture", test_pwm_capture);
    qtest_add_func("/artinchip-d33x/pwm-capture-pins", test_pwm_capture_pins);
    qtest_add_data_func("/artinchip-d33x/dma0", GUINT_TO_POINTER(0), test_dma);
    qtest_add_func("/artinchip-d33x/dma-concurrent-errors",
                   test_dma_concurrent_errors);
    qtest_add_data_func("/artinchip-d33x/dma1", GUINT_TO_POINTER(1), test_dma);
    qtest_add_data_func("/artinchip-d33x/rt-dma", GUINT_TO_POINTER(2),
                        test_dma);
    qtest_add_func("/artinchip-d33x/usb-host", test_usb_host);
    qtest_add_func("/artinchip-d33x/usb-device", test_usb_device);
    qtest_add_func("/artinchip-d33x/i2c", test_i2c);
    qtest_add_func("/artinchip-d33x/i2c-dma", test_i2c_dma);
    qtest_add_func("/artinchip-d33x/qspi-nor-idma", test_qspi_nor_idma);
    qtest_add_data_func("/artinchip-d33x/qspi-dma", GUINT_TO_POINTER(0),
                        test_qspi_dma);
    qtest_add_data_func("/artinchip-d33x/rt-spi-dma", GUINT_TO_POINTER(1),
                        test_qspi_dma);
    for (unsigned index = 0; index < 3; index++) {
        g_autofree char *name =
            g_strdup_printf("/artinchip-d33x/i2s%u-dma", index);

        qtest_add_data_func(name, GUINT_TO_POINTER(index), test_i2s_dma);
    }
    qtest_add_func("/artinchip-d33x/sid-v21", test_sid_v21);
    qtest_add_func("/artinchip-d33x/ce-aes", test_ce_aes);
    for (unsigned index = 0; index < 10; index++) {
        g_autofree char *name = g_strdup_printf("/artinchip-d33x/%suart%u-dma",
                                               index < 8 ? "" : "rt-",
                                               index < 8 ? index : index - 8);

        qtest_add_data_func(name, GUINT_TO_POINTER(index), test_uart_dma);
    }
    qtest_add_func("/artinchip-d33x/gpai", test_gpai);
    qtest_add_func("/artinchip-d33x/gpai-dma", test_gpai_dma);
    qtest_add_func("/artinchip-d33x/gpai-alarms", test_gpai_alarms);
    qtest_add_func("/artinchip-d33x/tsen", test_tsen);
    qtest_add_func("/artinchip-d33x/tsen-alarms", test_tsen_alarms);
    qtest_add_func("/artinchip-d33x/codec", test_codec);
    qtest_add_func("/artinchip-d33x/codec-dma-playback",
                   test_codec_dma_playback);
    qtest_add_data_func("/artinchip-d33x/codec-dma-dmic", GINT_TO_POINTER(0),
                        test_codec_dma_capture);
    qtest_add_data_func("/artinchip-d33x/codec-dma-adc", GINT_TO_POINTER(1),
                        test_codec_dma_capture);
    qtest_add_data_func("/artinchip-d33x/codec-dma-read-error",
                        GUINT_TO_POINTER(1), test_codec_dma_ahb_error);
    qtest_add_data_func("/artinchip-d33x/codec-dma-write-error",
                        GUINT_TO_POINTER(0), test_codec_dma_ahb_error);
    qtest_add_func("/artinchip-d33x/gtc", test_gtc);
    qtest_add_func("/artinchip-d33x/mbox", test_mbox);
    qtest_add_data_func("/artinchip-d33x/mbox-completion-default",
                        GINT_TO_POINTER(false), test_mbox_completion_queue);
    qtest_add_data_func("/artinchip-d33x/mbox-completion-replay",
                        GINT_TO_POINTER(true), test_mbox_completion_queue);
    qtest_add_func("/artinchip-d33x/mcan-message-ram", test_mcan_message_ram);
    qtest_add_func("/artinchip-d33x/mcan-frames", test_mcan_frames);
#ifndef _WIN32
    qtest_add_func("/artinchip-d33x/peripheral-migration",
                   test_peripheral_migration);
    qtest_add_func("/artinchip-d33x/gmac-packets", test_gmac_packets);
#endif
    qtest_add_func("/artinchip-d33x/ve-png", test_ve_png);
#ifdef CONFIG_ARTINCHIP_VE_AVC
    qtest_add_func("/artinchip-d33x/ve-avc", test_ve_avc);
#endif
    qtest_add_data_func("/artinchip-d33x/artvg", GINT_TO_POINTER(false),
                        test_artvg);
    qtest_add_data_func("/artinchip-d33x/artvg-affine-clip",
                        GINT_TO_POINTER(true), test_artvg);
    qtest_add_func("/artinchip-d33x/de-page-flip", test_de_page_flip);
    qtest_add_func("/artinchip-d33x/de-line-interrupt", test_de_line_interrupt);
    qtest_add_func("/artinchip-d33x/demo/rgb-scanout", test_demo_rgb_scanout);
    qtest_add_data_func("/artinchip-d33x/demo/ddr-256m", GUINT_TO_POINTER(256),
                        test_demo_ddr);
    qtest_add_data_func("/artinchip-d33x/demo/ddr-512m", GUINT_TO_POINTER(512),
                        test_demo_ddr);
    qtest_add_data_func("/artinchip-d33x/demo/ddr-2048m", GUINT_TO_POINTER(2048),
                        test_demo_ddr);
    return g_test_run();
}
