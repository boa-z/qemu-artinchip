/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef ARTINCHIP_PIXEL_H
#define ARTINCHIP_PIXEL_H

#include "qemu/bitops.h"
#include "qemu/bswap.h"

static inline void artinchip_pixel_unrotate(unsigned width, unsigned height,
                                             unsigned rotation,
                                             unsigned *x, unsigned *y)
{
    unsigned col = *x;
    unsigned row = *y;

    switch (rotation) {
    case 1:
        *x = row;
        *y = height - 1 - col;
        break;
    case 2:
        *x = width - 1 - col;
        *y = height - 1 - row;
        break;
    case 3:
        *x = width - 1 - row;
        *y = col;
        break;
    }
}

static inline unsigned artinchip_pixel_alpha(uint32_t pixel, uint32_t ctrl)
{
    unsigned alpha = pixel >> 24;
    unsigned global = ctrl >> 24;

    switch (extract32(ctrl, 22, 2)) {
    case 1:
        return global;
    case 2:
        return (alpha * global + 127) / 255;
    default:
        return alpha;
    }
}

typedef struct ArtInChipYUVLayout {
    unsigned hsub;
    unsigned vsub;
    unsigned chroma_planes;
    bool swap_uv;
    bool packed;
    bool chroma_first;
} ArtInChipYUVLayout;

static inline const ArtInChipYUVLayout *artinchip_yuv_layout(unsigned format)
{
    static const ArtInChipYUVLayout layouts[] = {
        [0x20] = { 2, 2, 2, false },
        [0x21] = { 2, 2, 1, false },
        [0x22] = { 2, 2, 1, true },
        [0x23] = { 2, 1, 2, false },
        [0x24] = { 2, 1, 1, false },
        [0x25] = { 2, 1, 1, true },
        [0x26] = { .hsub = 2, .vsub = 1, .packed = true },
        [0x27] = { .hsub = 2, .vsub = 1, .packed = true, .swap_uv = true },
        [0x28] = { .hsub = 2, .vsub = 1, .packed = true, .chroma_first = true },
        [0x29] = { .hsub = 2, .vsub = 1, .packed = true, .chroma_first = true,
                   .swap_uv = true },
        [0x2a] = { 1, 1, 0, false },
        [0x2b] = { 1, 1, 2, false },
    };

    return format < ARRAY_SIZE(layouts) && layouts[format].hsub ?
           &layouts[format] : NULL;
}

static inline void artinchip_yuv_matrix(int matrix[3][4],
                                         const uint32_t *regs)
{
    for (unsigned channel = 0; channel < 3; channel++) {
        const uint32_t *coeff = regs + channel * 4;

        for (unsigned input = 0; input < 3; input++) {
            matrix[channel][input] = sextract32(coeff[input], 0, 13);
        }
        matrix[channel][3] = sextract32(coeff[3], 0, 14) * 64;
    }
}

static inline uint32_t artinchip_yuv_rgb(const int matrix[3][4],
                                        unsigned luma, unsigned cb,
                                        unsigned cr)
{
    uint32_t pixel = 0;

    for (unsigned channel = 0; channel < 3; channel++) {
        const int *coeff = matrix[channel];
        int value = (coeff[0] * (int)luma + coeff[1] * (int)cb +
                     coeff[2] * (int)cr + coeff[3]) / 1024;

        pixel = (pixel << 8) | CLAMP(value, 0, 255);
    }
    return pixel;
}

static inline uint32_t artinchip_yuv_sample(const ArtInChipYUVLayout *layout,
                                           const int matrix[3][4],
                                           const uint8_t *luma, unsigned y,
                                           const uint8_t *chroma, unsigned uv,
                                           const uint8_t *cr_plane)
{
    unsigned sample_y = luma[y];
    unsigned cb = 128, cr = 128;

    if (layout->packed) {
        unsigned offset = !layout->chroma_first + 2 * layout->swap_uv;

        sample_y = luma[2 * y + layout->chroma_first];
        cb = chroma[4 * uv + offset];
        cr = chroma[4 * uv + (offset ^ 2)];
    } else if (layout->chroma_planes == 2) {
        cb = chroma[uv];
        cr = cr_plane[uv];
    } else if (layout->chroma_planes) {
        cb = chroma[2 * uv + layout->swap_uv];
        cr = chroma[2 * uv + !layout->swap_uv];
    }
    return artinchip_yuv_rgb(matrix, sample_y, cb, cr);
}

static inline unsigned artinchip_rgb_bytes(unsigned format)
{
    if (format <= 7) {
        return 4;
    }
    if (format <= 9) {
        return 3;
    }
    if (format <= 19) {
        return 2;
    }
    return 0;
}

static inline uint32_t artinchip_swap_rb(uint32_t pixel)
{
    return (pixel & 0xff00ff00) | ((pixel & 0xff) << 16) |
           ((pixel >> 16) & 0xff);
}

static inline unsigned artinchip_expand_5bit(unsigned value)
{
    return (value << 3) | (value >> 2);
}

static inline uint32_t artinchip_rgb16_load(uint16_t packed, unsigned format)
{
    switch (format & ~1) {
    case 12:
        packed = (packed >> 1) | (packed << 15);
        /* fall through */
    case 10:
        return ((packed & 0x8000 ? 0xffu : 0) << 24) |
               (artinchip_expand_5bit(extract32(packed, 10, 5)) << 16) |
               (artinchip_expand_5bit(extract32(packed, 5, 5)) << 8) |
               artinchip_expand_5bit(extract32(packed, 0, 5));
    case 14: {
        unsigned green = extract32(packed, 5, 6);

        return 0xff000000 |
               (artinchip_expand_5bit(extract32(packed, 11, 5)) << 16) |
               ((green << 2 | green >> 4) << 8) |
               artinchip_expand_5bit(extract32(packed, 0, 5));
    }
    case 18:
        packed = (packed >> 4) | (packed << 12);
        /* fall through */
    case 16:
        return (extract32(packed, 12, 4) * 17u << 24) |
               (extract32(packed, 8, 4) * 17u << 16) |
               (extract32(packed, 4, 4) * 17u << 8) |
               (extract32(packed, 0, 4) * 17u);
    default:
        g_assert_not_reached();
    }
}

static inline uint16_t artinchip_rgb16_pack(uint32_t pixel, unsigned format)
{
    uint16_t packed;

    switch (format & ~1) {
    case 10:
    case 12:
        packed = (extract32(pixel, 31, 1) << 15) |
                 (extract32(pixel, 19, 5) << 10) |
                 (extract32(pixel, 11, 5) << 5) | extract32(pixel, 3, 5);
        return format >= 12 ? (packed << 1) | (packed >> 15) : packed;
    case 14:
        return (extract32(pixel, 19, 5) << 11) |
               (extract32(pixel, 10, 6) << 5) | extract32(pixel, 3, 5);
    case 16:
    case 18:
        packed = (extract32(pixel, 28, 4) << 12) |
                 (extract32(pixel, 20, 4) << 8) |
                 (extract32(pixel, 12, 4) << 4) | extract32(pixel, 4, 4);
        return (format & 2) ? (packed << 4) | (packed >> 12) : packed;
    default:
        g_assert_not_reached();
    }
}

static inline uint32_t artinchip_rgb_load(const uint8_t *src, unsigned format)
{
    uint32_t pixel;

    if (format < 8) {
        pixel = ldl_le_p(src);
        if (format & 2) {
            pixel = (pixel >> 8) | (pixel << 24);
        }
        if (format >= 4) {
            pixel |= 0xff000000;
        }
    } else if (format < 10) {
        pixel = 0xff000000 | src[0] | (src[1] << 8) | (src[2] << 16);
    } else {
        pixel = artinchip_rgb16_load(lduw_le_p(src), format);
    }
    if (format & 1) {
        pixel = artinchip_swap_rb(pixel);
    }
    return pixel;
}

static inline void artinchip_rgb_store(uint8_t *dst, unsigned format,
                                      uint32_t pixel)
{
    if (format & 1) {
        pixel = artinchip_swap_rb(pixel);
    }
    if (format < 8) {
        if (format >= 4) {
            pixel |= 0xff000000;
        }
        if (format & 2) {
            pixel = (pixel << 8) | (pixel >> 24);
        }
        stl_le_p(dst, pixel);
    } else if (format < 10) {
        dst[0] = pixel;
        dst[1] = pixel >> 8;
        dst[2] = pixel >> 16;
    } else {
        stw_le_p(dst, artinchip_rgb16_pack(pixel, format));
    }
}

#endif
