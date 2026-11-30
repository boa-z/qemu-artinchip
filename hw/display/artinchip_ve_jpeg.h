/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef HW_DISPLAY_ARTINCHIP_VE_JPEG_H
#define HW_DISPLAY_ARTINCHIP_VE_JPEG_H

#define VE_PIC_BASE          0x1400
#define VE_PIC_WORDS         160
#define VE_JPEG_BASE         0x2000
#define JPG_START            0x000
#define JPG_STATUS           0x004
#define JPG_START_POS        0x00c
#define JPG_CONTROL          0x010
#define JPG_SIZE             0x014
#define JPG_MCU              0x018
#define JPG_ROTATE           0x01c
#define JPG_SCALE            0x020
#define JPG_CLIP             0x028
#define JPG_HANDLE           0x02c
#define JPG_UV               0x030
#define JPG_CLIP_SOURCE      0x034
#define JPG_CLIP_SIZE        0x038
#define JPG_CLIP_DEST        0x03c
#define JPG_FRAME            0x040
#define JPG_HUFF_INFO        0x080
#define JPG_HUFF_ADDR        0x084
#define JPG_HUFF_VALUE       0x088
#define JPG_QUANT_INFO       0x090
#define JPG_QUANT_ADDR       0x094
#define JPG_QUANT_VALUE      0x098
#define JPG_RESTART          0x0b0
#define JPG_IRQ_MASK         0x0c0
#define JPG_SUB_CONTROL      0x100
#define JPG_MEM_FIRST       0x140
#define JPG_MEM_LAST        0x14c
#define JPG_BIT_OFFSET       0x160
#define JPG_REQUEST          0x200
#define JPG_STREAM_END       0x208
#define JPG_STREAM_WRITE_PTR 0x20c
#define JPG_STREAM_PTR       0x210
#define JPG_STREAM_START     0x214
#define JPG_STREAM_IRQ_ADDR  0x218
#define JPG_STREAM_COUNT     0x21c
#define JPG_BUSY             0x224
#define JPG_BITREQ_ENABLE    0x228
#define JPG_STREAM_POSITION  0x22c
#define JPG_STREAM_BASE      0x230
#define JPG_STREAM_BLOCKS    0x234
#define JPG_REG_WORDS        (JPG_STREAM_BLOCKS / 4 + 1)
#define JPG_HUFF_WORDS       348
#define JPG_QUANT_BYTES      192
#define JPG_ENC_HUFF_WORDS   544
#define JPG_ENC_MODE         (BIT(3) | BIT(4))
#define JPG_DONE             BIT(0)
#define JPG_ERROR            BIT(1)
#define JPG_STATUS_MASK      0x0f

typedef struct ArtInChipVEJPEG {
    uint32_t regs[JPG_REG_WORDS];
    uint32_t pic[VE_PIC_WORDS];
    uint16_t huff[4 * JPG_HUFF_WORDS];
    uint8_t quant[JPG_QUANT_BYTES];
    uint32_t enc_huff[JPG_ENC_HUFF_WORDS];
    uint32_t enc_quant[JPG_QUANT_BYTES];
} ArtInChipVEJPEG;

bool artinchip_ve_dma_range(hwaddr address, hwaddr size, bool write);

#ifdef CONFIG_ARTINCHIP_VE_JPEG
bool artinchip_ve_decode_jpeg(const ArtInChipVEJPEG *s, uint32_t rgb_control);
bool artinchip_ve_encode_jpeg(ArtInChipVEJPEG *s);
#endif

#endif
