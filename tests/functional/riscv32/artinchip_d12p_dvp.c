#include "aic_core.h"
#include "hal_dvp.h"

static void report(const char *message)
{
    while (*message) {
        writel(*message++, UART0_BASE);
    }
}

void run_probe(void)
{
    static volatile uint8_t luma[16] __attribute__((aligned(8)));
    static volatile uint8_t chroma[16] __attribute__((aligned(8)));
    static struct aic_dvp_config config = {
        .input = DVP_IN_YUV422,
        .input_seq = DVP_YUV_DATA_SEQ_UYVY,
        .output = DVP_OUT_YUV422_COMBINED_NV16,
        .width = 4,
        .height = 2,
        .stride = { 8, 8 },
    };
    unsigned status = 0;

    writel(0x01530000, 0x18020890);
    for (unsigned byte = 0; byte < sizeof(luma); byte++) {
        luma[byte] = chroma[byte] = 0xa5;
    }
    hal_dvp_set_cfg(&config, 0);
    hal_dvp_enable_int(&config, 0, 1);
    hal_dvp_update_buf_addr((dma_addr_t)luma, (dma_addr_t)chroma, 0, 0, 0);
    hal_dvp_update_ctl(0);
    hal_dvp_capture_start(0);
    report("DVP ready\n");
    while (!(status & DVP_IRQ_STA_FRAME_DONE)) {
        if (hal_dvp_ch_irq_sta_get() & 1) {
            status |= hal_dvp_clr_int(0);
        }
    }
    hal_dvp_capture_stop(0);
    for (unsigned byte = 0; byte < sizeof(luma); byte++) {
        unsigned pixel = byte / 8 * 4 + byte % 8;
        bool padding = byte % 8 >= 4;

        if (luma[byte] != (padding ? 0xa5 : 2 * pixel + 1) ||
            chroma[byte] != (padding ? 0xa5 : 2 * pixel)) {
            report("DVP plane mismatch\n");
            return;
        }
    }
    report(status & DVP_IRQ_STA_HNUM ? "DVP NV16 passed\n" : "DVP no HNUM\n");
}
