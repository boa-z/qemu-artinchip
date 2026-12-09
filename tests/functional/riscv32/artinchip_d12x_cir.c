/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "hal_cir.h"
#include "aic_hal_clk.h"

int hal_clk_enable_deassertrst(uint32_t clock_id)
{
    if (clock_id != CLK_CIR) {
        return -1;
    }
    writel(BIT(12) | BIT(13), 0x18020000 + CLK_CIR_REG);
    return 0;
}

unsigned long hal_clk_get_freq(uint32_t clock_id)
{
    return clock_id == CLK_CIR ? 24000000 : 0;
}

void *memset(void *buffer, int value, size_t size)
{
    uint8_t *bytes = buffer;

    for (size_t index = 0; index < size; index++) {
        bytes[index] = value;
    }
    return buffer;
}

static bool transmit(aic_cir_ctrl_t *cir, unsigned protocol,
                     uint32_t divisor, uint32_t carrier)
{
    uint8_t pulses[] = { 0xff, 0x7f };

    if (hal_cir_set_tx_carrier(cir, protocol, 33)) {
        return false;
    }
    hal_cir_set_rx_sample_clock(cir, protocol);
    if (readl(CIR_BASE + CIR_RXCLK_REG) != divisor ||
        readl(CIR_BASE + CIR_CARR_CFG_REG) != carrier) {
        return false;
    }
    writel(CIR_INTR_TXEND_INT, CIR_BASE + CIR_INTR_REG);
    hal_cir_send_data(cir, pulses, sizeof(pulses));
    if (!hal_cir_is_busy(cir)) {
        return false;
    }
    while (hal_cir_is_busy(cir)) {
    }
    return (readl(CIR_BASE + CIR_INTR_REG) & CIR_INTR_TXEND_INT) &&
           (readl(CIR_BASE + CIR_TXSTAT_REG) & BIT(CIR_TXSTAT_TXFIFO_EMPTY));
}

void run_probe(void)
{
    aic_cir_ctrl_t cir = { .cir_base = CIR_BASE, .clk_idx = CLK_CIR };
    const char *result = "CIR HAL mismatch\n";

    writel(BIT(12) | BIT(13) | BIT(8), 0x18020000 + CLK_UART0_REG);
    if (!hal_cir_init(&cir)) {
        hal_cir_enable_transmitter(&cir);
        if (transmit(&cir, 0, 631, (207 << 16) | 423) &&
            transmit(&cir, 1, 666, (219 << 16) | 446)) {
            result = "CIR HAL NEC and RC5 timing passed\n";
        }
        hal_cir_disable_transmitter(&cir);
    }
    while (*result) {
        writel(*result++, UART0_BASE);
    }
}
