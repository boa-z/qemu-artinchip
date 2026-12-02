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
    static volatile uint8_t luma[2][16] __attribute__((aligned(8)));
    static volatile uint8_t chroma[2][16] __attribute__((aligned(8)));
    static struct aic_dvp_config config = {
        .input = DVP_IN_YUV422,
        .input_seq = DVP_YUV_DATA_SEQ_UYVY,
        .output = DVP_OUT_YUV422_COMBINED_NV16,
        .width = 4,
        .height = 2,
        .stride = { 8, 8 },
    };
    writel(0x01530000, 0x18020890);
    hal_dvp_set_cfg(&config, 0);
    hal_dvp_enable_int(&config, 0, 1);
    for (unsigned frame = 0; frame < 2; frame++) {
        unsigned status = 0;

        for (unsigned byte = 0; byte < sizeof(luma[frame]); byte++) {
            luma[frame][byte] = chroma[frame][byte] = 0xa5;
        }
        hal_dvp_update_buf_addr((dma_addr_t)luma[frame],
                                (dma_addr_t)chroma[frame], 0, 0, 0);
        hal_dvp_update_ctl(0);
        if (!frame) {
            hal_dvp_capture_start(0);
        }
        report(frame ? "DVP next\n" : "DVP ready\n");
        while (!(status & DVP_IRQ_STA_FRAME_DONE)) {
            if (hal_dvp_ch_irq_sta_get() & 1) {
                status |= hal_dvp_clr_int(0);
            }
        }
        if (!(status & DVP_IRQ_STA_HNUM)) {
            report("DVP no HNUM\n");
            return;
        }
    }
    hal_dvp_capture_stop(0);
    for (unsigned frame = 0; frame < 2; frame++) {
        for (unsigned byte = 0; byte < sizeof(luma[frame]); byte++) {
            unsigned pixel = frame * 8 + byte / 8 * 4 + byte % 8;
            bool padding = byte % 8 >= 4;

            if (luma[frame][byte] != (padding ? 0xa5 : 2 * pixel + 1) ||
                chroma[frame][byte] != (padding ? 0xa5 : 2 * pixel)) {
                report("DVP plane mismatch\n");
                return;
            }
        }
    }
    report("DVP NV16 passed\n");
}
