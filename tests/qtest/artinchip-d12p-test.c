/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "libqtest.h"

#define MACHINE "-M artinchip-d12p-d126-demo124-nor -bios none"
#define CMU_BASE 0x18020000
#define CMU_AUTH (CMU_BASE + 0xfe8)
#define CMU_LOCK (CMU_BASE + 0xfec)
#define CMU_PLL (CMU_BASE + 0x20)
#define CMU_QSPI0 (CMU_BASE + 0x460)
#define QSPI 0x10400000
#define XSPI 0x10300000
#define DMA 0x10000000
#define RTC 0x19030000
#define GPIOA 0x10700000
#define I2C0 0x18720000
#define I2C1 0x18721000
#define I2C0_DATA (I2C0 + 0x10)
#define I2C_READ BIT(8)
#define I2C_STOP BIT(9)
#define I2C_RESTART BIT(10)
#define CLIC_PENDING(irq) (0x20801000 + (irq) * 4)

static void test_cmu_auth(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint32_t pll = BIT(16) | (31 << 8);

    qtest_writel(qts, CMU_PLL, pll);
    g_assert_cmphex(qtest_readl(qts, CMU_PLL), ==, 0);
    qtest_writel(qts, CMU_AUTH, 0xa1c00004);
    qtest_writel(qts, CMU_PLL, pll);
    g_assert_cmphex(qtest_readl(qts, CMU_PLL), ==, 0);
    qtest_writel(qts, CMU_AUTH, 0xa1c00020);
    g_assert_cmphex(qtest_readl(qts, CMU_AUTH) & BIT(16), ==, BIT(16));
    qtest_writel(qts, CMU_PLL, pll);
    g_assert_cmphex(qtest_readl(qts, CMU_PLL), ==, pll | BIT(17));
    qtest_writel(qts, CMU_PLL, 0);
    g_assert_cmphex(qtest_readl(qts, CMU_PLL), ==, pll | BIT(17));
    qtest_writel(qts, CMU_AUTH, 0xd1500020);
    g_assert_cmphex(qtest_readl(qts, CMU_LOCK) & 1, ==, 1);
    qtest_writel(qts, CMU_AUTH, 0xa1c00020);
    g_assert_cmphex(qtest_readl(qts, CMU_AUTH) & BIT(16), ==, 0);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, CMU_PLL), ==, 0);
    qtest_quit(qts);
}

static void test_nor_irq(gconstpointer opaque)
{
    unsigned index = GPOINTER_TO_UINT(opaque);
    const uint32_t base = QSPI + index * 0x1000;
    const uint32_t clock = CMU_QSPI0 + index * 4;
    const unsigned irq = 42 + index;
    QTestState *qts = qtest_initf(MACHINE " -device w25q128,bus=qspi%u",
                                 index);

    g_assert_cmphex(qtest_readl(qts, base + 0x04), ==, 0);
    qtest_writel(qts, clock, 0x1630000);
    qtest_writel(qts, base + 0x04, 0x83);
    qtest_writel(qts, base + 0x10, BIT(12));
    qtest_writel(qts, base + 0x30, 4);
    qtest_writel(qts, base + 0x34, 1);
    qtest_writel(qts, base + 0x08, 0x80000104);
    qtest_writeb(qts, base + 0x200, 0x9f);
    g_assert_cmphex(qtest_readb(qts, base + 0x300), ==, 0xef);
    g_assert_cmphex(qtest_readb(qts, base + 0x300), ==, 0x40);
    g_assert_cmphex(qtest_readb(qts, base + 0x300), ==, 0x18);
    g_assert_cmphex(qtest_readb(qts, CLIC_PENDING(irq)), ==, 1);
    g_assert_cmphex(qtest_readb(qts, CLIC_PENDING(irq ^ 1)), ==, 0);
    qtest_writel(qts, base + 0x14, BIT(12));
    g_assert_cmphex(qtest_readb(qts, CLIC_PENDING(irq)), ==, 0);
    qtest_writel(qts, CMU_QSPI0 + (index % 2) * 4, 0x1630000);
    qtest_writel(qts, CMU_QSPI0 + (index % 2) * 4, 0x0630000);
    qtest_writel(qts, CMU_QSPI0 + (index % 2) * 4, 0x1630000);
    g_assert_cmphex(qtest_readl(qts, base + 0x10), ==, 0);
    qtest_quit(qts);
}

static void test_qspi_reset_groups(void)
{
    QTestState *qts = qtest_init(MACHINE);

    for (unsigned index = 0; index < 6; index++) {
        qtest_writel(qts, CMU_QSPI0 + index * 4, 0x1630000);
        qtest_writel(qts, QSPI + index * 0x1000 + 0x10, BIT(12));
    }
    qtest_writel(qts, CMU_QSPI0 + 4 * 4, 0x0630000);
    g_assert_cmphex(qtest_readl(qts, QSPI + 4 * 0x1000 + 0x10), ==, BIT(12));
    qtest_writel(qts, CMU_QSPI0, 0x0630000);
    for (unsigned index = 0; index < 6; index++) {
        g_assert_cmphex(qtest_readl(qts, QSPI + index * 0x1000 + 0x10), ==,
                        index % 2 ? BIT(12) : 0);
    }
    qtest_writel(qts, CMU_QSPI0 + 4, 0x0630000);
    for (unsigned index = 0; index < 6; index++) {
        g_assert_cmphex(qtest_readl(qts, QSPI + index * 0x1000 + 0x10), ==, 0);
    }
    qtest_quit(qts);
}

static void test_xpwm(gconstpointer opaque)
{
    unsigned index = GPOINTER_TO_UINT(opaque);
    const uint32_t base = 0x110c0000 + index * 0x100;
    const uint32_t clock = CMU_BASE + (index < 4 ? 0x990 + index * 4 :
                                       0x9c0 + (index - 4) * 4);
    const uint32_t gates = BIT(24) | BIT(21);
    const uint32_t pending = CLIC_PENDING(96 + index);
    g_autofree char *path = g_strdup_printf("/machine/soc/xpwm%u", index);
    QTestState *qts = qtest_init(MACHINE);
    uint32_t count;

    qtest_irq_intercept_out_named(qts, path, "pwm");
    g_assert_cmphex(qtest_readl(qts, base), ==, 0);
    qtest_writel(qts, clock, gates);
    g_assert_cmphex(qtest_readl(qts, base), ==, 0xc00);
    qtest_writel(qts, base + 0x50, 8);
    qtest_writel(qts, base + 0x60, 3);
    qtest_writel(qts, base + 0x0c, BIT(8));
    qtest_writel(qts, base, (11 << 16) | BIT(0));
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_clock_step(qts, 2900);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_clock_step(qts, 100);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmphex(qtest_readb(qts, pending), ==, 1);
    qtest_writel(qts, base + 0x08, BIT(8));
    g_assert_cmphex(qtest_readb(qts, pending), ==, 0);
    count = qtest_readl(qts, base + 0x28);
    qtest_writel(qts, clock, BIT(24));
    qtest_clock_step(qts, 25000);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_writel(qts, clock, gates);
    g_assert_cmpuint(qtest_readl(qts, base + 0x28), >=, count);
    g_assert_cmpuint(qtest_readl(qts, base + 0x28), <=, count + 1);
    qtest_clock_step(qts, 3000);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_clock_step(qts, 2100);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_writel(qts, clock, BIT(21));
    qtest_writel(qts, clock, gates);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmphex(qtest_readl(qts, base + 0x50), ==, 0);
    qtest_quit(qts);
}

static void test_coret(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint64_t compare = 0x20004000;
    const uint64_t time = 0x2000bff8;

    qtest_writeq(qts, compare, qtest_readq(qts, time) + 4000);
    qtest_clock_step(qts, 999000);
    g_assert_cmphex(qtest_readb(qts, CLIC_PENDING(7)), ==, 0);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readb(qts, CLIC_PENDING(7)), ==, 1);
    qtest_writeq(qts, compare, UINT64_MAX);
    g_assert_cmphex(qtest_readb(qts, CLIC_PENDING(7)), ==, 0);
    qtest_quit(qts);
}

static void test_rtc(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint32_t cmu_rtc = CMU_BASE + 0x908;
    const uint32_t aon_irq_enable = RTC + 0x008;
    const uint32_t aon_irq_status = RTC + 0x00c;
    const uint32_t write_key = RTC + 0x0fc;
    const uint32_t osc_irq_enable = RTC + 0x808;
    const uint32_t irq = CLIC_PENDING(50);

    g_assert_cmphex(qtest_readl(qts, RTC + 0x8fc), ==, 0x102);
    g_assert_cmphex(qtest_readb(qts, RTC + 0x050), ==, 0x03);
    g_assert_cmphex(qtest_readb(qts, RTC + 0x05c), ==, 0x01);
    qtest_writeb(qts, RTC + 0x120, 0x55);
    g_assert_cmphex(qtest_readb(qts, RTC + 0x120), ==, 0);

    qtest_writeb(qts, write_key, 0xac);
    qtest_writeb(qts, RTC + 0x010, 0xff);
    g_assert_cmphex(qtest_readb(qts, RTC + 0x010), ==, 0x0d);
    qtest_writeb(qts, RTC + 0x100, 0xff);
    g_assert_cmphex(qtest_readb(qts, RTC + 0x100), ==, 0);
    qtest_writeb(qts, RTC + 0x110, 0x78);
    qtest_writeb(qts, RTC + 0x120, 0x55);
    qtest_writeb(qts, RTC + 0x130, 0xff);
    g_assert_cmphex(qtest_readb(qts, RTC + 0x130), ==, 0x91);
    qtest_writeb(qts, RTC + 0x134, 0x31);

    qtest_writeb(qts, RTC + 0x020, 100);
    qtest_writeb(qts, RTC + 0x004, 1);
    qtest_writeb(qts, RTC + 0x030, 101);
    qtest_writeb(qts, aon_irq_enable, 0xff);
    g_assert_cmphex(qtest_readb(qts, aon_irq_enable), ==, 0xc1);
    qtest_writel(qts, osc_irq_enable, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, osc_irq_enable), ==, BIT(2));
    qtest_writeb(qts, RTC, 0xff);
    g_assert_cmphex(qtest_readb(qts, RTC), ==, 0xf7);
    g_assert_cmphex(qtest_readl(qts, RTC + 0x800), ==, 100);
    qtest_clock_step(qts, 999999999);
    g_assert_cmphex(qtest_readb(qts, irq), ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(qtest_readl(qts, RTC + 0x800), ==, 101);
    g_assert_cmphex(qtest_readb(qts, aon_irq_status), ==, 1);
    g_assert_cmphex(qtest_readb(qts, RTC) & BIT(2), ==, 0);
    g_assert_cmphex(qtest_readb(qts, irq), ==, 1);
    qtest_writeb(qts, aon_irq_status, 1);
    g_assert_cmphex(qtest_readb(qts, irq), ==, 0);
    qtest_writeb(qts, write_key, 0);

    qtest_writel(qts, cmu_rtc, 0);
    g_assert_cmphex(qtest_readl(qts, RTC + 0x800), ==, 0);
    qtest_clock_step(qts, 1000000000);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, RTC + 0x800), ==, 102);
    g_assert_cmphex(qtest_readb(qts, RTC + 0x010), ==, 0x0d);
    g_assert_cmphex(qtest_readb(qts, RTC + 0x110), ==, 0x78);
    g_assert_cmphex(qtest_readb(qts, RTC + 0x120), ==, 0x55);
    g_assert_cmphex(qtest_readb(qts, RTC + 0x134), ==, 0x31);
    g_assert_cmphex(qtest_readl(qts, osc_irq_enable), ==, 0);
    qtest_quit(qts);
}

static void test_touch_route(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint8_t report[] = { 0x81, 0, 0, 1, 0x2c, 1, 1, 0 };
    const uint32_t cmu_i2c0 = CMU_BASE + 0x960;
    const uint32_t cmu_i2c1 = CMU_BASE + 0x964;
    const uint32_t apb_gate = BIT(20);
    const uint32_t reset_deassert = BIT(24);

    g_assert_cmphex(qtest_readl(qts, I2C0 + 0xfc), ==, 0);
    qtest_writel(qts, cmu_i2c0, apb_gate | reset_deassert);
    g_assert_cmphex(qtest_readl(qts, I2C0 + 0xfc), ==, 0x100);
    g_assert_cmphex(qtest_readl(qts, I2C1 + 0xfc), ==, 0);
    qtest_writel(qts, cmu_i2c1, apb_gate | reset_deassert);
    g_assert_cmphex(qtest_readl(qts, I2C1 + 0xfc), ==, 0x100);
    qtest_writel(qts, I2C0, 0x53);
    qtest_writel(qts, I2C0 + 4, 0x5d);
    qtest_writel(qts, I2C0 + 0x48, 1);
    qtest_writel(qts, GPIOA + 0x80 + 11 * 4, 0x10001);
    qtest_writel(qts, GPIOA + 0x08, BIT(11));
    g_assert_cmphex(qtest_readb(qts, CLIC_PENDING(68)), ==, 0);

    qtest_qmp_assert_success(qts,
        "{'execute':'input-send-event','arguments':{'events':["
        "{'type':'abs','data':{'axis':'x','value':8192}},"
        "{'type':'abs','data':{'axis':'y','value':16384}},"
        "{'type':'btn','data':{'button':'left','down':true}}]}}");
    g_assert_cmphex(qtest_readl(qts, GPIOA + 0x0c), ==, BIT(11));
    g_assert_cmphex(qtest_readb(qts, CLIC_PENDING(68)), ==, 1);
    qtest_writel(qts, I2C0_DATA, 0x81);
    qtest_writel(qts, I2C0_DATA, 0x4e);
    for (unsigned index = 0; index < ARRAY_SIZE(report); index++) {
        qtest_writel(qts, I2C0_DATA, I2C_READ |
                     (index == 0 ? I2C_RESTART : 0) |
                     (index == ARRAY_SIZE(report) - 1 ? I2C_STOP : 0));
        g_assert_cmphex(qtest_readb(qts, I2C0_DATA), ==, report[index]);
    }
    qtest_writel(qts, I2C0_DATA, 0x81);
    qtest_writel(qts, I2C0_DATA, 0x4e);
    qtest_writel(qts, I2C0_DATA, I2C_STOP);
    qtest_writel(qts, GPIOA + 0x0c, BIT(11));
    g_assert_cmphex(qtest_readb(qts, CLIC_PENDING(68)), ==, 0);
    qtest_writel(qts, cmu_i2c0, apb_gate);
    g_assert_cmphex(qtest_readl(qts, I2C0 + 0x48), ==, 0);
    qtest_writel(qts, cmu_i2c0, reset_deassert);
    g_assert_cmphex(qtest_readl(qts, I2C0 + 0xfc), ==, 0);
    g_assert_cmphex(qtest_readl(qts, I2C1 + 0xfc), ==, 0x100);
    qtest_quit(qts);
}

static void test_nor_idma(void)
{
    QTestState *qts = qtest_init(MACHINE " -device w25q128,bus=qspi0");
    const uint32_t rx = 0x30041000;
    const uint32_t tx = 0x30042000;
    const uint32_t interrupts = BIT(12) | BIT(22) | BIT(23);
    const uint8_t jedec[] = { 0xef, 0x40, 0x18 };
    uint8_t result[sizeof(jedec)];

    qtest_writeb(qts, tx, 0x9f);
    qtest_writel(qts, CMU_QSPI0, 0x1630000);
    qtest_writel(qts, QSPI + 0x04, 0x9b);
    qtest_writel(qts, QSPI + 0x10, interrupts);
    qtest_writel(qts, QSPI + 0x8c, 1);
    qtest_writel(qts, QSPI + 0x90, sizeof(jedec));
    qtest_writel(qts, QSPI + 0x94, tx);
    qtest_writel(qts, QSPI + 0x98, rx);
    qtest_writel(qts, QSPI + 0x30, 1 + sizeof(jedec));
    qtest_writel(qts, QSPI + 0x34, 1);
    qtest_writel(qts, QSPI + 0x08, 0x80000104);
    qtest_memread(qts, rx, result, sizeof(result));
    g_assert_cmpmem(jedec, sizeof(jedec), result, sizeof(result));
    g_assert_cmphex(qtest_readl(qts, QSPI + 0x14) & interrupts, ==, interrupts);
    g_assert_cmphex(qtest_readb(qts, CLIC_PENDING(42)), ==, 1);
    qtest_writel(qts, QSPI + 0x14, interrupts);
    g_assert_cmphex(qtest_readb(qts, CLIC_PENDING(42)), ==, 0);
    qtest_quit(qts);
}

static void test_xspi(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint32_t cmu_xspi = CMU_BASE + 0x45c;

    qtest_writel(qts, cmu_xspi, 0x1630000);
    qtest_writel(qts, XSPI, 1);
    qtest_writel(qts, XSPI + 0x34, 1);
    qtest_writel(qts, XSPI + 0x100, 0x04401403);
    qtest_writel(qts, XSPI + 0x54, 1);
    qtest_writel(qts, XSPI + 0x100, 0);
    qtest_writel(qts, XSPI + 0x30, 0);
    g_assert_cmphex(qtest_readl(qts, XSPI + 0x300), ==, 0xdd8ddd8d);
    qtest_writel(qts, XSPI, 5);
    qtest_writel(qts, XSPI + 0x54, 2);
    qtest_writel(qts, XSPI + 0x104, 0x40005003);
    qtest_writel(qts, XSPI + 0x144, 0x40005403);
    qtest_writel(qts, 0x40000000, 0x126fffff);
    g_assert_cmphex(qtest_readl(qts, 0x40000000), ==, 0);
    qtest_writel(qts, XSPI + 0x58, 1);
    g_assert_cmphex(qtest_readl(qts, 0x40000000), ==, 0);
    qtest_writel(qts, 0x40000000, 0x19712600);
    g_assert_cmphex(qtest_readl(qts, 0x40000000), ==, 0x19712600);
    qtest_writel(qts, cmu_xspi, 0x1030000);
    g_assert_cmphex(qtest_readl(qts, 0x40000000), ==, 0);
    qtest_writel(qts, cmu_xspi, 0x1630000);
    g_assert_cmphex(qtest_readl(qts, 0x40000000), ==, 0x19712600);
    qtest_quit(qts);
}

static void test_usb_host(void)
{
    QTestState *qts = qtest_init(MACHINE
        " -drive if=none,id=usb,format=raw,file=null-co://"
        " -device usb-storage,bus=usb-bus.0,port=1,drive=usb");
    const uint32_t ehci = 0x10210000;

    qtest_writel(qts, CMU_BASE + 0x800, BIT(24) | BIT(20));
    qtest_writel(qts, 0x1800040c, 0);
    qtest_writel(qts, CMU_BASE + 0x420, BIT(24) | BIT(21));
    qtest_writel(qts, CMU_BASE + 0x430, BIT(24) | BIT(16));
    g_assert_cmphex(qtest_readb(qts, ehci), ==, 0x10);
    qtest_writel(qts, ehci + 0x50, 1);
    g_assert_cmphex(qtest_readl(qts, ehci + 0x14) & BIT(2), ==, BIT(2));
    g_assert_cmphex(qtest_readb(qts, CLIC_PENDING(35)), ==, 0);
    qtest_writel(qts, ehci + 0x18, BIT(2));
    g_assert_cmphex(qtest_readb(qts, CLIC_PENDING(35)), ==, 1);
    qtest_writel(qts, ehci + 0x14, BIT(2));
    g_assert_cmphex(qtest_readb(qts, CLIC_PENDING(35)), ==, 0);
    qtest_quit(qts);
}

static void test_dma(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint32_t desc = 0x30041000;
    const uint32_t src = 0x30042001;
    const uint32_t dst = 0x30043003;
    const uint32_t channel = DMA + 0x300;
    const uint8_t payload[] = { 0xd1, 0x26, 0x10, 0x00, 0xfd };
    uint8_t result[sizeof(payload)];
    const uint32_t words[] = {
        0xa1c86688, 0x34003400, 128, src, dst, sizeof(payload),
        0x00ff0000, 0xfffffffc,
    };

    qtest_writel(qts, CMU_BASE + 0x400, BIT(24) | BIT(22) | BIT(21));
    qtest_memwrite(qts, src, payload, sizeof(payload));
    for (unsigned index = 0; index < G_N_ELEMENTS(words); index++) {
        qtest_writel(qts, desc + index * 4, words[index]);
    }
    qtest_writel(qts, DMA + 0x04, BIT(2) | BIT(3));
    qtest_writel(qts, channel + 8, desc);
    qtest_writel(qts, channel, 1);
    g_assert_cmphex(qtest_readl(qts, DMA + 0xa0), ==, BIT(4));
    qtest_clock_step(qts, 1000);
    qtest_memread(qts, dst, result, sizeof(result));
    g_assert_cmpmem(payload, sizeof(payload), result, sizeof(result));
    g_assert_cmphex(qtest_readl(qts, DMA + 0xa0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DMA + 0x44), ==, 7);
    g_assert_cmphex(qtest_readb(qts, CLIC_PENDING(32)), ==, 1);
    qtest_writel(qts, DMA + 0x44, 7);
    g_assert_cmphex(qtest_readb(qts, CLIC_PENDING(32)), ==, 0);

    qtest_writel(qts, desc + 4, 0x36003600);
    qtest_writel(qts, desc + 12, dst);
    qtest_writel(qts, channel + 0x18, 0x193a5b7c);
    qtest_writel(qts, channel + 8, desc);
    qtest_writel(qts, channel, 1);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, dst), ==, 0x193a5b7c);
    g_assert_cmphex(qtest_readb(qts, dst + 4), ==, 0x7c);
    g_assert_cmphex(qtest_readb(qts, dst + 5), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DMA + 0x44), ==, 7);
    g_assert_cmphex(qtest_readb(qts, CLIC_PENDING(32)), ==, 1);
    qtest_writel(qts, DMA + 0x44, 7);

    qtest_writel(qts, desc + 16, DMA);
    qtest_writel(qts, channel + 8, desc);
    qtest_writel(qts, channel, 1);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, DMA + 0x44), ==, BIT(4));
    g_assert_cmphex(qtest_readl(qts, DMA), ==, 0);
    qtest_writel(qts, DMA + 0x44, BIT(4));
    qtest_writel(qts, desc, 0);
    qtest_writel(qts, channel + 8, desc);
    qtest_writel(qts, channel, 1);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, DMA + 0x44), ==, BIT(3));
    g_assert_cmphex(qtest_readb(qts, CLIC_PENDING(32)), ==, 1);
    qtest_quit(qts);
}

static void test_i2s_dma(void)
{
    const uint32_t base = 0x18600000;
    const uint32_t gate = CMU_BASE + 0x820;
    const uint32_t clocks = BIT(24) | BIT(20) | BIT(17) | BIT(16) | 48;
    const uint32_t desc = 0x30041000;
    const uint32_t source = 0x30042000;
    const uint32_t dest = 0x30043000;
    const unsigned port = 34;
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

    qtest_writel(qts, CMU_BASE + 0x400, BIT(24) | BIT(22) | BIT(21));
    qtest_writel(qts, CMU_AUTH, 0xa1c00024);
    qtest_writel(qts, CMU_BASE + 0x024, BIT(20) | BIT(16) | (49 << 8));
    qtest_writel(qts, CMU_AUTH, 0xa1c00064);
    qtest_writel(qts, CMU_BASE + 0x064, BIT(20) | 23068);
    qtest_writel(qts, gate, clocks);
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
    qtest_writel(qts, DMA + 0x108, desc);
    qtest_writel(qts, DMA + 0x100, 1);
    qtest_writel(qts, DMA + 0x188, desc + 0x20);
    qtest_writel(qts, DMA + 0x180, 1);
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
    g_assert_cmpuint(qtest_readb(qts, CLIC_PENDING(52)), ==, 1);
    qtest_writel(qts, gate, clocks & ~BIT(24));
    qtest_writel(qts, gate, clocks);
    g_assert_cmphex(qtest_readl(qts, base), ==, 0x60000);
    g_assert_cmphex(qtest_readl(qts, base + 0x2c), ==, 0);
    g_assert_cmpuint(qtest_readb(qts, CLIC_PENDING(52)), ==, 0);
    qtest_quit(qts);
}

static void test_dma_nor_fifo(gconstpointer opaque)
{
    unsigned port = GPOINTER_TO_UINT(opaque);
    const uint32_t base = QSPI + port * 0x1000;
    QTestState *qts = qtest_initf(MACHINE " -device w25q128,bus=qspi%u",
                                 port);
    const uint32_t desc = 0x30041000;
    const uint32_t dst = 0x30042000;
    const uint8_t jedec[] = { 0xef, 0x40, 0x18 };
    uint8_t result[sizeof(jedec)];
    const uint32_t words[] = {
        0xa1c86688, 0x34000010 | port, 1, base + 0x300, dst, sizeof(jedec),
        0x00ff0000, 0xfffffffc,
    };

    qtest_writel(qts, CMU_BASE + 0x400, BIT(24) | BIT(22) | BIT(21));
    qtest_writel(qts, CMU_QSPI0 + port * 4, 0x1630000);
    qtest_writel(qts, base + 0x04, 0x83);
    for (unsigned index = 0; index < G_N_ELEMENTS(words); index++) {
        qtest_writel(qts, desc + index * 4, words[index]);
    }
    qtest_writel(qts, DMA + 0x108, desc);
    qtest_writel(qts, DMA + 0x100, 1);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, DMA + 0x11c), ==, sizeof(jedec));
    qtest_writel(qts, base + 0x18, BIT(8));
    qtest_writel(qts, base + 0x30, 1 + sizeof(jedec));
    qtest_writel(qts, base + 0x34, 1);
    qtest_writel(qts, base + 0x08, 0x80000104);
    qtest_writeb(qts, base + 0x200, 0x9f);
    qtest_clock_step(qts, 1000);
    qtest_memread(qts, dst, result, sizeof(result));
    g_assert_cmpmem(jedec, sizeof(jedec), result, sizeof(result));
    g_assert_cmphex(qtest_readl(qts, DMA + 0x40), ==, 7);
    qtest_quit(qts);
}

static void test_uart_dma(gconstpointer opaque)
{
    unsigned index = GPOINTER_TO_UINT(opaque);
    const uint32_t uart = 0x18710000 + index * 0x1000;
    const uint32_t clock = CMU_BASE + 0x840 + index * 4;
    const uint32_t gates = BIT(24) | BIT(20) | BIT(17) | BIT(16);
    const unsigned port = 8 + index;
    const uint32_t tx_desc = 0x30041000;
    const uint32_t rx_desc = 0x30041020;
    const uint32_t data = 0x30042000;
    const uint32_t payload = 0xd1267d20 + index;
    const uint32_t tx[] = {
        0xa1c86688, (port << 16) | BIT(10), 128, data, uart, 4,
        0, 0xfffffffc,
    };
    const uint32_t rx[] = {
        0xa1c86688, BIT(26) | port, 128, uart, data + 4, 4,
        0, 0xfffffffc,
    };
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, clock, gates | 5);
    qtest_writel(qts, CMU_BASE + 0x400, BIT(24) | BIT(22) | BIT(21));
    qtest_writel(qts, uart + 0x08, 1);
    qtest_writel(qts, uart + 0x10, BIT(4));
    qtest_writel(qts, data, payload);
    for (unsigned field = 0; field < ARRAY_SIZE(tx); field++) {
        qtest_writel(qts, tx_desc + field * 4, tx[field]);
        qtest_writel(qts, rx_desc + field * 4, rx[field]);
    }
    qtest_writel(qts, DMA, BIT(2) | BIT(10));
    qtest_writel(qts, DMA + 0x108, tx_desc);
    qtest_writel(qts, DMA + 0x188, rx_desc);
    qtest_writel(qts, DMA + 0x100, 1);
    qtest_writel(qts, DMA + 0x180, 1);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, DMA + 0xa0), ==, 3);
    g_assert_cmphex(qtest_readl(qts, data + 4), ==, 0);
    qtest_writel(qts, uart + 0x88, 0xe5);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, data + 4), ==, payload);
    g_assert_cmphex(qtest_readl(qts, DMA + 0x40), ==, 0x707);
    g_assert_cmphex(qtest_readb(qts, CLIC_PENDING(32)), ==, 1);

    qtest_writel(qts, uart + 0x04, BIT(0));
    qtest_writel(qts, uart, 0x7e);
    g_assert_cmphex(qtest_readb(qts, CLIC_PENDING(78 + index)), ==, 1);
    qtest_writel(qts, clock, gates & ~BIT(24));
    qtest_writel(qts, clock, gates | 5);
    g_assert_cmphex(qtest_readb(qts, CLIC_PENDING(78 + index)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, uart + 0x04), ==, 0);
    g_assert_cmphex(qtest_readl(qts, uart + 0x84), ==, 0);
    g_assert_cmphex(qtest_readl(qts, uart + 0x88), ==, 0xa5);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/artinchip-d12p/cmu-authorization", test_cmu_auth);
    qtest_add_data_func("/artinchip-d12p/nor-irq", GUINT_TO_POINTER(0),
                        test_nor_irq);
    qtest_add_data_func("/artinchip-d12p/qspi1/nor-irq", GUINT_TO_POINTER(1),
                        test_nor_irq);
    qtest_add_func("/artinchip-d12p/nor-idma", test_nor_idma);
    qtest_add_func("/artinchip-d12p/xspi", test_xspi);
    qtest_add_func("/artinchip-d12p/usb-host", test_usb_host);
    qtest_add_func("/artinchip-d12p/coret", test_coret);
    qtest_add_func("/artinchip-d12p/rtc", test_rtc);
    qtest_add_func("/artinchip-d12p/touch-route", test_touch_route);
    qtest_add_func("/artinchip-d12p/dma", test_dma);
    qtest_add_func("/artinchip-d12p/i2s-dma", test_i2s_dma);
    qtest_add_data_func("/artinchip-d12p/dma-nor-fifo", GUINT_TO_POINTER(0),
                        test_dma_nor_fifo);
    qtest_add_data_func("/artinchip-d12p/qspi1/dma-nor-fifo",
                        GUINT_TO_POINTER(1), test_dma_nor_fifo);
    for (unsigned index = 2; index < 6; index++) {
        g_autofree char *irq = g_strdup_printf("/artinchip-d12p/qspi%u/nor-irq",
                                              index);
        g_autofree char *dma =
            g_strdup_printf("/artinchip-d12p/qspi%u/dma-nor-fifo", index);

        qtest_add_data_func(irq, GUINT_TO_POINTER(index), test_nor_irq);
        qtest_add_data_func(dma, GUINT_TO_POINTER(index), test_dma_nor_fifo);
    }
    qtest_add_func("/artinchip-d12p/qspi-reset-groups", test_qspi_reset_groups);
    for (unsigned index = 0; index < 8; index++) {
        g_autofree char *name = g_strdup_printf("/artinchip-d12p/xpwm%u",
                                               index);

        qtest_add_data_func(name, GUINT_TO_POINTER(index), test_xpwm);
    }
    for (unsigned index = 0; index < 5; index++) {
        g_autofree char *name = g_strdup_printf("/artinchip-d12p/uart%u-dma",
                                               index);

        qtest_add_data_func(name, GUINT_TO_POINTER(index), test_uart_dma);
    }
    return g_test_run();
}
