/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "qemu/sockets.h"
#include "qemu/timer.h"
#include "qemu/units.h"
#include "libqtest.h"
#include "net/eth.h"

#define CMU_GTC 0x1802090c
#define CMU_SYSCFG 0x18020800
#define SYSCFG_USB_REXT 0x18000048
#define SYSCFG_USB0_CFG 0x1800040c
#define SRAM_LAST_WORD 0x3013fffc
#define WRI_FLAGS 0x1900f000
#define WDT_CONTROL 0x19000000
#define WDT_RESET_THRESHOLD 0x19000048
#define CMU_RTC 0x18020908
#define CMU_RTC_BUS_ENABLE BIT(12)
#define RTC_BASE 0x19030000
#define RTC_CONTROL (RTC_BASE + 0x000)
#define RTC_INIT (RTC_BASE + 0x004)
#define RTC_IRQ_ENABLE (RTC_BASE + 0x008)
#define RTC_IRQ_STATUS (RTC_BASE + 0x00c)
#define RTC_TIME (RTC_BASE + 0x020)
#define RTC_ALARM (RTC_BASE + 0x030)
#define RTC_KEY (RTC_BASE + 0x0fc)
#define RTC_COUNTER (RTC_BASE + 0x800)
#define RTC_COUNT_ENABLE BIT(0)
#define RTC_ALARM_ENABLE BIT(2)
#define RTC_ALARM_IRQ BIT(0)
#define CLIC_RTC_IP (0x20801000 + 50 * 4)
#define GTC_CONTROL 0x19050000
#define GTC_COUNT_LO 0x19050008
#define CMU_CE 0x18020418
#define CE_BASE 0x10020000
#define CE_IRQ_ENABLE (CE_BASE + 0x00)
#define CE_IRQ_STATUS (CE_BASE + 0x04)
#define CE_TASK_ADDRESS (CE_BASE + 0x08)
#define CE_TASK_CONTROL (CE_BASE + 0x0c)
#define CE_TASK_ERROR (CE_BASE + 0x14)
#define CLIC_CE_IP (0x20801000 + 33 * 4)
#define CMU_XSPI 0x1802045c
#define XSPI_BASE 0x10300000
#define XSPI_CTL (XSPI_BASE + 0x00)
#define XSPI_IRQ_ENABLE (XSPI_BASE + 0x20)
#define XSPI_IRQ_STATUS (XSPI_BASE + 0x24)
#define XSPI_FIFO_STATUS (XSPI_BASE + 0x2c)
#define XSPI_START (XSPI_BASE + 0x30)
#define XSPI_ADDR (XSPI_BASE + 0x34)
#define XSPI_LUT_LOCK (XSPI_BASE + 0x54)
#define XSPI_LUT_UPDATE (XSPI_BASE + 0x58)
#define XSPI_LUT (XSPI_BASE + 0x100)
#define XSPI_TX (XSPI_BASE + 0x200)
#define XSPI_RX (XSPI_BASE + 0x300)
#define XSPI_DONE BIT(12)
#define XSPI_LUT_ERROR BIT(17)
#define XSPI_TX_UNDERFLOW BIT(11)
#define CLIC_XSPI_IP (0x20801000 + 49 * 4)
#define CMU_QSPI0 0x18020460
#define QSPI_CFG 0x10400004
#define QSPI_TCFG 0x10400008
#define QSPI_ICR 0x10400010
#define QSPI_ISTS 0x10400014
#define QSPI_FCTL 0x10400018
#define QSPI_TBC 0x10400030
#define QSPI_TWC 0x10400034
#define QSPI_BMTC 0x10400040
#define QSPI_BMCLK 0x10400044
#define QSPI_BMTXD 0x10400048
#define QSPI_BMRXD 0x1040004c
#define QSPI_BTR 0x10400050
#define QSPI_RCM 0x10400054
#define QSPI_WRAP_LEN 0x10400060
#define QSPI_XIP_ENABLED BIT(2)
#define FLASH_XIP_BASE 0x60000000
#define QSPI_BMTC_CS_LOW BIT(5)
#define QSPI_BMTC_CS_SW BIT(6)
#define QSPI_BMTC_CS_LEVEL BIT(7)
#define QSPI_BMTC_DONE BIT(25)
#define QSPI_BMTC_START BIT(31)
#define QSPI_IDMA_TXLEN 0x1040008c
#define QSPI_IDMA_RXLEN 0x10400090
#define QSPI_IDMA_TXADDR 0x10400094
#define QSPI_IDMA_RXADDR 0x10400098
#define QSPI_IDMA_BCFG 0x1040009c
#define QSPI_TXD 0x10400200
#define QSPI_RXD 0x10400300
#define QSPI_DONE (1U << 12)
#define QSPI_IDMA_ERROR BIT(20)
#define QSPI_IDMA_RX_DONE BIT(22)
#define QSPI_IDMA_TX_DONE BIT(23)
#define CLIC_QSPI0_IP (0x20801000 + 44 * 4)
#define CLIC_USB_EHCI_IP (0x20801000 + 35 * 4)
#define CLIC_USB_OHCI_IP (0x20801000 + 36 * 4)
#define CLIC_USB1_EHCI_IP (0x20801000 + 37 * 4)
#define CLIC_USB1_OHCI_IP (0x20801000 + 38 * 4)
#define CLIC_GMAC0_IP (0x20801000 + 39 * 4)
#define CMU_USBD 0x1802041c
#define CMU_USBH0 0x18020420
#define CMU_USBH1 0x18020424
#define CMU_USB_PHY0 0x18020430
#define CMU_USB_PHY1 0x18020434
#define CMU_GMAC0 0x18020440
#define GMAC0_BASE 0x10280000
#define GMAC_DMA_CONFIG (GMAC0_BASE + 0x04)
#define GMAC_DMA_STATUS (GMAC0_BASE + 0x0c)
#define GMAC_DMA_IRQ_ENABLE (GMAC0_BASE + 0x10)
#define GMAC_MAC_TX (GMAC0_BASE + 0x1c)
#define GMAC_MAC_RX (GMAC0_BASE + 0x20)
#define GMAC_TX_CONTROL (GMAC0_BASE + 0x24)
#define GMAC_RX_CONTROL (GMAC0_BASE + 0x28)
#define GMAC_VLAN_TX (GMAC0_BASE + 0x38)
#define GMAC_VLAN_FILTER (GMAC0_BASE + 0x3c)
#define GMAC_MAC_FILTER (GMAC0_BASE + 0x40)
#define GMAC_HASH_LOW (GMAC0_BASE + 0x48)
#define GMAC_ADDR1_HIGH (GMAC0_BASE + 0x58)
#define GMAC_ADDR1_LOW (GMAC0_BASE + 0x5c)
#define GMAC_ADDR2_HIGH (GMAC0_BASE + 0x60)
#define GMAC_ADDR2_LOW (GMAC0_BASE + 0x64)
#define GMAC_MDIO_CONTROL (GMAC0_BASE + 0x90)
#define GMAC_MDIO_DATA (GMAC0_BASE + 0x94)
#define GMAC_TX_DESC (GMAC0_BASE + 0xb0)
#define GMAC_RX_DESC (GMAC0_BASE + 0xb4)
#define UDC_AHB 0x10200000
#define UDC_INIT 0x10200004
#define UDC_ISR 0x10200010
#define UDC_IMR 0x10200014
#define UDC_RX_POP 0x10200030
#define UDC_TX_STATUS 0x10200024
#define UDC_TX_SIZE 0x10200020
#define UDC_PERIODIC_TX_SIZE 0x10200028
#define UDC_FUNCTION 0x10200204
#define UDC_IN_MASK 0x1020020c
#define UDC_EP_IMR 0x10200218
#define UDC_IN_CONF 0x10200220
#define UDC_OUT_CONF 0x10200240
#define UDC_IN_ISR 0x10200260
#define UDC_IN_SIZE 0x102002a0
#define UDC_OUT_SIZE 0x102002c0
#define UDC_FIFO 0x10201000
#define UDC_FIFO_STRIDE 0x1000
#define CLIC_UDC_IP (0x20801000 + 34 * 4)
#define USB_HOST0_BASE 0x10210000
#define USB_HOST1_BASE 0x10220000
#define EHCI_USBSTS (USB_HOST0_BASE + 0x14)
#define EHCI_USBINTR (USB_HOST0_BASE + 0x18)
#define EHCI_CONFIGFLAG (USB_HOST0_BASE + 0x50)
#define EHCI_PORT_CHANGE (1 << 2)
#define USB_PHY_MODE (USB_HOST0_BASE + 0x800)
#define OHCI_BASE (USB_HOST0_BASE + 0x400)
#define OHCI_CONTROL (OHCI_BASE + 0x04)
#define OHCI_INT_STATUS (OHCI_BASE + 0x0c)
#define OHCI_INT_ENABLE (OHCI_BASE + 0x10)
#define OHCI_HCCA (OHCI_BASE + 0x18)
#define OHCI_INT_SOF (1U << 2)
#define OHCI_INT_MASTER (1U << 31)
#define CMU_DE 0x180208c0
#define CMU_GE 0x180208c4
#define CMU_LVDS 0x18020884
#define DE_BASE 0x18a00000
#define GE_BASE 0x18b00000
#define LVDS_BASE 0x18810000
#define PSRAM_BASE 0x40000000
#define CLIC_DE_IP (0x20801000 + 59 * 4)
#define CLIC_GE_IP (0x20801000 + 60 * 4)
#define CMU_SDMC0 0x18020470
#define SDMC0_BASE 0x10440000
#define CLIC_SDMC0_IP (0x20801000 + 46 * 4)
#define SDMC_CMD 0x00c
#define SDMC_CONTROL 0x030
#define SDMC_CLOCK 0x034
#define SDMC_INT_ENABLE 0x03c
#define SDMC_INT_RAW 0x044
#define CMU_VE 0x180208c8
#define VE_BASE 0x18c00000
#define VE_JPEG_START (VE_BASE + 0x200)
#define VE_JPEG_STATUS (VE_BASE + 0x204)
#define VE_JPEG_IRQ_MASK (VE_BASE + 0x208)
#define VE_JPEG_CONTROL (VE_BASE + 0x218)
#define VE_JPEG_ERROR (1U << 1)
#define CLIC_VE_IP (0x20801000 + 61 * 4)
#define GPIOA_BASE 0x18700000
#define CLIC_GPIOA_IP (0x20801000 + 68 * 4)
#define I2C2_BASE 0x19222000
#define I2C_DATA (I2C2_BASE + 0x10)
#define I2C_READ BIT(8)
#define I2C_STOP BIT(9)
#define I2C_RESTART BIT(10)
#define NAND_IMAGE_SIZE ((2048 + 64) * (128 * MiB / 2048))
#define CMU_GPAI 0x180209a4
#define GPAI_BASE 0x19251000
#define GPAI_CH7_BASE (GPAI_BASE + 0x100 + 7 * 0x40)
#define CLIC_GPAI_IP (0x20801000 + 92 * 4)
#define UART0_BASE 0x18710000
#define UART_STRIDE 0x1000
#define UART_COUNT 8
#define UART0_DMA 16
#define UART_IER 0x04
#define UART_FIFO 0x08
#define UART_MCR 0x10
#define UART_RFL 0x84
#define UART_HSK 0x88
#define CLIC_UART0_IP (0x20801000 + 76 * 4)
#define CMU_DMA 0x18020410
#define DMA_BASE 0x10000000
#define DMA_INT_ENABLE (DMA_BASE + 0x000)
#define DMA_INT_STATUS (DMA_BASE + 0x010)
#define DMA_ENABLE (DMA_BASE + 0x100)
#define DMA_TASK (DMA_BASE + 0x108)
#define DMA_LEFT (DMA_BASE + 0x118)
#define DMA_MODE (DMA_BASE + 0x128)
#define DMA_END 0xfffff800
#define CLIC_DMA_IP (0x20801000 + 32 * 4)
#define CMU_PSADC 0x18020818
#define PSADC_BASE 0x18210000
#define PSADC_MCR (PSADC_BASE + 0x000)
#define PSADC_TCR (PSADC_BASE + 0x004)
#define PSADC_NODE1 (PSADC_BASE + 0x008)
#define PSADC_MSR (PSADC_BASE + 0x010)
#define PSADC_FCR1 (PSADC_BASE + 0x020)
#define PSADC_FDR1 (PSADC_BASE + 0x040)
#define PSADC_FDR2 (PSADC_BASE + 0x080)
#define CLIC_PSADC_IP (0x20801000 + 28 * 4)

static void test_uart_dma(const void *opaque)
{
    const unsigned index = GPOINTER_TO_UINT(opaque);
    const uint32_t uart = UART0_BASE + index * UART_STRIDE;
    const uint32_t uart_ip = CLIC_UART0_IP + index * 4;
    const uint32_t port = UART0_DMA + index;
    const uint32_t desc = PSRAM_BASE + 0x100;
    const uint32_t source = PSRAM_BASE + 0x200;
    const uint32_t destination = PSRAM_BASE + 0x300;
    const uint32_t payload = 0x11223344;
    QTestState *qts = qtest_init("-M artinchip-d133cbv-nor");

    qtest_writel(qts, CMU_DMA, 0x3000);
    qtest_writel(qts, DMA_INT_ENABLE, BIT(2));
    qtest_writel(qts, uart + UART_FIFO, 1);
    qtest_writel(qts, uart + UART_MCR, BIT(4));
    qtest_writel(qts, uart + UART_IER, BIT(0));
    g_assert_cmphex(qtest_readb(qts, uart_ip), ==, 0);
    qtest_writel(qts, source, payload);
    qtest_writel(qts, desc, BIT(24) | (port << 16));
    qtest_writel(qts, desc + 4, source);
    qtest_writel(qts, desc + 8, uart);
    qtest_writel(qts, desc + 12, 4);
    qtest_writel(qts, desc + 16, 0);
    qtest_writel(qts, desc + 20, DMA_END);
    qtest_writel(qts, DMA_MODE, BIT(3));
    qtest_writel(qts, DMA_TASK, desc);
    qtest_writel(qts, DMA_ENABLE, 1);
    qtest_clock_step(qts, 1000);
    g_assert_cmpuint(qtest_readl(qts, DMA_LEFT), ==, 4);
    qtest_writel(qts, uart + UART_HSK, 0xe5);
    qtest_clock_step(qts, 1000);
    g_assert_cmpuint(qtest_readl(qts, uart + UART_RFL), ==, 4);
    g_assert_cmphex(qtest_readb(qts, uart_ip), ==, 1);
    g_assert_cmphex(qtest_readl(qts, DMA_INT_STATUS), ==, 7);
    g_assert_cmphex(qtest_readb(qts, CLIC_DMA_IP), ==, 1);
    qtest_writel(qts, DMA_INT_STATUS, 7);
    g_assert_cmphex(qtest_readb(qts, CLIC_DMA_IP), ==, 0);

    qtest_writel(qts, desc, BIT(16) | BIT(8) | port);
    qtest_writel(qts, desc + 4, uart);
    qtest_writel(qts, desc + 8, destination);
    qtest_writel(qts, DMA_MODE, BIT(2));
    qtest_writel(qts, DMA_TASK, desc);
    qtest_writel(qts, DMA_ENABLE, 1);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, destination), ==, payload);
    g_assert_cmpuint(qtest_readl(qts, uart + UART_RFL), ==, 0);
    g_assert_cmphex(qtest_readb(qts, uart_ip), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DMA_INT_STATUS), ==, 7);
    g_assert_cmphex(qtest_readb(qts, CLIC_DMA_IP), ==, 1);
    qtest_quit(qts);
}

static void test_i2s_dma(void)
{
    const uint32_t base = 0x18600000;
    const uint32_t gate = 0x18020820;
    const uint32_t clocks = BIT(13) | BIT(12) | BIT(8);
    const uint32_t ip = 0x20801000 + 52 * 4;
    const uint32_t desc = PSRAM_BASE + 0x100;
    const uint32_t source = PSRAM_BASE + 0x200;
    const uint32_t dest = PSRAM_BASE + 0x300;
    const uint32_t tx[] = {
        (2 << 25) | BIT(24) | (12 << 16), source, base + 0x20,
        32, 0, DMA_END,
    };
    const uint32_t rx[] = {
        (2 << 9) | BIT(8) | 12, base + 0x10, dest, 28, 0, DMA_END,
    };
    QTestState *qts = qtest_init("-M artinchip-d133cbv-nor");

    qtest_writel(qts, CMU_DMA, 0x3000);
    qtest_writel(qts, 0x18020230, 1);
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
        qtest_writel(qts, source + sample * 4, 0x12345670 + sample);
    }
    for (unsigned word = 0; word < ARRAY_SIZE(tx); word++) {
        qtest_writel(qts, desc + word * 4, tx[word]);
        qtest_writel(qts, desc + 0x20 + word * 4, rx[word]);
    }
    qtest_writel(qts, DMA_MODE, BIT(3));
    qtest_writel(qts, DMA_TASK, desc);
    qtest_writel(qts, DMA_ENABLE, 1);
    qtest_writel(qts, DMA_MODE + 0x40, BIT(2));
    qtest_writel(qts, DMA_TASK + 0x40, desc + 0x20);
    qtest_writel(qts, DMA_ENABLE + 0x40, 1);
    qtest_writel(qts, base + 0x1c, 0x89);
    qtest_writel(qts, gate, clocks & ~BIT(8));
    qtest_writel(qts, base, 0x6011f);
    qtest_clock_step(qts, 1000000);
    g_assert_cmpuint(qtest_readl(qts, base + 0x2c), ==, 0);
    qtest_writel(qts, gate, clocks);
    qtest_clock_step(qts, 10000000);
    g_assert_cmpuint(qtest_readl(qts, base + 0x2c), ==, 8);
    for (unsigned sample = 0; sample < 7; sample++) {
        g_assert_cmphex(qtest_readl(qts, dest + sample * 4), ==,
                        0x12345670 + sample);
    }
    g_assert_cmphex(qtest_readl(qts, base + 0x10), ==, 0x12345677);
    g_assert_cmpuint(qtest_readb(qts, ip), ==, 1);
    qtest_writel(qts, gate, clocks & ~BIT(13));
    qtest_writel(qts, gate, clocks);
    g_assert_cmphex(qtest_readl(qts, base), ==, 0x60000);
    g_assert_cmpuint(qtest_readb(qts, ip), ==, 0);
    qtest_quit(qts);
}

static void test_dma_fill(void)
{
    const uint32_t desc = PSRAM_BASE + 0x100;
    const uint32_t destination = PSRAM_BASE + 0x200;
    QTestState *qts = qtest_init("-M artinchip-d133cbv-nor");

    qtest_writel(qts, CMU_DMA, 0x3000);
    qtest_writel(qts, DMA_INT_ENABLE, BIT(2));
    qtest_writel(qts, desc, 0x04c004c0);
    qtest_writel(qts, desc + 4, destination);
    qtest_writel(qts, desc + 8, destination);
    qtest_writel(qts, desc + 12, 8);
    qtest_writel(qts, desc + 16, 0);
    qtest_writel(qts, desc + 20, DMA_END);
    qtest_writel(qts, DMA_ENABLE + 0x34, 0x193a5b7c);
    qtest_writel(qts, DMA_ENABLE + 4, BIT(4));
    qtest_writel(qts, DMA_TASK, desc);
    qtest_writel(qts, DMA_ENABLE, 1);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, destination), ==, 0x193a5b7c);
    g_assert_cmphex(qtest_readl(qts, destination + 4), ==, 0x193a5b7c);
    g_assert_cmphex(qtest_readb(qts, CLIC_DMA_IP), ==, 1);
    qtest_writel(qts, DMA_INT_STATUS, 7);
    g_assert_cmphex(qtest_readb(qts, CLIC_DMA_IP), ==, 0);
    qtest_quit(qts);
}

static void test_psadc_channel_dma(gconstpointer opaque)
{
    bool epwm_trigger = GPOINTER_TO_UINT(opaque);
    const uint32_t epwm = 0x18200000;
    const uint32_t pwmcs = 0x1820f000;
    const uint32_t descriptor = PSRAM_BASE + 0x100;
    const uint32_t destination = PSRAM_BASE + 0x200;
    const uint32_t nodes[] = { 0x96, 0x39 };
    const uint32_t expected[][2] = { { 0x6001, 0x9fff }, { 0x9456, 0x3537 } };
    const uint32_t fifo_data[] = { PSADC_FDR1, PSADC_FDR2 };
    QTestState *qts = qtest_init("-M artinchip-d133cbv-nor "
                                "-global artinchip-psadc-v10.sample-code=1335");

    qtest_qmp_assert_success(qts, "{'execute':'qom-set','arguments':{"
        "'path':'/machine/soc/psadc','property':'channel6-sample-code',"
        "'value':1}}");
    qtest_qmp_assert_success(qts, "{'execute':'qom-set','arguments':{"
        "'path':'/machine/soc/psadc','property':'channel9-sample-code',"
        "'value':4095}}");
    qobject_unref(qtest_qmp_assert_failure_ref(qts,
        "{'execute':'qom-set','arguments':{"
        "'path':'/machine/soc/psadc','property':'channel9-sample-code',"
        "'value':4096}}"));
    qtest_writel(qts, CMU_DMA, 0x3000);
    qtest_writel(qts, CMU_PSADC, 0x3100);
    qtest_writel(qts, DMA_INT_ENABLE, BIT(2));
    if (epwm_trigger) {
        qtest_writel(qts, 0x18020004, 0x80151800);
        qtest_writel(qts, 0x18020240, 5);
        qtest_writel(qts, 0x18020814, 0x3100);
        qtest_writel(qts, epwm, 1999);
        qtest_writel(qts, epwm + 0x0c, 0);
        qtest_writel(qts, pwmcs + 0x20, 1);
    }

    for (unsigned queue = 0; queue < ARRAY_SIZE(nodes); queue++) {
        uint32_t fifo_control = PSADC_FCR1 + 4 * queue;
        uint32_t interrupt = BIT(4 * queue);

        if (queue) {
            qtest_qmp_assert_success(qts, "{'execute':'qom-set','arguments':{"
                "'path':'/machine/soc/psadc','property':'channel9-sample-code',"
                "'value':1110}}");
        }
        qtest_writel(qts, PSADC_NODE1 + 4 * queue, nodes[queue]);
        qtest_writel(qts, PSADC_TCR, 1U << (4 * queue));
        qtest_writel(qts, fifo_control, 0x104);
        qtest_writel(qts, descriptor, 0x04010500 | (4 + queue));
        qtest_writel(qts, descriptor + 4, fifo_data[queue]);
        qtest_writel(qts, descriptor + 8, destination);
        qtest_writel(qts, descriptor + 12, 8);
        qtest_writel(qts, descriptor + 16, 0);
        qtest_writel(qts, descriptor + 20, DMA_END);
        qtest_writel(qts, DMA_MODE, BIT(2));
        qtest_writel(qts, DMA_TASK, descriptor);
        qtest_writel(qts, DMA_ENABLE, 1);
        qtest_clock_step(qts, 2000);
        g_assert_cmpuint(qtest_readl(qts, DMA_LEFT), ==, 8);
        qtest_writel(qts, PSADC_MCR, 0x2f01 | BIT(18 + 8 * queue) |
                     BIT((epwm_trigger ? 20 : 22) + 8 * queue));
        if (epwm_trigger) {
            unsigned shift = 8 + 4 * queue;

            qtest_writel(qts, epwm + 0x58, 9 << shift);
            qtest_writel(qts, epwm + 0x5c, 1 << shift);
            qtest_writel(qts, pwmcs + 0x14, 1);
            for (unsigned tick = 0; tick < 200 &&
                 !qtest_readl(qts, epwm + 0x60); tick++) {
                qtest_clock_step(qts, 100);
            }
            g_assert_cmphex(qtest_readl(qts, epwm + 0x60), ==, BIT(2 + queue));
            qtest_writel(qts, pwmcs + 0x14, 0);
            qtest_writel(qts, epwm + 0x64, BIT(2 + queue));
        }
        qtest_clock_step(qts, 12000);
        g_assert_cmphex(qtest_readl(qts, destination), ==, expected[queue][0]);
        g_assert_cmphex(qtest_readl(qts, destination + 4), ==,
                        expected[queue][1]);
        g_assert_cmpuint(qtest_readl(qts, DMA_LEFT), ==, 0);
        g_assert_cmphex(qtest_readl(qts, fifo_control), ==, 0x104);
        g_assert_cmphex(qtest_readb(qts, CLIC_PSADC_IP), ==, 1);
        g_assert_cmphex(qtest_readb(qts, CLIC_DMA_IP), ==, 1);
        qtest_writel(qts, PSADC_MSR, interrupt);
        qtest_writel(qts, DMA_INT_STATUS, 7);
        g_assert_cmphex(qtest_readb(qts, CLIC_PSADC_IP), ==, 0);
        g_assert_cmphex(qtest_readb(qts, CLIC_DMA_IP), ==, 0);
        qtest_writel(qts, DMA_ENABLE, 0);
    }
    qtest_quit(qts);
}

#ifndef _WIN32
static void test_uart1_backend(void)
{
    const uint32_t uart = UART0_BASE + UART_STRIDE;
    const uint32_t uart_ip = CLIC_UART0_IP + 4;
    const uint8_t input = 0xa5;
    uint8_t output;
    int sockets[2];
    GPollFD ready;
    QTestState *qts;
    uint8_t pending = 0;

    g_assert_cmpint(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), ==, 0);
    qts = qtest_initf("-M artinchip-d133cbv-nor -serial none "
                      "-chardev socket,id=uart1,fd=%d -serial chardev:uart1",
                      sockets[1]);
    close(sockets[1]);
    ready = (GPollFD) { .fd = sockets[0], .events = G_IO_IN };

    qtest_writel(qts, uart, 0x5a);
    g_assert_cmpint(g_poll(&ready, 1, 1000), ==, 1);
    g_assert_cmpint(recv(sockets[0], &output, sizeof(output), 0), ==, 1);
    g_assert_cmphex(output, ==, 0x5a);

    qtest_writel(qts, uart + UART_IER, BIT(0));
    g_assert_cmpint(send(sockets[0], &input, sizeof(input), 0), ==, 1);
    for (unsigned attempt = 0; attempt < 1000; attempt++) {
        pending = qtest_readb(qts, uart_ip);
        if (pending) {
            break;
        }
    }
    g_assert_cmphex(pending, ==, 1);
    g_assert_cmphex(qtest_readl(qts, uart), ==, input);
    g_assert_cmphex(qtest_readb(qts, uart_ip), ==, 0);
    qtest_quit(qts);
    close(sockets[0]);
}
#endif

static void test_gtc_gate(void)
{
    QTestState *qts = qtest_init("-M artinchip-demo88-nand");

    qtest_writel(qts, CMU_GTC, 0x3100);
    qtest_writel(qts, GTC_CONTROL, 1);
    qtest_clock_step(qts, 1000000);
    g_assert_cmpuint(qtest_readl(qts, GTC_COUNT_LO), ==, 4000);
    qtest_writel(qts, CMU_GTC, 0x2000);
    qtest_clock_step(qts, 1000000);
    g_assert_cmpuint(qtest_readl(qts, GTC_COUNT_LO), ==, 4000);
    qtest_writel(qts, CMU_GTC, 0);
    g_assert_cmpuint(qtest_readl(qts, GTC_COUNT_LO), ==, 0);
    qtest_quit(qts);
}

static void test_syscfg_and_sram(void)
{
    QTestState *qts = qtest_init("-M artinchip-demo88-nand");

    qtest_writel(qts, SRAM_LAST_WORD, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, SRAM_LAST_WORD), ==, 0x12345678);
    qtest_writel(qts, CMU_SYSCFG, 0x3000);
    qtest_writel(qts, SYSCFG_USB_REXT, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, SYSCFG_USB_REXT), ==, 0x1ff);
    qtest_writel(qts, CMU_SYSCFG, 0x1000);
    qtest_writel(qts, CMU_SYSCFG, 0x3000);
    g_assert_cmphex(qtest_readl(qts, SYSCFG_USB_REXT), ==, 0);
    qtest_quit(qts);
}

static void test_ce_aes(void)
{
    const uint32_t desc = 0x3013f000;
    const uint32_t key_addr = desc + 0x100;
    const uint32_t src = desc + 0x200;
    const uint32_t dst = desc + 0x300;
    const uint32_t gates = BIT(13) | BIT(12);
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
    const uint32_t task[16] = {
        [0] = cpu_to_le32(BIT(20)),
        [1] = cpu_to_le32(key_addr),
        [9] = cpu_to_le32(3),
        [10] = cpu_to_le32(sizeof(plain)),
        [11] = cpu_to_le32(src),
        [12] = cpu_to_le32(sizeof(plain)),
        [13] = cpu_to_le32(dst),
        [14] = cpu_to_le32(sizeof(cipher)),
    };
    uint8_t actual[sizeof(cipher)];
    QTestState *qts = qtest_init("-M artinchip-d133cbv-nor");

    qtest_writel(qts, CMU_CE, gates & ~BIT(12));
    qtest_writel(qts, CE_IRQ_ENABLE, 1);
    qtest_writel(qts, CMU_CE, gates);
    g_assert_cmphex(qtest_readl(qts, CE_IRQ_ENABLE), ==, 0);
    qtest_memwrite(qts, key_addr, key, sizeof(key));
    qtest_memwrite(qts, src, plain, sizeof(plain));
    qtest_memwrite(qts, desc, task, sizeof(task));
    qtest_writel(qts, CE_IRQ_ENABLE, 1);
    qtest_writel(qts, CE_TASK_ADDRESS, desc);
    qtest_writel(qts, CE_TASK_CONTROL, BIT(31));
    g_assert_cmphex(qtest_readl(qts, CE_TASK_ERROR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CE_IRQ_STATUS), ==, 1);
    qtest_memread(qts, dst, actual, sizeof(actual));
    g_assert_cmpmem(actual, sizeof(actual), cipher, sizeof(cipher));
    g_assert_cmphex(qtest_readb(qts, CLIC_CE_IP), ==, 1);
    qtest_writel(qts, CE_IRQ_STATUS, 1);
    g_assert_cmphex(qtest_readl(qts, CE_IRQ_STATUS), ==, 0);
    g_assert_cmphex(qtest_readb(qts, CLIC_CE_IP), ==, 0);

    qtest_writel(qts, CE_TASK_CONTROL, BIT(31));
    g_assert_cmphex(qtest_readb(qts, CLIC_CE_IP), ==, 1);
    qtest_writel(qts, CMU_CE, gates & ~BIT(13));
    qtest_writel(qts, CMU_CE, gates);
    g_assert_cmphex(qtest_readl(qts, CE_IRQ_ENABLE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CE_IRQ_STATUS), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CE_TASK_ADDRESS), ==, 0);
    g_assert_cmphex(qtest_readb(qts, CLIC_CE_IP), ==, 0);
    qtest_quit(qts);
}

static void test_xspi_psram(void)
{
    const uint32_t module_reset_n = BIT(13);
    const uint32_t module_enable = BIT(12) | BIT(8) | module_reset_n;
    const uint32_t opi_control = 0x1169;
    const uint32_t read_mode_reg = 0x47404f18;
    const uint32_t write_mode_reg = 0x47c04f18;
    const uint32_t write_two_bytes = 0x43005301;
    const uint32_t normal_read = 0x43035703;
    const uint32_t ram_data = 0xd133cb88;
    QTestState *qts = qtest_init("-M artinchip-d133cbv-nor,boot-nor=on,"
                                 "run-pbp=on -nic none");

    qtest_writel(qts, PSRAM_BASE, ram_data);
    g_assert_cmphex(qtest_readl(qts, PSRAM_BASE), ==, 0);
    qtest_writel(qts, CMU_XSPI, module_enable);
    qtest_writel(qts, XSPI_CTL, opi_control);
    qtest_writel(qts, XSPI_ADDR, 1);
    qtest_writel(qts, XSPI_LUT, read_mode_reg);
    qtest_writel(qts, XSPI_LUT + 4, normal_read);
    qtest_writel(qts, XSPI_IRQ_ENABLE, XSPI_DONE | XSPI_LUT_ERROR);
    qtest_writel(qts, CMU_XSPI, BIT(12) | module_reset_n);
    qtest_writel(qts, XSPI_START, 0);
    g_assert_cmphex(qtest_readl(qts, XSPI_FIFO_STATUS), ==, 0);
    qtest_writel(qts, CMU_XSPI, module_enable);
    qtest_writel(qts, XSPI_START, 0);
    g_assert_cmphex(qtest_readl(qts, XSPI_FIFO_STATUS) & 0xff, ==, 4);
    g_assert_cmphex(qtest_readl(qts, XSPI_RX), ==, 0xc98dc98d);
    g_assert_cmphex(qtest_readl(qts, XSPI_FIFO_STATUS) & 0xff, ==, 0);
    g_assert_cmphex(qtest_readl(qts, XSPI_IRQ_STATUS) & XSPI_DONE, ==,
                    XSPI_DONE);
    g_assert_cmphex(qtest_readb(qts, CLIC_XSPI_IP), ==, 1);
    qtest_writel(qts, XSPI_IRQ_STATUS, XSPI_DONE);
    g_assert_cmphex(qtest_readl(qts, XSPI_IRQ_STATUS) & XSPI_DONE, ==, 0);
    g_assert_cmphex(qtest_readb(qts, CLIC_XSPI_IP), ==, 0);

    qtest_writel(qts, XSPI_LUT, 0xfc000000);
    qtest_writel(qts, XSPI_START, 0);
    g_assert_cmphex(qtest_readl(qts, XSPI_IRQ_STATUS) & XSPI_LUT_ERROR, ==,
                    XSPI_LUT_ERROR);
    g_assert_cmphex(qtest_readb(qts, CLIC_XSPI_IP), ==, 1);
    qtest_writel(qts, XSPI_IRQ_STATUS, XSPI_LUT_ERROR);
    g_assert_cmphex(qtest_readl(qts, XSPI_IRQ_STATUS) & XSPI_LUT_ERROR, ==, 0);
    g_assert_cmphex(qtest_readb(qts, CLIC_XSPI_IP), ==, 0);

    qtest_writel(qts, XSPI_ADDR, 0);
    qtest_writel(qts, XSPI_LUT, write_mode_reg);
    qtest_writel(qts, XSPI_LUT + 4, write_two_bytes);
    qtest_writel(qts, XSPI_START, 0);
    g_assert_cmphex(qtest_readl(qts, XSPI_IRQ_STATUS) & XSPI_TX_UNDERFLOW, ==,
                    XSPI_TX_UNDERFLOW);
    g_assert_cmphex(qtest_readb(qts, CLIC_XSPI_IP), ==, 0);
    qtest_writel(qts, XSPI_IRQ_STATUS, XSPI_TX_UNDERFLOW);
    qtest_writew(qts, XSPI_TX, 0x19);
    qtest_writel(qts, XSPI_START, 0);
    qtest_writel(qts, XSPI_LUT, read_mode_reg);
    qtest_writel(qts, XSPI_LUT + 4, 0x43045701);
    qtest_writel(qts, XSPI_START, 0);
    g_assert_cmphex(qtest_readw(qts, XSPI_RX), ==, 0x19);
    g_assert_cmphex(qtest_readl(qts, XSPI_IRQ_STATUS) & XSPI_TX_UNDERFLOW,
                    ==, 0);

    qtest_writel(qts, XSPI_LUT, 0x47804f18);
    qtest_writel(qts, XSPI_LUT + 4, 0x43025301);
    qtest_writel(qts, XSPI_LUT + 0x40, 0x47004f18);
    qtest_writel(qts, XSPI_LUT + 0x44, 0x43065702);
    qtest_writel(qts, XSPI_CTL, opi_control | BIT(2));
    g_assert_cmphex(qtest_readl(qts, PSRAM_BASE), ==, 0);
    qtest_writel(qts, XSPI_LUT_UPDATE, 1);
    qtest_writel(qts, XSPI_LUT_LOCK, 1);
    qtest_writel(qts, XSPI_LUT, 0);
    g_assert_cmphex(qtest_readl(qts, XSPI_LUT), ==, 0x47804f18);
    g_assert_cmphex(qtest_readl(qts, PSRAM_BASE), ==, 0);
    qtest_writel(qts, PSRAM_BASE, ram_data);
    g_assert_cmphex(qtest_readl(qts, PSRAM_BASE), ==, ram_data);

    qtest_writel(qts, CMU_XSPI, module_reset_n);
    g_assert_cmphex(qtest_readl(qts, PSRAM_BASE), ==, 0);
    qtest_writel(qts, CMU_XSPI, module_enable);
    g_assert_cmphex(qtest_readl(qts, PSRAM_BASE), ==, ram_data);

    qtest_writel(qts, CMU_XSPI, module_enable & ~module_reset_n);
    qtest_writel(qts, CMU_XSPI, module_enable);
    g_assert_cmphex(qtest_readl(qts, XSPI_CTL), ==, 0);
    g_assert_cmphex(qtest_readl(qts, XSPI_LUT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, XSPI_IRQ_STATUS), ==, 0);
    g_assert_cmphex(qtest_readl(qts, PSRAM_BASE), ==, 0);
    qtest_quit(qts);
}

static void test_nand_route(void)
{
    g_autofree char *path = NULL;
    int fd = g_file_open_tmp("qemu-demo88-nand-XXXXXX", &path, NULL);
    QTestState *qts;

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, NAND_IMAGE_SIZE), ==, 0);
    close(fd);
    qts = qtest_initf("-M artinchip-demo88-nand "
                      "-drive if=none,format=raw,id=nand,file=%s "
                      "-device w25n01gv,bus=qspi0,drive=nand", path);
    qtest_writel(qts, CMU_QSPI0, 0x3100);
    qtest_writel(qts, QSPI_CFG, 0x83);
    qtest_writel(qts, QSPI_ICR, QSPI_DONE);
    qtest_writel(qts, QSPI_TBC, 5);
    qtest_writel(qts, QSPI_TWC, 2);
    qtest_writel(qts, QSPI_TCFG, 0x80000104);
    qtest_writew(qts, QSPI_TXD, 0x009f);
    g_assert_cmphex(qtest_readw(qts, QSPI_RXD), ==, 0xaaef);
    g_assert_cmphex(qtest_readb(qts, QSPI_RXD), ==, 0x21);
    g_assert_cmphex(qtest_readb(qts, CLIC_QSPI0_IP), ==, 1);
    qtest_writel(qts, QSPI_ISTS, QSPI_DONE);
    g_assert_cmphex(qtest_readb(qts, CLIC_QSPI0_IP), ==, 0);
    qtest_quit(qts);
    unlink(path);
}

static void qspi_pio_command(QTestState *qts, uint32_t bytes, unsigned length)
{
    qtest_writel(qts, QSPI_CFG, 0x83);
    qtest_writel(qts, QSPI_TBC, length);
    qtest_writel(qts, QSPI_TWC, length);
    qtest_writel(qts, QSPI_TCFG, 0x80000104);
    for (unsigned index = 0; index < length; index++) {
        qtest_writeb(qts, QSPI_TXD, bytes >> (8 * index));
    }
    qtest_writel(qts, QSPI_ISTS, QSPI_DONE);
}

static void test_nand_bit_mode(void)
{
    const uint32_t auto_cs = 3 | QSPI_BMTC_CS_LOW;
    const uint32_t manual_cs = 2 | QSPI_BMTC_CS_LOW | QSPI_BMTC_CS_SW;
    const uint32_t complete = QSPI_BMTC_START | QSPI_BMTC_DONE;
    g_autofree char *path = NULL;
    int fd = g_file_open_tmp("qemu-demo88-bit-mode-XXXXXX", &path, NULL);
    QTestState *qts;

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, NAND_IMAGE_SIZE), ==, 0);
    close(fd);
    qts = qtest_initf("-M artinchip-demo88-nand "
                      "-drive if=none,format=raw,id=nand,file=%s "
                      "-device w25n01gv,bus=qspi0,drive=nand", path);
    qtest_writel(qts, CMU_QSPI0, 0x3100);
    qtest_writel(qts, QSPI_CFG, 0x83);
    qtest_writel(qts, QSPI_BMCLK, 12);
    g_assert_cmphex(qtest_readl(qts, QSPI_BMCLK), ==, 12);
    qtest_writel(qts, QSPI_BMTXD, 0x009f);
    qtest_writel(qts, QSPI_BMTC,
                 auto_cs | (16 << 8) | (24 << 16) | QSPI_BMTC_START);
    g_assert_cmphex(qtest_readl(qts, QSPI_BMTC) & complete, ==, QSPI_BMTC_DONE);
    g_assert_cmphex(qtest_readl(qts, QSPI_BMRXD), ==, 0x21aaef);

    qtest_writel(qts, QSPI_BMTC,
                 manual_cs | QSPI_BMTC_CS_LEVEL | QSPI_BMTC_DONE);
    g_assert_cmphex(qtest_readl(qts, QSPI_BMTC) & complete, ==, 0);
    qtest_writel(qts, QSPI_BMTC, manual_cs);
    qtest_writel(qts, QSPI_BMTC, manual_cs | (16 << 8) | QSPI_BMTC_START);
    g_assert_cmphex(qtest_readl(qts, QSPI_BMTC) & complete, ==, QSPI_BMTC_DONE);
    qtest_writel(qts, QSPI_BMTC, manual_cs | QSPI_BMTC_DONE);
    qtest_writel(qts, QSPI_BMTC, manual_cs | (24 << 16) | QSPI_BMTC_START);
    g_assert_cmphex(qtest_readl(qts, QSPI_BMTC) & complete, ==, QSPI_BMTC_DONE);
    g_assert_cmphex(qtest_readl(qts, QSPI_BMRXD), ==, 0x21aaef);
    qtest_writel(qts, QSPI_BMTC,
                 manual_cs | QSPI_BMTC_CS_LEVEL | QSPI_BMTC_DONE);

    qtest_writel(qts, QSPI_BMTC, auto_cs | (7 << 8) | QSPI_BMTC_START);
    g_assert_cmphex(qtest_readl(qts, QSPI_BMTC) & complete, ==, 0);
    qtest_writel(qts, QSPI_CFG, BIT(31));
    g_assert_cmphex(qtest_readl(qts, QSPI_BMTC), ==, 0xa0);
    g_assert_cmphex(qtest_readl(qts, QSPI_BMRXD), ==, 0);
    qtest_quit(qts);
    unlink(path);
}

static void qspi_idma_complete(QTestState *qts, uint32_t expected)
{
    const uint32_t mask = QSPI_DONE | QSPI_IDMA_ERROR |
                          QSPI_IDMA_RX_DONE | QSPI_IDMA_TX_DONE;

    g_assert_cmphex(qtest_readl(qts, QSPI_ISTS) & mask, ==, expected);
    g_assert_cmphex(qtest_readb(qts, CLIC_QSPI0_IP), ==, 1);
    qtest_writel(qts, QSPI_ISTS, expected);
    g_assert_cmphex(qtest_readb(qts, CLIC_QSPI0_IP), ==, 0);
}

static void test_nor_xip(void)
{
    const uint32_t offset = 0x2000;
    const uint32_t high_offset = 0x1002000;
    const uint8_t low_data[] = { 0xc3, 0x92, 0x7e, 0x18, 0x49 };
    const uint8_t high_data[] = { 0x9d, 0xa7, 0x82, 0x60, 0xcd };
    uint8_t result[sizeof(low_data)];
    g_autofree char *path = NULL;
    int fd = g_file_open_tmp("qemu-d133cbv-xip-XXXXXX", &path, NULL);
    QTestState *qts;

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, 32 * MiB), ==, 0);
    g_assert_cmpint(pwrite(fd, low_data, sizeof(low_data), offset), ==,
                    sizeof(low_data));
    g_assert_cmpint(pwrite(fd, high_data, sizeof(high_data), high_offset), ==,
                    sizeof(high_data));
    close(fd);

    qts = qtest_initf("-M artinchip-d133cbv-nor "
                      "-drive if=none,format=raw,id=nor,file=%s "
                      "-device w25q256,bus=qspi0,drive=nor", path);
    qtest_writel(qts, CMU_QSPI0, 0x3100);
    g_assert_cmphex(qtest_readl(qts, QSPI_BTR), ==, 0x77304010);
    g_assert_cmphex(qtest_readl(qts, QSPI_RCM), ==, 0xeb20a000);
    g_assert_cmphex(qtest_readl(qts, QSPI_WRAP_LEN), ==, 0x03020100);
    qtest_writel(qts, QSPI_TCFG, BIT(2));
    qtest_writel(qts, QSPI_CFG, 0x83);
    g_assert_cmphex(qtest_readl(qts, FLASH_XIP_BASE + offset), ==, 0);

    qtest_writel(qts, QSPI_CFG, 0x83 | QSPI_XIP_ENABLED);
    qtest_writel(qts, QSPI_RCM, 0x03000000);
    g_assert_cmphex(qtest_readl(qts, FLASH_XIP_BASE + offset), ==, 0x187e92c3);
    g_assert_cmphex(qtest_readb(qts, FLASH_XIP_BASE + offset + 4), ==, 0x49);
    g_assert_cmphex(qtest_readw(qts, FLASH_XIP_BASE + offset + 1), ==, 0x7e92);
    qtest_writel(qts, FLASH_XIP_BASE + offset, 0);
    g_assert_cmphex(qtest_readl(qts, FLASH_XIP_BASE + offset), ==, 0x187e92c3);

    qtest_writel(qts, QSPI_RCM, 0xeb22a000);
    qtest_memread(qts, FLASH_XIP_BASE + offset, result, sizeof(result));
    g_assert_cmpmem(result, sizeof(result), low_data, sizeof(low_data));
    qtest_writel(qts, QSPI_RCM, 0x13040000);
    qtest_memread(qts, FLASH_XIP_BASE + high_offset, result, sizeof(result));
    g_assert_cmpmem(result, sizeof(result), high_data, sizeof(high_data));

    qtest_writel(qts, QSPI_CFG, 0x83);
    qspi_pio_command(qts, 0x06, 1);
    qtest_writel(qts, QSPI_TBC, 5);
    qtest_writel(qts, QSPI_TWC, 5);
    qtest_writel(qts, QSPI_TCFG, 0x80000104);
    qtest_writel(qts, QSPI_TXD, 0x00200002);
    qtest_writeb(qts, QSPI_TXD, 0x81);
    qtest_writel(qts, QSPI_RCM, 0x03000000);
    qtest_writel(qts, QSPI_CFG, 0x83 | QSPI_XIP_ENABLED);
    g_assert_cmphex(qtest_readl(qts, FLASH_XIP_BASE + offset), ==, 0x187e9281);

    qtest_writel(qts, CMU_QSPI0, 0);
    g_assert_cmphex(qtest_readl(qts, FLASH_XIP_BASE + offset), ==, 0);
    qtest_writel(qts, CMU_QSPI0, 0x3100);
    g_assert_cmphex(qtest_readl(qts, FLASH_XIP_BASE + offset), ==, 0);
    g_assert_cmphex(qtest_readl(qts, QSPI_RCM), ==, 0xeb20a000);
    qtest_quit(qts);
    unlink(path);
}

static void test_nand_idma(void)
{
    const uint32_t tx = PSRAM_BASE + 0x100;
    const uint32_t rx = PSRAM_BASE + 0x200;
    const uint8_t read_cache[] = { 0x03, 0, 0, 0 };
    uint8_t page[2048 + 64];
    uint8_t program[3 + 160] = { 0x02, 0, 0 };
    uint8_t result[160];
    g_autofree char *path = NULL;
    int fd = g_file_open_tmp("qemu-d13x-idma-XXXXXX", &path, NULL);
    QTestState *qts;

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, NAND_IMAGE_SIZE), ==, 0);
    memset(page, 0xff, sizeof(page));
    g_assert_cmpint(write(fd, page, sizeof(page)), ==, sizeof(page));
    close(fd);
    qts = qtest_initf("-M artinchip-demo88-nand "
                      "-drive if=none,format=raw,id=nand,file=%s "
                      "-device w25n01gv,bus=qspi0,drive=nand", path);
    qtest_writel(qts, CMU_QSPI0, 0x3100);
    qspi_pio_command(qts, 0x00a01f, 3);
    qspi_pio_command(qts, 0x06, 1);

    for (unsigned index = 0; index < sizeof(result); index++) {
        program[3 + index] = index * 31 + 7;
    }
    qtest_memwrite(qts, tx, program, sizeof(program));
    qtest_writel(qts, QSPI_ICR, QSPI_IDMA_TX_DONE);
    qtest_writel(qts, QSPI_CFG, 0x93);
    qtest_writel(qts, QSPI_IDMA_BCFG, 0x0a04);
    qtest_writel(qts, QSPI_IDMA_TXLEN, sizeof(program));
    qtest_writel(qts, QSPI_IDMA_TXADDR, tx);
    qtest_writel(qts, QSPI_TBC, sizeof(program));
    qtest_writel(qts, QSPI_TWC, sizeof(program));
    qtest_writel(qts, QSPI_TCFG, 0x80000104);
    g_assert_cmphex(qtest_readb(qts, CLIC_QSPI0_IP), ==, 0);
    qtest_clock_step(qts, SCALE_US);
    qspi_idma_complete(qts, QSPI_DONE | QSPI_IDMA_TX_DONE);
    g_assert_cmpuint(qtest_readl(qts, QSPI_IDMA_TXLEN), ==, 0);

    qspi_pio_command(qts, 0x10, 4);
    qtest_clock_step(qts, SCALE_MS);
    qspi_pio_command(qts, 0x13, 4);
    qtest_clock_step(qts, SCALE_MS);

    qtest_memwrite(qts, tx, read_cache, sizeof(read_cache));
    qtest_writel(qts, QSPI_CFG, 0x9b);
    qtest_writel(qts, QSPI_ICR, QSPI_IDMA_RX_DONE | QSPI_IDMA_ERROR);
    qtest_writel(qts, QSPI_IDMA_TXLEN, sizeof(read_cache));
    qtest_writel(qts, QSPI_IDMA_RXLEN, sizeof(result));
    qtest_writel(qts, QSPI_IDMA_TXADDR, tx);
    qtest_writel(qts, QSPI_IDMA_RXADDR, rx);
    qtest_writel(qts, QSPI_TBC, sizeof(read_cache) + sizeof(result));
    qtest_writel(qts, QSPI_TWC, sizeof(read_cache));
    qtest_writel(qts, QSPI_TCFG, 0x80000104);
    g_assert_cmphex(qtest_readb(qts, CLIC_QSPI0_IP), ==, 0);
    qtest_clock_step(qts, SCALE_US);
    qspi_idma_complete(qts, QSPI_DONE | QSPI_IDMA_RX_DONE | QSPI_IDMA_TX_DONE);
    qtest_memread(qts, rx, result, sizeof(result));
    g_assert_cmpmem(result, sizeof(result), program + 3, sizeof(result));

    qtest_writel(qts, QSPI_IDMA_TXLEN, sizeof(read_cache));
    qtest_writel(qts, QSPI_IDMA_RXLEN, sizeof(result));
    qtest_writel(qts, QSPI_IDMA_TXADDR, tx);
    qtest_writel(qts, QSPI_IDMA_RXADDR, QSPI_TXD);
    qtest_writel(qts, QSPI_TCFG, 0x80000104);
    qspi_idma_complete(qts, QSPI_IDMA_TX_DONE | QSPI_IDMA_ERROR);
    g_assert_cmphex(qtest_readl(qts, QSPI_TCFG) & BIT(31), ==, 0);
    qtest_writel(qts, CMU_QSPI0, 0);
    qtest_writel(qts, CMU_QSPI0, 0x3100);
    g_assert_cmphex(qtest_readl(qts, QSPI_IDMA_BCFG), ==, 0);
    g_assert_cmphex(qtest_readl(qts, QSPI_CFG), ==, 0x80);
    qtest_quit(qts);
    unlink(path);
}

static void test_qspi_dma(gconstpointer opaque)
{
    const unsigned irq_routes[] = { 44, 45, 42, 43 };
    const unsigned dma_routes[] = { 10, 11, 8, 9 };
    const unsigned index = GPOINTER_TO_UINT(opaque);
    const uint32_t offset = index * 0x10000;
    const uint32_t clock = CMU_QSPI0 + index * 4;
    const uint32_t irq = 0x20801000 + irq_routes[index] * 4;
    const uint32_t descriptor = PSRAM_BASE + 0x100;
    const uint32_t destination = PSRAM_BASE + 0x200;
    const uint8_t jedec[] = { 0xef, 0x40, 0x18 };
    uint8_t result[sizeof(jedec)];
    QTestState *qts = qtest_initf("-M artinchip-d133cbv-nor "
                                 "-device w25q128,bus=qspi%u", index);

    g_assert_cmphex(qtest_readl(qts, QSPI_CFG + offset), ==, 0);
    qtest_writel(qts, clock, 0x3100);
    qtest_writel(qts, CMU_DMA, 0x3000);
    qtest_writel(qts, DMA_INT_ENABLE, BIT(2));
    qtest_writel(qts, descriptor, BIT(16) | BIT(8) | dma_routes[index]);
    qtest_writel(qts, descriptor + 4, QSPI_RXD + offset);
    qtest_writel(qts, descriptor + 8, destination);
    qtest_writel(qts, descriptor + 12, sizeof(jedec));
    qtest_writel(qts, descriptor + 16, 0);
    qtest_writel(qts, descriptor + 20, DMA_END);
    qtest_writel(qts, DMA_MODE, BIT(2));
    qtest_writel(qts, DMA_TASK, descriptor);
    qtest_writel(qts, DMA_ENABLE, 1);
    qtest_clock_step(qts, 1000);
    g_assert_cmpuint(qtest_readl(qts, DMA_LEFT), ==, sizeof(jedec));

    qtest_writel(qts, QSPI_CFG + offset, 0x83);
    qtest_writel(qts, QSPI_ICR + offset, QSPI_DONE);
    qtest_writel(qts, QSPI_FCTL + offset, BIT(8));
    qtest_writel(qts, QSPI_TBC + offset, sizeof(jedec) + 1);
    qtest_writel(qts, QSPI_TWC + offset, 1);
    qtest_writel(qts, QSPI_TCFG + offset, 0x80000104);
    qtest_writeb(qts, QSPI_TXD + offset, 0x9f);
    qtest_clock_step(qts, 1000);
    qtest_memread(qts, destination, result, sizeof(result));
    g_assert_cmpmem(result, sizeof(result), jedec, sizeof(jedec));
    g_assert_cmphex(qtest_readb(qts, irq), ==, 1);
    g_assert_cmphex(qtest_readb(qts, CLIC_DMA_IP), ==, 1);
    qtest_writel(qts, QSPI_ISTS + offset, QSPI_DONE);
    g_assert_cmphex(qtest_readb(qts, irq), ==, 0);
    qtest_writel(qts, clock, 0x1100);
    qtest_writel(qts, clock, 0x3100);
    g_assert_cmphex(qtest_readl(qts, QSPI_CFG + offset), ==, 0x80);
    qtest_quit(qts);
}

static void test_usb_ehci_pending_irq(void)
{
    QTestState *qts = qtest_init("-M artinchip-d133cbv-nor "
                                 "-drive if=none,id=usb,format=raw,file=null-co:// "
                                 "-device usb-storage,bus=usb-bus.0,port=1,drive=usb");

    qtest_writel(qts, CMU_SYSCFG, 0x3000);
    qtest_writel(qts, SYSCFG_USB0_CFG, 0);
    qtest_writel(qts, CMU_USBH0, 0x3000);
    qtest_writel(qts, CMU_USB_PHY0, 0x2100);
    qtest_writel(qts, EHCI_CONFIGFLAG, 1);
    g_assert_cmphex(qtest_readl(qts, EHCI_USBSTS) & EHCI_PORT_CHANGE,
                    ==, EHCI_PORT_CHANGE);
    g_assert_cmphex(qtest_readb(qts, CLIC_USB_EHCI_IP), ==, 0);

    qtest_writel(qts, EHCI_USBINTR, EHCI_PORT_CHANGE);
    g_assert_cmphex(qtest_readb(qts, CLIC_USB_EHCI_IP), ==, 1);
    qtest_writel(qts, EHCI_USBINTR, 0);
    g_assert_cmphex(qtest_readb(qts, CLIC_USB_EHCI_IP), ==, 0);

    qtest_writel(qts, EHCI_USBINTR, EHCI_PORT_CHANGE);
    g_assert_cmphex(qtest_readb(qts, CLIC_USB_EHCI_IP), ==, 1);
    qtest_writel(qts, EHCI_USBSTS, EHCI_PORT_CHANGE);
    g_assert_cmphex(qtest_readb(qts, CLIC_USB_EHCI_IP), ==, 0);
    qtest_quit(qts);
}

static void test_usb_host(void)
{
    QTestState *qts = qtest_init("-M artinchip-demo88-nand");

    g_assert_cmphex(qtest_readb(qts, USB_HOST0_BASE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, UDC_AHB), ==, 0);
    qtest_writel(qts, CMU_USBH0, 0x3000);
    qtest_writel(qts, CMU_USB_PHY0, 0x2100);
    g_assert_cmphex(qtest_readb(qts, USB_HOST0_BASE), ==, 0);
    qtest_writel(qts, CMU_USBD, 0x3000);
    g_assert_cmphex(qtest_readl(qts, UDC_AHB), ==, BIT(2));
    qtest_writel(qts, UDC_IMR, BIT(12));
    g_assert_cmphex(qtest_readl(qts, UDC_IMR), ==, BIT(12));
    qtest_writel(qts, CMU_USBD, 0x1000);
    g_assert_cmphex(qtest_readl(qts, UDC_AHB), ==, 0);
    qtest_writel(qts, CMU_USBD, 0x3000);
    g_assert_cmphex(qtest_readl(qts, UDC_IMR), ==, 0);
    qtest_writel(qts, CMU_SYSCFG, 0x3000);
    g_assert_cmphex(qtest_readl(qts, SYSCFG_USB0_CFG), ==, 1);
    qtest_writel(qts, SYSCFG_USB0_CFG, 0);
    g_assert_cmphex(qtest_readb(qts, USB_HOST0_BASE), ==, 0x10);
    g_assert_cmphex(qtest_readl(qts, OHCI_BASE), ==, 0x10);

    qtest_writel(qts, USB_PHY_MODE, 0xe01);
    g_assert_cmphex(qtest_readl(qts, USB_PHY_MODE), ==, 0xe01);
    qtest_writel(qts, CMU_USB_PHY0, 0x100);
    qtest_writel(qts, CMU_USB_PHY0, 0x2100);
    g_assert_cmphex(qtest_readl(qts, USB_PHY_MODE), ==, 0);

    qtest_writel(qts, OHCI_HCCA, 0x30040000);
    qtest_writel(qts, OHCI_INT_ENABLE, OHCI_INT_MASTER | OHCI_INT_SOF);
    qtest_writel(qts, OHCI_CONTROL, 0x80);
    qtest_clock_step(qts, 1100000);
    g_assert_cmphex(qtest_readl(qts, OHCI_INT_STATUS) & OHCI_INT_SOF,
                    ==, OHCI_INT_SOF);
    g_assert_cmphex(qtest_readb(qts, CLIC_USB_OHCI_IP), ==, 1);
    qtest_writel(qts, OHCI_INT_STATUS, OHCI_INT_SOF);
    g_assert_cmphex(qtest_readb(qts, CLIC_USB_OHCI_IP), ==, 0);

    qtest_writel(qts, CMU_USBH0, 0x1000);
    g_assert_cmphex(qtest_readl(qts, OHCI_BASE), ==, 0);
    qtest_writel(qts, CMU_USBH0, 0x3000);
    g_assert_cmphex(qtest_readl(qts, OHCI_HCCA), ==, 0);
    qtest_writel(qts, SYSCFG_USB0_CFG, 1);
    g_assert_cmphex(qtest_readb(qts, USB_HOST0_BASE), ==, 0);
    qtest_quit(qts);
}

static void test_ge_blend_alpha(void)
{
    const uint32_t source = PSRAM_BASE + 0x1000;
    const uint32_t background = PSRAM_BASE + 0x2000;
    const uint32_t output = PSRAM_BASE + 0x3000;
    const uint32_t size = (1 << 16) | 2;
    const uint32_t blend = (1 << 11) | (3 << 8) | 1;
    const uint32_t expected[] = { 0xa0204060, 0x40306090 };
    QTestState *qts = qtest_init("-M artinchip-d133cbv-nor");

    qtest_writel(qts, CMU_GE, 0x3100);
    qtest_writel(qts, GE_BASE, 3);
    qtest_writel(qts, source, 0x80102030);
    qtest_writel(qts, source + 4, 0x00102030);
    qtest_writel(qts, background, 0x40204060);
    qtest_writel(qts, background + 4, 0x40204060);

    qtest_writel(qts, GE_BASE + 0x010, 1);
    qtest_writel(qts, GE_BASE + 0x014, size);
    qtest_writel(qts, GE_BASE + 0x018, 8);
    qtest_writel(qts, GE_BASE + 0x020, source);
    qtest_writel(qts, GE_BASE + 0x050, 1);
    qtest_writel(qts, GE_BASE + 0x054, size);
    qtest_writel(qts, GE_BASE + 0x058, 8);
    qtest_writel(qts, GE_BASE + 0x060, background);
    qtest_writel(qts, GE_BASE + 0x100, 0);
    qtest_writel(qts, GE_BASE + 0x104, size);
    qtest_writel(qts, GE_BASE + 0x108, 12);
    qtest_writel(qts, GE_BASE + 0x110, output);
    qtest_writel(qts, output + 8, 0xdeadbeef);

    for (unsigned mode = 0; mode < 2; mode++) {
        uint32_t alpha_mask = mode ? 0xff000000 : 0;

        qtest_writel(qts, GE_BASE + 0x090, blend | (mode << 15));
        qtest_writel(qts, GE_BASE + 0x008, 5);
        qtest_clock_step(qts, 10000);
        g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 1);
        g_assert_cmphex(qtest_readb(qts, CLIC_GE_IP), ==, 1);
        for (unsigned col = 0; col < ARRAY_SIZE(expected); col++) {
            g_assert_cmphex(qtest_readl(qts, output + col * 4), ==,
                            expected[col] | alpha_mask);
        }
        g_assert_cmphex(qtest_readl(qts, output + 8), ==, 0xdeadbeef);
        qtest_writel(qts, GE_BASE + 0x004, 1);
        g_assert_cmphex(qtest_readb(qts, CLIC_GE_IP), ==, 0);
    }
    qtest_quit(qts);
}

static void test_ge_bilinear(void)
{
    const uint32_t source = PSRAM_BASE + 0x1000;
    const uint32_t destination = PSRAM_BASE + 0x2000;
    const uint32_t padding = 0xdeadbeef;
    const unsigned stride = 20;
    const uint32_t pixels[] = { 0x20000000, 0x60400000,
                                0xa0008000, 0xe0408040 };
    const struct {
        unsigned width;
        unsigned height;
        uint32_t control;
        uint32_t phase;
        uint32_t result[12];
    } cases[] = {
        { 4, 3, 1, 0, {
            0x20000000, 0x40200000, 0x60400000, 0x60400000,
            0x60004000, 0x80204010, 0xa0404020, 0xa0404020,
            0xa0008000, 0xc0208020, 0xe0408040, 0xe0408040,
        } },
        { 3, 4, BIT(6) | BIT(4) | 1, 0x4000, {
            0xd0308030, 0x90304018, 0x50300000,
            0xb0108010, 0x70104008, 0x30100000,
            0xa0008000, 0x60004000, 0x20000000,
            0xa0008000, 0x60004000, 0x20000000,
        } },
    };
    QTestState *qts = qtest_init("-M artinchip-d133cbv-nor");

    qtest_writel(qts, CMU_GE, 0x3100);
    qtest_writel(qts, GE_BASE, 3);
    for (unsigned index = 0; index < ARRAY_SIZE(pixels); index++) {
        qtest_writel(qts, source + index * 4, pixels[index]);
    }
    qtest_writel(qts, GE_BASE + 0x014, (2 << 16) | 2);
    qtest_writel(qts, GE_BASE + 0x018, 8);
    qtest_writel(qts, GE_BASE + 0x020, source);
    qtest_writel(qts, GE_BASE + 0x100, 0);
    qtest_writel(qts, GE_BASE + 0x108, stride);
    qtest_writel(qts, GE_BASE + 0x110, destination);
    qtest_writel(qts, GE_BASE + 0x200, 1);
    qtest_writel(qts, GE_BASE + 0x210, (2 << 16) | 2);
    qtest_writel(qts, GE_BASE + 0x214, (3 << 16) | 4);
    qtest_writel(qts, GE_BASE + 0x21c, 0x8000);
    qtest_writel(qts, GE_BASE + 0x220, 0);
    qtest_writel(qts, GE_BASE + 0x224, 0x8000);

    for (unsigned index = 0; index < ARRAY_SIZE(cases); index++) {
        unsigned width = cases[index].width;
        unsigned height = cases[index].height;

        for (unsigned offset = 0; offset < stride * height; offset += 4) {
            qtest_writel(qts, destination + offset, padding);
        }
        qtest_writel(qts, GE_BASE + 0x010, cases[index].control);
        qtest_writel(qts, GE_BASE + 0x104, (height << 16) | width);
        qtest_writel(qts, GE_BASE + 0x218, cases[index].phase);
        qtest_writel(qts, GE_BASE + 0x008, 5);
        qtest_clock_step(qts, 10000);
        g_assert_cmphex(qtest_readl(qts, GE_BASE + 0x004), ==, 1);
        g_assert_cmphex(qtest_readb(qts, CLIC_GE_IP), ==, 1);
        for (unsigned row = 0; row < height; row++) {
            uint32_t address = destination + row * stride;

            for (unsigned col = 0; col < stride / 4; col++) {
                uint32_t expected = padding;

                if (col < width) {
                    expected = cases[index].result[row * width + col];
                }
                g_assert_cmphex(qtest_readl(qts, address + col * 4), ==,
                                expected);
            }
        }
        qtest_writel(qts, GE_BASE + 0x004, 1);
        g_assert_cmphex(qtest_readb(qts, CLIC_GE_IP), ==, 0);
    }
    qtest_quit(qts);
}

static void test_graphics_pipeline(void)
{
    QTestState *qts = qtest_init("-M artinchip-demo88-nand");
    uint32_t size = (1 << 16) | 2;

    qtest_writel(qts, CMU_GE, 0x3100);
    qtest_writel(qts, GE_BASE, 1);
    qtest_writel(qts, GE_BASE + 0x010, 5);
    qtest_writel(qts, GE_BASE + 0x01c, 0xffff0000);
    qtest_writel(qts, GE_BASE + 0x100, 14 << 8);
    qtest_writel(qts, GE_BASE + 0x104, size);
    qtest_writel(qts, GE_BASE + 0x108, 4);
    qtest_writel(qts, GE_BASE + 0x110, PSRAM_BASE);
    qtest_writel(qts, GE_BASE + 0x008, 5);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, PSRAM_BASE), ==, 0xf800f800);
    g_assert_cmphex(qtest_readb(qts, CLIC_GE_IP), ==, 1);
    qtest_writel(qts, GE_BASE + 0x004, 1);
    g_assert_cmphex(qtest_readb(qts, CLIC_GE_IP), ==, 0);

    qtest_writel(qts, CMU_DE, 0x3100);
    qtest_writel(qts, CMU_LVDS, 0x3100);
    qtest_writel(qts, LVDS_BASE, 1);
    qtest_writel(qts, DE_BASE + 0x0a0, (14 << 8) | 1);
    qtest_writel(qts, DE_BASE + 0x0a4, size);
    qtest_writel(qts, DE_BASE + 0x0b0, 1);
    qtest_writel(qts, DE_BASE + 0x0c0, size);
    qtest_writel(qts, DE_BASE + 0x0c8, 4);
    qtest_writel(qts, DE_BASE + 0x0cc, PSRAM_BASE);
    qtest_writel(qts, DE_BASE + 0x104, size);
    qtest_writel(qts, DE_BASE + 0x008, 1);
    qtest_writel(qts, DE_BASE + 0x1e0, size);
    qtest_writel(qts, DE_BASE + 0x1d4, 1);
    qtest_writel(qts, DE_BASE + 0x1d0, 1);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, DE_BASE + 0x1d8), ==, 1);
    g_assert_cmphex(qtest_readb(qts, CLIC_DE_IP), ==, 1);
    qtest_writel(qts, DE_BASE + 0x1d8, 1);
    g_assert_cmphex(qtest_readb(qts, CLIC_DE_IP), ==, 0);

#ifdef CONFIG_PIXMAN
    static const char header[] = "P6\n2 1\n255\n";
    static const uint8_t red_pixels[] = { 255, 0, 0, 255, 0, 0 };
    g_autofree char *filename = NULL;
    g_autofree char *image = NULL;
    size_t len;
    int fd = g_file_open_tmp("demo88-display-XXXXXX", &filename, NULL);

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    qtest_qmp_assert_success(qts, "{'execute':'screendump',"
                            "'arguments': {'filename': %s}}", filename);
    g_assert_true(g_file_get_contents(filename, &image, &len, NULL));
    g_assert_cmpint(unlink(filename), ==, 0);
    g_assert_cmpuint(len, >=, sizeof(header) - 1 + sizeof(red_pixels));
    g_assert_cmpmem(image, sizeof(header) - 1, header, sizeof(header) - 1);
    g_assert_cmpmem(image + sizeof(header) - 1, sizeof(red_pixels),
                    red_pixels, sizeof(red_pixels));
#endif

    qtest_quit(qts);
}

static void test_sdmc_routes(void)
{
    QTestState *qts = qtest_init("-M artinchip-demo88-nand");

    for (unsigned index = 0; index < 2; index++) {
        uint32_t cmu = CMU_SDMC0 + index * 4;
        uint32_t base = SDMC0_BASE + index * 0x10000;
        uint32_t ip = CLIC_SDMC0_IP + index * 4;

        qtest_writel(qts, cmu, 0x3100);
        qtest_writel(qts, base + SDMC_CONTROL, 0x17);
        g_assert_cmphex(qtest_readl(qts, base + SDMC_CONTROL), ==, 0x10);
        qtest_writel(qts, base + SDMC_CLOCK, 1);
        qtest_writel(qts, base + SDMC_CMD, BIT(31) | BIT(21));
        qtest_writel(qts, base + SDMC_INT_ENABLE, 0x100);
        qtest_writel(qts, base + SDMC_CMD, 0x80000048);
        g_assert_cmphex(qtest_readl(qts, base + SDMC_INT_RAW), ==, 0x104);
        g_assert_cmphex(qtest_readb(qts, ip), ==, 1);
        qtest_writel(qts, base + SDMC_INT_RAW, 0x104);
        g_assert_cmphex(qtest_readb(qts, ip), ==, 0);

        qtest_writel(qts, cmu, 0x1100);
        qtest_writel(qts, cmu, 0x3100);
        g_assert_cmphex(qtest_readl(qts, base + SDMC_CONTROL), ==, 0);
    }
    qtest_quit(qts);
}

static void test_ve_v30(void)
{
    QTestState *qts = qtest_init("-M artinchip-demo88-nand");

    qtest_writel(qts, CMU_VE, 0x3100);
    qtest_writel(qts, VE_BASE, 1);
    qtest_writel(qts, VE_BASE + 0x008, 1);
    qtest_writel(qts, VE_BASE + 0x00c, 1);
    qtest_writel(qts, VE_BASE + 0x014, 1);
    qtest_writel(qts, VE_JPEG_CONTROL, 0x60);
    g_assert_cmphex(qtest_readl(qts, VE_JPEG_CONTROL), ==, 0x20);
    g_assert_cmphex(qtest_readl(qts, VE_BASE + 0x2010), ==, 0);
    qtest_writel(qts, VE_JPEG_START, 1);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, VE_JPEG_STATUS), ==, VE_JPEG_ERROR);
    g_assert_cmphex(qtest_readb(qts, CLIC_VE_IP), ==, 0);
    qtest_writel(qts, VE_JPEG_IRQ_MASK, VE_JPEG_ERROR);
    g_assert_cmphex(qtest_readb(qts, CLIC_VE_IP), ==, 1);
    qtest_writel(qts, VE_JPEG_STATUS, VE_JPEG_ERROR);
    g_assert_cmphex(qtest_readb(qts, CLIC_VE_IP), ==, 0);
    qtest_writel(qts, CMU_VE, 0x1100);
    qtest_writel(qts, CMU_VE, 0x3100);
    g_assert_cmphex(qtest_readl(qts, VE_JPEG_CONTROL), ==, 0);
    qtest_quit(qts);
}

static void test_ve_png_clip(void)
{
    const uint32_t png = VE_BASE + 0x100;
    const uint32_t output = PSRAM_BASE + 0x1004;
    const uint8_t deflate[] = {
        1, 15, 0, 0xf0, 0xff,
        0, 10, 20, 30, 40,
        2, 1, 2, 3, 4,
        2, 2, 3, 4, 5,
    };
    QTestState *qts = qtest_init("-M artinchip-d133cbv-nor");

    qtest_memwrite(qts, PSRAM_BASE, deflate, sizeof(deflate));
    qtest_memset(qts, output - 4, 0x5a, 28);
    qtest_writel(qts, CMU_VE, 0x3100);
    qtest_writel(qts, VE_BASE, 1);
    qtest_writel(qts, VE_BASE + 0x008, 1);
    qtest_writel(qts, VE_BASE + 0x00c, 1);
    qtest_writel(qts, VE_BASE + 0x018, 1);
    qtest_writel(qts, png, 3);
    qtest_writel(qts, png + 0x10, 1);
    qtest_writel(qts, png + 0x14, (3 << 16) | 4);
    qtest_writel(qts, png + 0x18, 12);
    qtest_writel(qts, png + 0x1c, 2);
    qtest_writel(qts, png + 0x20, PSRAM_BASE);
    qtest_writel(qts, png + 0x24, PSRAM_BASE + sizeof(deflate) - 1);
    qtest_writel(qts, png + 0x2c, sizeof(deflate) * 8);
    qtest_writel(qts, png + 0x30, output);
    qtest_writel(qts, png + 0x60, (1 << 16) | 1);
    qtest_writel(qts, png + 0x64, BIT(31) | (2 << 16) | 2);
    qtest_writel(qts, png + 0x34, output + 19);
    qtest_writel(qts, png + 0x08, 1);
    qtest_writel(qts, png + 0x48, BIT(31) | 3);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, png + 0x04), ==, 2);
    g_assert_cmphex(qtest_readl(qts, output), ==, 0x5a5a5a5a);
    qtest_writel(qts, png + 0x04, 3);

    qtest_writel(qts, png + 0x34, output + 20);
    qtest_writel(qts, png + 0x08, 1);
    qtest_writel(qts, png + 0x48, BIT(31) | 3);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, png + 0x04), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, png + 0x38), ==, 16);
    g_assert_cmphex(qtest_readl(qts, output - 4), ==, 0x5a5a5a5a);
    g_assert_cmphex(qtest_readl(qts, output), ==, 0x161616ff);
    g_assert_cmphex(qtest_readl(qts, output + 4), ==, 0x212121ff);
    g_assert_cmphex(qtest_readl(qts, output + 8), ==, 0x5a5a5a5a);
    g_assert_cmphex(qtest_readl(qts, output + 12), ==, 0x191919ff);
    g_assert_cmphex(qtest_readl(qts, output + 16), ==, 0x252525ff);
    g_assert_cmphex(qtest_readl(qts, output + 20), ==, 0x5a5a5a5a);
    g_assert_cmphex(qtest_readb(qts, CLIC_VE_IP), ==, 1);
    qtest_writel(qts, png + 0x04, 3);
    g_assert_cmphex(qtest_readb(qts, CLIC_VE_IP), ==, 0);
    qtest_quit(qts);
}

static void test_ve_jpeg_rgb(void)
{
    const uint32_t output = PSRAM_BASE + 0x1000;
    const unsigned stride = 48;
    const uint8_t scan[] = { 0x0f, 0xff, 0xd9 };
#ifdef CONFIG_ARTINCHIP_VE_JPEG
    const uint8_t transform_scan[] = { 0x14, 0x03, 0xff, 0xd9 };
    const unsigned transform_stride = 68;
#endif
    QTestState *qts = qtest_init("-M artinchip-demo88-nand");

    qtest_memwrite(qts, PSRAM_BASE, scan, sizeof(scan));
    qtest_memset(qts, output, 0x5a, 8 * stride);
    qtest_writel(qts, CMU_VE, 0x3100);
    qtest_writel(qts, VE_BASE, 1);
    qtest_writel(qts, VE_BASE + 0x008, 1);
    qtest_writel(qts, VE_BASE + 0x00c, 1);
    qtest_writel(qts, VE_BASE + 0x014, 1);
    qtest_writel(qts, VE_BASE + 0x600, (4 << 17) | stride);
    qtest_writel(qts, VE_BASE + 0x604, (8 << 16) | 8);
    qtest_writel(qts, VE_BASE + 0x608, output);
    qtest_writel(qts, VE_BASE + 0x214, (8 << 16) | 8);
    qtest_writel(qts, VE_JPEG_CONTROL, 0x20);
    qtest_writel(qts, VE_BASE + 0x21c, 0x11500);
    qtest_writel(qts, VE_BASE + 0x224, 3);
    for (unsigned index = 0; index < 64; index++) {
        qtest_writel(qts, VE_BASE + 0x22c, 1);
    }
    for (unsigned bank = 0; bank < 3; bank++) {
        qtest_writel(qts, VE_BASE + 0x230, (bank << 10) | 3);
        for (unsigned table = 0; table <= 2; table += 2) {
            qtest_writel(qts, VE_BASE + 0x234, (bank << 10) | (table * 16));
            for (unsigned length = 0; length < 16; length++) {
                unsigned value = bank == 2 ? (length > 1) :
                                 (length > 1 || (bank && !length) ? 0xffff : 0);

                qtest_writel(qts, VE_BASE + 0x238, value);
            }
        }
    }
    qtest_writel(qts, VE_BASE + 0x254, 0x7f05);
    qtest_writel(qts, VE_BASE + 0x384, 1);
    qtest_writel(qts, VE_BASE + 0x39c, PSRAM_BASE);
    qtest_writel(qts, VE_JPEG_IRQ_MASK, 3);
    qtest_writel(qts, VE_JPEG_START, 1);
    qtest_clock_step(qts, 10000);
#ifdef CONFIG_ARTINCHIP_VE_JPEG
    g_assert_cmphex(qtest_readl(qts, VE_JPEG_STATUS), ==, 1);
    for (unsigned row = 0; row < 8; row++) {
        for (unsigned col = 0; col < stride / 4; col++) {
            uint32_t pixel = qtest_readl(qts, output + row * stride + col * 4);

            g_assert_cmphex(pixel, ==, col < 8 ? 0x8080807f : 0x5a5a5a5a);
        }
    }
#else
    g_assert_cmphex(qtest_readl(qts, VE_JPEG_STATUS), ==, VE_JPEG_ERROR);
#endif
    g_assert_cmphex(qtest_readb(qts, CLIC_VE_IP), ==, 1);
    qtest_writel(qts, VE_JPEG_STATUS, 3);
    g_assert_cmphex(qtest_readb(qts, CLIC_VE_IP), ==, 0);
    qtest_writel(qts, VE_BASE + 0x600, (4 << 17) | 28);
    qtest_writel(qts, VE_JPEG_START, 1);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, VE_JPEG_STATUS), ==, VE_JPEG_ERROR);
#ifdef CONFIG_ARTINCHIP_VE_JPEG
    qtest_writel(qts, VE_JPEG_STATUS, 3);
    qtest_memwrite(qts, PSRAM_BASE, transform_scan, sizeof(transform_scan));
    qtest_memset(qts, output, 0x5a, 8 * transform_stride);
    for (unsigned bank = 0; bank < 3; bank++) {
        qtest_writel(qts, VE_BASE + 0x230, (bank << 10) | 3);
        qtest_writel(qts, VE_BASE + 0x234, bank << 10);
        qtest_writel(qts, VE_BASE + 0x238, 0);
        qtest_writel(qts, VE_BASE + 0x238, bank == 2 ? 1 : 2);
    }
    qtest_writel(qts, VE_BASE + 0x230, (3 << 10) | 1);
    qtest_writel(qts, VE_BASE + 0x234, (3 << 10) | 1);
    qtest_writel(qts, VE_BASE + 0x238, 7);
    qtest_writel(qts, VE_BASE + 0x214, (16 << 16) | 8);
    qtest_writel(qts, VE_BASE + 0x24c, BIT(4) | 3);
    qtest_writel(qts, VE_BASE + 0x250, BIT(4) | (1 << 2) | 1);
    qtest_writel(qts, VE_BASE + 0x604, (4 << 16) | 8);
    qtest_writel(qts, VE_BASE + 0x600, (4 << 17) | transform_stride);
    qtest_writel(qts, VE_JPEG_START, 1);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, VE_JPEG_STATUS), ==, 1);
    g_assert_cmphex(qtest_readb(qts, CLIC_VE_IP), ==, 1);
    for (unsigned row = 0; row < 8; row++) {
        uint32_t color = row < 4 ? 0x8080807f : 0x8888887f;

        for (unsigned col = 0; col < transform_stride / 4; col++) {
            uint32_t pixel = qtest_readl(qts, output + row * transform_stride +
                                        col * 4);

            g_assert_cmphex(pixel, ==, col >= 12 && col < 16 ? color :
                            0x5a5a5a5a);
        }
    }
    qtest_writel(qts, VE_JPEG_STATUS, 3);
    qtest_writel(qts, VE_BASE + 0x600, (4 << 17) | 60);
    qtest_writel(qts, VE_JPEG_START, 1);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, VE_JPEG_STATUS), ==, VE_JPEG_ERROR);

    qtest_writel(qts, VE_JPEG_STATUS, 3);
    qtest_memset(qts, output, 0x5a, 8 * stride);
    qtest_writel(qts, VE_BASE + 0x24c, 0);
    qtest_writel(qts, VE_BASE + 0x250, 0);
    qtest_writel(qts, VE_BASE + 0x604, (16 << 16) | 8);
    qtest_writel(qts, VE_BASE + 0x600, (4 << 17) | stride);
    qtest_writel(qts, VE_BASE + 0x23c, 2);
    qtest_writel(qts, VE_BASE + 0x240, (6 << 16) | 2);
    qtest_writel(qts, VE_BASE + 0x244, (4 << 16) | 3);
    qtest_writel(qts, VE_BASE + 0x248, (12 << 16) | 1);
    g_assert_cmphex(qtest_readl(qts, VE_BASE + 0x248), ==, (12 << 16) | 1);
    qtest_writel(qts, VE_JPEG_START, 1);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, VE_JPEG_STATUS), ==, 1);
    g_assert_cmphex(qtest_readb(qts, CLIC_VE_IP), ==, 1);
    for (unsigned row = 0; row < 8; row++) {
        for (unsigned col = 0; col < stride / 4; col++) {
            uint32_t color = 0x5a5a5a5a;

            if (row >= 1 && row < 4 && col >= 3 && col < 7) {
                color = col < 5 ? 0x8080807f : 0x8888887f;
            }
            g_assert_cmphex(qtest_readl(qts, output + row * stride + col * 4),
                            ==, color);
        }
    }
    qtest_writel(qts, VE_JPEG_STATUS, 3);
    qtest_writel(qts, VE_BASE + 0x244, (11 << 16) | 3);
    qtest_writel(qts, VE_JPEG_START, 1);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, VE_JPEG_STATUS), ==, VE_JPEG_ERROR);
    qtest_writel(qts, VE_JPEG_STATUS, 3);
    qtest_writel(qts, VE_BASE + 0x244, (4 << 16) | 3);
    qtest_writel(qts, VE_BASE + 0x248, (36 << 16) | 1);
    qtest_writel(qts, VE_JPEG_START, 1);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, VE_JPEG_STATUS), ==, VE_JPEG_ERROR);
#endif
    qtest_quit(qts);
}

static void test_ve_jpeg_encode(void)
{
    const uint32_t output = PSRAM_BASE + 0x1000;
    const uint8_t scan[] = {
        0xff, 0xda, 0, 8, 1, 1, 0, 0, 63, 0, 0x0f, 0xff, 0xd9,
    };
#ifdef CONFIG_ARTINCHIP_VE_JPEG
    uint8_t actual[sizeof(scan)];
#endif
    QTestState *qts = qtest_init("-M artinchip-d133cbv-nor");

    qtest_memset(qts, PSRAM_BASE, 128, 16 * 8);
    qtest_memset(qts, output, 0x5a, sizeof(scan) + 1);
    qtest_writel(qts, CMU_VE, 0x3100);
    qtest_writel(qts, VE_BASE, 1);
    qtest_writel(qts, VE_BASE + 0x008, 1);
    qtest_writel(qts, VE_BASE + 0x00c, 1);
    qtest_writel(qts, VE_BASE + 0x014, 1);
    qtest_writel(qts, VE_BASE + 0x600, (4 << 17) | 16);
    qtest_writel(qts, VE_BASE + 0x604, (16 << 16) | 8);
    qtest_writel(qts, VE_BASE + 0x608, PSRAM_BASE);
    qtest_writel(qts, VE_JPEG_CONTROL, 0x3318);
    qtest_writel(qts, VE_BASE + 0x214, (16 << 16) | 8);
    qtest_writel(qts, VE_BASE + 0x21c, 0x11500);
    qtest_writel(qts, VE_BASE + 0x224, 3);
    for (unsigned index = 0; index < 64; index++) {
        qtest_writel(qts, VE_BASE + 0x22c, BIT(19) / 3);
    }
    qtest_writel(qts, VE_BASE + 0x230, 3);
    for (unsigned index = 0; index < 512 + 12; index++) {
        qtest_writel(qts, VE_BASE + 0x238,
                     index == 0 || index == 512 ? 0 : 0xf0000);
    }
    qtest_writel(qts, VE_BASE + 0x398, output + sizeof(scan));
    qtest_writel(qts, VE_BASE + 0x39c, output);
    qtest_writel(qts, VE_BASE + 0x3a4, output);
    qtest_writel(qts, VE_JPEG_IRQ_MASK, 3);
    qtest_writel(qts, VE_JPEG_START, 1);
    qtest_clock_step(qts, 10000);
#ifdef CONFIG_ARTINCHIP_VE_JPEG
    g_assert_cmphex(qtest_readl(qts, VE_JPEG_STATUS), ==, 1);
    g_assert_cmphex(qtest_readl(qts, VE_BASE + 0x3a4), ==,
                    output + sizeof(scan));
    qtest_memread(qts, output, actual, sizeof(actual));
    g_assert_cmpmem(actual, sizeof(actual), scan, sizeof(scan));
#else
    g_assert_cmphex(qtest_readl(qts, VE_JPEG_STATUS), ==, VE_JPEG_ERROR);
#endif
    g_assert_cmphex(qtest_readb(qts, output + sizeof(scan)), ==, 0x5a);
    g_assert_cmphex(qtest_readb(qts, CLIC_VE_IP), ==, 1);
    qtest_writel(qts, VE_JPEG_STATUS, 3);
    g_assert_cmphex(qtest_readb(qts, CLIC_VE_IP), ==, 0);
    qtest_quit(qts);
}

static void test_gt911_route(void)
{
    static const uint8_t id[] = { '9', '1', '1', 0 };
    QTestState *qts = qtest_init("-M artinchip-demo88-nand");

    qtest_writel(qts, I2C2_BASE, 0x53);
    qtest_writel(qts, I2C2_BASE + 4, 0x5d);
    qtest_writel(qts, I2C2_BASE + 0x48, 1);
    qtest_writel(qts, I2C_DATA, 0x81);
    qtest_writel(qts, I2C_DATA, 0x40);
    for (unsigned index = 0; index < ARRAY_SIZE(id); index++) {
        qtest_writel(qts, I2C_DATA, I2C_READ |
                     (index == 0 ? I2C_RESTART : 0) |
                     (index == ARRAY_SIZE(id) - 1 ? I2C_STOP : 0));
        g_assert_cmphex(qtest_readb(qts, I2C_DATA), ==, id[index]);
    }
    qtest_writel(qts, GPIOA_BASE + 0x80 + 11 * 4, 0x10001);
    qtest_writel(qts, GPIOA_BASE + 8, BIT(11));
    qtest_qmp_assert_success(qts,
        "{'execute':'input-send-event','arguments':{'events':["
        "{'type':'abs','data':{'axis':'x','value':8192}},"
        "{'type':'abs','data':{'axis':'y','value':16384}},"
        "{'type':'btn','data':{'button':'left','down':true}}]}}");
    g_assert_cmphex(qtest_readl(qts, GPIOA_BASE + 0x0c), ==, BIT(11));
    g_assert_cmphex(qtest_readb(qts, CLIC_GPIOA_IP), ==, 1);

    qtest_writel(qts, I2C_DATA, 0x81);
    qtest_writel(qts, I2C_DATA, 0x4e);
    qtest_writel(qts, I2C_DATA, I2C_READ | I2C_RESTART | I2C_STOP);
    g_assert_cmphex(qtest_readb(qts, I2C_DATA), ==, 0x81);
    qtest_quit(qts);
}

static void test_warm_reset_flags(void)
{
    QTestState *qts = qtest_init("-M artinchip-demo88-nand");

    g_assert_cmphex(qtest_readl(qts, WRI_FLAGS), ==, 1);
    qtest_writel(qts, WRI_FLAGS, 1);
    g_assert_cmphex(qtest_readl(qts, WRI_FLAGS), ==, 0);
    qtest_writel(qts, WDT_RESET_THRESHOLD, 7);
    qtest_writel(qts, WDT_CONTROL, 1);
    qtest_clock_step(qts, 8 * 31250);
    qtest_qmp_eventwait(qts, "WATCHDOG");
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(qtest_readl(qts, WRI_FLAGS), ==, 1U << 10);
    qtest_writel(qts, WRI_FLAGS, 1U << 10);
    g_assert_cmphex(qtest_readl(qts, WRI_FLAGS), ==, 0);
    qtest_quit(qts);
}

static void test_gmac_mdio(void)
{
    QTestState *qts = qtest_init("-M artinchip-d133cbv-nor -nic none");

    qtest_writel(qts, GMAC_MDIO_CONTROL, 0x881);
    g_assert_cmphex(qtest_readl(qts, GMAC_MDIO_CONTROL), ==, 0);
    qtest_writel(qts, CMU_GMAC0, 0x3100);
    qtest_writel(qts, GMAC_MDIO_CONTROL, 0x881);
    g_assert_cmphex(qtest_readl(qts, GMAC_MDIO_DATA), ==, 0x001c);
    qtest_writel(qts, GMAC_MDIO_CONTROL, 0x8c1);
    g_assert_cmphex(qtest_readl(qts, GMAC_MDIO_DATA), ==, 0xc816);
    qtest_writel(qts, GMAC_MDIO_CONTROL, 0x1081);
    g_assert_cmphex(qtest_readl(qts, GMAC_MDIO_DATA), ==, 0xffff);
    qtest_quit(qts);
}

#ifndef _WIN32
static void test_gmac_packets(void)
{
    const uint32_t descriptor = PSRAM_BASE + 0x1000;
    const uint32_t payload = PSRAM_BASE + 0x2000;
    const unsigned frame_len = 60;
    const uint32_t tx_complete = BIT(16) | BIT(0);
    const uint32_t rx_complete = BIT(16) | BIT(6);
    uint8_t wire[64] = {}, received[64];
    int sockets[2];
    GPollFD ready;
    QTestState *qts;
    uint32_t status = 0;

    g_assert_cmpint(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), ==, 0);
    qts = qtest_initf("-M artinchip-d133cbv-nor "
                      "-nic socket,fd=%d,model=artinchip-gmac", sockets[1]);
    close(sockets[1]);
    ready = (GPollFD) { .fd = sockets[0], .events = G_IO_IN };
    stl_be_p(wire, frame_len);
    memset(wire + 4, 0xff, 6);
    stw_be_p(wire + 16, 0x0800);
    wire[18] = 0x42;

    qtest_writel(qts, CMU_GMAC0, 0x3100);
    qtest_writel(qts, GMAC_DMA_CONFIG, BIT(9));
    qtest_writel(qts, GMAC_DMA_IRQ_ENABLE, tx_complete | rx_complete);
    qtest_writel(qts, GMAC_MAC_TX, 1);
    qtest_memwrite(qts, payload, wire + 4, frame_len);
    qtest_writel(qts, descriptor, 0xf0200000);
    qtest_writel(qts, descriptor + 4, frame_len);
    qtest_writel(qts, descriptor + 8, payload);
    qtest_writel(qts, GMAC_TX_DESC, descriptor);
    qtest_writel(qts, GMAC_TX_CONTROL, 0x81);

    g_assert_cmphex(qtest_readl(qts, descriptor), ==, 0x70200000);
    g_assert_cmpint(g_poll(&ready, 1, 1000), ==, 1);
    g_assert_cmpint(recv(sockets[0], received, sizeof(received), MSG_WAITALL),
                    ==, sizeof(received));
    g_assert_cmpmem(received, sizeof(received), wire, sizeof(wire));
    g_assert_cmphex(qtest_readb(qts, CLIC_GMAC0_IP), ==, 1);
    qtest_writel(qts, GMAC_DMA_STATUS, tx_complete);
    g_assert_cmphex(qtest_readb(qts, CLIC_GMAC0_IP), ==, 0);

    qtest_writel(qts, descriptor, BIT(31));
    qtest_writel(qts, descriptor + 4, BIT(15) | 2048);
    qtest_writel(qts, descriptor + 8, payload + 0x1000);
    qtest_writel(qts, GMAC_RX_DESC, descriptor);
    qtest_writel(qts, GMAC_MAC_RX, 1);
    qtest_writel(qts, GMAC_RX_CONTROL, 1);
    g_assert_cmpint(send(sockets[0], wire, sizeof(wire), 0), ==, sizeof(wire));
    for (unsigned attempt = 0; attempt < 1000; attempt++) {
        status = qtest_readl(qts, descriptor);
        if (!(status & BIT(31))) {
            break;
        }
    }
    g_assert_cmphex(status, ==, (frame_len << 16) | 0x320);
    qtest_memread(qts, payload + 0x1000, received, frame_len);
    g_assert_cmpmem(received, frame_len, wire + 4, frame_len);
    g_assert_cmphex(qtest_readb(qts, CLIC_GMAC0_IP), ==, 1);
    qtest_writel(qts, GMAC_DMA_STATUS, rx_complete);
    g_assert_cmphex(qtest_readb(qts, CLIC_GMAC0_IP), ==, 0);
    qtest_quit(qts);
    close(sockets[0]);
}

static void test_gmac_rx_filter(void)
{
    const uint32_t descriptor = PSRAM_BASE + 0x1000;
    const uint32_t payload = PSRAM_BASE + 0x2000;
    const uint32_t rx_complete = BIT(16) | BIT(6);
    const uint8_t primary[] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
    const uint8_t alternate[] = { 0x02, 0x22, 0x33, 0x44, 0x55, 0x66 };
    const uint8_t hashed[] = { 0x02, 0x55, 0x66, 0x77, 0x88, 0x99 };
    const struct {
        uint32_t filter;
        const uint8_t *rejected_dst;
        const uint8_t *accepted_dst;
        const uint8_t *rejected_src;
        const uint8_t *accepted_src;
    } cases[] = {
        { 0, hashed, alternate, primary, primary },
        { BIT(1), alternate, hashed, primary, primary },
        { BIT(10) | BIT(1), primary, alternate, primary, primary },
        { BIT(9), alternate, alternate, primary, hashed },
        { BIT(9) | BIT(8), alternate, alternate, hashed, primary },
    };
    uint8_t wire[128] = {}, received[60];
    int sockets[2];
    QTestState *qts;

    g_assert_cmpint(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), ==, 0);
    qts = qtest_initf("-M artinchip-d133cbv-nor "
                      "-nic socket,fd=%d,model=artinchip-gmac", sockets[1]);
    close(sockets[1]);
    qtest_writel(qts, CMU_GMAC0, 0x3100);
    qtest_writel(qts, GMAC_DMA_CONFIG, BIT(9));
    qtest_writel(qts, GMAC_DMA_IRQ_ENABLE, rx_complete);
    qtest_writel(qts, GMAC_ADDR1_HIGH, BIT(31) | lduw_le_p(alternate + 4));
    qtest_writel(qts, GMAC_ADDR1_LOW, ldl_le_p(alternate));
    qtest_writel(qts, GMAC_ADDR2_HIGH, BIT(31) | BIT(30) |
                 lduw_le_p(hashed + 4));
    qtest_writel(qts, GMAC_ADDR2_LOW, ldl_le_p(hashed));
    qtest_writel(qts, GMAC_HASH_LOW, BIT(23));
    qtest_writel(qts, descriptor + 4, BIT(15) | sizeof(received));
    qtest_writel(qts, descriptor + 8, payload);
    qtest_writel(qts, GMAC_RX_DESC, descriptor);
    qtest_writel(qts, GMAC_MAC_RX, 1);
    qtest_writel(qts, GMAC_RX_CONTROL, 1);
    stl_be_p(wire, sizeof(received));
    stl_be_p(wire + 64, sizeof(received));
    stw_be_p(wire + 16, 0x0800);
    stw_be_p(wire + 80, 0x0800);
    wire[18] = 0xa1;
    wire[82] = 0xb2;

    for (unsigned index = 0; index < ARRAY_SIZE(cases); index++) {
        uint32_t status = BIT(31);

        memcpy(wire + 4, cases[index].rejected_dst, ETH_ALEN);
        memcpy(wire + 10, cases[index].rejected_src, ETH_ALEN);
        memcpy(wire + 68, cases[index].accepted_dst, ETH_ALEN);
        memcpy(wire + 74, cases[index].accepted_src, ETH_ALEN);
        qtest_writel(qts, GMAC_MAC_FILTER, cases[index].filter);
        qtest_writel(qts, descriptor, BIT(31));
        g_assert_cmpint(send(sockets[0], wire, sizeof(wire), 0), ==,
                        sizeof(wire));
        for (unsigned attempt = 0; attempt < 1000; attempt++) {
            status = qtest_readl(qts, descriptor);
            if (!(status & BIT(31))) {
                break;
            }
        }
        g_assert_cmphex(status, ==, (sizeof(received) << 16) | 0x320);
        qtest_memread(qts, payload, received, sizeof(received));
        g_assert_cmpmem(received, sizeof(received),
                        wire + 68, sizeof(received));
        g_assert_cmphex(qtest_readb(qts, CLIC_GMAC0_IP), ==, 1);
        qtest_writel(qts, GMAC_DMA_STATUS, rx_complete);
        g_assert_cmphex(qtest_readb(qts, CLIC_GMAC0_IP), ==, 0);
    }
    qtest_quit(qts);
    close(sockets[0]);
}

static void test_gmac_tx_vlan(void)
{
    const uint32_t descriptor = PSRAM_BASE + 0x1000;
    const uint32_t payload = PSRAM_BASE + 0x2000;
    const uint32_t tx_complete = BIT(16) | BIT(0);
    const uint16_t old_tag = 0x321a;
    const uint16_t new_tag = 0xb523;
    const uint32_t override = BIT(18);
    const uint32_t service = BIT(19);
    const struct VlanTxCase {
        uint32_t control;
        unsigned first_op;
        unsigned last_op;
        uint16_t input_type;
        uint16_t output_type;
        bool changed_tag;
    } cases[] = {
        { 2 << 16, 0, 2, 0,      0,      false },
        { 0,       2, 1, 0,      0x8100, true  },
        { 0,       1, 2, 0x8100, 0,      false },
        { 0,       3, 2, 0,      0,      false },
        { override, 2, 2, 0,    0,      false },
        { override | service | (3 << 16), 1, 0, 0x8100, 0x88a8, true },
        { override | (1 << 16), 3, 2, 0x88a8, 0, false },
        { override | (2 << 16), 1, 3, 0,      0x8100, true },
        { 0,       0, 1, 0x88a8, 0x88a8, false },
    };
    uint8_t original[60] = {}, input[64], expected[64], received[64];
    uint32_t wire_len;
    int sockets[2];
    GPollFD ready;
    QTestState *qts;

    g_assert_cmpint(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), ==, 0);
    qts = qtest_initf("-M artinchip-d133cbv-nor "
                      "-nic socket,fd=%d,model=artinchip-gmac", sockets[1]);
    close(sockets[1]);
    ready = (GPollFD) { .fd = sockets[0], .events = G_IO_IN };

    memset(original, 0xff, 6);
    stw_be_p(original + 12, 0x88b5);
    memset(original + 14, 0x42, sizeof(original) - 14);
    qtest_writel(qts, CMU_GMAC0, 0x3100);
    qtest_writel(qts, GMAC_DMA_CONFIG, BIT(9));
    qtest_writel(qts, GMAC_DMA_IRQ_ENABLE, tx_complete);
    qtest_writel(qts, GMAC_MAC_TX, 1);
    qtest_writel(qts, GMAC_VLAN_FILTER, BIT(18));

    for (unsigned index = 0; index < ARRAY_SIZE(cases); index++) {
        const struct VlanTxCase *test = &cases[index];
        unsigned input_tag = test->input_type ? 4 : 0;
        unsigned output_tag = test->output_type ? 4 : 0;
        unsigned input_len = sizeof(original) + input_tag;
        unsigned expected_len = sizeof(original) + output_tag;
        uint16_t output_tci = test->changed_tag ? new_tag : old_tag;

        memcpy(input, original, 12);
        memcpy(input + 12 + input_tag, original + 12, sizeof(original) - 12);
        if (input_tag) {
            stw_be_p(input + 12, test->input_type);
            stw_be_p(input + 14, old_tag);
        }
        memcpy(expected, original, 12);
        memcpy(expected + 12 + output_tag, original + 12,
               sizeof(original) - 12);
        if (output_tag) {
            stw_be_p(expected + 12, test->output_type);
            stw_be_p(expected + 14, output_tci);
        }

        qtest_writel(qts, GMAC_VLAN_TX, test->control | new_tag);
        qtest_memwrite(qts, payload, input, input_len);
        qtest_writel(qts, descriptor, 0x90000000 | (test->first_op << 18));
        qtest_writel(qts, descriptor + 4, 13);
        qtest_writel(qts, descriptor + 8, payload);
        qtest_writel(qts, descriptor + 32, 0);
        qtest_writel(qts, GMAC_TX_DESC, descriptor);
        qtest_writel(qts, GMAC_TX_CONTROL, 0x81);
        g_assert_cmphex(qtest_readl(qts, descriptor), ==, 0x10000000);
        g_assert_cmphex(qtest_readb(qts, CLIC_GMAC0_IP), ==, 0);
        qtest_writel(qts, descriptor + 32,
                     0xe0200000 | (test->last_op << 18));
        qtest_writel(qts, descriptor + 36, input_len - 13);
        qtest_writel(qts, descriptor + 40, payload + 13);
        qtest_writel(qts, GMAC_TX_CONTROL, 0x81);
        g_assert_cmphex(qtest_readl(qts, descriptor + 32), ==,
                        0x60200000 | (output_tag ? BIT(7) : 0));

        g_assert_cmpint(g_poll(&ready, 1, 1000), ==, 1);
        g_assert_cmpint(recv(sockets[0], &wire_len, sizeof(wire_len),
                             MSG_WAITALL), ==, sizeof(wire_len));
        g_assert_cmpuint(be32_to_cpu(wire_len), ==, expected_len);
        g_assert_cmpint(recv(sockets[0], received, expected_len, MSG_WAITALL),
                        ==, expected_len);
        g_assert_cmpmem(received, expected_len, expected, expected_len);
        qtest_memread(qts, payload, received, input_len);
        g_assert_cmpmem(received, input_len, input, input_len);
        g_assert_cmphex(qtest_readb(qts, CLIC_GMAC0_IP), ==, 1);
        qtest_writel(qts, GMAC_DMA_STATUS, tx_complete);
        g_assert_cmphex(qtest_readb(qts, CLIC_GMAC0_IP), ==, 0);
    }
    qtest_quit(qts);
    close(sockets[0]);
}

static void test_gmac_rx_vlan(void)
{
    const uint32_t descriptor = PSRAM_BASE + 0x1000;
    const uint32_t payload = PSRAM_BASE + 0x2000;
    const uint32_t rx_complete = BIT(16) | BIT(6);
    const struct {
        uint32_t filter;
        uint16_t type;
        uint16_t reject_tag;
        uint16_t accept_tag;
    } cases[] = {
        { 0x212a, ETH_P_VLAN, 0x412a, 0x212a },
        { BIT(16) | 0x012a, ETH_P_VLAN, 0x412b, 0x412a },
        { BIT(17) | BIT(16) | 0x012a, ETH_P_VLAN, 0x412a, 0x412b },
        { BIT(18) | 0x212a, ETH_P_DVLAN, 0x412a, 0x212a },
    };
    uint8_t wire[128] = {}, received[60];
    uint8_t *reject = wire + 4;
    uint8_t *accept = wire + 68;
    int sockets[2];
    QTestState *qts;

    g_assert_cmpint(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), ==, 0);
    qts = qtest_initf("-M artinchip-d133cbv-nor "
                      "-nic socket,fd=%d,model=artinchip-gmac", sockets[1]);
    close(sockets[1]);
    qtest_writel(qts, CMU_GMAC0, 0x3100);
    qtest_writel(qts, GMAC_DMA_CONFIG, BIT(9));
    qtest_writel(qts, GMAC_DMA_IRQ_ENABLE, rx_complete);
    qtest_writel(qts, GMAC_MAC_FILTER, BIT(16));
    qtest_writel(qts, descriptor + 4, BIT(15) | sizeof(received));
    qtest_writel(qts, descriptor + 8, payload);
    qtest_writel(qts, GMAC_RX_DESC, descriptor);
    qtest_writel(qts, GMAC_MAC_RX, 1);
    qtest_writel(qts, GMAC_RX_CONTROL, 1);
    stl_be_p(wire, sizeof(received));
    stl_be_p(wire + 64, sizeof(received));
    memset(reject, 0xff, ETH_ALEN);
    memset(accept, 0xff, ETH_ALEN);
    stw_be_p(reject + 16, ETH_P_IP);
    stw_be_p(accept + 16, ETH_P_IP);
    reject[18] = 0xa1;
    accept[18] = 0xb2;

    for (unsigned index = 0; index < ARRAY_SIZE(cases); index++) {
        uint32_t status = BIT(31);

        stw_be_p(reject + 12, cases[index].type);
        stw_be_p(reject + 14, cases[index].reject_tag);
        stw_be_p(accept + 12, cases[index].type);
        stw_be_p(accept + 14, cases[index].accept_tag);
        qtest_writel(qts, GMAC_VLAN_FILTER, cases[index].filter);
        qtest_writel(qts, descriptor, BIT(31));
        g_assert_cmpint(send(sockets[0], wire, sizeof(wire), 0), ==,
                        sizeof(wire));
        for (unsigned attempt = 0; attempt < 1000; attempt++) {
            status = qtest_readl(qts, descriptor);
            if (!(status & BIT(31))) {
                break;
            }
        }
        g_assert_cmphex(status, ==, (sizeof(received) << 16) | 0x720);
        qtest_memread(qts, payload, received, sizeof(received));
        g_assert_cmpmem(received, sizeof(received), accept, sizeof(received));
        g_assert_cmphex(qtest_readb(qts, CLIC_GMAC0_IP), ==, 1);
        qtest_writel(qts, GMAC_DMA_STATUS, rx_complete);
        g_assert_cmphex(qtest_readb(qts, CLIC_GMAC0_IP), ==, 0);
    }
    qtest_quit(qts);
    close(sockets[0]);
}
#endif

static void d13x_ehci_transfer(QTestState *qts, uint32_t host, uint32_t qh,
                               unsigned ep, unsigned pid, unsigned size,
                               uint32_t buffer)
{
    uint32_t qtd = qh + 0x80;

    qtest_writel(qts, host + 0x10, 1);
    qtest_clock_step(qts, 2000000);
    qtest_writel(qts, qh, qh | 2);
    qtest_writel(qts, qh + 4, (64 << 16) | 0xe000 | (ep << 8));
    qtest_writel(qts, qh + 8, BIT(30));
    qtest_writel(qts, qh + 0x10, qtd);
    qtest_writel(qts, qh + 0x14, 1);
    qtest_writel(qts, qtd, 1);
    qtest_writel(qts, qtd + 4, 1);
    qtest_writel(qts, qtd + 8, (size << 16) | (pid << 8) | 0x8c80);
    qtest_writel(qts, qtd + 12, buffer);
    qtest_writel(qts, host + 0x28, qh);
    qtest_writel(qts, host + 0x10, 0x21);
    qtest_clock_step(qts, 2000000);
    g_assert_cmphex(qtest_readl(qts, qtd + 8) & 0x7fff00f8, ==, 0);
}

static void test_usb_host1(void)
{
    const uint32_t host = USB_HOST1_BASE;
    const uint32_t ohci = USB_HOST1_BASE + 0x400;
    const uint32_t setup = PSRAM_BASE + 0x9000;
    const uint32_t data = PSRAM_BASE + 0xa000;
    const uint32_t qh = PSRAM_BASE + 0xb000;
    const uint32_t hcca = PSRAM_BASE + 0xc000;
    const uint8_t descriptor[] = { 18, 1, 0, 2, 0, 0, 0, 64, 0xf4, 0x46 };
    uint8_t received[sizeof(descriptor)];
    QTestState *qts = qtest_init("-M artinchip-d133cbv-nor "
        "-drive if=none,id=usb,format=raw,file=null-co:// "
        "-device usb-storage,bus=usb-bus.1,port=1,drive=usb");

    qtest_writel(qts, CMU_SYSCFG, 0x3000);
    qtest_writel(qts, CMU_USBH0, 0x3000);
    qtest_writel(qts, SYSCFG_USB0_CFG, 1);
    g_assert_cmphex(qtest_readb(qts, USB_HOST0_BASE), ==, 0);
    g_assert_cmphex(qtest_readb(qts, host), ==, 0);
    qtest_writel(qts, CMU_USBH1, 0x3000);
    qtest_writel(qts, CMU_USB_PHY1, 0x2100);
    g_assert_cmphex(qtest_readb(qts, host), ==, 0x10);

    qtest_writel(qts, host + 0x18, EHCI_PORT_CHANGE);
    qtest_writel(qts, host + 0x50, 1);
    g_assert_cmphex(qtest_readb(qts, CLIC_USB1_EHCI_IP), ==, 1);
    g_assert_cmphex(qtest_readb(qts, CLIC_USB_EHCI_IP), ==, 0);
    qtest_writel(qts, host + 0x54, 0x1100);
    qtest_clock_step(qts, 50000000);
    qtest_writel(qts, host + 0x54, 0x1000);
    g_assert_cmphex(qtest_readl(qts, host + 0x54) & 5, ==, 5);
    qtest_writel(qts, host + 0x14, EHCI_PORT_CHANGE);
    qtest_writel(qts, host + 0x18, BIT(0));

    qtest_writel(qts, setup, 0x01000680);
    qtest_writel(qts, setup + 4, sizeof(descriptor) << 16);
    d13x_ehci_transfer(qts, host, qh, 0, 2, 8, setup);
    qtest_writel(qts, host + 0x14, BIT(0));
    d13x_ehci_transfer(qts, host, qh + 0x100, 0, 1, sizeof(descriptor), data);
    qtest_memread(qts, data, received, sizeof(received));
    g_assert_cmpmem(received, sizeof(received), descriptor, sizeof(descriptor));
    g_assert_cmphex(qtest_readb(qts, CLIC_USB1_EHCI_IP), ==, 1);
    qtest_writel(qts, host + 0x14, BIT(0));
    g_assert_cmphex(qtest_readb(qts, CLIC_USB1_EHCI_IP), ==, 0);

    qtest_memset(qts, hcca, 0, 0x100);
    qtest_writel(qts, ohci + 0x18, hcca);
    qtest_writel(qts, ohci + 0x10, OHCI_INT_MASTER | OHCI_INT_SOF);
    qtest_writel(qts, ohci + 0x04, 0x80);
    qtest_clock_step(qts, 1100000);
    g_assert_cmphex(qtest_readw(qts, hcca + 0x80), ==, 1);
    g_assert_cmphex(qtest_readb(qts, CLIC_USB1_OHCI_IP), ==, 1);
    g_assert_cmphex(qtest_readb(qts, CLIC_USB_OHCI_IP), ==, 0);
    qtest_writel(qts, ohci + 0x0c, OHCI_INT_SOF);
    g_assert_cmphex(qtest_readb(qts, CLIC_USB1_OHCI_IP), ==, 0);

    qtest_writel(qts, SYSCFG_USB0_CFG, 0);
    qtest_writel(qts, CMU_USBH1, 0x1000);
    g_assert_cmphex(qtest_readb(qts, host), ==, 0);
    g_assert_cmphex(qtest_readb(qts, USB_HOST0_BASE), ==, 0x10);
    qtest_writel(qts, CMU_USBH1, 0x3000);
    g_assert_cmphex(qtest_readl(qts, ohci + 0x18), ==, 0);
    qtest_quit(qts);
}

static void test_udc_pio(void)
{
    const uint32_t setup_buffer = PSRAM_BASE + 0x9000;
    const uint32_t data_buffer = PSRAM_BASE + 0xa000;
    const uint32_t qh = PSRAM_BASE + 0xb000;
    const uint32_t fifo_empty = BIT(5);
    const uint32_t irq_enable_empty_threshold = BIT(10) | BIT(9);
    const uint32_t rx_ready = BIT(4);
    const uint32_t in_irq = BIT(18);
    const uint32_t in_enable = BIT(31) | BIT(26) | BIT(15);
    const uint8_t response[] = { 0x12, 1, 0, 2, 0x5a, 0x3c, 0x91 };
    const uint8_t bulk[] = { 0x3c, 0x87, 0x5a, 0x41, 0x92, 0x22, 0xff };
    const uint8_t periodic[] = { 0xf1, 0x81, 0x56, 0x70 };
    uint8_t received[sizeof(response)];
    QTestState *qts = qtest_init("-M artinchip-d133cbv-nor "
        "-device artinchip-usb-gadget,bus=usb-bus.0,port=1,"
        "udc=/machine/soc/udc");

    qtest_writel(qts, CMU_SYSCFG, 0x3000);
    qtest_writel(qts, SYSCFG_USB0_CFG, 1);
    qtest_writel(qts, CMU_USBD, 0x3000);
    qtest_writel(qts, CMU_USB_PHY0, 0x2100);
    qtest_writel(qts, CMU_USBH0, 0x3000);
    qtest_set_irq_in(qts, "/machine/soc/usbh0", "device-mode", 0, 0);
    qtest_writel(qts, EHCI_CONFIGFLAG, 1);
    qtest_writel(qts, UDC_FUNCTION, 0);
    g_assert_cmphex(qtest_readl(qts, USB_HOST0_BASE + 0x54) & 1, ==, 1);
    qtest_writel(qts, USB_HOST0_BASE + 0x54, 0x1100);
    qtest_clock_step(qts, 50000000);
    qtest_writel(qts, USB_HOST0_BASE + 0x54, 0x1000);
    g_assert_cmphex(qtest_readl(qts, USB_HOST0_BASE + 0x54) & 5, ==, 5);
    g_assert_cmphex(qtest_readl(qts, UDC_ISR) & 0x3000, ==, 0x3000);
    qtest_writel(qts, UDC_ISR, 0x3000);

    qtest_writel(qts, UDC_INIT, irq_enable_empty_threshold);
    qtest_writel(qts, UDC_TX_SIZE, 0x00040100);
    qtest_writel(qts, UDC_IMR, rx_ready);
    qtest_writel(qts, UDC_OUT_SIZE, 0x60080008);
    qtest_writel(qts, UDC_OUT_CONF, BIT(31) | BIT(26));
    qtest_writel(qts, setup_buffer, 0x01000680);
    qtest_writel(qts, setup_buffer + 4, 0x00070000);
    d13x_ehci_transfer(qts, USB_HOST0_BASE, qh, 0, 2, 8, setup_buffer);
    g_assert_cmphex(qtest_readb(qts, CLIC_UDC_IP), ==, 1);
    g_assert_cmphex(qtest_readl(qts, UDC_RX_POP), ==, (6 << 17) | (8 << 4));
    g_assert_cmphex(qtest_readl(qts, UDC_FIFO), ==, 0x01000680);
    g_assert_cmphex(qtest_readl(qts, UDC_FIFO), ==, 0x00070000);
    g_assert_cmphex(qtest_readl(qts, UDC_RX_POP), ==, 4 << 17);
    g_assert_cmphex(qtest_readb(qts, CLIC_UDC_IP), ==, 0);

    qtest_writel(qts, UDC_IN_MASK, 1);
    qtest_writel(qts, UDC_EP_IMR, 1);
    qtest_writel(qts, UDC_IN_SIZE, BIT(19) | sizeof(response));
    qtest_writel(qts, UDC_IN_CONF, BIT(31) | BIT(26));
    qtest_writel(qts, UDC_IMR, fifo_empty | in_irq);
    g_assert_cmphex(qtest_readb(qts, CLIC_UDC_IP), ==, 1);
    qtest_writel(qts, UDC_ISR, fifo_empty);
    g_assert_cmphex(qtest_readl(qts, UDC_ISR) & fifo_empty, ==, fifo_empty);
    g_assert_cmphex(qtest_readl(qts, UDC_TX_STATUS) & 0xffff, ==, 4);
    qtest_writel(qts, UDC_FIFO, ldl_le_p(response));
    qtest_writel(qts, UDC_FIFO, 0x00913c5a);
    g_assert_cmphex(qtest_readl(qts, UDC_TX_STATUS) & 0xffff, ==, 2);
    g_assert_cmphex(qtest_readb(qts, CLIC_UDC_IP), ==, 0);
    qtest_writel(qts, UDC_INIT, BIT(9));
    g_assert_cmphex(qtest_readb(qts, CLIC_UDC_IP), ==, 1);
    qtest_writel(qts, UDC_IMR, in_irq);

    d13x_ehci_transfer(qts, USB_HOST0_BASE, qh + 0x100, 0, 1,
                       sizeof(response), data_buffer);
    qtest_memread(qts, data_buffer, received, sizeof(received));
    g_assert_cmpmem(received, sizeof(received), response, sizeof(response));
    g_assert_cmphex(qtest_readl(qts, UDC_IN_ISR), ==, 1);
    g_assert_cmphex(qtest_readb(qts, CLIC_UDC_IP), ==, 1);
    qtest_writel(qts, UDC_IN_ISR, 1);
    g_assert_cmphex(qtest_readb(qts, CLIC_UDC_IP), ==, 0);
    g_assert_cmphex(qtest_readl(qts, UDC_TX_STATUS) & 0xffff, ==, 4);

    qtest_writel(qts, UDC_EP_IMR, BIT(1) | BIT(2));
    qtest_writel(qts, UDC_PERIODIC_TX_SIZE, 0x00040104);
    qtest_writel(qts, UDC_IN_SIZE + 8, BIT(19) | sizeof(periodic));
    qtest_writel(qts, UDC_IN_CONF + 8, in_enable | BIT(22) | (3 << 18) | 64);
    qtest_writel(qts, UDC_FIFO + 2 * UDC_FIFO_STRIDE, ldl_le_p(periodic));
    g_assert_cmphex(qtest_readl(qts, UDC_TX_STATUS) & 0xffff, ==, 4);

    qtest_writel(qts, UDC_IN_SIZE + 4, BIT(19) | sizeof(bulk));
    qtest_writel(qts, UDC_IN_CONF + 4, in_enable | (2 << 18) | 64);
    qtest_writel(qts, UDC_FIFO + UDC_FIFO_STRIDE, ldl_le_p(bulk));
    qtest_writel(qts, UDC_FIFO + UDC_FIFO_STRIDE, 0x00ff2292);
    g_assert_cmphex(qtest_readl(qts, UDC_TX_STATUS) & 0xffff, ==, 2);
    qtest_writel(qts, UDC_INIT, irq_enable_empty_threshold);
    qtest_writel(qts, UDC_IMR, fifo_empty | in_irq);
    g_assert_cmphex(qtest_readb(qts, CLIC_UDC_IP), ==, 0);

    d13x_ehci_transfer(qts, USB_HOST0_BASE, qh + 0x200, 1, 1, sizeof(bulk),
                       data_buffer);
    qtest_memread(qts, data_buffer, received, sizeof(bulk));
    g_assert_cmpmem(received, sizeof(bulk), bulk, sizeof(bulk));
    g_assert_cmphex(qtest_readl(qts, UDC_IN_ISR + 4), ==, 1);
    g_assert_cmphex(qtest_readl(qts, UDC_ISR) & fifo_empty, ==, fifo_empty);
    g_assert_cmphex(qtest_readb(qts, CLIC_UDC_IP), ==, 1);
    qtest_writel(qts, UDC_IN_ISR + 4, 1);
    qtest_writel(qts, UDC_IMR, in_irq);
    g_assert_cmphex(qtest_readb(qts, CLIC_UDC_IP), ==, 0);

    d13x_ehci_transfer(qts, USB_HOST0_BASE, qh + 0x300, 2, 1,
                       sizeof(periodic), data_buffer);
    qtest_memread(qts, data_buffer, received, sizeof(periodic));
    g_assert_cmpmem(received, sizeof(periodic), periodic, sizeof(periodic));
    g_assert_cmphex(qtest_readl(qts, UDC_IN_ISR + 8), ==, 1);
    g_assert_cmphex(qtest_readb(qts, CLIC_UDC_IP), ==, 1);
    qtest_writel(qts, UDC_IN_ISR + 8, 1);
    g_assert_cmphex(qtest_readb(qts, CLIC_UDC_IP), ==, 0);

    qtest_writel(qts, UDC_FIFO, ldl_le_p(response));
    qtest_writel(qts, UDC_FIFO + UDC_FIFO_STRIDE, ldl_le_p(bulk));
    g_assert_cmphex(qtest_readl(qts, UDC_TX_STATUS) & 0xffff, ==, 2);
    qtest_writel(qts, UDC_INIT, irq_enable_empty_threshold | BIT(2));
    g_assert_cmphex(qtest_readl(qts, UDC_TX_STATUS) & 0xffff, ==, 4);
    qtest_quit(qts);
}

static void test_rtc_alarm(void)
{
    QTestState *qts = qtest_init("-M artinchip-d133cbv-nor");

    qtest_writel(qts, CMU_RTC, CMU_RTC_BUS_ENABLE);
    qtest_writeb(qts, RTC_CONTROL, RTC_COUNT_ENABLE);
    g_assert_cmphex(qtest_readb(qts, RTC_CONTROL), ==, 0);

    qtest_writeb(qts, RTC_KEY, 0xac);
    qtest_writeb(qts, RTC_TIME, 0xfe);
    qtest_writeb(qts, RTC_TIME + 4, 0x01);
    qtest_writeb(qts, RTC_INIT, 1);
    qtest_writeb(qts, RTC_ALARM, 0x00);
    qtest_writeb(qts, RTC_ALARM + 4, 0x02);
    qtest_writeb(qts, RTC_IRQ_ENABLE, RTC_ALARM_IRQ);
    qtest_writeb(qts, RTC_CONTROL, RTC_COUNT_ENABLE | RTC_ALARM_ENABLE);
    qtest_writeb(qts, RTC_KEY, 0);
    g_assert_cmphex(qtest_readl(qts, RTC_COUNTER), ==, 0x1fe);

    qtest_clock_step(qts, NANOSECONDS_PER_SECOND);
    g_assert_cmphex(qtest_readl(qts, RTC_COUNTER), ==, 0x1ff);
    g_assert_cmphex(qtest_readb(qts, RTC_IRQ_STATUS), ==, 0);
    g_assert_cmphex(qtest_readb(qts, CLIC_RTC_IP), ==, 0);

    qtest_clock_step(qts, NANOSECONDS_PER_SECOND);
    g_assert_cmphex(qtest_readl(qts, RTC_COUNTER), ==, 0x200);
    g_assert_cmphex(qtest_readb(qts, RTC_IRQ_STATUS), ==, RTC_ALARM_IRQ);
    g_assert_cmphex(qtest_readb(qts, CLIC_RTC_IP), ==, 1);

    qtest_writeb(qts, RTC_KEY, 0xac);
    qtest_writeb(qts, RTC_IRQ_STATUS, RTC_ALARM_IRQ);
    g_assert_cmphex(qtest_readb(qts, RTC_IRQ_STATUS), ==, 0);
    g_assert_cmphex(qtest_readb(qts, CLIC_RTC_IP), ==, 0);
    qtest_quit(qts);
}

static void test_gpai_single_sample(void)
{
    QTestState *qts = qtest_init("-M artinchip-d133cbv-nor");

    g_assert_cmphex(qtest_readl(qts, GPAI_BASE + 0xffc), ==, 0);
    qtest_writel(qts, CMU_GPAI, 0x3000);
    g_assert_cmphex(qtest_readl(qts, GPAI_BASE + 0xffc), ==, 0x100);
    qtest_writel(qts, GPAI_BASE, BIT(15) | BIT(0));
    qtest_writel(qts, GPAI_BASE + 4, BIT(7));
    qtest_writel(qts, GPAI_CH7_BASE + 0x04, 1);
    qtest_writel(qts, GPAI_CH7_BASE + 0x20, 0x100);
    qtest_writel(qts, GPAI_CH7_BASE, 0x2f01);
    g_assert_cmphex(qtest_readb(qts, CLIC_GPAI_IP), ==, 0);
    qtest_clock_step(qts, 3000);
    g_assert_cmphex(qtest_readb(qts, CLIC_GPAI_IP), ==, 1);
    g_assert_cmphex(qtest_readl(qts, GPAI_CH7_BASE), ==, 0x00072f00);
    g_assert_cmphex(qtest_readl(qts, GPAI_CH7_BASE + 0x20), ==, 0x01000100);
    g_assert_cmphex(qtest_readl(qts, GPAI_CH7_BASE + 0x24), ==, 0x800);
    qtest_writel(qts, GPAI_CH7_BASE + 0x04, BIT(16) | BIT(0));
    g_assert_cmphex(qtest_readb(qts, CLIC_GPAI_IP), ==, 0);
    qtest_writel(qts, CMU_GPAI, 0x1000);
    qtest_writel(qts, CMU_GPAI, 0x3000);
    g_assert_cmphex(qtest_readl(qts, GPAI_BASE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GPAI_CH7_BASE + 0x20), ==, 0);
    qtest_quit(qts);
}

static void test_gpai_periodic_alarms(void)
{
    const uint32_t irq_enable = BIT(4) | BIT(5) | BIT(6) | BIT(7);
    const struct {
        uint16_t sample;
        uint32_t event;
        unsigned queued;
    } conversions[] = {
        { 0x700, 0,       1 },
        { 0xa00, 0,       2 },
        { 0xb00, BIT(20), 2 },
        { 0x980, 0,       2 },
        { 0x900, 0,       2 },
        { 0x880, BIT(21), 3 },
        { 0x200, BIT(22), 3 },
        { 0x350, 0,       3 },
        { 0x400, 0,       3 },
        { 0x480, BIT(23), 4 },
    };
    QTestState *qts = qtest_init("-M artinchip-d133cbv-nor");

    qtest_writel(qts, CMU_GPAI, 0x3000);
    qtest_writel(qts, GPAI_BASE, BIT(15) | BIT(0));
    qtest_writel(qts, GPAI_BASE + 4, BIT(7));
    qtest_writel(qts, GPAI_CH7_BASE + 0x04, irq_enable);
    qtest_writel(qts, GPAI_CH7_BASE + 0x08, 48);
    qtest_writel(qts, GPAI_CH7_BASE + 0x10, 0x09000a00);
    qtest_writel(qts, GPAI_CH7_BASE + 0x14, 0x04000300);
    qtest_writel(qts, GPAI_CH7_BASE + 0x18, BIT(5) | BIT(4) | BIT(1) | BIT(0));
    qtest_writel(qts, GPAI_CH7_BASE, 0x2f02);

    for (unsigned index = 0; index < ARRAY_SIZE(conversions); index++) {
        uint32_t event = conversions[index].event;

        qtest_qmp_assert_success(qts, "{'execute':'qom-set','arguments':{"
                                 "'path':'/machine/soc/gpai',"
                                 "'property':'channel7-sample-code',"
                                 "'value':%u}}", conversions[index].sample);
        qtest_clock_step(qts, 2000);
        g_assert_cmphex(qtest_readl(qts, GPAI_CH7_BASE + 0x04), ==,
                        event | irq_enable);
        g_assert_cmphex(qtest_readb(qts, CLIC_GPAI_IP), ==, event != 0);
        g_assert_cmpuint(qtest_readl(qts, GPAI_CH7_BASE + 0x20) >> 24, ==,
                         conversions[index].queued);
        qtest_writel(qts, GPAI_CH7_BASE + 0x04, event | irq_enable);
        g_assert_cmphex(qtest_readb(qts, CLIC_GPAI_IP), ==, 0);
    }

    qtest_writel(qts, GPAI_CH7_BASE, 0x2f00);
    g_assert_cmphex(qtest_readl(qts, GPAI_CH7_BASE + 0x24), ==, 0x700);
    g_assert_cmphex(qtest_readl(qts, GPAI_CH7_BASE + 0x24), ==, 0xa00);
    g_assert_cmphex(qtest_readl(qts, GPAI_CH7_BASE + 0x24), ==, 0x880);
    g_assert_cmphex(qtest_readl(qts, GPAI_CH7_BASE + 0x24), ==, 0x480);
    g_assert_cmphex(qtest_readl(qts, GPAI_CH7_BASE + 0x20), ==, 0);

    qtest_writel(qts, GPAI_CH7_BASE + 0x18, BIT(6) | BIT(1) | BIT(0));
    qtest_writel(qts, GPAI_CH7_BASE, 0x2f02);
    qtest_clock_step(qts, 2000);
    g_assert_cmphex(qtest_readl(qts, GPAI_CH7_BASE + 0x20), ==, 0);
    qtest_writel(qts, GPAI_CH7_BASE, 0x2f01);
    qtest_clock_step(qts, 2000);
    g_assert_cmphex(qtest_readl(qts, GPAI_CH7_BASE + 0x24), ==, 0x480);
    qtest_quit(qts);
}

static void test_dvp_capture(void)
{
    static const uint8_t frame[] = {
        10, 30, 11, 31, 12, 32, 13, 33, 14, 34, 15, 35, 16, 36, 17, 37,
    };
    const uint32_t dvp = 0x18830000;
    const uint32_t clock = 0x18020890;
    const uint32_t pending = 0x20801000 + 57 * 4;
    const uint32_t luma = PSRAM_BASE + 0x1000;
    const uint32_t chroma = PSRAM_BASE + 0x2000;
    g_autofree char *dir = g_dir_make_tmp("d13x-dvp-XXXXXX", NULL);
    g_autofree char *path = g_build_filename(dir, "video", NULL);
    QTestState *qts = qtest_initf(
        "-machine artinchip-d133cbv-nor -bios none "
        "-chardev socket,id=video,path=%s,server=on,wait=off "
        "-device digital-video-input,chardev=video,sink=/machine/soc/dvp,"
        "encoding=bt656,width=4,height=2", path);
    int fd = unix_connect(path, NULL);

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmphex(qtest_readl(qts, dvp + 0xffc), ==, 0);
    qtest_writel(qts, clock, 0x3100);
    g_assert_cmphex(qtest_readl(qts, dvp + 0xffc), ==, 0x101);
    qtest_writel(qts, dvp, 0x2029);
    qtest_writel(qts, dvp + 0x100, BIT(6) | BIT(2) | BIT(1));
    qtest_writel(qts, dvp + 0x120, 7 << 16);
    qtest_writel(qts, dvp + 0x128, 1 << 16);
    qtest_writel(qts, dvp + 0x140, luma);
    qtest_writel(qts, dvp + 0x144, chroma);
    qtest_writel(qts, dvp + 0x150, 8);
    qtest_writel(qts, dvp + 0x154, 4);
    qtest_writel(qts, dvp + 0x13c, 1);
    qtest_writel(qts, dvp + 0x138, 1);
    g_assert_cmpint(send(fd, frame, sizeof(frame), 0), ==, sizeof(frame));
    for (unsigned retry = 0; retry < 500; retry++) {
        if (qtest_readl(qts, dvp + 0x104) & BIT(2)) {
            break;
        }
        g_usleep(1000);
    }
    g_assert_cmphex(qtest_readl(qts, dvp + 0x104), ==, BIT(7) | BIT(2));
    g_assert_cmphex(qtest_readl(qts, luma), ==, 0x0d0c0b0a);
    g_assert_cmphex(qtest_readl(qts, luma + 8), ==, 0x11100f0e);
    g_assert_cmphex(qtest_readl(qts, chroma), ==, 0x21201f1e);
    g_assert_cmphex(qtest_readb(qts, pending), ==, 1);
    qtest_writel(qts, dvp + 0x104, BIT(2));
    g_assert_cmphex(qtest_readb(qts, pending), ==, 0);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, dvp + 0x104), ==, BIT(7) | BIT(1));
    qtest_writel(qts, dvp + 0x104, BIT(7) | BIT(1));
    qtest_writel(qts, dvp + 0x140, dvp);
    qtest_writel(qts, dvp + 0x13c, 1);
    g_assert_cmpint(send(fd, frame, sizeof(frame), 0), ==, sizeof(frame));
    for (unsigned retry = 0; retry < 500; retry++) {
        if (qtest_readl(qts, dvp + 0x104) & BIT(6)) {
            break;
        }
        g_usleep(1000);
    }
    g_assert_cmphex(qtest_readl(qts, dvp + 0x104), ==, BIT(7) | BIT(6));
    g_assert_cmphex(qtest_readl(qts, dvp), ==, 0x2029);
    g_assert_cmphex(qtest_readb(qts, pending), ==, 1);
    qtest_writel(qts, clock, 0x1100);
    qtest_writel(qts, clock, 0x3100);
    g_assert_cmphex(qtest_readl(qts, dvp + 0x104), ==, 0);
    g_assert_cmphex(qtest_readb(qts, pending), ==, 0);
    close(fd);
    qtest_quit(qts);
    rmdir(dir);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/artinchip-demo88/dvp-capture", test_dvp_capture);
    qtest_add_func("/artinchip-demo88/gtc-gate", test_gtc_gate);
    qtest_add_func("/artinchip-demo88/syscfg-and-sram", test_syscfg_and_sram);
    qtest_add_func("/artinchip-demo88/ce-aes", test_ce_aes);
    qtest_add_func("/artinchip-demo88/xspi-psram", test_xspi_psram);
    qtest_add_func("/artinchip-demo88/nand-route", test_nand_route);
    qtest_add_func("/artinchip-demo88/dma-fill", test_dma_fill);
    qtest_add_func("/artinchip-demo88/i2s-dma", test_i2s_dma);
    qtest_add_func("/artinchip-demo88/nand-idma", test_nand_idma);
    qtest_add_func("/artinchip-demo88/nor-xip", test_nor_xip);
    qtest_add_func("/artinchip-demo88/nand-bit-mode", test_nand_bit_mode);
    qtest_add_func("/artinchip-demo88/udc-pio", test_udc_pio);
    qtest_add_data_func("/artinchip-demo88/psadc-channel-dma", NULL,
                        test_psadc_channel_dma);
    qtest_add_data_func("/artinchip-demo88/epwm-psadc-dma", GUINT_TO_POINTER(1),
                        test_psadc_channel_dma);
    for (unsigned index = 0; index < 4; index++) {
        g_autofree char *name = g_strdup_printf("/artinchip-demo88/qspi/%u-dma",
                                                index);

        qtest_add_data_func(name, GUINT_TO_POINTER(index), test_qspi_dma);
    }
    for (unsigned index = 0; index < UART_COUNT; index++) {
        g_autofree char *name = g_strdup_printf("/artinchip-demo88/uart%u-dma",
                                                index);
        qtest_add_data_func(name, GUINT_TO_POINTER(index), test_uart_dma);
    }
#ifndef _WIN32
    qtest_add_func("/artinchip-demo88/uart1-backend", test_uart1_backend);
#endif
    qtest_add_func("/artinchip-demo88/usb-host", test_usb_host);
    qtest_add_func("/artinchip-demo88/usb-host1", test_usb_host1);
    qtest_add_func("/artinchip-demo88/usb-ehci-pending-irq",
                   test_usb_ehci_pending_irq);
    qtest_add_func("/artinchip-demo88/graphics-pipeline",
                   test_graphics_pipeline);
    qtest_add_func("/artinchip-demo88/ge-bilinear", test_ge_bilinear);
    qtest_add_func("/artinchip-demo88/ge-blend-alpha", test_ge_blend_alpha);
    qtest_add_func("/artinchip-demo88/sdmc-routes", test_sdmc_routes);
    qtest_add_func("/artinchip-demo88/ve-v30", test_ve_v30);
    qtest_add_func("/artinchip-demo88/ve-png-clip", test_ve_png_clip);
    qtest_add_func("/artinchip-demo88/ve-jpeg-rgb", test_ve_jpeg_rgb);
    qtest_add_func("/artinchip-demo88/ve-jpeg-encode", test_ve_jpeg_encode);
    qtest_add_func("/artinchip-demo88/gt911-route", test_gt911_route);
    qtest_add_func("/artinchip-demo88/warm-reset-flags", test_warm_reset_flags);
    qtest_add_func("/artinchip-demo88/gmac-mdio", test_gmac_mdio);
#ifndef _WIN32
    qtest_add_func("/artinchip-demo88/gmac-packets", test_gmac_packets);
    qtest_add_func("/artinchip-demo88/gmac-rx-filter", test_gmac_rx_filter);
    qtest_add_func("/artinchip-demo88/gmac-rx-vlan", test_gmac_rx_vlan);
    qtest_add_func("/artinchip-demo88/gmac-tx-vlan", test_gmac_tx_vlan);
#endif
    qtest_add_func("/artinchip-demo88/rtc-alarm", test_rtc_alarm);
    qtest_add_func("/artinchip-demo88/gpai-single-sample",
                   test_gpai_single_sample);
    qtest_add_func("/artinchip-demo88/gpai-periodic-alarms",
                   test_gpai_periodic_alarms);
    return g_test_run();
}
