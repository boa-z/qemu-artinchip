/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/core/clock.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/misc/artinchip_cmu.h"
#include "hw/ssi/artinchip_qspi.h"
#include "migration/vmstate.h"

#define CMU_PLL_INT1    0x004
#define CMU_PLL_FRA0    0x020
#define CMU_PLL_FRA1    0x024
#define CMU_PLL_FRA2    0x028
#define CMU_PLL_FRA0_CFG 0x060
#define CMU_PLL_FRA1_CFG 0x064
#define CMU_PLL_FRA2_CFG 0x068
#define CMU_PLL_FRA1_SDM 0x084
#define CMU_PLL_FRA2_SDM 0x088
#define CMU_PLL_IN      0x0a4
#define CMU_APB1        0x124
#define CMU_WDT         0x20c
#define CMU_WDT_WRITE_DISABLE BIT(28)
#define CMU_DDR         0x210
#define CMU_AUDIO_SCLK  0x230
#define CMU_PWMCS_SDFM  0x240
#define CMU_DISP        0x220
#define CMU_DMA         0x410
#define CMU_DCE         0x414
#define CMU_CE          0x418
#define CMU_USBD        0x41c
#define CMU_USBH0       0x420
#define CMU_USBH1       0x424
#define CMU_USB_PHY0    0x430
#define CMU_USB_PHY1    0x434
#define CMU_GMAC0       0x440
#define CMU_GMAC1       0x444
#define CMU_XSPI        0x45c
#define CMU_QSPI0       0x460
#define CMU_QSPI3       0x46c
#define CMU_SDMC0       0x470
#define CMU_SDMC2       0x478
#define CMU_SYSCFG      0x800
#define CMU_SPIENC      0x810
#define CMU_PWMCS       0x814
#define CMU_PWM         0x990
#define CMU_PSADC       0x818
#define CMU_MTOP        0x81c
#define CMU_I2S0        0x820
#define CMU_I2S1        0x824
#define CMU_CODEC       0x830
#define CMU_GPIO        0x83c
#define CMU_UART0       0x840
#define CMU_UART7       0x85c
#define CMU_RGB         0x880
#define CMU_LVDS        0x884
#define CMU_DVP         0x890
#define CMU_DE          0x8c0
#define CMU_GE          0x8c4
#define CMU_VE          0x8c8
#define CMU_SID         0x904
#define CMU_RTC         0x908
#define CMU_GTC         0x90c
#define CMU_I2C0        0x960
#define CMU_I2C1        0x964
#define CMU_CAN0        0x980
#define CMU_CAN1        0x984
#define CMU_ADCIM       0x9a0
#define CMU_GPAI        0x9a4
#define CMU_RTP         0x9a8
#define CMU_TSEN        0x9ac
#define CMU_CIR         0x9b0
#define CMU_VERSION     0xffc
#define CMU_SIZE        0x1000
#define CMU_BUS_ENABLE  BIT(12)
#define CMU_MOD_ENABLE  BIT(8)
#define CMU_RESET_N     BIT(13)
#define CMU_BUS_MASK    (CMU_BUS_ENABLE | CMU_RESET_N)
#define CMU_ADCIM_MASK  (CMU_BUS_MASK | CMU_MOD_ENABLE)
#define CMU_SID_MASK    (CMU_BUS_ENABLE | CMU_MOD_ENABLE)
#define CMU_MOD_MASK    (CMU_MOD_ENABLE | CMU_RESET_N)
#define CMU_AUDIO_PLL_FRA0 BIT(8)
#define CMU_AUDIO_DIV_MASK 0x1f
#define CMU_UART_MASK   (CMU_BUS_MASK | CMU_MOD_ENABLE | MAKE_64BIT_MASK(0, 5))
#define CMU_QSPI_MASK   (CMU_BUS_MASK | CMU_MOD_ENABLE | MAKE_64BIT_MASK(0, 5))
#define CMU_GMAC_MASK   (CMU_BUS_MASK | CMU_MOD_ENABLE | MAKE_64BIT_MASK(0, 5))
#define CMU_DE_MASK     (CMU_BUS_MASK | CMU_MOD_ENABLE | MAKE_64BIT_MASK(0, 5))
#define CMU_PLL_ENABLE  BIT(16)
#define CMU_PLL_LOCK    BIT(17)
#define CMU_PLL_SYS_OUT BIT(18)
#define CMU_PLL_FACTOR_M_ENABLE BIT(19)
#define CMU_PLL_OUT     BIT(20)
#define CMU_PLL_FRAC_ENABLE BIT(20)
#define CMU_PLL_FRAC_MASK 0x1ffff
#define CMU_PLL_SDM_ENABLE BIT(31)
#define CMU_PLL_REG_GATE BIT(31)
#define CMU_PLL_POWER   (BIT(31) | BIT(0))
#define CMU_DDR_MASK    0x1fff1f
#define CMU_DDRC_APB_CLOCK_ENABLE BIT(10)
#define CMU_DDRC_APB_RESET_N BIT(11)
#define CMU_DDR_PHY_CLOCK_ENABLE BIT(12)
#define CMU_DDR_PHY_RESET_N BIT(13)
#define CMU_DDR_PHY_APB_CLOCK_ENABLE BIT(14)
#define CMU_DDR_PHY_APB_RESET_N BIT(15)
#define CMU_PLL_INT1_INDEX 1
#define CMU_PLL_FRA0_INDEX 2
#define CMU_PLL_FRA0_CFG_INDEX 5
#define CMU_PLL_COMMON_INDEX 7
#define CMU_APB0_INDEX 10

static const struct {
    hwaddr offset;
    uint32_t reset;
    uint32_t mask;
} cmu_boot_registers[] = {
    { 0x000, 0x88001400, 0x9f1dff31 },
    [CMU_PLL_INT1_INDEX] = { CMU_PLL_INT1, 0x88003100, 0x9f1dff31 },
    [CMU_PLL_FRA0_INDEX] = { CMU_PLL_FRA0, 0x88002900, 0x9f1dff31 },
    { 0x040, 0x240c4040, 0x773f7f7f },
    { 0x044, 0x240c4040, 0x773f7f7f },
    [CMU_PLL_FRA0_CFG_INDEX] = { CMU_PLL_FRA0_CFG, 0, 0x0111ffff },
    { 0x080, 0, 0xfff7ffff },
    [CMU_PLL_COMMON_INDEX] = { 0x0a0, 0x80000009, 0x8000000f },
    { 0x100, 0, 0x0000011f },
    { 0x110, 0, 0x0000011f },
    [CMU_APB0_INDEX] = { 0x120, 0, 0x0000011f },
    { 0x200, 0x00010000, 0x001f031f },
};

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipCMUState, ARTINCHIP_CMU)

struct ArtInChipCMUState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    Clock *dma_clock;
    Clock *dce_clock;
    Clock *cir_clock;
    Clock *ce_clock;
    Clock *usbd_clock;
    Clock *dvp_clock;
    Clock *usb_host_clock[2];
    Clock *usb_phy_clock[2];
    Clock *gmac_clock[2];
    Clock *gtc_clock;
    Clock *wdt_bus_clock;
    Clock *wdt_clock;
    Clock *syscfg_clock;
    Clock *adcim_bus_clock;
    Clock *adcim_clock;
    Clock *gpai_clock;
    Clock *rtp_clock;
    Clock *tsen_clock;
    Clock *psadc_bus_clock;
    Clock *psadc_clock;
    Clock *pwmcs_bus_clock;
    Clock *pwmcs_module_clock;
    Clock *pwm_clock;
    Clock *sid_bus_clock;
    Clock *sid_module_clock;
    Clock *spienc_bus_clock;
    Clock *spienc_clock;
    Clock *de_bus_clock;
    Clock *de_pixel_clock;
    Clock *lvds_clock;
    Clock *rgb_clock;
    Clock *ge_clock;
    Clock *ve_clock;
    Clock *i2s_bus_clock[2];
    Clock *i2s_module_clock[2];
    Clock *codec_bus_clock;
    Clock *codec_module_clock;
    Clock *can_clock[2];
    Clock *sdmc_clock[3];
    Clock *sdmc_module_clock[3];
    Clock *qspi_clock[ARTINCHIP_D21X_QSPI_COUNT];
    Clock *xspi_clock;
    Clock *xspi_bus_clock;
    Clock *uart_clock[4];
    Clock *i2c_clock[2];
    Clock *mtop_clock;
    Clock *gpio_clock;
    qemu_irq gtc_reset;
    qemu_irq wdt_reset;
    qemu_irq gpio_reset;
    qemu_irq xspi_reset;
    qemu_irq rtc_bus_enable;
    qemu_irq ddrc_apb_clock_enable;
    qemu_irq ddrc_apb_reset;
    qemu_irq ddr_phy_clock_enable;
    qemu_irq ddr_phy_reset;
    qemu_irq ddr_phy_apb_clock_enable;
    qemu_irq ddr_phy_apb_reset;
    qemu_irq syscfg_reset;
    qemu_irq dma_reset;
    qemu_irq dce_reset;
    qemu_irq spienc_reset;
    qemu_irq cir_reset;
    qemu_irq ce_reset;
    qemu_irq usbd_reset;
    qemu_irq dvp_reset;
    qemu_irq usb_host_reset[2];
    qemu_irq usb_phy_reset[2];
    qemu_irq gmac_reset[2];
    qemu_irq adcim_reset;
    qemu_irq gpai_reset;
    qemu_irq rtp_reset;
    qemu_irq tsen_reset;
    qemu_irq psadc_reset;
    qemu_irq pwmcs_reset;
    qemu_irq pwm_reset;
    qemu_irq de_reset;
    qemu_irq lvds_reset;
    qemu_irq rgb_reset;
    qemu_irq ge_reset;
    qemu_irq ve_reset;
    qemu_irq i2s_reset[2];
    qemu_irq codec_reset;
    qemu_irq can_reset[2];
    qemu_irq sdmc_reset[3];
    qemu_irq qspi_bus_enable[ARTINCHIP_D21X_QSPI_COUNT];
    qemu_irq qspi_reset[ARTINCHIP_D21X_QSPI_COUNT];
    qemu_irq uart_reset[4];
    qemu_irq i2c_reset[2];
    qemu_irq mtop_reset;
    qemu_irq mtop_enable;
    uint32_t gpio;
    uint32_t uart[8];
    uint32_t gtc;
    uint32_t rtc;
    uint32_t syscfg;
    uint32_t dma;
    uint32_t dce;
    uint32_t spienc;
    uint32_t cir;
    uint32_t ce;
    uint32_t usbd;
    uint32_t dvp;
    uint32_t adcim;
    uint32_t gpai;
    uint32_t rtp;
    uint32_t tsen;
    uint32_t psadc;
    uint32_t pwmcs;
    uint32_t pwmcs_sdfm;
    uint32_t pwm;
    bool pwmcs_v11;
    uint32_t usb_host[2];
    uint32_t usb_phy[2];
    uint32_t gmac[2];
    uint32_t sid;
    uint32_t de;
    uint32_t lvds;
    uint32_t rgb;
    uint32_t ge;
    uint32_t ve;
    uint32_t i2s[2];
    uint32_t audio_sclk;
    bool d13x_audio_clock;
    uint32_t codec;
    uint32_t can[2];
    uint32_t sdmc[3];
    uint32_t disp;
    uint32_t ddr;
    uint32_t boot_registers[ARRAY_SIZE(cmu_boot_registers)];
    uint32_t pll_fra1;
    uint32_t pll_fra1_cfg;
    uint32_t pll_fra1_sdm;
    uint32_t pll_fra2;
    uint32_t pll_fra2_cfg;
    uint32_t pll_fra2_sdm;
    uint32_t qspi[ARTINCHIP_D21X_QSPI_COUNT];
    uint32_t xspi;
    bool d12x;
    bool d21x;
    uint32_t i2c[2];
    uint32_t mtop;
    uint32_t pll_in;
    uint32_t wdt;
};

static uint64_t artinchip_cmu_pll_fra0_rate(ArtInChipCMUState *s)
{
    uint32_t pll = s->boot_registers[CMU_PLL_FRA0_INDEX];
    uint32_t frac = s->boot_registers[CMU_PLL_FRA0_CFG_INDEX];
    uint32_t power = s->boot_registers[CMU_PLL_COMMON_INDEX];
    const uint32_t enabled = CMU_PLL_REG_GATE | CMU_PLL_ENABLE | CMU_PLL_SYS_OUT;
    uint64_t rate = 24000000;

    if (pll & CMU_PLL_OUT) {
        if ((pll & enabled) == enabled &&
            (power & CMU_PLL_POWER) == CMU_PLL_POWER) {
            unsigned multiplier = extract32(pll, 8, 8) + 1;
            unsigned divisor = extract32(pll, 0, 1) + 1;

            if (pll & CMU_PLL_FACTOR_M_ENABLE) {
                divisor *= extract32(pll, 4, 2) + 1;
            }
            rate = rate * multiplier / divisor;
            if (frac & CMU_PLL_FRAC_ENABLE) {
                rate += 24000000ULL * (frac & CMU_PLL_FRAC_MASK) /
                        (divisor * CMU_PLL_FRAC_MASK);
            }
        } else {
            rate = 0;
        }
    }
    return rate;
}

static void artinchip_cmu_update_xspi(ArtInChipCMUState *s)
{
    uint64_t rate = artinchip_cmu_pll_fra0_rate(s) /
                    (extract32(s->xspi, 0, 5) + 1);

    clock_update_hz(s->xspi_bus_clock,
                    (s->xspi & CMU_BUS_MASK) == CMU_BUS_MASK ? 24000000 : 0);
    clock_update(s->xspi_clock,
                 (s->xspi & CMU_MOD_MASK) == CMU_MOD_MASK ?
                 CLOCK_PERIOD_FROM_HZ(rate) : 0);
}

static uint64_t artinchip_cmu_storage_rate(ArtInChipCMUState *s, uint32_t value)
{
    if ((value & CMU_MOD_MASK) != CMU_MOD_MASK) {
        return 0;
    }
    return s->d12x ? artinchip_cmu_pll_fra0_rate(s) /
                     (extract32(value, 0, 5) + 1) : 24000000;
}

static void artinchip_cmu_update_qspi(ArtInChipCMUState *s, unsigned index)
{
    uint32_t value = s->qspi[index];

    qemu_set_irq(s->qspi_bus_enable[index],
                 (value & CMU_BUS_MASK) == CMU_BUS_MASK);
    clock_update_hz(s->qspi_clock[index], artinchip_cmu_storage_rate(s, value));
}

static void artinchip_cmu_update_sdmc(ArtInChipCMUState *s, unsigned index)
{
    uint32_t value = s->sdmc[index];

    clock_update_hz(s->sdmc_clock[index],
                    (value & CMU_BUS_MASK) == CMU_BUS_MASK ? 24000000 : 0);
    if (s->d12x) {
        clock_update_hz(s->sdmc_module_clock[index],
                        artinchip_cmu_storage_rate(s, value));
    }
}

static void artinchip_cmu_update_sid(ArtInChipCMUState *s)
{
    clock_update_hz(s->sid_bus_clock, s->sid & CMU_BUS_ENABLE ? 24000000 : 0);
    clock_update_hz(s->sid_module_clock,
                    s->sid & CMU_MOD_ENABLE ? 24000000 : 0);
}

static void artinchip_cmu_update_spienc(ArtInChipCMUState *s)
{
    clock_update_hz(s->spienc_bus_clock,
                    (s->spienc & CMU_BUS_MASK) == CMU_BUS_MASK ? 24000000 : 0);
    clock_update_hz(s->spienc_clock,
                    (s->spienc & CMU_MOD_MASK) == CMU_MOD_MASK ? 24000000 : 0);
}

static uint64_t artinchip_cmu_pll_int1_rate(ArtInChipCMUState *s)
{
    uint32_t pll = s->boot_registers[CMU_PLL_INT1_INDEX];
    uint64_t rate = 24000000;

    if (pll & CMU_PLL_OUT) {
        unsigned multiplier = extract32(pll, 8, 8) + 1;
        unsigned divisor = (extract32(pll, 0, 1) + 1) *
                           (extract32(pll, 4, 2) + 1);
        uint32_t pll_enable = CMU_PLL_ENABLE | CMU_PLL_SYS_OUT;

        rate = (pll & pll_enable) == pll_enable ?
               rate * multiplier / divisor : 0;
    }
    return rate;
}

static void artinchip_cmu_update_pwmcs(ArtInChipCMUState *s)
{
    uint32_t divider = s->pwmcs_v11 ? s->pwmcs_sdfm : s->pwmcs;
    uint64_t rate = artinchip_cmu_pll_int1_rate(s) /
                    (extract32(divider, 0, 5) + 1);

    clock_update_hz(s->pwmcs_bus_clock,
                    (s->pwmcs & CMU_BUS_MASK) == CMU_BUS_MASK ? 24000000 : 0);
    clock_update_hz(s->pwmcs_module_clock,
                    (s->pwmcs & CMU_MOD_MASK) == CMU_MOD_MASK ? rate : 0);
}

static void artinchip_cmu_update_pwm(ArtInChipCMUState *s)
{
    uint32_t mask = CMU_MOD_MASK | CMU_BUS_ENABLE;
    uint64_t rate = s->d12x ? 24000000 : artinchip_cmu_pll_int1_rate(s) /
                    (extract32(s->pwm, 0, 5) + 1);

    clock_update_hz(s->pwm_clock, (s->pwm & mask) == mask ? rate : 0);
}

static void artinchip_cmu_update_wdt(ArtInChipCMUState *s)
{
    clock_update_hz(s->wdt_bus_clock,
                    (s->wdt & CMU_BUS_MASK) == CMU_BUS_MASK ? 24000000 : 0);
    clock_update_hz(s->wdt_clock,
                    (s->wdt & CMU_MOD_MASK) == CMU_MOD_MASK ? 32000 : 0);
}

static void artinchip_cmu_update_d12x(ArtInChipCMUState *s)
{
    uint64_t pll = artinchip_cmu_pll_int1_rate(s);
    uint32_t apb0 = s->boot_registers[CMU_APB0_INDEX];
    uint64_t mtop_rate = apb0 & BIT(8) ? pll / ((apb0 & 0x1f) + 1) :
                                         24000000;
    bool mtop_enabled = (s->mtop & CMU_BUS_MASK) == CMU_BUS_MASK;

    for (unsigned index = 0; index < ARRAY_SIZE(s->uart_clock); index++) {
        uint32_t reg = s->uart[index];
        unsigned divisor = (reg & 0x1f) + 1;

        clock_update_hz(s->uart_clock[index],
                        (reg & (CMU_BUS_MASK | CMU_MOD_ENABLE)) ==
                        (CMU_BUS_MASK | CMU_MOD_ENABLE) ? pll / divisor : 0);
    }
    for (unsigned index = 0; index < ARRAY_SIZE(s->i2c_clock); index++) {
        clock_update_hz(s->i2c_clock[index],
                        s->i2c[index] == CMU_BUS_MASK ? 24000000 : 0);
    }
    clock_update_hz(s->mtop_clock, mtop_enabled ? mtop_rate : 0);
    clock_update_hz(s->gpio_clock,
                    s->gpio == CMU_BUS_MASK ? mtop_rate : 0);
    clock_update_hz(s->dce_clock, s->dce == CMU_BUS_MASK ? 24000000 : 0);
    artinchip_cmu_update_spienc(s);
    clock_update_hz(s->cir_clock, s->cir == CMU_BUS_MASK ? 24000000 : 0);
    qemu_set_irq(s->mtop_enable, mtop_enabled);
}

static void artinchip_cmu_update_ddr(ArtInChipCMUState *s)
{
    qemu_set_irq(s->ddrc_apb_clock_enable,
                 !!(s->ddr & CMU_DDRC_APB_CLOCK_ENABLE));
    qemu_set_irq(s->ddrc_apb_reset, !(s->ddr & CMU_DDRC_APB_RESET_N));
    qemu_set_irq(s->ddr_phy_clock_enable,
                 !!(s->ddr & CMU_DDR_PHY_CLOCK_ENABLE));
    qemu_set_irq(s->ddr_phy_reset, !(s->ddr & CMU_DDR_PHY_RESET_N));
    qemu_set_irq(s->ddr_phy_apb_clock_enable,
                 !!(s->ddr & CMU_DDR_PHY_APB_CLOCK_ENABLE));
    qemu_set_irq(s->ddr_phy_apb_reset, !(s->ddr & CMU_DDR_PHY_APB_RESET_N));
}

static void artinchip_cmu_update_display(ArtInChipCMUState *s)
{
    uint32_t pll = s->pll_fra2;
    uint32_t div = s->disp;
    uint64_t rate = 24000000;
    unsigned mode = extract32(div, 12, 2);

    clock_update_hz(s->de_bus_clock,
                    (s->de & CMU_BUS_MASK) == CMU_BUS_MASK ? 24000000 : 0);
    if (pll & CMU_PLL_OUT) {
        unsigned integer = extract32(pll, 8, 8) + 1;
        unsigned prediv = extract32(pll, 0, 1) + 1;
        unsigned postdiv = extract32(pll, 4, 2) + 1;

        rate = pll & CMU_PLL_ENABLE ? rate * integer / (prediv * postdiv) : 0;
    }
    rate >>= extract32(div, 0, 3);
    switch (mode) {
    case 0:
        rate >>= extract32(div, 10, 2);
        rate /= extract32(div, 4, 5) + 1;
        break;
    case 1:
    case 2:
        rate = rate * 2 / (5 + 2 * mode);
        break;
    default:
        rate = 0;
        break;
    }
    clock_update_hz(s->de_pixel_clock,
                    (s->de & CMU_MOD_MASK) == CMU_MOD_MASK ? rate : 0);
    clock_update_hz(s->lvds_clock,
                    (s->lvds & (CMU_BUS_MASK | CMU_MOD_ENABLE)) ==
                    (CMU_BUS_MASK | CMU_MOD_ENABLE) ? rate : 0);
    clock_update_hz(s->rgb_clock,
                    (s->rgb & (CMU_BUS_MASK | CMU_MOD_ENABLE)) ==
                    (CMU_BUS_MASK | CMU_MOD_ENABLE) ? rate : 0);
}

static void artinchip_cmu_update_i2s(ArtInChipCMUState *s)
{
    uint32_t pll = s->pll_fra1;
    uint64_t rate = 24000000;

    if (s->d13x_audio_clock) {
        rate = artinchip_cmu_pll_int1_rate(s) /
               (49 + 4 * s->audio_sclk);
    } else if (pll & CMU_PLL_OUT) {
        unsigned multiplier = extract32(pll, 8, 8) + 1;
        unsigned postdiv = extract32(pll, 4, 2);
        unsigned divisor = (extract32(pll, 0, 1) + 1) * (postdiv + 1);
        uint32_t pll_enable = CMU_PLL_ENABLE | CMU_PLL_SYS_OUT |
                              CMU_PLL_REG_GATE;
        unsigned fraction = s->pll_fra1_cfg & CMU_PLL_FRAC_MASK;
        bool fractional = (s->pll_fra1_cfg & CMU_PLL_FRAC_ENABLE) &&
                          (s->pll_fra1_sdm & CMU_PLL_SDM_ENABLE);

        rate = (pll & pll_enable) == pll_enable &&
               (!postdiv || (pll & CMU_PLL_FACTOR_M_ENABLE)) ?
               rate / divisor : 0;
        rate = rate * multiplier +
               (fractional ? rate * fraction / CMU_PLL_FRAC_MASK : 0);
    }

    for (unsigned index = 0; index < ARRAY_SIZE(s->i2s); index++) {
        uint32_t value = s->i2s[index];
        unsigned divisor = s->d13x_audio_clock ? 1 :
                           extract32(value, 0, 5) + 1;

        clock_update_hz(s->i2s_bus_clock[index],
                        (value & CMU_BUS_MASK) == CMU_BUS_MASK ? 24000000 : 0);
        clock_update_hz(s->i2s_module_clock[index],
                        (value & CMU_MOD_MASK) == CMU_MOD_MASK ?
                        rate / divisor : 0);
    }
}

static void artinchip_cmu_update_codec(ArtInChipCMUState *s)
{
    uint32_t value = s->codec;
    uint64_t rate = 24576000;

    if (s->d12x) {
        rate = s->audio_sclk & CMU_AUDIO_PLL_FRA0 ?
               artinchip_cmu_pll_fra0_rate(s) :
               artinchip_cmu_pll_int1_rate(s);
        rate /= (s->audio_sclk & CMU_AUDIO_DIV_MASK) + 1;
    }

    clock_update_hz(s->codec_bus_clock,
                    (value & CMU_BUS_MASK) == CMU_BUS_MASK ? 24000000 : 0);
    clock_update_hz(s->codec_module_clock,
                    (value & CMU_MOD_MASK) == CMU_MOD_MASK ? rate : 0);
}

static uint64_t artinchip_cmu_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipCMUState *s = opaque;

    switch (offset) {
    case CMU_PLL_FRA1:
        return s->pll_fra1 |
               ((s->pll_fra1 & (CMU_PLL_ENABLE | CMU_PLL_REG_GATE)) ==
                (CMU_PLL_ENABLE | CMU_PLL_REG_GATE) ? CMU_PLL_LOCK : 0);
    case CMU_PLL_FRA1_CFG:
        return s->pll_fra1_cfg;
    case CMU_PLL_FRA1_SDM:
        return s->pll_fra1_sdm;
    case CMU_PLL_FRA2:
        return s->pll_fra2 | (s->pll_fra2 & CMU_PLL_ENABLE ? CMU_PLL_LOCK : 0);
    case CMU_PLL_FRA2_CFG:
        return s->pll_fra2_cfg;
    case CMU_PLL_FRA2_SDM:
        return s->pll_fra2_sdm;
    case CMU_DDR:
        return s->ddr;
    case CMU_DISP:
        return s->disp;
    case CMU_DVP:
        return s->dvp;
    case CMU_USBD:
        return s->usbd;
    case CMU_DE:
        return s->de;
    case CMU_RGB:
        return s->rgb;
    case CMU_LVDS:
        return s->lvds;
    case CMU_GE:
        return s->ge;
    case CMU_VE:
        return s->ve;
    case CMU_DMA:
        return s->dma;
    case CMU_DCE:
        return s->dce;
    case CMU_CE:
        return s->ce;
    case CMU_USBH0 ... CMU_USBH1:
        return s->usb_host[(offset - CMU_USBH0) / 4];
    case CMU_USB_PHY0 ... CMU_USB_PHY1:
        return s->usb_phy[(offset - CMU_USB_PHY0) / 4];
    case CMU_GMAC0 ... CMU_GMAC1:
        return s->gmac[(offset - CMU_GMAC0) / 4];
    case CMU_XSPI:
        return s->xspi;
    case CMU_QSPI0 ... CMU_QSPI3:
        return s->qspi[(offset - CMU_QSPI0) / 4];
    case CMU_SDMC0 ... CMU_SDMC2:
        return s->sdmc[(offset - CMU_SDMC0) / 4];
    case CMU_SYSCFG:
        return s->syscfg;
    case CMU_SPIENC:
        return s->spienc;
    case CMU_PWMCS:
        return s->pwmcs;
    case CMU_PWMCS_SDFM:
        return s->pwmcs_sdfm;
    case CMU_PWM:
        return s->pwm;
    case CMU_I2S0:
    case CMU_I2S1:
        return s->i2s[(offset - CMU_I2S0) / 4];
    case CMU_AUDIO_SCLK:
        return s->audio_sclk;
    case CMU_CODEC:
        return s->codec;
    case CMU_GPIO:
        return s->gpio;
    case CMU_UART0 ... CMU_UART7:
        return s->uart[(offset - CMU_UART0) / 4];
    case CMU_RTC:
        return s->rtc;
    case CMU_SID:
        return s->sid;
    case CMU_GTC:
        return s->gtc;
    case CMU_CAN0 ... CMU_CAN1:
        return s->can[(offset - CMU_CAN0) / 4];
    case CMU_ADCIM:
        return s->adcim;
    case CMU_GPAI:
        return s->gpai;
    case CMU_RTP:
        return s->rtp;
    case CMU_TSEN:
        return s->tsen;
    case CMU_CIR:
        return s->cir;
    case CMU_PSADC:
        return s->psadc;
    case CMU_VERSION:
        return s->d12x ? 0x102 : 0x100;
    case CMU_PLL_IN:
        return s->pll_in;
    case CMU_APB1:
        return 0;
    case CMU_WDT:
        return s->wdt;
    case CMU_MTOP:
        return s->mtop;
    case CMU_I2C0 ... CMU_I2C1:
        return s->i2c[(offset - CMU_I2C0) / 4];
    default:
        for (size_t index = 0; index < ARRAY_SIZE(cmu_boot_registers);
             index++) {
            if (offset == cmu_boot_registers[index].offset) {
                uint32_t value = s->boot_registers[index];
                uint32_t lock = CMU_PLL_REG_GATE | CMU_PLL_ENABLE;

                uint32_t power = s->boot_registers[CMU_PLL_COMMON_INDEX];

                if (offset <= 0x020 && (value & lock) == lock &&
                    (power & CMU_PLL_POWER) == CMU_PLL_POWER) {
                    value |= CMU_PLL_LOCK;
                }
                return value;
            }
        }
        qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        return 0;
    }
}

static void artinchip_cmu_write(void *opaque, hwaddr offset, uint64_t value,
                                unsigned size)
{
    ArtInChipCMUState *s = opaque;
    uint32_t old;

    switch (offset) {
    case CMU_PLL_FRA1:
        s->pll_fra1 = value & 0x9f1dff31;
        artinchip_cmu_update_i2s(s);
        break;
    case CMU_SPIENC:
        if (s->d12x) {
            old = s->spienc;
            s->spienc = value & (CMU_BUS_MASK | CMU_MOD_ENABLE);
            artinchip_cmu_update_spienc(s);
            if ((old & CMU_RESET_N) && !(s->spienc & CMU_RESET_N)) {
                qemu_irq_pulse(s->spienc_reset);
            }
        }
        break;
    case CMU_PLL_FRA1_CFG:
        s->pll_fra1_cfg = value & 0x0111ffff;
        artinchip_cmu_update_i2s(s);
        break;
    case CMU_PLL_FRA1_SDM:
        s->pll_fra1_sdm = value & 0xfff7ffff;
        artinchip_cmu_update_i2s(s);
        break;
    case CMU_PLL_FRA2:
        s->pll_fra2 = value & ~CMU_PLL_LOCK;
        artinchip_cmu_update_display(s);
        break;
    case CMU_PLL_FRA2_CFG:
        s->pll_fra2_cfg = value;
        break;
    case CMU_PLL_FRA2_SDM:
        s->pll_fra2_sdm = value;
        break;
    case CMU_DDR:
        s->ddr = value & CMU_DDR_MASK;
        artinchip_cmu_update_ddr(s);
        break;
    case CMU_DISP:
        s->disp = value & 0x3df7;
        artinchip_cmu_update_display(s);
        break;
    case CMU_DVP:
        old = s->dvp;
        s->dvp = value & CMU_DE_MASK;
        clock_update_hz(s->dvp_clock,
                        (s->dvp & CMU_ADCIM_MASK) == CMU_ADCIM_MASK ?
                        24000000 : 0);
        if ((old & CMU_RESET_N) && !(s->dvp & CMU_RESET_N)) {
            qemu_irq_pulse(s->dvp_reset);
        }
        break;
    case CMU_USBD:
        old = s->usbd;
        s->usbd = value & CMU_BUS_MASK;
        clock_update_hz(s->usbd_clock, s->usbd == CMU_BUS_MASK ? 24000000 : 0);
        if ((old & CMU_RESET_N) && !(s->usbd & CMU_RESET_N)) {
            qemu_irq_pulse(s->usbd_reset);
        }
        break;
    case CMU_DE:
        old = s->de;
        s->de = value & CMU_DE_MASK;
        artinchip_cmu_update_display(s);
        if ((old & CMU_RESET_N) && !(s->de & CMU_RESET_N)) {
            qemu_irq_pulse(s->de_reset);
        }
        break;
    case CMU_RGB:
        old = s->rgb;
        s->rgb = value & (CMU_BUS_MASK | CMU_MOD_ENABLE);
        artinchip_cmu_update_display(s);
        if ((old & CMU_RESET_N) && !(s->rgb & CMU_RESET_N)) {
            qemu_irq_pulse(s->rgb_reset);
        }
        break;
    case CMU_LVDS:
        old = s->lvds;
        s->lvds = value & (CMU_BUS_MASK | CMU_MOD_ENABLE);
        artinchip_cmu_update_display(s);
        if ((old & CMU_RESET_N) && !(s->lvds & CMU_RESET_N)) {
            qemu_irq_pulse(s->lvds_reset);
        }
        break;
    case CMU_GE:
        old = s->ge;
        s->ge = value & CMU_DE_MASK;
        clock_update_hz(s->ge_clock,
                        (s->ge & (CMU_BUS_MASK | CMU_MOD_ENABLE)) ==
                        (CMU_BUS_MASK | CMU_MOD_ENABLE) ? 24000000 : 0);
        if ((old & CMU_RESET_N) && !(s->ge & CMU_RESET_N)) {
            qemu_irq_pulse(s->ge_reset);
        }
        break;
    case CMU_VE:
        old = s->ve;
        s->ve = value & CMU_DE_MASK;
        clock_update_hz(s->ve_clock,
                        (s->ve & (CMU_BUS_MASK | CMU_MOD_ENABLE)) ==
                        (CMU_BUS_MASK | CMU_MOD_ENABLE) ? 24000000 : 0);
        if ((old & CMU_RESET_N) && !(s->ve & CMU_RESET_N)) {
            qemu_irq_pulse(s->ve_reset);
        }
        break;
    case CMU_DMA:
        old = s->dma;
        s->dma = value & CMU_BUS_MASK;
        clock_update_hz(s->dma_clock, s->dma == CMU_BUS_MASK ? 24000000 : 0);
        if ((old & CMU_RESET_N) && !(s->dma & CMU_RESET_N)) {
            qemu_irq_pulse(s->dma_reset);
        }
        break;
    case CMU_DCE:
        if (s->d12x) {
            old = s->dce;
            s->dce = value & CMU_BUS_MASK;
            clock_update_hz(s->dce_clock,
                            s->dce == CMU_BUS_MASK ? 24000000 : 0);
            if ((old & CMU_RESET_N) && !(s->dce & CMU_RESET_N)) {
                qemu_irq_pulse(s->dce_reset);
            }
        }
        break;
    case CMU_CE:
        old = s->ce;
        s->ce = value & (CMU_BUS_MASK | CMU_MOD_ENABLE | 7);
        clock_update_hz(s->ce_clock,
                        (s->ce & CMU_BUS_MASK) == CMU_BUS_MASK ? 24000000 : 0);
        if ((old & CMU_RESET_N) && !(s->ce & CMU_RESET_N)) {
            qemu_irq_pulse(s->ce_reset);
        }
        break;
    case CMU_GMAC0 ... CMU_GMAC1: {
        unsigned index = (offset - CMU_GMAC0) / 4;

        old = s->gmac[index];
        s->gmac[index] = value & CMU_GMAC_MASK;
        clock_update_hz(s->gmac_clock[index],
                        (value & CMU_BUS_MASK) == CMU_BUS_MASK ? 24000000 : 0);
        if ((old & CMU_RESET_N) && !(value & CMU_RESET_N)) {
            qemu_irq_pulse(s->gmac_reset[index]);
        }
        break;
    }
    case CMU_XSPI:
        old = s->xspi;
        s->xspi = value & CMU_QSPI_MASK;
        artinchip_cmu_update_xspi(s);
        if ((old & CMU_RESET_N) && !(s->xspi & CMU_RESET_N)) {
            qemu_irq_pulse(s->xspi_reset);
        }
        break;
    case CMU_QSPI0 ... CMU_QSPI3: {
        unsigned index = (offset - CMU_QSPI0) / 4;

        old = s->qspi[index];
        s->qspi[index] = value & CMU_QSPI_MASK;
        artinchip_cmu_update_qspi(s, index);
        if ((old & CMU_RESET_N) && !(value & CMU_RESET_N)) {
            qemu_irq_pulse(s->qspi_reset[index]);
        }
        break;
    }
    case CMU_USBH0 ... CMU_USBH1: {
        unsigned index = (offset - CMU_USBH0) / 4;

        old = s->usb_host[index];
        s->usb_host[index] = value & CMU_BUS_MASK;
        clock_update_hz(s->usb_host_clock[index],
                        s->usb_host[index] == CMU_BUS_MASK ? 24000000 : 0);
        if ((old & CMU_RESET_N) && !(s->usb_host[index] & CMU_RESET_N)) {
            qemu_irq_pulse(s->usb_host_reset[index]);
        }
        break;
    }
    case CMU_USB_PHY0 ... CMU_USB_PHY1: {
        unsigned index = (offset - CMU_USB_PHY0) / 4;

        old = s->usb_phy[index];
        s->usb_phy[index] = value & CMU_MOD_MASK;
        clock_update_hz(s->usb_phy_clock[index],
                        s->usb_phy[index] == CMU_MOD_MASK ? 24000000 : 0);
        if ((old & CMU_RESET_N) && !(s->usb_phy[index] & CMU_RESET_N)) {
            qemu_irq_pulse(s->usb_phy_reset[index]);
        }
        break;
    }
    case CMU_SDMC0 ... CMU_SDMC2: {
        unsigned index = (offset - CMU_SDMC0) / 4;

        old = s->sdmc[index];
        s->sdmc[index] = value & CMU_QSPI_MASK;
        artinchip_cmu_update_sdmc(s, index);
        if ((old & CMU_RESET_N) && !(s->sdmc[index] & CMU_RESET_N)) {
            qemu_irq_pulse(s->sdmc_reset[index]);
        }
        break;
    }
    case CMU_SYSCFG:
        old = s->syscfg;
        s->syscfg = value & CMU_BUS_MASK;
        clock_update_hz(s->syscfg_clock,
                        s->syscfg == CMU_BUS_MASK ? 24000000 : 0);
        if ((old & CMU_RESET_N) && !(s->syscfg & CMU_RESET_N)) {
            qemu_irq_pulse(s->syscfg_reset);
        }
        break;
    case CMU_AUDIO_SCLK:
        if (s->d12x) {
            s->audio_sclk = value & (CMU_AUDIO_PLL_FRA0 | CMU_AUDIO_DIV_MASK);
            artinchip_cmu_update_codec(s);
        } else if (s->d13x_audio_clock) {
            s->audio_sclk = value & 1;
            artinchip_cmu_update_i2s(s);
        }
        break;
    case CMU_I2S0:
    case CMU_I2S1: {
        unsigned index = (offset - CMU_I2S0) / 4;

        old = s->i2s[index];
        s->i2s[index] = value & (s->d13x_audio_clock ?
                        CMU_ADCIM_MASK : CMU_UART_MASK);
        artinchip_cmu_update_i2s(s);
        if ((old & CMU_RESET_N) && !(s->i2s[index] & CMU_RESET_N)) {
            qemu_irq_pulse(s->i2s_reset[index]);
        }
        break;
    }
    case CMU_CODEC:
        old = s->codec;
        s->codec = value & (s->d12x ? CMU_ADCIM_MASK : CMU_UART_MASK);
        artinchip_cmu_update_codec(s);
        if ((old & CMU_RESET_N) && !(s->codec & CMU_RESET_N)) {
            qemu_irq_pulse(s->codec_reset);
        }
        break;
    case CMU_PWMCS:
        old = s->pwmcs;
        s->pwmcs = value & (CMU_BUS_MASK | CMU_MOD_ENABLE |
                            (s->pwmcs_v11 ? 0 : 0x1f));
        artinchip_cmu_update_pwmcs(s);
        if ((old & CMU_RESET_N) && !(s->pwmcs & CMU_RESET_N)) {
            qemu_irq_pulse(s->pwmcs_reset);
        }
        break;
    case CMU_PWMCS_SDFM:
        if (s->pwmcs_v11) {
            s->pwmcs_sdfm = value & 0x1f;
            artinchip_cmu_update_pwmcs(s);
        }
        break;
    case CMU_PWM:
        old = s->pwm;
        s->pwm = value & (CMU_MOD_MASK | CMU_BUS_ENABLE | (s->d12x ? 0 : 0x1f));
        artinchip_cmu_update_pwm(s);
        if ((old & CMU_RESET_N) && !(s->pwm & CMU_RESET_N)) {
            qemu_irq_pulse(s->pwm_reset);
        }
        break;
    case CMU_GPIO:
        old = s->gpio;
        s->gpio = value & CMU_BUS_MASK;
        if (s->d12x) {
            artinchip_cmu_update_d12x(s);
            if ((old & CMU_RESET_N) && !(s->gpio & CMU_RESET_N)) {
                qemu_irq_pulse(s->gpio_reset);
            }
        }
        break;
    case CMU_UART0 ... CMU_UART7: {
        unsigned index = (offset - CMU_UART0) / 4;

        old = s->uart[index];
        s->uart[index] = value & CMU_UART_MASK;
        if (s->d12x && index < ARRAY_SIZE(s->uart_clock)) {
            artinchip_cmu_update_d12x(s);
            if ((old & CMU_RESET_N) && !(value & CMU_RESET_N)) {
                qemu_irq_pulse(s->uart_reset[index]);
            }
        }
        break;
    }
    case CMU_PLL_IN:
        if (s->d12x) {
            s->pll_in = value;
        }
        break;
    case CMU_APB1:
        break;
    case CMU_WDT:
        if ((s->d12x || s->d21x) && !(s->wdt & CMU_WDT_WRITE_DISABLE)) {
            old = s->wdt;
            s->wdt = value & (CMU_BUS_MASK | CMU_MOD_ENABLE |
                              CMU_WDT_WRITE_DISABLE);
            artinchip_cmu_update_wdt(s);
            if ((old & CMU_RESET_N) && !(s->wdt & CMU_RESET_N)) {
                qemu_irq_pulse(s->wdt_reset);
            }
        }
        break;
    case CMU_MTOP:
        if (s->d12x) {
            old = s->mtop;
            s->mtop = value & CMU_BUS_MASK;
            artinchip_cmu_update_d12x(s);
            if ((old & CMU_RESET_N) && !(value & CMU_RESET_N)) {
                qemu_irq_pulse(s->mtop_reset);
            }
        }
        break;
    case CMU_I2C0 ... CMU_I2C1: {
        unsigned index = (offset - CMU_I2C0) / 4;

        if (s->d12x) {
            old = s->i2c[index];
            s->i2c[index] = value & CMU_BUS_MASK;
            artinchip_cmu_update_d12x(s);
            if ((old & CMU_RESET_N) && !(value & CMU_RESET_N)) {
                qemu_irq_pulse(s->i2c_reset[index]);
            }
        }
        break;
    }
    case CMU_RTC:
        s->rtc = value & CMU_BUS_ENABLE;
        qemu_set_irq(s->rtc_bus_enable, s->rtc != 0);
        break;
    case CMU_SID:
        s->sid = value & CMU_SID_MASK;
        artinchip_cmu_update_sid(s);
        break;
    case CMU_GTC:
        old = s->gtc;
        s->gtc = value & CMU_BUS_MASK;
        clock_update_hz(s->gtc_clock, (s->gtc == CMU_BUS_MASK) ? 24000000 : 0);
        if ((old & CMU_RESET_N) && !(s->gtc & CMU_RESET_N)) {
            qemu_irq_pulse(s->gtc_reset);
        }
        break;
    case CMU_CAN0 ... CMU_CAN1: {
        unsigned index = (offset - CMU_CAN0) / 4;

        old = s->can[index];
        s->can[index] = value & CMU_BUS_MASK;
        clock_update_hz(s->can_clock[index],
                        s->can[index] == CMU_BUS_MASK ? 24000000 : 0);
        if ((old & CMU_RESET_N) && !(s->can[index] & CMU_RESET_N)) {
            qemu_irq_pulse(s->can_reset[index]);
        }
        break;
    }
    case CMU_ADCIM:
        old = s->adcim;
        s->adcim = value & CMU_ADCIM_MASK;
        clock_update_hz(s->adcim_bus_clock,
                        (s->adcim & CMU_BUS_MASK) == CMU_BUS_MASK ?
                        24000000 : 0);
        clock_update_hz(s->adcim_clock,
                        (s->adcim & CMU_MOD_MASK) == CMU_MOD_MASK ?
                        24000000 : 0);
        if ((old & CMU_RESET_N) && !(s->adcim & CMU_RESET_N)) {
            qemu_irq_pulse(s->adcim_reset);
        }
        break;
    case CMU_GPAI:
        old = s->gpai;
        s->gpai = value & CMU_BUS_MASK;
        clock_update_hz(s->gpai_clock, s->gpai == CMU_BUS_MASK ? 24000000 : 0);
        if ((old & CMU_RESET_N) && !(s->gpai & CMU_RESET_N)) {
            qemu_irq_pulse(s->gpai_reset);
        }
        break;
    case CMU_RTP:
        old = s->rtp;
        s->rtp = value & CMU_BUS_MASK;
        clock_update_hz(s->rtp_clock, s->rtp == CMU_BUS_MASK ? 24000000 : 0);
        if ((old & CMU_RESET_N) && !(s->rtp & CMU_RESET_N)) {
            qemu_irq_pulse(s->rtp_reset);
        }
        break;
    case CMU_TSEN:
        old = s->tsen;
        s->tsen = value & CMU_BUS_MASK;
        clock_update_hz(s->tsen_clock,
                        s->tsen == CMU_BUS_MASK ? 24000000 : 0);
        if ((old & CMU_RESET_N) && !(s->tsen & CMU_RESET_N)) {
            qemu_irq_pulse(s->tsen_reset);
        }
        break;
    case CMU_CIR:
        if (s->d12x) {
            old = s->cir;
            s->cir = value & CMU_BUS_MASK;
            clock_update_hz(s->cir_clock,
                            s->cir == CMU_BUS_MASK ? 24000000 : 0);
            if ((old & CMU_RESET_N) && !(s->cir & CMU_RESET_N)) {
                qemu_irq_pulse(s->cir_reset);
            }
        }
        break;
    case CMU_PSADC:
        old = s->psadc;
        s->psadc = value & CMU_ADCIM_MASK;
        clock_update_hz(s->psadc_bus_clock,
                        (s->psadc & CMU_BUS_MASK) == CMU_BUS_MASK ?
                        24000000 : 0);
        clock_update_hz(s->psadc_clock,
                        (s->psadc & CMU_MOD_MASK) == CMU_MOD_MASK ?
                        24000000 : 0);
        if ((old & CMU_RESET_N) && !(s->psadc & CMU_RESET_N)) {
            qemu_irq_pulse(s->psadc_reset);
        }
        break;
    default:
        for (size_t index = 0; index < ARRAY_SIZE(cmu_boot_registers);
             index++) {
            if (offset == cmu_boot_registers[index].offset) {
                s->boot_registers[index] =
                    value & cmu_boot_registers[index].mask;
                if (offset == CMU_PLL_INT1) {
                    artinchip_cmu_update_pwmcs(s);
                    artinchip_cmu_update_pwm(s);
                    if (s->d13x_audio_clock) {
                        artinchip_cmu_update_i2s(s);
                    }
                }
                if (offset == CMU_PLL_FRA0 || offset == CMU_PLL_FRA0_CFG ||
                    index == CMU_PLL_COMMON_INDEX) {
                    artinchip_cmu_update_xspi(s);
                    if (s->d12x) {
                        artinchip_cmu_update_codec(s);
                        for (unsigned port = 0;
                             port < ARRAY_SIZE(s->qspi_clock); port++) {
                            clock_update_hz(s->qspi_clock[port],
                                artinchip_cmu_storage_rate(s, s->qspi[port]));
                        }
                        for (unsigned port = 0;
                             port < ARRAY_SIZE(s->sdmc_clock); port++) {
                            artinchip_cmu_update_sdmc(s, port);
                        }
                    }
                }
                if (s->d12x && offset == CMU_PLL_INT1) {
                    artinchip_cmu_update_codec(s);
                }
                if (s->d12x && (offset == CMU_PLL_INT1 ||
                                index == CMU_APB0_INDEX)) {
                    artinchip_cmu_update_d12x(s);
                }
                return;
            }
        }
        qemu_log_mask(LOG_UNIMP, "%s: offset 0x%" HWADDR_PRIx "\n",
                      __func__, offset);
        break;
    }
}

static const MemoryRegionOps artinchip_cmu_ops = {
    .read = artinchip_cmu_read,
    .write = artinchip_cmu_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void artinchip_cmu_init(Object *obj)
{
    ArtInChipCMUState *s = ARTINCHIP_CMU(obj);

    s->dma_clock = qdev_init_clock_out(DEVICE(s), "dma-clock");
    s->ce_clock = qdev_init_clock_out(DEVICE(s), "ce-clock");
    s->xspi_clock = qdev_init_clock_out(DEVICE(s), "xspi-clock");
    s->xspi_bus_clock = qdev_init_clock_out(DEVICE(s), "xspi-bus-clock");
    qdev_init_gpio_out_named(DEVICE(s), &s->xspi_reset, "xspi-reset", 1);
    s->dvp_clock = qdev_init_clock_out(DEVICE(s), "dvp-clock");
    s->usbd_clock = qdev_init_clock_out(DEVICE(s), "usbd-clock");
    qdev_init_gpio_out_named(DEVICE(s), &s->dvp_reset, "dvp-reset", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->usbd_reset, "usbd-reset", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->ce_reset, "ce-reset", 1);
    for (unsigned index = 0; index < ARRAY_SIZE(s->usb_host_clock); index++) {
        g_autofree char *host = g_strdup_printf("usbh%u-clock", index);
        g_autofree char *phy = g_strdup_printf("usbphy%u-clock", index);

        s->usb_host_clock[index] = qdev_init_clock_out(DEVICE(s), host);
        s->usb_phy_clock[index] = qdev_init_clock_out(DEVICE(s), phy);
    }
    qdev_init_gpio_out_named(DEVICE(s), s->usb_host_reset, "usb-host-reset", 2);
    qdev_init_gpio_out_named(DEVICE(s), s->usb_phy_reset, "usb-phy-reset", 2);
    s->gtc_clock = qdev_init_clock_out(DEVICE(s), "gtc-clock");
    s->wdt_bus_clock = qdev_init_clock_out(DEVICE(s), "wdt-bus-clock");
    s->wdt_clock = qdev_init_clock_out(DEVICE(s), "wdt-clock");
    s->syscfg_clock = qdev_init_clock_out(DEVICE(s), "syscfg-clock");
    s->adcim_bus_clock = qdev_init_clock_out(DEVICE(s), "adcim-bus-clock");
    s->adcim_clock = qdev_init_clock_out(DEVICE(s), "adcim-clock");
    s->gpai_clock = qdev_init_clock_out(DEVICE(s), "gpai-clock");
    s->rtp_clock = qdev_init_clock_out(DEVICE(s), "rtp-clock");
    s->tsen_clock = qdev_init_clock_out(DEVICE(s), "tsen-clock");
    s->psadc_bus_clock = qdev_init_clock_out(DEVICE(s), "psadc-bus-clock");
    s->psadc_clock = qdev_init_clock_out(DEVICE(s), "psadc-clock");
    s->pwmcs_bus_clock = qdev_init_clock_out(DEVICE(s), "pwmcs-bus-clock");
    s->pwmcs_module_clock = qdev_init_clock_out(DEVICE(s),
                                               "pwmcs-module-clock");
    qdev_init_gpio_out_named(DEVICE(s), &s->pwmcs_reset, "pwmcs-reset", 1);
    s->pwm_clock = qdev_init_clock_out(DEVICE(s), "pwm-clock");
    qdev_init_gpio_out_named(DEVICE(s), &s->pwm_reset, "pwm-reset", 1);
    s->sid_bus_clock = qdev_init_clock_out(DEVICE(s), "sid-bus-clock");
    s->sid_module_clock = qdev_init_clock_out(DEVICE(s), "sid-module-clock");
    s->de_bus_clock = qdev_init_clock_out(DEVICE(s), "de-bus-clock");
    s->de_pixel_clock = qdev_init_clock_out(DEVICE(s), "de-pixel-clock");
    s->lvds_clock = qdev_init_clock_out(DEVICE(s), "lvds-clock");
    s->rgb_clock = qdev_init_clock_out(DEVICE(s), "rgb-clock");
    s->ge_clock = qdev_init_clock_out(DEVICE(s), "ge-clock");
    s->ve_clock = qdev_init_clock_out(DEVICE(s), "ve-clock");
    qdev_init_gpio_out_named(DEVICE(s), &s->ge_reset, "ge-reset", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->ve_reset, "ve-reset", 1);
    for (unsigned index = 0; index < ARRAY_SIZE(s->i2s); index++) {
        g_autofree char *bus = g_strdup_printf("i2s%u-bus-clock", index);
        g_autofree char *module = g_strdup_printf("i2s%u-module-clock", index);

        s->i2s_bus_clock[index] = qdev_init_clock_out(DEVICE(s), bus);
        s->i2s_module_clock[index] = qdev_init_clock_out(DEVICE(s), module);
    }
    qdev_init_gpio_out_named(DEVICE(s), s->i2s_reset, "i2s-reset", 2);
    s->codec_bus_clock = qdev_init_clock_out(DEVICE(s), "codec-bus-clock");
    s->codec_module_clock = qdev_init_clock_out(DEVICE(s),
                                               "codec-module-clock");
    qdev_init_gpio_out_named(DEVICE(s), &s->codec_reset, "codec-reset", 1);
    for (unsigned index = 0; index < ARRAY_SIZE(s->gmac_clock); index++) {
        g_autofree char *name = g_strdup_printf("gmac%u-clock", index);

        s->gmac_clock[index] = qdev_init_clock_out(DEVICE(s), name);
    }
    qdev_init_gpio_out_named(DEVICE(s), s->gmac_reset, "gmac-reset",
                            ARRAY_SIZE(s->gmac_reset));
    for (unsigned index = 0; index < ARRAY_SIZE(s->can_clock); index++) {
        g_autofree char *name = g_strdup_printf("can%u-clock", index);

        s->can_clock[index] = qdev_init_clock_out(DEVICE(s), name);
    }
    qdev_init_gpio_out_named(DEVICE(s), s->can_reset, "can-reset",
                            ARRAY_SIZE(s->can_reset));
    for (unsigned index = 0; index < ARRAY_SIZE(s->sdmc_clock); index++) {
        g_autofree char *name = g_strdup_printf("sdmc%u-clock", index);
        g_autofree char *module = g_strdup_printf("sdmc%u-module-clock", index);

        s->sdmc_clock[index] = qdev_init_clock_out(DEVICE(s), name);
        s->sdmc_module_clock[index] = qdev_init_clock_out(DEVICE(s), module);
    }
    qdev_init_gpio_out_named(DEVICE(s), s->sdmc_reset, "sdmc-reset",
                            ARRAY_SIZE(s->sdmc_reset));
    qdev_init_gpio_out_named(DEVICE(s), &s->de_reset, "de-reset", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->lvds_reset, "lvds-reset", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->rgb_reset, "rgb-reset", 1);
    for (unsigned index = 0; index < ARTINCHIP_D21X_QSPI_COUNT; index++) {
        g_autofree char *name = g_strdup_printf("qspi%u-clock", index);

        s->qspi_clock[index] = qdev_init_clock_out(DEVICE(s), name);
    }
    qdev_init_gpio_out_named(DEVICE(s), s->qspi_bus_enable,
                            "qspi-bus-enable", ARTINCHIP_D21X_QSPI_COUNT);
    qdev_init_gpio_out_named(DEVICE(s), s->qspi_reset, "qspi-reset",
                            ARTINCHIP_D21X_QSPI_COUNT);
    qdev_init_gpio_out_named(DEVICE(s), &s->gtc_reset, "gtc-reset", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->wdt_reset, "wdt-reset", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->gpio_reset, "gpio-reset", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->rtc_bus_enable,
                            "rtc-bus-enable", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->syscfg_reset, "syscfg-reset", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->dma_reset, "dma-reset", 1);
    s->dce_clock = qdev_init_clock_out(DEVICE(s), "dce-clock");
    qdev_init_gpio_out_named(DEVICE(s), &s->dce_reset, "dce-reset", 1);
    s->spienc_bus_clock = qdev_init_clock_out(DEVICE(s), "spienc-bus-clock");
    s->spienc_clock = qdev_init_clock_out(DEVICE(s), "spienc-clock");
    qdev_init_gpio_out_named(DEVICE(s), &s->spienc_reset, "spienc-reset", 1);
    s->cir_clock = qdev_init_clock_out(DEVICE(s), "cir-clock");
    qdev_init_gpio_out_named(DEVICE(s), &s->cir_reset, "cir-reset", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->adcim_reset, "adcim-reset", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->gpai_reset, "gpai-reset", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->rtp_reset, "rtp-reset", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->tsen_reset, "tsen-reset", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->psadc_reset, "psadc-reset", 1);
    for (unsigned index = 0; index < ARRAY_SIZE(s->uart_clock); index++) {
        g_autofree char *name = g_strdup_printf("uart%u-clock", index);

        s->uart_clock[index] = qdev_init_clock_out(DEVICE(s), name);
    }
    for (unsigned index = 0; index < ARRAY_SIZE(s->i2c_clock); index++) {
        g_autofree char *name = g_strdup_printf("i2c%u-clock", index);

        s->i2c_clock[index] = qdev_init_clock_out(DEVICE(s), name);
    }
    qdev_init_gpio_out_named(DEVICE(s), s->uart_reset, "uart-reset",
                            ARRAY_SIZE(s->uart_reset));
    qdev_init_gpio_out_named(DEVICE(s), s->i2c_reset, "i2c-reset",
                            ARRAY_SIZE(s->i2c_reset));
    s->mtop_clock = qdev_init_clock_out(DEVICE(s), "mtop-clock");
    s->gpio_clock = qdev_init_clock_out(DEVICE(s), "gpio-clock");
    qdev_init_gpio_out_named(DEVICE(s), &s->mtop_reset, "mtop-reset", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->mtop_enable, "mtop-enable", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->ddrc_apb_clock_enable,
                            "ddrc-apb-clock-enable", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->ddrc_apb_reset,
                            "ddrc-apb-reset", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->ddr_phy_clock_enable,
                            "ddr-phy-clock-enable", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->ddr_phy_reset, "ddr-phy-reset", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->ddr_phy_apb_clock_enable,
                            "ddr-phy-apb-clock-enable", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->ddr_phy_apb_reset,
                             "ddr-phy-apb-reset", 1);
    memory_region_init_io(&s->iomem, obj, &artinchip_cmu_ops, s,
                          TYPE_ARTINCHIP_CMU, CMU_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);
}

static void artinchip_cmu_reset(Object *obj, ResetType type)
{
    ArtInChipCMUState *s = ARTINCHIP_CMU(obj);

    s->gpio = 0;
    s->syscfg = 0;
    s->dma = 0;
    s->ce = 0;
    s->adcim = 0;
    s->gpai = 0;
    s->rtp = 0;
    s->tsen = 0;
    s->psadc = 0;
    s->sid = CMU_MOD_ENABLE;
    s->de = 0;
    s->lvds = 0;
    s->rgb = 0;
    s->ge = 0;
    s->ve = 0;
    clock_update_hz(s->ge_clock, 0);
    clock_update_hz(s->ve_clock, 0);
    s->codec = 0;
    s->disp = 0;
    s->ddr = 0;
    artinchip_cmu_update_ddr(s);
    for (size_t index = 0; index < ARRAY_SIZE(cmu_boot_registers); index++) {
        s->boot_registers[index] = cmu_boot_registers[index].reset;
    }
    s->xspi = 0;
    artinchip_cmu_update_xspi(s);
    s->pwmcs = 0;
    s->pwmcs_sdfm = 0;
    artinchip_cmu_update_pwmcs(s);
    s->pwm = 0;
    artinchip_cmu_update_pwm(s);
    memset(s->i2s, 0, sizeof(s->i2s));
    s->audio_sclk = 0;
    artinchip_cmu_update_codec(s);
    s->pll_fra1 = 0x88002801;
    s->pll_fra1_cfg = 0;
    s->pll_fra1_sdm = 0;
    artinchip_cmu_update_i2s(s);
    s->pll_fra2 = 0;
    s->pll_fra2_cfg = 0;
    s->pll_fra2_sdm = 0;
    artinchip_cmu_update_display(s);
    artinchip_cmu_update_sid(s);
    memset(s->uart, 0, sizeof(s->uart));
    s->gtc = 0;
    clock_update_hz(s->gtc_clock, 0);
    clock_update_hz(s->syscfg_clock, 0);
    clock_update_hz(s->dma_clock, 0);
    clock_update_hz(s->ce_clock, 0);
    s->dvp = 0;
    s->usbd = 0;
    clock_update_hz(s->dvp_clock, 0);
    clock_update_hz(s->usbd_clock, 0);
    for (unsigned index = 0; index < ARRAY_SIZE(s->gmac_clock); index++) {
        s->gmac[index] = 0;
        clock_update_hz(s->gmac_clock[index], 0);
    }
    for (unsigned index = 0; index < ARRAY_SIZE(s->usb_host_clock); index++) {
        s->usb_host[index] = 0;
        s->usb_phy[index] = 0;
        clock_update_hz(s->usb_host_clock[index], 0);
        clock_update_hz(s->usb_phy_clock[index], 0);
    }
    clock_update_hz(s->adcim_bus_clock, 0);
    clock_update_hz(s->adcim_clock, 0);
    clock_update_hz(s->gpai_clock, 0);
    clock_update_hz(s->rtp_clock, 0);
    clock_update_hz(s->tsen_clock, 0);
    clock_update_hz(s->psadc_bus_clock, 0);
    clock_update_hz(s->psadc_clock, 0);
    for (unsigned index = 0; index < ARTINCHIP_D21X_QSPI_COUNT; index++) {
        s->qspi[index] = 0;
        artinchip_cmu_update_qspi(s, index);
    }
    for (unsigned index = 0; index < ARRAY_SIZE(s->can_clock); index++) {
        s->can[index] = 0;
        clock_update_hz(s->can_clock[index], 0);
    }
    for (unsigned index = 0; index < ARRAY_SIZE(s->sdmc_clock); index++) {
        s->sdmc[index] = 0;
        artinchip_cmu_update_sdmc(s, index);
    }
    s->rtc = CMU_BUS_ENABLE;
    qemu_irq_raise(s->rtc_bus_enable);
    s->wdt = 0;
    artinchip_cmu_update_wdt(s);
    if (s->d12x) {
        memset(s->i2c, 0, sizeof(s->i2c));
        s->mtop = 0;
        s->dce = 0;
        s->spienc = 0;
        s->cir = 0;
        s->pll_in = 0;
        artinchip_cmu_update_d12x(s);
    }
}

static int artinchip_cmu_post_load(void *opaque, int version_id)
{
    ArtInChipCMUState *s = opaque;

    artinchip_cmu_update_ddr(s);
    artinchip_cmu_update_xspi(s);
    artinchip_cmu_update_wdt(s);
    if (s->d12x) {
        artinchip_cmu_update_d12x(s);
        artinchip_cmu_update_codec(s);
        for (unsigned port = 0; port < ARRAY_SIZE(s->sdmc_clock); port++) {
            artinchip_cmu_update_sdmc(s, port);
        }
    }
    qemu_set_irq(s->rtc_bus_enable, s->rtc != 0);
    for (unsigned index = 0; index < ARTINCHIP_D21X_QSPI_COUNT; index++) {
        clock_set_hz(s->qspi_clock[index],
                     artinchip_cmu_storage_rate(s, s->qspi[index]));
    }
    return 0;
}

static bool artinchip_cmu_rtp_needed(void *opaque)
{
    ArtInChipCMUState *s = opaque;

    return s->rtp != 0;
}

static const VMStateDescription vmstate_artinchip_cmu_rtp = {
    .name = TYPE_ARTINCHIP_CMU "/rtp",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = artinchip_cmu_rtp_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(rtp, ArtInChipCMUState),
        VMSTATE_CLOCK(rtp_clock, ArtInChipCMUState),
        VMSTATE_END_OF_LIST()
    },
};

static bool artinchip_cmu_gpai_needed(void *opaque)
{
    ArtInChipCMUState *s = opaque;

    return s->gpai != 0;
}

static const VMStateDescription vmstate_artinchip_cmu_gpai = {
    .name = TYPE_ARTINCHIP_CMU "/gpai",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = artinchip_cmu_gpai_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(gpai, ArtInChipCMUState),
        VMSTATE_CLOCK(gpai_clock, ArtInChipCMUState),
        VMSTATE_END_OF_LIST()
    },
};

static bool artinchip_cmu_pwmcs_needed(void *opaque)
{
    ArtInChipCMUState *s = opaque;

    return s->pwmcs != 0;
}

static const VMStateDescription vmstate_artinchip_cmu_pwmcs = {
    .name = TYPE_ARTINCHIP_CMU "/pwmcs",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = artinchip_cmu_pwmcs_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(pwmcs, ArtInChipCMUState),
        VMSTATE_CLOCK(pwmcs_bus_clock, ArtInChipCMUState),
        VMSTATE_CLOCK(pwmcs_module_clock, ArtInChipCMUState),
        VMSTATE_END_OF_LIST()
    },
};

static bool artinchip_cmu_pwmcs_sdfm_needed(void *opaque)
{
    ArtInChipCMUState *s = opaque;

    return s->pwmcs_v11 && s->pwmcs_sdfm;
}

static const VMStateDescription vmstate_artinchip_cmu_pwmcs_sdfm = {
    .name = TYPE_ARTINCHIP_CMU "/sdfm-divider",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = artinchip_cmu_pwmcs_sdfm_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(pwmcs_sdfm, ArtInChipCMUState),
        VMSTATE_END_OF_LIST()
    },
};

static bool artinchip_cmu_xspi_needed(void *opaque)
{
    ArtInChipCMUState *s = opaque;

    return s->xspi != 0;
}

static bool artinchip_cmu_pwm_needed(void *opaque)
{
    ArtInChipCMUState *s = opaque;

    return s->pwm != 0;
}

static const VMStateDescription vmstate_artinchip_cmu_pwm = {
    .name = TYPE_ARTINCHIP_CMU "/pwm",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = artinchip_cmu_pwm_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(pwm, ArtInChipCMUState),
        VMSTATE_CLOCK(pwm_clock, ArtInChipCMUState),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_artinchip_cmu_xspi = {
    .name = TYPE_ARTINCHIP_CMU "/xspi",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = artinchip_cmu_xspi_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(xspi, ArtInChipCMUState),
        VMSTATE_END_OF_LIST()
    },
};

static bool artinchip_cmu_needs_audio_sclk(void *opaque)
{
    ArtInChipCMUState *s = opaque;

    return (s->d12x || s->d13x_audio_clock) && s->audio_sclk;
}

static const VMStateDescription vmstate_artinchip_cmu_audio_sclk = {
    .name = TYPE_ARTINCHIP_CMU "/audio-sclk",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = artinchip_cmu_needs_audio_sclk,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(audio_sclk, ArtInChipCMUState),
        VMSTATE_END_OF_LIST()
    },
};

static bool artinchip_cmu_d21x_wdt_needed(void *opaque)
{
    ArtInChipCMUState *s = opaque;

    return s->d21x && s->wdt;
}

static const VMStateDescription vmstate_artinchip_cmu_d21x_wdt = {
    .name = TYPE_ARTINCHIP_CMU "/d21x-wdt",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = artinchip_cmu_d21x_wdt_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(wdt, ArtInChipCMUState),
        VMSTATE_END_OF_LIST()
    },
};

static bool artinchip_cmu_d12x_needed(void *opaque)
{
    return ARTINCHIP_CMU(opaque)->d12x;
}

static const VMStateDescription vmstate_artinchip_cmu_d12x = {
    .name = TYPE_ARTINCHIP_CMU "/d12x",
    .version_id = 4,
    .minimum_version_id = 1,
    .needed = artinchip_cmu_d12x_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(i2c, ArtInChipCMUState, 2),
        VMSTATE_UINT32(mtop, ArtInChipCMUState),
        VMSTATE_UINT32(pll_in, ArtInChipCMUState),
        VMSTATE_UINT32(wdt, ArtInChipCMUState),
        VMSTATE_UINT32_V(dce, ArtInChipCMUState, 2),
        VMSTATE_UINT32_V(cir, ArtInChipCMUState, 3),
        VMSTATE_UINT32_V(spienc, ArtInChipCMUState, 4),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_artinchip_cmu = {
    .name = TYPE_ARTINCHIP_CMU,
    .version_id = 22,
    .minimum_version_id = 1,
    .post_load = artinchip_cmu_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(gpio, ArtInChipCMUState),
        VMSTATE_UINT32_ARRAY(uart, ArtInChipCMUState, 8),
        VMSTATE_UINT32(gtc, ArtInChipCMUState),
        VMSTATE_CLOCK(gtc_clock, ArtInChipCMUState),
        VMSTATE_UINT32_V(rtc, ArtInChipCMUState, 2),
        VMSTATE_UINT32_V(syscfg, ArtInChipCMUState, 3),
        VMSTATE_CLOCK_V(syscfg_clock, ArtInChipCMUState, 3),
        VMSTATE_UINT32_ARRAY_V(qspi, ArtInChipCMUState,
                              ARTINCHIP_D21X_QSPI_COUNT, 4),
        VMSTATE_UINT32_V(adcim, ArtInChipCMUState, 5),
        VMSTATE_CLOCK_V(adcim_bus_clock, ArtInChipCMUState, 5),
        VMSTATE_CLOCK_V(adcim_clock, ArtInChipCMUState, 5),
        VMSTATE_UINT32_V(dma, ArtInChipCMUState, 6),
        VMSTATE_CLOCK_V(dma_clock, ArtInChipCMUState, 6),
        VMSTATE_UINT32_V(sid, ArtInChipCMUState, 7),
        VMSTATE_CLOCK_V(sid_bus_clock, ArtInChipCMUState, 7),
        VMSTATE_CLOCK_V(sid_module_clock, ArtInChipCMUState, 7),
        VMSTATE_UINT32_V(de, ArtInChipCMUState, 8),
        VMSTATE_UINT32_V(lvds, ArtInChipCMUState, 8),
        VMSTATE_UINT32_V(disp, ArtInChipCMUState, 8),
        VMSTATE_UINT32_V(pll_fra2, ArtInChipCMUState, 8),
        VMSTATE_UINT32_V(pll_fra2_cfg, ArtInChipCMUState, 8),
        VMSTATE_UINT32_V(pll_fra2_sdm, ArtInChipCMUState, 8),
        VMSTATE_CLOCK_V(de_bus_clock, ArtInChipCMUState, 8),
        VMSTATE_CLOCK_V(de_pixel_clock, ArtInChipCMUState, 8),
        VMSTATE_CLOCK_V(lvds_clock, ArtInChipCMUState, 8),
        VMSTATE_UINT32_V(rgb, ArtInChipCMUState, 22),
        VMSTATE_CLOCK_V(rgb_clock, ArtInChipCMUState, 22),
        VMSTATE_UINT32_V(codec, ArtInChipCMUState, 9),
        VMSTATE_CLOCK_V(codec_bus_clock, ArtInChipCMUState, 9),
        VMSTATE_CLOCK_V(codec_module_clock, ArtInChipCMUState, 9),
        VMSTATE_UINT32_V(ge, ArtInChipCMUState, 10),
        VMSTATE_CLOCK_V(ge_clock, ArtInChipCMUState, 10),
        VMSTATE_UINT32_V(ve, ArtInChipCMUState, 11),
        VMSTATE_CLOCK_V(ve_clock, ArtInChipCMUState, 11),
        VMSTATE_UINT32_ARRAY_V(can, ArtInChipCMUState, 2, 12),
        VMSTATE_CLOCK_V(can_clock[0], ArtInChipCMUState, 12),
        VMSTATE_CLOCK_V(can_clock[1], ArtInChipCMUState, 12),
        VMSTATE_UINT32_ARRAY_V(sdmc, ArtInChipCMUState, 3, 13),
        VMSTATE_CLOCK_V(sdmc_clock[0], ArtInChipCMUState, 13),
        VMSTATE_CLOCK_V(sdmc_clock[1], ArtInChipCMUState, 13),
        VMSTATE_CLOCK_V(sdmc_clock[2], ArtInChipCMUState, 13),
        VMSTATE_UINT32_V(tsen, ArtInChipCMUState, 14),
        VMSTATE_CLOCK_V(tsen_clock, ArtInChipCMUState, 14),
        VMSTATE_UINT32_ARRAY_V(usb_host, ArtInChipCMUState, 2, 15),
        VMSTATE_UINT32_ARRAY_V(usb_phy, ArtInChipCMUState, 2, 15),
        VMSTATE_CLOCK_V(usb_host_clock[0], ArtInChipCMUState, 15),
        VMSTATE_CLOCK_V(usb_host_clock[1], ArtInChipCMUState, 15),
        VMSTATE_CLOCK_V(usb_phy_clock[0], ArtInChipCMUState, 15),
        VMSTATE_CLOCK_V(usb_phy_clock[1], ArtInChipCMUState, 15),
        VMSTATE_UINT32_ARRAY_V(gmac, ArtInChipCMUState, 2, 16),
        VMSTATE_CLOCK_V(gmac_clock[0], ArtInChipCMUState, 16),
        VMSTATE_CLOCK_V(gmac_clock[1], ArtInChipCMUState, 16),
        VMSTATE_UINT32_V(ce, ArtInChipCMUState, 17),
        VMSTATE_CLOCK_V(ce_clock, ArtInChipCMUState, 17),
        VMSTATE_UINT32_V(psadc, ArtInChipCMUState, 18),
        VMSTATE_CLOCK_V(psadc_bus_clock, ArtInChipCMUState, 18),
        VMSTATE_CLOCK_V(psadc_clock, ArtInChipCMUState, 18),
        VMSTATE_UINT32_V(dvp, ArtInChipCMUState, 19),
        VMSTATE_UINT32_V(usbd, ArtInChipCMUState, 19),
        VMSTATE_CLOCK_V(dvp_clock, ArtInChipCMUState, 19),
        VMSTATE_CLOCK_V(usbd_clock, ArtInChipCMUState, 19),
        VMSTATE_UINT32_V(ddr, ArtInChipCMUState, 20),
        VMSTATE_UINT32_ARRAY_V(boot_registers, ArtInChipCMUState,
                              ARRAY_SIZE(cmu_boot_registers), 20),
        VMSTATE_UINT32_V(pll_fra1, ArtInChipCMUState, 21),
        VMSTATE_UINT32_V(pll_fra1_cfg, ArtInChipCMUState, 21),
        VMSTATE_UINT32_V(pll_fra1_sdm, ArtInChipCMUState, 21),
        VMSTATE_UINT32_ARRAY_V(i2s, ArtInChipCMUState, 2, 21),
        VMSTATE_CLOCK_V(i2s_bus_clock[0], ArtInChipCMUState, 21),
        VMSTATE_CLOCK_V(i2s_bus_clock[1], ArtInChipCMUState, 21),
        VMSTATE_CLOCK_V(i2s_module_clock[0], ArtInChipCMUState, 21),
        VMSTATE_CLOCK_V(i2s_module_clock[1], ArtInChipCMUState, 21),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_artinchip_cmu_d12x,
        &vmstate_artinchip_cmu_d21x_wdt,
        &vmstate_artinchip_cmu_gpai,
        &vmstate_artinchip_cmu_rtp,
        &vmstate_artinchip_cmu_pwmcs,
        &vmstate_artinchip_cmu_pwmcs_sdfm,
        &vmstate_artinchip_cmu_pwm,
        &vmstate_artinchip_cmu_xspi,
        &vmstate_artinchip_cmu_audio_sclk,
        NULL
    },
};

static const Property artinchip_cmu_properties[] = {
    DEFINE_PROP_BOOL("d21x", ArtInChipCMUState, d21x, false),
    DEFINE_PROP_BOOL("d12x", ArtInChipCMUState, d12x, false),
    DEFINE_PROP_BOOL("d13x-audio-clock", ArtInChipCMUState, d13x_audio_clock,
                     false),
    DEFINE_PROP_BOOL("pwmcs-v1-1", ArtInChipCMUState, pwmcs_v11, false),
};

static void artinchip_cmu_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->vmsd = &vmstate_artinchip_cmu;
    device_class_set_props(dc, artinchip_cmu_properties);
    dc->user_creatable = false;
    rc->phases.hold = artinchip_cmu_reset;
}

static const TypeInfo artinchip_cmu_types[] = {
    {
        .name = TYPE_ARTINCHIP_CMU,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipCMUState),
        .instance_init = artinchip_cmu_init,
        .class_init = artinchip_cmu_class_init,
    },
};

DEFINE_TYPES(artinchip_cmu_types)
