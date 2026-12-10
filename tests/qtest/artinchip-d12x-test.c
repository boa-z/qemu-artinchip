#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "artinchip-migration.h"
#include "libqtest.h"

#define MACHINE "-M artinchip-d12x-demo68-nor"
#define CLIC_IP(irq) (0x20801000 + 4 * (irq))
#define CMU_BASE 0x18020000
#define CMU_BUS (BIT(12) | BIT(13))
#define CMU_MODULE (CMU_BUS | BIT(8))
#define DMA_BASE 0x10000000
#define DCE_BASE 0x10010000
#define CODEC_BASE 0x18610000
#define XSPI_BASE 0x10300000
#define QSPI0_BASE 0x10400000
#define QSPI1_BASE 0x10410000
#define SDMC1_BASE 0x10450000
#define SPIENC_BASE 0x18100000
#define NOR_XIP_BASE 0x60000000
#define UART0_BASE 0x18710000
#define I2C0_BASE 0x19220000
#define I2C_DATA (I2C0_BASE + 0x10)
#define GPIOA_BASE 0x18700000
#define PWM_BASE 0x19240000
#define DE_BASE 0x18a00000
#define RGB_BASE 0x18800000
#define VE_BASE 0x18c00000
#define WDT_BASE 0x19000000
#define WRI_BASE 0x1900f000
#define MTOP_BASE 0x184ff000
#define AXICFG_BASE 0x184fe000
#define TSEN_BASE 0x19253000
#define CIR_BASE 0x19260000
#define SRC 0x40001000
#define DST 0x40001200
#define TASK 0x40001400

static void test_memory(void)
{
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, 0x30047ffc, 0x12345678);
    qtest_writel(qts, 0x407ffffc, 0x89abcdef);
    qtest_writel(qts, 0x30048000, 0xfedcba98);
    qtest_writel(qts, 0x3004bffc, 0x76543210);
    qtest_writel(qts, 0x3004c000, 0xfedcba98);
    qtest_writel(qts, 0x40800000, 0xfedcba98);
    g_assert_cmphex(qtest_readl(qts, 0x30047ffc), ==, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, 0x407ffffc), ==, 0x89abcdef);
    g_assert_cmphex(qtest_readl(qts, 0x30048000), ==, 0xfedcba98);
    g_assert_cmphex(qtest_readl(qts, 0x3004bffc), ==, 0x76543210);
    g_assert_cmphex(qtest_readl(qts, 0x3004c000), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x40800000), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, 0x20800004) & 0x1fff, ==, 96);
    qtest_quit(qts);
}

static void test_cold_psram_window(void)
{
    QTestState *qts = qtest_init(MACHINE ",boot-nor=on,run-pbp=on");
    const uint32_t opi = BIT(5) | BIT(0);
    const uint32_t xip = BIT(2);
    const uint32_t lock = XSPI_BASE + 0x54;
    const uint32_t update = XSPI_BASE + 0x58;
    const uint32_t write_lut = XSPI_BASE + 0x104;
    const uint32_t read_lut = XSPI_BASE + 0x144;
    const uint32_t write_instruction = 0x43025301;

    qtest_writel(qts, SRC, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, SRC), ==, 0);

    qtest_writel(qts, CMU_BASE + 0x45c, CMU_MODULE);
    g_assert_cmphex(qtest_readl(qts, lock), ==, 2);
    qtest_writel(qts, write_lut, write_instruction);
    qtest_writel(qts, read_lut, 0x43065702);
    qtest_writel(qts, XSPI_BASE, opi | xip);
    g_assert_cmphex(qtest_readl(qts, SRC), ==, 0);

    qtest_writel(qts, XSPI_BASE, opi);
    qtest_writel(qts, update, 1);
    g_assert_cmphex(qtest_readl(qts, update), ==, 0);
    qtest_writel(qts, lock, BIT(31) | 1);
    g_assert_cmphex(qtest_readl(qts, lock), ==, 1);
    qtest_writel(qts, write_lut, 0);
    g_assert_cmphex(qtest_readl(qts, write_lut), ==, write_instruction);

    qtest_writel(qts, XSPI_BASE, opi | xip);
    qtest_writel(qts, SRC, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, SRC), ==, 0x12345678);
    qtest_writel(qts, lock, 2);
    qtest_writel(qts, write_lut, 0);
    g_assert_cmphex(qtest_readl(qts, write_lut), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SRC), ==, 0x12345678);
    qtest_writel(qts, update, 1);
    g_assert_cmphex(qtest_readl(qts, SRC), ==, 0);

    qtest_writel(qts, lock, 1);
    qtest_system_reset(qts);
    qtest_writel(qts, CMU_BASE + 0x45c, CMU_MODULE);
    g_assert_cmphex(qtest_readl(qts, lock), ==, 2);
    g_assert_cmphex(qtest_readl(qts, read_lut), ==, 0);
    qtest_quit(qts);
}

static void test_gpio_debounce(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const char *gpio = "/machine/soc/gpio";
    const unsigned pin = 6;
    const uint32_t bit = BIT(pin);
    const uint32_t pin_config = GPIOA_BASE + 0x80 + 4 * pin;
    const uint32_t rising = BIT(16) | BIT(12) | 1;
    const uint32_t debounce = (12U << 20) | (5U << 24) | (3U << 28);

    qtest_writel(qts, CMU_BASE + 0x83c, CMU_BUS);
    qtest_writel(qts, pin_config, debounce | rising);
    qtest_writel(qts, GPIOA_BASE + 8, bit);
    qtest_set_irq_in(qts, gpio, "pin-in", pin, 1);
    qtest_clock_step(qts, 250);
    qtest_set_irq_in(qts, gpio, "pin-in", pin, 0);
    qtest_clock_step(qts, 20000);
    g_assert_cmphex(qtest_readl(qts, GPIOA_BASE) & bit, ==, 0);
    g_assert_cmphex(qtest_readl(qts, GPIOA_BASE + 0xc) & bit, ==, 0);

    qtest_set_irq_in(qts, gpio, "pin-in", pin, 1);
    qtest_clock_step(qts, 1000);
    qtest_set_irq_in(qts, gpio, "pin-in", pin, 0);
    qtest_clock_step(qts, 20000);
    g_assert_cmphex(qtest_readl(qts, GPIOA_BASE) & bit, ==, 0);
    g_assert_cmphex(qtest_readl(qts, GPIOA_BASE + 0xc) & bit, ==, 0);

    qtest_set_irq_in(qts, gpio, "pin-in", pin, 1);
    qtest_clock_step(qts, 8000);
    g_assert_cmphex(qtest_readl(qts, GPIOA_BASE) & bit, ==, 0);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, GPIOA_BASE) & bit, ==, bit);
    g_assert_cmphex(qtest_readl(qts, GPIOA_BASE + 0xc) & bit, ==, bit);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(68)), ==, 1);
    qtest_writel(qts, GPIOA_BASE + 0xc, bit);
    g_assert_cmphex(qtest_readl(qts, GPIOA_BASE + 0xc) & bit, ==, 0);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(68)), ==, 0);

    qtest_writel(qts, pin_config, debounce | BIT(16) | (2 << 12) | 1);
    qtest_set_irq_in(qts, gpio, "pin-in", pin, 0);
    qtest_writel(qts, CMU_BASE + 0x83c, BIT(13));
    qtest_clock_step(qts, 20000);
    g_assert_cmphex(qtest_readl(qts, GPIOA_BASE) & bit, ==, bit);
    g_assert_cmphex(qtest_readl(qts, GPIOA_BASE + 0xc) & bit, ==, 0);
    qtest_writel(qts, CMU_BASE + 0x83c, CMU_BUS);
    qtest_clock_step(qts, 9000);
    g_assert_cmphex(qtest_readl(qts, GPIOA_BASE) & bit, ==, 0);
    g_assert_cmphex(qtest_readl(qts, GPIOA_BASE + 0xc) & bit, ==, bit);

    qtest_writel(qts, pin_config, rising);
    qtest_set_irq_in(qts, gpio, "pin-in", pin, 1);
    g_assert_cmphex(qtest_readl(qts, GPIOA_BASE) & bit, ==, bit);
    g_assert_cmphex(qtest_readl(qts, GPIOA_BASE + 0xc) & bit, ==, bit);

    qtest_set_irq_in(qts, gpio, "pin-in", pin, 0);
    qtest_writel(qts, pin_config, debounce | rising);
    qtest_set_irq_in(qts, gpio, "pin-in", pin, 1);
    qtest_writel(qts, CMU_BASE + 0x83c, BIT(12));
    qtest_writel(qts, CMU_BASE + 0x83c, CMU_BUS);
    qtest_clock_step(qts, 20000);
    g_assert_cmphex(qtest_readl(qts, pin_config), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GPIOA_BASE + 8), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GPIOA_BASE + 0xc), ==, 0);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(68)), ==, 0);
    qtest_quit(qts);
}

static void assert_cmu_clock(QTestState *qts, const char *name, uint64_t hz)
{
    g_autofree char *path = g_strdup_printf("/machine/soc/cmu/%s", name);
    QDict *response = qtest_qmp(qts, "{'execute':'qom-get', 'arguments':"
                               "{'path':%s,'property':'qtest-clock-period'}}",
                               path);
    uint64_t period = hz ? (1000000000ULL << 32) / hz : 0;

    g_assert_cmpuint(qdict_get_int(response, "return"), ==, period);
    qobject_unref(response);
}

static void test_codec_clock(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const char *module = "codec-module-clock";
    const char *bus = "codec-bus-clock";

    assert_cmu_clock(qts, module, 0);
    qtest_writel(qts, CMU_BASE + 0x830, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, CMU_BASE + 0x830), ==, CMU_MODULE);
    assert_cmu_clock(qts, bus, 24000000);
    assert_cmu_clock(qts, module, 24000000);

    qtest_writel(qts, CMU_BASE + 0x230, 0xfffffe18);
    g_assert_cmphex(qtest_readl(qts, CMU_BASE + 0x230), ==, 24);
    assert_cmu_clock(qts, module, 960000);
    qtest_writel(qts, CMU_BASE + 0x004, 0x88153100);
    assert_cmu_clock(qts, module, 48000000);

    qtest_writel(qts, CMU_BASE + 0x020, 0x88152800);
    qtest_writel(qts, CMU_BASE + 0x230, BIT(8) | 23);
    assert_cmu_clock(qts, module, 41000000);
    qtest_writel(qts, CMU_BASE + 0x060, BIT(20) | 0x1ffff);
    assert_cmu_clock(qts, module, 42000000);
    qtest_writel(qts, CMU_BASE + 0x0a0, 0x80000008);
    assert_cmu_clock(qts, module, 0);
    qtest_writel(qts, CMU_BASE + 0x0a0, 0x80000009);
    assert_cmu_clock(qts, module, 42000000);

    qtest_writel(qts, CMU_BASE + 0x830, CMU_BUS);
    assert_cmu_clock(qts, module, 0);
    assert_cmu_clock(qts, bus, 24000000);
    qtest_writel(qts, CMU_BASE + 0x830, CMU_MODULE);
    assert_cmu_clock(qts, module, 42000000);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, CMU_BASE + 0x230), ==, 0);
    assert_cmu_clock(qts, module, 0);
    assert_cmu_clock(qts, bus, 0);
    qtest_quit(qts);
}

static void test_storage_clocks(void)
{
    QTestState *qts = qtest_init(MACHINE
        " -blockdev driver=null-co,node-name=test-sd,size=67108864"
        " -device sd-card,bus=sdmc1,drive=test-sd");
    const uint32_t command_start = BIT(31);
    const uint32_t cmd8 = command_start | BIT(6) | 8;
    const uint32_t cmd_status = BIT(8) | BIT(2);

    qtest_writel(qts, CMU_BASE + 0x460, CMU_MODULE | 3);
    qtest_writel(qts, CMU_BASE + 0x464, CMU_MODULE | 7);
    qtest_writel(qts, CMU_BASE + 0x474, CMU_MODULE | 15);
    assert_cmu_clock(qts, "qspi0-clock", 6000000);
    assert_cmu_clock(qts, "qspi1-clock", 3000000);
    assert_cmu_clock(qts, "sdmc1-module-clock", 1500000);
    qtest_writel(qts, CMU_BASE + 0x020, 0x88152700);
    assert_cmu_clock(qts, "qspi0-clock", 240000000);
    assert_cmu_clock(qts, "qspi1-clock", 120000000);
    assert_cmu_clock(qts, "sdmc1-module-clock", 60000000);

    qtest_writel(qts, SDMC1_BASE + 0x34, 1);
    qtest_writel(qts, SDMC1_BASE + 0x0c, command_start | BIT(21));
    qtest_writel(qts, SDMC1_BASE + 0x0c, command_start);
    qtest_writel(qts, SDMC1_BASE + 0x44, UINT32_MAX);
    qtest_writel(qts, CMU_BASE + 0x474, CMU_BUS | 15);
    assert_cmu_clock(qts, "sdmc1-clock", 24000000);
    assert_cmu_clock(qts, "sdmc1-module-clock", 0);
    qtest_writel(qts, SDMC1_BASE + 0x08, 0x1aa);
    qtest_writel(qts, SDMC1_BASE + 0x0c, cmd8);
    g_assert_cmphex(qtest_readl(qts, SDMC1_BASE + 0x44), ==, cmd_status);

    qtest_writel(qts, SDMC1_BASE + 0x44, cmd_status);
    qtest_writel(qts, CMU_BASE + 0x474, CMU_MODULE | 15);
    qtest_writel(qts, SDMC1_BASE + 0x0c, cmd8);
    g_assert_cmphex(qtest_readl(qts, SDMC1_BASE + 0x44), ==, BIT(2));
    g_assert_cmphex(qtest_readl(qts, SDMC1_BASE + 0x10), ==, 0x1aa);
    qtest_quit(qts);
}

static void test_codec_tx_fifo_irq(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint32_t empty = BIT(24);
    const uint32_t overflow = BIT(25);
    const uint32_t underflow = BIT(26);
    const uint32_t fifo_control = CODEC_BASE + 0x34;
    const uint32_t irq_enable = CODEC_BASE + 0x38;
    const uint32_t status = CODEC_BASE + 0x3c;
    const uint32_t data = CODEC_BASE + 0x48;
    const uint32_t tx_count = CODEC_BASE + 0x4c;
    const uint32_t pending = CLIC_IP(54);

    qtest_writel(qts, CMU_BASE + 0x830, CMU_MODULE);
    g_assert_cmphex(qtest_readl(qts, status), ==, empty | (128 << 16));
    g_assert_cmphex(qtest_readb(qts, pending), ==, 0);
    qtest_writel(qts, irq_enable, BIT(4));
    g_assert_cmphex(qtest_readb(qts, pending), ==, 1);
    qtest_writel(qts, status, empty);
    g_assert_cmphex(qtest_readl(qts, status), ==, 128 << 16);
    g_assert_cmphex(qtest_readb(qts, pending), ==, 0);

    qtest_writel(qts, fifo_control, (127 << 8) | 3);
    qtest_writel(qts, tx_count, UINT32_MAX);
    qtest_writel(qts, data, 0x11223344);
    g_assert_cmpuint(qtest_readl(qts, tx_count), ==, 0);
    g_assert_cmphex(qtest_readl(qts, status), ==, 127 << 16);
    qtest_writel(qts, fifo_control, (126 << 8) | 3);
    g_assert_cmphex(qtest_readl(qts, status), ==, empty | (127 << 16));
    g_assert_cmphex(qtest_readb(qts, pending), ==, 1);
    qtest_writel(qts, status, empty);

    for (unsigned sample = 1; sample < 128; sample++) {
        qtest_writel(qts, data, sample);
    }
    g_assert_cmphex(qtest_readl(qts, status), ==, 0);
    qtest_writel(qts, data, 0);
    g_assert_cmphex(qtest_readl(qts, status), ==, overflow);
    g_assert_cmpuint(qtest_readl(qts, tx_count), ==, 127);
    g_assert_cmphex(qtest_readb(qts, pending), ==, 0);
    qtest_writel(qts, irq_enable, BIT(5));
    g_assert_cmphex(qtest_readb(qts, pending), ==, 1);

    qtest_writel(qts, fifo_control, BIT(31) | (127 << 8) | 3);
    g_assert_cmphex(qtest_readl(qts, status), ==,
                    empty | overflow | (128 << 16));
    qtest_writel(qts, status, overflow);
    g_assert_cmphex(qtest_readl(qts, status), ==, empty | (128 << 16));
    g_assert_cmphex(qtest_readb(qts, pending), ==, 0);

    qtest_writel(qts, irq_enable, BIT(6));
    qtest_writel(qts, CODEC_BASE + 0x24, BIT(4));
    qtest_writel(qts, CODEC_BASE + 0x60, BIT(1));
    qtest_clock_step(qts, 100000000);
    g_assert_cmpuint(qtest_readl(qts, tx_count), ==, 127);
    g_assert_cmphex(qtest_readl(qts, status), ==,
                    empty | underflow | (128 << 16));
    g_assert_cmphex(qtest_readb(qts, pending), ==, 1);
    qtest_writel(qts, CODEC_BASE + 0x60, BIT(2));
    g_assert_cmpuint(qtest_readl(qts, tx_count), ==, 0);
    g_assert_cmphex(qtest_readl(qts, status), ==, empty | (128 << 16));
    g_assert_cmphex(qtest_readb(qts, pending), ==, 0);
    qtest_quit(qts);
}

static void test_codec_tx_dma(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint32_t fifo_control = CODEC_BASE + 0x34;
    const uint32_t status = CODEC_BASE + 0x3c;
    const uint32_t tx_count = CODEC_BASE + 0x4c;
    const uint32_t space_mask = 0xff << 16;

    qtest_writel(qts, CMU_BASE + 0x410, CMU_BUS);
    qtest_writel(qts, CMU_BASE + 0x830, CMU_MODULE);
    qtest_writel(qts, DMA_BASE, BIT(2));
    qtest_writel(qts, SRC, 0x11223344);
    qtest_writel(qts, SRC + 4, 0x55667788);
    for (unsigned channels = 1; channels <= 2; channels++) {
        uint32_t channel_mask = (1 << channels) - 1;

        qtest_writel(qts, CODEC_BASE + 0x60, BIT(2));
        qtest_writel(qts, fifo_control, (127 << 8) | channel_mask);
        qtest_writel(qts, CODEC_BASE + 0x38, BIT(7));
        qtest_writel(qts, CODEC_BASE + 0x60, BIT(1));
        qtest_writel(qts, TASK, (channels << 25) | BIT(24) | (14 << 16));
        qtest_writel(qts, TASK + 4, SRC);
        qtest_writel(qts, TASK + 8, CODEC_BASE + 0x48);
        qtest_writel(qts, TASK + 12, 2U << channels);
        qtest_writel(qts, TASK + 16, 0);
        qtest_writel(qts, TASK + 20, 0xfffff800);
        qtest_writel(qts, DMA_BASE + 0x128, BIT(3));
        qtest_writel(qts, DMA_BASE + 0x108, TASK);
        qtest_writel(qts, DMA_BASE + 0x100, 1);
        qtest_clock_step(qts, 100000);
        g_assert_cmphex(qtest_readl(qts, status) & space_mask, ==, 127 << 16);
        g_assert_cmphex(qtest_readb(qts, CLIC_IP(32)), ==, 0);

        qtest_writel(qts, fifo_control, (64 << 8) | channel_mask);
        qtest_clock_step(qts, 100000);
        g_assert_cmphex(qtest_readl(qts, status) & space_mask, ==, 126 << 16);
        g_assert_cmphex(qtest_readb(qts, CLIC_IP(32)), ==, 1);
        qtest_writel(qts, DMA_BASE + 0x10, 0xf);

        qtest_writel(qts, CODEC_BASE + 0x24, BIT(4));
        qtest_clock_step(qts, 100000000);
        g_assert_cmphex(qtest_readl(qts, status) & space_mask, ==, 128 << 16);
        g_assert_cmpuint(qtest_readl(qts, tx_count), ==, 2);
    }
    qtest_quit(qts);
}

static void test_dmic_dma(void)
{
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, CMU_BASE + 0x410, CMU_BUS);
    qtest_writel(qts, CMU_BASE + 0x830, CMU_BUS);
    qtest_writel(qts, DMA_BASE, BIT(2));
    for (unsigned channels = 1; channels <= 2; channels++) {
        uint32_t channel_mask = (1 << channels) - 1;

        qtest_writel(qts, CODEC_BASE + 0x60, BIT(2));
        qtest_writel(qts, CODEC_BASE, (channel_mask << 6) | BIT(4) | BIT(15));
        qtest_writel(qts, CODEC_BASE + 0x30, channel_mask);
        qtest_writel(qts, CODEC_BASE + 0x38, BIT(3));
        qtest_writel(qts, CODEC_BASE + 0x60, BIT(0));

        qtest_writel(qts, DST, UINT32_MAX);
        qtest_writel(qts, DST + 4, UINT32_MAX);
        qtest_writel(qts, TASK, (channels << 9) | BIT(8) | 14);
        qtest_writel(qts, TASK + 4, CODEC_BASE + 0x40);
        qtest_writel(qts, TASK + 8, DST);
        qtest_writel(qts, TASK + 12, 8);
        qtest_writel(qts, TASK + 16, 0);
        qtest_writel(qts, TASK + 20, 0xfffff800);
        qtest_writel(qts, DMA_BASE + 0x128, BIT(2));
        qtest_writel(qts, DMA_BASE + 0x108, TASK);
        qtest_writel(qts, DMA_BASE + 0x100, 1);
        qtest_clock_step(qts, 100000000);
        g_assert_cmphex(qtest_readl(qts, DST), ==, UINT32_MAX);
        g_assert_cmphex(qtest_readb(qts, CLIC_IP(32)), ==, 0);

        qtest_writel(qts, CMU_BASE + 0x830, CMU_MODULE);
        qtest_clock_step(qts, 100000000);
        g_assert_cmphex(qtest_readl(qts, DST), ==, 0);
        g_assert_cmphex(qtest_readl(qts, DST + 4), ==, 0);
        g_assert_cmphex(qtest_readl(qts, CODEC_BASE + 0x44), ==, 4);
        g_assert_cmphex(qtest_readb(qts, CLIC_IP(32)), ==, 1);

        qtest_writel(qts, CMU_BASE + 0x830, CMU_BUS);
        qtest_writel(qts, DMA_BASE + 0x10, 0xf);
    }
    qtest_quit(qts);
}

static void test_dma_mtop(void)
{
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, CMU_BASE + 0x410, CMU_BUS);
    qtest_writel(qts, CMU_BASE + 0x81c, CMU_BUS);
    qtest_writel(qts, DMA_BASE + 0x20, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, DMA_BASE + 0x20), ==, BIT(27));
    qtest_writel(qts, DMA_BASE + 0x208, TASK);
    g_assert_cmphex(qtest_readl(qts, DMA_BASE + 0x208), ==, 0);
    qtest_writel(qts, MTOP_BASE + 4, 24000);
    qtest_writel(qts, MTOP_BASE + 8, 1);
    qtest_writel(qts, MTOP_BASE, 1);
    qtest_writel(qts, SRC, 0x11223344);
    qtest_writel(qts, TASK, 0);
    qtest_writel(qts, TASK + 4, SRC);
    qtest_writel(qts, TASK + 8, DST);
    qtest_writel(qts, TASK + 12, 4);
    qtest_writel(qts, TASK + 16, 0);
    qtest_writel(qts, TASK + 20, 0xfffff800);
    qtest_writel(qts, DMA_BASE, BIT(2));
    qtest_writel(qts, DMA_BASE + 0x108, TASK);
    qtest_writel(qts, DMA_BASE + 0x100, 1);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, DST), ==, 0x11223344);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(32)), ==, 1);
    qtest_writel(qts, DMA_BASE + 0x10, 0xf);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(32)), ==, 0);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, MTOP_BASE + 0x320), ==, 4);
    g_assert_cmphex(qtest_readl(qts, MTOP_BASE + 0x324), ==, 24 + 4);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(51)), ==, 1);
    qtest_writel(qts, MTOP_BASE + 0xc, 1);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(51)), ==, 0);
    qtest_quit(qts);
}

static void test_touch(void)
{
    static const uint8_t id[] = { '9', '1', '1', 0 };
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, I2C0_BASE, 0x53);
    g_assert_cmphex(qtest_readl(qts, I2C0_BASE), ==, 0);
    qtest_writel(qts, CMU_BASE + 0x960, CMU_BUS);
    qtest_writel(qts, I2C0_BASE, 0x53);
    qtest_writel(qts, I2C0_BASE + 4, 0x5d);
    qtest_writel(qts, I2C0_BASE + 0x48, 1);
    qtest_writel(qts, I2C_DATA, 0x81);
    qtest_writel(qts, I2C_DATA, 0x40);
    for (unsigned index = 0; index < ARRAY_SIZE(id); index++) {
        qtest_writel(qts, I2C_DATA, BIT(8) |
                     (index == 0 ? BIT(10) : 0) |
                     (index == ARRAY_SIZE(id) - 1 ? BIT(9) : 0));
        g_assert_cmphex(qtest_readb(qts, I2C_DATA), ==, id[index]);
    }
    qtest_writel(qts, GPIOA_BASE + 0x80 + 11 * 4, 0x10001);
    qtest_writel(qts, GPIOA_BASE + 8, BIT(11));
    qtest_qmp_assert_success(qts,
        "{'execute':'input-send-event','arguments':{'events':["
        "{'type':'abs','data':{'axis':'x','value':8192}},"
        "{'type':'abs','data':{'axis':'y','value':16384}},"
        "{'type':'btn','data':{'button':'left','down':true}}]}}");
    g_assert_cmphex(qtest_readl(qts, GPIOA_BASE + 0xc), ==, BIT(11));
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(68)), ==, 1);
    qtest_writel(qts, CMU_BASE + 0x960, BIT(12));
    qtest_writel(qts, CMU_BASE + 0x960, CMU_BUS);
    g_assert_cmphex(qtest_readl(qts, I2C0_BASE + 0x48), ==, 0);
    qtest_quit(qts);
}

static void test_dce(void)
{
    QTestState *qts = qtest_init(MACHINE);

    g_assert_cmphex(qtest_readl(qts, DCE_BASE + 0xffc), ==, 0);
    qtest_writel(qts, CMU_BASE + 0x414, CMU_BUS);
    g_assert_cmphex(qtest_readl(qts, DCE_BASE + 0xffc), ==, 0x100);
    qtest_memwrite(qts, SRC, "123456789", 9);
    qtest_writel(qts, DCE_BASE + 0x004, 3);
    qtest_writel(qts, DCE_BASE + 0x008, 0x07000003);
    qtest_writel(qts, DCE_BASE + 0x010, SRC);
    qtest_writel(qts, DCE_BASE + 0x014, 9);
    qtest_writel(qts, DCE_BASE, 1);
    g_assert_cmphex(qtest_readl(qts, DCE_BASE + 0x00c), ==, 3);
    g_assert_cmphex(qtest_readl(qts, DCE_BASE + 0x040), ==, 0x77d55834);
    g_assert_cmphex(qtest_readl(qts, DCE_BASE + 0x0c0), ==, 0x77d55834);
    g_assert_cmphex(qtest_readl(qts, DCE_BASE + 0x140), ==, 0x6c6a689f);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(31)), ==, 1);
    qtest_writel(qts, DCE_BASE + 0x00c, 1);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(31)), ==, 1);
    qtest_writel(qts, DCE_BASE + 0x00c, 2);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(31)), ==, 0);

    qtest_writel(qts, DCE_BASE + 0x010, SRC + 1);
    qtest_writel(qts, DCE_BASE, 1);
    g_assert_cmphex(qtest_readl(qts, DCE_BASE + 0x00c), ==, BIT(25));
    qtest_writel(qts, DCE_BASE + 0x010, DCE_BASE);
    qtest_writel(qts, DCE_BASE, 1);
    g_assert_cmphex(qtest_readl(qts, DCE_BASE + 0x00c), ==, BIT(25) | BIT(24));
    qtest_writel(qts, DCE_BASE + 0x010, 0x407ffffc);
    qtest_writel(qts, DCE_BASE, 1);
    g_assert_cmphex(qtest_readl(qts, DCE_BASE + 0x00c), ==, 0x07000000);
    g_assert_cmphex(qtest_readl(qts, DCE_BASE + 0x040), ==, 0x77d55834);

    qtest_writel(qts, CMU_BASE + 0x414, BIT(13));
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(31)), ==, 0);
    qtest_writel(qts, CMU_BASE + 0x414, CMU_BUS);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(31)), ==, 1);
    qtest_writel(qts, CMU_BASE + 0x414, BIT(12));
    qtest_writel(qts, CMU_BASE + 0x414, CMU_BUS);
    g_assert_cmphex(qtest_readl(qts, DCE_BASE + 0x00c), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DCE_BASE + 0x0c0), ==, 0);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(31)), ==, 0);
    qtest_quit(qts);
}

static void test_axicfg(void)
{
    QTestState *qts = qtest_init(MACHINE);

    g_assert_cmphex(qtest_readl(qts, AXICFG_BASE + 0xffc), ==, 0x101);
    for (unsigned port = 0; port < 5; port++) {
        uint32_t base = AXICFG_BASE + port * 0x20;
        uint32_t read_priority = (port << 24) | BIT(16);

        qtest_writel(qts, base, UINT32_MAX);
        qtest_writel(qts, base + 0x10, read_priority);
        g_assert_cmphex(qtest_readl(qts, base), ==, 0x0f010003);
        g_assert_cmphex(qtest_readl(qts, base + 0x10), ==, read_priority);
    }
    qtest_writel(qts, AXICFG_BASE + 0xa0, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, AXICFG_BASE + 0xa0), ==, 0);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, AXICFG_BASE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, AXICFG_BASE + 0x90), ==, 0);
    qtest_quit(qts);
}

static void test_ve_clock_reset(void)
{
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, CMU_BASE + 0x800, CMU_BUS);
    qtest_writel(qts, 0x18000164, 1);
    g_assert_cmphex(qtest_readl(qts, 0x18000164), ==, 0);
    qtest_writel(qts, 0x18000164, 0xa1c00001);
    g_assert_cmphex(qtest_readl(qts, 0x18000164), ==, 1);
    g_assert_cmphex(qtest_readl(qts, VE_BASE + 0xfc), ==, 0);
    qtest_writel(qts, CMU_BASE + 0x8c8, CMU_MODULE);
    g_assert_cmphex(qtest_readl(qts, VE_BASE + 0xfc), ==, 0x400);
    qtest_writel(qts, VE_BASE + 0x134, DST);
    g_assert_cmphex(qtest_readl(qts, VE_BASE + 0x134), ==, DST);
    qtest_writel(qts, CMU_BASE + 0x8c8, CMU_MODULE & ~BIT(13));
    qtest_writel(qts, CMU_BASE + 0x8c8, CMU_MODULE);
    g_assert_cmphex(qtest_readl(qts, VE_BASE + 0x134), ==, 0);
    qtest_quit(qts);
}

static void test_ve_png_counter(void)
{
    static const uint8_t deflate[] = {
        0x01, 0x04, 0x00, 0xfb, 0xff, 0x11, 0x22, 0x33, 0x44,
    };
    const uint32_t png = VE_BASE + 0x100;
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, CMU_BASE + 0x8c8, CMU_MODULE);
    qtest_memwrite(qts, SRC, deflate, sizeof(deflate));
    qtest_writel(qts, VE_BASE, 1);
    qtest_writel(qts, VE_BASE + 0x08, 1);
    qtest_writel(qts, VE_BASE + 0x18, 1);
    qtest_writel(qts, png + 0x20, SRC);
    qtest_writel(qts, png + 0x24, SRC + sizeof(deflate) - 1);
    qtest_writel(qts, png + 0x2c, sizeof(deflate) * 8);
    qtest_writel(qts, png + 0x30, DST);
    qtest_writel(qts, png + 0x34, DST + 3);
    qtest_writel(qts, png + 0x08, 1);
    qtest_writel(qts, png + 0x48, BIT(31) | 3);
    g_assert_cmpuint(qtest_readl(qts, VE_BASE + 0xcc0), ==, 0);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, png + 0x04), ==, 1);
    g_assert_cmphex(qtest_readl(qts, DST), ==, 0x44332211);
    g_assert_cmpuint(qtest_readl(qts, png + 0xc0), ==, 240);
    g_assert_cmpuint(qtest_readl(qts, VE_BASE + 0xcc0), ==, 240);
    qtest_writel(qts, png + 0x08, 1);
    g_assert_cmpuint(qtest_readl(qts, VE_BASE + 0xcc0), ==, 0);
    qtest_quit(qts);
}

static void test_pwm_pinmux(void)
{
    const unsigned pe13 = 4 * 32 + 13;
    const unsigned pc7 = 2 * 32 + 7;
    const uint32_t pe13_config = GPIOA_BASE + 0x480 + 13 * 4;
    const uint32_t pc7_config = GPIOA_BASE + 0x280 + 7 * 4;
    QTestState *qts = qtest_init(MACHINE);

    qtest_irq_intercept_out_named(qts, "/machine/soc/gpio", "pin-out");
    qtest_writel(qts, pe13_config, 3);
    qtest_writel(qts, pc7_config, 3);
    qtest_writel(qts, CMU_BASE + 0x990, CMU_MODULE);
    qtest_writel(qts, PWM_BASE + 0x314, 9);
    qtest_writel(qts, PWM_BASE + 0x318, 0xa);
    qtest_writel(qts, PWM_BASE + 0x320, 3);
    qtest_writel(qts, PWM_BASE + 0x328, 2 | (1 << 4));
    qtest_writel(qts, PWM_BASE + 0x414, 9);
    qtest_writel(qts, PWM_BASE + 0x418, 0xa);
    qtest_writel(qts, PWM_BASE + 0x424, 3);
    qtest_writel(qts, PWM_BASE + 0x42c, 2 | (1 << 8));
    qtest_writel(qts, PWM_BASE + 8, 3);
    qtest_writel(qts, PWM_BASE + 4, 3);
    qtest_writel(qts, PWM_BASE, 1);
    g_assert_true(qtest_get_irq(qts, pe13));
    g_assert_true(qtest_get_irq(qts, pc7));
    qtest_clock_step(qts, 150);
    g_assert_false(qtest_get_irq(qts, pe13));
    g_assert_false(qtest_get_irq(qts, pc7));
    qtest_writel(qts, pc7_config, 1);
    qtest_clock_step(qts, 300);
    g_assert_true(qtest_get_irq(qts, pe13));
    g_assert_false(qtest_get_irq(qts, pc7));
    qtest_quit(qts);
}

#ifdef CONFIG_PIXMAN
static void assert_display(QTestState *qts, const char *header,
                           const uint8_t *pixels, size_t count)
{
    g_autofree char *filename = NULL;
    g_autofree char *image = NULL;
    size_t header_len = strlen(header);
    size_t length;
    int fd = g_file_open_tmp("demo68-display-XXXXXX", &filename, NULL);

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    qtest_qmp_assert_success(qts, "{'execute':'screendump',"
                            "'arguments': {'filename': %s}}", filename);
    g_assert_true(g_file_get_contents(filename, &image, &length, NULL));
    g_assert_cmpint(unlink(filename), ==, 0);
    g_assert_cmpuint(length, ==, header_len + count);
    g_assert_cmpmem(image, header_len, header, header_len);
    g_assert_cmpmem(image + header_len, count, pixels, count);
}
#endif

static void test_de_color_correction(void)
{
    const uint32_t size = (1 << 16) | 2;
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, CMU_BASE + 0x8c0, CMU_MODULE);
    qtest_writel(qts, CMU_BASE + 0x880, CMU_MODULE);
    qtest_writel(qts, GPIOA_BASE + 0x480 + 13 * 4, BIT(17) | 1);
    qtest_writel(qts, GPIOA_BASE + 0x404, BIT(13));
    qtest_writel(qts, RGB_BASE, 1);
    g_assert_cmphex(qtest_readl(qts, DE_BASE + 0x010), ==, 0x102);
    g_assert_cmphex(qtest_readl(qts, DE_BASE + 0x00c), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DE_BASE + 0x900), ==, 0x100);
    qtest_writel(qts, DE_BASE + 0x904, 0x100);
    qtest_writel(qts, DE_BASE + 0x90c, -29);
    qtest_writel(qts, DE_BASE + 0x91c, -64);
    qtest_writel(qts, DE_BASE + 0x92c, 40);
    g_assert_cmphex(qtest_readl(qts, DE_BASE + 0x90c), ==, 0x1e3);
    qtest_writel(qts, DE_BASE + 0x940, 0x00005000);
    qtest_writel(qts, DE_BASE + 0x980, 11);
    qtest_writel(qts, DE_BASE + 0x9fc, 0xe1000000);
    qtest_writel(qts, DE_BASE, 6);
    qtest_writel(qts, DE_BASE + 0x100, 0x021ee1);
    qtest_writel(qts, DE_BASE + 0x104, size);
    qtest_writel(qts, DE_BASE + 0x1d4, BIT(3));
    qtest_writel(qts, DE_BASE + 0x008, 1);
    g_assert_cmphex(qtest_readl(qts, DE_BASE + 0x008), ==, 1);
    qtest_writel(qts, DE_BASE + 0x1e0, size);
    qtest_writel(qts, DE_BASE + 0x1d0, 1);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, DE_BASE + 0x008), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DE_BASE + 0x1d8) & BIT(3), ==, BIT(3));
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(59)), ==, 1);

#ifdef CONFIG_PIXMAN
    static const char header[] = "P6\n2 1\n255\n";
    static const uint8_t pixels[] = { 60, 11, 225, 60, 11, 225 };
    static const uint8_t reduced[] = { 57, 8, 231, 57, 8, 231 };

    assert_display(qts, header, pixels, sizeof(pixels));
#endif
    qtest_writel(qts, DE_BASE + 0x1d8, 0);
    qtest_writel(qts, DE_BASE + 0x00c, 0xfffefdfe);
    g_assert_cmphex(qtest_readl(qts, DE_BASE + 0x00c), ==, 0x020102);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(59)), ==, 0);
#ifdef CONFIG_PIXMAN
    assert_display(qts, header, pixels, sizeof(pixels));
#endif
    qtest_writel(qts, DE_BASE + 0x008, 1);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(59)), ==, 1);
#ifdef CONFIG_PIXMAN
    assert_display(qts, header, reduced, sizeof(reduced));
#endif

    qtest_quit(qts);
}

static void test_de_line_compare(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint32_t line_irq = BIT(1);
    const uint32_t line = DE_BASE + 0x1dc;
    const uint32_t status = DE_BASE + 0x1d8;

    qtest_writel(qts, CMU_BASE + 0x8c0, CMU_MODULE);
    g_assert_cmphex(qtest_readl(qts, line), ==, 2 << 16);
    qtest_writel(qts, DE_BASE + 0x1d4, line_irq);
    qtest_writel(qts, DE_BASE + 0x1e0, (100 << 16) | 100);
    qtest_writel(qts, line, 25);
    qtest_writel(qts, DE_BASE + 0x1d0, 1);
    qtest_clock_step(qts, 249999);
    g_assert_cmphex(qtest_readl(qts, status) & line_irq, ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(qtest_readl(qts, status) & (BIT(0) | line_irq), ==,
                    line_irq);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(59)), ==, 1);
    qtest_writel(qts, status, line_irq);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(59)), ==, 0);

    qtest_writel(qts, line, 20);
    qtest_clock_step(qts, 949999);
    g_assert_cmphex(qtest_readl(qts, status) & (BIT(0) | line_irq), ==, BIT(0));
    qtest_clock_step(qts, 1);
    g_assert_cmphex(qtest_readl(qts, status) & line_irq, ==, line_irq);
    qtest_writel(qts, status, line_irq);
    qtest_writel(qts, line, 100);
    qtest_clock_step(qts, 2000000);
    g_assert_cmphex(qtest_readl(qts, status) & line_irq, ==, 0);

    qtest_writel(qts, DE_BASE + 0x1d0, 0);
    qtest_writel(qts, line, 0);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, status) & line_irq, ==, 0);
    qtest_writel(qts, DE_BASE + 0x1d0, 1);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(qtest_readl(qts, status) & line_irq, ==, line_irq);
    qtest_quit(qts);
}

static void test_watchdog(void)
{
    QTestState *qts = qtest_init(MACHINE);
    QTestState *target = qtest_init(MACHINE " -incoming defer");
    const uint32_t clock = CMU_BASE + 0x20c;
    const uint32_t count = WDT_BASE + 4;
    const uint32_t reset_threshold = WDT_BASE + 0x48;
    const uint32_t lock = BIT(28);
    const int64_t tick = 31250;

    g_assert_cmphex(qtest_readl(qts, WRI_BASE), ==, 1);
    qtest_writel(qts, WRI_BASE, 1);
    qtest_writel(qts, WRI_BASE + 0x100, 0x12345678);
    g_assert_cmphex(qtest_readb(qts, WRI_BASE + 0x100), ==, 0x78);

    g_assert_cmphex(qtest_readl(qts, clock), ==, 0);
    qtest_writel(qts, reset_threshold, 7);
    g_assert_cmphex(qtest_readl(qts, WDT_BASE + 0xffc), ==, 0);
    qtest_writel(qts, clock, CMU_BUS);
    g_assert_cmphex(qtest_readl(qts, WDT_BASE + 0xffc), ==, 0x100);
    g_assert_cmpuint(qtest_readl(qts, reset_threshold), ==, 320000);
    qtest_writel(qts, WDT_BASE, 1);
    qtest_clock_step(qts, 8 * tick);
    g_assert_cmpuint(qtest_readl(qts, count), ==, 0);

    qtest_writel(qts, clock, CMU_MODULE);
    qtest_clock_step(qts, 2 * tick);
    qtest_writel(qts, clock, CMU_MODULE & ~BIT(12));
    qtest_clock_step(qts, tick);
    g_assert_cmpuint(qtest_readl(qts, count), ==, 0);
    qtest_writel(qts, clock, CMU_BUS);
    qtest_clock_step(qts, 8 * tick);
    g_assert_cmpuint(qtest_readl(qts, count), ==, 3);

    qtest_writel(qts, clock, BIT(12));
    qtest_writel(qts, clock, CMU_MODULE | lock);
    g_assert_cmphex(qtest_readl(qts, WDT_BASE), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, count), ==, 0);
    qtest_writel(qts, clock, CMU_BUS);
    g_assert_cmphex(qtest_readl(qts, clock), ==, CMU_MODULE | lock);

    qtest_writel(qts, WDT_BASE + 0x44, 5);
    qtest_writel(qts, reset_threshold, 7);
    qtest_writel(qts, WDT_BASE + 8, 1);
    qtest_writel(qts, WDT_BASE, 1);
    qtest_clock_set(target, qtest_clock_step(qts, 4 * tick + tick / 2));
    artinchip_migrate(qts, target);
    qtest_quit(qts);
    qts = target;

    g_assert_cmphex(qtest_readl(qts, clock), ==, CMU_MODULE | lock);
    g_assert_cmpuint(qtest_readl(qts, count), ==, 4);
    qtest_clock_step(qts, tick + tick / 2 - 1);
    g_assert_cmpuint(qtest_readb(qts, CLIC_IP(64)), ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmpuint(qtest_readb(qts, CLIC_IP(64)), ==, 1);
    qtest_writel(qts, WDT_BASE + 0xc, 1);
    g_assert_cmpuint(qtest_readb(qts, CLIC_IP(64)), ==, 0);
    qtest_clock_step(qts, 2 * tick);
    qtest_qmp_eventwait(qts, "WATCHDOG");
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(qtest_readl(qts, clock), ==, 0);
    g_assert_cmphex(qtest_readl(qts, WRI_BASE), ==, BIT(10));
    g_assert_cmphex(qtest_readl(qts, WRI_BASE + 0x100), ==, 0x12345678);
    qtest_quit(qts);
}

static void test_tsen(void)
{
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, CMU_BASE + 0x9ac, CMU_BUS);
    g_assert_cmphex(qtest_readl(qts, TSEN_BASE + 0xffc), ==, 0x200);
    g_assert_cmphex(qtest_readl(qts, TSEN_BASE), ==, 0x2f30);
    g_assert_cmphex(qtest_readl(qts, TSEN_BASE + 0x100), ==, 0xc2f00);
    qtest_writel(qts, TSEN_BASE, BIT(16) | 1);
    qtest_writel(qts, TSEN_BASE + 4, 3);
    g_assert_cmphex(qtest_readl(qts, TSEN_BASE + 4), ==, 1);
    qtest_writel(qts, TSEN_BASE + 0x120, 1);
    g_assert_cmphex(qtest_readl(qts, TSEN_BASE + 0x120), ==, 0);
    qtest_writel(qts, TSEN_BASE + 0x110, 1);
    qtest_writel(qts, TSEN_BASE + 0x100, 1);
    g_assert_cmphex(qtest_readl(qts, TSEN_BASE + 0x100), ==, 0xc0005);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, TSEN_BASE + 0x100), ==, 0xc0000);
    g_assert_cmpuint(qtest_readl(qts, TSEN_BASE + 0x10c), ==, 1930);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(94)), ==, 1);
    qtest_writel(qts, TSEN_BASE + 0x110, BIT(16));
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(94)), ==, 0);

    qtest_writel(qts, TSEN_BASE + 0x104, 0);
    qtest_writel(qts, TSEN_BASE + 0x11c, BIT(31) | 1900);
    qtest_writel(qts, TSEN_BASE + 0x110, 0x5000);
    qtest_writel(qts, TSEN_BASE + 0x100, 2);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, TSEN_BASE + 0x110) & BIT(28), ==, BIT(28));
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(94)), ==, 1);
    qtest_writel(qts, CMU_BASE + 0x9ac, BIT(12));
    qtest_writel(qts, CMU_BASE + 0x9ac, CMU_BUS);
    g_assert_cmphex(qtest_readl(qts, TSEN_BASE + 0x11c), ==, 0);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(94)), ==, 0);
    qtest_quit(qts);
}

static void test_tsen_reset_reason(void)
{
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, CMU_BASE + 0x9ac, CMU_BUS);
    qtest_writel(qts, TSEN_BASE, BIT(16) | 1);
    qtest_writel(qts, TSEN_BASE + 0x104, 0);
    qtest_writel(qts, TSEN_BASE + 0x11c, BIT(31) | 1930);
    qtest_writel(qts, TSEN_BASE + 0x110, 0xa000);
    qtest_writel(qts, TSEN_BASE + 0x100, 2);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, WRI_BASE), ==, BIT(0));

    qtest_writel(qts, TSEN_BASE + 0x11c, BIT(31) | 1929);
    qtest_clock_step(qts, 1000);
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(qtest_readl(qts, WRI_BASE), ==, BIT(11) | BIT(0));
    qtest_writel(qts, WRI_BASE, BIT(11));
    g_assert_cmphex(qtest_readl(qts, WRI_BASE), ==, BIT(0));
    qtest_quit(qts);
}

static void test_cir(void)
{
    const char *gpio = "/machine/soc/gpio";
    const unsigned pc6 = 2 * 32 + 6;
    const unsigned pc7 = 2 * 32 + 7;
    QTestState *qts = qtest_init(MACHINE);

    g_assert_cmphex(qtest_readl(qts, CIR_BASE + 0xffc), ==, 0);
    qtest_writel(qts, CMU_BASE + 0x9b0, CMU_BUS);
    g_assert_cmphex(qtest_readl(qts, CIR_BASE + 0xffc), ==, 0x101);
    qtest_irq_intercept_out_named(qts, gpio, "pin-out");
    qtest_writel(qts, GPIOA_BASE + 0x280 + 6 * 4, 8);
    qtest_writel(qts, GPIOA_BASE + 0x280 + 7 * 4, 8);
    qtest_set_irq_in(qts, gpio, "pin-in", pc6, 1);
    qtest_writel(qts, CIR_BASE + 8, (2 << 8) | 0x66);
    qtest_writel(qts, CIR_BASE + 0x14, 23);
    qtest_writel(qts, CIR_BASE + 0x18, (4 << 16) | 32);
    qtest_writel(qts, CIR_BASE + 0x1c, 2);
    qtest_writel(qts, CIR_BASE, 1);
    qtest_set_irq_in(qts, gpio, "pin-in", pc6, 0);
    qtest_clock_step(qts, 10000);
    qtest_set_irq_in(qts, gpio, "pin-in", pc6, 1);
    g_assert_cmphex(qtest_readl(qts, CIR_BASE + 0x10), ==, BIT(11));
    qtest_clock_step(qts, 33000);
    g_assert_cmphex(qtest_readl(qts, CIR_BASE + 4), ==, 6);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(95)), ==, 1);
    g_assert_cmphex(qtest_readl(qts, CIR_BASE + 0x10), ==, 1);
    g_assert_cmphex(qtest_readl(qts, CIR_BASE + 0x30), ==, 10);
    g_assert_cmphex(qtest_readl(qts, CIR_BASE + 0x30), ==, 0xa0);
    qtest_writel(qts, CIR_BASE + 4, 6);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(95)), ==, 0);

    qtest_writel(qts, CIR_BASE + 0x2c, (11 << 16) | 11);
    qtest_writel(qts, CIR_BASE + 0x80, 0x85);
    qtest_writel(qts, CIR_BASE + 0x80, 3);
    qtest_writel(qts, CIR_BASE, BIT(8) | 2);
    g_assert_true(qtest_get_irq(qts, pc7));
    qtest_clock_step(qts, 600);
    g_assert_false(qtest_get_irq(qts, pc7));
    qtest_clock_step(qts, 500);
    g_assert_true(qtest_get_irq(qts, pc7));
    qtest_clock_step(qts, 4400);
    g_assert_false(qtest_get_irq(qts, pc7));
    qtest_clock_step(qts, 3000);
    g_assert_cmphex(qtest_readl(qts, CIR_BASE + 4) & BIT(5), ==, BIT(5));
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(95)), ==, 1);
    g_assert_cmphex(qtest_readl(qts, CIR_BASE), ==, 2);

    qtest_writel(qts, CIR_BASE + 4, 0x77);
    qtest_writel(qts, CIR_BASE + 0x20, BIT(2) | BIT(1));
    qtest_writel(qts, CIR_BASE + 0x24, 4);
    qtest_writel(qts, CIR_BASE + 0x80, 0x82);
    qtest_writel(qts, CIR_BASE + 0x80, 2);
    qtest_writel(qts, CIR_BASE, BIT(8) | 2);
    g_assert_true(qtest_get_irq(qts, pc7));
    qtest_clock_step(qts, 5000);
    g_assert_false(qtest_get_irq(qts, pc7));
    qtest_clock_step(qts, 4000);
    g_assert_true(qtest_get_irq(qts, pc7));
    qtest_writel(qts, CIR_BASE, BIT(9) | 2);
    qtest_clock_step(qts, 5000);
    g_assert_false(qtest_get_irq(qts, pc7));
    g_assert_cmphex(qtest_readl(qts, CIR_BASE), ==, 2);
    g_assert_cmphex(qtest_readl(qts, CIR_BASE + 4), ==, BIT(5));

    qtest_writel(qts, CMU_BASE + 0x9b0, BIT(12));
    qtest_writel(qts, CMU_BASE + 0x9b0, CMU_BUS);
    g_assert_cmphex(qtest_readl(qts, CIR_BASE + 0xc), ==, 0x17f);
    g_assert_cmphex(qtest_readl(qts, CIR_BASE + 4), ==, 0);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(95)), ==, 0);
    qtest_quit(qts);
}

static void test_cir_rx_filter(void)
{
    const char *gpio = "/machine/soc/gpio";
    const unsigned pc6 = 2 * 32 + 6;
    QTestState *qts = qtest_init(MACHINE);
    QTestState *target = qtest_init(MACHINE " -incoming defer");

    qtest_writel(qts, CMU_BASE + 0x9b0, CMU_BUS);
    qtest_writel(qts, GPIOA_BASE + 0x280 + 6 * 4, 8);
    qtest_set_irq_in(qts, gpio, "pin-in", pc6, 1);
    qtest_writel(qts, CIR_BASE + 0x14, 23);
    qtest_writel(qts, CIR_BASE + 0x18, (4 << 16) | 32);
    qtest_writel(qts, CIR_BASE + 0x1c, (47 << 16) | 2);
    qtest_writel(qts, CIR_BASE, 1);
    qtest_set_irq_in(qts, gpio, "pin-in", pc6, 0);
    qtest_clock_step(qts, 1000);
    qtest_set_irq_in(qts, gpio, "pin-in", pc6, 1);
    qtest_clock_step(qts, 40000);
    g_assert_cmphex(qtest_readl(qts, CIR_BASE + 4), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CIR_BASE + 0x10), ==, BIT(8));

    qtest_set_irq_in(qts, gpio, "pin-in", pc6, 0);
    qtest_clock_set(target, qtest_clock_step(qts, 1000));
    artinchip_migrate(qts, target);
    qtest_quit(qts);
    qts = target;

    qtest_clock_step(qts, 6000);
    g_assert_cmphex(qtest_readl(qts, CIR_BASE + 0x10), ==, BIT(11) | BIT(8));
    qtest_set_irq_in(qts, gpio, "pin-in", pc6, 1);
    qtest_clock_step(qts, 1000);
    qtest_set_irq_in(qts, gpio, "pin-in", pc6, 0);
    qtest_clock_step(qts, 2000);
    qtest_set_irq_in(qts, gpio, "pin-in", pc6, 1);
    qtest_clock_step(qts, 35000);
    g_assert_cmphex(qtest_readl(qts, CIR_BASE + 0x10), ==, 1);
    g_assert_cmphex(qtest_readl(qts, CIR_BASE + 0x30), ==, 10);
    g_assert_cmphex(qtest_readl(qts, CIR_BASE + 0x30), ==, 0xa0);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(95)), ==, 1);
    qtest_writel(qts, CIR_BASE + 4, 6);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(95)), ==, 0);
    qtest_quit(qts);
}

static void qspi_pio_transfer(QTestState *qts, uint32_t base,
                              const uint8_t *tx, unsigned tx_len,
                              uint8_t *rx, unsigned rx_len)
{
    qtest_writel(qts, base + 0x14, BIT(12));
    qtest_writel(qts, base + 0x30, tx_len + rx_len);
    qtest_writel(qts, base + 0x34, tx_len);
    for (unsigned index = 0; index < tx_len; index++) {
        qtest_writeb(qts, base + 0x200, tx[index]);
    }
    qtest_writel(qts, base + 0x08, BIT(31) | BIT(8) | BIT(2));
    g_assert_cmphex(qtest_readl(qts, base + 0x14) & BIT(12), ==, BIT(12));
    for (unsigned index = 0; index < rx_len; index++) {
        rx[index] = qtest_readb(qts, base + 0x300);
    }
}

static void test_qspi_nor_sfdp(void)
{
    static const uint8_t read_id[] = { 0x9f };
    static const uint8_t expected_id[] = { 0x5e, 0x40, 0x18 };
    static const uint8_t read_header[] = { 0x5a, 0, 0, 0, 0 };
    static const uint8_t expected_header[] = {
        'S', 'F', 'D', 'P', 6, 1, 0, 0xff,
        0, 6, 1, 16, 0x30, 0, 0, 0xff,
    };
    static const uint8_t read_bfpt[] = { 0x5a, 0, 0, 0x30, 0 };
    static const uint8_t density[] = { 0xff, 0xff, 0xff, 0x07 };
    static const uint8_t erase_types[] = {
        12, 0x20, 15, 0x52, 16, 0xd8, 0, 0xff,
    };
    static const uint8_t write_enable[] = { 0x06 };
    static const uint8_t set_qe[] = { 0x31, 0x02 };
    static const uint8_t read_sr2[] = { 0x35 };
    static const uint8_t reset_enable[] = { 0x66 };
    static const uint8_t reset_memory[] = { 0x99 };
    uint8_t result[36];
    QTestState *qts = qtest_init(MACHINE " -device zb25vq128a,bus=qspi0");

    qtest_writel(qts, CMU_BASE + 0x460, CMU_MODULE);
    qtest_writel(qts, QSPI0_BASE + 0x04, 0x83);
    qspi_pio_transfer(qts, QSPI0_BASE, read_id, sizeof(read_id),
                      result, sizeof(expected_id));
    g_assert_cmpmem(result, sizeof(expected_id), expected_id,
                    sizeof(expected_id));
    qspi_pio_transfer(qts, QSPI0_BASE, read_header, sizeof(read_header),
                      result, sizeof(expected_header));
    g_assert_cmpmem(result, sizeof(expected_header), expected_header,
                    sizeof(expected_header));
    qspi_pio_transfer(qts, QSPI0_BASE, read_bfpt, sizeof(read_bfpt),
                      result, sizeof(result));
    g_assert_cmpmem(result + 4, sizeof(density), density, sizeof(density));
    g_assert_cmpmem(result + 28, sizeof(erase_types), erase_types,
                    sizeof(erase_types));

    qspi_pio_transfer(qts, QSPI0_BASE, read_sr2, sizeof(read_sr2), result, 1);
    g_assert_cmphex(result[0], ==, 0);
    qspi_pio_transfer(qts, QSPI0_BASE, write_enable, sizeof(write_enable),
                      NULL, 0);
    qspi_pio_transfer(qts, QSPI0_BASE, set_qe, sizeof(set_qe), NULL, 0);
    qspi_pio_transfer(qts, QSPI0_BASE, read_sr2, sizeof(read_sr2), result, 1);
    g_assert_cmphex(result[0], ==, 2);
    qspi_pio_transfer(qts, QSPI0_BASE, reset_enable, sizeof(reset_enable),
                      NULL, 0);
    qspi_pio_transfer(qts, QSPI0_BASE, reset_memory, sizeof(reset_memory),
                      NULL, 0);
    qspi_pio_transfer(qts, QSPI0_BASE, read_sr2, sizeof(read_sr2), result, 1);
    g_assert_cmphex(result[0], ==, 2);
    qtest_quit(qts);
}

static void test_spienc(void)
{
    static const uint8_t sdk_ciphertext[] = {
        0xec, 0x3b, 0xd6, 0xc6, 0x2b, 0x33, 0x12, 0x49,
        0xe4, 0x6b, 0x85, 0x7b, 0xda, 0xab, 0x6e, 0xee,
        0xbf, 0x8e, 0x66, 0x75, 0x62, 0xf6, 0x0d, 0x8e,
        0x1f, 0x6b, 0x7d, 0xf5, 0x89, 0x50, 0x87, 0xa5,
        0x20, 0xec, 0xc0, 0xd1, 0x93,
    };
    static const uint8_t plaintext[sizeof(sdk_ciphertext)];
    static const uint8_t write_enable[] = { 0x06 };
    static const uint8_t read[] = { 0x03, 0x00, 0x12, 0x03 };
    static const uint8_t erased[] = { 0x03, 0x00, 0x13, 0x03 };
    uint8_t program[sizeof(read) + sizeof(plaintext)] = {
        0x02, 0x00, 0x12, 0x03,
    };
    uint8_t result[sizeof(plaintext)];
    QTestState *qts = qtest_init(MACHINE ",spienc-key-secret=spikey"
        " -object secret,id=spikey,format=base64,"
        "data=AAECAwQFBgcICQoLDA0ODxAREhMUFRYX"
        " -device w25q128,bus=qspi0 -device w25q128,bus=qspi1");

    g_assert_cmphex(qtest_readl(qts, SPIENC_BASE + 0xffc), ==, 0);
    qtest_writel(qts, CMU_BASE + 0x810, CMU_BUS);
    g_assert_cmphex(qtest_readl(qts, SPIENC_BASE + 0xffc), ==, 0x101);
    qtest_writel(qts, CMU_BASE + 0x460, CMU_MODULE);
    qtest_writel(qts, CMU_BASE + 0x464, CMU_MODULE);
    qtest_writel(qts, QSPI0_BASE + 4, 7);
    qtest_writel(qts, QSPI1_BASE + 4, 3);
    qtest_writel(qts, QSPI0_BASE + 0x54, 0x03000000);
    qtest_writel(qts, SPIENC_BASE + 0x04, 0x3f);
    qtest_writel(qts, SPIENC_BASE + 0x14, 0x1203);
    qtest_writel(qts, SPIENC_BASE + 0x18, 0x12345678);
    qtest_writel(qts, SPIENC_BASE + 0x1c, sizeof(read));
    qtest_writel(qts, SPIENC_BASE + 0x20, sizeof(plaintext));
    qspi_pio_transfer(qts, QSPI0_BASE, write_enable,
                      sizeof(write_enable), NULL, 0);
    qtest_writel(qts, SPIENC_BASE, BIT(12) | 1);
    g_assert_cmphex(qtest_readl(qts, SPIENC_BASE + 0x08), ==, 0);
    qtest_writel(qts, CMU_BASE + 0x810, CMU_MODULE);
    g_assert_cmphex(qtest_readl(qts, SPIENC_BASE + 0x08), ==, 1);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(41)), ==, 1);
    qtest_writel(qts, SPIENC_BASE + 0x08, 1);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(41)), ==, 0);
    qspi_pio_transfer(qts, QSPI1_BASE, read, sizeof(read), result,
                      sizeof(result));
    g_assert_cmphex(result[0], ==, 0xff);
    g_assert_cmphex(qtest_readl(qts, SPIENC_BASE + 0x10), ==, 0);
    qspi_pio_transfer(qts, QSPI0_BASE, program, sizeof(program), NULL, 0);
    g_assert_cmphex(qtest_readl(qts, SPIENC_BASE + 0x08), ==, BIT(1));
    g_assert_cmpuint(qtest_readl(qts, SPIENC_BASE + 0x0c), ==, sizeof(result));
    g_assert_cmpuint(qtest_readl(qts, SPIENC_BASE + 0x10), ==, sizeof(program));

    qtest_writel(qts, SPIENC_BASE, 0);
    for (unsigned index = 0; index < sizeof(result); index++) {
        result[index] = qtest_readb(qts, NOR_XIP_BASE + 0x1203 + index);
    }
    g_assert_cmpmem(result, sizeof(result), sdk_ciphertext,
                    sizeof(sdk_ciphertext));

    qtest_writel(qts, SPIENC_BASE, BIT(12) | 1);
    qspi_pio_transfer(qts, QSPI0_BASE, read, sizeof(read), result,
                      sizeof(result));
    g_assert_cmpmem(result, sizeof(result), plaintext, sizeof(plaintext));

    qtest_writel(qts, SPIENC_BASE, BIT(16));
    qtest_writel(qts, SPIENC_BASE + 0x14, 0);
    qtest_writel(qts, SPIENC_BASE + 0x20, 0);
    g_assert_cmphex(qtest_readl(qts, NOR_XIP_BASE + 0x120c), ==, 0);
    g_assert_cmphex(qtest_readq(qts, NOR_XIP_BASE + 0x1210), ==, 0);

    qtest_writel(qts, SPIENC_BASE, 0);
    qspi_pio_transfer(qts, QSPI1_BASE, write_enable,
                      sizeof(write_enable), NULL, 0);
    qtest_writel(qts, SPIENC_BASE + 0x14, 0x1203);
    qtest_writel(qts, SPIENC_BASE + 0x20, sizeof(result));
    qtest_writel(qts, SPIENC_BASE, BIT(13) | 1);
    qspi_pio_transfer(qts, QSPI1_BASE, program, sizeof(program), NULL, 0);
    qtest_writel(qts, SPIENC_BASE, 0);
    qspi_pio_transfer(qts, QSPI1_BASE, read, sizeof(read), result,
                      sizeof(result));
    g_assert_cmpmem(result, sizeof(result), sdk_ciphertext,
                    sizeof(sdk_ciphertext));

    qtest_writel(qts, SPIENC_BASE, 0);
    qtest_writel(qts, SPIENC_BASE + 0x08, 0x3f);
    qtest_writel(qts, SPIENC_BASE + 0x14, 0x1303);
    qtest_writel(qts, SPIENC_BASE + 0x20, sizeof(result));
    qtest_writel(qts, SPIENC_BASE, BIT(12) | 1);
    qspi_pio_transfer(qts, QSPI0_BASE, erased, sizeof(erased), result,
                      sizeof(result));
    g_assert_cmphex(qtest_readl(qts, SPIENC_BASE + 0x08), ==, 0xf);

    qtest_writel(qts, CMU_BASE + 0x810, BIT(12));
    qtest_writel(qts, CMU_BASE + 0x810, CMU_MODULE);
    g_assert_cmphex(qtest_readl(qts, SPIENC_BASE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SPIENC_BASE + 0x08), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SPIENC_BASE + 0x0c), ==, 0);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(41)), ==, 0);
    qtest_quit(qts);
}

static void test_uart_rs485(void)
{
    QTestState *qts = qtest_init(MACHINE " -serial null");

    qtest_writel(qts, CMU_BASE + 0x840, CMU_MODULE);
    g_assert_cmphex(qtest_readl(qts, UART0_BASE + 0xb8), ==, 0xff);
    g_assert_cmphex(qtest_readl(qts, UART0_BASE + 0xc0), ==, 0x80);
    qtest_writel(qts, UART0_BASE + 0xb8, 0x1234);
    qtest_writeb(qts, UART0_BASE + 0xc0, 0x7d);
    qtest_writel(qts, UART0_BASE + 0xc4, 0x1ab);
    qtest_writel(qts, UART0_BASE + 0xc8, 0xff);
    qtest_writel(qts, UART0_BASE + 0xcc, 0x132);
    g_assert_cmphex(qtest_readl(qts, UART0_BASE + 0xb8), ==, 0x34);
    g_assert_cmphex(qtest_readl(qts, UART0_BASE + 0xc0), ==, 0x0d);
    g_assert_cmphex(qtest_readl(qts, UART0_BASE + 0xc4), ==, 0xab);
    g_assert_cmphex(qtest_readl(qts, UART0_BASE + 0xc8), ==, 0x80);
    g_assert_cmphex(qtest_readl(qts, UART0_BASE + 0xcc), ==, 0x32);

    qtest_writel(qts, UART0_BASE + 0x08, 1);
    qtest_writel(qts, UART0_BASE + 0xa4, 1);
    qtest_writeb(qts, UART0_BASE, 'A');
    g_assert_cmphex(qtest_readl(qts, UART0_BASE + 0xc8), ==, 0xc0);
    qtest_writel(qts, UART0_BASE + 0xa4, 0);
    g_assert_cmphex(qtest_readl(qts, UART0_BASE + 0xc8), ==, 0x80);

    qtest_writel(qts, CMU_BASE + 0x840, BIT(12));
    qtest_writel(qts, CMU_BASE + 0x840, CMU_MODULE);
    g_assert_cmphex(qtest_readl(qts, UART0_BASE + 0xb8), ==, 0xff);
    g_assert_cmphex(qtest_readl(qts, UART0_BASE + 0xc0), ==, 0x80);
    g_assert_cmphex(qtest_readl(qts, UART0_BASE + 0xc4), ==, 0);
    g_assert_cmphex(qtest_readl(qts, UART0_BASE + 0xc8), ==, 0);
    g_assert_cmphex(qtest_readl(qts, UART0_BASE + 0xcc), ==, 0);
    qtest_quit(qts);
}

static void test_qspi_bit_mode(void)
{
    QTestState *qts = qtest_init(MACHINE
        " -device w25q128,bus=qspi0 -device w25q128,bus=qspi1");
    const uint32_t bases[] = { QSPI0_BASE, QSPI1_BASE };

    for (unsigned index = 0; index < G_N_ELEMENTS(bases); index++) {
        uint32_t base = bases[index];

        qtest_writel(qts, CMU_BASE + 0x460 + index * 4, CMU_MODULE);
        qtest_writel(qts, base + 0x04, 0x83);
        qtest_writel(qts, base + 0x48, 0x9f);
        qtest_writel(qts, base + 0x40, BIT(31) | (24 << 16) | (8 << 8) |
                                      BIT(5) | 3);
        g_assert_cmphex(qtest_readl(qts, base + 0x40) & (BIT(31) | BIT(25)),
                        ==, BIT(25));
        g_assert_cmphex(qtest_readl(qts, base + 0x4c), ==, 0x1840ef);
    }
    qtest_quit(qts);
}

static void test_qspi1_idma(void)
{
    QTestState *qts = qtest_init(MACHINE " -device w25q128,bus=qspi1");
    const uint32_t enable = BIT(3) | BIT(4);
    const uint32_t finished = BIT(23) | BIT(22) | BIT(12);
    const uint8_t expected[] = { 0xef, 0x40, 0x18 };
    uint8_t result[sizeof(expected)];

    qtest_writel(qts, CMU_BASE + 0x460, CMU_MODULE);
    qtest_writel(qts, QSPI0_BASE + 0x04, 0x83 | enable);
    g_assert_cmphex(qtest_readl(qts, QSPI0_BASE + 0x04), ==, 0x83);
    qtest_writel(qts, QSPI0_BASE + 0x8c, 1);
    g_assert_cmphex(qtest_readl(qts, QSPI0_BASE + 0x8c), ==, 0);

    qtest_writel(qts, CMU_BASE + 0x464, CMU_MODULE);
    qtest_writel(qts, QSPI1_BASE + 0x04, 0x83 | enable);
    qtest_writeb(qts, SRC, 0x9f);
    qtest_writel(qts, QSPI1_BASE + 0x8c, 1);
    qtest_writel(qts, QSPI1_BASE + 0x90, sizeof(expected));
    qtest_writel(qts, QSPI1_BASE + 0x94, SRC);
    qtest_writel(qts, QSPI1_BASE + 0x98, DST);
    qtest_writel(qts, QSPI1_BASE + 0x10, finished);
    qtest_writel(qts, QSPI1_BASE + 0x30, 1 + sizeof(expected));
    qtest_writel(qts, QSPI1_BASE + 0x34, 1);
    qtest_writel(qts, QSPI1_BASE + 0x08, 0x80000104);
    qtest_memread(qts, DST, result, sizeof(result));
    g_assert_cmpmem(result, sizeof(result), expected, sizeof(expected));
    g_assert_cmphex(qtest_readl(qts, QSPI1_BASE + 0x14) & finished, ==,
                    finished);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(45)), ==, 1);
    qtest_writel(qts, QSPI1_BASE + 0x14, finished);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(45)), ==, 0);
    qtest_quit(qts);
}

static void test_xspi_dma(void)
{
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, CMU_BASE + 0x410, CMU_BUS);
    qtest_writel(qts, CMU_BASE + 0x45c, CMU_MODULE);
    g_assert_cmphex(qtest_readl(qts, XSPI_BASE + 0x28), ==, 0x00400001);
    qtest_writel(qts, DMA_BASE, BIT(2));
    qtest_writel(qts, SRC, 0x00005aa5);
    qtest_writel(qts, TASK, BIT(24) | (24 << 16));
    qtest_writel(qts, TASK + 4, SRC);
    qtest_writel(qts, TASK + 8, XSPI_BASE + 0x200);
    qtest_writel(qts, TASK + 12, 2);
    qtest_writel(qts, TASK + 16, 0);
    qtest_writel(qts, TASK + 20, 0xfffff800);
    qtest_writel(qts, DMA_BASE + 0x128, BIT(3));
    qtest_writel(qts, DMA_BASE + 0x108, TASK);
    qtest_writel(qts, DMA_BASE + 0x100, 1);
    qtest_writel(qts, XSPI_BASE + 0x28, BIT(24) | BIT(16));
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, XSPI_BASE + 0x2c), ==, 0);
    qtest_writel(qts, XSPI_BASE, 1);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, XSPI_BASE + 0x2c), ==, BIT(16));
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(32)), ==, 0);
    qtest_writel(qts, XSPI_BASE + 0x28, BIT(24) | (2 << 16));
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, XSPI_BASE + 0x2c), ==, 2 << 16);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(32)), ==, 1);

    qtest_writel(qts, XSPI_BASE + 0x34, 2);
    qtest_writel(qts, XSPI_BASE + 0x100, 0x04c01001);
    qtest_writel(qts, XSPI_BASE + 0x30, 0);
    g_assert_cmphex(qtest_readl(qts, XSPI_BASE + 0x2c), ==, 0);
    qtest_writel(qts, XSPI_BASE + 0x100, 0x04401401);
    qtest_writel(qts, XSPI_BASE + 0x30, 0);
    g_assert_cmphex(qtest_readl(qts, XSPI_BASE + 0x2c), ==, 2);

    qtest_writel(qts, DMA_BASE + 0x10, 0xf);
    qtest_writel(qts, DST, 0);
    qtest_writel(qts, TASK, BIT(8) | 24);
    qtest_writel(qts, TASK + 4, XSPI_BASE + 0x300);
    qtest_writel(qts, TASK + 8, DST);
    qtest_writel(qts, DMA_BASE + 0x128, BIT(2));
    qtest_writel(qts, DMA_BASE + 0x108, TASK);
    qtest_writel(qts, DMA_BASE + 0x100, 1);
    qtest_writel(qts, XSPI_BASE + 0x28, BIT(8) | 1);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readw(qts, DST), ==, 0x00a5);
    g_assert_cmphex(qtest_readl(qts, XSPI_BASE + 0x2c), ==, 1);
    qtest_writel(qts, XSPI_BASE + 0x28, BIT(8));
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readw(qts, DST), ==, 0x5aa5);
    g_assert_cmphex(qtest_readl(qts, XSPI_BASE + 0x2c), ==, 0);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(32)), ==, 1);
    qtest_quit(qts);
}

static void test_xspi_psram(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint32_t opi = BIT(5) | BIT(0);
    const uint32_t both_done = BIT(13) | BIT(12);
    const uint32_t write_command = 0x47804f18;
    const uint32_t read_command = 0x47004f18;

    qtest_writel(qts, CMU_BASE + 0x45c, CMU_MODULE);
    qtest_writel(qts, XSPI_BASE, opi | BIT(6));
    qtest_writel(qts, XSPI_BASE + 0x20, both_done | BIT(11));
    qtest_writel(qts, XSPI_BASE + 0x34, (DST - 0x40000000) / 2);
    qtest_writel(qts, XSPI_BASE + 0x100, write_command);
    qtest_writel(qts, XSPI_BASE + 0x104, 0x43025303);

    qtest_writew(qts, XSPI_BASE + 0x200, 0x4567);
    qtest_writel(qts, XSPI_BASE + 0x30, 0);
    g_assert_cmphex(qtest_readl(qts, XSPI_BASE + 0x24), ==, BIT(11));
    g_assert_cmphex(qtest_readl(qts, XSPI_BASE + 0x2c), ==, 2 << 16);
    g_assert_cmphex(qtest_readl(qts, DST), ==, 0);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(49)), ==, 1);
    qtest_writel(qts, XSPI_BASE + 0x24, BIT(11));
    qtest_writew(qts, XSPI_BASE + 0x200, 0x0123);
    qtest_writel(qts, XSPI_BASE + 0x30, 0);
    g_assert_cmphex(qtest_readl(qts, DST), ==, 0x01234567);
    g_assert_cmphex(qtest_readl(qts, XSPI_BASE + 0x24), ==, both_done);
    qtest_writel(qts, XSPI_BASE + 0x24, both_done);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(49)), ==, 0);

    qtest_writel(qts, XSPI_BASE, opi);
    qtest_writel(qts, XSPI_BASE + 0x08, BIT(4));
    qtest_writel(qts, XSPI_BASE + 0x104, 0x43025301);
    qtest_writew(qts, XSPI_BASE + 0x200, 0xefcd);
    qtest_writel(qts, XSPI_BASE + 0x30, 0);
    g_assert_cmphex(qtest_readl(qts, DST), ==, 0xef23cd67);
    g_assert_cmphex(qtest_readl(qts, XSPI_BASE + 0x24), ==, BIT(13));
    qtest_writel(qts, XSPI_BASE + 0x24, both_done);

    qtest_writel(qts, XSPI_BASE + 0x08, 0);
    qtest_writel(qts, XSPI_BASE + 0x110, read_command);
    qtest_writel(qts, XSPI_BASE + 0x114, 0x43065701);
    qtest_writel(qts, XSPI_BASE + 0x30, 1);
    g_assert_cmphex(qtest_readw(qts, XSPI_BASE + 0x300), ==, 0x2367);
    g_assert_cmphex(qtest_readl(qts, XSPI_BASE + 0x24), ==, BIT(12));

    qtest_writel(qts, XSPI_BASE + 0x24, both_done);
    qtest_writel(qts, DST, 0x89abcdef);
    qtest_writel(qts, XSPI_BASE, opi | BIT(6));
    qtest_writel(qts, XSPI_BASE + 0x114, 0x43065703);
    qtest_writel(qts, XSPI_BASE + 0x30, 1);
    g_assert_cmphex(qtest_readl(qts, XSPI_BASE + 0x300), ==, 0x89abcdef);
    qtest_writel(qts, XSPI_BASE + 0x24, both_done);

    qtest_writel(qts, XSPI_BASE + 0x34, 0x003fffff);
    qtest_writel(qts, XSPI_BASE + 0x30, 1);
    g_assert_cmphex(qtest_readl(qts, XSPI_BASE + 0x24), ==, BIT(22));
    g_assert_cmphex(qtest_readl(qts, XSPI_BASE + 0x2c), ==, 0);
    qtest_quit(qts);
}

static void test_xspi_psram_mode_registers(void)
{
    QTestState *qts = qtest_init(MACHINE);
    QTestState *target = qtest_init(MACHINE " -incoming defer");
    const uint32_t chip_select = XSPI_BASE + 0x08;
    const uint32_t status = XSPI_BASE + 0x24;
    const uint32_t start = XSPI_BASE + 0x30;
    const uint32_t address = XSPI_BASE + 0x34;
    const uint32_t tx = XSPI_BASE + 0x200;
    const uint32_t rx = XSPI_BASE + 0x300;
    const uint32_t done[] = { BIT(12), BIT(13) };
    const uint8_t mr4[] = { 0x80, 0x40 };

    qtest_writel(qts, CMU_BASE + 0x45c, CMU_MODULE);
    qtest_writel(qts, XSPI_BASE, BIT(5) | BIT(0));
    qtest_writel(qts, XSPI_BASE + 0x20, done[1]);
    qtest_writel(qts, XSPI_BASE + 0x100, 0x47c04f18);
    qtest_writel(qts, XSPI_BASE + 0x104, 0x43005300);
    qtest_writel(qts, XSPI_BASE + 0x110, 0x47404f18);
    qtest_writel(qts, XSPI_BASE + 0x114, 0x43045700);
    qtest_writel(qts, XSPI_BASE + 0x120, 0x47ff4f18);
    qtest_writel(qts, XSPI_BASE + 0x124, 0x43005300);
    qtest_writel(qts, XSPI_BASE + 0x130, 0x47404f18);
    qtest_writel(qts, XSPI_BASE + 0x134, 0x43045703);

    qtest_writel(qts, address, 4);
    for (unsigned channel = 0; channel < ARRAY_SIZE(mr4); channel++) {
        qtest_writel(qts, chip_select, channel << 4);
        qtest_writeb(qts, tx, mr4[channel]);
        qtest_writel(qts, start, 0);
        g_assert_cmphex(qtest_readl(qts, status), ==, done[channel]);
        g_assert_cmpuint(qtest_readb(qts, CLIC_IP(49)), ==, channel);
        qtest_writel(qts, status, done[channel]);
    }
    artinchip_migrate(qts, target);
    qtest_quit(qts);
    qts = target;

    for (unsigned channel = 0; channel < ARRAY_SIZE(mr4); channel++) {
        qtest_writel(qts, chip_select, channel << 4);
        qtest_writel(qts, address, 1);
        qtest_writel(qts, start, 3);
        g_assert_cmphex(qtest_readl(qts, rx), ==, 0xc98dc98d);
        qtest_writel(qts, address, 4);
        qtest_writel(qts, start, 1);
        g_assert_cmphex(qtest_readb(qts, rx), ==, mr4[channel]);
        g_assert_cmphex(qtest_readl(qts, status), ==, done[channel]);
        qtest_writel(qts, status, done[channel]);
    }

    qtest_writel(qts, address, 0);
    qtest_writeb(qts, tx, 0);
    qtest_writel(qts, start, 2);
    g_assert_cmphex(qtest_readl(qts, status), ==, done[1]);
    qtest_writel(qts, status, done[1]);
    g_assert_cmphex(qtest_readb(qts, CLIC_IP(49)), ==, 0);
    qtest_writel(qts, address, 4);
    qtest_writel(qts, start, 1);
    g_assert_cmphex(qtest_readb(qts, rx), ==, 0);
    qtest_writel(qts, chip_select, 0);
    qtest_writel(qts, start, 1);
    g_assert_cmphex(qtest_readb(qts, rx), ==, mr4[0]);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/artinchip-d12x/memory", test_memory);
    qtest_add_func("/artinchip-d12x/codec-clock", test_codec_clock);
    qtest_add_func("/artinchip-d12x/storage-clocks", test_storage_clocks);
    qtest_add_func("/artinchip-d12x/codec-tx-fifo-irq", test_codec_tx_fifo_irq);
    qtest_add_func("/artinchip-d12x/codec-tx-dma", test_codec_tx_dma);
    qtest_add_func("/artinchip-d12x/dmic-dma", test_dmic_dma);
    qtest_add_func("/artinchip-d12x/dma-mtop", test_dma_mtop);
    qtest_add_func("/artinchip-d12x/dce", test_dce);
    qtest_add_func("/artinchip-d12x/axicfg", test_axicfg);
    qtest_add_func("/artinchip-d12x/touch", test_touch);
    qtest_add_func("/artinchip-d12x/ve-clock-reset", test_ve_clock_reset);
    qtest_add_func("/artinchip-d12x/ve-png-counter", test_ve_png_counter);
    qtest_add_func("/artinchip-d12x/de-color-correction",
                   test_de_color_correction);
    qtest_add_func("/artinchip-d12x/de-line-compare", test_de_line_compare);
    qtest_add_func("/artinchip-d12x/pwm-pinmux", test_pwm_pinmux);
    qtest_add_func("/artinchip-d12x/watchdog", test_watchdog);
    qtest_add_func("/artinchip-d12x/tsen", test_tsen);
    qtest_add_func("/artinchip-d12x/tsen-reset-reason", test_tsen_reset_reason);
    qtest_add_func("/artinchip-d12x/cir", test_cir);
    qtest_add_func("/artinchip-d12x/cir-rx-filter", test_cir_rx_filter);
    qtest_add_func("/artinchip-d12x/spienc", test_spienc);
    qtest_add_func("/artinchip-d12x/uart-rs485", test_uart_rs485);
    qtest_add_func("/artinchip-d12x/qspi-bit-mode", test_qspi_bit_mode);
    qtest_add_func("/artinchip-d12x/qspi-nor-sfdp", test_qspi_nor_sfdp);
    qtest_add_func("/artinchip-d12x/qspi1-idma", test_qspi1_idma);
    qtest_add_func("/artinchip-d12x/xspi-dma", test_xspi_dma);
    qtest_add_func("/artinchip-d12x/xspi-psram", test_xspi_psram);
    qtest_add_func("/artinchip-d12x/xspi-psram-mode-registers",
                   test_xspi_psram_mode_registers);
    qtest_add_func("/artinchip-d12x/cold-psram-window", test_cold_psram_window);
    qtest_add_func("/artinchip-d12x/gpio-debounce", test_gpio_debounce);
    return g_test_run();
}
