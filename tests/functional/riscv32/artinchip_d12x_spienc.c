/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "aic_core.h"
#include "aic_hal_clk.h"
#include "hal_spienc.h"

#define NOR_XIP_BASE 0x60000000
#define FLASH_OFFSET 0x1203
#define VECTOR_SIZE 37

int hal_clk_enable(uint32_t clock_id)
{
    if (clock_id != CLK_SPIENC) {
        return -1;
    }
    writel(BIT(12) | BIT(8), CMU_BASE + CLK_SPIENC_REG);
    return 0;
}

int hal_clk_enable_deassertrst(uint32_t clock_id)
{
    if (clock_id != CLK_SPIENC) {
        return -1;
    }
    writel(BIT(12) | BIT(13) | BIT(8), CMU_BASE + CLK_SPIENC_REG);
    return 0;
}

static bool check_pio(void)
{
    const uint8_t command[] = {
        0x03, 0, FLASH_OFFSET >> 8, FLASH_OFFSET & 0xff,
    };
    bool matches = true;

    hal_spienc_set_cfg(0, FLASH_OFFSET, sizeof(command), VECTOR_SIZE);
    hal_spienc_start();
    writel(BIT(12), QSPI0_BASE + 0x14);
    writel(sizeof(command) + VECTOR_SIZE, QSPI0_BASE + 0x30);
    writel(sizeof(command), QSPI0_BASE + 0x34);
    for (unsigned index = 0; index < sizeof(command); index++) {
        writeb(command[index], QSPI0_BASE + 0x200);
    }
    writel(BIT(31) | BIT(8) | BIT(2), QSPI0_BASE + 0x08);
    while (!(readl(QSPI0_BASE + 0x14) & BIT(12))) {
    }
    for (unsigned index = 0; index < VECTOR_SIZE; index++) {
        if (readb(QSPI0_BASE + 0x300)) {
            matches = false;
        }
    }
    hal_spienc_stop();
    return matches;
}

static bool check_xip(void)
{
    const unsigned long address = NOR_XIP_BASE + FLASH_OFFSET;
    bool matches = true;

    if (readb(address) != 0xec) {
        return false;
    }
    hal_spienc_set_cfg(0, 0, 0, 0);
    hal_spienc_xip_enable();
    for (unsigned index = 0; index < VECTOR_SIZE; index++) {
        if (readb(address + index)) {
            matches = false;
        }
    }
    hal_spienc_xip_disable();
    return matches && readb(address) == 0xec;
}

void run_probe(void)
{
    const char *result = "SPI ENC HAL mismatch\n";

    writel(BIT(12) | BIT(13) | BIT(8), CMU_BASE + CLK_UART0_REG);
    writel(BIT(12) | BIT(13) | BIT(8), CMU_BASE + CLK_QSPI0_REG);
    writel(7, QSPI0_BASE + 0x04);
    writel(0x03000000, QSPI0_BASE + 0x54);
    if (!hal_spienc_init() && check_pio() && check_xip()) {
        result = "SPI ENC HAL PIO and XIP passed\n";
    }
    while (*result) {
        writel(*result++, UART0_BASE);
    }
}
