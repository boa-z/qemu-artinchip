/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "hw/core/cpu.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/misc/artinchip_cmu_v31.h"
#include "migration/vmstate.h"

#define CMU_SIZE 0x1000
#define CMU_CPU0 0x180
#define PRCM_CPU_ENTRY 0x184
#define PRCM_CPU_ENTRY_RESET 0x30040000
#define CMU_CPU1 0x190
#define CMU_CPU1_ENTRY 0x194
#define CMU_WDOG 0x20c
#define CMU_DDR 0x210
#define CMU_DDR_PHY 0x214
#define CMU_DISP0_SCLK 0x220
#define CMU_DISP0_PIX 0x224
#define CMU_AUD_SCLK 0x230
#define CMU_DMA0 0x400
#define CMU_DMA1 0x404
#define CMU_DMA_COUNT 2
#define CMU_CE 0x418
#define CMU_USB_DEV 0x41c
#define CMU_USB_HOST0 0x420
#define CMU_USB_HOST1 0x424
#define CMU_USB_PHY0 0x430
#define CMU_USB_PHY1 0x434
#define CMU_USB_COUNT 2
#define CMU_GMAC0 0x440
#define CMU_GMAC_COUNT 3
#define CMU_GMAC2 (CMU_GMAC0 + 4 * (CMU_GMAC_COUNT - 1))
#define CMU_MCAN0 0x450
#define CMU_MCAN1 0x454
#define CMU_MCAN_COUNT 2
#define CMU_QSPI0 0x460
#define CMU_QSPI_COUNT 4
#define CMU_SDMC0 0x470
#define CMU_SDMC_COUNT 3
#define CMU_SDMC2 (CMU_SDMC0 + 4 * (CMU_SDMC_COUNT - 1))
#define CMU_SYSCFG 0x800
#define CMU_PWMCS 0x814
#define CMU_MTOP 0x81c
#define CMU_I2S0 0x820
#define CMU_I2S2 0x828
#define CMU_I2S_COUNT 3
#define CMU_AUDIO 0x830
#define CMU_UART0 0x840
#define CMU_UART_COUNT 8
#define PRCM_UART_COUNT 2
#define CMU_UART_LAST (CMU_UART0 + 4 * (CMU_UART_COUNT - 1))
#define CMU_LCD0 0x880
#define CMU_DSI0 0x888
#define CMU_DVP 0x890
#define CMU_DPHY0 0x8b8
#define CMU_DE 0x8c0
#define CMU_ARTVG 0x8c4
#define CMU_VE 0x8c8
#define CMU_ENGINE_GATES \
    (CMU_PRE | CMU_MODULE | CMU_APB | CMU_AXI | CMU_RESET_N)
#define CMU_CE_GATES (CMU_PRE | CMU_MODULE | CMU_AHB | CMU_AXI | CMU_RESET_N)
#define CMU_UART_GATES (CMU_PRE | CMU_MODULE | CMU_APB | CMU_RESET_N)
#define CMU_DSI_GATES (CMU_PRE | CMU_MODULE | CMU_APB | CMU_RESET_N)
#define CMU_DPHY_GATES (CMU_MODULE | CMU_APB | CMU_RESET_N)
#define CMU_SID 0x904
#define CMU_I2C0 0x960
#define CMU_I2C_COUNT 4
#define PRCM_I2C_COUNT 2
#define CMU_I2C_LAST (CMU_I2C0 + 4 * (CMU_I2C_COUNT - 1))
#define CMU_ADCIM 0x9a0
#define CMU_GPAI 0x9a4
#define CMU_RTP 0x9a8
#define CMU_THS 0x9ac
#define CMU_AHB_CLOCK 0x110
#define PRCM_AHB 0x110
#define PRCM_RTC 0x908
#define PRCM_GTC 0x90c
#define CMU_XPWM0 0x990
#define CMU_XPWM3 0x99c
#define CMU_XPWM4 0x9c0
#define CMU_XPWM7 0x9cc
#define PRCM_XPWM_COUNT 4
#define CMU_XPWM_COUNT 8
#define CMU_GPT0 0xa00
#define CMU_GPT_COUNT 4
#define CMU_GPT3 (CMU_GPT0 + 4 * (CMU_GPT_COUNT - 1))
#define CMU_DPLL0 0xe00
#define CMU_DPLL0_CFG1 0xe04
#define PRCM_PLL_INT 0xf00
#define PRCM_PLL_COM 0xff0
#define CMU_PLL_INT0 0xf00
#define CMU_PLL_INT1 0xf10
#define CMU_PLL_FRA0 0xf80
#define CMU_PLL_FRA1 0xf90
#define CMU_PLL_FRA2 0xfa0
#define CMU_WRITE_CONFIG 0xfe8
#define CMU_WRITE_DISABLED 0xfec
#define CMU_VERSION 0xffc
#define CMU_WRITE_KEY 0xa1c
#define CMU_DISABLE_KEY 0xd15
#define CMU_AUTHORIZED BIT(16)
#define CMU_MODULE BIT(16)
#define CMU_PRE BIT(17)
#define CMU_AHB BIT(21)
#define CMU_AXI BIT(22)
#define CMU_APB BIT(20)
#define CMU_RESET_N BIT(24)
#define CMU_MCAN_GATES (CMU_PRE | CMU_MODULE | CMU_AHB | CMU_RESET_N)
#define CMU_APB_RESET_N BIT(25)
#define CMU_DPLL_SUB_ENABLE BIT(31)
#define CMU_DPLL_GATE BIT(28)
#define CMU_PLL_ENABLE BIT(16)
#define CMU_PLL_OUT BIT(18)
#define CMU_PLL_FRAC_ENABLE BIT(20)
#define CMU_PLL_LOCK_DETECT BIT(2)
#define CMU_PLL_LOCK_STATUS BIT(4)
#define CMU_HOSC_HZ 24000000ULL

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipCMUV31State, ARTINCHIP_CMU_V31)

struct ArtInChipCMUV31State {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    uint32_t regs[CMU_SIZE / 4];
    Clock *qspi[CMU_QSPI_COUNT];
    Clock *sid_bus;
    Clock *sid_module;
    Clock *ce;
    Clock *ddrc;
    Clock *ddr_phy;
    Clock *usb_dev;
    Clock *usb_host[CMU_USB_COUNT];
    Clock *usb_phy[CMU_USB_COUNT];
    Clock *gmac[CMU_GMAC_COUNT];
    Clock *mcan[CMU_MCAN_COUNT];
    Clock *sdmc[CMU_SDMC_COUNT];
    Clock *xpwm[CMU_XPWM_COUNT];
    Clock *gpt[CMU_GPT_COUNT];
    Clock *uart[CMU_UART_COUNT];
    Clock *syscfg;
    Clock *adcim_bus;
    Clock *adcim;
    Clock *gpai;
    Clock *rtp;
    Clock *ths;
    Clock *audio_bus;
    Clock *i2s_bus[CMU_I2S_COUNT];
    Clock *i2s_module[CMU_I2S_COUNT];
    Clock *audio;
    Clock *ve;
    Clock *artvg;
    Clock *de;
    Clock *disp0_sclk;
    Clock *disp0_pixel;
    Clock *lcd0;
    Clock *dsi0;
    Clock *dvp;
    Clock *dphy0;
    Clock *gtc;
    Clock *pwmcs;
    Clock *mtop;
    Clock *i2c[CMU_I2C_COUNT];
    Clock *dma[CMU_DMA_COUNT];
    qemu_irq qspi_enable[CMU_QSPI_COUNT];
    qemu_irq qspi_reset[CMU_QSPI_COUNT];
    qemu_irq ddr_apb_reset[2];
    qemu_irq ce_reset;
    qemu_irq usb_dev_reset;
    qemu_irq usb_host_reset[CMU_USB_COUNT];
    qemu_irq usb_phy_reset[CMU_USB_COUNT];
    qemu_irq gmac_reset[CMU_GMAC_COUNT];
    qemu_irq mcan_reset[CMU_MCAN_COUNT];
    qemu_irq sdmc_reset[CMU_SDMC_COUNT];
    qemu_irq xpwm_reset[CMU_XPWM_COUNT];
    qemu_irq gpt_reset[CMU_GPT_COUNT];
    qemu_irq uart_reset[CMU_UART_COUNT];
    qemu_irq rtc_enable;
    qemu_irq gtc_reset;
    qemu_irq adcim_reset;
    qemu_irq gpai_reset;
    qemu_irq rtp_reset;
    qemu_irq ths_reset;
    qemu_irq audio_reset;
    qemu_irq i2s_reset[CMU_I2S_COUNT];
    qemu_irq ve_reset;
    qemu_irq artvg_reset;
    qemu_irq de_reset;
    qemu_irq lcd0_reset;
    qemu_irq dsi0_reset;
    qemu_irq dvp_reset;
    qemu_irq dphy0_reset;
    qemu_irq pwmcs_reset;
    qemu_irq mtop_reset;
    qemu_irq mtop_axi_enable;
    qemu_irq i2c_reset[CMU_I2C_COUNT];
    qemu_irq dma_reset[CMU_DMA_COUNT];
    qemu_irq dma_axi_enable[CMU_DMA_COUNT];
    CPUState *cpu1;
    bool rt_domain;
    bool usb_pll;
};

static bool cmu_v31_pll_status(hwaddr offset)
{
    switch (offset) {
    case 0xf0c:
    case 0xf1c:
    case 0xf8c:
    case 0xf9c:
    case 0xfac:
        return true;
    default:
        return false;
    }
}

static bool cmu_v31_write_protected(ArtInChipCMUV31State *s, hwaddr offset)
{
    if (offset == CMU_CPU0 || offset == CMU_WDOG) {
        return true;
    }
    if (s->rt_domain) {
        return offset == 0xd80 || offset == 0xd84;
    }
    return offset == CMU_CPU1 || offset == CMU_DDR || offset == CMU_DDR_PHY;
}

static uint64_t cmu_v31_pll_rate(uint32_t pll, uint32_t frac)
{
    unsigned div;
    uint64_t factor;

    if ((pll & (CMU_PLL_ENABLE | CMU_PLL_OUT)) !=
        (CMU_PLL_ENABLE | CMU_PLL_OUT)) {
        return 0;
    }
    div = (extract32(pll, 0, 1) + 1) * (extract32(pll, 4, 2) + 1);
    factor = (extract32(pll, 8, 8) + 1) * 0x1ffff;
    if (frac & CMU_PLL_FRAC_ENABLE) {
        factor += extract32(frac, 0, 17);
    }
    return CMU_HOSC_HZ * factor / 0x1ffff / div;
}

static uint64_t cmu_v31_gated_rate(uint64_t rate, uint32_t gate,
                                   uint32_t required)
{
    return (gate & required) == required ?
           rate / (extract32(gate, 0, 5) + 1) : 0;
}

static uint64_t cmu_v31_rt_ahb_rate(ArtInChipCMUV31State *s)
{
    uint32_t cpu = s->regs[CMU_CPU0 / 4];
    uint32_t pll = s->regs[PRCM_PLL_INT / 4];
    unsigned div = extract32(s->regs[PRCM_AHB / 4], 0, 2) + 1;

    switch (extract32(cpu, 12, 2)) {
    case 0:
        return CMU_HOSC_HZ / div;
    case 1:
        if ((pll & (CMU_PLL_ENABLE | CMU_PLL_OUT)) !=
            (CMU_PLL_ENABLE | CMU_PLL_OUT)) {
            return 0;
        }
        div *= (extract32(pll, 0, 1) + 1) * (extract32(pll, 4, 2) + 1) *
               (extract32(cpu, 0, 3) + 1);
        return CMU_HOSC_HZ * (extract32(pll, 8, 8) + 1) / div;
    case 2:
        return 32768 / div;
    default:
        return 0;
    }
}

static void cmu_v31_update_dma(ArtInChipCMUV31State *s, uint64_t ahb_rate)
{
    unsigned count = s->rt_domain ? 1 : CMU_DMA_COUNT;

    for (unsigned index = 0; index < count; index++) {
        uint32_t dma = s->regs[CMU_DMA0 / 4 + index];
        bool released = dma & CMU_RESET_N;

        clock_update_hz(s->dma[index], released && (dma & CMU_AHB) ?
                        ahb_rate : 0);
        qemu_set_irq(s->dma_axi_enable[index], released && (dma & CMU_AXI));
        qemu_set_irq(s->dma_reset[index], !released);
    }
}

static void cmu_v31_update_display(ArtInChipCMUV31State *s, uint64_t pll_int1)
{
    uint32_t de = s->regs[CMU_DE / 4];
    uint32_t sclk = s->regs[CMU_DISP0_SCLK / 4];
    uint32_t pixel = s->regs[CMU_DISP0_PIX / 4];
    uint32_t lcd = s->regs[CMU_LCD0 / 4];
    uint32_t dsi = s->regs[CMU_DSI0 / 4];
    uint32_t phy = s->regs[CMU_DPHY0 / 4];
    uint64_t de_parent = de & BIT(12) ?
        cmu_v31_pll_rate(s->regs[CMU_PLL_INT0 / 4], 0) : pll_int1;
    uint64_t serial_rate = 0;

    if (sclk & CMU_PRE) {
        if (sclk & BIT(12)) {
            uint32_t cfg0 = s->regs[CMU_DPLL0 / 4];
            uint32_t cfg1 = s->regs[CMU_DPLL0_CFG1 / 4];
            uint32_t gates = CMU_DPLL_SUB_ENABLE | CMU_DPLL_GATE;

            if ((cfg1 & gates) == gates) {
                serial_rate = CMU_HOSC_HZ * extract32(cfg0, 0, 24) / 65536;
            }
        } else {
            serial_rate = cmu_v31_pll_rate(s->regs[CMU_PLL_FRA2 / 4],
                                           s->regs[CMU_PLL_FRA2 / 4 + 1]);
        }
        serial_rate /= extract32(sclk, 0, 6) + 1;
    }

    qemu_set_irq(s->de_reset, !(de & CMU_RESET_N));
    qemu_set_irq(s->lcd0_reset, !(lcd & CMU_RESET_N));
    qemu_set_irq(s->dsi0_reset, !(dsi & CMU_RESET_N));
    qemu_set_irq(s->dphy0_reset, !(phy & CMU_RESET_N));
    clock_update_hz(s->de, (de & CMU_ENGINE_GATES) == CMU_ENGINE_GATES ?
                    de_parent / (extract32(de, 0, 3) + 1) : 0);
    clock_update_hz(s->disp0_sclk, serial_rate);
    clock_update_hz(s->disp0_pixel, pixel & BIT(12) ? serial_rate * 2 / 7 :
                    serial_rate / (extract32(pixel, 0, 8) + 1));
    clock_update_hz(s->lcd0, (lcd & CMU_DSI_GATES) == CMU_DSI_GATES ?
                    serial_rate / (extract32(lcd, 0, 3) + 1) : 0);
    clock_update_hz(s->dsi0, (dsi & CMU_DSI_GATES) == CMU_DSI_GATES ?
                    serial_rate / (extract32(dsi, 0, 3) + 1) : 0);
    clock_update_hz(s->dphy0, (phy & CMU_DPHY_GATES) == CMU_DPHY_GATES ?
                    serial_rate : 0);
}

static void cmu_v31_update(ArtInChipCMUV31State *s)
{
    uint32_t phy_gate = s->regs[CMU_DDR_PHY / 4];
    uint32_t ddr_core = CMU_MODULE | CMU_RESET_N;
    uint32_t adcim = s->regs[CMU_ADCIM / 4];
    uint32_t adcim_gates = CMU_PRE | CMU_MODULE | CMU_RESET_N;
    uint32_t gpai = s->regs[CMU_GPAI / 4];
    uint32_t rtp = s->regs[CMU_RTP / 4];
    uint32_t ths = s->regs[CMU_THS / 4];
    uint32_t apb_gates = CMU_APB | CMU_RESET_N;
    uint32_t audio = s->regs[CMU_AUDIO / 4];
    uint32_t ve = s->regs[CMU_VE / 4];
    uint32_t dvp = s->regs[CMU_DVP / 4];
    uint32_t artvg = s->regs[CMU_ARTVG / 4];
    uint32_t ce = s->regs[CMU_CE / 4];
    uint32_t audio_gates = CMU_PRE | CMU_MODULE | CMU_RESET_N;
    uint32_t pwmcs = s->regs[CMU_PWMCS / 4];
    uint32_t mtop = s->regs[CMU_MTOP / 4];
    bool mtop_released = mtop & CMU_RESET_N;
    uint32_t ahb = s->regs[CMU_AHB_CLOCK / 4];
    uint64_t pll_int1 = cmu_v31_pll_rate(s->regs[CMU_PLL_INT1 / 4], 0);
    uint64_t ahb_rate = ahb & BIT(12) ? pll_int1 / (extract32(ahb, 0, 3) + 1) :
                        CMU_HOSC_HZ;
    uint64_t domain_ahb = s->rt_domain ? cmu_v31_rt_ahb_rate(s) : ahb_rate;
    uint64_t uart_parent = s->rt_domain ?
        cmu_v31_pll_rate(s->regs[PRCM_PLL_INT / 4], 0) : pll_int1;
    unsigned uart_count = s->rt_domain ? PRCM_UART_COUNT : CMU_UART_COUNT;
    uint64_t fra0 = cmu_v31_pll_rate(s->regs[CMU_PLL_FRA0 / 4],
                                    s->regs[(CMU_PLL_FRA0 + 4) / 4]);
    uint64_t audio_rate = s->regs[CMU_AUD_SCLK / 4] & BIT(12) ? pll_int1 :
        cmu_v31_pll_rate(s->regs[CMU_PLL_FRA1 / 4],
                         s->regs[(CMU_PLL_FRA1 + 4) / 4]);
    unsigned i2c_count = s->rt_domain ? PRCM_I2C_COUNT : CMU_I2C_COUNT;
    uint64_t i2c_rate = s->rt_domain ? CMU_HOSC_HZ : ahb_rate / 2;

    for (unsigned index = 0; index < uart_count; index++) {
        uint32_t gate = s->regs[CMU_UART0 / 4 + index];
        bool use_hosc = s->rt_domain &&
                        (s->regs[PRCM_PLL_COM / 4] & BIT(30 + index));

        clock_update_hz(s->uart[index], cmu_v31_gated_rate(
                            use_hosc ? CMU_HOSC_HZ : uart_parent, gate,
                            CMU_UART_GATES));
    }
    for (unsigned index = 0; index < i2c_count; index++) {
        uint32_t i2c_gate = s->regs[CMU_I2C0 / 4 + index];
        uint32_t mask = CMU_APB | CMU_RESET_N;

        clock_update_hz(s->i2c[index],
                        (i2c_gate & mask) == mask ? i2c_rate : 0);
    }
    for (unsigned index = 0;
         index < (s->rt_domain ? PRCM_XPWM_COUNT : CMU_XPWM_COUNT); index++) {
        unsigned reg = index < PRCM_XPWM_COUNT ? CMU_XPWM0 + 4 * index :
                       CMU_XPWM4 + 4 * (index - PRCM_XPWM_COUNT);
        uint32_t xpwm = s->regs[reg / 4];
        uint32_t mask = CMU_AHB | CMU_RESET_N;

        clock_update_hz(s->xpwm[index], (xpwm & mask) == mask ? domain_ahb : 0);
    }

    for (unsigned index = 0; index < CMU_MCAN_COUNT; index++) {
        uint32_t mcan = s->regs[CMU_MCAN0 / 4 + index];
        uint64_t parent = pll_int1;
        bool enabled = (mcan & CMU_MCAN_GATES) == CMU_MCAN_GATES;

        if (s->rt_domain) {
            uint32_t pll = s->regs[PRCM_PLL_INT / 4];

            parent = s->regs[PRCM_PLL_COM / 4] & BIT(28 + index) ?
                     CMU_HOSC_HZ : cmu_v31_pll_rate(pll, 0);
        }
        clock_update_hz(s->mcan[index], enabled ?
                        parent / (extract32(mcan, 0, 6) + 1) : 0);
    }

    if (s->rt_domain) {
        uint32_t gtc = s->regs[PRCM_GTC / 4];
        uint32_t spi = s->regs[CMU_QSPI0 / 4];
        uint32_t spi_gates = CMU_PRE | CMU_MODULE;
        uint32_t spi_bus = CMU_AHB | CMU_RESET_N;
        uint64_t spi_parent = s->regs[PRCM_PLL_COM / 4] & BIT(27) ?
                              CMU_HOSC_HZ : uart_parent;

        cmu_v31_update_dma(s, domain_ahb);
        clock_update_hz(s->qspi[0], (spi & spi_gates) == spi_gates ?
                        spi_parent / (extract32(spi, 0, 5) + 1) : 0);
        qemu_set_irq(s->qspi_enable[0], (spi & spi_bus) == spi_bus);
        qemu_set_irq(s->qspi_reset[0], !(spi & CMU_RESET_N));
        qemu_set_irq(s->rtc_enable, s->regs[PRCM_RTC / 4] & CMU_APB);
        qemu_set_irq(s->gtc_reset, !(gtc & CMU_RESET_N));
        clock_update_hz(s->gtc, (gtc & apb_gates) == apb_gates ?
                        CMU_HOSC_HZ : 0);
        return;
    }
    for (unsigned index = 0; index < CMU_QSPI_COUNT; index++) {
        uint32_t gate = s->regs[CMU_QSPI0 / 4 + index];
        uint32_t bus_gates = CMU_AHB | CMU_RESET_N;

        clock_update_hz(s->qspi[index], cmu_v31_gated_rate(fra0, gate,
                                                CMU_PRE | CMU_MODULE));
        qemu_set_irq(s->qspi_enable[index], (gate & bus_gates) == bus_gates);
        qemu_set_irq(s->qspi_reset[index], !(gate & CMU_RESET_N));
    }
    clock_update_hz(s->sid_bus, s->regs[CMU_SID / 4] & CMU_APB ?
                    CMU_HOSC_HZ : 0);
    clock_update_hz(s->sid_module, s->regs[CMU_SID / 4] & CMU_MODULE ?
                    CMU_HOSC_HZ : 0);
    qemu_set_irq(s->ce_reset, !(ce & CMU_RESET_N));
    clock_update_hz(s->ce, (ce & CMU_CE_GATES) == CMU_CE_GATES ?
                    pll_int1 / (extract32(ce, 0, 3) + 1) : 0);
    qemu_set_irq(s->ddr_apb_reset[0],
                 !(s->regs[CMU_DDR / 4] & CMU_APB_RESET_N));
    qemu_set_irq(s->ddr_apb_reset[1],
                 !(s->regs[CMU_DDR_PHY / 4] & CMU_APB_RESET_N));
    clock_update_hz(s->ddrc, cmu_v31_gated_rate(fra0, s->regs[CMU_DDR / 4],
                                              ddr_core));
    clock_update_hz(s->ddr_phy, (phy_gate & ddr_core) == ddr_core ? fra0 : 0);
    clock_update_hz(s->syscfg, s->regs[CMU_SYSCFG / 4] & CMU_APB ?
                    CMU_HOSC_HZ : 0);
    qemu_set_irq(s->adcim_reset, !(adcim & CMU_RESET_N));
    clock_update_hz(s->adcim_bus,
                    (adcim & (CMU_APB | CMU_RESET_N)) ==
                    (CMU_APB | CMU_RESET_N) ? CMU_HOSC_HZ : 0);
    clock_update_hz(s->adcim, (adcim & adcim_gates) == adcim_gates ?
                    pll_int1 / (extract32(adcim, 0, 6) + 1) : 0);
    qemu_set_irq(s->gpai_reset, !(gpai & CMU_RESET_N));
    clock_update_hz(s->gpai, (gpai & apb_gates) == apb_gates ?
                    ahb_rate / 2 : 0);
    qemu_set_irq(s->rtp_reset, !(rtp & CMU_RESET_N));
    clock_update_hz(s->rtp, (rtp & apb_gates) == apb_gates ? ahb_rate / 2 : 0);
    qemu_set_irq(s->ths_reset, !(ths & CMU_RESET_N));
    clock_update_hz(s->ths, (ths & apb_gates) == apb_gates ?
                    ahb_rate / 2 : 0);
    qemu_set_irq(s->audio_reset, !(audio & CMU_RESET_N));
    clock_update_hz(s->audio_bus, (audio & apb_gates) == apb_gates ?
                    ahb_rate / 2 : 0);
    clock_update_hz(s->audio, (audio & audio_gates) == audio_gates ?
                    audio_rate / (extract32(audio, 0, 6) + 1) : 0);
    for (unsigned index = 0; index < CMU_I2S_COUNT; index++) {
        uint32_t gate = s->regs[CMU_I2S0 / 4 + index];

        qemu_set_irq(s->i2s_reset[index], !(gate & CMU_RESET_N));
        clock_update_hz(s->i2s_bus[index], (gate & apb_gates) == apb_gates ?
                        ahb_rate / 2 : 0);
        clock_update_hz(s->i2s_module[index],
                        (gate & audio_gates) == audio_gates ?
                        audio_rate / (extract32(gate, 0, 6) + 1) : 0);
    }
    qemu_set_irq(s->ve_reset, !(ve & CMU_RESET_N));
    clock_update_hz(s->ve, (ve & CMU_ENGINE_GATES) == CMU_ENGINE_GATES ?
                    pll_int1 / (extract32(ve, 0, 3) + 1) : 0);
    clock_update_hz(s->dvp, (dvp & CMU_ENGINE_GATES) == CMU_ENGINE_GATES ?
                    pll_int1 / (extract32(dvp, 0, 3) + 1) : 0);
    qemu_set_irq(s->dvp_reset, !(dvp & CMU_RESET_N));
    qemu_set_irq(s->artvg_reset, !(artvg & CMU_RESET_N));
    clock_update_hz(s->artvg,
                    (artvg & CMU_ENGINE_GATES) == CMU_ENGINE_GATES ?
                    pll_int1 / (extract32(artvg, 0, 3) + 1) : 0);
    if (!s->rt_domain) {
        for (unsigned index = 0; index < CMU_GPT_COUNT; index++) {
            clock_update_hz(s->gpt[index], cmu_v31_gated_rate(
                ahb_rate, s->regs[CMU_GPT0 / 4 + index],
                CMU_AHB | CMU_RESET_N));
        }
        cmu_v31_update_display(s, pll_int1);
    }
    clock_update_hz(s->pwmcs, (pwmcs & (CMU_AHB | CMU_RESET_N)) ==
                    (CMU_AHB | CMU_RESET_N) ? ahb_rate : 0);
    qemu_set_irq(s->pwmcs_reset, !(pwmcs & CMU_RESET_N));
    clock_update_hz(s->mtop, mtop_released && (mtop & CMU_APB) ?
                    ahb_rate / 2 : 0);
    qemu_set_irq(s->mtop_axi_enable, mtop_released && (mtop & CMU_AXI));
    qemu_set_irq(s->mtop_reset, !mtop_released);
    cmu_v31_update_dma(s, ahb_rate);
    clock_update_hz(s->usb_dev,
                    (s->regs[CMU_USB_DEV / 4] & (CMU_AHB | CMU_RESET_N)) ==
                    (CMU_AHB | CMU_RESET_N) ? ahb_rate : 0);
    for (unsigned index = 0; index < CMU_USB_COUNT; index++) {
        uint32_t host = s->regs[CMU_USB_HOST0 / 4 + index];
        uint32_t phy = s->regs[CMU_USB_PHY0 / 4 + index];
        bool pll = s->usb_pll && (s->regs[CMU_USB_PHY0 / 4] & CMU_MODULE);

        clock_update_hz(s->usb_host[index],
                        host == (CMU_AHB | CMU_RESET_N) ? CMU_HOSC_HZ : 0);
        clock_update_hz(s->usb_phy[index],
                        pll && (phy & CMU_RESET_N) ? CMU_HOSC_HZ : 0);
    }
    for (unsigned index = 0; index < CMU_SDMC_COUNT; index++) {
        uint32_t sdmc = s->regs[CMU_SDMC0 / 4 + index];

        clock_update_hz(s->sdmc[index], cmu_v31_gated_rate(fra0, sdmc,
                        CMU_PRE | CMU_MODULE | CMU_AHB | CMU_RESET_N));
    }
    for (unsigned index = 0; index < CMU_GMAC_COUNT; index++) {
        uint32_t gmac = s->regs[CMU_GMAC0 / 4 + index];

        clock_update_hz(s->gmac[index], cmu_v31_gated_rate(pll_int1, gmac,
                        CMU_PRE | CMU_MODULE | CMU_AHB | CMU_RESET_N));
    }
}

static void cmu_v31_usb_pll(void *opaque, int index, int level)
{
    ArtInChipCMUV31State *s = opaque;

    s->usb_pll = level;
    cmu_v31_update(s);
}

static uint64_t cmu_v31_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipCMUV31State *s = opaque;
    uint32_t val = s->regs[offset / 4];

    if (offset == CMU_VERSION) {
        return s->rt_domain ? 0x201 : 0x301;
    }
    if (cmu_v31_pll_status(offset) && (val & CMU_PLL_LOCK_DETECT) &&
        (s->regs[(offset - 0xc) / 4] & CMU_PLL_ENABLE)) {
        val |= CMU_PLL_LOCK_STATUS;
    }
    return val;
}

static void cmu_v31_cpu_reset(CPUState *cpu, run_on_cpu_data data)
{
    cpu_reset(cpu);
    if (data.target_ptr != UINT64_MAX) {
        cpu_set_pc(cpu, data.target_ptr);
        cpu->halted = false;
    }
}

static void cmu_v31_write(void *opaque, hwaddr offset, uint64_t value,
                          unsigned size)
{
    ArtInChipCMUV31State *s = opaque;
    uint32_t *auth = &s->regs[CMU_WRITE_CONFIG / 4];
    bool authorized = *auth == (CMU_AUTHORIZED | offset);
    bool xpwm_low = offset >= CMU_XPWM0 && offset <= CMU_XPWM3;
    bool xpwm_high = !s->rt_domain && offset >= CMU_XPWM4 &&
                     offset <= CMU_XPWM7;
    bool gpt = !s->rt_domain && offset >= CMU_GPT0 && offset <= CMU_GPT3;
    hwaddr cpu_control = s->rt_domain ? CMU_CPU0 : CMU_CPU1;
    hwaddr cpu_entry = s->rt_domain ? PRCM_CPU_ENTRY : CMU_CPU1_ENTRY;
    uint32_t cpu_run_mask = CMU_RESET_N | (s->rt_domain ? CMU_MODULE : 0);

    *auth &= ~CMU_AUTHORIZED;
    if (offset == CMU_WRITE_CONFIG) {
        unsigned key = extract32(value, 20, 12);

        *auth = extract32(value, 0, 16);
        if (key == CMU_WRITE_KEY && cmu_v31_write_protected(s, *auth)) {
            *auth |= CMU_AUTHORIZED;
        } else if (key == CMU_DISABLE_KEY && *auth == CMU_WDOG) {
            s->regs[CMU_WRITE_DISABLED / 4] = 1;
        }
        return;
    }
    if (offset == CMU_VERSION || offset == CMU_WRITE_DISABLED ||
        (offset == CMU_WDOG && s->regs[CMU_WRITE_DISABLED / 4])) {
        return;
    }
    if (cmu_v31_write_protected(s, offset) && !authorized) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "artinchip-cmu-v31: unauthorized write to 0x%" HWADDR_PRIx
                      "\n", offset);
        return;
    }
    if (cmu_v31_pll_status(offset)) {
        value &= 0xf;
    }
    if (s->cpu1 && offset == cpu_control) {
        bool running = (value & cpu_run_mask) == cpu_run_mask;
        bool was_running =
            (s->regs[offset / 4] & cpu_run_mask) == cpu_run_mask;

        if (running != was_running) {
            uint64_t entry = running ? s->regs[cpu_entry / 4] : UINT64_MAX;

            async_run_on_cpu(s->cpu1, cmu_v31_cpu_reset,
                             RUN_ON_CPU_TARGET_PTR(entry));
        }
    }
    switch (offset) {
    case CMU_UART0 ... CMU_UART_LAST: {
        unsigned index = (offset - CMU_UART0) / 4;

        if (s->rt_domain && index >= PRCM_UART_COUNT) {
            break;
        }
        value &= CMU_UART_GATES | 0x1f;
        if ((s->regs[offset / 4] & CMU_RESET_N) && !(value & CMU_RESET_N)) {
            qemu_irq_pulse(s->uart_reset[index]);
        }
        break;
    }
    case CMU_DMA0:
    case CMU_DMA1:
        if (!s->rt_domain || offset == CMU_DMA0) {
            value &= CMU_AHB | CMU_AXI | CMU_RESET_N;
        }
        break;
    case CMU_PWMCS:
        if (!s->rt_domain) {
            value &= CMU_AHB | CMU_RESET_N;
        }
        break;
    case CMU_MTOP:
        if (!s->rt_domain) {
            value &= CMU_APB | CMU_AXI | CMU_RESET_N;
        }
        break;
    case CMU_ADCIM:
        value &= CMU_PRE | CMU_MODULE | CMU_APB | CMU_RESET_N | 0x3f;
        break;
    case CMU_GPAI:
    case CMU_RTP:
    case CMU_THS:
        if (!s->rt_domain) {
            value &= CMU_APB | CMU_RESET_N;
        }
        break;
    case PRCM_GTC:
        if (s->rt_domain) {
            value &= CMU_APB | CMU_RESET_N;
        }
        break;
    case CMU_AUD_SCLK:
        if (!s->rt_domain) {
            value &= BIT(12);
        }
        break;
    case CMU_I2S0 ... CMU_I2S2:
    case CMU_AUDIO:
        if (!s->rt_domain) {
            value &= CMU_PRE | CMU_MODULE | CMU_APB | CMU_RESET_N | 0x3f;
        }
        break;
    case CMU_DE:
    case CMU_ARTVG:
    case CMU_VE:
    case CMU_DVP:
        if (!s->rt_domain) {
            value &= CMU_ENGINE_GATES | MAKE_64BIT_MASK(0, 3) |
                     (offset == CMU_DE ? BIT(12) : 0);
        }
        break;
    case CMU_I2C0 ... CMU_I2C_LAST: {
        unsigned index = (offset - CMU_I2C0) / 4;

        if (s->rt_domain && index >= PRCM_I2C_COUNT) {
            break;
        }
        value &= CMU_APB | CMU_RESET_N;
        if ((s->regs[offset / 4] & CMU_RESET_N) && !(value & CMU_RESET_N)) {
            qemu_irq_pulse(s->i2c_reset[index]);
        }
        break;
    }
    case CMU_USB_DEV:
        value &= CMU_AHB | CMU_RESET_N;
        if ((s->regs[offset / 4] & CMU_RESET_N) && !(value & CMU_RESET_N)) {
            qemu_irq_pulse(s->usb_dev_reset);
        }
        break;
    case CMU_USB_HOST0 ... CMU_USB_HOST1:
        value &= CMU_AHB | CMU_RESET_N;
        if ((s->regs[offset / 4] & CMU_RESET_N) && !(value & CMU_RESET_N)) {
            qemu_irq_pulse(s->usb_host_reset[(offset - CMU_USB_HOST0) / 4]);
        }
        break;
    case CMU_USB_PHY0 ... CMU_USB_PHY1:
        value &= CMU_RESET_N | (offset == CMU_USB_PHY0 ? CMU_MODULE : 0);
        if ((s->regs[offset / 4] & CMU_RESET_N) && !(value & CMU_RESET_N)) {
            qemu_irq_pulse(s->usb_phy_reset[(offset - CMU_USB_PHY0) / 4]);
        }
        break;
    case CMU_MCAN0 ... CMU_MCAN1: {
        unsigned index = (offset - CMU_MCAN0) / 4;

        value &= CMU_MCAN_GATES | 0x3f;
        if ((s->regs[offset / 4] & CMU_RESET_N) && !(value & CMU_RESET_N)) {
            qemu_irq_pulse(s->mcan_reset[index]);
        }
        break;
    }
    }
    if (offset >= CMU_SDMC0 && offset <= CMU_SDMC2) {
        unsigned index = (offset - CMU_SDMC0) / 4;

        value &= CMU_PRE | CMU_MODULE | CMU_AHB | CMU_RESET_N | 0x1f;
        if ((s->regs[offset / 4] & CMU_RESET_N) && !(value & CMU_RESET_N)) {
            qemu_irq_pulse(s->sdmc_reset[index]);
        }
    }
    if (!s->rt_domain && offset >= CMU_GMAC0 && offset <= CMU_GMAC2) {
        unsigned index = (offset - CMU_GMAC0) / 4;

        value &= CMU_PRE | CMU_MODULE | CMU_AHB | CMU_RESET_N | 0x1f;
        if ((s->regs[offset / 4] & CMU_RESET_N) && !(value & CMU_RESET_N)) {
            qemu_irq_pulse(s->gmac_reset[index]);
        }
    }
    if (gpt) {
        unsigned index = (offset - CMU_GPT0) / 4;

        value &= CMU_AHB | CMU_RESET_N;
        if ((s->regs[offset / 4] & CMU_RESET_N) && !(value & CMU_RESET_N)) {
            qemu_irq_pulse(s->gpt_reset[index]);
        }
    }
    if (xpwm_low || xpwm_high) {
        unsigned index = xpwm_low ? (offset - CMU_XPWM0) / 4 :
                         PRCM_XPWM_COUNT + (offset - CMU_XPWM4) / 4;

        value &= CMU_AHB | CMU_RESET_N;
        if ((s->regs[offset / 4] & CMU_RESET_N) && !(value & CMU_RESET_N)) {
            qemu_irq_pulse(s->xpwm_reset[index]);
        }
    }
    s->regs[offset / 4] = value;
    if ((s->rt_domain && (offset == CMU_CPU0 || offset == PRCM_AHB ||
                         offset == PRCM_PLL_INT || offset == PRCM_PLL_COM ||
                         offset == PRCM_RTC ||
                         offset == PRCM_GTC)) ||
        xpwm_low || xpwm_high || gpt ||
        (offset >= CMU_QSPI0 && offset < CMU_QSPI0 + 4 * CMU_QSPI_COUNT) ||
        (!s->rt_domain && offset >= CMU_I2S0 && offset <= CMU_I2S2) ||
        offset == CMU_SYSCFG ||
        (!s->rt_domain && (offset == CMU_SID || offset == CMU_CE ||
                           offset == CMU_PWMCS || offset == CMU_AHB_CLOCK ||
                           offset == CMU_MTOP || offset == CMU_GPAI ||
                           offset == CMU_RTP ||
                           offset == CMU_THS ||
                           offset == CMU_AUDIO || offset == CMU_AUD_SCLK ||
                           offset == CMU_VE || offset == CMU_ARTVG ||
                           offset == CMU_DE || offset == CMU_LCD0 ||
                           offset == CMU_DSI0 ||
                           offset == CMU_DVP ||
                           offset == CMU_DPHY0 || offset == CMU_DISP0_SCLK ||
                           offset == CMU_DISP0_PIX || offset == CMU_PLL_INT0 ||
                           offset == CMU_DPLL0 || offset == CMU_DPLL0_CFG1 ||
                           offset == CMU_PLL_FRA2 ||
                           offset == CMU_PLL_FRA2 + 4 ||
                           offset == CMU_PLL_FRA1 ||
                           offset == CMU_PLL_FRA1 + 4)) ||
        offset == CMU_DMA0 || (!s->rt_domain && offset == CMU_DMA1) ||
        offset == CMU_ADCIM || offset == CMU_PLL_INT1 ||
        offset == CMU_DDR || offset == CMU_DDR_PHY ||
        (offset >= CMU_USB_DEV && offset <= CMU_USB_HOST1) ||
        (offset >= CMU_USB_PHY0 && offset <= CMU_USB_PHY1) ||
        offset == CMU_PLL_FRA0 || offset == CMU_PLL_FRA0 + 4 ||
        (offset >= CMU_I2C0 && offset <= CMU_I2C_LAST) ||
        (offset >= CMU_UART0 && offset <= CMU_UART_LAST) ||
        (offset >= CMU_MCAN0 && offset <= CMU_MCAN1) ||
        (offset >= CMU_SDMC0 && offset <= CMU_SDMC2) ||
        (!s->rt_domain && offset >= CMU_GMAC0 && offset <= CMU_GMAC2)) {
        cmu_v31_update(s);
    }
}

static const MemoryRegionOps cmu_v31_ops = {
    .read = cmu_v31_read,
    .write = cmu_v31_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void cmu_v31_init(Object *obj)
{
    ArtInChipCMUV31State *s = ARTINCHIP_CMU_V31(obj);
    DeviceState *dev = DEVICE(obj);

    memory_region_init_io(&s->mmio, obj, &cmu_v31_ops, s,
                          TYPE_ARTINCHIP_CMU_V31, CMU_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->mmio);
    for (unsigned index = 0; index < CMU_QSPI_COUNT; index++) {
        g_autofree char *name = g_strdup_printf("qspi%u", index);

        s->qspi[index] = qdev_init_clock_out(dev, name);
    }
    s->ddrc = qdev_init_clock_out(dev, "ddrc");
    s->ddr_phy = qdev_init_clock_out(dev, "ddr-phy");
    s->syscfg = qdev_init_clock_out(dev, "syscfg");
    s->sid_bus = qdev_init_clock_out(dev, "sid-bus");
    s->sid_module = qdev_init_clock_out(dev, "sid-module");
    s->ce = qdev_init_clock_out(dev, "ce");
    s->adcim_bus = qdev_init_clock_out(dev, "adcim-bus");
    s->adcim = qdev_init_clock_out(dev, "adcim");
    s->gpai = qdev_init_clock_out(dev, "gpai");
    s->rtp = qdev_init_clock_out(dev, "rtp");
    s->ths = qdev_init_clock_out(dev, "ths");
    s->audio_bus = qdev_init_clock_out(dev, "audio-bus");
    for (unsigned index = 0; index < CMU_I2S_COUNT; index++) {
        g_autofree char *bus = g_strdup_printf("i2s%u-bus", index);
        g_autofree char *module = g_strdup_printf("i2s%u-module", index);

        s->i2s_bus[index] = qdev_init_clock_out(dev, bus);
        s->i2s_module[index] = qdev_init_clock_out(dev, module);
    }
    qdev_init_gpio_out_named(dev, s->i2s_reset, "i2s-reset", CMU_I2S_COUNT);
    s->audio = qdev_init_clock_out(dev, "audio");
    s->ve = qdev_init_clock_out(dev, "ve");
    s->artvg = qdev_init_clock_out(dev, "artvg");
    s->de = qdev_init_clock_out(dev, "de");
    s->disp0_sclk = qdev_init_clock_out(dev, "disp0-sclk");
    s->disp0_pixel = qdev_init_clock_out(dev, "disp0-pixel");
    s->lcd0 = qdev_init_clock_out(dev, "lcd0");
    s->dsi0 = qdev_init_clock_out(dev, "dsi0");
    s->dvp = qdev_init_clock_out(dev, "dvp");
    s->dphy0 = qdev_init_clock_out(dev, "dphy0");
    s->gtc = qdev_init_clock_out(dev, "gtc");
    s->pwmcs = qdev_init_clock_out(dev, "pwmcs");
    s->mtop = qdev_init_clock_out(dev, "mtop");
    for (unsigned index = 0; index < CMU_I2C_COUNT; index++) {
        g_autofree char *name = g_strdup_printf("i2c%u", index);

        s->i2c[index] = qdev_init_clock_out(dev, name);
    }
    qdev_init_gpio_out_named(dev, s->i2c_reset, "i2c-reset", CMU_I2C_COUNT);
    for (unsigned index = 0; index < CMU_DMA_COUNT; index++) {
        g_autofree char *name = g_strdup_printf("dma%u", index);

        s->dma[index] = qdev_init_clock_out(dev, name);
    }
    for (unsigned index = 0; index < CMU_USB_COUNT; index++) {
        g_autofree char *host = g_strdup_printf("usbh%u", index);
        g_autofree char *phy = g_strdup_printf("usbphy%u", index);

        s->usb_host[index] = qdev_init_clock_out(dev, host);
        s->usb_phy[index] = qdev_init_clock_out(dev, phy);
    }
    qdev_init_gpio_in_named(dev, cmu_v31_usb_pll, "usb-pll", 1);
    s->usb_dev = qdev_init_clock_out(dev, "usbd");
    qdev_init_gpio_out_named(dev, &s->usb_dev_reset, "usb-dev-reset", 1);
    qdev_init_gpio_out_named(dev, s->usb_host_reset, "usb-host-reset",
                            CMU_USB_COUNT);
    qdev_init_gpio_out_named(dev, s->usb_phy_reset, "usb-phy-reset",
                            CMU_USB_COUNT);
    for (unsigned index = 0; index < CMU_SDMC_COUNT; index++) {
        g_autofree char *name = g_strdup_printf("sdmc%u", index);

        s->sdmc[index] = qdev_init_clock_out(dev, name);
    }
    qdev_init_gpio_out_named(dev, s->sdmc_reset, "sdmc-reset", CMU_SDMC_COUNT);
    for (unsigned index = 0; index < CMU_GMAC_COUNT; index++) {
        g_autofree char *name = g_strdup_printf("gmac%u", index);

        s->gmac[index] = qdev_init_clock_out(dev, name);
    }
    qdev_init_gpio_out_named(dev, s->gmac_reset, "gmac-reset", CMU_GMAC_COUNT);
    for (unsigned index = 0; index < CMU_MCAN_COUNT; index++) {
        g_autofree char *name = g_strdup_printf("mcan%u", index);

        s->mcan[index] = qdev_init_clock_out(dev, name);
    }
    qdev_init_gpio_out_named(dev, s->mcan_reset, "mcan-reset", CMU_MCAN_COUNT);
    for (unsigned index = 0; index < CMU_XPWM_COUNT; index++) {
        g_autofree char *name = g_strdup_printf("xpwm%u", index);

        s->xpwm[index] = qdev_init_clock_out(dev, name);
    }
    qdev_init_gpio_out_named(dev, s->xpwm_reset, "xpwm-reset", CMU_XPWM_COUNT);
    for (unsigned index = 0; index < CMU_GPT_COUNT; index++) {
        g_autofree char *name = g_strdup_printf("gpt%u", index);

        s->gpt[index] = qdev_init_clock_out(dev, name);
    }
    qdev_init_gpio_out_named(dev, s->gpt_reset, "gpt-reset", CMU_GPT_COUNT);
    for (unsigned index = 0; index < CMU_UART_COUNT; index++) {
        g_autofree char *name = g_strdup_printf("uart%u", index);

        s->uart[index] = qdev_init_clock_out(dev, name);
    }
    qdev_init_gpio_out_named(dev, s->uart_reset, "uart-reset", CMU_UART_COUNT);
    qdev_init_gpio_out_named(dev, s->qspi_enable, "qspi-enable",
                            CMU_QSPI_COUNT);
    qdev_init_gpio_out_named(dev, s->qspi_reset, "qspi-reset", CMU_QSPI_COUNT);
    qdev_init_gpio_out_named(dev, s->ddr_apb_reset, "ddr-apb-reset", 2);
    qdev_init_gpio_out_named(dev, &s->ce_reset, "ce-reset", 1);
    qdev_init_gpio_out_named(dev, &s->rtc_enable, "rtc-enable", 1);
    qdev_init_gpio_out_named(dev, &s->gtc_reset, "gtc-reset", 1);
    qdev_init_gpio_out_named(dev, &s->adcim_reset, "adcim-reset", 1);
    qdev_init_gpio_out_named(dev, &s->gpai_reset, "gpai-reset", 1);
    qdev_init_gpio_out_named(dev, &s->rtp_reset, "rtp-reset", 1);
    qdev_init_gpio_out_named(dev, &s->ths_reset, "ths-reset", 1);
    qdev_init_gpio_out_named(dev, &s->audio_reset, "audio-reset", 1);
    qdev_init_gpio_out_named(dev, &s->ve_reset, "ve-reset", 1);
    qdev_init_gpio_out_named(dev, &s->artvg_reset, "artvg-reset", 1);
    qdev_init_gpio_out_named(dev, &s->de_reset, "de-reset", 1);
    qdev_init_gpio_out_named(dev, &s->lcd0_reset, "lcd0-reset", 1);
    qdev_init_gpio_out_named(dev, &s->dsi0_reset, "dsi0-reset", 1);
    qdev_init_gpio_out_named(dev, &s->dvp_reset, "dvp-reset", 1);
    qdev_init_gpio_out_named(dev, &s->dphy0_reset, "dphy0-reset", 1);
    qdev_init_gpio_out_named(dev, &s->pwmcs_reset, "pwmcs-reset", 1);
    qdev_init_gpio_out_named(dev, &s->mtop_reset, "mtop-reset", 1);
    qdev_init_gpio_out_named(dev, &s->mtop_axi_enable, "mtop-axi-enable", 1);
    qdev_init_gpio_out_named(dev, s->dma_reset, "dma-reset", CMU_DMA_COUNT);
    qdev_init_gpio_out_named(dev, s->dma_axi_enable, "dma-axi-enable",
                            CMU_DMA_COUNT);
}

static void cmu_v31_reset(Object *obj, ResetType type)
{
    ArtInChipCMUV31State *s = ARTINCHIP_CMU_V31(obj);

    memset(s->regs, 0, sizeof(s->regs));
    if (s->rt_domain) {
        s->regs[PRCM_CPU_ENTRY / 4] = PRCM_CPU_ENTRY_RESET;
        s->regs[PRCM_RTC / 4] = CMU_APB;
        s->regs[PRCM_GTC / 4] = CMU_APB | CMU_RESET_N;
        s->regs[PRCM_AHB / 4] = 2;
        s->regs[PRCM_PLL_INT / 4] = 0x08003100;
        s->regs[PRCM_PLL_COM / 4] = 9;
        s->regs[0xf0c / 4] = 3;
    } else {
        s->regs[CMU_CPU0 / 4] = 0x01030000;
        s->regs[CMU_SYSCFG / 4] = CMU_APB;
        s->regs[0xe00 / 4] = 0x00320000;
        s->regs[0xf00 / 4] = 0x08003100;
        s->regs[0xf10 / 4] = 0x08003100;
        s->regs[0xf80 / 4] = 0x08002000;
        s->regs[0xf90 / 4] = 0x08002810;
        s->regs[0xfa0 / 4] = 0x08006201;
        s->regs[0xf0c / 4] = 3;
        s->regs[0xf1c / 4] = 3;
        s->regs[0xf8c / 4] = 3;
        s->regs[0xf9c / 4] = 3;
        s->regs[0xfac / 4] = 3;
    }
    cmu_v31_update(s);
}

static int cmu_v31_post_load(void *opaque, int version)
{
    cmu_v31_update(opaque);
    return 0;
}

static const VMStateDescription vmstate_cmu_v31 = {
    .name = TYPE_ARTINCHIP_CMU_V31,
    .version_id = 2,
    .minimum_version_id = 1,
    .post_load = cmu_v31_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, ArtInChipCMUV31State, CMU_SIZE / 4),
        VMSTATE_BOOL_V(usb_pll, ArtInChipCMUV31State, 2),
        VMSTATE_END_OF_LIST()
    },
};

static const Property cmu_v31_properties[] = {
    DEFINE_PROP_BOOL("rt-domain", ArtInChipCMUV31State, rt_domain, false),
    DEFINE_PROP_LINK("cpu1", ArtInChipCMUV31State, cpu1, TYPE_CPU, CPUState *),
};

static void cmu_v31_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    RESETTABLE_CLASS(klass)->phases.hold = cmu_v31_reset;
    dc->vmsd = &vmstate_cmu_v31;
    dc->user_creatable = false;
    device_class_set_props(dc, cmu_v31_properties);
}

static const TypeInfo cmu_v31_info = {
    .name = TYPE_ARTINCHIP_CMU_V31,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ArtInChipCMUV31State),
    .instance_init = cmu_v31_init,
    .class_init = cmu_v31_class_init,
};

static void cmu_v31_register_types(void)
{
    type_register_static(&cmu_v31_info);
}

type_init(cmu_v31_register_types)
