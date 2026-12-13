/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include <glib/gstdio.h>
#include "artinchip-migration.h"
#include "qapi/error.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "qemu/sockets.h"
#include "qobject/qdict.h"

#define SRAM_BASE      0x00100000
#define SRAM_END       (SRAM_BASE + 96 * 1024)
#define DDR_BASE       0x40000000
#define CMU_PLL_INT1   0x18020004
#define CE_BASE        0x10020000
#define CMU_CE         0x18020418
#define CE_IRQ         33
#define GMAC_BASE      0x10280000
#define CMU_GMAC0      0x18020440
#define GMAC_IRQ       39
#define DE_BASE        0x18a00000
#define DE_IRQ         59
#define LVDS_BASE      0x18810000
#define CMU_DE         0x180208c0
#define CMU_GE         0x180208c4
#define GE_BASE        0x18b00000
#define GE_IRQ         60
#define CMU_VE         0x180208c8
#define DVP_BASE       0x18830000
#define CMU_DVP        0x18020890
#define DVP_IRQ        57
#define UDC_BASE       0x10200000
#define CMU_UDC        0x1802041c
#define UDC_IRQ        34
#define VE_BASE        0x18c00000
#define VE_PNG         (VE_BASE + 0xc00)
#define VE_JPEG        (VE_BASE + 0x2000)
#define VE_PIC         (VE_BASE + 0x1400)
#define VE_IRQ         61
#define CMU_LVDS       0x18020884
#define CMU_CODEC      0x18020830
#define CODEC_BASE     0x18610000
#define CODEC_DMA      14
#define CODEC_ADC_DMA  15
#define CAN0_BASE      0x19230000
#define CAN1_BASE      0x19231000
#define CMU_CAN0       0x18020980
#define CMU_CAN1       0x18020984
#define CAN0_IRQ       88
#define CAN1_IRQ       89
#define CAN_MODE       0x000
#define CAN_COMMAND    0x004
#define CAN_STATUS     0x008
#define CAN_IRQ        0x00c
#define CAN_IRQ_ENABLE 0x010
#define CAN_BUFFER     0x040
#define CAN_RX_COUNT   0x074
#define SDMC0_BASE     0x10440000
#define SDMC1_BASE     0x10450000
#define SDMC1_IRQ      47
#define CMU_SDMC0      0x18020470
#define CMU_SDMC1      0x18020474
#define SDMC_ARG       0x008
#define SDMC_CMD       0x00c
#define SDMC_RESP      0x010
#define SDMC_CONTROL   0x030
#define SDMC_CLOCK     0x034
#define SDMC_MASK      0x03c
#define SDMC_RAW       0x044
#define SDMC_HOST_INFO 0x050
#define SDMC_FIFO      0x200
#define DMA_BASE       0x10000000
#define DMA_INT_ENABLE (DMA_BASE + 0x000)
#define DMA_INT_STATUS (DMA_BASE + 0x010)
#define DMA_ACTIVE     (DMA_BASE + 0x030)
#define DMA_ENABLE     (DMA_BASE + 0x100)
#define DMA_PAUSE      (DMA_BASE + 0x104)
#define DMA_TASK       (DMA_BASE + 0x108)
#define DMA_SRC        (DMA_BASE + 0x110)
#define DMA_DST        (DMA_BASE + 0x114)
#define DMA_LEFT       (DMA_BASE + 0x118)
#define DMA_MODE       (DMA_BASE + 0x128)
#define DMA_FORMER     (DMA_BASE + 0x12c)
#define DMA_PACKAGES   (DMA_BASE + 0x130)
#define DMA_END        0xfffff800
#define DMA_IRQ        32
#define CMU_DMA        0x18020410
#define QSPI_BASE      0x10400000
#define QSPI_CFG       0x004
#define QSPI_TCFG      0x008
#define QSPI_ICR       0x010
#define QSPI_ISTS      0x014
#define QSPI_FCTL      0x018
#define QSPI_FSTS      0x01c
#define QSPI_TBC       0x030
#define QSPI_TWC       0x034
#define QSPI_TMC       0x038
#define QSPI_TXD       0x200
#define QSPI_RXD       0x300
#define QSPI_START     (1u << 31)
#define QSPI_DONE      (1u << 12)
#define QSPI_IRQ       44
#define CMU_QSPI0      0x18020460
#define CMU_SID        0x18020904
#define CMU_PWMCS      0x18020814
#define EPWM_BASE      0x18200000
#define EPWM_GLOBAL    0x1820f000
#define EPWM_IRQ       25
#define CAP_BASE       0x18201000
#define CAP_IRQ        26
#define CMU_PSADC      0x18020818
#define PSADC_BASE     0x18210000
#define PSADC_MCR      (PSADC_BASE + 0x000)
#define PSADC_TCR      (PSADC_BASE + 0x004)
#define PSADC_NODE1    (PSADC_BASE + 0x008)
#define PSADC_NODE2    (PSADC_BASE + 0x00c)
#define PSADC_MSR      (PSADC_BASE + 0x010)
#define PSADC_FCR1     (PSADC_BASE + 0x020)
#define PSADC_FCR2     (PSADC_BASE + 0x024)
#define PSADC_FDR1     (PSADC_BASE + 0x040)
#define PSADC_FDR2     (PSADC_BASE + 0x080)
#define PSADC_VERSION  (PSADC_BASE + 0xffc)
#define PSADC_IRQ      28
#define SID_CONTROL    0x19010000
#define SID_ADDRESS    0x19010004
#define SID_READ_DATA  0x1901000c
#define SID_TIMING     0x19010010
#define SID_PACKAGE    0x1901001c
#define SID_SHADOW     0x19010200
#define SID_FEATURE    (SID_SHADOW + 0x24)
#define SID_READ       0x0a1c0010
#define NAND_PAGE      (2048 + 64)
#define NAND_IMAGE     (NAND_PAGE * 65536)
#define SYSCFG_BASE    0x18000000
#define SYSCFG_DDR_REF 0x040
#define SYSCFG_USB0    0x40c
#define SYSCFG_VERSION 0xffc
#define GPIO_BASE      0x18700000
#define GPIO_IN        0x00
#define GPIO_OUT       0x04
#define GPIO_IRQ_EN    0x08
#define GPIO_IRQ_ST    0x0c
#define GPIO_OUT_CLR   0x10
#define GPIO_OUT_SET   0x14
#define GPIO_OUT_TOG   0x18
#define GPIO_PIN0      0x80
#define GPIO_BANKA_IRQ 68
#define CMU_WDT        0x1802020c
#define WDT_BASE       0x19000000
#define WDT_CTL        0x000
#define WDT_CNT        0x004
#define WDT_IRQ_EN     0x008
#define WDT_IRQ_ST     0x00c
#define WDT_CLR_THD    0x040
#define WDT_IRQ_THD    0x044
#define WDT_RST_THD    0x048
#define WDT_OP         0x0e8
#define WDT_IRQ        64
#define RTC_BASE       0x19030000
#define RTC_CONTROL    0x000
#define RTC_INIT       0x004
#define RTC_IRQ_ENABLE 0x008
#define RTC_IRQ_STATUS 0x00c
#define RTC_TIME       0x020
#define RTC_ALARM      0x030
#define RTC_KEY        0x0fc
#define RTC_BACKUP     0x100
#define RTC_COUNTER    0x800
#define RTC_DETECT     0x804
#define RTC_VERSION    0x8fc
#define RTC_IRQ        50
#define I2C_BASE       0x19220000
#define I2C3_BASE      0x19223000
#define I2C_CONTROL    0x00
#define I2C_TARGET     0x04
#define I2C_DATA       0x10
#define I2C_IRQ_MASK   0x38
#define I2C_IRQ_CLEAR  0x3c
#define I2C_IRQ_RAW    0x40
#define I2C_ENABLE     0x48
#define I2C_STATUS     0x50
#define I2C_ABORT      0x54
#define I2C_RX_COUNT   0x9c
#define I2C_IRQ        84
#define I2C_READ       0x100
#define I2C_STOP       0x200
#define I2C_RESTART    0x400
#define I2C_IRQ_ABORT  0x040
#define I2C_IRQ_STOP   0x200
#define UART0_BASE     0x18710000
#define UART0_IRQ      76
#define UART_IER       0x04
#define UART_IIR       0x08
#define UART_USR       0x7c
#define PLIC_BASE      0x20000000
#define PLIC_M_ENABLE  0x2000
#define PLIC_PER       0x1ffffc
#define PLIC_M_CLAIM   0x200004
#define CLINT_MTIME    0x2400bff8
#define CMU_GTC        0x1802090c
#define CMU_RTC        0x18020908
#define CMU_SYSCFG     0x18020800
#define CMU_ADCIM      0x180209a0
#define ADCIM_MCSR     0x19250000
#define ADCIM_CALCSR   0x19250004
#define ADCIM_FIFOSTS  0x19250008
#define ADCIM_DATA     0x1925000c
#define ADCIM_GAIN     0x1925001c
#define CMU_GPAI       0x180209a4
#define GPAI_BASE      0x19251000
#define GPAI_CH7       (GPAI_BASE + 0x2c0)
#define GPAI_IRQ       92
#define GTC_CONTROL    0x19050000
#define GTC_STATUS     0x19050004
#define GTC_COUNT_LO   0x19050008

static void test_ve_jpeg_encode(void)
{
    const uint32_t output = DDR_BASE + 0x1000;
    const uint8_t scan[] = {
        0xff, 0xda, 0, 8, 1, 1, 0, 0, 63, 0, 0x0f, 0xff, 0xd9,
    };
    uint8_t pixels[16 * 8];
    uint8_t actual[sizeof(scan) + 1] = { 0 };
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    memset(pixels, 128, sizeof(pixels));
    qtest_memwrite(qts, DDR_BASE, pixels, sizeof(pixels));
    qtest_memwrite(qts, output, actual, sizeof(actual));
    qtest_writel(qts, CMU_VE, 0x3100);
    qtest_writel(qts, PLIC_BASE + VE_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE + 4, 1U << (VE_IRQ % 32));
    qtest_writel(qts, VE_BASE, 1);
    qtest_writel(qts, VE_BASE + 8, 1);
    qtest_writel(qts, VE_BASE + 0x0c, 1);
    qtest_writel(qts, VE_BASE + 0x14, 1);
    qtest_writel(qts, VE_PIC, (4 << 17) | 16);
    qtest_writel(qts, VE_PIC + 4, (16 << 16) | 8);
    qtest_writel(qts, VE_PIC + 8, DDR_BASE);
    qtest_writel(qts, VE_JPEG + 0x10, 0x3318);
    qtest_writel(qts, VE_JPEG + 0x14, (16 << 16) | 8);
    qtest_writel(qts, VE_JPEG + 0x18, 0x11500);
    qtest_writel(qts, VE_JPEG + 0x90, 3);
    qtest_writel(qts, VE_JPEG + 0x94, 0);
    for (unsigned index = 0; index < 64; index++) {
        qtest_writel(qts, VE_JPEG + 0x98, BIT(19) / 3);
    }
    qtest_writel(qts, VE_JPEG + 0x80, 3);
    qtest_writel(qts, VE_JPEG + 0x84, 0);
    for (unsigned index = 0; index < 512 + 12; index++) {
        qtest_writel(qts, VE_JPEG + 0x88,
                     index == 0 || index == 512 ? 0 : 0xf0000);
    }
    qtest_writel(qts, VE_JPEG + 0x214, output);
    qtest_writel(qts, VE_JPEG + 0x20c, output);
    qtest_writel(qts, VE_JPEG + 0x208, output + sizeof(scan) - 1);
    qtest_writel(qts, VE_JPEG, 1);
    g_assert_cmphex(qtest_readl(qts, VE_JPEG + 4), ==, 0);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, VE_JPEG + 4), ==, 2);
    g_assert_cmphex(qtest_readl(qts, VE_JPEG + 0x20c), ==, output);
    qtest_memread(qts, output, actual, sizeof(actual));
    for (unsigned index = 0; index < sizeof(actual); index++) {
        g_assert_cmphex(actual[index], ==, 0);
    }
    qtest_writel(qts, VE_JPEG + 4, 0xf);

    qtest_writel(qts, VE_JPEG + 0x208, output + sizeof(scan));
    qtest_writel(qts, VE_JPEG, 1);
    qtest_clock_step(qts, 10000);
#ifdef CONFIG_ARTINCHIP_VE_JPEG
    g_assert_cmphex(qtest_readl(qts, VE_JPEG + 4), ==, 1);
    g_assert_cmphex(qtest_readl(qts, VE_JPEG + 0x20c), ==,
                    output + sizeof(scan));
    qtest_memread(qts, output, actual, sizeof(actual));
    g_assert_cmpmem(actual, sizeof(scan), scan, sizeof(scan));
    g_assert_cmphex(actual[sizeof(scan)], ==, 0);
#else
    g_assert_cmphex(qtest_readl(qts, VE_JPEG + 4), ==, 2);
#endif
    g_assert_cmphex(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, VE_IRQ);
    qtest_writel(qts, VE_JPEG + 4, 0xf);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, VE_IRQ);
    g_assert_cmphex(qtest_readl(qts, VE_JPEG + 4), ==, 0);
    qtest_quit(qts);
}

static void setup_ve_jpeg(QTestState *qts, uint32_t output, bool color)
{
    qtest_writel(qts, CMU_VE, 0x3100);
    qtest_writel(qts, PLIC_BASE + VE_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE + 4, 1U << (VE_IRQ % 32));
    qtest_writel(qts, VE_BASE, 1);
    qtest_writel(qts, VE_BASE + 8, 1);
    qtest_writel(qts, VE_BASE + 0x0c, 1);
    qtest_writel(qts, VE_BASE + 0x14, 1);
    qtest_writel(qts, VE_PIC, (4 << 17) | 16);
    qtest_writel(qts, VE_PIC + 4, (8 << 16) | 8);
    qtest_writel(qts, VE_PIC + 8, output);
    qtest_writel(qts, VE_JPEG + 0x10, 0x40);
    qtest_writel(qts, VE_JPEG + 0x14, (8 << 16) | 8);
    qtest_writel(qts, VE_JPEG + 0x18, 0x11500);
    qtest_writel(qts, VE_JPEG + 0x90, 3);
    for (unsigned comp = 0; comp < (color ? 3 : 1); comp++) {
        qtest_writel(qts, VE_JPEG + 0x94, comp * 64);
        for (unsigned index = 0; index < 64; index++) {
            qtest_writel(qts, VE_JPEG + 0x98, 1);
        }
    }
    for (unsigned bank = 0; bank < 3; bank++) {
        qtest_writel(qts, VE_JPEG + 0x80, (bank << 10) | 3);
        for (unsigned table = 0; table < 4; table += color ? 1 : 2) {
            qtest_writel(qts, VE_JPEG + 0x84, (bank << 10) | (table * 16));
            for (unsigned length = 0; length < 16; length++) {
                unsigned value = bank == 2 ? (length > 1) :
                                 (length > 1 || (bank && !length) ? 0xffff : 0);

                qtest_writel(qts, VE_JPEG + 0x88, value);
            }
        }
    }
    qtest_writel(qts, VE_JPEG + 0x80, (3 << 10) | 3);
    qtest_writel(qts, VE_JPEG + 0x84, 3 << 10);
    qtest_writel(qts, VE_JPEG + 0x88, 0);
    qtest_writel(qts, VE_JPEG + 0x84, (3 << 10) | 24);
    qtest_writel(qts, VE_JPEG + 0x88, 0);
    qtest_writel(qts, VE_JPEG + 0x160, 8);
    qtest_writel(qts, VE_JPEG + 0x214, DDR_BASE);
    qtest_writel(qts, VE_JPEG + 0x234, 1);
}

#ifdef CONFIG_ARTINCHIP_VE_JPEG
static void test_ve_jpeg_nv12(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo -bios none");
    const uint32_t y = DDR_BASE + 0x1000, uv = DDR_BASE + 0x2000;
    /*
     * One 4:2:0 MCU. All DC and EOB codes are 00. Four Y blocks have
     * zero DC, followed by category 7 chroma DC values +64 and -64.
     * Unit quantization gives Y=128, Cb=136 and Cr=120 after IDCT.
     */
    const uint8_t scan[] = { 0, 0, 0x20, 0x03, 0xf3, 0xff, 0xd9 };
    uint8_t pixels[16 * 32];

    setup_ve_jpeg(qts, y, true);
    qtest_memwrite(qts, DDR_BASE + 1, scan, sizeof(scan));
    qtest_memset(qts, y, 0xa5, sizeof(pixels));
    qtest_memset(qts, uv, 0xa5, sizeof(pixels));
    qtest_writel(qts, VE_JPEG + 0x80, (3 << 10) | 3);
    qtest_writel(qts, VE_JPEG + 0x84, (3 << 10) | 12);
    qtest_writel(qts, VE_JPEG + 0x88, 7);
    qtest_writel(qts, VE_PIC, BIT(16) | 32);
    qtest_writel(qts, VE_PIC + 4, (16 << 16) | 16);
    qtest_writel(qts, VE_PIC + 12, uv);
    qtest_writel(qts, VE_JPEG + 0x14, (16 << 16) | 16);
    qtest_writel(qts, VE_JPEG + 0x18, 0x63a55);
    qtest_writel(qts, VE_JPEG, 1);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, VE_JPEG + 4), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, VE_IRQ);
    qtest_writel(qts, VE_JPEG + 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, VE_IRQ);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);
    qtest_memread(qts, y, pixels, sizeof(pixels));
    for (unsigned i = 0; i < sizeof(pixels); i++) {
        g_assert_cmphex(pixels[i], ==, i % 32 < 16 ? 128 : 0xa5);
    }
    qtest_memread(qts, uv, pixels, sizeof(pixels));
    for (unsigned i = 0; i < sizeof(pixels); i++) {
        unsigned expected = i / 32 < 8 && i % 32 < 16 ?
                            (i % 2 ? 120 : 136) : 0xa5;

        g_assert_cmphex(pixels[i], ==, expected);
    }
    qtest_quit(qts);
}

static void test_ve_jpeg_window(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo -bios none");
    const uint32_t output = DDR_BASE + 0x1000;
    /* One zero-DC, all-EOB block, starting at the last byte of a word. */
    const uint8_t scan[] = { 0x0f, 0xff, 0xd9 };
    uint8_t pixels[128];

    setup_ve_jpeg(qts, output, false);
    qtest_memwrite(qts, DDR_BASE + 7, scan, sizeof(scan));
    qtest_memset(qts, output, 0xa5, sizeof(pixels));
    qtest_writel(qts, VE_JPEG + 0x160, 56);
    /* The EOI in RAM lies outside the programmed stream window. */
    qtest_writel(qts, VE_JPEG + 0x208, DDR_BASE + 8);
    qtest_writel(qts, VE_JPEG + 0x0c0, 2);
    qtest_writel(qts, VE_JPEG, 1);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, VE_JPEG + 4), ==, 2);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);
    qtest_memread(qts, output, pixels, sizeof(pixels));
    for (unsigned i = 0; i < sizeof(pixels); i++) {
        g_assert_cmphex(pixels[i], ==, 0xa5);
    }

    /* Error remains pending across masking and an unrelated W1C. */
    qtest_writel(qts, VE_JPEG + 4, 1);
    qtest_writel(qts, VE_JPEG + 0x0c0, 0);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, VE_IRQ);
    qtest_writel(qts, VE_JPEG + 4, 2);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, VE_IRQ);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);

    /* Retry without resetting or reloading tables; crop to a partial MCU. */
    qtest_writel(qts, VE_PIC + 4, (5 << 16) | 7);
    qtest_writel(qts, VE_JPEG + 0x208, DDR_BASE + 7 + sizeof(scan));
    qtest_writel(qts, VE_JPEG, 1);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, VE_JPEG + 4), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, VE_IRQ);
    qtest_writel(qts, VE_JPEG + 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, VE_IRQ);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);
    qtest_memread(qts, output, pixels, sizeof(pixels));
    for (unsigned i = 0; i < sizeof(pixels); i++) {
        unsigned expected = i / 16 < 7 && i % 16 < 5 ? 128 : 0xa5;

        g_assert_cmphex(pixels[i], ==, expected);
    }
    qtest_quit(qts);
}
#endif

static void test_ve_jpeg(void)
{
    const uint32_t output = DDR_BASE + 0x1000;
    const uint8_t scan[] = { 0x0f, 0xff, 0xd9 };
#ifdef CONFIG_ARTINCHIP_VE_JPEG
    const uint8_t two_blocks[] = { 0x06, 0x01, 0xff, 0xd9 };
#endif
    uint8_t pixels[256];
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    memset(pixels, 0x5a, sizeof(pixels));
    qtest_memwrite(qts, DDR_BASE + 1, scan, sizeof(scan));
    qtest_memwrite(qts, output, pixels, sizeof(pixels));
    setup_ve_jpeg(qts, output, false);
    qtest_writel(qts, VE_JPEG, 1);
    g_assert_cmphex(qtest_readl(qts, VE_JPEG + 4), ==, 0);
    qtest_clock_step(qts, 10000);
#ifdef CONFIG_ARTINCHIP_VE_JPEG
    g_assert_cmphex(qtest_readl(qts, VE_JPEG + 4), ==, 1);
    qtest_memread(qts, output, pixels, sizeof(pixels));
    for (unsigned index = 0; index < sizeof(pixels); index++) {
        unsigned expected = index < 128 && index % 16 < 8 ? 128 : 0x5a;

        g_assert_cmphex(pixels[index], ==, expected);
    }
#else
    g_assert_cmphex(qtest_readl(qts, VE_JPEG + 4), ==, 2);
#endif
    g_assert_cmphex(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, VE_IRQ);
    qtest_writel(qts, VE_JPEG + 4, 0xf);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, VE_IRQ);
    g_assert_cmphex(qtest_readl(qts, VE_JPEG + 4), ==, 0);

#ifdef CONFIG_ARTINCHIP_VE_JPEG
    qtest_memwrite(qts, DDR_BASE + 1, two_blocks, sizeof(two_blocks));
    memset(pixels, 0x5a, sizeof(pixels));
    qtest_memwrite(qts, output, pixels, sizeof(pixels));
    qtest_writel(qts, VE_JPEG + 0x80, (1 << 10) | 3);
    qtest_writel(qts, VE_JPEG + 0x84, (1 << 10) | 1);
    qtest_writel(qts, VE_JPEG + 0x88, 1);
    qtest_writel(qts, VE_JPEG + 0x80, (3 << 10) | 3);
    qtest_writel(qts, VE_JPEG + 0x84, (3 << 10) | 1);
    qtest_writel(qts, VE_JPEG + 0x88, 7);
    qtest_writel(qts, VE_JPEG + 0x14, (16 << 16) | 8);
    qtest_writel(qts, VE_JPEG + 0x20, BIT(4) | (1 << 2) | 2);
    qtest_writel(qts, VE_PIC + 4, (8 << 16) | 2);
    qtest_writel(qts, VE_JPEG, 1);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, VE_JPEG + 4), ==, 1);
    qtest_memread(qts, output, pixels, sizeof(pixels));
    for (unsigned row = 0; row < 2; row++) {
        for (unsigned col = 0; col < 16; col++) {
            unsigned expected = col < 4 ? 128 : col < 8 ? 136 : 0x5a;

            g_assert_cmphex(pixels[row * 16 + col], ==, expected);
        }
    }
    for (unsigned index = 32; index < sizeof(pixels); index++) {
        g_assert_cmphex(pixels[index], ==, 0x5a);
    }
    qtest_writel(qts, VE_JPEG + 4, 0xf);

    memset(pixels, 0x5a, sizeof(pixels));
    qtest_memwrite(qts, output, pixels, sizeof(pixels));
    qtest_writel(qts, VE_PIC + 4, (4 << 16) | 2);
    qtest_writel(qts, VE_JPEG, 1);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, VE_JPEG + 4), ==, 1);
    g_assert_cmphex(qtest_readl(qts, output), ==, 0x80808080);
    g_assert_cmphex(qtest_readl(qts, output + 4), ==, 0x5a5a5a5a);
    qtest_writel(qts, VE_JPEG + 4, 0xf);

    memset(pixels, 0x5a, sizeof(pixels));
    qtest_memwrite(qts, output, pixels, sizeof(pixels));
    qtest_writel(qts, VE_JPEG + 0x20, 0);
    qtest_writel(qts, VE_JPEG + 0x1c, BIT(4) | 3);
    qtest_writel(qts, VE_PIC + 4, (7 << 16) | 15);
    qtest_writel(qts, VE_JPEG, 1);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, VE_JPEG + 4), ==, 1);
    qtest_memread(qts, output, pixels, sizeof(pixels));
    for (unsigned row = 0; row < 16; row++) {
        for (unsigned col = 0; col < 16; col++) {
            unsigned expected = col > 0 && col < 8 && row < 15 ?
                                (row < 8 ? 128 : 136) : 0x5a;

            g_assert_cmphex(pixels[row * 16 + col], ==, expected);
        }
    }
    qtest_writel(qts, VE_JPEG + 4, 0xf);
#endif

    qtest_writel(qts, VE_PIC + 8, CMU_VE);
    qtest_writel(qts, VE_JPEG, 1);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, VE_JPEG + 4), ==, 2);
    g_assert_cmphex(qtest_readl(qts, CMU_VE), ==, 0x3100);
    qtest_quit(qts);
}

static void test_memory(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    qtest_writel(qts, SRAM_BASE + 0x17ffc, 0x11223344);
    qtest_writel(qts, DDR_BASE + 0x7fffffc, 0x55667788);
    g_assert_cmphex(qtest_readl(qts, SRAM_BASE + 0x17ffc), ==, 0x11223344);
    g_assert_cmphex(qtest_readl(qts, DDR_BASE + 0x7fffffc), ==, 0x55667788);
    qtest_quit(qts);
}

static void test_plic_delegation(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    g_assert_cmphex(qtest_readl(qts, PLIC_BASE + PLIC_PER), ==, 0);
    qtest_writel(qts, PLIC_BASE + PLIC_PER, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, PLIC_BASE + PLIC_PER), ==, 1);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, PLIC_BASE + PLIC_PER), ==, 0);
    qtest_quit(qts);
}

static void test_uart_irq(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    g_assert_cmphex(qtest_readl(qts, UART0_BASE + UART_USR), ==, 0x06);
    qtest_writel(qts, PLIC_BASE + UART0_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE + (UART0_IRQ / 32) * 4,
                 1 << (UART0_IRQ % 32));
    qtest_writel(qts, UART0_BASE + UART_IER, 2);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, UART0_IRQ);
    g_assert_cmphex(qtest_readl(qts, UART0_BASE + UART_IIR), ==, 2);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, UART0_IRQ);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, UART0_BASE + UART_IER), ==, 0);
    g_assert_cmphex(qtest_readl(qts, PLIC_BASE + UART0_IRQ * 4), ==, 0);
    qtest_quit(qts);
}

static void test_timers(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    g_assert_cmpuint(qtest_readl(qts, GTC_COUNT_LO), ==, 0);
    qtest_clock_step(qts, 1000000);
    g_assert_cmpuint(qtest_readq(qts, CLINT_MTIME), ==, 4000);
    g_assert_cmpuint(qtest_readl(qts, GTC_COUNT_LO), ==, 0);
    qtest_writel(qts, CMU_GTC, 0x3000);
    qtest_writel(qts, GTC_CONTROL, 1);
    qtest_clock_step(qts, 1000000);
    g_assert_cmpuint(qtest_readl(qts, GTC_COUNT_LO), ==, 4000);
    qtest_writel(qts, GTC_CONTROL, 0);
    qtest_clock_step(qts, 1000000);
    g_assert_cmpuint(qtest_readl(qts, GTC_COUNT_LO), ==, 4000);
    qtest_writel(qts, GTC_CONTROL, 1);
    qtest_clock_step(qts, 1000000);
    g_assert_cmpuint(qtest_readl(qts, GTC_COUNT_LO), ==, 8000);
    qtest_writel(qts, GTC_CONTROL, 0x201);
    g_assert_cmpuint(qtest_readl(qts, GTC_STATUS), ==, 0x200);
    qtest_clock_step(qts, 1000);
    g_assert_cmpuint(qtest_readl(qts, GTC_COUNT_LO), ==, 8000);
    qtest_clock_step(qts, 3000);
    g_assert_cmpuint(qtest_readl(qts, GTC_COUNT_LO), ==, 8016);
    qtest_writel(qts, CMU_GTC, 0x2000);
    qtest_clock_step(qts, 1000000);
    g_assert_cmpuint(qtest_readl(qts, GTC_COUNT_LO), ==, 8016);
    qtest_writel(qts, CMU_GTC, 0);
    g_assert_cmpuint(qtest_readl(qts, GTC_COUNT_LO), ==, 0);
    qtest_system_reset(qts);
    g_assert_cmpuint(qtest_readl(qts, GTC_CONTROL), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, GTC_COUNT_LO), ==, 0);
    qtest_quit(qts);
}

static void test_gpio(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_PIN0 + 8 * 4), ==, 0x336);
    qtest_writel(qts, GPIO_BASE + GPIO_OUT_SET, 3);
    qtest_writel(qts, GPIO_BASE + GPIO_OUT_TOG, 2);
    qtest_writel(qts, GPIO_BASE + GPIO_OUT_CLR, 4);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_OUT), ==, 1);

    qtest_writel(qts, PLIC_BASE + GPIO_BANKA_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE + (GPIO_BANKA_IRQ / 32) * 4,
                 1 << (GPIO_BANKA_IRQ % 32));
    qtest_writel(qts, GPIO_BASE + GPIO_PIN0, 0x11001);
    qtest_writel(qts, GPIO_BASE + GPIO_IRQ_EN, 1);
    qtest_set_irq_in(qts, "/machine/soc/gpio", "pin-in", 0, 1);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IN), ==, 1);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IRQ_ST), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==,
                     GPIO_BANKA_IRQ);
    qtest_writel(qts, GPIO_BASE + GPIO_IRQ_ST, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, GPIO_BANKA_IRQ);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IRQ_ST), ==, 0);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_PIN0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_OUT), ==, 0);
    qtest_quit(qts);
}

static void test_gpio_pull_up(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    qtest_writel(qts, GPIO_BASE + GPIO_PIN0, 0x10321);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IN), ==, 1);
    qtest_set_irq_in(qts, "/machine/soc/gpio", "pin-in", 0, 0);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IN), ==, 0);
    qtest_set_irq_in(qts, "/machine/soc/gpio", "pin-in", 0, 1);
    qtest_writel(qts, GPIO_BASE + GPIO_PIN0, 0x10221);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IN), ==, 1);
    qtest_quit(qts);
}

static void test_ddr_phy_lane_delay(void)
{
    const uint32_t clk_ddr = 0x18020210;
    const uint32_t lane0_lcdlr1 = 0x185001e4;
    const uint32_t lane1_lcdlr1 = 0x18500224;
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    g_assert_cmphex(qtest_readl(qts, clk_ddr), ==, 0);
    g_assert_cmphex(qtest_readl(qts, lane0_lcdlr1), ==, 0);
    qtest_writel(qts, clk_ddr, 0xffffc000);
    g_assert_cmphex(qtest_readl(qts, clk_ddr), ==, 0x1fc000);
    qtest_writel(qts, lane0_lcdlr1, 0x01020304);
    qtest_writel(qts, lane1_lcdlr1, 0x05060708);
    g_assert_cmphex(qtest_readl(qts, lane0_lcdlr1), ==, 0x01020304);
    g_assert_cmphex(qtest_readl(qts, lane1_lcdlr1), ==, 0x05060708);
    qtest_writel(qts, clk_ddr, 0);
    g_assert_cmphex(qtest_readl(qts, lane0_lcdlr1), ==, 0);
    qtest_writel(qts, clk_ddr, 0xc000);
    g_assert_cmphex(qtest_readl(qts, lane1_lcdlr1), ==, 0);
    qtest_writel(qts, lane0_lcdlr1, 1);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, clk_ddr), ==, 0);
    g_assert_cmphex(qtest_readl(qts, lane0_lcdlr1), ==, 0);
    qtest_quit(qts);
}

static void test_ddr_phy_apb(void)
{
    const uint32_t clk_ddr = 0x18020210;
    const uint32_t phy = 0x18500000;
    const uint32_t apb_enable = BIT(14);
    const uint32_t apb_reset_n = BIT(15);
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    qtest_writel(qts, clk_ddr, apb_enable | apb_reset_n);
    qtest_writel(qts, phy + 0x044, 0x40b);
    qtest_writel(qts, phy + 0x184, 0x5d);
    qtest_writel(qts, phy + 0x1c0, 0x2006);
    qtest_writel(qts, phy + 0x200, 0x2206);
    g_assert_cmphex(qtest_readl(qts, phy + 0x044), ==, 0x40b);
    g_assert_cmphex(qtest_readl(qts, phy + 0x184), ==, 0x5d);
    g_assert_cmphex(qtest_readl(qts, phy + 0x1c0), ==, 0x2006);
    g_assert_cmphex(qtest_readl(qts, phy + 0x200), ==, 0x2206);
    qtest_writel(qts, phy + 0x010, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, phy + 0x010), ==, 0);

    qtest_writel(qts, clk_ddr, apb_reset_n);
    qtest_writel(qts, phy + 0x044, 0x805);
    qtest_writel(qts, clk_ddr, apb_enable | apb_reset_n);
    g_assert_cmphex(qtest_readl(qts, phy + 0x044), ==, 0x40b);
    qtest_writel(qts, clk_ddr, apb_enable);
    qtest_writel(qts, clk_ddr, apb_enable | apb_reset_n);
    g_assert_cmphex(qtest_readl(qts, phy + 0x044), ==, 0);
    g_assert_cmphex(qtest_readl(qts, phy + 0x184), ==, 0);
    g_assert_cmphex(qtest_readl(qts, phy + 0x200), ==, 0);
    qtest_quit(qts);
}

static void test_ddr_phy_bit_delay(void)
{
    const uint32_t clk_ddr = 0x18020210;
    const uint32_t phy = 0x18500000;
    const uint32_t apb_enable = BIT(14);
    const uint32_t apb_reset_n = BIT(15);
    const uint16_t offsets[] = {
        0x034,
        0x1cc, 0x1d0, 0x1d4, 0x1d8, 0x1dc,
        0x20c, 0x210, 0x214, 0x218, 0x21c,
    };
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    qtest_writel(qts, clk_ddr, apb_enable | apb_reset_n);
    for (unsigned index = 0; index < ARRAY_SIZE(offsets); index++) {
        qtest_writel(qts, phy + offsets[index], 0x12345 + index);
    }
    qtest_writel(qts, phy + 0x1e0, 0x1122);
    qtest_writel(qts, phy + 0x220, 0x3344);

    qtest_writel(qts, clk_ddr, apb_reset_n);
    qtest_writel(qts, phy + 0x1cc, 0x22334);
    qtest_writel(qts, clk_ddr, apb_enable | apb_reset_n);
    for (unsigned index = 0; index < ARRAY_SIZE(offsets); index++) {
        g_assert_cmphex(qtest_readl(qts, phy + offsets[index]), ==,
                        0x12345 + index);
    }
    g_assert_cmphex(qtest_readl(qts, phy + 0x1e0), ==, 0x1122);
    g_assert_cmphex(qtest_readl(qts, phy + 0x220), ==, 0x3344);

    qtest_writel(qts, clk_ddr, apb_enable);
    qtest_writel(qts, clk_ddr, apb_enable | apb_reset_n);
    for (unsigned index = 0; index < ARRAY_SIZE(offsets); index++) {
        g_assert_cmphex(qtest_readl(qts, phy + offsets[index]), ==, 0);
    }
    qtest_quit(qts);
}

static void test_ddr_controller_apb(void)
{
    const uint32_t clk_ddr = 0x18020210;
    const uint32_t ddrc = 0x18400000;
    const uint32_t apb_enable = BIT(10);
    const uint32_t apb_reset_n = BIT(11);
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    qtest_writel(qts, clk_ddr, apb_enable | apb_reset_n);
    g_assert_cmphex(qtest_readl(qts, ddrc + 0x324), ==, 1);
    qtest_writel(qts, ddrc + 0x320, 0);
    g_assert_cmphex(qtest_readl(qts, ddrc + 0x324), ==, 0);
    qtest_writel(qts, ddrc + 0x320, 3);
    g_assert_cmphex(qtest_readl(qts, ddrc + 0x320), ==, 1);
    g_assert_cmphex(qtest_readl(qts, ddrc + 0x324), ==, 1);
    qtest_writel(qts, ddrc + 0x1b0, 1);
    g_assert_cmphex(qtest_readl(qts, ddrc + 0x1b0), ==, 1);
    g_assert_cmphex(qtest_readl(qts, ddrc + 0x004), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ddrc + 0x1bc), ==, 0);

    qtest_writel(qts, ddrc + 0x404, 0x1234);
    qtest_writel(qts, ddrc + 0x6c4, 0x5678);
    qtest_writel(qts, ddrc + 0x490, 0);
    qtest_writel(qts, ddrc + 0x750, 1);
    g_assert_cmphex(qtest_readl(qts, ddrc + 0x404), ==, 0x1234);
    g_assert_cmphex(qtest_readl(qts, ddrc + 0x6c4), ==, 0x5678);
    g_assert_cmphex(qtest_readl(qts, ddrc + 0x490), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ddrc + 0x750), ==, 1);

    qtest_writel(qts, clk_ddr, apb_reset_n);
    qtest_writel(qts, ddrc + 0x404, 0xabcd);
    qtest_writel(qts, clk_ddr, apb_enable | apb_reset_n);
    g_assert_cmphex(qtest_readl(qts, ddrc + 0x404), ==, 0x1234);
    qtest_writel(qts, clk_ddr, apb_enable);
    qtest_writel(qts, clk_ddr, apb_enable | apb_reset_n);
    g_assert_cmphex(qtest_readl(qts, ddrc + 0x404), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ddrc + 0x750), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ddrc + 0x324), ==, 1);
    qtest_quit(qts);
}

static void test_ddr_phy_pir_pending(void)
{
    const uint32_t clk_ddr = 0x18020210;
    const uint32_t pir = 0x18500004;
    const uint32_t pgsr0 = 0x18500010;
    const uint32_t phy_clock = BIT(12);
    const uint32_t phy_reset_n = BIT(13);
    const uint32_t phy_apb = BIT(14) | BIT(15);
    const uint32_t controller_apb = BIT(10) | BIT(11);
    const uint32_t clock_en = phy_apb | controller_apb | phy_clock;
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    qtest_writel(qts, clk_ddr, phy_apb | phy_reset_n);
    g_assert_cmphex(qtest_readl(qts, pgsr0), ==, 0);
    qtest_writel(qts, clk_ddr, clock_en);
    g_assert_cmphex(qtest_readl(qts, pgsr0), ==, 0);
    qtest_writel(qts, clk_ddr, clock_en | phy_reset_n);
    g_assert_cmphex(qtest_readl(qts, pgsr0), ==, 1);

    qtest_writel(qts, pir, 0x572);
    g_assert_cmphex(qtest_readl(qts, pir), ==, 0x572);
    g_assert_cmphex(qtest_readl(qts, pgsr0), ==, 1);
    qtest_writel(qts, pir, 0x573);
    g_assert_cmphex(qtest_readl(qts, pir), ==, 0x573);
    g_assert_cmphex(qtest_readl(qts, pgsr0), ==, 0);
    qtest_writel(qts, pir, 0xf000);
    g_assert_cmphex(qtest_readl(qts, pgsr0), ==, 0);
    qtest_writel(qts, 0x184001b0, 1);
    g_assert_cmphex(qtest_readl(qts, 0x184001bc), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x18400004), ==, 0);

    qtest_writel(qts, clk_ddr, clock_en);
    qtest_writel(qts, clk_ddr, clock_en | phy_reset_n);
    g_assert_cmphex(qtest_readl(qts, pgsr0), ==, 1);
    qtest_writel(qts, pir, 0x7f3);
    g_assert_cmphex(qtest_readl(qts, pgsr0), ==, 0);
    qtest_system_reset(qts);
    qtest_writel(qts, clk_ddr, clock_en | phy_reset_n);
    g_assert_cmphex(qtest_readl(qts, pgsr0), ==, 1);
    qtest_quit(qts);
}

static void test_boot_clock_registers(void)
{
    const uint32_t pll_fra0 = 0x18020020;
    const uint32_t pll_common = 0x180200a0;
    const uint32_t clk_ahb = 0x18020110;
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    g_assert_cmphex(qtest_readl(qts, pll_fra0), ==, 0x88002900);
    qtest_writel(qts, pll_fra0, 0x88022900);
    g_assert_cmphex(qtest_readl(qts, pll_fra0), ==, 0x88002900);
    qtest_writel(qts, pll_fra0, 0x88012900);
    g_assert_cmphex(qtest_readl(qts, pll_fra0), ==, 0x88032900);
    qtest_writel(qts, pll_common, 0);
    g_assert_cmphex(qtest_readl(qts, pll_fra0), ==, 0x88012900);
    qtest_writel(qts, clk_ahb, 0xffff0104);
    g_assert_cmphex(qtest_readl(qts, clk_ahb), ==, 0x104);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, pll_fra0), ==, 0x88002900);
    g_assert_cmphex(qtest_readl(qts, clk_ahb), ==, 0);
    qtest_quit(qts);
}

static void test_watchdog_clocks(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    /* The bus gate controls MMIO, independently of the counter clock. */
    g_assert_cmphex(qtest_readl(qts, CMU_WDT), ==, 0);
    qtest_writel(qts, WDT_BASE + WDT_RST_THD, 5);
    g_assert_cmpuint(qtest_readl(qts, WDT_BASE + WDT_RST_THD), ==, 0);
    qtest_writel(qts, CMU_WDT, 0x3100);
    g_assert_cmpuint(qtest_readl(qts, WDT_BASE + WDT_RST_THD), ==, 320000);
    qtest_writel(qts, WDT_BASE + WDT_CTL, 1);
    qtest_writel(qts, CMU_WDT, 0x2100);
    qtest_clock_step(qts, 5 * 31250);
    g_assert_cmpuint(qtest_readl(qts, WDT_BASE + WDT_CTL), ==, 0);
    qtest_writel(qts, CMU_WDT, 0x3000);
    qtest_clock_step(qts, 7 * 31250);
    g_assert_cmpuint(qtest_readl(qts, WDT_BASE + WDT_CNT), ==, 5);
    qtest_writel(qts, CMU_WDT, 0x3100);
    qtest_clock_step(qts, 3 * 31250);
    g_assert_cmpuint(qtest_readl(qts, WDT_BASE + WDT_CNT), ==, 8);

    /* Reset the peripheral, then lock the CMU configuration. */
    qtest_writel(qts, CMU_WDT, 0x1100);
    qtest_writel(qts, CMU_WDT, 0x10003100);
    qtest_writel(qts, CMU_WDT, 0);
    g_assert_cmphex(qtest_readl(qts, CMU_WDT), ==, 0x10003100);
    g_assert_cmpuint(qtest_readl(qts, WDT_BASE + WDT_CTL), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, WDT_BASE + WDT_CNT), ==, 0);
    qtest_quit(qts);
}

static void test_watchdog_migration(void)
{
    QTestState *source, *target;
    int64_t source_time;

    source = qtest_init("-M artinchip-d21x-d213ecv-demo");
    target = qtest_init("-M artinchip-d21x-d213ecv-demo -incoming defer");
    qtest_writel(source, CMU_WDT, 0x3100);
    qtest_writel(source, WDT_BASE + WDT_IRQ_THD, 8);
    qtest_writel(source, WDT_BASE + WDT_IRQ_EN, 1);
    qtest_writel(source, WDT_BASE + WDT_CTL, 1);
    source_time = qtest_clock_step(source, 5 * 31250);
    artinchip_migrate(source, target);

    g_assert_cmphex(qtest_readl(target, CMU_WDT), ==, 0x3100);
    qtest_clock_set(target, source_time + 3 * 31250);
    g_assert_cmpuint(qtest_readl(target, WDT_BASE + WDT_CNT), ==, 8);
    g_assert_cmpuint(qtest_readl(target, WDT_BASE + WDT_IRQ_ST), ==, 0);
    qtest_clock_step(target, 31250);
    g_assert_cmpuint(qtest_readl(target, WDT_BASE + WDT_IRQ_ST), ==, 1);
    qtest_quit(target);
    qtest_quit(source);
}

static void test_watchdog(void)
{
    const uint32_t wri = 0x1900f000;
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    g_assert_cmphex(qtest_readl(qts, wri), ==, 1);
    g_assert_cmphex(qtest_readl(qts, wri + 0xffc), ==, 0x100);
    qtest_writel(qts, wri, 1);
    g_assert_cmphex(qtest_readl(qts, wri), ==, 0);
    qtest_writel(qts, CMU_WDT, 0x3100);
    g_assert_cmpuint(qtest_readl(qts, WDT_BASE + WDT_RST_THD), ==, 320000);
    qtest_writel(qts, PLIC_BASE + WDT_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE + (WDT_IRQ / 32) * 4,
                 1 << (WDT_IRQ % 32));
    qtest_writel(qts, WDT_BASE + WDT_CLR_THD, 1);
    qtest_writel(qts, WDT_BASE + WDT_IRQ_THD, 2);
    qtest_writel(qts, WDT_BASE + WDT_RST_THD, 7);
    qtest_writel(qts, WDT_BASE + WDT_IRQ_EN, 1);
    qtest_writel(qts, WDT_BASE + WDT_CTL, 0x10000001);
    qtest_writel(qts, WDT_BASE + WDT_IRQ_THD, 0);
    g_assert_cmpuint(qtest_readl(qts, WDT_BASE + WDT_IRQ_THD), ==, 2);
    qtest_clock_step(qts, 3 * 31250);
    g_assert_cmpuint(qtest_readl(qts, WDT_BASE + WDT_CNT), ==, 3);
    g_assert_cmpuint(qtest_readl(qts, WDT_BASE + WDT_IRQ_ST), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, WDT_IRQ);
    qtest_writel(qts, WDT_BASE + WDT_IRQ_ST, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, WDT_IRQ);
    g_assert_cmpuint(qtest_readl(qts, WDT_BASE + WDT_IRQ_ST), ==, 0);
    qtest_writel(qts, WDT_BASE + WDT_OP, 0xa1c55555);
    qtest_writel(qts, WDT_BASE + WDT_OP, 0xa1caaaaa);
    g_assert_cmpuint(qtest_readl(qts, WDT_BASE + WDT_CNT), ==, 0);
    qtest_clock_step(qts, 8 * 31250);
    qtest_qmp_eventwait(qts, "WATCHDOG");
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmpuint(qtest_readl(qts, WDT_BASE + WDT_CTL), ==, 0);
    qtest_writel(qts, CMU_WDT, 0x3100);
    g_assert_cmpuint(qtest_readl(qts, WDT_BASE + WDT_RST_THD), ==, 320000);
    g_assert_cmphex(qtest_readl(qts, wri), ==, 0x400);
    qtest_writel(qts, wri, 0x400);
    g_assert_cmphex(qtest_readl(qts, wri), ==, 0);
    qtest_quit(qts);
}

static void test_syscfg(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    g_assert_cmphex(qtest_readl(qts, CMU_SYSCFG), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SYSCFG_BASE + SYSCFG_VERSION), ==, 0);
    qtest_writel(qts, CMU_SYSCFG, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, CMU_SYSCFG), ==, 0x3000);
    g_assert_cmphex(qtest_readl(qts, SYSCFG_BASE + SYSCFG_DDR_REF), ==, 0x808);
    g_assert_cmphex(qtest_readl(qts, SYSCFG_BASE + SYSCFG_USB0), ==, 1);
    qtest_writel(qts, SYSCFG_BASE + SYSCFG_DDR_REF, 0xffffffff);
    qtest_writel(qts, SYSCFG_BASE + SYSCFG_VERSION, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, SYSCFG_BASE + SYSCFG_DDR_REF), ==, 0xf0f);
    g_assert_cmphex(qtest_readl(qts, SYSCFG_BASE + SYSCFG_VERSION), ==, 0x100);

    qtest_writel(qts, CMU_SYSCFG, 0x2000);
    qtest_writel(qts, SYSCFG_BASE + SYSCFG_DDR_REF, 0);
    qtest_writel(qts, CMU_SYSCFG, 0x3000);
    g_assert_cmphex(qtest_readl(qts, SYSCFG_BASE + SYSCFG_DDR_REF), ==, 0xf0f);
    qtest_writel(qts, CMU_SYSCFG, 0x1000);
    qtest_writel(qts, CMU_SYSCFG, 0x3000);
    g_assert_cmphex(qtest_readl(qts, SYSCFG_BASE + SYSCFG_DDR_REF), ==, 0x808);
    qtest_writel(qts, SYSCFG_BASE + SYSCFG_DDR_REF, 0);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, CMU_SYSCFG), ==, 0);
    qtest_writel(qts, CMU_SYSCFG, 0x3000);
    g_assert_cmphex(qtest_readl(qts, SYSCFG_BASE + SYSCFG_DDR_REF), ==, 0x808);
    qtest_quit(qts);
}

static void test_rtc(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    g_assert_cmphex(qtest_readl(qts, RTC_BASE + RTC_VERSION), ==, 0x100);
    g_assert_cmphex(qtest_readl(qts, RTC_BASE + RTC_DETECT), ==, 0xc000000);
    qtest_writeb(qts, RTC_BASE + RTC_CONTROL, 1);
    g_assert_cmphex(qtest_readb(qts, RTC_BASE + RTC_CONTROL), ==, 0);

    qtest_writeb(qts, RTC_BASE + RTC_KEY, 0xac);
    for (unsigned index = 0; index < 4; index++) {
        qtest_writeb(qts, RTC_BASE + RTC_TIME + index * 4, 0xff);
    }
    qtest_writeb(qts, RTC_BASE + RTC_INIT, 1);
    qtest_writeb(qts, RTC_BASE + RTC_CONTROL, 1);
    g_assert_cmphex(qtest_readb(qts, RTC_BASE + RTC_INIT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RTC_BASE + RTC_COUNTER), ==, UINT32_MAX);

    qtest_clock_step(qts, 250000000);
    qtest_writeb(qts, RTC_BASE + RTC_CONTROL, 0);
    qtest_clock_step(qts, 1000000000);
    g_assert_cmphex(qtest_readl(qts, RTC_BASE + RTC_COUNTER), ==, UINT32_MAX);

    qtest_writel(qts, PLIC_BASE + RTC_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE + (RTC_IRQ / 32) * 4,
                 1 << (RTC_IRQ % 32));
    qtest_writeb(qts, RTC_BASE + RTC_ALARM, 0);
    qtest_writeb(qts, RTC_BASE + RTC_CONTROL, 0x25);
    qtest_writel(qts, CMU_RTC, 0);
    g_assert_cmphex(qtest_readl(qts, RTC_BASE + RTC_VERSION), ==, 0);
    qtest_clock_step(qts, 749999999);
    qtest_writel(qts, CMU_RTC, 0x1000);
    g_assert_cmphex(qtest_readl(qts, RTC_BASE + RTC_COUNTER), ==, UINT32_MAX);
    g_assert_cmphex(qtest_readb(qts, RTC_BASE + RTC_IRQ_STATUS), ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(qtest_readl(qts, RTC_BASE + RTC_COUNTER), ==, 0);
    g_assert_cmphex(qtest_readb(qts, RTC_BASE + RTC_IRQ_STATUS), ==, 3);
    g_assert_cmphex(qtest_readb(qts, RTC_BASE + RTC_CONTROL), ==, 0x21);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);

    qtest_writeb(qts, RTC_BASE + RTC_IRQ_ENABLE, 1);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, RTC_IRQ);
    qtest_writeb(qts, RTC_BASE + RTC_IRQ_STATUS, 3);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, RTC_IRQ);
    g_assert_cmphex(qtest_readb(qts, RTC_BASE + RTC_IRQ_STATUS), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);

    qtest_writeb(qts, RTC_BASE + RTC_BACKUP, 0x52);
    qtest_writeb(qts, RTC_BASE + RTC_KEY, 0);
    qtest_writel(qts, RTC_BASE + RTC_DETECT, 1);
    qtest_clock_step(qts, 1000000000);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readb(qts, RTC_BASE + RTC_IRQ_STATUS), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RTC_BASE + RTC_DETECT), ==, 0xc000000);
    g_assert_cmphex(qtest_readb(qts, RTC_BASE + RTC_BACKUP), ==, 0x52);
    g_assert_cmpuint(qtest_readl(qts, RTC_BASE + RTC_COUNTER), ==, 1);
    qtest_clock_step(qts, 1000000000);
    g_assert_cmpuint(qtest_readl(qts, RTC_BASE + RTC_COUNTER), ==, 2);
    qtest_quit(qts);
}

static void test_i2c(void)
{
    QTestState *qts;

    if (!qtest_has_device("at24c-eeprom")) {
        g_test_skip("AT24C EEPROM model is unavailable");
        return;
    }
    qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
                     "-device at24c-eeprom,bus=i2c0,address=0x50,rom-size=256");

    g_assert_cmphex(qtest_readl(qts, I2C_BASE + I2C_CONTROL), ==, 0x6f);
    g_assert_cmphex(qtest_readl(qts, I2C_BASE + I2C_STATUS), ==, 0x6);
    qtest_writel(qts, PLIC_BASE + I2C_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE + (I2C_IRQ / 32) * 4,
                 1 << (I2C_IRQ % 32));
    qtest_writel(qts, I2C_BASE + I2C_CONTROL, 0x53);
    qtest_writel(qts, I2C_BASE + I2C_TARGET, 0x50);
    qtest_writel(qts, I2C_BASE + I2C_IRQ_MASK, I2C_IRQ_STOP | I2C_IRQ_ABORT);
    qtest_writel(qts, I2C_BASE + I2C_ENABLE, 1);
    qtest_writel(qts, I2C_BASE + I2C_DATA, 0x23);
    qtest_writel(qts, I2C_BASE + I2C_DATA, I2C_STOP | 0xaf);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, I2C_IRQ);
    qtest_writel(qts, I2C_BASE + I2C_IRQ_CLEAR, I2C_IRQ_STOP);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, I2C_IRQ);

    qtest_writel(qts, I2C_BASE + I2C_DATA, 0x23);
    qtest_writel(qts, I2C_BASE + I2C_DATA, I2C_READ | I2C_RESTART | I2C_STOP);
    g_assert_cmpuint(qtest_readl(qts, I2C_BASE + I2C_RX_COUNT), ==, 1);
    g_assert_cmphex(qtest_readb(qts, I2C_BASE + I2C_DATA), ==, 0xaf);
    g_assert_cmpuint(qtest_readl(qts, I2C_BASE + I2C_RX_COUNT), ==, 0);

    qtest_writel(qts, I2C_BASE + I2C_ENABLE, 0);
    qtest_writel(qts, I2C_BASE + I2C_TARGET, 0x51);
    qtest_writel(qts, I2C_BASE + I2C_ENABLE, 1);
    qtest_writel(qts, I2C_BASE + I2C_DATA, I2C_STOP);
    g_assert_cmphex(qtest_readl(qts, I2C_BASE + I2C_ABORT), ==, 1);
    g_assert_cmphex(qtest_readl(qts, I2C_BASE + I2C_IRQ_RAW) & I2C_IRQ_ABORT,
                    ==, I2C_IRQ_ABORT);
    qtest_writel(qts, I2C_BASE + I2C_IRQ_CLEAR, I2C_IRQ_ABORT);
    g_assert_cmphex(qtest_readl(qts, I2C_BASE + I2C_ABORT), ==, 0);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, I2C_BASE + I2C_ENABLE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, I2C_BASE + I2C_TARGET), ==, 0x5a);
    qtest_quit(qts);
}

static void test_qspi(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
                                "-device w25q64,bus=qspi0");

    g_assert_cmphex(qtest_readl(qts, QSPI_BASE), ==, 0);
    qtest_writel(qts, CMU_QSPI0, 0x3000);
    g_assert_cmphex(qtest_readl(qts, QSPI_BASE), ==, 0x00090001);
    g_assert_cmphex(qtest_readl(qts, QSPI_BASE + QSPI_ISTS), ==, 0x32);
    qtest_writel(qts, PLIC_BASE + QSPI_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE + (QSPI_IRQ / 32) * 4,
                 1 << (QSPI_IRQ % 32));
    qtest_writel(qts, QSPI_BASE + QSPI_CFG, 0x83);
    qtest_writel(qts, QSPI_BASE + QSPI_ICR, QSPI_DONE);
    qtest_writel(qts, QSPI_BASE + QSPI_TBC, 4);
    qtest_writel(qts, QSPI_BASE + QSPI_TWC, 1);
    qtest_writel(qts, QSPI_BASE + QSPI_TCFG, QSPI_START | 0x104);
    qtest_writeb(qts, QSPI_BASE + QSPI_TXD, 0x9f);
    g_assert_cmphex(qtest_readl(qts, QSPI_BASE + QSPI_FSTS), ==, 0x10000);
    g_assert_cmphex(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);
    qtest_writel(qts, CMU_QSPI0, 0x3100);
    g_assert_cmphex(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, QSPI_IRQ);
    g_assert_cmphex(qtest_readw(qts, QSPI_BASE + QSPI_RXD), ==, 0x40ef);
    g_assert_cmphex(qtest_readb(qts, QSPI_BASE + QSPI_RXD), ==, 0x17);
    qtest_writel(qts, QSPI_BASE + QSPI_ISTS, QSPI_DONE);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, QSPI_IRQ);
    g_assert_cmphex(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);

    qtest_writel(qts, QSPI_BASE + QSPI_TBC, 4);
    qtest_writel(qts, QSPI_BASE + QSPI_TWC, 4);
    qtest_writel(qts, QSPI_BASE + QSPI_TCFG, QSPI_START | 0x144);
    qtest_writel(qts, QSPI_BASE + QSPI_TXD, 0x00000003);
    qtest_writel(qts, QSPI_BASE + QSPI_ISTS, QSPI_DONE);
    qtest_writel(qts, QSPI_BASE + QSPI_TBC, 80);
    qtest_writel(qts, QSPI_BASE + QSPI_TWC, 0);
    qtest_writel(qts, QSPI_BASE + QSPI_TCFG, QSPI_START | 0x144);
    g_assert_cmphex(qtest_readl(qts, QSPI_BASE + QSPI_FSTS), ==, 64);
    g_assert_cmphex(qtest_readl(qts, QSPI_BASE + QSPI_TCFG) & QSPI_START,
                    ==, QSPI_START);
    for (unsigned index = 0; index < 20; index++) {
        g_assert_cmphex(qtest_readl(qts, QSPI_BASE + QSPI_RXD), ==, UINT32_MAX);
    }
    g_assert_cmphex(qtest_readl(qts, QSPI_BASE + QSPI_FSTS), ==, 0);
    g_assert_cmphex(qtest_readl(qts, QSPI_BASE + QSPI_TCFG), ==, 0x144);
    g_assert_cmphex(qtest_readl(qts, QSPI_BASE + QSPI_ISTS) & QSPI_DONE,
                    ==, QSPI_DONE);
    qtest_writel(qts, QSPI_BASE + QSPI_TCFG, 0x1c4);
    qtest_writel(qts, CMU_QSPI0, 0x1100);
    qtest_writel(qts, CMU_QSPI0, 0x3100);
    g_assert_cmphex(qtest_readl(qts, QSPI_BASE + QSPI_CFG), ==, 0x80);
    g_assert_cmphex(qtest_readl(qts, QSPI_BASE + QSPI_ICR), ==, 0);
    qtest_writeb(qts, QSPI_BASE + QSPI_TXD, 0x11);
    qtest_writel(qts, QSPI_BASE + QSPI_CFG, 0x80000083);
    g_assert_cmphex(qtest_readl(qts, QSPI_BASE + QSPI_CFG), ==, 0x83);
    g_assert_cmphex(qtest_readl(qts, QSPI_BASE + QSPI_FSTS), ==, 0);
    qtest_quit(qts);
}

static uint32_t nand_xfer(QTestState *qts, uint32_t command,
                          unsigned tx_bytes, unsigned rx_bytes)
{
    uint32_t response = 0;

    qtest_writel(qts, QSPI_BASE + QSPI_TBC, tx_bytes + rx_bytes);
    qtest_writel(qts, QSPI_BASE + QSPI_TWC, tx_bytes);
    qtest_writel(qts, QSPI_BASE + QSPI_TCFG, QSPI_START | 0x104);
    for (unsigned index = 0; index < tx_bytes; index++) {
        qtest_writeb(qts, QSPI_BASE + QSPI_TXD, command >> (index * 8));
    }
    for (unsigned index = 0; index < rx_bytes; index++) {
        response |= (uint32_t)qtest_readb(qts, QSPI_BASE + QSPI_RXD) <<
                    (index * 8);
    }
    return response;
}

static void test_spi_nand(void)
{
    g_autofree char *path = NULL;
    uint8_t page[NAND_PAGE];
    int fd = g_file_open_tmp("qemu-d213-nand-XXXXXX", &path, NULL);
    QTestState *qts;

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, NAND_IMAGE), ==, 0);
    memset(page, 0xff, sizeof(page));
    g_assert_cmpint(write(fd, page, sizeof(page)), ==, sizeof(page));
    close(fd);
    qts = qtest_initf("-M artinchip-d21x-d213ecv-demo "
                      "-drive if=none,format=raw,id=nand,file=%s "
                      "-device w25n01gv,bus=qspi0,drive=nand", path);
    qtest_writel(qts, CMU_QSPI0, 0x3100);
    qtest_writel(qts, QSPI_BASE + QSPI_CFG, 0x83);
    g_assert_cmphex(nand_xfer(qts, 0x9f, 2, 3), ==, 0x21aaef);
    g_assert_cmphex(nand_xfer(qts, 0xa00f, 2, 1), ==, 0x7c);
    nand_xfer(qts, 0x06, 1, 0);
    nand_xfer(qts, 0xd8, 4, 0);
    g_assert_cmphex(nand_xfer(qts, 0xc00f, 2, 1), ==, 0x05);
    qtest_clock_step(qts, 2000000);
    nand_xfer(qts, 0xa01f, 3, 0);

    nand_xfer(qts, 0x06, 1, 0);
    nand_xfer(qts, 0xa5000002, 4, 0);
    nand_xfer(qts, 0x5a000884, 4, 0);
    nand_xfer(qts, 0x10, 4, 0);
    g_assert_cmphex(nand_xfer(qts, 0xc00f, 2, 1), ==, 0x01);
    qtest_clock_step(qts, 250000);
    nand_xfer(qts, 0x13, 4, 0);
    g_assert_cmphex(nand_xfer(qts, 0xc00f, 2, 1) & 1, ==, 1);
    qtest_clock_step(qts, 50000);
    g_assert_cmphex(nand_xfer(qts, 0x03, 4, 1), ==, 0xa5);
    g_assert_cmphex(nand_xfer(qts, 0x000803, 4, 1), ==, 0x5a);

    nand_xfer(qts, 0x06, 1, 0);
    nand_xfer(qts, 0x5a000002, 4, 0);
    nand_xfer(qts, 0x10, 4, 0);
    qtest_clock_step(qts, 250000);
    nand_xfer(qts, 0x13, 4, 0);
    qtest_clock_step(qts, 50000);
    g_assert_cmphex(nand_xfer(qts, 0x03, 4, 1), ==, 0);

    nand_xfer(qts, 0x06, 1, 0);
    nand_xfer(qts, 0xd8, 4, 0);
    qtest_clock_step(qts, 2000000);
    g_assert_cmphex(nand_xfer(qts, 0xc00f, 2, 1), ==, 0);
    qtest_quit(qts);

    fd = open(path, O_RDONLY);
    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(lseek(fd, NAND_PAGE, SEEK_SET), ==, NAND_PAGE);
    g_assert_cmpint(read(fd, page, sizeof(page)), ==, sizeof(page));
    for (unsigned index = 0; index < sizeof(page); index++) {
        g_assert_cmphex(page[index], ==, 0xff);
    }
    close(fd);
    unlink(path);
}

static void test_adcim(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    g_assert_cmphex(qtest_readl(qts, CMU_ADCIM), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ADCIM_CALCSR), ==, 0);
    qtest_writel(qts, CMU_ADCIM, 0x3100);
    g_assert_cmphex(qtest_readl(qts, ADCIM_CALCSR), ==, 0x08002f00);
    g_assert_cmphex(qtest_readl(qts, ADCIM_FIFOSTS), ==, 0x40);
    g_assert_cmphex(qtest_readl(qts, ADCIM_DATA), ==, 0x00100000);
    g_assert_cmphex(qtest_readl(qts, ADCIM_GAIN), ==, 0x70010000);
    qtest_writel(qts, ADCIM_MCSR, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, ADCIM_MCSR), ==, 0xff00);
    qtest_writel(qts, ADCIM_CALCSR, 0x84212f00);
    g_assert_cmphex(qtest_readl(qts, ADCIM_CALCSR), ==, 0x04212f00);
    qtest_writel(qts, ADCIM_CALCSR, 0x08002f03);
    g_assert_cmphex(qtest_readl(qts, ADCIM_MCSR), ==, 0x1ff00);
    g_assert_cmphex(qtest_readl(qts, ADCIM_CALCSR), ==, 0x04212f03);
    qtest_clock_step(qts, 500);
    qtest_writel(qts, CMU_ADCIM, 0x3000);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, ADCIM_CALCSR), ==, 0x04212f03);
    qtest_writel(qts, CMU_ADCIM, 0x3100);
    qtest_clock_step(qts, 2000);
    g_assert_cmphex(qtest_readl(qts, ADCIM_CALCSR), ==, 0x08002f02);
    g_assert_cmphex(qtest_readl(qts, ADCIM_MCSR), ==, 0xff00);

    qtest_writel(qts, ADCIM_CALCSR, 0x08002f01);
    qtest_writel(qts, CMU_ADCIM, 0x1100);
    g_assert_cmphex(qtest_readl(qts, ADCIM_CALCSR), ==, 0);
    qtest_writel(qts, CMU_ADCIM, 0x3100);
    qtest_clock_step(qts, 2000);
    g_assert_cmphex(qtest_readl(qts, ADCIM_CALCSR), ==, 0x08002f00);
    g_assert_cmphex(qtest_readl(qts, ADCIM_MCSR), ==, 0);
    qtest_quit(qts);
}

static void test_gpai(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");
    const uint64_t claim = PLIC_BASE + PLIC_M_CLAIM;
    const unsigned irq_enable = PLIC_M_ENABLE + 4 * (GPAI_IRQ / 32);

    g_assert_cmphex(qtest_readl(qts, GPAI_BASE + 0xffc), ==, 0);
    qtest_qmp_assert_success(qts, "{'execute':'qom-set','arguments':{"
                             "'path':'/machine/soc/gpai',"
                             "'property':'channel7-sample-code',"
                             "'value':1335}}");
    qtest_writel(qts, PLIC_BASE + GPAI_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + irq_enable, BIT(GPAI_IRQ % 32));
    qtest_writel(qts, CMU_GPAI, 0x3000);
    g_assert_cmphex(qtest_readl(qts, GPAI_BASE + 0xffc), ==, 0x100);
    qtest_writel(qts, GPAI_BASE, BIT(15) | BIT(0));
    qtest_writel(qts, GPAI_BASE + 4, BIT(7));
    qtest_writel(qts, GPAI_CH7 + 0x04, BIT(0));
    qtest_writel(qts, GPAI_CH7 + 0x20, 0x100);
    qtest_writel(qts, GPAI_CH7, 0x2f01);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);
    qtest_clock_step(qts, 3000);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, GPAI_IRQ);
    g_assert_cmphex(qtest_readl(qts, GPAI_CH7 + 0x20), ==, 0x01000100);
    g_assert_cmpuint(qtest_readl(qts, GPAI_CH7 + 0x24), ==, 1335);
    qtest_writel(qts, GPAI_CH7 + 0x04, BIT(16) | BIT(0));
    qtest_writel(qts, claim, GPAI_IRQ);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);
    qtest_writel(qts, CMU_GPAI, 0x2000);
    g_assert_cmphex(qtest_readl(qts, GPAI_BASE + 0xffc), ==, 0);
    qtest_writel(qts, CMU_GPAI, 0x3000);
    g_assert_cmphex(qtest_readl(qts, GPAI_BASE), ==, BIT(15) | BIT(0));
    qtest_writel(qts, CMU_GPAI, 0x1000);
    qtest_writel(qts, CMU_GPAI, 0x3000);
    g_assert_cmphex(qtest_readl(qts, GPAI_BASE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GPAI_CH7 + 0x20), ==, 0);
    qtest_quit(qts);
}

static void gt911_read_registers(QTestState *qts, uint16_t reg,
                                  uint8_t *data, size_t size)
{
    qtest_writel(qts, I2C3_BASE + I2C_DATA, reg >> 8);
    qtest_writel(qts, I2C3_BASE + I2C_DATA, reg & 0xff);
    for (size_t index = 0; index < size; index++) {
        qtest_writel(qts, I2C3_BASE + I2C_DATA, I2C_READ |
                     (index == 0 ? I2C_RESTART : 0) |
                     (index == size - 1 ? I2C_STOP : 0));
        data[index] = qtest_readb(qts, I2C3_BASE + I2C_DATA);
    }
}

static void gt911_ack_report(QTestState *qts)
{
    qtest_writel(qts, I2C3_BASE + I2C_DATA, 0x81);
    qtest_writel(qts, I2C3_BASE + I2C_DATA, 0x4e);
    qtest_writel(qts, I2C3_BASE + I2C_DATA, I2C_STOP);
    qtest_writel(qts, GPIO_BASE + GPIO_IRQ_ST, 1 << 9);
}

static void test_gt911(void)
{
    static const uint8_t id[] = { '9', '1', '1', 0 };
    static const uint8_t config[] = { 'A', 0x00, 0x04, 0x58, 0x02, 5, 1 };
    static const uint8_t press[] = { 0x81, 0, 0x00, 0x01, 0x2c, 0x01, 1, 0 };
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");
    QTestState *target;
    uint8_t data[sizeof(press)];
    int64_t source_time;

    qtest_writel(qts, I2C3_BASE + I2C_CONTROL, 0x53);
    qtest_writel(qts, I2C3_BASE + I2C_TARGET, 0x5d);
    qtest_writel(qts, I2C3_BASE + I2C_ENABLE, 1);
    gt911_read_registers(qts, 0x8140, data, sizeof(id));
    g_assert_cmpmem(data, sizeof(id), id, sizeof(id));
    gt911_read_registers(qts, 0x8047, data, sizeof(config));
    g_assert_cmpmem(data, sizeof(config), config, sizeof(config));

    qtest_writel(qts, GPIO_BASE + GPIO_PIN0 + 9 * 4, 0x10001);
    qtest_writel(qts, GPIO_BASE + GPIO_IRQ_EN, 1 << 9);
    qtest_qmp_assert_success(qts,
        "{'execute':'input-send-event','arguments':{'events':["
        "{'type':'abs','data':{'axis':'x','value':8192}},"
        "{'type':'abs','data':{'axis':'y','value':16384}},"
        "{'type':'btn','data':{'button':'left','down':true}}]}}");
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IRQ_ST), ==, 1 << 9);
    gt911_read_registers(qts, 0x814e, data, sizeof(press));
    g_assert_cmpmem(data, sizeof(press), press, sizeof(press));
    qtest_qmp_assert_success(qts,
        "{'execute':'input-send-event','arguments':{'events':["
        "{'type':'btn','data':{'button':'left','down':false}}]}}");
    gt911_read_registers(qts, 0x814e, data, 1);
    g_assert_cmphex(data[0], ==, 0x81);
    gt911_ack_report(qts);
    gt911_read_registers(qts, 0x814e, data, 1);
    g_assert_cmphex(data[0], ==, 0);
    qtest_clock_step(qts, 8000000);
    gt911_read_registers(qts, 0x814e, data, 1);
    g_assert_cmphex(data[0], ==, 0x80);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IRQ_ST), ==, 1 << 9);

    qtest_qmp_assert_success(qts,
        "{'execute':'qom-set','arguments':{'path':'/machine/touchscreen',"
        "'property':'contact-size','value':37}}");
    qtest_qmp_assert_success(qts,
        "{'execute':'input-send-event','arguments':{'events':["
        "{'type':'btn','data':{'button':'left','down':true}}]}}");
    qtest_qmp_assert_success(qts,
        "{'execute':'qom-set','arguments':{'path':'/machine/touchscreen',"
        "'property':'contact-size','value':51}}");
    source_time = qtest_clock_step(qts, 1);
    target = qtest_init("-M artinchip-d21x-d213ecv-demo -incoming defer");
    artinchip_migrate(qts, target);
    qtest_quit(qts);
    qts = target;
    g_autoptr(QDict) size_reply = qtest_qmp(qts,
        "{'execute':'qom-get','arguments':{'path':'/machine/touchscreen',"
        "'property':'contact-size'}}");
    g_assert_cmpuint(qdict_get_int(size_reply, "return"), ==, 51);
    qtest_clock_set(qts, source_time);
    gt911_ack_report(qts);
    qtest_clock_step(qts, 8000000);
    gt911_read_registers(qts, 0x814e, data, sizeof(press));
    g_assert_cmphex(data[0], ==, 0x81);
    g_assert_cmpuint(data[6], ==, 37);
    g_assert_cmpuint(data[7], ==, 0);

    qtest_writel(qts, GPIO_BASE + GPIO_PIN0 + 8 * 4, 0x20001);
    qtest_writel(qts, I2C3_BASE + I2C_DATA, I2C_STOP);
    g_assert_cmphex(qtest_readl(qts, I2C3_BASE + I2C_ABORT), ==, 1);
    qtest_writel(qts, I2C3_BASE + I2C_IRQ_CLEAR, I2C_IRQ_ABORT);
    qtest_writel(qts, GPIO_BASE + GPIO_OUT_SET, 1 << 8);
    qtest_writel(qts, GPIO_BASE + GPIO_PIN0 + 8 * 4, 0x10001);
    gt911_read_registers(qts, 0x8140, data, sizeof(id));
    g_assert_cmpmem(data, sizeof(id), id, sizeof(id));
    gt911_read_registers(qts, 0x814e, data, 1);
    g_assert_cmphex(data[0], ==, 0);

    qtest_writel(qts, GPIO_BASE + GPIO_OUT_CLR, BIT(8));
    qtest_writel(qts, GPIO_BASE + GPIO_PIN0 + 8 * 4, 0x20001);
    qtest_writel(qts, GPIO_BASE + GPIO_OUT_SET, BIT(9));
    qtest_writel(qts, GPIO_BASE + GPIO_PIN0 + 9 * 4, 0x20001);
    qtest_writel(qts, GPIO_BASE + GPIO_OUT_SET, BIT(8));
    qtest_writel(qts, GPIO_BASE + GPIO_PIN0 + 9 * 4, 0x10001);
    qtest_writel(qts, I2C3_BASE + I2C_DATA, I2C_STOP);
    g_assert_cmphex(qtest_readl(qts, I2C3_BASE + I2C_ABORT), ==, 1);
    qtest_writel(qts, I2C3_BASE + I2C_IRQ_CLEAR, I2C_IRQ_ABORT);
    qtest_writel(qts, I2C3_BASE + I2C_ENABLE, 0);
    qtest_writel(qts, I2C3_BASE + I2C_TARGET, 0x14);
    qtest_writel(qts, I2C3_BASE + I2C_ENABLE, 1);
    gt911_read_registers(qts, 0x8140, data, sizeof(id));
    g_assert_cmpmem(data, sizeof(id), id, sizeof(id));
    qtest_quit(qts);
}

static void test_tsen(void)
{
    const uint32_t cmu = 0x180209ac;
    const uint32_t base = 0x19253000;
    const unsigned irq = 94;
    const uint32_t cfg = base + 0x100;
    const uint32_t status = base + 0x110;
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    qtest_writel(qts, cmu, 0x3000);
    g_assert_cmphex(qtest_readl(qts, base), ==, 0);
    qtest_writel(qts, PLIC_BASE + irq * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE + (irq / 32) * 4,
                 1U << (irq % 32));
    qtest_writel(qts, base + 4, 1);
    qtest_writel(qts, status, 3);
    qtest_writel(qts, cfg, 0xff01);
    qtest_writel(qts, base, 0x0011ff01);
    qtest_writel(qts, cmu, 0x2000);
    qtest_clock_step(qts, 50000);
    g_assert_cmphex(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);
    qtest_writel(qts, cmu, 0x3000);
    g_assert_cmphex(qtest_readl(qts, status), ==, 3);
    qtest_clock_step(qts, 50000);
    g_assert_cmphex(qtest_readl(qts, cfg), ==, 0xff00);
    g_assert_cmphex(qtest_readl(qts, base + 0x10c), ==, 1930);
    g_assert_cmphex(qtest_readl(qts, base + 4), ==, 0x10001);
    g_assert_cmphex(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, irq);
    qtest_writel(qts, status, 0x10003);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, irq);
    g_assert_cmphex(qtest_readl(qts, base + 4), ==, 1);

    qtest_writel(qts, base + 0x104, 2400);
    qtest_writel(qts, cfg, 0xff02);
    qtest_clock_step(qts, 101000);
    g_assert_cmphex(qtest_readl(qts, status), ==, 0x10003);
    qtest_clock_step(qts, 101000);
    g_assert_cmphex(qtest_readl(qts, status), ==, 0x30003);
    qtest_writel(qts, cmu, 0x1000);
    qtest_writel(qts, cmu, 0x3000);
    qtest_clock_step(qts, 101000);
    g_assert_cmphex(qtest_readl(qts, status), ==, 0);
    qtest_quit(qts);
}

static void test_usb_host(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    qtest_writel(qts, 0x18020800, 0x3000);
    qtest_writel(qts, 0x18020420, 0x3000);
    g_assert_cmphex(qtest_readl(qts, 0x10210000), ==, 0);
    qtest_writel(qts, SYSCFG_BASE + SYSCFG_USB0, 0);
    g_assert_cmphex(qtest_readb(qts, 0x10210000), ==, 0x10);
    qtest_writel(qts, 0x18020420, 0);
    for (unsigned index = 0; index < 2; index++) {
        uint32_t base = 0x10210000 + index * 0x10000;
        uint32_t host_clock = 0x18020420 + index * 4;
        uint32_t phy_clock = 0x18020430 + index * 4;

        g_assert_cmphex(qtest_readl(qts, base), ==, 0);
        qtest_writel(qts, host_clock, 0x3000);
        qtest_writel(qts, phy_clock, 0x2100);
        g_assert_cmphex(qtest_readb(qts, base), ==, 0x10);
        g_assert_cmphex(qtest_readl(qts, base + 4) & 0xf, ==, 1);
        g_assert_cmphex(qtest_readl(qts, base + 0x400), ==, 0x10);
        qtest_writel(qts, base + 0x94, 0x007f0020);
        qtest_writel(qts, base + 0x800, 0xe01);
        qtest_writel(qts, base + 0x818, 0xa02);
        g_assert_cmphex(qtest_readl(qts, base + 0x94), ==, 0x007f0020);
        g_assert_cmphex(qtest_readl(qts, base + 0x800), ==, 0xe01);
        g_assert_cmphex(qtest_readl(qts, base + 0x818), ==, 0xa02);

        qtest_writel(qts, phy_clock, 0x2000);
        g_assert_cmphex(qtest_readl(qts, base + 0x818), ==, 0);
        qtest_writel(qts, phy_clock, 0x2100);
        g_assert_cmphex(qtest_readl(qts, base + 0x818), ==, 0xa02);
        qtest_writel(qts, phy_clock, 0x100);
        qtest_writel(qts, phy_clock, 0x2100);
        g_assert_cmphex(qtest_readl(qts, base + 0x818), ==, 0);

        qtest_writel(qts, base + 0x18, 0x3f);
        g_assert_cmphex(qtest_readl(qts, base + 0x18), ==, 0x3f);
        qtest_writel(qts, host_clock, 0x1000);
        g_assert_cmphex(qtest_readl(qts, base), ==, 0);
        qtest_writel(qts, host_clock, 0x3000);
        g_assert_cmphex(qtest_readl(qts, base + 0x18), ==, 0);
        g_assert_cmphex(qtest_readl(qts, base + 0x94), ==, 0);
    }
    qtest_writel(qts, SYSCFG_BASE + SYSCFG_USB0, 1);
    g_assert_cmphex(qtest_readl(qts, 0x10210000), ==, 0);
    g_assert_cmphex(qtest_readb(qts, 0x10220000), ==, 0x10);
    qtest_quit(qts);
}

static void test_dvp(void)
{
    static const uint8_t frame[] = { 10, 30, 11, 31, 12, 32, 13, 33,
                                     14, 34, 15, 35, 16, 36, 17, 37 };
    g_autofree char *dir = g_dir_make_tmp("qemu-dvp-XXXXXX", NULL);
    g_autofree char *path = g_build_filename(dir, "video", NULL);
    const uint32_t luma = DDR_BASE + 0x1000, chroma = DDR_BASE + 0x2000;
    QTestState *qts = qtest_initf("-M artinchip-d21x-d213ecv-demo "
        "-device tp2825,id=decoder,bus=i2c0,address=0x44,signal-locked=on,"
        "output=/machine/soc/dvp "
        "-chardev socket,id=video,path=%s,server=on,wait=off "
        "-device digital-video-input,chardev=video,sink=decoder,"
        "encoding=bt656,width=4,height=2", path);
    int fd = unix_connect(path, &error_abort);

    qtest_writel(qts, I2C_BASE + I2C_CONTROL, 0x53);
    qtest_writel(qts, I2C_BASE + I2C_TARGET, 0x44);
    qtest_writel(qts, I2C_BASE + I2C_ENABLE, 1);
    qtest_writel(qts, I2C_BASE + I2C_DATA, 0xfe);
    qtest_writel(qts, I2C_BASE + I2C_DATA, I2C_READ | I2C_RESTART);
    qtest_writel(qts, I2C_BASE + I2C_DATA, I2C_READ | I2C_STOP);
    g_assert_cmphex(qtest_readb(qts, I2C_BASE + I2C_DATA), ==, 0x28);
    g_assert_cmphex(qtest_readb(qts, I2C_BASE + I2C_DATA), ==, 0x25);
    qtest_writel(qts, I2C_BASE + I2C_DATA, 0x01);
    qtest_writel(qts, I2C_BASE + I2C_DATA, I2C_READ | I2C_RESTART | I2C_STOP);
    g_assert_cmphex(qtest_readb(qts, I2C_BASE + I2C_DATA), ==, 0x60);

    qtest_writel(qts, CMU_DVP, 0x3100);
    qtest_writel(qts, PLIC_BASE + DVP_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE + 4, BIT(DVP_IRQ - 32));
    qtest_writel(qts, DVP_BASE, 0x2029);
    qtest_writel(qts, DVP_BASE + 0x100, BIT(6) | BIT(2) | BIT(1));
    qtest_writel(qts, DVP_BASE + 0x120, 7 << 16);
    qtest_writel(qts, DVP_BASE + 0x128, 1 << 16);
    qtest_writel(qts, DVP_BASE + 0x140, luma);
    qtest_writel(qts, DVP_BASE + 0x144, chroma);
    qtest_writel(qts, DVP_BASE + 0x150, 8);
    qtest_writel(qts, DVP_BASE + 0x154, 4);
    qtest_writel(qts, DVP_BASE + 0x13c, 1);
    qtest_writel(qts, DVP_BASE + 0x138, 1);
    g_assert_cmpint(send(fd, frame, sizeof(frame), 0), ==, sizeof(frame));
    for (unsigned retry = 0; retry < 500; retry++) {
        if (qtest_readl(qts, DVP_BASE + 0x104) & BIT(2)) {
            break;
        }
        g_usleep(1000);
    }
    g_assert_cmphex(qtest_readl(qts, DVP_BASE + 0x104), ==, BIT(7) | BIT(2));
    g_assert_cmphex(qtest_readl(qts, luma), ==, 0x0d0c0b0a);
    g_assert_cmphex(qtest_readl(qts, luma + 8), ==, 0x11100f0e);
    g_assert_cmphex(qtest_readl(qts, chroma), ==, 0x21201f1e);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, DVP_IRQ);
    qtest_writel(qts, DVP_BASE + 0x104, BIT(7) | BIT(2));
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, DVP_IRQ);
    qtest_writel(qts, DVP_BASE + 0x140, UDC_BASE);
    qtest_writel(qts, DVP_BASE + 0x13c, 1);
    g_assert_cmphex(qtest_readl(qts, DVP_BASE + 0x158), ==, luma);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, DVP_BASE + 0x104), ==, BIT(7) | BIT(1));
    g_assert_cmphex(qtest_readl(qts, DVP_BASE + 0x158), ==, UDC_BASE);
    g_assert_cmpint(send(fd, frame, sizeof(frame), 0), ==, sizeof(frame));
    for (unsigned retry = 0; retry < 500; retry++) {
        if (qtest_readl(qts, DVP_BASE + 0x104) & BIT(6)) {
            break;
        }
        g_usleep(1000);
    }
    g_assert_cmphex(qtest_readl(qts, DVP_BASE + 0x104) & BIT(6), ==, BIT(6));
    qtest_writel(qts, CMU_DVP, 0x1100);
    qtest_writel(qts, CMU_DVP, 0x3100);
    g_assert_cmphex(qtest_readl(qts, DVP_BASE + 0x104), ==, 0);
    close(fd);
    qtest_quit(qts);
    g_rmdir(dir);
}

static uint32_t udc_host_submit(QTestState *qts, uint32_t qh, unsigned ep,
                                unsigned addr, unsigned pid, unsigned size,
                                uint32_t buffer)
{
    const uint32_t host = 0x10220000;
    uint32_t qtd = qh + 0x80;
    uint32_t token = (size << 16) | (pid << 8) | 0xc80;

    qtest_writel(qts, host + 0x10, 1);
    qtest_clock_step(qts, 2000000);
    qtest_writel(qts, qh, qh | 2);
    qtest_writel(qts, qh + 4, ((ep ? 512 : 64) << 16) | 0xe000 |
                 (ep << 8) | addr);
    qtest_writel(qts, qh + 8, BIT(30));
    qtest_writel(qts, qh + 0x10, qtd);
    qtest_writel(qts, qh + 0x14, 1);
    qtest_writel(qts, qtd, 1);
    qtest_writel(qts, qtd + 4, 1);
    qtest_writel(qts, qtd + 8, token);
    qtest_writel(qts, qtd + 12, buffer);
    qtest_writel(qts, host + 0x28, qh);
    qtest_writel(qts, host + 0x10, 0x21);
    qtest_clock_step(qts, 2000000);
    return qtd + 8;
}

static void udc_host_token(QTestState *qts, uint32_t qh, unsigned ep,
                           unsigned addr, unsigned pid, unsigned size,
                           uint32_t buffer)
{
    uint32_t token = udc_host_submit(qts, qh, ep, addr, pid, size, buffer);

    g_assert_cmphex(qtest_readl(qts, token) & 0x7fff00f8, ==, 0);
}

static void test_udc(void)
{
    const uint32_t host = 0x10220000;
    const uint32_t setup = DDR_BASE + 0x9000;
    const uint32_t guest = DDR_BASE + 0xa000;
    const uint32_t peer = DDR_BASE + 0xb000;
    const uint32_t qh = DDR_BASE + 0xc000;
    const uint32_t periodic_qh = qh + 0xd00;
    const uint32_t periodic_qtd = periodic_qh + 0x80;
    const uint32_t frame_list = DDR_BASE + 0xe000;
    uint32_t frames[1024];
    uint8_t bulk_in[520];
    uint8_t received[sizeof(bulk_in)];
    uint32_t pending_token;
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
        "-device artinchip-usb-gadget,bus=usb-bus.1,port=1,"
        "udc=/machine/soc/udc");

    g_assert_cmphex(qtest_readl(qts, UDC_BASE), ==, 0);
    qtest_writel(qts, CMU_UDC, 0x3000);
    qtest_writel(qts, 0x18020430, 0x2100);
    g_assert_cmphex(qtest_readl(qts, UDC_BASE), ==, BIT(2));
    qtest_writel(qts, 0x18020424, 0x3000);
    qtest_writel(qts, host + 0x50, 1);
    qtest_writel(qts, PLIC_BASE + UDC_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE + 4, BIT(UDC_IRQ - 32));
    qtest_writel(qts, UDC_BASE + 0x004, BIT(11) | BIT(9));
    qtest_writel(qts, UDC_BASE + 0x014, BIT(19) | BIT(18) | BIT(13) | BIT(12));
    qtest_writel(qts, UDC_BASE + 0x320, guest);
    qtest_writel(qts, UDC_BASE + 0x2c0, 0x60080008);
    qtest_writel(qts, UDC_BASE + 0x240, BIT(31) | BIT(26));
    qtest_writel(qts, UDC_BASE + 0x204, 0);
    g_assert_cmphex(qtest_readl(qts, host + 0x54) & 1, ==, 1);
    qtest_writel(qts, host + 0x54, 0x1100);
    qtest_clock_step(qts, 50000000);
    qtest_writel(qts, host + 0x54, 0x1000);
    g_assert_cmphex(qtest_readl(qts, host + 0x54) & 5, ==, 5);
    g_assert_cmphex(qtest_readl(qts, UDC_BASE + 0x010), ==, 0x3000);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, UDC_IRQ);
    qtest_writel(qts, UDC_BASE + 0x010, 0x3000);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, UDC_IRQ);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);

    qtest_writel(qts, UDC_BASE + 0x210, 0xd);
    qtest_writel(qts, UDC_BASE + 0x20c, 0x5);
    qtest_writel(qts, UDC_BASE + 0x218, 0x30003);
    qtest_writel(qts, setup, 0x00050500);
    qtest_writel(qts, setup + 4, 0);
    udc_host_token(qts, qh, 0, 0, 2, 8, setup);
    g_assert_cmphex(qtest_readl(qts, guest), ==, 0x00050500);
    g_assert_cmphex(qtest_readl(qts, UDC_BASE + 0x280), ==, BIT(3));
    qtest_writel(qts, UDC_BASE + 0x280, BIT(3));
    qtest_writel(qts, UDC_BASE + 0x200, BIT(23) | (5 << 4));
    g_assert_cmphex(qtest_readl(qts, UDC_BASE + 0x200), ==, 5 << 4);
    qtest_writel(qts, UDC_BASE + 0x2a0, BIT(19));
    qtest_writel(qts, UDC_BASE + 0x220, BIT(31) | BIT(26));
    udc_host_token(qts, qh + 0x100, 0, 0, 1, 0, peer);
    g_assert_cmphex(qtest_readl(qts, UDC_BASE + 0x260), ==, BIT(0));

    qtest_writel(qts, UDC_BASE + 0x320, guest);
    qtest_writel(qts, UDC_BASE + 0x2c0, 0x60080008);
    qtest_writel(qts, UDC_BASE + 0x240, BIT(31) | BIT(26));
    qtest_writel(qts, setup, 0x01000680);
    qtest_writel(qts, setup + 4, 8 << 16);
    udc_host_token(qts, qh + 0x500, 0, 5, 2, 8, setup);
    g_assert_cmphex(qtest_readl(qts, guest), ==, 0x01000680);
    qtest_writel(qts, UDC_BASE + 0x280, BIT(3));
    qtest_writel(qts, guest, 0x02000112);
    qtest_writel(qts, guest + 4, 0x40000000);
    qtest_writel(qts, UDC_BASE + 0x300, guest);
    qtest_writel(qts, UDC_BASE + 0x2a0, BIT(19) | 8);
    qtest_writel(qts, UDC_BASE + 0x220, BIT(31) | BIT(26));
    udc_host_token(qts, qh + 0x600, 0, 5, 1, 8, peer);
    g_assert_cmphex(qtest_readl(qts, peer), ==, 0x02000112);
    g_assert_cmphex(qtest_readl(qts, peer + 4), ==, 0x40000000);
    qtest_writel(qts, UDC_BASE + 0x2c0, BIT(19));
    qtest_writel(qts, UDC_BASE + 0x240, BIT(31) | BIT(26));
    udc_host_token(qts, qh + 0x700, 0, 5, 0, 0, peer);
    g_assert_cmphex(qtest_readl(qts, UDC_BASE + 0x280), ==, BIT(0));

    qtest_writel(qts, UDC_BASE + 0x2c4, BIT(19) | 4);
    qtest_writel(qts, UDC_BASE + 0x324, guest);
    qtest_writel(qts, UDC_BASE + 0x244, 0x84088200);
    qtest_writel(qts, peer, 0x31415926);
    udc_host_token(qts, qh + 0x200, 1, 5, 0, 4, peer);
    g_assert_cmphex(qtest_readl(qts, guest), ==, 0x31415926);
    g_assert_cmphex(qtest_readl(qts, UDC_BASE + 0x284), ==, BIT(0));

    for (unsigned index = 0; index < sizeof(bulk_in); index++) {
        bulk_in[index] = (index ^ (index >> 8)) & 0xff;
    }
    qtest_memwrite(qts, guest, bulk_in, sizeof(bulk_in));
    qtest_writel(qts, UDC_BASE + 0x304, guest);
    qtest_writel(qts, UDC_BASE + 0x2a4, (2 << 19) | sizeof(bulk_in));
    qtest_writel(qts, UDC_BASE + 0x224, 0x84088200);
    udc_host_token(qts, qh + 0xb00, 1, 5, 1, sizeof(bulk_in), peer);
    qtest_memread(qts, peer, received, sizeof(received));
    g_assert_cmpmem(received, sizeof(received), bulk_in, sizeof(bulk_in));
    g_assert_cmphex(qtest_readl(qts, UDC_BASE + 0x2a4), ==, 0);
    g_assert_cmphex(qtest_readl(qts, UDC_BASE + 0x264), ==, BIT(0));
    qtest_writel(qts, UDC_BASE + 0x264, BIT(0));

    qtest_writel(qts, host + 0x10, 1);
    qtest_clock_step(qts, 2000000);
    for (unsigned index = 0; index < ARRAY_SIZE(frames); index++) {
        frames[index] = cpu_to_le32(periodic_qh | 2);
    }
    qtest_memwrite(qts, frame_list, frames, sizeof(frames));
    qtest_writel(qts, periodic_qh, 1);
    qtest_writel(qts, periodic_qh + 4, (16 << 16) | 0x6105);
    qtest_writel(qts, periodic_qh + 8, BIT(30) | 1);
    qtest_writel(qts, periodic_qh + 0x10, periodic_qtd);
    qtest_writel(qts, periodic_qh + 0x14, 1);
    qtest_writel(qts, periodic_qtd, 1);
    qtest_writel(qts, periodic_qtd + 4, 1);
    qtest_writel(qts, periodic_qtd + 8, (8 << 16) | 0xd80);
    qtest_writel(qts, periodic_qtd + 12, peer);
    qtest_writel(qts, host + 0x24, frame_list);
    qtest_writel(qts, guest, 0x0001a1);
    qtest_writel(qts, guest + 4, 0);
    qtest_writel(qts, UDC_BASE + 0x304, guest);
    qtest_writel(qts, UDC_BASE + 0x2a4, BIT(19) | 8);
    qtest_writel(qts, UDC_BASE + 0x224, 0x840c8010);
    qtest_writel(qts, host + 0x10, 0x11);
    qtest_clock_step(qts, 2000000);
    g_assert_cmphex(qtest_readl(qts, periodic_qtd + 8) & 0x7fff00f8, ==, 0);
    g_assert_cmphex(qtest_readl(qts, peer), ==, 0x0001a1);
    g_assert_cmphex(qtest_readl(qts, UDC_BASE + 0x264), ==, BIT(0));
    qtest_writel(qts, UDC_BASE + 0x264, BIT(0));

    qtest_writel(qts, UDC_BASE + 0x284, BIT(0));
    qtest_writel(qts, UDC_BASE + 0x2c4, BIT(19) | 512);
    qtest_writel(qts, UDC_BASE + 0x324, guest);
    qtest_writel(qts, UDC_BASE + 0x244, 0x84088200);
    qtest_writel(qts, peer, 0x76543210);
    qtest_writel(qts, peer + 512, 0xefcdab89);
    pending_token = udc_host_submit(qts, qh + 0x800, 1, 5, 0, 1024, peer);
    g_assert_cmphex(qtest_readl(qts, pending_token) & BIT(7), ==, BIT(7));
    g_assert_cmphex(qtest_readl(qts, guest), ==, 0x76543210);
    g_assert_cmphex(qtest_readl(qts, UDC_BASE + 0x284), ==, BIT(0));
    qtest_writel(qts, UDC_BASE + 0x284, BIT(0));
    qtest_writel(qts, UDC_BASE + 0x2c4, BIT(19) | 512);
    qtest_writel(qts, UDC_BASE + 0x324, guest + 512);
    qtest_writel(qts, UDC_BASE + 0x244, 0x84088200);
    qtest_clock_step(qts, 2000000);
    g_assert_cmphex(qtest_readl(qts, pending_token) & 0x7fff00f8, ==, 0);
    g_assert_cmphex(qtest_readl(qts, guest + 512), ==, 0xefcdab89);
    g_assert_cmphex(qtest_readl(qts, UDC_BASE + 0x284), ==, BIT(0));

    qtest_writel(qts, UDC_BASE + 0x004, BIT(9));
    qtest_writel(qts, UDC_BASE + 0x2000, 0x11223344);
    qtest_writel(qts, UDC_BASE + 0x2a4, BIT(19) | 4);
    qtest_writel(qts, UDC_BASE + 0x224, 0x84088200);
    udc_host_token(qts, qh + 0x300, 1, 5, 1, 4, peer);
    g_assert_cmphex(qtest_readl(qts, peer), ==, 0x11223344);
    g_assert_cmphex(qtest_readl(qts, UDC_BASE + 0x264), ==, BIT(0));

    qtest_writel(qts, UDC_BASE + 0x284, 1);
    qtest_writel(qts, UDC_BASE + 0x2c4, BIT(19) | 4);
    qtest_writel(qts, UDC_BASE + 0x244, 0x84088200);
    udc_host_token(qts, qh + 0x400, 1, 5, 0, 4, peer);
    g_assert_cmphex(qtest_readl(qts, UDC_BASE + 0x030), ==, 0x40041);
    g_assert_cmphex(qtest_readl(qts, UDC_BASE + 0x1000), ==, 0x11223344);
    g_assert_cmphex(qtest_readl(qts, UDC_BASE + 0x030), ==, 0x60001);
    g_assert_cmphex(qtest_readl(qts, UDC_BASE + 0x010) & BIT(4), ==, 0);

    qtest_writel(qts, UDC_BASE + 0x004, BIT(11) | BIT(9));
    qtest_writel(qts, UDC_BASE + 0x2c4, BIT(19) | 512);
    qtest_writel(qts, UDC_BASE + 0x324, UDC_BASE);
    qtest_writel(qts, UDC_BASE + 0x244, 0x84088200);
    pending_token = udc_host_submit(qts, qh + 0x900, 1, 5, 0, 4, peer);
    g_assert_cmphex(qtest_readl(qts, pending_token) & 0xc8, ==, 0x48);
    g_assert_cmphex(qtest_readl(qts, UDC_BASE + 0x284), ==, BIT(2));
    g_assert_cmphex(qtest_readl(qts, UDC_BASE), ==, BIT(2));
    qtest_writel(qts, UDC_BASE + 0x284, BIT(2));

    qtest_writel(qts, SRAM_END - 4, 0x75643120);
    qtest_writel(qts, UDC_BASE + 0x2c4, BIT(19) | 8);
    qtest_writel(qts, UDC_BASE + 0x324, SRAM_END - 4);
    qtest_writel(qts, UDC_BASE + 0x244, 0x84088200);
    pending_token = udc_host_submit(qts, qh + 0xc00, 1, 5, 0, 8, peer);
    g_assert_cmphex(qtest_readl(qts, pending_token) & 0xc8, ==, 0x48);
    g_assert_cmphex(qtest_readl(qts, UDC_BASE + 0x284), ==, BIT(2));
    g_assert_cmphex(qtest_readl(qts, UDC_BASE + 0x2c4), ==, BIT(19) | 8);
    g_assert_cmphex(qtest_readl(qts, SRAM_END - 4), ==, 0x75643120);
    qtest_writel(qts, UDC_BASE + 0x284, BIT(2));

    qtest_writel(qts, UDC_BASE + 0x2c4, BIT(19) | 512);
    qtest_writel(qts, UDC_BASE + 0x324, guest);
    qtest_writel(qts, UDC_BASE + 0x244, 0x84088200);
    pending_token = udc_host_submit(qts, qh + 0xa00, 1, 5, 0, 1024, peer);
    g_assert_cmphex(qtest_readl(qts, pending_token) & BIT(7), ==, BIT(7));
    qtest_writel(qts, 0x18020800, 0x3000);
    qtest_writel(qts, SYSCFG_BASE + SYSCFG_USB0, 0);
    g_assert_cmphex(qtest_readl(qts, host + 0x54) & 1, ==, 0);
    qtest_clock_step(qts, 2000000);
    qtest_writel(qts, SYSCFG_BASE + SYSCFG_USB0, 1);
    g_assert_cmphex(qtest_readl(qts, host + 0x54) & 1, ==, 1);
    qtest_quit(qts);
}

static void dma_descriptor(QTestState *qts, uint32_t address, uint32_t config,
                           uint32_t src, uint32_t dst, uint32_t size,
                           uint32_t next)
{
    qtest_writel(qts, address, config);
    qtest_writel(qts, address + 4, src);
    qtest_writel(qts, address + 8, dst);
    qtest_writel(qts, address + 12, size);
    qtest_writel(qts, address + 16, 0);
    qtest_writel(qts, address + 20, next);
}

static void test_epwm(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");
    const uint32_t bus_enable = BIT(12);
    const uint32_t module_enable = BIT(8);
    const uint32_t reset_n = BIT(13);
    const uint32_t divide_by_6 = 5;
    const uint32_t clock_enable = bus_enable | module_enable | reset_n |
                                 divide_by_6;
    const uint32_t pll_enable = BIT(31) | BIT(20) | BIT(18) | BIT(16);

    qtest_irq_intercept_out_named(qts, "/machine/soc/epwm", "pwm");
    g_assert_cmphex(qtest_readl(qts, EPWM_BASE + 0x0c), ==, 0);
    qtest_writel(qts, CMU_PLL_INT1, pll_enable | (24 << 8));
    qtest_writel(qts, CMU_PWMCS, clock_enable & ~module_enable);
    g_assert_cmphex(qtest_readl(qts, EPWM_BASE + 0x0c), ==, 0x83);

    qtest_writel(qts, EPWM_BASE, 9);
    qtest_writel(qts, EPWM_BASE + 0x14, 3);
    qtest_writel(qts, EPWM_BASE + 0x20, 2 | (1 << 4));
    qtest_writel(qts, EPWM_BASE + 0x0c, 0);
    qtest_writel(qts, EPWM_GLOBAL + 0x14, 1);
    qtest_writel(qts, EPWM_GLOBAL + 0x20, 1);
    g_assert_cmphex(qtest_readl(qts, EPWM_GLOBAL), ==, 0);
    qtest_writel(qts, EPWM_GLOBAL, 1);
    g_assert_cmphex(qtest_readl(qts, EPWM_GLOBAL), ==, 1);
    qtest_clock_step(qts, 100);
    g_assert_cmpuint(qtest_readl(qts, EPWM_BASE + 0x08), ==, 0);
    g_assert_false(qtest_get_irq(qts, 0));

    qtest_writel(qts, CMU_PWMCS, clock_enable);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_clock_step(qts, 21);
    g_assert_cmpuint(qtest_readl(qts, EPWM_BASE + 0x08), ==, 2);
    qtest_writel(qts, CMU_PWMCS, clock_enable & ~module_enable);
    qtest_clock_step(qts, 100);
    g_assert_cmpuint(qtest_readl(qts, EPWM_BASE + 0x08), ==, 2);
    g_assert_true(qtest_get_irq(qts, 0));

    qtest_writel(qts, CMU_PWMCS, clock_enable & ~bus_enable);
    g_assert_cmphex(qtest_readl(qts, EPWM_GLOBAL), ==, 0);
    qtest_clock_step(qts, 10);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_writel(qts, CMU_PWMCS, clock_enable);
    g_assert_cmpuint(qtest_readl(qts, EPWM_BASE + 0x08), ==, 3);

    qtest_writel(qts, CMU_PWMCS, clock_enable & ~reset_n);
    qtest_writel(qts, CMU_PWMCS, clock_enable);
    g_assert_cmphex(qtest_readl(qts, EPWM_GLOBAL), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EPWM_GLOBAL + 0x14), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EPWM_BASE + 0x0c), ==, 0x83);
    qtest_quit(qts);
}

static void test_epwm_phase_sync(void)
{
    const uint32_t gates = BIT(8) | BIT(12) | BIT(13) | 5;
    const uint32_t pll = BIT(31) | BIT(20) | BIT(18) | BIT(16) | (24 << 8);
    const uint32_t up_down = 2;
    const uint32_t phase_enable = BIT(2);
    const uint32_t force_sync = BIT(6);
    const uint32_t phase_up = BIT(13);
    const uint32_t config = EPWM_BASE + 0x0c;
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    qtest_irq_intercept_out_named(qts, "/machine/soc/epwm", "pwm");
    qtest_writel(qts, CMU_PLL_INT1, pll);
    qtest_writel(qts, CMU_PWMCS, gates);
    qtest_writel(qts, EPWM_BASE, 9);
    qtest_writel(qts, EPWM_BASE + 0x14, 5);
    qtest_writel(qts, EPWM_BASE + 0x20, (2 << 4) | (1 << 6));
    qtest_writel(qts, EPWM_BASE + 0x04, 0x10004);
    g_assert_cmphex(qtest_readl(qts, EPWM_BASE + 0x04), ==, 4);
    qtest_writel(qts, config, up_down | force_sync);
    g_assert_cmpuint(qtest_readl(qts, EPWM_BASE + 0x08), ==, 0);
    qtest_writel(qts, config, up_down | phase_enable | phase_up | force_sync);
    g_assert_cmphex(qtest_readl(qts, config), ==,
                    up_down | phase_enable | phase_up);
    g_assert_cmpuint(qtest_readl(qts, EPWM_BASE + 0x08), ==, 4);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_writel(qts, EPWM_GLOBAL, BIT(0));
    qtest_writel(qts, EPWM_GLOBAL + 0x14, 1);
    qtest_clock_step(qts, 21);
    g_assert_cmpuint(qtest_readl(qts, EPWM_BASE + 0x08), ==, 6);
    g_assert_true(qtest_get_irq(qts, 0));

    qtest_writel(qts, EPWM_BASE + 0x04, 8);
    qtest_writel(qts, config, up_down | phase_enable | force_sync);
    g_assert_cmpuint(qtest_readl(qts, EPWM_BASE + 0x08), ==, 8);
    g_assert_cmpuint(qtest_readl(qts, EPWM_BASE + 0x10), ==, 0);
    qtest_clock_step(qts, 31);
    g_assert_cmpuint(qtest_readl(qts, EPWM_BASE + 0x08), ==, 5);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_writel(qts, CMU_PWMCS, gates & ~BIT(13));
    qtest_writel(qts, CMU_PWMCS, gates);
    g_assert_cmpuint(qtest_readl(qts, EPWM_BASE + 0x04), ==, 0);
    g_assert_cmphex(qtest_readl(qts, config), ==, 0x83);

    qtest_writel(qts, EPWM_BASE, 9);
    qtest_writel(qts, config, up_down | phase_enable | force_sync);
    qtest_writel(qts, EPWM_GLOBAL, BIT(0));
    qtest_writel(qts, EPWM_GLOBAL + 0x14, 1);
    g_assert_cmpuint(qtest_readl(qts, EPWM_BASE + 0x08), ==, 0);
    qtest_clock_step(qts, 21);
    g_assert_cmpuint(qtest_readl(qts, EPWM_BASE + 0x08), ==, 2);
    qtest_quit(qts);
}

static void test_pwm_capture(void)
{
    const char *gpio = "/machine/soc/gpio";
    const uint32_t pd14_mux = GPIO_BASE + 0x300 + GPIO_PIN0 + 14 * 4;
    const unsigned pd14 = 3 * 32 + 14;
    const uint32_t claim = PLIC_BASE + 0x200004;
    const uint32_t gates = BIT(8) | BIT(12) | BIT(13) | 5;
    const uint32_t pll = BIT(31) | BIT(20) | BIT(18) | BIT(16) | (24 << 8);
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    g_assert_cmphex(qtest_readl(qts, CAP_BASE + 0xfc), ==, 0);
    qtest_writel(qts, CMU_PLL_INT1, pll);
    qtest_writel(qts, CMU_PWMCS, gates);
    g_assert_cmphex(qtest_readl(qts, CAP_BASE + 0xfc), ==, 0x100);
    qtest_writel(qts, PLIC_BASE + CAP_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE, BIT(CAP_IRQ));
    qtest_writel(qts, pd14_mux, 5);
    qtest_writel(qts, CAP_BASE + 0x18, BIT(8));
    qtest_writel(qts, CAP_BASE + 0x20, BIT(1));
    qtest_writel(qts, CAP_BASE + 0x1c, BIT(4));
    qtest_clock_step(qts, 100);
    qtest_set_irq_in(qts, gpio, "pin-in", pd14, 1);
    g_assert_cmpuint(qtest_readl(qts, CAP_BASE), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);
    qtest_set_irq_in(qts, gpio, "pin-in", pd14, 0);

    qtest_writel(qts, EPWM_GLOBAL, BIT(16));
    g_assert_cmphex(qtest_readl(qts, EPWM_GLOBAL), ==, BIT(16));
    qtest_clock_step(qts, 100);
    qtest_set_irq_in(qts, gpio, "pin-in", pd14, 1);
    g_assert_cmpuint(qtest_readl(qts, CAP_BASE + 0x08), ==, 10);
    g_assert_cmphex(qtest_readl(qts, EPWM_GLOBAL + 0x0c), ==, BIT(0));
    g_assert_cmpuint(qtest_readl(qts, claim), ==, CAP_IRQ);
    qtest_writel(qts, CAP_BASE + 0x28, BIT(1));
    qtest_writel(qts, claim, CAP_IRQ);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);

    qtest_writel(qts, CMU_PWMCS, gates & ~BIT(8));
    qtest_clock_step(qts, 100);
    g_assert_cmpuint(qtest_readl(qts, CAP_BASE), ==, 10);
    qtest_writel(qts, CMU_PWMCS, gates & ~BIT(13));
    qtest_writel(qts, CMU_PWMCS, gates);
    g_assert_cmpuint(qtest_readl(qts, CAP_BASE + 0x08), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EPWM_GLOBAL), ==, 0);

    qtest_writel(qts, CAP_BASE + 0x18, BIT(8) | BIT(2));
    qtest_writel(qts, CAP_BASE + 0x34, 1);
    qtest_writel(qts, CAP_BASE + 0x1c, BIT(4));
    qtest_writel(qts, EPWM_BASE, 9);
    qtest_writel(qts, EPWM_BASE + 0x14, 3);
    qtest_writel(qts, EPWM_BASE + 0x20, 2 | (1 << 4));
    qtest_writel(qts, EPWM_BASE + 0x0c, 0);
    qtest_writel(qts, EPWM_GLOBAL, BIT(16) | BIT(0));
    qtest_writel(qts, EPWM_GLOBAL + 0x14, 1);
    qtest_clock_step(qts, 30);
    g_assert_cmpuint(qtest_readl(qts, CAP_BASE + 0x0c), ==, 3);
    qtest_clock_step(qts, 70);
    g_assert_cmpuint(qtest_readl(qts, CAP_BASE + 0x10), ==, 10);
    qtest_quit(qts);
}

static void test_pwm_capture_migration(void)
{
    const char *gpio = "/machine/soc/gpio";
    const uint32_t pd14_mux = GPIO_BASE + 0x300 + GPIO_PIN0 + 14 * 4;
    const unsigned pd14 = 3 * 32 + 14;
    const uint32_t gates = BIT(8) | BIT(12) | BIT(13);
    QTestState *source, *target;
    int64_t source_time;

    source = qtest_init("-M artinchip-d21x-d213ecv-demo");
    target = qtest_init("-M artinchip-d21x-d213ecv-demo -incoming defer");

    qtest_writel(source, CMU_PWMCS, gates);
    qtest_writel(source, EPWM_BASE + 0x04, 9);
    qtest_writel(source, pd14_mux, 5);
    qtest_writel(source, EPWM_GLOBAL, BIT(16));
    qtest_writel(source, CAP_BASE + 0x18, BIT(8) | BIT(2));
    qtest_writel(source, CAP_BASE + 0x1c, BIT(4));
    qtest_clock_step(source, 1000);
    qtest_set_irq_in(source, gpio, "pin-in", pd14, 1);
    source_time = qtest_clock_step(source, 1000);
    g_assert_cmpuint(qtest_readl(source, CAP_BASE + 0x08), ==, 24);
    g_assert_cmpuint(qtest_readl(source, CAP_BASE), ==, 48);

    artinchip_migrate(source, target);

    qtest_clock_set(target, source_time + 1000);
    g_assert_cmpuint(qtest_readl(target, EPWM_BASE + 0x04), ==, 9);
    g_assert_cmphex(qtest_readl(target, EPWM_GLOBAL), ==, BIT(16));
    g_assert_cmpuint(qtest_readl(target, CAP_BASE + 0x08), ==, 24);
    qtest_set_irq_in(target, gpio, "pin-in", pd14, 0);
    g_assert_cmpuint(qtest_readl(target, CAP_BASE + 0x0c), ==, 72);
    qtest_quit(target);
    qtest_quit(source);
}

static void test_epwm_irq(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");
    const uint32_t clock_enable = BIT(13) | BIT(12) | BIT(8) | 5;
    const uint32_t pll_enable = BIT(31) | BIT(20) | BIT(18) | BIT(16);
    const uint32_t event_flags = 0x60;
    const uint32_t event_clear = 0x64;
    const uint32_t channel1 = EPWM_BASE + 0x100;
    const uint32_t global_status = EPWM_GLOBAL + 4;
    const uint32_t claim = PLIC_BASE + PLIC_M_CLAIM;

    qtest_writel(qts, PLIC_BASE + EPWM_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE, BIT(EPWM_IRQ));
    qtest_writel(qts, CMU_PLL_INT1, pll_enable | (24 << 8));
    qtest_writel(qts, CMU_PWMCS, clock_enable);

    qtest_writel(qts, EPWM_BASE, 9);
    qtest_writel(qts, EPWM_BASE + 0x14, 3);
    qtest_writel(qts, EPWM_BASE + 0x0c, 0);
    qtest_writel(qts, EPWM_BASE + 0x58, 0xa0a);
    qtest_writel(qts, EPWM_BASE + 0x5c, 0x10e);
    g_assert_cmphex(qtest_readl(qts, EPWM_BASE + 0x5c), ==, 0x102);

    qtest_writel(qts, channel1, 9);
    qtest_writel(qts, channel1 + 0x18, 4);
    qtest_writel(qts, channel1 + 0x0c, 0);
    qtest_writel(qts, channel1 + 0x58, 0xc);
    qtest_writel(qts, channel1 + 0x5c, 2);
    qtest_writel(qts, EPWM_GLOBAL, 3);
    qtest_writel(qts, EPWM_GLOBAL + 0x14, 1);

    qtest_clock_step(qts, 41);
    g_assert_cmphex(qtest_readl(qts, EPWM_BASE + 0x5c), ==, 0x106);
    g_assert_cmphex(qtest_readl(qts, channel1 + 0x5c), ==, 6);
    g_assert_cmphex(qtest_readl(qts, EPWM_BASE + event_flags), ==, BIT(2));
    g_assert_cmphex(qtest_readl(qts, global_status), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);

    qtest_clock_step(qts, 90);
    g_assert_cmphex(qtest_readl(qts, EPWM_BASE + 0x5c), ==, 0x102);
    g_assert_cmphex(qtest_readl(qts, global_status), ==, BIT(0));
    qtest_clock_step(qts, 10);
    g_assert_cmphex(qtest_readl(qts, channel1 + 0x5c), ==, 2);
    g_assert_cmphex(qtest_readl(qts, global_status), ==, BIT(0) | BIT(1));
    g_assert_cmpuint(qtest_readl(qts, claim), ==, EPWM_IRQ);

    qtest_writel(qts, EPWM_BASE + event_clear, BIT(0));
    g_assert_cmphex(qtest_readl(qts, EPWM_BASE + event_clear), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EPWM_BASE + event_flags), ==, BIT(2));
    g_assert_cmphex(qtest_readl(qts, global_status), ==, BIT(1));
    qtest_writel(qts, claim, EPWM_IRQ);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, EPWM_IRQ);
    qtest_writel(qts, channel1 + event_clear, BIT(0));
    qtest_writel(qts, claim, EPWM_IRQ);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);

    qtest_writel(qts, EPWM_BASE + 0x5c, 0x100);
    qtest_writel(qts, channel1 + 0x58, 4);
    qtest_clock_step(qts, 300);
    g_assert_cmphex(qtest_readl(qts, global_status), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);

    qtest_writel(qts, channel1 + 0x58, 0xe);
    qtest_writel(qts, channel1 + 0x5c, 2);
    qtest_clock_step(qts, 100);
    g_assert_cmphex(qtest_readl(qts, global_status), ==, BIT(1));
    g_assert_cmpuint(qtest_readl(qts, claim), ==, EPWM_IRQ);
    qtest_writel(qts, CMU_PWMCS, clock_enable & ~BIT(13));
    qtest_writel(qts, CMU_PWMCS, clock_enable);
    qtest_writel(qts, claim, EPWM_IRQ);
    g_assert_cmphex(qtest_readl(qts, global_status), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, claim), ==, 0);
    qtest_quit(qts);
}

static void test_epwm_count_modes(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
                                "-global artinchip-psadc-v10.sample-code=0x5a5");
    const uint32_t clock_enable = BIT(13) | BIT(12) | BIT(8) | 5;
    const uint32_t pll_enable = BIT(31) | BIT(20) | BIT(18) | BIT(16);
    const uint32_t down = EPWM_BASE;
    const uint32_t up_down = EPWM_BASE + 0x100;
    const uint32_t claim = PLIC_BASE + PLIC_M_CLAIM;

    qtest_irq_intercept_out_named(qts, "/machine/soc/epwm", "pwm");
    qtest_writel(qts, CMU_PSADC, 0x3100);
    qtest_writel(qts, PSADC_NODE1, 6);
    qtest_writel(qts, PSADC_MCR, BIT(20) | BIT(18) | 1);
    qtest_writel(qts, PLIC_BASE + EPWM_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE, BIT(EPWM_IRQ));
    qtest_writel(qts, CMU_PLL_INT1, pll_enable | (24 << 8));
    qtest_writel(qts, CMU_PWMCS, clock_enable);

    qtest_writel(qts, down, 6);
    qtest_writel(qts, down + 0x14, 4);
    qtest_writel(qts, down + 0x20, (2 << 2) | (1 << 6));
    qtest_writel(qts, down + 0x58, BIT(3) | 3);
    qtest_writel(qts, down + 0x5c, 1);
    qtest_writel(qts, down + 0x0c, 1);

    qtest_writel(qts, up_down, 6);
    qtest_writel(qts, up_down + 0x14, 3);
    qtest_writel(qts, up_down + 0x18, 6);
    qtest_writel(qts, up_down + 0x20, (2 << 4) | (1 << 6));
    qtest_writel(qts, up_down + 0x58,
                 BIT(15) | (5 << 12) | BIT(11) | (3 << 8) | BIT(3) | 3);
    qtest_writel(qts, up_down + 0x5c, BIT(12) | BIT(8) | 1);
    qtest_writel(qts, up_down + 0x0c, 2);
    qtest_writel(qts, EPWM_GLOBAL, 3);
    qtest_writel(qts, EPWM_GLOBAL + 0x14, 1);

    g_assert_cmpuint(qtest_readl(qts, down + 0x08), ==, 6);
    g_assert_cmpuint(qtest_readl(qts, down + 0x10), ==, 0);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmpuint(qtest_readl(qts, up_down + 0x08), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, up_down + 0x10), ==, 1);

    qtest_clock_step(qts, 21);
    g_assert_cmpuint(qtest_readl(qts, down + 0x08), ==, 4);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmphex(qtest_readl(qts, EPWM_GLOBAL + 4), ==, BIT(0));
    g_assert_cmpuint(qtest_readl(qts, claim), ==, EPWM_IRQ);
    qtest_writel(qts, down + 0x64, BIT(0));
    qtest_writel(qts, claim, EPWM_IRQ);

    qtest_clock_step(qts, 10);
    g_assert_cmpuint(qtest_readl(qts, up_down + 0x08), ==, 3);
    g_assert_true(qtest_get_irq(qts, 2));
    g_assert_cmpuint(qtest_readl(qts, up_down + 0x60), ==, 0);

    qtest_clock_step(qts, 30);
    g_assert_cmpuint(qtest_readl(qts, down + 0x08), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, up_down + 0x08), ==, 6);
    g_assert_cmpuint(qtest_readl(qts, up_down + 0x10), ==, 0);
    g_assert_cmphex(qtest_readl(qts, up_down + 0x60), ==, BIT(3));
    qtest_writel(qts, up_down + 0x64, BIT(3));
    qtest_clock_step(qts, 10);
    g_assert_cmpuint(qtest_readl(qts, down + 0x08), ==, 6);
    g_assert_cmpuint(qtest_readl(qts, up_down + 0x08), ==, 5);
    qtest_writel(qts, up_down, 8);
    qtest_writel(qts, up_down + 0x14, 2);

    qtest_writel(qts, CMU_PWMCS, clock_enable & ~BIT(8));
    qtest_clock_step(qts, 300);
    g_assert_cmpuint(qtest_readl(qts, up_down + 0x08), ==, 5);
    g_assert_cmpuint(qtest_readl(qts, up_down + 0x10), ==, 0);
    qtest_writel(qts, CMU_PWMCS, clock_enable);
    qtest_clock_step(qts, 20);
    g_assert_cmpuint(qtest_readl(qts, up_down + 0x08), ==, 3);
    g_assert_false(qtest_get_irq(qts, 2));
    g_assert_cmphex(qtest_readl(qts, EPWM_GLOBAL + 4), ==, BIT(0) | BIT(1));
    g_assert_cmphex(qtest_readl(qts, up_down + 0x60), ==, BIT(2) | BIT(0));

    qtest_writel(qts, EPWM_GLOBAL, BIT(1));
    qtest_writel(qts, EPWM_GLOBAL + 0x14, 0);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, PSADC_FDR1), ==, 0x65a5);
    g_assert_cmphex(qtest_readl(qts, PSADC_FDR1), ==, 0);

    qtest_writel(qts, EPWM_GLOBAL + 0x14, 1);
    qtest_clock_step(qts, 30);
    g_assert_cmpuint(qtest_readl(qts, up_down + 0x08), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, up_down + 0x10), ==, 1);
    qtest_clock_step(qts, 20);
    g_assert_cmpuint(qtest_readl(qts, up_down + 0x08), ==, 2);
    g_assert_true(qtest_get_irq(qts, 2));
    qtest_clock_step(qts, 60);
    g_assert_cmpuint(qtest_readl(qts, up_down + 0x08), ==, 8);
    g_assert_cmpuint(qtest_readl(qts, up_down + 0x10), ==, 0);
    qtest_quit(qts);
}

static void test_psadc(void)
{
    const uint32_t trigger = 0x442f03;
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
                                "-global artinchip-psadc-v10.sample-code=0x5a5");

    g_assert_cmphex(qtest_readl(qts, PSADC_VERSION), ==, 0);
    qtest_writel(qts, CMU_PSADC, 0x3100);
    g_assert_cmphex(qtest_readl(qts, PSADC_VERSION), ==, 0x100);
    g_assert_cmphex(qtest_readl(qts, PSADC_MCR), ==, 0x2f00);
    qtest_writel(qts, PLIC_BASE + PSADC_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE, 1U << PSADC_IRQ);
    qtest_writel(qts, PSADC_NODE1, 0x76543210);
    qtest_writel(qts, PSADC_NODE2, 0xba);
    qtest_writel(qts, PSADC_TCR, 9);
    qtest_writel(qts, PSADC_FCR1, 0xa00);
    qtest_writel(qts, PSADC_MCR, trigger);
    qtest_clock_step(qts, 2700);
    g_assert_cmphex(qtest_readl(qts, PSADC_FCR1), ==, 0xa00);
    g_assert_cmphex(qtest_readl(qts, PSADC_MSR), ==, 0x100);
    qtest_writel(qts, CMU_PSADC, 0x3000);
    qtest_clock_step(qts, 50000);
    g_assert_cmphex(qtest_readl(qts, PSADC_FCR1), ==, 0xa00);
    qtest_writel(qts, CMU_PSADC, 0x3100);
    qtest_clock_step(qts, 27500);
    g_assert_cmphex(qtest_readl(qts, PSADC_MCR), ==, 0x42f03);
    g_assert_cmphex(qtest_readl(qts, PSADC_MSR), ==, 3);
    g_assert_cmphex(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, PSADC_IRQ);
    qtest_writel(qts, PSADC_MSR, 3);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, PSADC_IRQ);
    g_assert_cmphex(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);
    for (unsigned channel = 0; channel < 8; channel++) {
        g_assert_cmphex(qtest_readl(qts, PSADC_FDR1), ==,
                        (channel << 12) | 0x5a5);
    }
    g_assert_cmphex(qtest_readl(qts, PSADC_FDR1), ==, 0xa5a5);
    g_assert_cmphex(qtest_readl(qts, PSADC_FDR1), ==, 0xb5a5);
    g_assert_cmphex(qtest_readl(qts, PSADC_FDR1), ==, 0);
    g_assert_cmphex(qtest_readl(qts, PSADC_MSR), ==, 4);
    qtest_writel(qts, PSADC_FCR1, 0x20a00);
    g_assert_cmphex(qtest_readl(qts, PSADC_MSR), ==, 0);

    qtest_writel(qts, PSADC_MCR, 0x402f01);
    qtest_writel(qts, CMU_PSADC, 0x1100);
    qtest_writel(qts, CMU_PSADC, 0x3100);
    qtest_clock_step(qts, 50000);
    g_assert_cmphex(qtest_readl(qts, PSADC_MCR), ==, 0x2f00);
    g_assert_cmphex(qtest_readl(qts, PSADC_MSR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, PSADC_FCR1), ==, 0);

    qtest_writel(qts, PSADC_TCR, 0x70);
    qtest_writel(qts, PSADC_MCR, 0x42002f01);
    qtest_clock_step(qts, 22500);
    g_assert_cmphex(qtest_readl(qts, PSADC_MSR), ==, 0x800);
    g_assert_cmphex(qtest_readl(qts, PSADC_FCR2), ==, 0x08000000);
    qtest_writel(qts, PSADC_MCR, 0x42002f01);
    qtest_clock_step(qts, 22500);
    g_assert_cmphex(qtest_readl(qts, PSADC_MSR), ==, 0x50);
    g_assert_cmphex(qtest_readl(qts, PSADC_FCR2), ==, 0x0c010000);
    qtest_writel(qts, PSADC_FCR2, 0x10001);
    g_assert_cmphex(qtest_readl(qts, PSADC_FCR2), ==, 0);
    qtest_quit(qts);
}

static void test_epwm_psadc(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
                                "-global artinchip-psadc-v10.sample-code=0x5a5");
    const uint32_t clock_enable = BIT(13) | BIT(12) | BIT(8) | 5;
    const uint32_t pll_enable = BIT(31) | BIT(20) | BIT(18) | BIT(16);

    qtest_writel(qts, CMU_PSADC, 0x3100);
    qtest_writel(qts, PLIC_BASE + PSADC_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE, BIT(PSADC_IRQ));
    qtest_writel(qts, PSADC_NODE1, 6);
    qtest_writel(qts, PSADC_NODE2, 9);
    qtest_writel(qts, PSADC_MCR, BIT(20) | BIT(18) | 1);
    qtest_writel(qts, CMU_PLL_INT1, pll_enable | (24 << 8));
    qtest_writel(qts, CMU_PWMCS, clock_enable);
    qtest_writel(qts, EPWM_BASE, 999);
    qtest_writel(qts, EPWM_BASE + 0x0c, 0);
    qtest_writel(qts, EPWM_BASE + 0x58, BIT(11) | BIT(8));
    qtest_writel(qts, EPWM_BASE + 0x5c, 2 << 8);
    qtest_writel(qts, EPWM_GLOBAL, 1);
    qtest_writel(qts, EPWM_GLOBAL + 0x14, 1);

    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, EPWM_BASE + 0x5c), ==, 0x600);
    g_assert_cmphex(qtest_readl(qts, EPWM_BASE + 0x60), ==, 0);
    g_assert_cmphex(qtest_readl(qts, PSADC_FCR1) >> 24, ==, 0);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, EPWM_BASE + 0x5c), ==, 0x200);
    g_assert_cmphex(qtest_readl(qts, EPWM_BASE + 0x60), ==, BIT(2));
    g_assert_cmphex(qtest_readl(qts, PSADC_MSR) & BIT(8), ==, BIT(8));
    qtest_clock_step(qts, 1000);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, PSADC_IRQ);
    g_assert_cmphex(qtest_readl(qts, PSADC_FDR1), ==, 0x65a5);
    qtest_writel(qts, PSADC_MSR, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, PSADC_IRQ);
    qtest_writel(qts, EPWM_BASE + 0x64, BIT(2));
    g_assert_cmphex(qtest_readl(qts, EPWM_BASE + 0x60), ==, 0);

    qtest_writel(qts, CMU_DMA, 0x3000);
    qtest_writel(qts, DMA_INT_ENABLE, BIT(2));
    qtest_writel(qts, PLIC_BASE + DMA_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE + 4, BIT(DMA_IRQ % 32));
    qtest_writel(qts, PSADC_FCR2, 0x104);
    qtest_writel(qts, DDR_BASE, UINT32_MAX);
    dma_descriptor(qts, SRAM_BASE, 0x04010505, PSADC_FDR2, DDR_BASE, 4,
                   DMA_END);
    qtest_writel(qts, DMA_MODE, BIT(2));
    qtest_writel(qts, DMA_TASK, SRAM_BASE);
    qtest_writel(qts, DMA_ENABLE, 1);
    qtest_clock_step(qts, 1000);
    g_assert_cmpuint(qtest_readl(qts, DMA_LEFT), ==, 4);
    g_assert_cmphex(qtest_readl(qts, DDR_BASE), ==, UINT32_MAX);

    qtest_writel(qts, PSADC_MCR, BIT(28) | BIT(26) | 1);
    qtest_writel(qts, EPWM_BASE + 0x58, BIT(15));
    qtest_writel(qts, EPWM_BASE + 0x5c, BIT(12));
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, EPWM_BASE + 0x60), ==, BIT(3));
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, PSADC_IRQ);
    qtest_writel(qts, PSADC_MSR, BIT(4));
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, PSADC_IRQ);
    qtest_clock_step(qts, 1000);
    g_assert_cmpuint(qtest_readl(qts, DMA_LEFT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DDR_BASE), ==, 0x95a5);
    g_assert_cmphex(qtest_readl(qts, PSADC_FCR2), ==, 0x104);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, DMA_IRQ);
    qtest_writel(qts, DMA_INT_STATUS, 7);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, DMA_IRQ);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);
    g_assert_cmphex(qtest_readl(qts, PSADC_FCR1) >> 24, ==, 0);
    qtest_quit(qts);
}

static void test_psadc_dma(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    qtest_writel(qts, CMU_PSADC, 0x3100);
    qtest_writel(qts, CMU_DMA, 0x3000);
    for (unsigned queue = 0; queue < 2; queue++) {
        uint32_t config = 0x04010500 | (4 + queue);
        uint32_t fifo = queue ? PSADC_FCR2 : PSADC_FCR1;
        uint32_t data = queue ? PSADC_FDR2 : PSADC_FDR1;
        uint32_t nodes = queue ? PSADC_NODE2 : PSADC_NODE1;

        qtest_writel(qts, nodes, 0x96);
        qtest_writel(qts, PSADC_TCR, 1 << (4 * queue));
        qtest_writel(qts, fifo, 0x104);
        qtest_writel(qts, DDR_BASE, UINT32_MAX);
        qtest_writel(qts, DDR_BASE + 4, UINT32_MAX);
        dma_descriptor(qts, SRAM_BASE, config, data, DDR_BASE, 8, DMA_END);
        qtest_writel(qts, DMA_MODE, 4);
        qtest_writel(qts, DMA_TASK, SRAM_BASE);
        qtest_writel(qts, DMA_ENABLE, 1);
        qtest_clock_step(qts, 2000);
        g_assert_cmpuint(qtest_readl(qts, DMA_LEFT), ==, 8);
        qtest_writel(qts, PSADC_MCR, 0x2f01 | (1U << (22 + 8 * queue)));
        qtest_clock_step(qts, 12000);
        g_assert_cmphex(qtest_readl(qts, DDR_BASE), ==, 0x6800);
        g_assert_cmphex(qtest_readl(qts, DDR_BASE + 4), ==, 0x9800);
        g_assert_cmphex(qtest_readl(qts, fifo), ==, 0x104);
        g_assert_cmpuint(qtest_readl(qts, DMA_LEFT), ==, 0);
        qtest_writel(qts, DMA_ENABLE, 0);
    }
    qtest_quit(qts);
}

static void test_dma(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");
    unsigned first = SRAM_BASE + 0x4000;
    unsigned second = first + 0x20;
    uint8_t source[8192];
    uint8_t dest[sizeof(source)];

    for (unsigned index = 0; index < sizeof(source); index++) {
        source[index] = (index ^ (index >> 8)) & 0xff;
    }
    qtest_memwrite(qts, SRAM_BASE, source, sizeof(source));
    dma_descriptor(qts, first, 0x04c104c0, SRAM_BASE, DDR_BASE,
                   sizeof(source), second);
    dma_descriptor(qts, second, 0x04c004c1, DDR_BASE + 4096,
                   SRAM_BASE + sizeof(source), 8, DMA_END);

    g_assert_cmphex(qtest_readl(qts, CMU_DMA), ==, 0);
    qtest_writel(qts, CMU_DMA, 0x3000);
    qtest_writel(qts, PLIC_BASE + DMA_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE + 4, 1);
    qtest_writel(qts, DMA_INT_ENABLE, 0xf);
    qtest_writel(qts, DMA_TASK, first);
    qtest_writel(qts, DMA_ENABLE, 1);
    g_assert_cmphex(qtest_readl(qts, DMA_ACTIVE), ==, 1);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, DMA_LEFT), ==, 4096);
    g_assert_cmphex(qtest_readl(qts, DMA_TASK), ==, second);
    g_assert_cmphex(qtest_readl(qts, DMA_INT_STATUS), ==, 1);
    g_assert_cmphex(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, DMA_IRQ);
    qtest_writel(qts, DMA_INT_STATUS, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, DMA_IRQ);
    g_assert_cmphex(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);

    qtest_writel(qts, DMA_PAUSE, 1);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, DMA_LEFT), ==, 4096);
    qtest_writel(qts, DMA_PAUSE, 0);
    qtest_writel(qts, CMU_DMA, 0x2000);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, DMA_LEFT), ==, 0);
    qtest_writel(qts, CMU_DMA, 0x3000);
    g_assert_cmphex(qtest_readl(qts, DMA_LEFT), ==, 4096);
    qtest_clock_step(qts, 2000);
    g_assert_cmphex(qtest_readl(qts, DMA_ACTIVE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DMA_INT_STATUS), ==, 7);
    g_assert_cmphex(qtest_readl(qts, DMA_FORMER), ==, second);
    g_assert_cmphex(qtest_readl(qts, DMA_PACKAGES), ==, 2);
    qtest_memread(qts, DDR_BASE, dest, sizeof(dest));
    g_assert_cmpmem(dest, sizeof(dest), source, sizeof(source));
    qtest_memread(qts, SRAM_BASE + sizeof(source), dest, 8);
    g_assert_cmpmem(dest, 8, source + 4096, 8);

    qtest_writel(qts, DMA_INT_STATUS, 7);
    dma_descriptor(qts, first, 0x04c104c0, SRAM_BASE, CMU_DMA, 4, DMA_END);
    qtest_writel(qts, DMA_TASK, first);
    qtest_writel(qts, DMA_ENABLE, 1);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, DMA_INT_STATUS), ==, 8);
    g_assert_cmphex(qtest_readl(qts, DMA_ACTIVE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CMU_DMA), ==, 0x3000);

    qtest_writel(qts, CMU_DMA, 0x1000);
    qtest_writel(qts, CMU_DMA, 0x3000);
    g_assert_cmphex(qtest_readl(qts, DMA_INT_STATUS), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DMA_INT_ENABLE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DMA_PACKAGES), ==, 0);
    qtest_quit(qts);
}

static void test_dma_fill(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");
    const uint32_t desc = SRAM_BASE + 0x4000;
    const unsigned length = 4099;
    const uint8_t pattern[] = { 0x7c, 0x5b, 0x3a, 0x19 };
    uint8_t dest[4100];

    qtest_writel(qts, CMU_DMA, 0x3000);
    qtest_memset(qts, DDR_BASE, 0xff, sizeof(dest));
    dma_descriptor(qts, desc, 0x04c104c1, DDR_BASE, DDR_BASE,
                   length, DMA_END);
    qtest_writel(qts, DMA_ENABLE + 0x34, 0x193a5b7c);
    qtest_writel(qts, DMA_PAUSE, BIT(4));
    qtest_writel(qts, DMA_TASK, desc);
    qtest_writel(qts, DMA_ENABLE, 1);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, DMA_LEFT), ==, 3);
    g_assert_cmphex(qtest_readl(qts, DMA_INT_STATUS), ==, 1);
    qtest_writel(qts, DMA_PAUSE, BIT(4) | BIT(0));
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, DMA_LEFT), ==, 3);
    qtest_writel(qts, DMA_PAUSE, BIT(4));
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, DMA_INT_STATUS), ==, 7);
    qtest_memread(qts, DDR_BASE, dest, sizeof(dest));
    for (unsigned index = 0; index < length; index++) {
        g_assert_cmphex(dest[index], ==, pattern[index % sizeof(pattern)]);
    }
    g_assert_cmphex(dest[length], ==, 0xff);
    qtest_system_reset(qts);
    qtest_writel(qts, CMU_DMA, 0x3000);
    g_assert_cmphex(qtest_readl(qts, DMA_ENABLE + 0x34), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DMA_PAUSE), ==, 0);
    qtest_quit(qts);
}

static void test_dma_fixed(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");
    uint32_t desc = SRAM_BASE + 0x4000;
    uint32_t fixed = SRAM_END - 4;

    qtest_writel(qts, CMU_DMA, 0x3000);
    qtest_writel(qts, fixed, 0xc3d4a1b2);
    dma_descriptor(qts, desc, 0x04010300, fixed, DDR_BASE, 8200, DMA_END);
    qtest_writel(qts, DMA_TASK, desc);
    qtest_writel(qts, DMA_ENABLE, 1);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, DMA_SRC), ==, fixed);
    g_assert_cmphex(qtest_readl(qts, DMA_DST), ==, DDR_BASE + 4096);
    qtest_clock_step(qts, 2000);
    g_assert_cmphex(qtest_readl(qts, DMA_INT_STATUS), ==, 7);
    g_assert_cmphex(qtest_readl(qts, DDR_BASE + 8196), ==, 0xa1b2a1b2);

    qtest_writel(qts, DMA_INT_STATUS, 7);
    qtest_writel(qts, DDR_BASE + 4, 0x12345678);
    dma_descriptor(qts, desc, 0x03000401, DDR_BASE, fixed, 8, DMA_END);
    qtest_writel(qts, DMA_TASK, desc);
    qtest_writel(qts, DMA_ENABLE, 1);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, DMA_DST), ==, fixed);
    g_assert_cmphex(qtest_readl(qts, DMA_INT_STATUS), ==, 7);
    g_assert_cmphex(qtest_readl(qts, fixed), ==, 0xc3d41234);
    qtest_quit(qts);
}

static void test_uart_dma(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");
    const uint32_t desc = SRAM_BASE + 0x4000;
    const uint32_t uart7 = UART0_BASE + 7 * 0x1000;
    const uint32_t uart_fifo = 0x08;
    const uint32_t uart_mcr = 0x10;
    const uint32_t uart_tfl = 0x80;
    const uint32_t uart_rfl = 0x84;
    const uint32_t uart_hsk = 0x88;
    const uint32_t uart_halt = 0xa4;

    qtest_writel(qts, CMU_DMA, 0x3000);
    for (unsigned index = 0; index < 8; index++) {
        uint32_t uart = UART0_BASE + index * 0x1000;
        unsigned port = 16 + index;
        uint32_t payload = 0x11223340 | index;

        g_assert_cmphex(qtest_readl(qts, uart + uart_hsk), ==, 0xa5);
        qtest_writel(qts, uart + uart_fifo, 1);
        qtest_writel(qts, uart + uart_mcr, BIT(4));
        qtest_writel(qts, SRAM_BASE, payload);
        dma_descriptor(qts, desc, BIT(24) | (port << 16), SRAM_BASE,
                       uart, 4, DMA_END);
        qtest_writel(qts, DMA_MODE, BIT(3));
        qtest_writel(qts, DMA_TASK, desc);
        qtest_writel(qts, DMA_ENABLE, 1);
        qtest_clock_step(qts, 1000);
        g_assert_cmphex(qtest_readl(qts, DMA_LEFT), ==, 4);
        qtest_writel(qts, uart + uart_hsk, 0xe5);
        qtest_clock_step(qts, 1000);
        g_assert_cmphex(qtest_readl(qts, DMA_INT_STATUS), ==, 7);
        g_assert_cmpuint(qtest_readl(qts, uart + uart_rfl), ==, 4);
        g_assert_cmphex(qtest_readl(qts, uart + UART_USR), ==, 0x0e);

        qtest_writel(qts, DMA_INT_STATUS, 7);
        dma_descriptor(qts, desc, BIT(16) | BIT(8) | port, uart,
                       DDR_BASE, 4, DMA_END);
        qtest_writel(qts, DMA_MODE, BIT(2));
        qtest_writel(qts, DMA_TASK, desc);
        qtest_writel(qts, DMA_ENABLE, 1);
        qtest_clock_step(qts, 1000);
        g_assert_cmphex(qtest_readl(qts, DMA_INT_STATUS), ==, 7);
        g_assert_cmphex(qtest_readl(qts, DDR_BASE), ==, payload);
        g_assert_cmpuint(qtest_readl(qts, uart + uart_rfl), ==, 0);
        g_assert_cmphex(qtest_readl(qts, uart + UART_USR), ==, 0x06);
        qtest_writel(qts, DMA_INT_STATUS, 7);
    }

    qtest_writel(qts, uart7 + uart_fifo, BIT(4) | BIT(3) | 1);
    qtest_writel(qts, uart7 + uart_halt, BIT(6) | BIT(0));
    qtest_writel(qts, uart7 + UART_IER, BIT(7) | BIT(1));
    qtest_writel(qts, SRAM_BASE, 0x04030201);
    dma_descriptor(qts, desc, BIT(24) | (23 << 16), SRAM_BASE,
                   uart7, 4, DMA_END);
    qtest_writel(qts, DMA_MODE, BIT(3));
    qtest_writel(qts, DMA_TASK, desc);
    qtest_writel(qts, DMA_ENABLE, 1);
    qtest_clock_step(qts, 2000);
    g_assert_cmpuint(qtest_readl(qts, DMA_LEFT), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, uart7 + uart_tfl), ==, 3);
    g_assert_cmpuint(qtest_readl(qts, uart7 + uart_rfl), ==, 0);
    g_assert_cmphex(qtest_readl(qts, uart7 + UART_USR), ==, 0x03);
    g_assert_cmphex(qtest_readl(qts, uart7 + UART_IIR), ==, 0xc1);
    qtest_writel(qts, uart7 + uart_halt, BIT(6));
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, DMA_INT_STATUS), ==, 7);
    g_assert_cmphex(qtest_readl(qts, uart7 + UART_IIR), ==, 0xc2);
    for (unsigned value = 1; value <= 4; value++) {
        g_assert_cmphex(qtest_readl(qts, uart7), ==, value);
    }

    qtest_writel(qts, uart7 + uart_fifo, BIT(7) | BIT(3) | 1);
    qtest_writel(qts, uart7 + UART_IER, BIT(0));
    for (unsigned index = 0; index < 63; index++) {
        qtest_writel(qts, uart7, index);
    }
    g_assert_cmpuint(qtest_readl(qts, uart7 + uart_rfl), ==, 63);
    g_assert_cmphex(qtest_readl(qts, uart7 + UART_IIR), ==, 0xc1);
    qtest_writel(qts, DMA_INT_STATUS, 7);
    dma_descriptor(qts, desc, BIT(16) | BIT(8) | 23, uart7,
                   DDR_BASE, 2, DMA_END);
    qtest_writel(qts, DMA_MODE, BIT(2));
    qtest_writel(qts, DMA_TASK, desc);
    qtest_writel(qts, DMA_ENABLE, 1);
    qtest_clock_step(qts, 1000);
    g_assert_cmpuint(qtest_readl(qts, DMA_LEFT), ==, 2);
    qtest_writel(qts, uart7, 63);
    g_assert_cmphex(qtest_readl(qts, uart7 + UART_IIR), ==, 0xc4);
    qtest_clock_step(qts, 1000);
    g_assert_cmpuint(qtest_readl(qts, DMA_LEFT), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, uart7 + uart_rfl), ==, 63);
    qtest_clock_step(qts, 5000000);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, DMA_INT_STATUS), ==, 7);
    g_assert_cmphex(qtest_readw(qts, DDR_BASE), ==, 0x0100);

    qtest_writel(qts, DMA_INT_STATUS, 7);
    qtest_writel(qts, uart7 + uart_mcr, 0);
    qtest_writel(qts, uart7 + uart_fifo, BIT(3) | 7);
    qtest_writel(qts, uart7 + uart_halt, BIT(0));
    qtest_memset(qts, SRAM_BASE, 0x5a, 129);
    dma_descriptor(qts, desc, BIT(24) | (23 << 16), SRAM_BASE,
                   uart7, 129, DMA_END);
    qtest_writel(qts, DMA_MODE, BIT(3));
    qtest_writel(qts, DMA_TASK, desc);
    qtest_writel(qts, DMA_ENABLE, 1);
    qtest_clock_step(qts, 1000);
    g_assert_cmpuint(qtest_readl(qts, uart7 + uart_tfl), ==, 128);
    g_assert_cmphex(qtest_readl(qts, uart7 + UART_USR), ==, 0x01);
    g_assert_cmpuint(qtest_readl(qts, DMA_LEFT), ==, 1);
    qtest_writel(qts, uart7 + uart_halt, 0);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, DMA_INT_STATUS), ==, 7);

    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, uart7 + uart_hsk), ==, 0xa5);
    g_assert_cmphex(qtest_readl(qts, uart7 + uart_halt), ==, 0);
    g_assert_cmphex(qtest_readl(qts, uart7 + UART_IIR), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, uart7 + uart_rfl), ==, 0);
    qtest_quit(qts);
}

static void test_dma_qspi(gconstpointer opaque)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
                                "-device w25q64,bus=qspi0");
    unsigned descriptor = SRAM_BASE;
    bool mixed_width = GPOINTER_TO_INT(opaque);
    uint8_t source[128];
    uint8_t dest[sizeof(source)];
    size_t read_size = sizeof(dest) - mixed_width;

    for (unsigned index = 0; index < sizeof(source); index++) {
        source[index] = index ^ 0xa5;
    }
    qtest_memwrite(qts, DDR_BASE, source, sizeof(source));
    qtest_writel(qts, CMU_DMA, 0x3000);
    qtest_writel(qts, CMU_QSPI0, 0x3100);
    qtest_writel(qts, QSPI_BASE + QSPI_CFG, 0x83);
    nand_xfer(qts, 0x06, 1, 0);

    qtest_writel(qts, QSPI_BASE + QSPI_TBC, 4);
    qtest_writel(qts, QSPI_BASE + QSPI_TWC, 4);
    qtest_writel(qts, QSPI_BASE + QSPI_TCFG, QSPI_START | 0x144);
    qtest_writel(qts, QSPI_BASE + QSPI_TXD, 0x00000002);

    qtest_writel(qts, QSPI_BASE + QSPI_TBC, sizeof(source));
    qtest_writel(qts, QSPI_BASE + QSPI_TWC, sizeof(source));
    qtest_writel(qts, QSPI_BASE + QSPI_TCFG, QSPI_START | 0x144);
    dma_descriptor(qts, descriptor, 0x050a0401, DDR_BASE, QSPI_BASE + QSPI_TXD,
                   sizeof(source), DMA_END);
    qtest_writel(qts, DMA_MODE, 8);
    qtest_writel(qts, DMA_TASK, descriptor);
    qtest_writel(qts, DMA_ENABLE, 1);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, DMA_LEFT), ==, sizeof(source));
    qtest_writel(qts, QSPI_BASE + QSPI_FCTL, 0x01100030);
    qtest_clock_step(qts, 2000);
    g_assert_cmphex(qtest_readl(qts, DMA_INT_STATUS), ==, 7);
    g_assert_cmphex(qtest_readl(qts, DMA_ACTIVE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, QSPI_BASE + QSPI_TCFG), ==, 0x144);
    qtest_writel(qts, QSPI_BASE + QSPI_TCFG, 0x1c4);

    qtest_writel(qts, DMA_INT_STATUS, 7);
    qtest_writel(qts, QSPI_BASE + QSPI_TBC, 4);
    qtest_writel(qts, QSPI_BASE + QSPI_TWC, 4);
    qtest_writel(qts, QSPI_BASE + QSPI_TCFG, QSPI_START | 0x144);
    qtest_writel(qts, QSPI_BASE + QSPI_TXD, 0x00000003);
    qtest_writel(qts, QSPI_BASE + QSPI_FCTL, 0x00100130);
    qtest_writel(qts, QSPI_BASE + QSPI_TBC, read_size);
    qtest_writel(qts, QSPI_BASE + QSPI_TWC, 0);
    qtest_writel(qts, QSPI_BASE + QSPI_TCFG, QSPI_START | 0x144);
    g_assert_cmphex(qtest_readl(qts, QSPI_BASE + QSPI_FSTS), ==, 64);
    dma_descriptor(qts, descriptor, mixed_width ? 0x04c1010a : 0x0401050a,
                   QSPI_BASE + QSPI_RXD, DDR_BASE + 0x1000, read_size, DMA_END);
    qtest_writel(qts, DMA_MODE, 4);
    qtest_writel(qts, DMA_TASK, descriptor);
    qtest_writel(qts, DMA_ENABLE, 1);
    qtest_clock_step(qts, 2000);
    g_assert_cmphex(qtest_readl(qts, DMA_INT_STATUS), ==, 7);
    g_assert_cmphex(qtest_readl(qts, DMA_ACTIVE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, QSPI_BASE + QSPI_FSTS), ==, 0);
    g_assert_cmphex(qtest_readl(qts, QSPI_BASE + QSPI_TCFG), ==, 0x144);
    qtest_writel(qts, QSPI_BASE + QSPI_TCFG, 0x1c4);
    qtest_memread(qts, DDR_BASE + 0x1000, dest, read_size);
    g_assert_cmpmem(dest, read_size, source, read_size);
    qtest_quit(qts);
}

static void test_dma_qspi_quantum(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
                                "-device w25q64,bus=qspi0");
    uint8_t dest[8192];

    qtest_writel(qts, CMU_DMA, 0x3000);
    qtest_writel(qts, CMU_QSPI0, 0x3100);
    qtest_writel(qts, QSPI_BASE + QSPI_CFG, 0x83);
    qtest_writel(qts, QSPI_BASE + QSPI_TBC, 4);
    qtest_writel(qts, QSPI_BASE + QSPI_TWC, 4);
    qtest_writel(qts, QSPI_BASE + QSPI_TCFG, QSPI_START | 0x144);
    qtest_writel(qts, QSPI_BASE + QSPI_TXD, 0x00000003);
    qtest_writel(qts, QSPI_BASE + QSPI_FCTL, 0x00100130);
    qtest_writel(qts, QSPI_BASE + QSPI_TBC, sizeof(dest));
    qtest_writel(qts, QSPI_BASE + QSPI_TWC, 0);
    qtest_writel(qts, QSPI_BASE + QSPI_TCFG, QSPI_START | 0x144);
    dma_descriptor(qts, SRAM_BASE, 0x0481058a, QSPI_BASE + QSPI_RXD,
                   DDR_BASE, sizeof(dest), DMA_END);
    qtest_writel(qts, DMA_MODE, 4);
    qtest_writel(qts, DMA_TASK, SRAM_BASE);
    qtest_writel(qts, DMA_ENABLE, 1);

    qtest_clock_step(qts, 1000);
    g_assert_cmpuint(qtest_readl(qts, DMA_LEFT), ==, sizeof(dest) / 2);
    g_assert_cmphex(qtest_readl(qts, DMA_INT_STATUS), ==, 1);
    g_assert_cmphex(qtest_readl(qts, DMA_ACTIVE), ==, 1);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, DMA_INT_STATUS), ==, 7);
    g_assert_cmphex(qtest_readl(qts, DMA_ACTIVE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, QSPI_BASE + QSPI_FSTS), ==, 0);
    qtest_memread(qts, DDR_BASE, dest, sizeof(dest));
    for (unsigned index = 0; index < sizeof(dest); index++) {
        g_assert_cmphex(dest[index], ==, 0xff);
    }
    qtest_quit(qts);
}

static void test_qspi_multiline_output(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    qtest_writel(qts, CMU_QSPI0, 0x3100);
    qtest_writel(qts, QSPI_BASE + QSPI_CFG, 0x83);
    for (unsigned mode = 28; mode <= 29; mode++) {
        qtest_writel(qts, QSPI_BASE + QSPI_ISTS, QSPI_DONE);
        qtest_writel(qts, QSPI_BASE + QSPI_TBC, 128);
        qtest_writel(qts, QSPI_BASE + QSPI_TWC, 128);
        qtest_writel(qts, QSPI_BASE + QSPI_TMC, BIT(mode) | 4);
        qtest_writel(qts, QSPI_BASE + QSPI_TCFG, QSPI_START | 0x44);
        for (unsigned offset = 0; offset < 128; offset += 4) {
            qtest_writel(qts, QSPI_BASE + QSPI_TXD, offset);
        }
        g_assert_true(qtest_readl(qts, QSPI_BASE + QSPI_ISTS) & QSPI_DONE);
        g_assert_cmphex(qtest_readl(qts, QSPI_BASE + QSPI_FSTS), ==, 4);
        qtest_readl(qts, QSPI_BASE + QSPI_RXD);
        g_assert_cmphex(qtest_readl(qts, QSPI_BASE + QSPI_FSTS), ==, 0);
    }
    qtest_quit(qts);
}

static void test_sid(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");

    g_assert_cmphex(qtest_readl(qts, CMU_SID), ==, 0x100);
    g_assert_cmphex(qtest_readl(qts, SID_FEATURE), ==, 0);
    qtest_writel(qts, CMU_SID, 0x3100);
    g_assert_cmphex(qtest_readl(qts, CMU_SID), ==, 0x1100);
    g_assert_cmphex(qtest_readl(qts, SID_CONTROL), ==, 0x200);
    g_assert_cmphex(qtest_readl(qts, SID_FEATURE), ==, 0xc00000);
    qtest_writel(qts, SID_TIMING, 0x0402ffd8);
    g_assert_cmphex(qtest_readl(qts, SID_TIMING), ==, 0x0402ffd8);

    qtest_writel(qts, SID_ADDRESS, 0x24);
    qtest_writel(qts, SID_CONTROL, SID_READ);
    g_assert_cmphex(qtest_readl(qts, SID_READ_DATA), ==, 0xc00000);
    g_assert_cmphex(qtest_readl(qts, SID_CONTROL), ==, 0x200);
    qtest_writel(qts, SID_ADDRESS, 0x124);
    qtest_writel(qts, SID_CONTROL, SID_READ);
    g_assert_cmphex(qtest_readl(qts, SID_READ_DATA), ==, 0);
    qtest_writel(qts, SID_FEATURE, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, SID_FEATURE), ==, 0xc00000);

    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, CMU_SID), ==, 0x100);
    qtest_writel(qts, CMU_SID, 0x1100);
    g_assert_cmphex(qtest_readl(qts, SID_TIMING), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SID_FEATURE), ==, 0xc00000);
    qtest_quit(qts);
}

static uint32_t sid_direct_read(QTestState *qts, uint32_t offset)
{
    qtest_writel(qts, SID_ADDRESS, offset);
    qtest_writel(qts, SID_CONTROL, SID_READ);
    return qtest_readl(qts, SID_READ_DATA);
}

static void test_sid_chipid(void)
{
    static const uint8_t chipid[] = {
        0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
        0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xae, 0xff,
    };
    uint8_t data[sizeof(chipid)];
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
        "-global artinchip-sid.chipid-word0=0x33221100 "
        "-global artinchip-sid.chipid-word1=0x77665544 "
        "-global artinchip-sid.mark-word=0xbbaa9988 "
        "-global artinchip-sid.cp-word=0xffaeddcc "
        "-global artinchip-sid.feature-word=0x50000");

    qtest_writel(qts, CMU_SID, 0x1100);
    qtest_memread(qts, SID_SHADOW + 0x10, data, sizeof(data));
    g_assert_cmpmem(data, sizeof(data), chipid, sizeof(chipid));
    for (unsigned i = 0; i < sizeof(data); i += 4) {
        uint32_t word = ldl_le_p(data + i);

        g_assert_cmphex(sid_direct_read(qts, 0x10 + i), ==, word);
        qtest_writel(qts, SID_SHADOW + 0x10 + i, ~word);
        g_assert_cmphex(qtest_readl(qts, SID_SHADOW + 0x10 + i), ==, word);
    }
    /* CP revision occupies the last CHIPID word, not controller +0x1c. */
    g_assert_cmphex(extract32(ldl_le_p(data + 12), 20, 6), ==, 0x3a);
    g_assert_cmphex(qtest_readl(qts, SID_PACKAGE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SID_SHADOW + 0x0c), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SID_SHADOW + 0x20), ==, 0);
    g_assert_cmphex(sid_direct_read(qts, 0x110), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SID_FEATURE), ==, 0x00c50000);
    g_assert_cmphex(sid_direct_read(qts, 0x24), ==, 0x00c50000);
    qtest_quit(qts);
}

static void test_sid_calibration(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
        "-global artinchip-sid.cp-word=0xa00000 "
        "-global artinchip-sid.ldo-word=0x12 "
        "-global artinchip-sid.adc-word=0x79679e");

    qtest_writel(qts, CMU_SID, 0x1100);
    qtest_writel(qts, SID_SHADOW + 0x2c, 0);
    g_assert_cmphex(qtest_readl(qts, SID_SHADOW + 0x1c), ==, 0xa00000);
    g_assert_cmphex(qtest_readl(qts, SID_SHADOW + 0x28), ==, 0x12);
    g_assert_cmphex(qtest_readl(qts, SID_SHADOW + 0x2c), ==, 0x79679e);
    g_assert_cmphex(sid_direct_read(qts, 0x2c), ==, 0x79679e);
    qtest_quit(qts);
}

static void test_sid_retention(void)
{
    static const uint32_t words[] = {
        0x12345678, 0x87654321, 0xdeadbeef, 0xa00000,
        0, 0xc50000, 0x12, 0x79679e,
    };
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
        "-global artinchip-sid.chipid-word0=0x12345678 "
        "-global artinchip-sid.chipid-word1=0x87654321 "
        "-global artinchip-sid.mark-word=0xdeadbeef "
        "-global artinchip-sid.cp-word=0xa00000 "
        "-global artinchip-sid.feature-word=0x50000 "
        "-global artinchip-sid.ldo-word=0x12 "
        "-global artinchip-sid.adc-word=0x79679e");

    qtest_writel(qts, CMU_SID, 0x1100);
    g_assert_cmphex(sid_direct_read(qts, 0x2c), ==, 0x79679e);
    qtest_writel(qts, CMU_SID, 0);
    g_assert_cmphex(qtest_readl(qts, SID_SHADOW + 0x10), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SID_READ_DATA), ==, 0);
    qtest_writel(qts, CMU_SID, 0x1000);
    g_assert_cmphex(qtest_readl(qts, SID_READ_DATA), ==, 0x79679e);
    for (unsigned i = 0; i < ARRAY_SIZE(words); i++) {
        g_assert_cmphex(qtest_readl(qts, SID_SHADOW + 0x10 + 4 * i), ==,
                        words[i]);
    }
    qtest_system_reset(qts);
    qtest_writel(qts, CMU_SID, 0x1100);
    g_assert_cmphex(qtest_readl(qts, SID_READ_DATA), ==, 0);
    for (unsigned i = 0; i < ARRAY_SIZE(words); i++) {
        g_assert_cmphex(sid_direct_read(qts, 0x10 + 4 * i), ==, words[i]);
    }
    qtest_quit(qts);
}

static void test_sid_boot_fuses(void)
{
    static const struct {
        uint32_t offset;
        uint32_t value;
    } fuses[] = { { 0x30, 0x8000 }, { 0x38, 0x90000 } };
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
        "-global artinchip-sid.boot-config-word=0x8000 "
        "-global artinchip-sid.security-word=0x90000");

    qtest_writel(qts, CMU_SID, 0x1100);
    for (unsigned index = 0; index < ARRAY_SIZE(fuses); index++) {
        unsigned offset = fuses[index].offset;

        qtest_writel(qts, SID_SHADOW + offset, UINT32_MAX);
        g_assert_cmphex(qtest_readl(qts, SID_SHADOW + offset), ==,
                        fuses[index].value);
        qtest_writel(qts, SID_ADDRESS, offset);
        qtest_writel(qts, SID_CONTROL, SID_READ);
        g_assert_cmphex(qtest_readl(qts, SID_READ_DATA), ==,
                        fuses[index].value);
    }

    qtest_system_reset(qts);
    qtest_writel(qts, CMU_SID, 0x1100);
    g_assert_cmphex(qtest_readl(qts, SID_READ_DATA), ==, 0);
    for (unsigned index = 0; index < ARRAY_SIZE(fuses); index++) {
        g_assert_cmphex(qtest_readl(qts, SID_SHADOW + fuses[index].offset), ==,
                        fuses[index].value);
    }
    qtest_quit(qts);
}

static void test_can(void)
{
    QTestState *qts = qtest_init("-object can-bus,id=lab "
                               "-M artinchip-d21x-d213ecv-demo,canbus0=lab,canbus1=lab");
    static const uint8_t frame[] = { 2, 0x24, 0x60, 0x12, 0x34 };
    uint32_t enable = PLIC_BASE + PLIC_M_ENABLE + (CAN0_IRQ / 32) * 4;

    g_assert_cmphex(qtest_readl(qts, CAN0_BASE + CAN_MODE), ==, 0);
    qtest_writel(qts, CMU_CAN0, 0x3000);
    qtest_writel(qts, CMU_CAN1, 0x3000);
    g_assert_cmphex(qtest_readl(qts, CAN0_BASE + CAN_MODE), ==, 1);
    g_assert_cmphex(qtest_readb(qts, CAN0_BASE + 0x034), ==, 96);
    qtest_writel(qts, CAN0_BASE + 0x018, 0x41);
    qtest_writel(qts, CAN0_BASE + 0x01c, 0x1c);
    for (unsigned index = 4; index < 8; index++) {
        qtest_writel(qts, CAN1_BASE + CAN_BUFFER + index * 4, 0xff);
    }
    qtest_writel(qts, CAN0_BASE + CAN_MODE, 0);
    qtest_writel(qts, CAN1_BASE + CAN_MODE, 0);
    g_assert_cmphex(qtest_readl(qts, CAN0_BASE + 0x018), ==, 0x41);
    g_assert_cmphex(qtest_readl(qts, CAN0_BASE + 0x01c), ==, 0x1c);
    qtest_writel(qts, PLIC_BASE + CAN0_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + CAN1_IRQ * 4, 1);
    qtest_writel(qts, enable,
                (1u << (CAN0_IRQ % 32)) | (1u << (CAN1_IRQ % 32)));
    qtest_writel(qts, CAN0_BASE + CAN_IRQ_ENABLE, 0x82);
    qtest_writel(qts, CAN1_BASE + CAN_IRQ_ENABLE, 9);

    for (unsigned index = 0; index < ARRAY_SIZE(frame); index++) {
        qtest_writel(qts, CAN0_BASE + CAN_BUFFER + index * 4, frame[index]);
    }
    qtest_writel(qts, CAN0_BASE + CAN_COMMAND, 1);
    g_assert_cmphex(qtest_readl(qts, CAN0_BASE + CAN_IRQ), ==, 2);
    g_assert_cmphex(qtest_readl(qts, CAN0_BASE + CAN_IRQ), ==, 2);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, CAN0_IRQ);
    qtest_writel(qts, CAN0_BASE + CAN_IRQ, 2);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, CAN0_IRQ);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, CAN1_IRQ);
    g_assert_cmpuint(qtest_readl(qts, CAN1_BASE + CAN_RX_COUNT), ==, 1);
    for (unsigned index = 0; index < ARRAY_SIZE(frame); index++) {
        g_assert_cmphex(qtest_readl(qts, CAN1_BASE + CAN_BUFFER + index * 4),
                        ==, frame[index]);
    }
    qtest_writel(qts, CAN1_BASE + CAN_IRQ, 1);
    g_assert_cmphex(qtest_readl(qts, CAN1_BASE + CAN_IRQ), ==, 1);
    qtest_writel(qts, CAN1_BASE + CAN_COMMAND, 4);
    qtest_writel(qts, CAN1_BASE + CAN_IRQ, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, CAN1_IRQ);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);

    for (unsigned index = 0; index < 13; index++) {
        qtest_writel(qts, CAN0_BASE + CAN_COMMAND, 1);
    }
    g_assert_cmpuint(qtest_readl(qts, CAN1_BASE + CAN_RX_COUNT), ==, 12);
    g_assert_cmphex(qtest_readl(qts, CAN1_BASE + CAN_IRQ), ==, 9);
    g_assert_cmphex(qtest_readl(qts, CAN1_BASE + CAN_STATUS), ==, 0xf);
    qtest_writel(qts, CAN1_BASE + CAN_COMMAND, 8);
    qtest_writel(qts, CAN1_BASE + CAN_IRQ, 8);
    g_assert_cmphex(qtest_readl(qts, CAN1_BASE + CAN_IRQ), ==, 1);

    qtest_writel(qts, CMU_CAN1, 0x2000);
    qtest_writel(qts, CAN0_BASE + CAN_IRQ, 2);
    qtest_writel(qts, CAN0_BASE + CAN_COMMAND, 1);
    g_assert_cmphex(qtest_readl(qts, CAN0_BASE + CAN_IRQ), ==, 0x80);
    g_assert_cmphex(qtest_readl(qts, CAN0_BASE + 0x030), ==, 0xd9);
    g_assert_cmphex(qtest_readl(qts, CAN0_BASE + 0x03c), ==, 8);
    qtest_writel(qts, CMU_CAN1, 0x3000);
    g_assert_cmpuint(qtest_readl(qts, CAN1_BASE + CAN_RX_COUNT), ==, 12);
    qtest_writel(qts, CMU_CAN1, 0);
    qtest_writel(qts, CMU_CAN1, 0x3000);
    g_assert_cmpuint(qtest_readl(qts, CAN1_BASE + CAN_RX_COUNT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CAN1_BASE + CAN_MODE), ==, 1);
    qtest_quit(qts);
}

static uint32_t sdmc_send(QTestState *qts, uint32_t command, uint32_t argument)
{
    qtest_writel(qts, SDMC1_BASE + SDMC_RAW, UINT32_MAX);
    qtest_writel(qts, SDMC1_BASE + SDMC_ARG, argument);
    qtest_writel(qts, SDMC1_BASE + SDMC_CMD, command | (1u << 31));
    g_assert_cmphex(qtest_readl(qts, SDMC1_BASE + SDMC_RAW) & 0x106, ==, 4);
    return qtest_readl(qts, SDMC1_BASE + SDMC_RESP);
}

static void test_sdmc(void)
{
    g_autofree char *path = NULL;
    int fd = g_file_open_tmp("d213-sdmc-XXXXXX", &path, NULL);
    QTestState *qts;
    uint32_t desc = DDR_BASE + 0x1000;
    uint32_t buffer = DDR_BASE + 0x2000;
    uint32_t rca;
    uint8_t expected[512];
    uint8_t actual[512];
    const unsigned descriptors = 1025;
    const uint32_t chain = DDR_BASE + 0x10000;
    const uint32_t tail = chain + (descriptors - 1) * 16;
    g_autofree uint32_t *entries = g_new0(uint32_t, descriptors * 4);

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, 4 << 20), ==, 0);
    close(fd);
    qts = qtest_initf("-M artinchip-d21x-d213ecv-demo "
                      "-drive if=none,format=raw,id=card,file=%s "
                      "-device sd-card,bus=sdmc1,drive=card", path);
    qtest_writel(qts, CMU_SDMC0, 0x3000);
    qtest_writel(qts, SDMC0_BASE + SDMC_CMD, 0x80000048);
    g_assert_cmphex(qtest_readl(qts, SDMC0_BASE + SDMC_RAW), ==, 0x104);
    qtest_writel(qts, SDMC0_BASE + SDMC_RAW, 0x104);
    g_assert_cmphex(qtest_readl(qts, SDMC0_BASE + SDMC_RAW), ==, 0);

    qtest_writel(qts, CMU_SDMC1, 0x3100);
    g_assert_cmphex(qtest_readl(qts, SDMC1_BASE + SDMC_HOST_INFO), ==, BIT(7));
    qtest_writel(qts, PLIC_BASE + SDMC1_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE + (SDMC1_IRQ / 32) * 4,
                BIT(SDMC1_IRQ % 32));
    qtest_writel(qts, SDMC1_BASE + SDMC_CLOCK, 1);
    qtest_writel(qts, SDMC1_BASE + SDMC_CMD, BIT(31) | BIT(21));
    qtest_writel(qts, SDMC1_BASE + SDMC_MASK, BIT(2));
    qtest_writel(qts, SDMC1_BASE + SDMC_CONTROL, BIT(4) | 7);
    g_assert_cmphex(qtest_readl(qts, SDMC1_BASE + SDMC_CONTROL), ==, BIT(4));
    g_assert_cmphex(qtest_readl(qts, SDMC1_BASE + SDMC_CLOCK), ==, 1);
    qtest_writel(qts, SDMC1_BASE + SDMC_CMD, BIT(31));
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, SDMC1_IRQ);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, SDMC1_IRQ);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, SDMC1_IRQ);
    qtest_writel(qts, SDMC1_BASE + SDMC_RAW, BIT(2));
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, SDMC1_IRQ);
    qtest_writel(qts, SDMC1_BASE + SDMC_MASK, 0);
    g_assert_cmphex(sdmc_send(qts, 0x48, 0x1aa), ==, 0x1aa);
    sdmc_send(qts, 0x40 | 55, 0);
    g_assert_cmphex(sdmc_send(qts, 0x40 | 41, 0x00ff8000) >> 31, ==, 1);
    sdmc_send(qts, 0xc0 | 2, 0);
    rca = sdmc_send(qts, 0x40 | 3, 0) & 0xffff0000;
    g_assert_cmphex(rca, !=, 0);
    sdmc_send(qts, 0x40 | 7, rca);

    qtest_writel(qts, SDMC1_BASE, 1);
    qtest_writel(qts, SDMC1_BASE + 4, sizeof(expected));
    sdmc_send(qts, 0x640 | 24, 0);
    for (unsigned index = 0; index < sizeof(expected); index += 4) {
        uint32_t word = 0x21436500 | (index / 4);

        stl_le_p(expected + index, word);
        qtest_writel(qts, SDMC1_BASE + SDMC_FIFO, word);
    }
    g_assert_cmphex(qtest_readl(qts, SDMC1_BASE + SDMC_RAW), ==, 0xc);

    qtest_writel(qts, SDMC1_BASE + SDMC_CONTROL, 0x02000010);
    qtest_writel(qts, SDMC1_BASE + 0x080, 0x82);
    qtest_writel(qts, SDMC1_BASE + 0x088, desc);
    qtest_writel(qts, SDMC1_BASE + 0x090, 2);
    qtest_writel(qts, desc, 0x80000018);
    qtest_writel(qts, desc + 4, 256);
    qtest_writel(qts, desc + 8, buffer);
    qtest_writel(qts, desc + 12, desc + 16);
    qtest_writel(qts, desc + 16, 0x80000014);
    qtest_writel(qts, desc + 20, 256);
    qtest_writel(qts, desc + 24, buffer + 256);
    sdmc_send(qts, 0x240 | 17, 0);
    g_assert_cmphex(qtest_readl(qts, SDMC1_BASE + 0x08c), ==, 0x102);
    g_assert_cmphex(qtest_readl(qts, desc), ==, 0x18);
    g_assert_cmphex(qtest_readl(qts, desc + 16), ==, 0x14);
    qtest_memread(qts, buffer, actual, sizeof(actual));
    g_assert_cmpmem(actual, sizeof(actual), expected, sizeof(expected));
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, SDMC1_IRQ);
    qtest_writel(qts, SDMC1_BASE + 0x08c, 0x102);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, SDMC1_IRQ);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);

    sdmc_send(qts, 0x240 | 17, 0);
    g_assert_cmphex(qtest_readl(qts, SDMC1_BASE + 0x08c), ==, 0x210);
    g_assert_cmphex(qtest_readl(qts, SDMC1_BASE + SDMC_RAW), ==, 0x804);

    sdmc_send(qts, BIT(14) | BIT(6) | 12, 0);
    qtest_writel(qts, SDMC1_BASE + 0x08c, 0x210);
    for (unsigned index = 0; index < descriptors; index++) {
        bool last = index == descriptors - 1;

        entries[index * 4] = cpu_to_le32(BIT(31) | (last ? BIT(2) : BIT(4)) |
                                         (index == 0 ? BIT(3) : 0));
        entries[index * 4 + 1] = cpu_to_le32(sizeof(expected));
        entries[index * 4 + 2] = cpu_to_le32(buffer + (last ? 512 : 0));
        entries[index * 4 + 3] = cpu_to_le32(last ? 0 :
                                              chain + (index + 1) * 16);
    }
    qtest_memwrite(qts, chain, entries, descriptors * 16);
    qtest_writel(qts, buffer + 512, UINT32_MAX);
    qtest_writel(qts, SDMC1_BASE, descriptors);
    qtest_writel(qts, SDMC1_BASE + 0x088, chain);
    sdmc_send(qts, BIT(12) | BIT(9) | BIT(6) | 18, 0);
    g_assert_cmphex(qtest_readl(qts, SDMC1_BASE + 0x08c), ==, 0x102);
    g_assert_cmphex(qtest_readl(qts, SDMC1_BASE + 0x028), ==,
                    descriptors * 512);
    g_assert_cmphex(qtest_readl(qts, tail), ==, BIT(2));
    g_assert_cmphex(qtest_readl(qts, buffer + 512), ==, 0);

    qtest_writel(qts, CMU_SDMC1, 0);
    qtest_writel(qts, CMU_SDMC1, 0x3100);
    g_assert_cmphex(qtest_readl(qts, SDMC1_BASE + SDMC_RAW), ==, 0);
    qtest_qmp_assert_success(qts, "{'execute':'quit'}");
    qtest_wait_qemu(qts);
    qtest_quit(qts);

    fd = open(path, O_RDONLY | O_BINARY);
    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(read(fd, actual, sizeof(actual)), ==, sizeof(actual));
    g_assert_cmpmem(actual, sizeof(actual), expected, sizeof(expected));
    close(fd);
    g_assert_cmpint(g_unlink(path), ==, 0);
}

static void test_i2s_playback(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");
    const uint32_t base = 0x18601000;
    const uint32_t cmu = 0x18020824;

    /* 24 MHz oscillator, BCLK /16, stereo 16-bit: 21333 ns per frame. */
    qtest_writel(qts, cmu, 0x3100);
    qtest_writel(qts, base + 0x04, 0xf33);
    qtest_writel(qts, base + 0x24, 0x172);
    qtest_writel(qts, base + 0x30, 1);
    qtest_writel(qts, base + 0x34, 0x110003);
    qtest_writel(qts, base + 0x48, 0x76543210);
    for (unsigned i = 0; i < 4; i++) {
        qtest_writew(qts, base + 0x20, i);
    }
    qtest_writel(qts, base, 0x60115);
    qtest_clock_step(qts, 21000);
    g_assert_cmphex(qtest_readl(qts, base + 0x18), ==, 0x107c0000);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, base + 0x18), ==, 0x107e0000);
    qtest_writel(qts, cmu, 0x3000);
    qtest_clock_step(qts, 50000);
    g_assert_cmphex(qtest_readl(qts, base + 0x18), ==, 0x107e0000);
    qtest_writel(qts, cmu, 0x3100);
    qtest_clock_step(qts, 22000);
    g_assert_cmphex(qtest_readl(qts, base + 0x18), ==, 0x10800000);
    g_assert_cmphex(qtest_readl(qts, base + 0x0c) & BIT(6), ==, 0);
    qtest_clock_step(qts, 22000);
    g_assert_cmphex(qtest_readl(qts, base + 0x0c) & BIT(6), ==, BIT(6));
    g_assert_cmphex(qtest_readl(qts, base + 0x2c), ==, 0);
    qtest_writel(qts, base, 0x60111);
    qtest_writel(qts, base + 0x0c, BIT(6));
    qtest_clock_step(qts, 50000);
    g_assert_cmphex(qtest_readl(qts, base + 0x0c) & BIT(6), ==, 0);
    qtest_quit(qts);
}

static void test_i2s_playback_dma(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");
    const uint32_t base = 0x18601000;
    const uint32_t desc = SRAM_BASE + 0x4000;
    const uint32_t config = BIT(25) | BIT(24) | (13 << 16) | BIT(9) | 1;

    /* 24 MHz / 4 / 32 = 187.5 kHz. A batch spans 42.666 us. */
    qtest_writel(qts, CMU_DMA, 0x3000);
    qtest_writel(qts, 0x18020824, 0x3100);
    qtest_writel(qts, base + 0x04, 0xf33);
    qtest_writel(qts, base + 0x24, 0x131);
    qtest_writel(qts, base + 0x30, 1);
    qtest_writel(qts, base + 0x34, 0x110003);
    qtest_writel(qts, base + 0x48, 0x76543210);
    dma_descriptor(qts, desc, config, DDR_BASE, base + 0x20, 160, DMA_END);
    qtest_writel(qts, DMA_MODE, BIT(3));
    qtest_writel(qts, DMA_TASK, desc);
    qtest_writel(qts, DMA_ENABLE, 1);
    qtest_writel(qts, base + 0x1c, BIT(7));
    qtest_writel(qts, base, 0x60115);

    /* The DMA controller fills to 64 samples, then refills 16 at once. */
    qtest_clock_step(qts, 42000);
    g_assert_cmpuint(qtest_readl(qts, DMA_LEFT), ==, 32);
    g_assert_cmphex(qtest_readl(qts, base + 0x18), ==, 0x10400000);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, base + 0x18), ==, 0x10500000);
    qtest_clock_step(qts, 1000);
    g_assert_cmpuint(qtest_readl(qts, DMA_LEFT), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, base + 0x28), ==, 80);
    g_assert_cmphex(qtest_readl(qts, base + 0x18), ==, 0x10400000);

    /* A low watermark and PIO both need single-frame service. */
    qtest_writel(qts, base + 0x14, 4 << 12);
    qtest_clock_step(qts, 6000);
    g_assert_cmphex(qtest_readl(qts, base + 0x18), ==, 0x10420000);
    qtest_writel(qts, base + 0x14, 64 << 12);
    qtest_clock_step(qts, 6000);
    g_assert_cmphex(qtest_readl(qts, base + 0x18), ==, 0x10420000);
    qtest_writel(qts, base + 0x1c, 0);
    qtest_clock_step(qts, 6000);
    g_assert_cmphex(qtest_readl(qts, base + 0x18), ==, 0x10440000);
    g_assert_cmphex(qtest_readl(qts, base + 0x0c) & BIT(6), ==, 0);
    g_assert_cmphex(qtest_readl(qts, base + 0x2c), ==, 0);
    qtest_quit(qts);
}

static void test_i2s_loopback_dma(void)
{
    static const uint32_t samples[] = {
        0x10203451, 0x8765dcba, 0x00008000, 0x7fff0000,
        0xdeadbeef, 0x12345678, 0x76543210, 0xffffa001,
    };
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");
    const uint32_t tx_desc = SRAM_BASE + 0x4000;
    const uint32_t rx_desc = tx_desc + 0x20;
    const uint32_t tx_ram = DDR_BASE;
    const uint32_t rx_ram = DDR_BASE + 0x100;
    const unsigned rx_channel = 0x40;
    const unsigned count = ARRAY_SIZE(samples);
    const uint32_t last_sample = samples[count - 1];

    qtest_writel(qts, CMU_DMA, 0x3000);
    g_assert_cmphex(qtest_readl(qts, 0x18020024), ==, 0x88002801);
    qtest_writel(qts, 0x18020064, 0x0011ffff);
    qtest_writel(qts, 0x18020084, 0xc0000000);
    qtest_writel(qts, 0x18020024, 0x88151200);
    g_assert_cmphex(qtest_readl(qts, 0x18020024), ==, 0x88171200);

    for (unsigned index = 0; index < 2; index++) {
        const uint32_t base = 0x18600000 + index * 0x1000;
        const uint32_t cmu = 0x18020820 + index * 4;
        const unsigned port = 12 + index;
        const unsigned irq = 52 + index;
        const unsigned width = index + 1;
        const unsigned bytes = 1 << width;
        const unsigned resolution = index ? 7 : 3;
        const unsigned length = count * bytes;
        const unsigned format = ((bytes * 8 - 1) << 8) | resolution * 0x11;
        const unsigned config = (width << 25) | (width << 9);
        const unsigned gate = 0x3113;

        g_assert_cmphex(qtest_readl(qts, base + 0x74), ==, 0);
        qtest_writel(qts, cmu, gate);
        g_assert_cmphex(qtest_readl(qts, base + 0x74), ==, 0x100);
        g_assert_cmphex(qtest_readl(qts, base + 0x18), ==, 0x10800000);
        qtest_writel(qts, PLIC_BASE + irq * 4, 1);
        qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE + 4, BIT(irq % 32));
        qtest_writel(qts, base + 0x04, format);
        qtest_writel(qts, base + 0x14, 0x40005);
        qtest_writel(qts, base + 0x24, 0x20);
        qtest_writel(qts, base + 0x30, 0x11);
        qtest_writel(qts, base + 0x34, 0x110003);
        qtest_writel(qts, base + 0x48, 0x76543210);
        qtest_writel(qts, base + 0x64, 0x110000);
        qtest_writel(qts, base + 0x6c, 0x76543210);

        for (unsigned sample = 0; sample < count; sample++) {
            if (bytes == 2) {
                qtest_writew(qts, tx_ram + sample * bytes, samples[sample]);
            } else {
                qtest_writel(qts, tx_ram + sample * bytes, samples[sample]);
            }
            qtest_writel(qts, rx_ram + sample * sizeof(uint32_t), 0);
        }
        dma_descriptor(qts, tx_desc, config | BIT(24) | (port << 16) | 1,
                       tx_ram, base + 0x20, length, DMA_END);
        dma_descriptor(qts, rx_desc, config | BIT(16) | BIT(8) | port,
                       base + 0x10, rx_ram, length - bytes, DMA_END);
        qtest_writel(qts, DMA_MODE, BIT(3));
        qtest_writel(qts, DMA_TASK, tx_desc);
        qtest_writel(qts, DMA_ENABLE, 1);
        qtest_writel(qts, DMA_MODE + rx_channel, BIT(2));
        qtest_writel(qts, DMA_TASK + rx_channel, rx_desc);
        qtest_writel(qts, DMA_ENABLE + rx_channel, 1);
        qtest_writel(qts, base + 0x1c, 0x89);
        qtest_clock_step(qts, 1000);
        g_assert_cmpuint(qtest_readl(qts, DMA_LEFT), ==, length);
        g_assert_cmpuint(qtest_readl(qts, DMA_LEFT + rx_channel), ==,
                         length - bytes);

        qtest_writel(qts, base, 0x6011f);
        qtest_clock_step(qts, 1000);
        g_assert_cmpuint(qtest_readl(qts, base + 0x28), ==, count);
        g_assert_cmpuint(qtest_readl(qts, base + 0x2c), ==, 0);
        qtest_writel(qts, cmu, gate & ~BIT(8));
        qtest_clock_step(qts, 20000);
        g_assert_cmpuint(qtest_readl(qts, base + 0x2c), ==, 0);
        qtest_writel(qts, cmu, gate);

        qtest_clock_step(qts, bytes == 2 ? 2665 : 5332);
        g_assert_cmpuint(qtest_readl(qts, base + 0x2c), ==, 0);
        qtest_clock_step(qts, 2);
        g_assert_cmpuint(qtest_readl(qts, base + 0x2c), ==, 2);
        qtest_clock_step(qts, 30000);
        g_assert_cmphex(qtest_readl(qts, DMA_INT_STATUS), ==, 0x77);
        g_assert_cmpuint(qtest_readl(qts, base + 0x2c), ==, count);
        g_assert_cmpuint(qtest_readl(qts, base + 0x18) & 0x7f, ==, 1);
        for (unsigned sample = 0; sample < count - 1; sample++) {
            uint32_t address = rx_ram + sample * bytes;

            if (bytes == 2) {
                g_assert_cmphex(qtest_readw(qts, address), ==,
                                (uint16_t)samples[sample]);
            } else {
                g_assert_cmphex(qtest_readl(qts, address), ==, samples[sample]);
            }
        }
        g_assert_cmphex(qtest_readl(qts, base + 0x10), ==,
                        bytes == 2 ? (uint32_t)(int16_t)last_sample :
                                     last_sample);
        g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, irq);
        qtest_writel(qts, base + 0x0c, 1);
        qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, irq);
        g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);

        qtest_writel(qts, base, 0x60000);
        qtest_writel(qts, base + 0x20, 0x6996);
        g_assert_cmphex(qtest_readl(qts, base + 0x18), ==, 0x107f0000);
        qtest_writel(qts, base + 0x14, 0x3040005);
        g_assert_cmphex(qtest_readl(qts, base + 0x14), ==, 0x40005);
        g_assert_cmphex(qtest_readl(qts, base + 0x18), ==, 0x10800000);
        qtest_writel(qts, cmu, gate & ~BIT(13));
        qtest_writel(qts, cmu, gate);
        g_assert_cmpuint(qtest_readl(qts, base + 0x28), ==, 0);
        g_assert_cmphex(qtest_readl(qts, base + 0x14), ==, 0x400f0);
        qtest_writel(qts, DMA_INT_STATUS, 0x77);
    }
    qtest_quit(qts);
}

static void test_codec_dma(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");
    unsigned descriptor = SRAM_BASE + 0x4000;
    unsigned config = (1 << 25) | (1 << 24) | (CODEC_DMA << 16) | (1 << 9) | 1;

    g_assert_cmphex(qtest_readl(qts, CODEC_BASE + 0x5c), ==, 0);
    qtest_writel(qts, CMU_CODEC, 0x3100);
    g_assert_cmphex(qtest_readl(qts, CODEC_BASE + 0x5c), ==, 0x7fff7fff);
    g_assert_cmphex(qtest_readl(qts, CODEC_BASE + 0xfc), ==, 0x100);
    qtest_writel(qts, CODEC_BASE + 0x5c, 0x12340056);
    g_assert_cmphex(qtest_readl(qts, CODEC_BASE + 0x5c), ==, 0x12340056);
    qtest_writel(qts, CODEC_BASE + 0x34, 1);
    qtest_writel(qts, CODEC_BASE + 0x60, 2);

    qtest_writel(qts, CMU_DMA, 0x3000);
    qtest_writel(qts, DDR_BASE, 0x80007fff);
    dma_descriptor(qts, descriptor, config, DDR_BASE, CODEC_BASE + 0x48,
                   4, DMA_END);
    qtest_writel(qts, DMA_MODE, 8);
    qtest_writel(qts, DMA_TASK, descriptor);
    qtest_writel(qts, DMA_ENABLE, 1);
    qtest_clock_step(qts, 2000);
    g_assert_cmphex(qtest_readl(qts, DMA_LEFT), ==, 4);
    g_assert_cmphex(qtest_readl(qts, CODEC_BASE + 0x3c), ==, 0x800000);

    qtest_writel(qts, CODEC_BASE + 0x38, 0x80);
    qtest_clock_step(qts, 2000);
    g_assert_cmphex(qtest_readl(qts, DMA_INT_STATUS), ==, 7);
    g_assert_cmphex(qtest_readl(qts, CODEC_BASE + 0x3c), ==, 0x7e0000);

    qtest_writel(qts, CODEC_BASE + 0x34, 0x80000001);
    g_assert_cmphex(qtest_readl(qts, CODEC_BASE + 0x34), ==, 1);
    g_assert_cmphex(qtest_readl(qts, CODEC_BASE + 0x3c), ==, 0x800000);
    qtest_writel(qts, CODEC_BASE + 0x60, 4);
    g_assert_cmphex(qtest_readl(qts, CODEC_BASE + 0x34), ==, 0x4000);
    g_assert_cmphex(qtest_readl(qts, CODEC_BASE + 0x60), ==, 0);
    qtest_quit(qts);
}

static void test_codec_capture_path(bool adc, bool stereo)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
                                "-audio driver=none");
    unsigned port = adc ? CODEC_ADC_DMA : CODEC_DMA;
    unsigned data = adc ? 0x90 : 0x40;
    unsigned control = adc ? 0x70 : 0x00;
    unsigned enable_bit = adc ? 6 : 4;
    unsigned fifo = adc ? 0x84 : 0x30;
    unsigned enable = adc ? 0x88 : 0x38;
    unsigned count = adc ? 0x94 : 0x44;
    unsigned status = adc ? 0x8c : 0x3c;
    uint32_t reset_status = adc ? 0 : 0x800000;
    uint32_t descriptor = SRAM_BASE + 0x4000;
    unsigned width = stereo ? 2 : 1;
    uint32_t config = (width << 25) | (1 << 16) | (width << 9) |
                      (1 << 8) | port;

    qtest_writel(qts, CMU_CODEC, 0x3100);
    qtest_writel(qts, CMU_DMA, 0x3000);
    qtest_writel(qts, DDR_BASE, UINT32_MAX);
    dma_descriptor(qts, descriptor, config, CODEC_BASE + data, DDR_BASE,
                   4, DMA_END);
    qtest_writel(qts, DMA_MODE, 4);
    qtest_writel(qts, DMA_TASK, descriptor);
    qtest_writel(qts, DMA_ENABLE, 1);
    qtest_clock_step(qts, 2000);
    g_assert_cmpuint(qtest_readl(qts, DMA_LEFT), ==, 4);

    qtest_writel(qts, CODEC_BASE + enable, 1 << 3);
    qtest_writel(qts, CODEC_BASE + fifo, stereo ? 3 : 1);
    qtest_writel(qts, CODEC_BASE + control,
                 (1 << enable_bit) | (stereo ? 1 << 15 : 0));
    qtest_writel(qts, CODEC_BASE + 0x60, 1);
    qtest_clock_step(qts, 10000000);
    qtest_clock_step(qts, 2000);
    g_assert_cmphex(qtest_readl(qts, DMA_INT_STATUS), ==, 7);
    g_assert_cmphex(qtest_readl(qts, DDR_BASE), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, CODEC_BASE + count), ==, 2);

    qtest_writel(qts, CODEC_BASE + 0x60, 4);
    g_assert_cmpuint(qtest_readl(qts, CODEC_BASE + count), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CODEC_BASE + status), ==, reset_status);
    qtest_quit(qts);
}

static void test_codec_dmic_capture(void)
{
    test_codec_capture_path(false, false);
}

static void test_codec_dmic_stereo_capture(void)
{
    test_codec_capture_path(false, true);
}

static void test_codec_adc_capture(void)
{
    test_codec_capture_path(true, false);
}

static void test_codec_wav_path(bool stereo)
{
    g_autofree char *filename = NULL;
    g_autofree char *option = NULL;
    g_autofree char *quoted = NULL;
    g_autofree char *wav = NULL;
    gsize size;
    QTestState *qts;
    int fd = g_file_open_tmp("d213-audio-XXXXXX", &filename, NULL);

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    option = g_strdup_printf("wav,id=codec-test,path=%s,out.channels=2,"
                             "out.frequency=48000", filename);
    quoted = qtest_quote_arg(option);
    qts = qtest_initf("-M artinchip-d21x-d213ecv-demo -audiodev %s "
                     "-global artinchip-codec.audiodev=codec-test", quoted);
    qtest_writel(qts, CMU_CODEC, 0x3100);
    qtest_writel(qts, CODEC_BASE + 0x24, 0x30);
    qtest_writel(qts, CODEC_BASE + 0x34, stereo ? 3 : 1);
    qtest_writel(qts, CODEC_BASE + 0x60, 2);
    for (unsigned index = 0; index < 64; index++) {
        if (stereo) {
            qtest_writel(qts, CODEC_BASE + 0x48, 0xe0004000);
        } else {
            qtest_writew(qts, CODEC_BASE + 0x48, 0x4000);
        }
    }
    qtest_clock_step(qts, 30000000);
    g_assert_cmpuint(qtest_readl(qts, CODEC_BASE + 0x4c), ==, 64);
    qtest_qmp_assert_success(qts, "{'execute':'quit'}");
    qtest_wait_qemu(qts);
    qtest_quit(qts);

    g_assert_true(g_file_get_contents(filename, &wav, &size, NULL));
    g_assert_cmpint(g_unlink(filename), ==, 0);
    g_assert_cmpuint(size, ==, 44 + 64 * 4);
    g_assert_cmpmem(wav, 4, "RIFF", 4);
    g_assert_cmpuint(ldl_le_p(wav + 4), ==, size - 8);
    g_assert_cmpmem(wav + 36, 4, "data", 4);
    g_assert_cmpuint(ldl_le_p(wav + 40), ==, size - 44);
    g_assert_cmpint(abs(lduw_le_p(wav + 44) - 0x4000), <=, 1);
    g_assert_cmpint(abs(lduw_le_p(wav + 46) - (stereo ? 0xe000 : 0x4000)),
                    <=, 1);
}

static void test_codec_wav(void)
{
    test_codec_wav_path(false);
}

static void test_codec_stereo_wav(void)
{
    test_codec_wav_path(true);
}

static void assert_display_pixels(QTestState *qts, const uint8_t *rgb,
                                  size_t len)
{
#ifdef CONFIG_PIXMAN
    const char header[] = "P6\n2 1\n255\n";
    g_autofree char *filename = NULL;
    g_autofree char *image = NULL;
    size_t size;
    int fd = g_file_open_tmp("d213-display-XXXXXX", &filename, NULL);

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    qtest_qmp_assert_success(qts, "{'execute':'screendump',"
                            "'arguments': {'filename': %s}}", filename);
    g_assert_true(g_file_get_contents(filename, &image, &size, NULL));
    g_assert_cmpint(g_unlink(filename), ==, 0);
    g_assert_cmpuint(size, >=, sizeof(header) - 1 + len);
    g_assert_cmpmem(image, sizeof(header) - 1, header, sizeof(header) - 1);
    g_assert_cmpmem(image + sizeof(header) - 1, len, rgb, len);
#endif
}

static void assert_display_color(QTestState *qts, const uint8_t *rgb)
{
    assert_display_pixels(qts, rgb, 3);
}

static void test_graphics(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");
    uint32_t size = (2 << 16) | 2;
    uint32_t dest = DDR_BASE + 0x1000;

    qtest_writel(qts, CMU_GE, 0x3100);
    qtest_writel(qts, PLIC_BASE + GE_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE + (GE_IRQ / 32) * 4,
                1u << (GE_IRQ % 32));
    qtest_writel(qts, GE_BASE, 3);
    qtest_writel(qts, GE_BASE + 0x010, 5);
    qtest_writel(qts, GE_BASE + 0x01c, 0xffff0000);
    qtest_writel(qts, GE_BASE + 0x100, 14 << 8);
    qtest_writel(qts, GE_BASE + 0x104, size);
    qtest_writel(qts, GE_BASE + 0x108, 8);
    qtest_writel(qts, GE_BASE + 0x110, dest);
    qtest_writel(qts, GE_BASE + 0x008, 5);
    g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 0x20);
    g_assert_cmphex(qtest_readl(qts, dest), ==, 0);
    qtest_writel(qts, CMU_GE, 0x3000);
    qtest_clock_step(qts, 100000);
    g_assert_cmphex(qtest_readl(qts, dest), ==, 0);
    qtest_writel(qts, CMU_GE, 0x3100);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, dest), ==, 0xf800f800);
    g_assert_cmphex(qtest_readl(qts, dest + 4), ==, 0);
    g_assert_cmphex(qtest_readl(qts, dest + 8), ==, 0xf800f800);
    g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, GE_IRQ);
    qtest_writel(qts, GE_BASE + 0x004, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, GE_IRQ);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);

    qtest_writel(qts, DDR_BASE, 0x07e0f800);
    qtest_writel(qts, DDR_BASE + 4, 0xffff001f);
    qtest_writel(qts, GE_BASE + 0x010, (14 << 8) | 0x11);
    qtest_writel(qts, GE_BASE + 0x014, size);
    qtest_writel(qts, GE_BASE + 0x018, 4);
    qtest_writel(qts, GE_BASE + 0x020, DDR_BASE);
    qtest_writel(qts, GE_BASE + 0x100, 4 << 8);
    qtest_writel(qts, GE_BASE + 0x008, 5);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, dest), ==, 0xff0000ff);
    g_assert_cmphex(qtest_readl(qts, dest + 4), ==, 0xffff0000);
    g_assert_cmphex(qtest_readl(qts, dest + 8), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, dest + 12), ==, 0xff00ff00);
    qtest_writel(qts, GE_BASE + 0x004, 1);

    qtest_writel(qts, dest, 0xff0000ff);
    qtest_writel(qts, dest + 4, 0x12345678);
    qtest_writel(qts, GE_BASE + 0x010, (128u << 24) | (2 << 22) | 5);
    qtest_writel(qts, GE_BASE + 0x01c, 0x80ff0000);
    qtest_writel(qts, GE_BASE + 0x050, 1);
    qtest_writel(qts, GE_BASE + 0x054, 0x00010001);
    qtest_writel(qts, GE_BASE + 0x058, 8);
    qtest_writel(qts, GE_BASE + 0x060, dest);
    qtest_writel(qts, GE_BASE + 0x090, (2 << 11) | (3 << 8) | 1);
    qtest_writel(qts, GE_BASE + 0x104, 0x00010001);
    qtest_writel(qts, GE_BASE + 0x008, 5);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 1);
    g_assert_cmphex(qtest_readl(qts, dest), ==, 0xff4000bf);
    g_assert_cmphex(qtest_readl(qts, dest + 4), ==, 0x12345678);
    qtest_writel(qts, GE_BASE + 0x004, 1);

    qtest_writel(qts, GE_BASE + 0x060, CMU_GE);
    qtest_writel(qts, GE_BASE + 0x008, 5);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 2);
    g_assert_cmphex(qtest_readl(qts, dest), ==, 0xff4000bf);
    qtest_writel(qts, GE_BASE + 0x004, 2);

    qtest_writel(qts, GE_BASE + 0x110, CMU_GE);
    qtest_writel(qts, GE_BASE + 0x008, 5);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 2);
    g_assert_cmphex(qtest_readl(qts, CMU_GE), ==, 0x3100);
    qtest_writel(qts, CMU_GE, 0);
    qtest_writel(qts, CMU_GE, 0x3100);
    g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 0);
    qtest_quit(qts);
}

static QTestState *ge_setup_irq(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo -bios none");

    qtest_writel(qts, CMU_GE, 0x3100);
    qtest_writel(qts, PLIC_BASE + GE_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE + 4, BIT(GE_IRQ % 32));
    qtest_writel(qts, GE_BASE, 3);
    return qts;
}

static void ge_run_irq(QTestState *qts, unsigned status)
{
    qtest_writel(qts, GE_BASE + 8, 5);
    g_assert_cmphex(qtest_readl(qts, GE_BASE + 4), ==, 0x20);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, GE_BASE + 4), ==, status);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, GE_IRQ);
    qtest_writel(qts, GE_BASE + 4, status);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, GE_IRQ);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);
}

static void test_graphics_copy_rotate(void)
{
    static const uint8_t expected[][6] = {
        { 1, 2, 3, 4, 5, 6 }, /* copy */
        { 4, 1, 5, 2, 6, 3 }, /* 90 degrees clockwise */
        { 6, 5, 4, 3, 2, 1 }, /* 180 */
        { 3, 6, 2, 5, 1, 4 }, /* 270 */
    };
    QTestState *qts = ge_setup_irq();
    const uint32_t dest = DDR_BASE + 0x1000;

    /* Distinct pitches and a non-square source expose swapped dimensions. */
    for (unsigned i = 0; i < 6; i++) {
        qtest_writel(qts, DDR_BASE + i / 3 * 16 + i % 3 * 4, 0xff000001 + i);
    }
    qtest_writel(qts, GE_BASE + 0x014, (2 << 16) | 3);
    qtest_writel(qts, GE_BASE + 0x018, 16);
    qtest_writel(qts, GE_BASE + 0x020, DDR_BASE);
    qtest_writel(qts, GE_BASE + 0x108, 24);
    qtest_writel(qts, GE_BASE + 0x110, dest);
    for (unsigned rot = 0; rot < ARRAY_SIZE(expected); rot++) {
        unsigned width = rot & 1 ? 2 : 3;
        unsigned height = rot & 1 ? 3 : 2;

        qtest_memset(qts, dest, 0xa5, 72);
        qtest_writel(qts, GE_BASE + 0x010, (rot << 4) | 1);
        qtest_writel(qts, GE_BASE + 0x104, (height << 16) | width);
        ge_run_irq(qts, 1);
        for (unsigned i = 0; i < 18; i++) {
            unsigned x = i % 6, y = i / 6;
            uint32_t pixel = 0xa5a5a5a5;

            if (x < width && y < height) {
                pixel = 0xff000000 | expected[rot][y * width + x];
            }
            g_assert_cmphex(qtest_readl(qts, dest + i * 4), ==, pixel);
        }
    }
    qtest_quit(qts);
}

static void test_graphics_scale_blend(void)
{
    QTestState *qts = ge_setup_irq();
    const uint32_t background = DDR_BASE + 0x1000;
    const uint32_t dest = DDR_BASE + 0x2000;
    const uint32_t size = (1 << 16) | 3;
    const uint32_t expected[] = { 0xff0000ff, 0xff80007f, 0xffff0000 };

    /* Cancel an in-flight fill. Neither DMA nor its IRQ may survive. */
    qtest_writel(qts, GE_BASE + 0x010, 5);
    qtest_writel(qts, GE_BASE + 0x01c, 0xff0000ff);
    qtest_writel(qts, GE_BASE + 0x104, size);
    qtest_writel(qts, GE_BASE + 0x108, 16);
    qtest_writel(qts, GE_BASE + 0x110, background);
    qtest_writel(qts, GE_BASE + 8, 5);
    qtest_writel(qts, GE_BASE + 8, 4);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, GE_BASE + 4), ==, 0);
    g_assert_cmphex(qtest_readl(qts, background), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);
    ge_run_irq(qts, 1);

    /* Sample alternate red pixels over the filled blue background. */
    qtest_writel(qts, DDR_BASE, 0x00ff0000);
    qtest_writel(qts, DDR_BASE + 8, 0x80ff0000);
    qtest_writel(qts, DDR_BASE + 16, 0xffff0000);
    qtest_writel(qts, GE_BASE + 0x010, 1);
    qtest_writel(qts, GE_BASE + 0x014, (1 << 16) | 6);
    qtest_writel(qts, GE_BASE + 0x018, 24);
    qtest_writel(qts, GE_BASE + 0x020, DDR_BASE);
    qtest_writel(qts, GE_BASE + 0x050, 1);
    qtest_writel(qts, GE_BASE + 0x054, size);
    qtest_writel(qts, GE_BASE + 0x058, 16);
    qtest_writel(qts, GE_BASE + 0x060, background);
    qtest_writel(qts, GE_BASE + 0x090, BIT(15) | (2 << 11) | (3 << 8) | 1);
    qtest_writel(qts, GE_BASE + 0x110, dest);
    qtest_writel(qts, GE_BASE + 0x200, 1);
    qtest_writel(qts, GE_BASE + 0x210, (1 << 16) | 6);
    qtest_writel(qts, GE_BASE + 0x214, size);
    qtest_writel(qts, GE_BASE + 0x21c, 0x20000);
    qtest_writel(qts, GE_BASE + 0x224, 0x10000);

    /* Reject a short pitch before the first write, then retry the job. */
    qtest_memset(qts, dest, 0xa5, 16);
    qtest_writel(qts, GE_BASE + 0x108, 8);
    ge_run_irq(qts, 2);
    for (unsigned i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readl(qts, dest + i * 4), ==, 0xa5a5a5a5);
    }
    qtest_writel(qts, GE_BASE + 0x108, 16);
    ge_run_irq(qts, 1);
    for (unsigned i = 0; i < ARRAY_SIZE(expected); i++) {
        g_assert_cmphex(qtest_readl(qts, dest + i * 4), ==, expected[i]);
        g_assert_cmphex(qtest_readl(qts, background + i * 4), ==, 0xff0000ff);
    }
    g_assert_cmphex(qtest_readl(qts, dest + 12), ==, 0xa5a5a5a5);
    qtest_quit(qts);
}

static void test_graphics_color_key(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
                                "-bios none -nic none");
    uint32_t background = DDR_BASE + 0x1000;
    uint32_t output = DDR_BASE + 0x2000;
    uint32_t size = (1 << 16) | 2;

    qtest_writel(qts, CMU_GE, 0x3100);
    qtest_writel(qts, DDR_BASE, 0x8000ff00);
    qtest_writel(qts, DDR_BASE + 4, 0x80ff0000);
    qtest_writel(qts, background, 0xff0000ff);
    qtest_writel(qts, background + 4, 0xff0000ff);
    qtest_writel(qts, output + 8, 0x12345678);
    qtest_writel(qts, GE_BASE + 0x010, 1);
    qtest_writel(qts, GE_BASE + 0x014, size);
    qtest_writel(qts, GE_BASE + 0x018, 8);
    qtest_writel(qts, GE_BASE + 0x020, DDR_BASE);
    qtest_writel(qts, GE_BASE + 0x050, 1);
    qtest_writel(qts, GE_BASE + 0x054, size);
    qtest_writel(qts, GE_BASE + 0x058, 8);
    qtest_writel(qts, GE_BASE + 0x060, background);
    qtest_writel(qts, GE_BASE + 0x094, 0xaa00ff00);
    qtest_writel(qts, GE_BASE + 0x104, size);
    qtest_writel(qts, GE_BASE + 0x108, 12);
    qtest_writel(qts, GE_BASE + 0x110, output);

    for (unsigned blend = 0; blend < 2; blend++) {
        uint32_t red = blend ? 0xbf80007f : 0x80ff0000;

        qtest_writel(qts, GE_BASE + 0x090, (2 << 11) | (3 << 8) | 2 | blend);
        qtest_writel(qts, GE_BASE + 0x008, 5);
        qtest_clock_step(qts, 10000);
        g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 1);
        g_assert_cmphex(qtest_readl(qts, output), ==, 0xff0000ff);
        g_assert_cmphex(qtest_readl(qts, output + 4), ==, red);
        g_assert_cmphex(qtest_readl(qts, output + 8), ==, 0x12345678);
        qtest_writel(qts, GE_BASE + 0x004, 1);
    }
    qtest_quit(qts);
}

static void test_graphics_gradient(void)
{
    static const uint32_t colors[] = { 0x80203040, 0xd008303e, 0xff00313d };
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
                                "-bios none -nic none");
    uint32_t size = (3 << 16) | 3;

    qtest_writel(qts, CMU_GE, 0x3100);
    qtest_writel(qts, GE_BASE + 0x014, size);
    qtest_writel(qts, GE_BASE + 0x01c, colors[0]);
    qtest_writel(qts, GE_BASE + 0x030, 0x0508000);
    qtest_writel(qts, GE_BASE + 0x034, 0x1e80000);
    qtest_writel(qts, GE_BASE + 0x038, 0x0008000);
    qtest_writel(qts, GE_BASE + 0x03c, 0x1fe8000);
    qtest_writel(qts, GE_BASE + 0x104, size);
    qtest_writel(qts, GE_BASE + 0x108, 16);
    qtest_writel(qts, GE_BASE + 0x110, DDR_BASE);

    for (unsigned row = 0; row < 3; row++) {
        qtest_writel(qts, DDR_BASE + row * 16 + 12, 0x12345678);
    }
    for (unsigned direction = 0; direction < 2; direction++) {
        qtest_writel(qts, GE_BASE + 0x010, (direction + 2) * 4 + 1);
        qtest_writel(qts, GE_BASE + 0x008, 5);
        qtest_clock_step(qts, 10000);
        g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 1);
        for (unsigned row = 0; row < 3; row++) {
            uint32_t address = DDR_BASE + row * 16;

            for (unsigned col = 0; col < 3; col++) {
                g_assert_cmphex(qtest_readl(qts, address + col * 4), ==,
                                colors[direction ? row : col]);
            }
            g_assert_cmphex(qtest_readl(qts, address + 12), ==, 0x12345678);
        }
        qtest_writel(qts, GE_BASE + 0x004, 1);
    }
    qtest_quit(qts);
}

static void test_graphics_scaler(void)
{
    static const unsigned source_x[] = { 1, 2, 2, 3 };
    static const unsigned source_y[] = { 3, 3, 3, 2, 1 };
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
                                "-bios none -nic none");
    uint32_t output = DDR_BASE + 0x1000;

    qtest_writel(qts, CMU_GE, 0x3100);
    for (unsigned pixel = 0; pixel < 16; pixel++) {
        qtest_writel(qts, DDR_BASE + pixel * 4, 0xff000000 | pixel);
    }
    qtest_writel(qts, GE_BASE + 0x010, 0x11);
    qtest_writel(qts, GE_BASE + 0x014, (4 << 16) | 4);
    qtest_writel(qts, GE_BASE + 0x018, 16);
    qtest_writel(qts, GE_BASE + 0x020, DDR_BASE);
    qtest_writel(qts, GE_BASE + 0x104, (4 << 16) | 5);
    qtest_writel(qts, GE_BASE + 0x108, 24);
    qtest_writel(qts, GE_BASE + 0x110, output);
    qtest_writel(qts, GE_BASE + 0x200, 1);
    qtest_writel(qts, GE_BASE + 0x210, (4 << 16) | 4);
    qtest_writel(qts, GE_BASE + 0x214, (5 << 16) | 4);
    qtest_writel(qts, GE_BASE + 0x218, 0x18000);
    qtest_writel(qts, GE_BASE + 0x21c, 0x08000);
    qtest_writel(qts, GE_BASE + 0x220, 0x10000);
    qtest_writel(qts, GE_BASE + 0x224, 0x10000);
    qtest_writel(qts, GE_BASE + 0x008, 5);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 1);
    for (unsigned row = 0; row < ARRAY_SIZE(source_x); row++) {
        for (unsigned col = 0; col < ARRAY_SIZE(source_y); col++) {
            uint32_t pixel = 0xff000000 | (source_y[col] * 4 + source_x[row]);

            g_assert_cmphex(qtest_readl(qts, output + row * 24 + col * 4),
                            ==, pixel);
        }
    }

    qtest_writel(qts, GE_BASE + 0x004, 1);
    qtest_writel(qts, GE_BASE + 0x214, (4 << 16) | 5);
    qtest_writel(qts, GE_BASE + 0x008, 5);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 2);
    qtest_quit(qts);
}

static void test_graphics_rot1(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo -bios none");
    uint32_t dest = DDR_BASE + 0x1000;
    static const uint32_t expected[16] = {
        0xdeadbeef, 0xdeadbeef, 0xdeadbeef, 0xdeadbeef,
        0xdeadbeef, 0xff00ff00, 0xffffffff, 0xdeadbeef,
        0xdeadbeef, 0xffff0000, 0xff0000ff, 0xdeadbeef,
        0xdeadbeef, 0xdeadbeef, 0xdeadbeef, 0xdeadbeef,
    };

    for (unsigned index = 0; index < ARRAY_SIZE(expected); index++) {
        qtest_writel(qts, dest + index * 4, 0xdeadbeef);
    }
    qtest_writel(qts, DDR_BASE, 0xffff0000);
    qtest_writel(qts, DDR_BASE + 4, 0xff00ff00);
    qtest_writel(qts, DDR_BASE + 8, 0xff0000ff);
    qtest_writel(qts, DDR_BASE + 12, 0xffffffff);
    qtest_writel(qts, CMU_GE, 0x3100);
    qtest_writel(qts, GE_BASE + 0x010, BIT(16) | 1);
    qtest_writel(qts, GE_BASE + 0x014, 0x00020002);
    qtest_writel(qts, GE_BASE + 0x018, 8);
    qtest_writel(qts, GE_BASE + 0x020, DDR_BASE);
    qtest_writel(qts, GE_BASE + 0x074, 0x3000);
    qtest_writel(qts, GE_BASE + 0x078, 0x00020001);
    qtest_writel(qts, GE_BASE + 0x104, 0x00040004);
    qtest_writel(qts, GE_BASE + 0x108, 16);
    qtest_writel(qts, GE_BASE + 0x110, dest);
    qtest_writel(qts, GE_BASE + 0x008, 5);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 1);
    for (unsigned index = 0; index < ARRAY_SIZE(expected); index++) {
        g_assert_cmphex(qtest_readl(qts, dest + index * 4), ==,
                        expected[index]);
    }
    qtest_quit(qts);
}

static void test_graphics_yuv_scaler(void)
{
    static const unsigned luma_x[] = { 0, 0, 1, 1 };
    static const unsigned luma_y[] = { 1, 2, 3, 3, 3 };
    static const unsigned chroma_x[] = { 0, 1, 1, 1 };
    static const unsigned chroma_y[] = { 0, 0, 1, 1, 1 };
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
                                "-bios none -nic none");
    uint32_t chroma = DDR_BASE + 0x100;
    uint32_t dest = DDR_BASE + 0x1000;

    qtest_writel(qts, CMU_GE, 0x3100);
    for (unsigned index = 0; index < 16; index++) {
        qtest_writeb(qts, DDR_BASE + index, 0x10 + index);
    }
    qtest_writel(qts, chroma, 0x61516050);
    qtest_writel(qts, chroma + 8, 0x63536252);
    for (unsigned row = 0; row < 4; row++) {
        qtest_writel(qts, dest + row * 24 + 20, 0x12345678);
    }

    qtest_writel(qts, GE_BASE + 0x010, (0x21 << 8) | 0x13);
    qtest_writel(qts, GE_BASE + 0x014, 0x00040004);
    qtest_writel(qts, GE_BASE + 0x018, 0x00080004);
    qtest_writel(qts, GE_BASE + 0x020, DDR_BASE);
    qtest_writel(qts, GE_BASE + 0x024, chroma);
    qtest_writel(qts, GE_BASE + 0x140, 1024);
    qtest_writel(qts, GE_BASE + 0x154, 1024);
    qtest_writel(qts, GE_BASE + 0x168, 1024);
    qtest_writel(qts, GE_BASE + 0x100, 4 << 8);
    qtest_writel(qts, GE_BASE + 0x104, 0x00040005);
    qtest_writel(qts, GE_BASE + 0x108, 24);
    qtest_writel(qts, GE_BASE + 0x110, dest);
    qtest_writel(qts, GE_BASE + 0x200, 1);
    qtest_writel(qts, GE_BASE + 0x210, 0x00040004);
    qtest_writel(qts, GE_BASE + 0x214, 0x00050004);
    qtest_writel(qts, GE_BASE + 0x21c, 0x08000);
    qtest_writel(qts, GE_BASE + 0x220, 0x10000);
    qtest_writel(qts, GE_BASE + 0x224, 0x10000);
    qtest_writel(qts, GE_BASE + 0x230, 0x00020002);
    qtest_writel(qts, GE_BASE + 0x234, 0x00050004);
    qtest_writel(qts, GE_BASE + 0x238, 0x08000);
    qtest_writel(qts, GE_BASE + 0x23c, 0x08000);
    qtest_writel(qts, GE_BASE + 0x244, 0x08000);
    qtest_writel(qts, GE_BASE + 0x008, 5);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 1);
    for (unsigned row = 0; row < ARRAY_SIZE(luma_x); row++) {
        for (unsigned col = 0; col < ARRAY_SIZE(luma_y); col++) {
            unsigned source_row = ARRAY_SIZE(luma_y) - 1 - col;
            unsigned y = 0x10 + 4 * luma_y[source_row] + luma_x[row];
            unsigned uv = 2 * chroma_y[source_row] + chroma_x[row];
            uint32_t pixel = 0xff000000 | y << 16 |
                             (0x50 + uv) << 8 | (0x60 + uv);

            g_assert_cmphex(qtest_readl(qts, dest + row * 24 + col * 4),
                            ==, pixel);
        }
        g_assert_cmphex(qtest_readl(qts, dest + row * 24 + 20), ==, 0x12345678);
    }

    qtest_writel(qts, GE_BASE + 0x004, 1);
    qtest_writel(qts, GE_BASE + 0x230, 0x00020003);
    qtest_writel(qts, GE_BASE + 0x008, 5);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 2);
    g_assert_cmphex(qtest_readl(qts, dest), ==, 0xff1c5262);
    qtest_quit(qts);
}

static void test_graphics_nv12(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");
    uint32_t size = (2 << 16) | 2;
    uint32_t chroma = DDR_BASE + 0x100;
    uint32_t dest = DDR_BASE + 0x1000;

    qtest_writel(qts, CMU_GE, 0x3100);
    qtest_writel(qts, DDR_BASE, 0xffff2010);
    qtest_writel(qts, DDR_BASE + 4, 0xffff4030);
    qtest_writel(qts, chroma, 0xffff6050);
    qtest_writel(qts, dest + 8, 0x12345678);
    qtest_writel(qts, GE_BASE + 0x010, (0x21 << 8) | 3);
    qtest_writel(qts, GE_BASE + 0x014, size);
    qtest_writel(qts, GE_BASE + 0x018, (4 << 16) | 4);
    qtest_writel(qts, GE_BASE + 0x020, DDR_BASE);
    qtest_writel(qts, GE_BASE + 0x024, chroma);
    qtest_writel(qts, GE_BASE + 0x140, 1024);
    qtest_writel(qts, GE_BASE + 0x154, 1024);
    qtest_writel(qts, GE_BASE + 0x168, 1024);
    qtest_writel(qts, GE_BASE + 0x100, 4 << 8);
    qtest_writel(qts, GE_BASE + 0x104, size);
    qtest_writel(qts, GE_BASE + 0x108, 12);
    qtest_writel(qts, GE_BASE + 0x110, dest);
    qtest_writel(qts, GE_BASE + 0x008, 5);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 1);
    g_assert_cmphex(qtest_readl(qts, dest), ==, 0xff105060);
    g_assert_cmphex(qtest_readl(qts, dest + 4), ==, 0xff205060);
    g_assert_cmphex(qtest_readl(qts, dest + 8), ==, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, dest + 12), ==, 0xff305060);
    g_assert_cmphex(qtest_readl(qts, dest + 16), ==, 0xff405060);
    qtest_writel(qts, GE_BASE + 0x004, 1);

    qtest_writel(qts, GE_BASE + 0x024, CMU_GE);
    qtest_writel(qts, GE_BASE + 0x008, 5);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 2);
    g_assert_cmphex(qtest_readl(qts, dest), ==, 0xff105060);
    qtest_quit(qts);
}

static void test_graphics_rgb16(void)
{
    static const struct {
        unsigned format;
        uint16_t packed;
        uint32_t expanded;
    } formats[] = {
        { 10, 0xb326, 0xff63ce31 }, { 11, 0x9b2c, 0xff63ce31 },
        { 12, 0x664d, 0xff63ce31 }, { 13, 0x3659, 0xff63ce31 },
        { 16, 0x96c3, 0x9966cc33 }, { 17, 0x93c6, 0x9966cc33 },
        { 18, 0x6c39, 0x9966cc33 }, { 19, 0x3c69, 0x9966cc33 },
    };
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
                                "-bios none -nic none");
    uint32_t dest = DDR_BASE + 0x1000;

    qtest_writel(qts, CMU_GE, 0x3100);
    qtest_writel(qts, GE_BASE + 0x014, 0x00010001);
    qtest_writel(qts, GE_BASE + 0x104, 0x00010001);
    qtest_writel(qts, GE_BASE + 0x110, dest);
    for (unsigned index = 0; index < ARRAY_SIZE(formats); index++) {
        unsigned format = formats[index].format;

        qtest_writel(qts, GE_BASE + 0x010, 5);
        qtest_writel(qts, GE_BASE + 0x01c, 0x9966cc33);
        qtest_writel(qts, GE_BASE + 0x100, format << 8);
        qtest_writel(qts, GE_BASE + 0x108, 2);
        qtest_writel(qts, GE_BASE + 0x008, 5);
        qtest_clock_step(qts, 10000);
        g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 1);
        g_assert_cmphex(qtest_readw(qts, dest), ==, formats[index].packed);
        qtest_writel(qts, GE_BASE + 0x004, 1);

        qtest_writew(qts, DDR_BASE, formats[index].packed);
        qtest_writel(qts, GE_BASE + 0x010, (format << 8) | 1);
        qtest_writel(qts, GE_BASE + 0x018, 2);
        qtest_writel(qts, GE_BASE + 0x020, DDR_BASE);
        qtest_writel(qts, GE_BASE + 0x100, 0);
        qtest_writel(qts, GE_BASE + 0x108, 4);
        qtest_writel(qts, GE_BASE + 0x008, 5);
        qtest_clock_step(qts, 10000);
        g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 1);
        g_assert_cmphex(qtest_readl(qts, dest), ==, formats[index].expanded);
        qtest_writel(qts, GE_BASE + 0x004, 1);
    }
    qtest_quit(qts);
}

static void test_graphics_packed_yuv(void)
{
    static const uint32_t packed[][2] = {
        { 0x60205010, 0x62405230 },
        { 0x50206010, 0x52406230 },
        { 0x20601050, 0x40623052 },
        { 0x20501060, 0x40523062 },
    };
    static const uint32_t expected[] = {
        0xff105060, 0xff205060, 0xff305262, 0xff405262,
    };
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
                                "-bios none -nic none");
    uint32_t dest = DDR_BASE + 0x1000;

    qtest_writel(qts, CMU_GE, 0x3100);
    qtest_writel(qts, GE_BASE + 0x014, 0x00010004);
    qtest_writel(qts, GE_BASE + 0x018, 8);
    qtest_writel(qts, GE_BASE + 0x020, DDR_BASE);
    qtest_writel(qts, GE_BASE + 0x140, 1024);
    qtest_writel(qts, GE_BASE + 0x154, 1024);
    qtest_writel(qts, GE_BASE + 0x168, 1024);
    qtest_writel(qts, GE_BASE + 0x100, 4 << 8);
    qtest_writel(qts, GE_BASE + 0x104, 0x00010004);
    qtest_writel(qts, GE_BASE + 0x108, 16);
    qtest_writel(qts, GE_BASE + 0x110, dest);

    for (unsigned format = 0; format < ARRAY_SIZE(packed); format++) {
        qtest_memset(qts, dest, 0, sizeof(expected));
        qtest_writel(qts, DDR_BASE, packed[format][0]);
        qtest_writel(qts, DDR_BASE + 4, packed[format][1]);
        qtest_writel(qts, GE_BASE + 0x010, ((0x26 + format) << 8) | 3);
        qtest_writel(qts, GE_BASE + 0x008, 5);
        qtest_clock_step(qts, 10000);
        g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 1);
        for (unsigned col = 0; col < ARRAY_SIZE(expected); col++) {
            g_assert_cmphex(qtest_readl(qts, dest + col * 4),
                            ==, expected[col]);
        }
        qtest_writel(qts, GE_BASE + 0x004, 1);
    }
    qtest_quit(qts);
}

static void test_graphics_rgb565_dither(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
                                "-bios none -nic none");
    uint32_t dest = DDR_BASE + 0x1000;

    qtest_writel(qts, CMU_GE, 0x3100);
    qtest_writel(qts, DDR_BASE, 0xff040204);
    qtest_writel(qts, DDR_BASE + 4, 0xff040204);
    qtest_writel(qts, GE_BASE + 0x010, 1);
    qtest_writel(qts, GE_BASE + 0x014, 0x00010002);
    qtest_writel(qts, GE_BASE + 0x018, 8);
    qtest_writel(qts, GE_BASE + 0x020, DDR_BASE);
    qtest_writel(qts, GE_BASE + 0x100, (14 << 8) | BIT(4));
    qtest_writel(qts, GE_BASE + 0x104, 0x00010002);
    qtest_writel(qts, GE_BASE + 0x108, 4);
    qtest_writel(qts, GE_BASE + 0x110, dest);
    qtest_writel(qts, GE_BASE + 0x008, 5);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 1);
    g_assert_cmphex(qtest_readl(qts, dest), ==, 0x08210000);
    qtest_quit(qts);
}

static void test_graphics_queue(void)
{
    static const uint32_t commands[] = {
        (0x010 << 16) | (4 << 2), 5, 0, 0, 0xff13579b, 0,
        (0x100 << 16) | (5 << 2), 4 << 8, 0x00010001, 4, 0, DDR_BASE,
        (0x090 << 16) | (2 << 2) | 1, 0, 0, 0,
        (0x01c << 16) | (1 << 2), 0xff2468ac,
        (0x110 << 16) | (1 << 2) | 1, DDR_BASE + 4,
    };
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");
    uint32_t ring = DDR_BASE + 0x1000;
    unsigned capacity = 128;
    unsigned start = capacity - 8;

    qtest_writel(qts, CMU_GE, 0x3100);
    qtest_writel(qts, PLIC_BASE + GE_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE + (GE_IRQ / 32) * 4,
                  1u << (GE_IRQ % 32));
    qtest_writel(qts, GE_BASE, 3);
    for (unsigned index = 0; index < ARRAY_SIZE(commands); index++) {
        qtest_writel(qts, ring + (start + 4 * index) % capacity,
                      commands[index]);
    }
    qtest_writel(qts, GE_BASE + 0x130, ring);
    qtest_writel(qts, GE_BASE + 0x134, ring + capacity - 1);
    qtest_writel(qts, GE_BASE + 0x138, start);
    qtest_writel(qts, GE_BASE + 0x13c, sizeof(commands));
    qtest_writel(qts, GE_BASE + 0x008, 7);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 0x20);
    g_assert_cmphex(qtest_readl(qts, DDR_BASE), ==, 0xff13579b);
    g_assert_cmphex(qtest_readl(qts, DDR_BASE + 4), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 1);
    g_assert_cmphex(qtest_readl(qts, DDR_BASE + 4), ==, 0xff2468ac);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, GE_IRQ);
    qtest_writel(qts, GE_BASE + 0x004, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, GE_IRQ);

    qtest_writel(qts, GE_BASE + 0x13c, 8);
    qtest_writel(qts, GE_BASE + 0x008, 7);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 2);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, GE_IRQ);
    qtest_writel(qts, GE_BASE + 0x004, 2);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, GE_IRQ);

    qtest_writel(qts, ring + start, (0x130 << 16) | (1 << 2) | 1);
    qtest_writel(qts, ring + start + 4, CMU_GE);
    qtest_writel(qts, GE_BASE + 0x008, 7);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 2);
    g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x130), ==, ring);
    qtest_quit(qts);
}

static void test_display(void)
{
    static const uint8_t red[] = { 255, 0, 0 };
    static const uint8_t green[] = { 0, 255, 0 };
    static const uint8_t black[] = { 0, 0, 0 };
    static const uint8_t half_red[] = { 136, 0, 0 };
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");
    uint32_t size = (1 << 16) | 2;

    qtest_writel(qts, DE_BASE + 0x008, 1);
    g_assert_cmphex(qtest_readl(qts, DE_BASE + 0x008), ==, 0);
    qtest_writel(qts, CMU_DE, 0x3100);
    qtest_writel(qts, CMU_LVDS, 0x3100);
    qtest_writel(qts, LVDS_BASE, 1);
    qtest_writel(qts, DDR_BASE, 0xf800f800);
    qtest_writel(qts, DDR_BASE + 4, 0x07e007e0);
    qtest_writel(qts, DE_BASE + 0x0a0, (14 << 8) | 1);
    qtest_writel(qts, DE_BASE + 0x0a4, size);
    qtest_writel(qts, DE_BASE + 0x0b0, 1);
    qtest_writel(qts, DE_BASE + 0x0c0, size);
    qtest_writel(qts, DE_BASE + 0x0c8, 4);
    qtest_writel(qts, DE_BASE + 0x0cc, DDR_BASE);
    qtest_writel(qts, DE_BASE + 0x104, size);
    qtest_writel(qts, DE_BASE + 0x008, 1);
    qtest_writel(qts, DE_BASE + 0x1e0, size);
    qtest_writel(qts, DE_BASE + 0x170, 1 << 16);
    g_assert_cmphex(qtest_readl(qts, DE_BASE + 0x104), ==, size);
    qtest_writel(qts, DE_BASE + 0x1d4, 5);
    qtest_writel(qts, PLIC_BASE + DE_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE + (DE_IRQ / 32) * 4,
                1u << (DE_IRQ % 32));
    qtest_writel(qts, DE_BASE + 0x1d0, 1);

    qtest_clock_step(qts, 999999);
    g_assert_cmphex(qtest_readl(qts, DE_BASE + 0x1d8), ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(qtest_readl(qts, DE_BASE + 0x1d8), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, DE_IRQ);
    qtest_writel(qts, DE_BASE + 0x1d8, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, DE_IRQ);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);
    assert_display_color(qts, red);

    qtest_writel(qts, DE_BASE + 0x008, 0);
    qtest_writel(qts, DE_BASE + 0x0cc, DDR_BASE + 4);
    qtest_clock_step(qts, 1000000);
    assert_display_color(qts, red);
    qtest_writel(qts, DE_BASE + 0x008, 1);
    qtest_clock_step(qts, 1000000);
    assert_display_color(qts, green);

    qtest_writel(qts, DDR_BASE + 4, 0x8f008f00);
    qtest_writel(qts, DE_BASE + 0x0a0, (16 << 8) | 5);
    qtest_clock_step(qts, 1000000);
    assert_display_color(qts, half_red);

    qtest_writel(qts, LVDS_BASE, 0);
    assert_display_color(qts, black);
    qtest_writel(qts, DE_BASE + 0x0cc, DE_BASE);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, DE_BASE + 0x1d8), ==, 5);
    qtest_writel(qts, CMU_DE, 0);
    qtest_writel(qts, CMU_DE, 0x3100);
    g_assert_cmphex(qtest_readl(qts, DE_BASE + 0x1d8), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DE_BASE + 0x1d0), ==, 0);
    qtest_quit(qts);
}

static void test_display_yuv(void)
{
    static const int coeff[] = {
        1192, 0, 1634, -3269,
        1192, -401, -833, 2467,
        1192, 2066, 0, -4131,
    };
    static const uint8_t expected[] = { 255, 17, 17, 168, 168, 168 };
    static const uint8_t monochrome[] = { 94, 94, 94, 168, 168, 168 };
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");
    uint32_t output = 0x00010002;
    uint32_t cb = DDR_BASE + 0x100;
    uint32_t cr = DDR_BASE + 0x200;

    qtest_writel(qts, CMU_DE, 0x3100);
    qtest_writel(qts, CMU_LVDS, 0x3100);
    qtest_writel(qts, LVDS_BASE, 1);
    qtest_writel(qts, DDR_BASE, 0xff910051);
    qtest_writel(qts, DDR_BASE + 4, 0);
    qtest_writel(qts, DE_BASE + 0x024, 0x00020004);
    qtest_writel(qts, DE_BASE + 0x030, 0x00040004);
    qtest_writel(qts, DE_BASE + 0x040, DDR_BASE);
    qtest_writel(qts, DE_BASE + 0x044, cb);
    qtest_writel(qts, DE_BASE + 0x048, cr);
    for (unsigned index = 0; index < G_N_ELEMENTS(coeff); index++) {
        uint32_t mask = index % 4 == 3 ? 0x3fff : 0x1fff;

        qtest_writel(qts, DE_BASE + 0x070 + index * 4, coeff[index] & mask);
    }
    qtest_writel(qts, DE_BASE + 0x104, output);
    qtest_writel(qts, DE_BASE + 0x120, 1);
    qtest_writel(qts, DE_BASE + 0x130, 0x00020004);
    qtest_writel(qts, DE_BASE + 0x134, output);
    qtest_writel(qts, DE_BASE + 0x138, 0x8000);
    qtest_writel(qts, DE_BASE + 0x13c, 0x20000);
    qtest_writel(qts, DE_BASE + 0x140, 0x8000);
    qtest_writel(qts, DE_BASE + 0x144, 0x20000);
    qtest_writel(qts, DE_BASE + 0x150, output);
    qtest_writel(qts, DE_BASE + 0x154, output);
    qtest_writel(qts, DE_BASE + 0x15c, 0x10000);
    qtest_writel(qts, DE_BASE + 0x164, 0x10000);
    qtest_writel(qts, DE_BASE + 0x008, 1);
    qtest_writel(qts, DE_BASE + 0x1e0, output);
    qtest_writel(qts, DE_BASE + 0x1d0, 1);

    qtest_writel(qts, DE_BASE + 0x020, 0x2001);
    qtest_writew(qts, cb, 0x805a);
    qtest_writew(qts, cr, 0x80f0);
    qtest_clock_step(qts, 1000000);
    assert_display_pixels(qts, expected, sizeof(expected));

    qtest_writel(qts, DE_BASE + 0x020, 0x2101);
    qtest_writel(qts, cb, 0x8080f05a);
    qtest_clock_step(qts, 1000000);
    assert_display_pixels(qts, expected, sizeof(expected));

    qtest_writel(qts, DE_BASE + 0x020, 0x2201);
    qtest_writel(qts, cb, 0x80805af0);
    qtest_clock_step(qts, 1000000);
    assert_display_pixels(qts, expected, sizeof(expected));

    qtest_writel(qts, DDR_BASE + 4, 0xff910051);
    qtest_writel(qts, DE_BASE + 0x140, 0x10000);
    qtest_writel(qts, DE_BASE + 0x150, 0x00020002);
    qtest_writel(qts, DE_BASE + 0x160, 0x10000);
    qtest_writel(qts, DE_BASE + 0x020, 0x2401);
    qtest_writel(qts, cb, 0x80808080);
    qtest_writel(qts, cb + 4, 0x8080f05a);
    qtest_clock_step(qts, 1000000);
    assert_display_pixels(qts, expected, sizeof(expected));

    qtest_writel(qts, DE_BASE + 0x150, 0x00020004);
    qtest_writel(qts, DE_BASE + 0x158, 0x8000);
    qtest_writel(qts, DE_BASE + 0x15c, 0x20000);
    qtest_writel(qts, DE_BASE + 0x020, 0x2b01);
    qtest_writel(qts, cb + 4, 0xff80ff5a);
    qtest_writel(qts, cr + 4, 0xff80fff0);
    qtest_clock_step(qts, 1000000);
    assert_display_pixels(qts, expected, sizeof(expected));

    qtest_writel(qts, DE_BASE + 0x044, DE_BASE);
    qtest_writel(qts, DE_BASE + 0x020, 0x2a01);
    qtest_clock_step(qts, 1000000);
    assert_display_pixels(qts, monochrome, sizeof(monochrome));
    qtest_writel(qts, DE_BASE + 0x020, 0x2b01);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, DE_BASE + 0x1d8), ==, 5);

    qtest_writel(qts, DDR_BASE, 0x00005100);
    qtest_writel(qts, DDR_BASE + 4, 0x00009100);
    qtest_writel(qts, DDR_BASE + 12, 0x00f0005a);
    qtest_writel(qts, DDR_BASE + 16, 0x00800080);
    qtest_writel(qts, DE_BASE + 0x030, 12);
    qtest_writel(qts, DE_BASE + 0x140, 0x8000);
    qtest_writel(qts, DE_BASE + 0x150, 0x00020002);
    qtest_writel(qts, DE_BASE + 0x158, 0);
    qtest_writel(qts, DE_BASE + 0x15c, 0x10000);
    qtest_writel(qts, DE_BASE + 0x1d8, 5);
    qtest_writel(qts, DE_BASE + 0x020, 0x2801);
    qtest_clock_step(qts, 1000000);
    assert_display_pixels(qts, expected, sizeof(expected));
    g_assert_cmphex(qtest_readl(qts, DE_BASE + 0x1d8), ==, 1);

    qtest_writel(qts, DE_BASE + 0x030, 7);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, DE_BASE + 0x1d8), ==, 5);
    qtest_quit(qts);
}

static void test_video_engine(void)
{
    static const uint8_t raw[] = {
        0x78, 0x01, 0x01, 5, 0, 0xfa, 0xff, 'D', '2', '1', 'x', '!',
    };
    static const uint8_t png_rows[] = {
        0x01, 14, 0, 0xf1, 0xff,
        1, 255, 0, 0, 1, 255, 0,
        2, 1, 0, 255, 255, 0, 255,
    };
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo");
    uint32_t output = DDR_BASE + 0x1000;
    uint8_t result[5];

    qtest_writel(qts, CMU_VE, 0x3100);
    qtest_writel(qts, VE_BASE + 0x00, 1);
    qtest_writel(qts, VE_BASE + 0x04, 0);
    qtest_writel(qts, VE_BASE + 0x08, 1);
    qtest_writel(qts, VE_BASE + 0x0c, 1);
    qtest_writel(qts, VE_BASE + 0x18, 1);
    qtest_writel(qts, PLIC_BASE + VE_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE + (VE_IRQ / 32) * 4,
                1u << (VE_IRQ % 32));
    qtest_writel(qts, VE_PNG + 0x00, 3);
    qtest_writel(qts, VE_PNG + 0x08, 1);
    qtest_memwrite(qts, DDR_BASE, raw, sizeof(raw));
    qtest_writel(qts, VE_PNG + 0x20, DDR_BASE);
    qtest_writel(qts, VE_PNG + 0x24, DDR_BASE + sizeof(raw) - 1);
    qtest_writel(qts, VE_PNG + 0x28, 16);
    qtest_writel(qts, VE_PNG + 0x2c, (sizeof(raw) - 2) * 8);
    qtest_writel(qts, VE_PNG + 0x30, output);
    qtest_writel(qts, VE_PNG + 0x34, output + sizeof(result) - 1);
    qtest_writel(qts, VE_PNG + 0x48, 0x80000003);
    qtest_clock_step(qts, 9999);
    g_assert_cmphex(qtest_readl(qts, VE_PNG + 0x04), ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(qtest_readl(qts, VE_PNG + 0x04), ==, 1);
    g_assert_cmphex(qtest_readl(qts, VE_PNG + 0x38), ==, sizeof(result));
    g_assert_cmphex(qtest_readl(qts, VE_PNG + 0x5c), ==, 0x800);
    qtest_memread(qts, output, result, sizeof(result));
    g_assert_cmpmem(result, sizeof(result), "D21x!", sizeof(result));
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, VE_IRQ);
    qtest_writel(qts, VE_PNG + 0x04, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, VE_IRQ);
    g_assert_cmpuint(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);

    qtest_writel(qts, VE_PNG + 0x08, 1);
    qtest_writel(qts, VE_PNG + 0x34, output + 3);
    qtest_writel(qts, VE_PNG + 0x48, 0x80000003);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, VE_PNG + 0x04), ==, 0x12);
    g_assert_cmphex(qtest_readl(qts, VE_PNG + 0x38), ==, 0);

    qtest_writel(qts, VE_PNG + 0x50, 1);
    qtest_memwrite(qts, DDR_BASE, png_rows, sizeof(png_rows));
    qtest_writel(qts, VE_PNG + 0x10, 0x201);
    qtest_writel(qts, VE_PNG + 0x14, (2 << 16) | 2);
    qtest_writel(qts, VE_PNG + 0x18, 12);
    qtest_writel(qts, VE_PNG + 0x20, DDR_BASE);
    qtest_writel(qts, VE_PNG + 0x24, DDR_BASE + sizeof(png_rows) - 1);
    qtest_writel(qts, VE_PNG + 0x2c, sizeof(png_rows) * 8);
    qtest_writel(qts, VE_PNG + 0x30, output);
    qtest_writel(qts, VE_PNG + 0x34, 24);
    qtest_writel(qts, VE_PNG + 0x08, 7);
    qtest_writel(qts, VE_PNG + 0x48, 0x80000003);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, VE_PNG + 0x04), ==, 1);
    g_assert_cmphex(qtest_readl(qts, output), ==, 0xffff0000);
    g_assert_cmphex(qtest_readl(qts, output + 4), ==, 0xff00ff00);
    g_assert_cmphex(qtest_readl(qts, output + 8), ==, 0);
    g_assert_cmphex(qtest_readl(qts, output + 12), ==, 0xff0000ff);
    g_assert_cmphex(qtest_readl(qts, output + 16), ==, 0xffffffff);
    qtest_quit(qts);
}

static void test_video_avc_error(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
                                "-bios none -nic none");

    qtest_writel(qts, CMU_VE, 0x3100);
    qtest_writel(qts, VE_BASE + 0x00, 1);
    qtest_writel(qts, VE_BASE + 0x08, 1);
    qtest_writel(qts, VE_BASE + 0x0c, 1);
    qtest_writel(qts, PLIC_BASE + VE_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE + (VE_IRQ / 32) * 4,
                 BIT(VE_IRQ % 32));

    qtest_writel(qts, VE_BASE + 0x124, 0x80006038);
    qtest_writel(qts, VE_BASE + 0x130, 0x80000003);
    g_assert_cmphex(qtest_readl(qts, VE_BASE + 0x128), ==, 0);
    g_assert_cmphex(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);
    qtest_writel(qts, VE_BASE + 0x10, 1);
    g_assert_cmphex(qtest_readl(qts, VE_BASE + 0x124), ==, 0x6038);
    g_assert_cmphex(qtest_readl(qts, VE_BASE + 0x128), ==, BIT(18));
    g_assert_cmphex(qtest_readl(qts, VE_BASE + 0x130), ==, 3);
    g_assert_cmphex(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, VE_IRQ);
    qtest_writel(qts, VE_BASE + 0x128, BIT(18));
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, VE_IRQ);
    g_assert_cmphex(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);

    qtest_writel(qts, VE_BASE + 0x12c, 12);
    qtest_writel(qts, VE_BASE + 0x124, BIT(31));
    qtest_writel(qts, VE_BASE + 0x130, 0x80000003);
    g_assert_cmphex(qtest_readl(qts, VE_BASE + 0x128), ==, BIT(18));
    g_assert_cmphex(qtest_readl(qts, VE_BASE + 0x12c), ==, 12);
    g_assert_cmphex(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);
    qtest_writel(qts, VE_BASE + 0x100, 1);
    g_assert_cmphex(qtest_readl(qts, VE_BASE + 0x100), ==, 0);
    g_assert_cmphex(qtest_readl(qts, VE_BASE + 0x128), ==, 0);
    g_assert_cmphex(qtest_readl(qts, VE_BASE + 0x12c), ==, 0);
    qtest_quit(qts);
}

#ifdef CONFIG_ARTINCHIP_VE_AVC
static void test_video_avc_decode(void)
{
    const unsigned dest = DDR_BASE + 0x1000;
    const unsigned chroma = DDR_BASE + 0x2000;
    const unsigned pred_dest = DDR_BASE + 0x3000;
    const unsigned pred_chroma = DDR_BASE + 0x4000;
    const unsigned ref_luma = DDR_BASE + 0x5000;
    const unsigned ref_chroma = DDR_BASE + 0x6000;
    const unsigned ring_size = 512;
    const unsigned ring_tail = 259;
    const uint8_t cavlc_skip[] = { 0x50 };
    const uint8_t cabac_skip[] = { 0xa6, 0x80 };
    const uint8_t cavlc_second_ref[] = { 0xde };
    uint8_t slice[2 + 256 + 128 + 1] = { 0x01, 0xa0 };
    uint8_t luma[16 * 20], uv[8 * 20];
    uint8_t predicted[sizeof(luma)];
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
                                "-bios none -nic none");

    for (unsigned index = 0; index < 256; index++) {
        slice[2 + index] = index % 32 < 4 ? 0 : 32 + index % 64;
    }
    memset(slice + 2 + 256, 0x58, 64);
    memset(slice + 2 + 256 + 64, 0xa0, 64);
    slice[sizeof(slice) - 1] = 0x80;
    memset(luma, 0x5a, sizeof(luma));
    memset(uv, 0x5a, sizeof(uv));
    qtest_memwrite(qts, DDR_BASE, slice, sizeof(slice));
    qtest_memwrite(qts, dest, luma, sizeof(luma));
    qtest_memwrite(qts, chroma, uv, sizeof(uv));
    qtest_writel(qts, CMU_VE, 0x3100);
    qtest_writel(qts, VE_BASE + 0x00, 1);
    qtest_writel(qts, VE_BASE + 0x08, 1);
    qtest_writel(qts, VE_BASE + 0x0c, 1);
    qtest_writel(qts, VE_BASE + 0x10, 1);
    qtest_writel(qts, PLIC_BASE + VE_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE + (VE_IRQ / 32) * 4,
                 BIT(VE_IRQ % 32));
    qtest_writel(qts, VE_PIC + 20, BIT(16) | 20);
    qtest_writel(qts, VE_PIC + 24, (16 << 16) | 16);
    qtest_writel(qts, VE_PIC + 28, dest);
    qtest_writel(qts, VE_PIC + 32, chroma);
    qtest_writel(qts, VE_BASE + 0x104, 0x803d0000);
    qtest_writel(qts, VE_BASE + 0x10c, 0x1220);
    qtest_writel(qts, VE_BASE + 0x110, 0x100);
    qtest_writel(qts, VE_BASE + 0x120, 26);
    qtest_writel(qts, VE_BASE + 0x24c, 0x10c);
    qtest_writel(qts, VE_BASE + 0x250, 1);
    for (unsigned index = 0; index < 224; index++) {
        qtest_writel(qts, VE_BASE + 0x11c, 0xc0000010 | (index << 16));
    }
    qtest_writel(qts, VE_BASE + 0x134, DDR_BASE);
    qtest_writel(qts, VE_BASE + 0x138, DDR_BASE + sizeof(slice) - 1);
    qtest_writel(qts, VE_BASE + 0x13c, 3);
    qtest_writel(qts, VE_BASE + 0x140, sizeof(slice) * 8 - 3);
    qtest_writel(qts, VE_BASE + 0x124, 0x80004038);
    qtest_writel(qts, VE_BASE + 0x130, 0x80000003);
    g_assert_cmphex(qtest_readl(qts, VE_BASE + 0x128), ==, BIT(16));
    g_assert_cmpuint(qtest_readl(qts, VE_BASE + 0x12c), ==, 1);
    g_assert_cmphex(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, VE_IRQ);
    qtest_writel(qts, VE_BASE + 0x128, BIT(16));
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, VE_IRQ);
    qtest_memread(qts, dest, luma, sizeof(luma));
    qtest_memread(qts, chroma, uv, sizeof(uv));
    for (unsigned row = 0; row < 16; row++) {
        for (unsigned col = 0; col < 20; col++) {
            unsigned pixel = col < 16 ? slice[2 + row * 16 + col] : 0x5a;

            g_assert_cmphex(luma[row * 20 + col], ==, pixel);
            if (row < 8) {
                unsigned sample = col < 16 ? (col & 1 ? 0x58 : 0xa0) : 0x5a;

                g_assert_cmphex(uv[row * 20 + col], ==, sample);
            }
        }
    }

    memset(predicted, 0x5a, sizeof(predicted));
    qtest_memwrite(qts, dest, predicted, sizeof(luma));
    qtest_memwrite(qts, chroma, predicted, sizeof(uv));
    qtest_memwrite(qts, DDR_BASE + ring_size - ring_tail, slice, ring_tail);
    qtest_memwrite(qts, DDR_BASE, slice + ring_tail, sizeof(slice) - ring_tail);
    qtest_writel(qts, VE_BASE + 0x138, DDR_BASE + ring_size - 1);
    qtest_writel(qts, VE_BASE + 0x13c, (ring_size - ring_tail) * 8 + 3);
    qtest_writel(qts, VE_BASE + 0x124, 0x80004038);
    qtest_writel(qts, VE_BASE + 0x130, 0x80000003);
    g_assert_cmphex(qtest_readl(qts, VE_BASE + 0x128), ==, BIT(16));
    g_assert_cmpuint(qtest_readl(qts, VE_BASE + 0x12c), ==, 1);
    qtest_memread(qts, dest, predicted, sizeof(luma));
    g_assert_cmpmem(luma, sizeof(luma), predicted, sizeof(luma));
    qtest_memread(qts, chroma, predicted, sizeof(uv));
    g_assert_cmpmem(uv, sizeof(uv), predicted, sizeof(uv));
    qtest_writel(qts, VE_BASE + 0x128, BIT(16));

    qtest_writel(qts, VE_BASE + 0x140, (ring_size + 1) * 8 - 3);
    qtest_writel(qts, VE_BASE + 0x124, 0x80004038);
    qtest_writel(qts, VE_BASE + 0x130, 0x80000003);
    g_assert_cmphex(qtest_readl(qts, VE_BASE + 0x128), ==, BIT(18));
    g_assert_cmpuint(qtest_readl(qts, VE_BASE + 0x12c), ==, 1);
    qtest_writel(qts, VE_BASE + 0x128, BIT(18));

    qtest_writel(qts, VE_PIC, BIT(16) | 20);
    qtest_writel(qts, VE_PIC + 4, (16 << 16) | 16);
    qtest_writel(qts, VE_PIC + 8, pred_dest);
    qtest_writel(qts, VE_PIC + 12, pred_chroma);
    qtest_writel(qts, VE_BASE + 0x144, BIT(31) | 2);
    qtest_writel(qts, VE_BASE + 0x250, 0);
    qtest_writel(qts, VE_BASE + 0x10c, 0x1020);
    qtest_writel(qts, VE_BASE + 0x13c, 0);
    for (unsigned cabac = 0; cabac < 2; cabac++) {
        unsigned size = cabac ? sizeof(cabac_skip) : sizeof(cavlc_skip);

        memset(predicted, 0x5a, sizeof(predicted));
        qtest_memwrite(qts, pred_dest, predicted, sizeof(luma));
        qtest_memwrite(qts, pred_chroma, predicted, sizeof(uv));
        qtest_memwrite(qts, DDR_BASE, cabac ? cabac_skip : cavlc_skip, size);
        qtest_writel(qts, VE_BASE + 0x108, cabac << 5);
        qtest_writel(qts, VE_BASE + 0x138, DDR_BASE + size - 1);
        qtest_writel(qts, VE_BASE + 0x140, size * 8);
        qtest_writel(qts, VE_BASE + 0x124, 0x80006038);
        qtest_writel(qts, VE_BASE + 0x130, 0x80000003);
        g_assert_cmphex(qtest_readl(qts, VE_BASE + 0x128), ==, BIT(16));
        g_assert_cmpuint(qtest_readl(qts, VE_BASE + 0x12c), ==, 1);
        qtest_memread(qts, pred_dest, predicted, sizeof(luma));
        g_assert_cmpmem(luma, sizeof(luma), predicted, sizeof(luma));
        qtest_memread(qts, pred_chroma, predicted, sizeof(uv));
        g_assert_cmpmem(uv, sizeof(uv), predicted, sizeof(uv));
        qtest_writel(qts, VE_BASE + 0x128, BIT(16));
    }

    qtest_memwrite(qts, DDR_BASE, cavlc_skip, sizeof(cavlc_skip));
    qtest_writel(qts, VE_BASE + 0x108, BIT(4) | BIT(0));
    qtest_writel(qts, VE_BASE + 0x11c, 0xc0000006);
    qtest_writel(qts, VE_BASE + 0x11c, 0xc0600020);
    qtest_writel(qts, VE_BASE + 0x114, 0);
    qtest_writel(qts, VE_BASE + 0x118, 0x00000107);
    qtest_writel(qts, VE_BASE + 0x118, 0x200001fc);
    qtest_writel(qts, VE_BASE + 0x118, 0x40000103);
    qtest_writel(qts, VE_BASE + 0x138, DDR_BASE);
    qtest_writel(qts, VE_BASE + 0x140, sizeof(cavlc_skip) * 8);
    qtest_writel(qts, VE_BASE + 0x124, 0x80006038);
    qtest_writel(qts, VE_BASE + 0x130, 0x80000003);
    g_assert_cmphex(qtest_readl(qts, VE_BASE + 0x128), ==, BIT(16));
    qtest_memread(qts, pred_dest, predicted, sizeof(luma));
    for (unsigned index = 0; index < sizeof(luma); index++) {
        g_assert_cmphex(predicted[index], ==,
                        luma[index] + (index % 20 < 16 ? 7 : 0));
    }
    qtest_memread(qts, pred_chroma, predicted, sizeof(uv));
    for (unsigned index = 0; index < sizeof(uv); index++) {
        int offset = index & 1 ? -4 : 3;

        g_assert_cmphex(predicted[index], ==,
                        uv[index] + (index % 20 < 16 ? offset : 0));
    }

    qtest_writel(qts, VE_BASE + 0x128, BIT(16));
    memset(predicted, 0x77, sizeof(predicted));
    qtest_memwrite(qts, ref_luma, predicted, sizeof(luma));
    memset(predicted, 0x89, sizeof(predicted));
    qtest_memwrite(qts, ref_chroma, predicted, sizeof(uv));
    qtest_writel(qts, VE_PIC + 40, BIT(16) | 20);
    qtest_writel(qts, VE_PIC + 44, (16 << 16) | 16);
    qtest_writel(qts, VE_PIC + 48, ref_luma);
    qtest_writel(qts, VE_PIC + 52, ref_chroma);
    qtest_writel(qts, VE_BASE + 0x108, BIT(16) | BIT(4) | BIT(0));
    qtest_memwrite(qts, DDR_BASE, cavlc_second_ref, sizeof(cavlc_second_ref));
    qtest_writel(qts, VE_BASE + 0x124, 0x80006038);
    qtest_writel(qts, VE_BASE + 0x130, 0x80000003);
    g_assert_cmphex(qtest_readl(qts, VE_BASE + 0x128), ==, BIT(18));

    qtest_writel(qts, VE_BASE + 0x128, BIT(18));
    qtest_writel(qts, VE_BASE + 0x144, BIT(31) | BIT(16) | 4);
    qtest_writel(qts, VE_BASE + 0x118, 0x01000105);
    qtest_writel(qts, VE_BASE + 0x118, 0x21000100);
    qtest_writel(qts, VE_BASE + 0x118, 0x41000100);
    for (unsigned first_slot = 1; first_slot <= 2; first_slot++) {
        qtest_writel(qts, VE_BASE + 0x144, BIT(31) | (first_slot << 1));
        qtest_writel(qts, VE_BASE + 0x124, 0x80006038);
        qtest_writel(qts, VE_BASE + 0x130, 0x80000003);
        g_assert_cmphex(qtest_readl(qts, VE_BASE + 0x128), ==, BIT(16));
        qtest_memread(qts, pred_dest, predicted, sizeof(luma));
        for (unsigned index = 0; index < sizeof(luma); index++) {
            unsigned sample = index % 20 < 16 ? 0x7c : 0x5a;

            g_assert_cmphex(predicted[index], ==, sample);
        }
        qtest_memread(qts, pred_chroma, predicted, sizeof(uv));
        for (unsigned index = 0; index < sizeof(uv); index++) {
            unsigned sample = index % 20 < 16 ? 0x89 : 0x5a;

            g_assert_cmphex(predicted[index], ==, sample);
        }
        qtest_writel(qts, VE_BASE + 0x128, BIT(16));
    }

    qtest_writel(qts, VE_BASE + 0x144, BIT(31) | 2);
    qtest_writel(qts, VE_BASE + 0x108, BIT(4) | BIT(0));
    qtest_memwrite(qts, DDR_BASE, cavlc_skip, sizeof(cavlc_skip));
    qtest_writel(qts, VE_BASE + 0x11c, 0xc0600000);
    qtest_writel(qts, VE_BASE + 0x124, 0x80006038);
    qtest_writel(qts, VE_BASE + 0x130, 0x80000003);
    g_assert_cmphex(qtest_readl(qts, VE_BASE + 0x128), ==, BIT(18));
    qtest_writel(qts, VE_BASE + 0x128, BIT(18));
    qtest_writel(qts, VE_BASE + 0x11c, 0xc0600020);
    qtest_writel(qts, VE_BASE + 0x138, DDR_BASE - 1);
    qtest_writel(qts, VE_BASE + 0x124, 0x80006038);
    qtest_writel(qts, VE_BASE + 0x130, 0x80000003);
    g_assert_cmphex(qtest_readl(qts, VE_BASE + 0x128), ==, BIT(18));
    qtest_quit(qts);
}
#endif

static void test_crypto_engine(void)
{
    static const uint8_t plaintext[16] = {
        0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
        0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff,
    };
    static const uint8_t ciphertext[16] = {
        0x69, 0xc4, 0xe0, 0xd8, 0x6a, 0x7b, 0x04, 0x30,
        0xd8, 0xcd, 0xb7, 0x80, 0x70, 0xb4, 0xc5, 0x5a,
    };
    static const uint8_t cbc_key[] = {
        0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6,
        0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c,
    };
    static const uint8_t cbc_iv[] = {
        0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
        0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
    };
    static const uint8_t cbc_plaintext[] = {
        0x6b, 0xc1, 0xbe, 0xe2, 0x2e, 0x40, 0x9f, 0x96,
        0xe9, 0x3d, 0x7e, 0x11, 0x73, 0x93, 0x17, 0x2a,
        0xae, 0x2d, 0x8a, 0x57, 0x1e, 0x03, 0xac, 0x9c,
        0x9e, 0xb7, 0x6f, 0xac, 0x45, 0xaf, 0x8e, 0x51,
    };
    static const uint8_t cbc_ciphertext[] = {
        0x76, 0x49, 0xab, 0xac, 0x81, 0x19, 0xb2, 0x46,
        0xce, 0xe9, 0x8e, 0x9b, 0x12, 0xe9, 0x19, 0x7d,
        0x50, 0x86, 0xcb, 0x9b, 0x50, 0x72, 0x19, 0xee,
        0x95, 0xdb, 0x11, 0x3a, 0x91, 0x76, 0x78, 0xb2,
    };
    const uint32_t desc = DDR_BASE + 0x1000;
    const uint32_t key = DDR_BASE + 0x2000;
    const uint32_t param = key + 0x100;
    const uint32_t input = key + 0x200;
    const uint32_t output = key + 0x300;
    uint8_t buffer[64] = {};
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
                                "-bios none -nic none");

    g_assert_cmphex(qtest_readl(qts, CE_BASE + 0xffc), ==, 0);
    qtest_writel(qts, CMU_CE, 0x3100);
    g_assert_cmphex(qtest_readl(qts, CE_BASE + 0xffc), ==, 0x100);
    g_assert_cmphex(qtest_readl(qts, CE_BASE + 0x10), ==, 0xffffff);
    qtest_writel(qts, PLIC_BASE + CE_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE + (CE_IRQ / 32) * 4,
                 BIT(CE_IRQ % 32));
    qtest_writel(qts, CE_BASE, 7);

    for (unsigned index = 0; index < sizeof(plaintext); index++) {
        buffer[index] = index;
    }
    qtest_memwrite(qts, key, buffer, sizeof(plaintext));
    qtest_memwrite(qts, input, plaintext, sizeof(plaintext));
    qtest_writel(qts, desc, BIT(20));
    qtest_writel(qts, desc + 4, key);
    qtest_writel(qts, desc + 44, input);
    qtest_writel(qts, desc + 48, sizeof(plaintext));
    qtest_writel(qts, desc + 52, output);
    qtest_writel(qts, desc + 56, sizeof(plaintext));
    qtest_writel(qts, CE_BASE + 8, desc);
    qtest_writel(qts, CE_BASE + 12, BIT(31));
    g_assert_cmphex(qtest_readl(qts, CE_BASE + 12), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CE_BASE + 20), ==, 0);
    qtest_memread(qts, output, buffer, sizeof(ciphertext));
    g_assert_cmpmem(buffer, sizeof(ciphertext), ciphertext, sizeof(ciphertext));
    g_assert_cmphex(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, CE_IRQ);
    qtest_writel(qts, CE_BASE + 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, CE_IRQ);
    g_assert_cmphex(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, 0);

    qtest_writel(qts, desc, BIT(20) | BIT(8));
    qtest_writel(qts, desc + 44, output);
    qtest_writel(qts, desc + 52, output);
    qtest_writel(qts, CE_BASE + 12, BIT(31));
    qtest_memread(qts, output, buffer, sizeof(plaintext));
    g_assert_cmpmem(buffer, sizeof(plaintext), plaintext, sizeof(plaintext));

    qtest_memwrite(qts, key, cbc_key, sizeof(cbc_key));
    qtest_memwrite(qts, param, cbc_iv, sizeof(cbc_iv));
    qtest_memwrite(qts, input, cbc_plaintext, sizeof(cbc_plaintext));
    qtest_writel(qts, desc, BIT(20) | 1);
    qtest_writel(qts, desc + 8, param);
    qtest_writel(qts, desc + 44, input);
    qtest_writel(qts, desc + 48, sizeof(cbc_plaintext));
    qtest_writel(qts, desc + 56, sizeof(cbc_plaintext));
    qtest_writel(qts, CE_BASE + 12, BIT(31) | 1);
    g_assert_cmphex(qtest_readl(qts, CE_BASE + 20), ==, 0);
    qtest_memread(qts, output, buffer, sizeof(cbc_ciphertext));
    g_assert_cmpmem(buffer, sizeof(cbc_ciphertext), cbc_ciphertext,
                    sizeof(cbc_ciphertext));

    qtest_writel(qts, desc, BIT(20) | BIT(8) | 1);
    qtest_writel(qts, desc + 44, output);
    qtest_writel(qts, CE_BASE + 12, BIT(31) | 1);
    g_assert_cmphex(qtest_readl(qts, CE_BASE + 20), ==, 0);
    qtest_memread(qts, output, buffer, sizeof(cbc_plaintext));
    g_assert_cmpmem(buffer, sizeof(cbc_plaintext), cbc_plaintext,
                    sizeof(cbc_plaintext));

    memset(buffer, 0, sizeof(buffer));
    stw_le_p(buffer, 497);
    qtest_memwrite(qts, key, buffer, sizeof(buffer));
    stw_le_p(buffer, 13);
    qtest_memwrite(qts, param, buffer, sizeof(buffer));
    stw_le_p(buffer, 4);
    qtest_memwrite(qts, input, buffer, sizeof(buffer));
    qtest_writel(qts, desc, BIT(22) | 0x30);
    qtest_writel(qts, desc + 8, param);
    qtest_writel(qts, desc + 44, input);
    qtest_writel(qts, desc + 48, sizeof(buffer));
    qtest_writel(qts, desc + 56, sizeof(buffer));
    qtest_writel(qts, CE_BASE + 4, 1);
    qtest_writel(qts, CE_BASE + 12, BIT(31) | 0x30);
    g_assert_cmphex(qtest_readl(qts, CE_BASE + 4), ==, 4);
#ifdef CONFIG_ARTINCHIP_CE_RSA
    g_assert_cmphex(qtest_readl(qts, CE_BASE + 20), ==, 0);
    g_assert_cmphex(qtest_readl(qts, output), ==, 445);
#else
    g_assert_cmphex(qtest_readl(qts, CE_BASE + 20), ==, BIT(16));
#endif
    qtest_writel(qts, CE_BASE + 8, desc + 4);
    qtest_writel(qts, CE_BASE + 12, BIT(31));
    g_assert_cmphex(qtest_readl(qts, CE_BASE + 20) & 0xff, ==, 8);
    qtest_writel(qts, CE_BASE + 8, CE_BASE);
    qtest_writel(qts, CE_BASE + 12, BIT(31));
    g_assert_cmphex(qtest_readl(qts, CE_BASE + 20) & 0xff, ==, 4);

    qtest_writel(qts, CMU_CE, 0x1100);
    qtest_writel(qts, CMU_CE, 0x3100);
    g_assert_cmphex(qtest_readl(qts, CE_BASE + 4), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CE_BASE + 20), ==, 0);
    qtest_quit(qts);
}

static void test_gmac_mdio(void)
{
    QTestState *qts = qtest_init("-M artinchip-d21x-d213ecv-demo "
                                "-bios none -nic none");

    qtest_writel(qts, GMAC_BASE + 0x90, 0x881);
    g_assert_cmphex(qtest_readl(qts, GMAC_BASE + 0x90), ==, 0);
    qtest_writel(qts, CMU_GMAC0, 0x3100);
    qtest_writel(qts, GMAC_BASE + 0x90, 0x881);
    g_assert_cmphex(qtest_readl(qts, GMAC_BASE + 0x90), ==, 0x880);
    g_assert_cmphex(qtest_readl(qts, GMAC_BASE + 0x94), ==, 0x001c);
    qtest_writel(qts, GMAC_BASE + 0x90, 0x8c1);
    g_assert_cmphex(qtest_readl(qts, GMAC_BASE + 0x94), ==, 0xc816);
    qtest_writel(qts, GMAC_BASE + 0x90, 0x1081);
    g_assert_cmphex(qtest_readl(qts, GMAC_BASE + 0x94), ==, 0xffff);
    qtest_writel(qts, GMAC_BASE + 0x90, 0x841);
    g_assert_cmphex(qtest_readl(qts, GMAC_BASE + 0x94) & BIT(2), ==, 0);

    qtest_writel(qts, GMAC_BASE + 0x94, 0x2800);
    qtest_writel(qts, GMAC_BASE + 0x90, 0x803);
    qtest_writel(qts, GMAC_BASE + 0x90, 0x801);
    g_assert_cmphex(qtest_readl(qts, GMAC_BASE + 0x94), ==, 0x2800);
    qtest_writel(qts, GMAC_BASE + 0x94, 0x8000);
    qtest_writel(qts, GMAC_BASE + 0x90, 0x803);
    qtest_writel(qts, GMAC_BASE + 0x90, 0x801);
    g_assert_cmphex(qtest_readl(qts, GMAC_BASE + 0x94), ==, 0x3100);
    qtest_quit(qts);
}

#ifndef _WIN32
static void test_gmac_dma(void)
{
    const uint32_t desc = DDR_BASE + 0x1000;
    const uint32_t data = DDR_BASE + 0x2000;
    const unsigned frame_len = 60;
    uint8_t wire[64] = {}, received[64];
    int sockets[2];
    GPollFD ready;
    QTestState *qts;
    uint32_t status = 0;

    g_assert_cmpint(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), ==, 0);
    qts = qtest_initf("-M artinchip-d21x-d213ecv-demo -bios none "
                      "-nic socket,fd=%d,model=artinchip-gmac", sockets[1]);
    close(sockets[1]);
    ready = (GPollFD) { .fd = sockets[0], .events = G_IO_IN };
    stl_be_p(wire, frame_len);
    memset(wire + 4, 0xff, 6);
    stw_be_p(wire + 16, 0x0800);
    wire[18] = 0x42;

    qtest_writel(qts, CMU_GMAC0, 0x3100);
    qtest_writel(qts, PLIC_BASE + GMAC_IRQ * 4, 1);
    qtest_writel(qts, PLIC_BASE + PLIC_M_ENABLE + (GMAC_IRQ / 32) * 4,
                 BIT(GMAC_IRQ % 32));
    qtest_writel(qts, GMAC_BASE + 0x04, BIT(9));
    qtest_writel(qts, GMAC_BASE + 0x10, BIT(16) | BIT(6) | BIT(0));
    qtest_writel(qts, GMAC_BASE + 0x1c, 1);
    qtest_memwrite(qts, data, wire + 4, frame_len);
    qtest_writel(qts, desc, 0xf0200000);
    qtest_writel(qts, desc + 4, frame_len);
    qtest_writel(qts, desc + 8, data);
    qtest_writel(qts, GMAC_BASE + 0xb0, desc);
    qtest_writel(qts, GMAC_BASE + 0x24, 0x81);
    g_assert_cmphex(qtest_readl(qts, desc), ==, 0x70200000);
    g_assert_cmpint(g_poll(&ready, 1, 1000), ==, 1);
    g_assert_cmpint(recv(sockets[0], received, sizeof(received), MSG_WAITALL),
                    ==, sizeof(received));
    g_assert_cmpmem(received, sizeof(received), wire, sizeof(wire));
    g_assert_cmphex(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, GMAC_IRQ);
    qtest_writel(qts, GMAC_BASE + 0x0c, BIT(16) | BIT(0));
    qtest_writel(qts, PLIC_BASE + PLIC_M_CLAIM, GMAC_IRQ);

    qtest_writel(qts, desc, BIT(31));
    qtest_writel(qts, desc + 4, BIT(15) | 2048);
    qtest_writel(qts, desc + 8, data + 0x1000);
    qtest_writel(qts, GMAC_BASE + 0xb4, desc);
    qtest_writel(qts, GMAC_BASE + 0x20, 1);
    qtest_writel(qts, GMAC_BASE + 0x28, 1);
    g_assert_cmpint(send(sockets[0], wire, sizeof(wire), 0), ==, sizeof(wire));
    for (unsigned attempt = 0; attempt < 1000; attempt++) {
        status = qtest_readl(qts, desc);
        if (!(status & BIT(31))) {
            break;
        }
    }
    g_assert_cmphex(status, ==, (frame_len << 16) | 0x320);
    qtest_memread(qts, data + 0x1000, received, frame_len);
    g_assert_cmpmem(received, frame_len, wire + 4, frame_len);
    g_assert_cmphex(qtest_readl(qts, PLIC_BASE + PLIC_M_CLAIM), ==, GMAC_IRQ);
    qtest_writel(qts, CMU_GMAC0, 0x1100);
    qtest_writel(qts, CMU_GMAC0, 0x3100);
    g_assert_cmphex(qtest_readl(qts, GMAC_BASE + 0x0c), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GMAC_BASE + 0xb4), ==, 0);

    qtest_writel(qts, GMAC_BASE + 0x1c, 1);
    qtest_writel(qts, GMAC_BASE + 0xb0, 0x20000000);
    qtest_writel(qts, GMAC_BASE + 0x24, 0x81);
    g_assert_cmphex(qtest_readl(qts, GMAC_BASE + 0x0c), ==, BIT(15) | BIT(13));
    qtest_writel(qts, GMAC_BASE + 0x0c, BIT(15) | BIT(13));
    g_assert_cmphex(qtest_readl(qts, GMAC_BASE + 0x0c), ==, 0);
    qtest_quit(qts);
    close(sockets[0]);
}
#endif

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/artinchip-d21x/memory", test_memory);
    qtest_add_func("/artinchip-d21x/plic-delegation", test_plic_delegation);
    qtest_add_func("/artinchip-d21x/uart-irq", test_uart_irq);
    qtest_add_func("/artinchip-d21x/uart-dma", test_uart_dma);
    qtest_add_func("/artinchip-d21x/timers", test_timers);
    qtest_add_func("/artinchip-d21x/gpio", test_gpio);
    qtest_add_func("/artinchip-d21x/gpio-pull-up", test_gpio_pull_up);
    qtest_add_func("/artinchip-d21x/ddr-phy-lane-delay",
                   test_ddr_phy_lane_delay);
    qtest_add_func("/artinchip/d213/ddr-phy-apb", test_ddr_phy_apb);
    qtest_add_func("/artinchip/d213/ddr-phy-bit-delay", test_ddr_phy_bit_delay);
    qtest_add_func("/artinchip/d213/ddr-phy-pir-pending",
                   test_ddr_phy_pir_pending);
    qtest_add_func("/artinchip-d21x/ddr-controller-apb",
                   test_ddr_controller_apb);
    qtest_add_func("/artinchip-d21x/boot-clock-registers",
                   test_boot_clock_registers);
    qtest_add_func("/artinchip-d21x/watchdog", test_watchdog);
    qtest_add_func("/artinchip-d21x/watchdog-clocks", test_watchdog_clocks);
    qtest_add_func("/artinchip-d21x/watchdog-migration",
                   test_watchdog_migration);
    qtest_add_func("/artinchip-d21x/syscfg", test_syscfg);
    qtest_add_func("/artinchip-d21x/adcim", test_adcim);
    qtest_add_func("/artinchip-d21x/gpai", test_gpai);
    qtest_add_func("/artinchip-d21x/tsen", test_tsen);
    qtest_add_func("/artinchip-d21x/epwm", test_epwm);
    qtest_add_func("/artinchip-d21x/epwm-irq", test_epwm_irq);
    qtest_add_func("/artinchip-d21x/epwm-phase-sync", test_epwm_phase_sync);
    qtest_add_func("/artinchip-d21x/pwm-capture", test_pwm_capture);
    qtest_add_func("/artinchip-d21x/pwm-capture-migration",
                   test_pwm_capture_migration);
    qtest_add_func("/artinchip-d21x/epwm-count-modes", test_epwm_count_modes);
    qtest_add_func("/artinchip-d21x/epwm-psadc", test_epwm_psadc);
    qtest_add_func("/artinchip-d21x/psadc", test_psadc);
    qtest_add_func("/artinchip-d21x/psadc-dma", test_psadc_dma);
    qtest_add_func("/artinchip-d21x/usb-host", test_usb_host);
    qtest_add_func("/artinchip-d21x/usb-device", test_udc);
    qtest_add_func("/artinchip-d21x/dvp", test_dvp);
    qtest_add_func("/artinchip-d21x/ve-jpeg", test_ve_jpeg);
#ifdef CONFIG_ARTINCHIP_VE_JPEG
    qtest_add_func("/artinchip-d21x/ve-jpeg-nv12", test_ve_jpeg_nv12);
    qtest_add_func("/artinchip-d21x/ve-jpeg-window", test_ve_jpeg_window);
#endif
    qtest_add_func("/artinchip-d21x/ve-jpeg-encode", test_ve_jpeg_encode);
    qtest_add_func("/artinchip-d21x/dma", test_dma);
    qtest_add_func("/artinchip-d21x/dma-fill", test_dma_fill);
    qtest_add_func("/artinchip-d21x/dma-fixed", test_dma_fixed);
    qtest_add_data_func("/artinchip-d21x/dma-qspi", GINT_TO_POINTER(false),
                        test_dma_qspi);
    qtest_add_data_func("/artinchip-d21x/dma-qspi-mixed-width",
                        GINT_TO_POINTER(true), test_dma_qspi);
    qtest_add_func("/artinchip-d21x/dma-qspi-quantum", test_dma_qspi_quantum);
    qtest_add_func("/artinchip-d21x/sid", test_sid);
    qtest_add_func("/artinchip-d21x/sid-chipid", test_sid_chipid);
    qtest_add_func("/artinchip-d21x/sid-calibration", test_sid_calibration);
    qtest_add_func("/artinchip-d21x/sid-retention", test_sid_retention);
    qtest_add_func("/artinchip-d21x/sid-boot-fuses", test_sid_boot_fuses);
    qtest_add_func("/artinchip-d21x/rtc", test_rtc);
    qtest_add_func("/artinchip-d21x/i2c", test_i2c);
    qtest_add_func("/artinchip-d21x/gt911", test_gt911);
    qtest_add_func("/artinchip-d21x/qspi", test_qspi);
    qtest_add_func("/artinchip-d21x/qspi-multiline-output",
                   test_qspi_multiline_output);
    qtest_add_func("/artinchip-d21x/spi-nand", test_spi_nand);
    qtest_add_func("/artinchip-d21x/display", test_display);
    qtest_add_func("/artinchip-d21x/display-yuv", test_display_yuv);
    qtest_add_func("/artinchip-d21x/graphics", test_graphics);
    qtest_add_func("/artinchip-d21x/graphics-copy-rotate",
                   test_graphics_copy_rotate);
    qtest_add_func("/artinchip-d21x/graphics-scale-blend",
                   test_graphics_scale_blend);
    qtest_add_func("/artinchip-d21x/graphics-color-key",
                   test_graphics_color_key);
    qtest_add_func("/artinchip-d21x/graphics-gradient", test_graphics_gradient);
    qtest_add_func("/artinchip-d21x/graphics-scaler", test_graphics_scaler);
    qtest_add_func("/artinchip-d21x/graphics-yuv-scaler",
                   test_graphics_yuv_scaler);
    qtest_add_func("/artinchip-d21x/graphics-packed-yuv",
                   test_graphics_packed_yuv);
    qtest_add_func("/artinchip-d21x/graphics-nv12", test_graphics_nv12);
    qtest_add_func("/artinchip-d21x/graphics-rgb16", test_graphics_rgb16);
    qtest_add_func("/artinchip-d21x/graphics-rgb565-dither",
                   test_graphics_rgb565_dither);
    qtest_add_func("/artinchip-d21x/graphics-rot1", test_graphics_rot1);
    qtest_add_func("/artinchip-d21x/graphics-queue", test_graphics_queue);
    qtest_add_func("/artinchip-d21x/video-engine", test_video_engine);
    qtest_add_func("/artinchip-d21x/video-avc-error", test_video_avc_error);
#ifdef CONFIG_ARTINCHIP_VE_AVC
    qtest_add_func("/artinchip-d21x/video-avc-decode", test_video_avc_decode);
#endif
    qtest_add_func("/artinchip-d21x/codec-dma", test_codec_dma);
    qtest_add_func("/artinchip-d21x/i2s-playback", test_i2s_playback);
    qtest_add_func("/artinchip-d21x/i2s-playback-dma", test_i2s_playback_dma);
    qtest_add_func("/artinchip-d21x/i2s-loopback-dma", test_i2s_loopback_dma);
    qtest_add_func("/artinchip-d21x/codec-dmic-capture",
                   test_codec_dmic_capture);
    qtest_add_func("/artinchip-d21x/codec-dmic-stereo-capture",
                   test_codec_dmic_stereo_capture);
    qtest_add_func("/artinchip-d21x/codec-adc-capture", test_codec_adc_capture);
    qtest_add_func("/artinchip-d21x/codec-wav", test_codec_wav);
    qtest_add_func("/artinchip-d21x/codec-stereo-wav", test_codec_stereo_wav);
    qtest_add_func("/artinchip-d21x/can", test_can);
    qtest_add_func("/artinchip-d21x/gmac-mdio", test_gmac_mdio);
    qtest_add_func("/artinchip-d21x/crypto-engine", test_crypto_engine);
#ifndef _WIN32
    qtest_add_func("/artinchip-d21x/gmac-dma", test_gmac_dma);
#endif
    qtest_add_func("/artinchip-d21x/sdmc", test_sdmc);
    return g_test_run();
}
