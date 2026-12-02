/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/units.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "migration/vmstate.h"
#include "hw/display/artinchip_artvg.h"
#include "artinchip_graphics_dma.h"
#include "artinchip_pixel.h"

#define VG_INT_CTRL 0x000
#define VG_STATUS 0x004
#define VG_START 0x008
#define VG_SRC 0x010
#define VG_SRC_FUNC 0x01c
#define VG_FILL_COLOR 0x030
#define VG_GRADIENT 0x034
#define VG_LUT_BASE 0x048
#define VG_LUT_HIGH 0x04c
#define VG_MASK_BASE 0x050
#define VG_MASK_STRIDE 0x054
#define VG_AFFINE_MATRIX 0x058
#define VG_DST 0x0b0
#define VG_BLEND 0x0d0
#define VG_COLOR_KEY 0x0d4
#define VG_OUTPUT 0x100
#define VG_THRESHOLD 0x128
#define VG_CMD_BASE 0x130
#define VG_CMD_SIZE 0x134
#define VG_CMD_OFFSET 0x138
#define VG_CMD_LENGTH 0x13c
#define VG_FILTER 0x180
#define VG_COLOR_LUT 0x800
#define VG_COLOR_LUT_SIZE 256
#define VG_VERSION 0xffc
#define VG_MMIO_SIZE 0x1000
#define VG_DONE BIT(0)
#define VG_ERROR BIT(1)
#define VG_SOLID_FILL BIT(14)
#define VG_GRADIENT_FIELDS (VG_SOLID_FILL | 0xf)
#define VG_AFFINE BIT(16)
#define VG_PROJECTIVE BIT(17)
#define VG_LUT_CONFIG_MASK MAKE_64BIT_MASK(27, 5)
#define VG_AFFINE_PAD_MASK (BIT(13) | BIT(12))
#define VG_AFFINE_PAD_REPLICATE BIT(12)
#define VG_AFFINE_FILL_BG BIT(11)
#define VG_AFFINE_FRAC_BITS 16
#define VG_AFFINE_UNIT (1 << VG_AFFINE_FRAC_BITS)
#define VG_H_FLIP BIT(7)
#define VG_V_FLIP BIT(6)
#define VG_MASK_ENABLE BIT(8)
#define VG_SRC_CSC3 BIT(6)
#define VG_ROTATION_MASK (BIT(5) | BIT(4))
#define VG_PIXEL_BUDGET (32 * MiB)

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipARTVGState, ARTINCHIP_ARTVG)

struct ArtInChipARTVGState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clock;
    qemu_irq irq;
    bool experimental_affine_clip;
    uint32_t regs[VG_MMIO_SIZE / 4];
};

typedef struct VGSurface {
    hwaddr base;
    unsigned stride;
    unsigned format;
    unsigned bpp;
} VGSurface;

typedef struct VGAffineAxis {
    int32_t col_step;
    int32_t row_step;
    int64_t origin;
} VGAffineAxis;

typedef struct VGProjectiveLUT {
    unsigned block;
    unsigned columns;
    unsigned frac_bits;
    unsigned point_bytes;
} VGProjectiveLUT;

static uint8_t *vg_projective_read(ArtInChipARTVGState *s, uint32_t func,
                                  unsigned width, unsigned height,
                                  VGProjectiveLUT *lut)
{
    static const unsigned fractions[] = { 6, 5, 4, 3, 2, 8, 6, 4 };
    const MemTxAttrs attrs = { .memory = true };
    hwaddr base = s->regs[VG_LUT_BASE / 4] |
                  (uint64_t)(s->regs[VG_LUT_HIGH / 4] & 0xff) << 32;
    unsigned mode = extract32(func, 29, 3);
    unsigned alignment, rows, length;
    g_autofree uint8_t *table = NULL;

    lut->block = 8 << extract32(func, 27, 2);
    alignment = MAX(16, lut->block);
    lut->columns = ROUND_UP(width, alignment) / lut->block + 1;
    lut->frac_bits = fractions[mode];
    lut->point_bytes = mode < 5 ? 4 : 8;
    rows = ROUND_UP(height, alignment) / lut->block + 1;
    length = rows * lut->columns * lut->point_bytes;
    if (base & 3 || !artinchip_graphics_ram(base, length, false)) {
        return NULL;
    }
    table = g_try_malloc(length);
    if (!table || dma_memory_read(&address_space_memory, base, table, length,
                                  attrs) != MEMTX_OK) {
        return NULL;
    }
    return g_steal_pointer(&table);
}

static int vg_projective_point(const VGProjectiveLUT *lut,
                               const uint8_t *point, unsigned axis)
{
    if (lut->point_bytes == 4) {
        return sextract32(ldl_le_p(point), axis * 16, 16);
    }
    return sextract32(ldl_le_p(point + axis * 4), 0, 24);
}

static int vg_projective_coord(const VGProjectiveLUT *lut, const uint8_t *data,
                               unsigned col, unsigned row, unsigned axis)
{
    unsigned block = lut->block;
    unsigned x = col % block;
    unsigned y = row % block;
    unsigned pitch = lut->columns * lut->point_bytes;
    const uint8_t *top = data + row / block * pitch +
                         col / block * lut->point_bytes;
    const uint8_t *bottom = top + pitch;
    int64_t lhs = vg_projective_point(lut, top, axis) * (int)(block - y) +
                  vg_projective_point(lut, bottom, axis) * (int)y;
    int64_t rhs = vg_projective_point(lut, top + lut->point_bytes, axis) *
                  (int)(block - y) + vg_projective_point(lut, bottom +
                  lut->point_bytes, axis) * (int)y;

    return (lhs * (block - x) + rhs * x) >>
           (lut->frac_bits + 2 * ctz32(block));
}

static void vg_affine_axis(const uint32_t *regs, VGAffineAxis *axis)
{
    axis->col_step = sextract32(regs[0], 0, 26);
    axis->row_step = sextract32(regs[1], 0, 26);
    axis->origin = (int64_t)sextract32(regs[2], 0, 29) * 256;
}

static bool vg_affine_inside(const VGAffineAxis *axis, unsigned width,
                             unsigned height, unsigned limit)
{
    int64_t cols = (int64_t)axis->col_step * (width - 1);
    int64_t rows = (int64_t)axis->row_step * (height - 1);
    int64_t first = axis->origin + MIN(cols, 0) + MIN(rows, 0);
    int64_t last = axis->origin + MAX(cols, 0) + MAX(rows, 0);

    return first >= 0 && last < (int64_t)limit * VG_AFFINE_UNIT;
}

static int vg_affine_coord(const VGAffineAxis *axis, unsigned col,
                           unsigned row)
{
    return (axis->origin + (int64_t)axis->col_step * col +
            (int64_t)axis->row_step * row) >> VG_AFFINE_FRAC_BITS;
}

static bool vg_surface(const uint32_t *regs, bool source, bool write,
                       unsigned width, unsigned height, VGSurface *surface)
{
    unsigned size = regs[1];
    unsigned offset = source ? 0 : regs[3];
    unsigned left = extract32(offset, 0, 14);
    unsigned top = extract32(offset, 16, 14);

    surface->format = extract32(regs[0], 8, 7);
    surface->bpp = artinchip_rgb_bytes(surface->format);
    surface->stride = extract32(regs[2], 0, 16);
    surface->base = regs[4] | ((uint64_t)(regs[7] & 0xff) << 32);
    surface->base += (hwaddr)top * surface->stride + left * surface->bpp;

    return surface->bpp && extract32(size, 0, 14) == width &&
           extract32(size, 16, 14) == height &&
           (left + width) * surface->bpp <= surface->stride &&
           artinchip_graphics_ram(surface->base,
                                  (height - 1) * (hwaddr)surface->stride +
                                  width * surface->bpp, write);
}

static uint8_t *vg_read_rows(hwaddr base, unsigned stride,
                             unsigned row_bytes, unsigned height)
{
    const MemTxAttrs attrs = { .memory = true };
    g_autofree uint8_t *pixels = g_try_malloc_n(height, row_bytes);

    if (!pixels) {
        return NULL;
    }
    for (unsigned row = 0; row < height; row++) {
        if (dma_memory_read(&address_space_memory,
                            base + row * (hwaddr)stride,
                            pixels + row * row_bytes, row_bytes,
                            attrs) != MEMTX_OK) {
            return NULL;
        }
    }
    return g_steal_pointer(&pixels);
}

static uint8_t *vg_read_csc3_plane(const uint32_t *regs, unsigned plane,
                                   unsigned row_bytes, unsigned rows)
{
    unsigned stride = extract32(regs[2], plane ? 16 : 0, 16);
    hwaddr base = regs[4 + plane] |
                  (uint64_t)extract32(regs[7], 8 * plane, 8) << 32;

    if (row_bytes > stride ||
        !artinchip_graphics_ram(base, (rows - 1) * (hwaddr)stride + row_bytes,
                                false)) {
        return NULL;
    }
    return vg_read_rows(base, stride, row_bytes, rows);
}

static void vg_csc3_matrix(int matrix[3][4], unsigned mode)
{
    static const int chroma[4][3][2] = {
        { { 0, 1634 }, { -401, -832 }, { 2066, 0 } },
        { { 0, 1836 }, { -218, -546 }, { 2163, 0 } },
        { { 0, 1436 }, { -352, -731 }, { 1815, 0 } },
        { { 0, 1613 }, { -192, -479 }, { 1900, 0 } },
    };
    bool full_range = mode & 2;
    int luma = full_range ? 1024 : 1192;

    for (unsigned channel = 0; channel < 3; channel++) {
        matrix[channel][0] = luma;
        matrix[channel][1] = chroma[mode][channel][0];
        matrix[channel][2] = chroma[mode][channel][1];
        matrix[channel][3] = -(full_range ? 0 : 16 * luma) -
            128 * (matrix[channel][1] + matrix[channel][2]);
    }
}

static uint32_t vg_gradient_color(const uint32_t *lut, unsigned mode,
                                   unsigned spread, int64_t phase)
{
    unsigned index_shift = 6 + 2 * mode;

    if (spread == 1) {
        phase = CLAMP(phase, 0, 65535);
    } else if (spread == 2) {
        phase = (uint64_t)phase & 0x1ffff;
        phase = MIN(65535, MIN(phase, 0x20000 - phase));
    } else {
        phase = (uint64_t)phase & 0xffff;
    }
    return lut[phase >> index_shift];
}

static uint32_t vg_blend(uint32_t src, uint32_t dst, uint32_t src_ctrl,
                         uint32_t dst_ctrl, uint32_t blend)
{
    unsigned src_alpha = artinchip_pixel_alpha(src, src_ctrl);
    unsigned dst_alpha = artinchip_pixel_alpha(dst, dst_ctrl);
    unsigned factors[] = { 0, 255, src_alpha, 255 - src_alpha,
                           dst_alpha, 255 - dst_alpha };
    unsigned src_factor = factors[extract32(blend, 8, 3)];
    unsigned dst_factor = factors[extract32(blend, 11, 3)];
    unsigned alpha = MIN((src_alpha * src_factor + dst_alpha * dst_factor +
                          127) / 255, 255);
    uint32_t pixel = (uint32_t)alpha << 24;

    for (unsigned shift = 0; shift < 24; shift += 8) {
        unsigned foreground = extract32(src, shift, 8);
        unsigned background = extract32(dst, shift, 8);
        unsigned color;

        if (src_ctrl & BIT(20)) {
            foreground = (foreground * src_alpha + 127) / 255;
        }
        if (dst_ctrl & BIT(20)) {
            background = (background * dst_alpha + 127) / 255;
        }
        color = (foreground * src_factor + background * dst_factor + 127) /
                255;
        if ((blend & BIT(16)) && alpha) {
            color = (color * 255 + alpha / 2) / alpha;
        }
        pixel |= MIN(color, 255) << shift;
    }
    return pixel;
}

static bool vg_render(ArtInChipARTVGState *s, unsigned *budget)
{
    const MemTxAttrs attrs = { .memory = true };
    const uint32_t *src = s->regs + VG_SRC / 4;
    const uint32_t *dst = s->regs + VG_DST / 4;
    const uint32_t *out = s->regs + VG_OUTPUT / 4;
    uint32_t func = s->regs[VG_SRC_FUNC / 4];
    uint32_t blend = s->regs[VG_BLEND / 4];
    bool fill = func & VG_SOLID_FILL;
    unsigned fill_mode = fill ? extract32(func, 0, 2) : 0;
    unsigned spread = extract32(func, 2, 2);
    const uint32_t *gradient = s->regs + VG_GRADIENT / 4;
    const uint32_t *lut_colors = s->regs + VG_COLOR_LUT / 4;
    int64_t gradient_origin = sextract32(gradient[0], 0, 30);
    int64_t gradient_x = sextract32(gradient[1], 0, 22);
    int64_t gradient_y = sextract32(gradient[2], 0, 22);
    bool alpha = blend & BIT(0);
    bool keying = blend & BIT(1);
    bool use_mask = func & VG_MASK_ENABLE;
    uint32_t key = s->regs[VG_COLOR_KEY / 4] & 0xffffff;
    bool affine = (func & ~(VG_AFFINE_PAD_MASK | VG_AFFINE_FILL_BG)) ==
                  VG_AFFINE;
    bool projective = (func & ~(VG_AFFINE_PAD_MASK | VG_AFFINE_FILL_BG |
                                VG_LUT_CONFIG_MASK)) == VG_PROJECTIVE;
    bool pad = func & VG_AFFINE_FILL_BG;
    bool clip = affine && !pad && s->experimental_affine_clip;
    uint32_t pad_mode = func & VG_AFFINE_PAD_MASK;
    unsigned width = extract32(out[1], 0, 14);
    unsigned height = extract32(out[1], 16, 14);
    unsigned rotation = extract32(func, 4, 2);
    unsigned src_width = rotation & 1 ? height : width;
    unsigned src_height = rotation & 1 ? width : height;
    VGSurface input, background, output;
    VGAffineAxis horizontal = { 0 }, vertical = { 0 };
    VGProjectiveLUT lut = { 0 };
    g_autofree uint8_t *lut_data = NULL;
    g_autofree uint8_t *src_pixels = NULL;
    g_autofree uint8_t *src_chroma = NULL;
    g_autofree uint8_t *src_cr = NULL;
    const ArtInChipYUVLayout *src_yuv = NULL;
    unsigned chroma_width = 0;
    int csc3[3][4];
    g_autofree uint8_t *dst_pixels = NULL;
    g_autofree uint8_t *mask_pixels = NULL;
    g_autofree uint8_t *line = NULL;

    if (!width || !height || width * height > *budget || width > 4096 ||
        height > 4096 ||
        (fill ? (func & ~VG_GRADIENT_FIELDS) || (fill_mode && !spread) :
         !affine && !projective &&
         (func & ~(VG_ROTATION_MASK | VG_H_FLIP | VG_V_FLIP |
                   VG_MASK_ENABLE))) ||
        (use_mask && (alpha || rotation || (func & (VG_H_FLIP | VG_V_FLIP)))) ||
        (out[0] & ~(MAKE_64BIT_MASK(8, 7) | MAKE_64BIT_MASK(2, 2))) ||
        (blend & ~(BIT(16) | MAKE_64BIT_MASK(8, 6) | BIT(1) | BIT(0))) ||
        (keying && !alpha) ||
        (s->regs[VG_FILTER / 4] & BIT(0)) ||
        (s->regs[VG_THRESHOLD / 4] & BIT(0)) ||
        !vg_surface(out, false, true, width, height, &output)) {
        return false;
    }
    *budget -= width * height;
    if (affine || projective) {
        src_width = extract32(src[1], 0, 14);
        src_height = extract32(src[1], 16, 14);
        if (!src_width || !src_height || src_width > 4096 ||
            src_height > 4096 || src_width * src_height > *budget ||
            (pad ? alpha || pad_mode > VG_AFFINE_PAD_REPLICATE : pad_mode)) {
            return false;
        }
        *budget -= src_width * src_height;
    }
    if (affine) {
        const uint32_t *matrix = s->regs + VG_AFFINE_MATRIX / 4;

        vg_affine_axis(matrix, &horizontal);
        vg_affine_axis(matrix + 3, &vertical);
        if (!pad && !clip &&
            (!vg_affine_inside(&horizontal, width, height, src_width) ||
             !vg_affine_inside(&vertical, width, height, src_height))) {
            return false;
        }
    }
    if (projective) {
        if (!pad) {
            return false;
        }
        lut_data = vg_projective_read(s, func, width, height, &lut);
        if (!lut_data) {
            return false;
        }
    }
    if (!fill) {
        if (!(src[0] & BIT(0)) || (src[0] & BIT(1))) {
            return false;
        }
        if (src[0] & VG_SRC_CSC3) {
            unsigned chroma_rows, chroma_bytes;

            src_yuv = artinchip_yuv_layout(extract32(src[0], 8, 7));
            if (!src_yuv || !src_yuv->chroma_planes ||
                extract32(src[1], 0, 14) != src_width ||
                extract32(src[1], 16, 14) != src_height) {
                return false;
            }
            chroma_width = DIV_ROUND_UP(src_width, src_yuv->hsub);
            chroma_rows = DIV_ROUND_UP(src_height, src_yuv->vsub);
            chroma_bytes = src_yuv->chroma_planes == 1 ?
                           2 * chroma_width : chroma_width;
            src_pixels = vg_read_csc3_plane(src, 0, src_width, src_height);
            src_chroma = vg_read_csc3_plane(src, 1, chroma_bytes, chroma_rows);
            if (!src_pixels || !src_chroma) {
                return false;
            }
            if (src_yuv->chroma_planes == 2) {
                src_cr = vg_read_csc3_plane(src, 2, chroma_bytes, chroma_rows);
                if (!src_cr) {
                    return false;
                }
            }
            vg_csc3_matrix(csc3, extract32(src[0], 2, 2));
        } else if (vg_surface(src, true, false, src_width, src_height,
                              &input)) {
            src_pixels = vg_read_rows(input.base, input.stride,
                                      src_width * input.bpp, src_height);
        }
        if (!src_pixels) {
            return false;
        }
    }
    if (alpha) {
        if (!(dst[0] & BIT(0)) || (dst[0] & BIT(1)) ||
            ((src[0] | dst[0]) & (BIT(15) | BIT(21))) ||
            extract32(blend, 8, 3) > 5 || extract32(blend, 11, 3) > 5 ||
            !vg_surface(dst, false, false, width, height, &background)) {
            return false;
        }
        dst_pixels = vg_read_rows(background.base, background.stride,
                                   width * background.bpp, height);
        if (!dst_pixels) {
            return false;
        }
    }
    if (use_mask) {
        hwaddr base = s->regs[VG_MASK_BASE / 4];
        unsigned stride = extract32(s->regs[VG_MASK_STRIDE / 4], 0, 16);

        if (width > stride ||
            !artinchip_graphics_ram(base, (height - 1) * (hwaddr)stride +
                                    width, false)) {
            return false;
        }
        mask_pixels = vg_read_rows(base, stride, width, height);
        if (!mask_pixels) {
            return false;
        }
    }

    line = g_malloc(width * output.bpp);
    for (unsigned row = 0; row < height; row++) {
        unsigned first = width;
        unsigned end = 0;

        for (unsigned col = 0; col < width; col++) {
            unsigned index = row * width + col;
            uint32_t pixel = s->regs[VG_FILL_COLOR / 4];

            if (fill_mode) {
                pixel = vg_gradient_color(lut_colors, fill_mode, spread,
                                          gradient_origin + row * gradient_y +
                                          col * gradient_x);
            } else if (!fill) {
                unsigned src_col = col;
                unsigned src_row = row;
                bool sample = true;

                if (affine || projective) {
                    int x = projective ? vg_projective_coord(&lut, lut_data,
                                                              col, row, 0) :
                                         vg_affine_coord(&horizontal, col, row);
                    int y = projective ? vg_projective_coord(&lut, lut_data,
                                                              col, row, 1) :
                                         vg_affine_coord(&vertical, col, row);

                    src_col = CLAMP(x, 0, (int)src_width - 1);
                    src_row = CLAMP(y, 0, (int)src_height - 1);
                    sample = pad_mode ||
                             (x == (int)src_col && y == (int)src_row);
                    if (clip && !sample) {
                        continue;
                    }
                } else {
                    artinchip_pixel_unrotate(src_width, src_height, rotation,
                                             &src_col, &src_row);
                    if (func & VG_H_FLIP) {
                        src_col = src_width - 1 - src_col;
                    }
                    if (func & VG_V_FLIP) {
                        src_row = src_height - 1 - src_row;
                    }
                }
                if (sample) {
                    unsigned src_index = src_row * src_width + src_col;

                    if (src_yuv) {
                        unsigned chroma_index = src_row / src_yuv->vsub *
                            chroma_width + src_col / src_yuv->hsub;
                        uint8_t cb, cr;

                        if (src_cr) {
                            cb = src_chroma[chroma_index];
                            cr = src_cr[chroma_index];
                        } else {
                            const uint8_t *pair = src_chroma + 2 * chroma_index;

                            cb = pair[src_yuv->swap_uv];
                            cr = pair[!src_yuv->swap_uv];
                        }
                        pixel = 0xff000000 | artinchip_yuv_rgb(
                            csc3, src_pixels[src_index], cb, cr);
                    } else {
                        pixel = artinchip_rgb_load(src_pixels + src_index *
                                                  input.bpp, input.format);
                    }
                }
            }

            if (mask_pixels) {
                unsigned coverage = mask_pixels[index];

                pixel = deposit32(pixel, 24, 8,
                                  ((pixel >> 24) * coverage + 127) / 255);
            }
            if (alpha) {
                uint32_t back = artinchip_rgb_load(
                    dst_pixels + index * background.bpp, background.format);

                if (keying && (pixel & 0xffffff) == key) {
                    pixel = back;
                } else {
                    pixel = vg_blend(pixel, back, src[0], dst[0], blend);
                }
            }
            artinchip_rgb_store(line + col * output.bpp, output.format, pixel);
            first = MIN(first, col);
            end = col + 1;
        }
        if (end && dma_memory_write(&address_space_memory,
                       output.base + row * (hwaddr)output.stride +
                       first * output.bpp, line + first * output.bpp,
                       (end - first) * output.bpp, attrs) != MEMTX_OK) {
            return false;
        }
    }
    return true;
}

static bool vg_command_reg(unsigned offset)
{
    return (offset >= VG_SRC && offset < VG_CMD_BASE) ||
           (offset >= VG_FILTER && offset <= 0x190) ||
           (offset >= VG_COLOR_LUT &&
            offset < VG_COLOR_LUT + VG_COLOR_LUT_SIZE * sizeof(uint32_t));
}

static bool vg_run(ArtInChipARTVGState *s)
{
    const MemTxAttrs attrs = { .memory = true };
    uint32_t size = s->regs[VG_CMD_SIZE / 4];
    hwaddr base = s->regs[VG_CMD_BASE / 4] | (uint64_t)(size >> 24) << 32;
    unsigned capacity = extract32(size, 0, 24);
    unsigned start = s->regs[VG_CMD_OFFSET / 4];
    unsigned length = s->regs[VG_CMD_LENGTH / 4];
    unsigned budget = VG_PIXEL_BUDGET;
    unsigned first, cursor = 0;
    bool ended = false;
    g_autofree uint8_t *commands = NULL;

    if (!length || start >= capacity || length > capacity ||
        ((base | capacity | start | length) & 7) ||
        !artinchip_graphics_ram(base, capacity, false)) {
        return false;
    }
    commands = g_try_malloc(length);
    if (!commands) {
        return false;
    }
    first = MIN(length, capacity - start);
    if (dma_memory_read(&address_space_memory, base + start, commands,
                        first, attrs) != MEMTX_OK ||
        (first < length &&
         dma_memory_read(&address_space_memory, base, commands + first,
                         length - first, attrs) != MEMTX_OK)) {
        return false;
    }

    while (cursor < length) {
        uint32_t header = ldl_le_p(commands + cursor);
        unsigned offset = header >> 16;
        unsigned count = extract32(header, 2, 14);

        cursor += 4;
        if (!count || (header & BIT(1)) || (offset & 3) ||
            count > (length - cursor) / 4) {
            return false;
        }
        for (unsigned word = 0; word < count; word++, offset += 4) {
            if (!vg_command_reg(offset)) {
                return false;
            }
            s->regs[offset / 4] = ldl_le_p(commands + cursor);
            cursor += 4;
        }
        ended = header & BIT(0);
        if (ended) {
            cursor = ROUND_UP(cursor, 8);
            if (!vg_render(s, &budget)) {
                return false;
            }
        }
    }
    return ended;
}

static void vg_irq_update(ArtInChipARTVGState *s)
{
    qemu_set_irq(s->irq, clock_is_enabled(s->clock) &&
                 (s->regs[VG_INT_CTRL / 4] & s->regs[VG_STATUS / 4]));
}

static void vg_clock_update(void *opaque, ClockEvent event)
{
    vg_irq_update(opaque);
}

static uint64_t vg_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipARTVGState *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return 0;
    }
    return offset == VG_VERSION ? 0x100 : s->regs[offset / 4];
}

static void vg_write(void *opaque, hwaddr offset, uint64_t value, unsigned size)
{
    ArtInChipARTVGState *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    switch (offset) {
    case VG_INT_CTRL:
        s->regs[offset / 4] = value & 7;
        break;
    case VG_STATUS:
        s->regs[offset / 4] &= ~value;
        break;
    case VG_START:
        if (value & BIT(0)) {
            bool success = vg_run(s);

            if (!success) {
                qemu_log_mask(LOG_UNIMP, "artinchip-artvg: unsupported or "
                              "invalid command queue\n");
            }
            s->regs[VG_STATUS / 4] |= success ? VG_DONE : VG_ERROR;
        }
        break;
    case VG_CMD_OFFSET:
    case VG_CMD_LENGTH:
        value &= 0xffffff;
        s->regs[offset / 4] = value;
        break;
    default:
        if (vg_command_reg(offset) || offset == VG_CMD_BASE ||
            offset == VG_CMD_SIZE) {
            s->regs[offset / 4] = value;
        }
        break;
    }
    vg_irq_update(s);
}

static const MemoryRegionOps vg_ops = {
    .read = vg_read,
    .write = vg_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static void vg_reset(Object *obj, ResetType type)
{
    ArtInChipARTVGState *s = ARTINCHIP_ARTVG(obj);

    memset(s->regs, 0, sizeof(s->regs));
    vg_irq_update(s);
}

static void vg_reset_input(void *opaque, int index, int level)
{
    if (level) {
        vg_reset(OBJECT(opaque), RESET_TYPE_COLD);
    }
}

static int vg_post_load(void *opaque, int version)
{
    vg_irq_update(opaque);
    return 0;
}

static const VMStateDescription vmstate_vg = {
    .name = TYPE_ARTINCHIP_ARTVG,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = vg_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, ArtInChipARTVGState, VG_MMIO_SIZE / 4),
        VMSTATE_END_OF_LIST()
    },
};

static void vg_init(Object *obj)
{
    ArtInChipARTVGState *s = ARTINCHIP_ARTVG(obj);
    DeviceState *dev = DEVICE(obj);

    s->clock = qdev_init_clock_in(dev, "clock", vg_clock_update, s,
                                 ClockUpdate);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
    qdev_init_gpio_in_named(dev, vg_reset_input, "reset", 1);
    memory_region_init_io(&s->mmio, obj, &vg_ops, s,
                          TYPE_ARTINCHIP_ARTVG, VG_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->mmio);
}

static void vg_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    static const Property properties[] = {
        DEFINE_PROP_BOOL("experimental-affine-clip", ArtInChipARTVGState,
                         experimental_affine_clip, false),
    };

    device_class_set_props(dc, properties);
    dc->vmsd = &vmstate_vg;
    dc->user_creatable = false;
    RESETTABLE_CLASS(klass)->phases.hold = vg_reset;
}

static const TypeInfo vg_info = {
    .name = TYPE_ARTINCHIP_ARTVG,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ArtInChipARTVGState),
    .instance_init = vg_init,
    .class_init = vg_class_init,
};

static void vg_register_types(void)
{
    type_register_static(&vg_info);
}

type_init(vg_register_types)
