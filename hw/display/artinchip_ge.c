/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/rcu.h"
#include "qemu/timer.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/display/artinchip_ge.h"
#include "migration/vmstate.h"
#include "system/dma.h"
#include "artinchip_pixel.h"
#include "trace.h"

#define GE_IRQ_ENABLE    0x000
#define GE_STATUS        0x004
#define GE_START         0x008
#define GE_SRC_CTRL      0x010
#define GE_SRC_SIZE      0x014
#define GE_SRC_STRIDE    0x018
#define GE_SRC_FILL      0x01c
#define GE_SRC_ADDR      0x020
#define GE_SRC_GRADIENT  0x030
#define GE_DST_CTRL      0x050
#define GE_DST_SIZE      0x054
#define GE_DST_STRIDE    0x058
#define GE_DST_ADDR      0x060
#define GE_ROT1_SRC      0x070
#define GE_ROT1_ANGLE    0x074
#define GE_ROT1_DST      0x078
#define GE_BLEND         0x090
#define GE_BLEND_ALPHA_OPAQUE BIT(15)
#define GE_COLOR_KEY     0x094
#define GE_OUT_CTRL      0x100
#define GE_OUT_SIZE      0x104
#define GE_OUT_STRIDE    0x108
#define GE_OUT_ADDR      0x110
#define GE_CMD_BASE      0x130
#define GE_CMD_END       0x134
#define GE_CMD_OFFSET    0x138
#define GE_CMD_LENGTH    0x13c
#define GE_SRC_CSC       0x140
#define GE_SCALER_CTRL   0x200
#define GE_SCALER_IN     0x210
#define GE_SCALER_OUT    0x214
#define GE_SCALER_H      0x218
#define GE_SCALER_V      0x220
#define GE_SCALER_BANK   0x20
#define GE_SCALER_FRAC_BITS 16
#define GE_SCALER_UNIT   (1U << GE_SCALER_FRAC_BITS)
#define GE_REG_COUNT     (0x800 / 4)
#define GE_DONE          BIT(0)
#define GE_ERROR         BIT(1)
#define GE_BUSY          BIT(5)
#define GE_IRQ_MASK      (GE_DONE | GE_ERROR | BIT(3) | BIT(8))
#define GE_START_JOB     BIT(0)
#define GE_CMD_QUEUE     BIT(1)
#define GE_SOFT_RESET    BIT(2)
#define GE_MAX_DIM       2048
#define GE_JOB_NS        10000
#define GE_CMD_MAX_BYTES (64 * 1024)

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipGEState, ARTINCHIP_GE)

struct ArtInChipGEState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clock;
    QEMUTimer timer;
    qemu_irq irq;
    uint32_t regs[GE_REG_COUNT];
    uint32_t cmd_consumed;
    bool rgb_bilinear;
};

typedef struct GESurface {
    unsigned width;
    unsigned height;
    unsigned stride;
    unsigned format;
    unsigned bpp;
    uint32_t address;
} GESurface;

enum GEFillMode {
    GE_SRC_BUFFER,
    GE_FILL_SOLID,
    GE_FILL_HORIZONTAL,
    GE_FILL_VERTICAL,
};

static GESurface ge_surface(uint32_t ctrl, uint32_t size, uint32_t stride,
                           uint32_t address)
{
    unsigned format = extract32(ctrl, 8, 7);

    return (GESurface) {
        .width = extract32(size, 0, 13),
        .height = extract32(size, 16, 13),
        .stride = stride & 0xffff,
        .format = format,
        .bpp = artinchip_rgb_bytes(format),
        .address = address,
    };
}

static bool ge_dma_range(uint32_t address, hwaddr size, bool write)
{
    hwaddr offset, translated = size;
    MemoryRegion *region;

    if (address + size > UINT64_C(1) << 32) {
        return false;
    }
    RCU_READ_LOCK_GUARD();
    region = address_space_translate(&address_space_memory, address,
                                     &offset, &translated, write,
                                     MEMTXATTRS_UNSPECIFIED);
    return translated >= size && memory_region_is_ram(region) &&
           !memory_region_is_ram_device(region) && !memory_region_is_rom(region);
}

static bool ge_surface_valid(const GESurface *surface, bool write)
{
    unsigned row_bytes = surface->width * surface->bpp;

    if (!surface->bpp || !surface->width || !surface->height ||
        surface->width > GE_MAX_DIM || surface->height > GE_MAX_DIM ||
        surface->stride < row_bytes) {
        return false;
    }
    return ge_dma_range(surface->address,
                        (hwaddr)(surface->height - 1) * surface->stride +
                        row_bytes, write);
}

static uint32_t ge_sample(const GESurface *src, const uint8_t *pixels,
                          unsigned col, unsigned row, unsigned rotation,
                          uint32_t ctrl)
{
    artinchip_pixel_unrotate(src->width, src->height, rotation, &col, &row);
    if (ctrl & BIT(6)) {
        col = src->width - 1 - col;
    }
    if (ctrl & BIT(7)) {
        row = src->height - 1 - row;
    }
    return artinchip_rgb_load(pixels + (row * src->width + col) * src->bpp,
                             src->format);
}

static uint32_t ge_scaled_position(const uint32_t *regs, unsigned coord,
                                   unsigned size)
{
    unsigned phase = extract32(regs[0], 0, 20);
    unsigned ratio = extract32(regs[1], 0, 21);
    uint64_t position = phase + (uint64_t)coord * ratio;

    return MIN(position, (size - 1) * GE_SCALER_UNIT);
}

static unsigned ge_scaled_coord(const uint32_t *regs, unsigned coord,
                                unsigned size)
{
    return ge_scaled_position(regs, coord, size) >> GE_SCALER_FRAC_BITS;
}

static uint32_t ge_sample_scaled_rgb(const GESurface *src,
                                     const uint8_t *pixels,
                                     uint32_t x, uint32_t y, uint32_t ctrl,
                                     bool bilinear)
{
    unsigned col = x >> GE_SCALER_FRAC_BITS;
    unsigned row = y >> GE_SCALER_FRAC_BITS;
    unsigned frac_x = x & (GE_SCALER_UNIT - 1);
    unsigned frac_y = y & (GE_SCALER_UNIT - 1);
    uint32_t top_left = ge_sample(src, pixels, col, row, 0, ctrl);
    uint32_t top_right, bottom_left, bottom_right, result = 0;
    unsigned next_col = MIN(col + 1, src->width - 1);
    unsigned next_row = MIN(row + 1, src->height - 1);

    if (!bilinear || !(frac_x | frac_y)) {
        return top_left;
    }
    top_right = ge_sample(src, pixels, next_col, row, 0, ctrl);
    bottom_left = ge_sample(src, pixels, col, next_row, 0, ctrl);
    bottom_right = ge_sample(src, pixels, next_col, next_row, 0, ctrl);

    for (unsigned shift = 0; shift < 32; shift += 8) {
        unsigned top = extract32(top_left, shift, 8) *
                       (GE_SCALER_UNIT - frac_x) +
                       extract32(top_right, shift, 8) * frac_x;
        unsigned bottom = extract32(bottom_left, shift, 8) *
                          (GE_SCALER_UNIT - frac_x) +
                          extract32(bottom_right, shift, 8) * frac_x;
        uint64_t value = (uint64_t)top * (GE_SCALER_UNIT - frac_y) +
                         (uint64_t)bottom * frac_y + (1ULL << 31);

        result |= (uint32_t)(value >> (2 * GE_SCALER_FRAC_BITS)) << shift;
    }
    return result;
}

static bool ge_scaler_valid(const uint32_t *regs, unsigned width,
                            unsigned height, unsigned out_w, unsigned out_h)
{
    return (regs[GE_SCALER_IN / 4] & 0x1fff1fff) == (height << 16 | width) &&
           (regs[GE_SCALER_OUT / 4] & 0x1fff1fff) == (out_h << 16 | out_w) &&
           extract32(regs[GE_SCALER_H / 4 + 1], 0, 21) &&
           extract32(regs[GE_SCALER_V / 4 + 1], 0, 21);
}

static uint32_t ge_fill_color(uint32_t start, const uint32_t *steps,
                              unsigned index)
{
    uint32_t pixel = 0;

    for (unsigned channel = 0; channel < 4; channel++) {
        unsigned shift = (3 - channel) * 8;
        int initial = extract32(start, shift, 8);
        int step = sextract32(steps[channel], 0, 25);
        int64_t value = (initial << 16) + (int64_t)step * index;

        pixel |= (uint32_t)CLAMP(value >> 16, 0, 255) << shift;
    }
    return pixel;
}

static uint32_t ge_blend(uint32_t src, uint32_t dst, uint32_t src_ctrl,
                         uint32_t dst_ctrl, uint32_t blend)
{
    unsigned src_alpha = artinchip_pixel_alpha(src, src_ctrl);
    unsigned dst_alpha = artinchip_pixel_alpha(dst, dst_ctrl);
    unsigned factors[] = { 0, 255, src_alpha, 255 - src_alpha,
                           dst_alpha, 255 - dst_alpha };
    unsigned src_factor = factors[extract32(blend, 11, 3)];
    unsigned dst_factor = factors[extract32(blend, 8, 3)];
    unsigned alpha = (src_alpha * src_factor + dst_alpha * dst_factor + 127) /
                     255;
    uint32_t pixel = (blend & GE_BLEND_ALPHA_OPAQUE ? 255 : MIN(alpha, 255))
                     << 24;

    for (unsigned shift = 0; shift < 24; shift += 8) {
        unsigned foreground = extract32(src, shift, 8);
        unsigned background = extract32(dst, shift, 8);
        unsigned value;

        if (src_ctrl & BIT(21)) {
            foreground = (foreground * src_alpha + 127) / 255;
        }
        value = (foreground * src_factor + background * dst_factor + 127) /
                255;
        pixel |= MIN(value, 255) << shift;
    }
    return pixel;
}

static uint8_t *ge_read_surface(const GESurface *surface, MemTxAttrs attrs)
{
    unsigned stride = surface->width * surface->bpp;
    g_autofree uint8_t *pixels = g_try_malloc_n(surface->height, stride);

    if (!pixels) {
        return NULL;
    }
    for (unsigned row = 0; row < surface->height; row++) {
        hwaddr address = surface->address + (hwaddr)row * surface->stride;

        if (dma_memory_read(&address_space_memory, address,
                            pixels + row * stride, stride, attrs) != MEMTX_OK) {
            return NULL;
        }
    }
    return g_steal_pointer(&pixels);
}

static uint8_t *ge_read_yuv(const uint32_t *regs, GESurface *src,
                            const ArtInChipYUVLayout *layout, bool scaling,
                            unsigned out_w, unsigned out_h, MemTxAttrs attrs)
{
    bool packed = layout->packed;
    bool planar = layout->chroma_planes == 2;
    bool has_chroma = packed || layout->chroma_planes;
    unsigned hsub = layout->hsub;
    unsigned vsub = layout->vsub;
    unsigned packed_cb = artinchip_yuv422_cb_offset(layout);
    unsigned packed_cr = packed_cb ^ 2;
    unsigned uv_width = DIV_ROUND_UP(src->width, hsub);
    unsigned uv_height = DIV_ROUND_UP(src->height, vsub);
    const uint32_t *chroma_regs = regs + GE_SCALER_BANK / 4;
    uint32_t ctrl = regs[GE_SRC_CTRL / 4];
    GESurface y_plane = *src;
    GESurface uv_plane = {
        .width = uv_width,
        .height = uv_height,
        .stride = regs[GE_SRC_STRIDE / 4] >> 16,
        .bpp = planar ? 1 : 2,
        .address = regs[GE_SRC_ADDR / 4 + 1],
    };
    g_autofree uint8_t *luma = NULL;
    g_autofree uint8_t *uv = NULL;
    g_autofree uint8_t *v = NULL;
    uint8_t *pixels;
    int matrix[3][4];

    if (packed && (src->width & 1)) {
        return NULL;
    }
    if (scaling &&
        (!ge_scaler_valid(regs, src->width, src->height, out_w, out_h) ||
         (has_chroma &&
          !ge_scaler_valid(chroma_regs, uv_width, uv_height, out_w, out_h)))) {
        qemu_log_mask(LOG_GUEST_ERROR, "artinchip-ge: invalid YUV scaler\n");
        return NULL;
    }

    y_plane.bpp = packed ? 2 : 1;
    if (!ge_surface_valid(&y_plane, false)) {
        return NULL;
    }
    luma = ge_read_surface(&y_plane, attrs);
    if (!luma) {
        return NULL;
    }
    if (!packed && has_chroma) {
        if (!ge_surface_valid(&uv_plane, false)) {
            return NULL;
        }
        uv = ge_read_surface(&uv_plane, attrs);
        if (!uv) {
            return NULL;
        }
        if (planar) {
            uv_plane.address = regs[GE_SRC_ADDR / 4 + 2];
            if (!ge_surface_valid(&uv_plane, false)) {
                return NULL;
            }
            v = ge_read_surface(&uv_plane, attrs);
            if (!v) {
                return NULL;
            }
        }
    }

    pixels = g_try_malloc_n(out_w * out_h, 4);
    if (!pixels) {
        return NULL;
    }
    artinchip_yuv_matrix(matrix, regs + GE_SRC_CSC / 4);
    for (unsigned row = 0; row < out_h; row++) {
        unsigned y = row;
        unsigned uv_y = row / vsub;

        if (scaling) {
            y = ge_scaled_coord(regs + GE_SCALER_V / 4, row, src->height);
            uv_y = ge_scaled_coord(chroma_regs + GE_SCALER_V / 4, row,
                                   uv_height);
            if (ctrl & BIT(7)) {
                y = src->height - 1 - y;
                uv_y = uv_height - 1 - uv_y;
            }
        }

        for (unsigned col = 0; col < out_w; col++) {
            unsigned x = col;
            unsigned uv_x = col / hsub;
            unsigned chroma;
            unsigned cb = 128, cr = 128;
            unsigned sample_y;
            uint32_t pixel;

            if (scaling) {
                x = ge_scaled_coord(regs + GE_SCALER_H / 4, col, src->width);
                uv_x = ge_scaled_coord(chroma_regs + GE_SCALER_H / 4, col,
                                       uv_width);
                if (ctrl & BIT(6)) {
                    x = src->width - 1 - x;
                    uv_x = uv_width - 1 - uv_x;
                }
            }
            chroma = uv_y * uv_width + uv_x;
            sample_y = luma[(y * src->width + x) * y_plane.bpp +
                            layout->chroma_first];
            if (packed) {
                cb = luma[4 * chroma + packed_cb];
                cr = luma[4 * chroma + packed_cr];
            } else if (planar) {
                cb = uv[chroma];
                cr = v[chroma];
            } else if (has_chroma) {
                cb = uv[2 * chroma + layout->swap_uv];
                cr = uv[2 * chroma + !layout->swap_uv];
            }
            pixel = artinchip_yuv_rgb(matrix, sample_y, cb, cr);
            stl_le_p(pixels + (row * out_w + col) * 4, 0xff000000 | pixel);
        }
    }
    src->format = 0;
    src->bpp = 4;
    src->width = out_w;
    src->height = out_h;
    return pixels;
}

static bool ge_render(ArtInChipGEState *s)
{
    uint32_t *regs = s->regs;
    uint32_t ctrl = regs[GE_SRC_CTRL / 4];
    uint32_t output = regs[GE_OUT_CTRL / 4];
    uint32_t dst_ctrl = regs[GE_DST_CTRL / 4];
    uint32_t blend = regs[GE_BLEND / 4];
    bool blending = blend & BIT(0);
    bool keying = blend & BIT(1);
    bool read_background = blending || keying;
    uint32_t key = regs[GE_COLOR_KEY / 4] & 0xffffff;
    bool csc = ctrl & BIT(1);
    enum GEFillMode mode = extract32(ctrl, 2, 2);
    uint32_t fill_color = regs[GE_SRC_FILL / 4];
    bool gradient = mode >= GE_FILL_HORIZONTAL;
    unsigned rotation = extract32(ctrl, 4, 2);
    unsigned function = extract32(ctrl, 16, 2);
    bool rot1 = function == 1;
    uint32_t src_center = regs[GE_ROT1_SRC / 4];
    uint32_t dst_center = regs[GE_ROT1_DST / 4];
    int sine = sextract32(regs[GE_ROT1_ANGLE / 4], 0, 14);
    int cosine = sextract32(regs[GE_ROT1_ANGLE / 4], 16, 14);
    GESurface src = ge_surface(ctrl, regs[GE_SRC_SIZE / 4],
                               regs[GE_SRC_STRIDE / 4], regs[GE_SRC_ADDR / 4]);
    GESurface dst = ge_surface(output, regs[GE_OUT_SIZE / 4],
                               regs[GE_OUT_STRIDE / 4], regs[GE_OUT_ADDR / 4]);
    GESurface background = ge_surface(dst_ctrl, regs[GE_DST_SIZE / 4],
                                      regs[GE_DST_STRIDE / 4],
                                      regs[GE_DST_ADDR / 4]);
    bool invalid_rot1 = rot1 &&
        (mode || csc || keying || (ctrl & 0xf0) ||
         (blending && background.address != dst.address));
    unsigned rot_w = rotation & 1 ? src.height : src.width;
    unsigned rot_h = rotation & 1 ? src.width : src.height;
    unsigned scaled_w = rotation & 1 ? dst.height : dst.width;
    unsigned scaled_h = rotation & 1 ? dst.width : dst.height;
    bool scaler_on = regs[GE_SCALER_CTRL / 4] & BIT(0);
    bool scale_rgb = scaler_on && !csc && mode == GE_SRC_BUFFER && !rot1;
    bool scale_yuv = scaler_on && csc;
    uint8_t line[GE_MAX_DIM * 4];
    MemTxAttrs attrs = { .memory = true };
    g_autofree uint8_t *pixels = NULL;
    g_autofree uint8_t *background_pixels = NULL;

    trace_artinchip_ge_render(ctrl, dst_ctrl, output, blend,
                             regs[GE_SRC_SIZE / 4], regs[GE_OUT_SIZE / 4]);
    if (!(ctrl & BIT(0)) || function > 1 || invalid_rot1 ||
        (gradient && (scaler_on || (ctrl & 0xf0) || src.width != dst.width ||
                      src.height != dst.height)) ||
        (csc && (mode || src.bpp || keying)) ||
        (output & (BIT(1) | BIT(4) | BIT(16))) ||
        (!blending && (ctrl & BIT(21))) ||
        (!read_background && (dst_ctrl & BIT(0)))) {
        qemu_log_mask(LOG_UNIMP, "artinchip-ge: unsupported operation\n");
        return false;
    }
    if (!ge_surface_valid(&dst, true)) {
        return false;
    }
    if (scale_rgb &&
        !ge_scaler_valid(regs, src.width, src.height, scaled_w, scaled_h)) {
        qemu_log_mask(LOG_GUEST_ERROR, "artinchip-ge: invalid RGB scaler\n");
        return false;
    }
    if (read_background) {
        if (!(dst_ctrl & BIT(0)) || (dst_ctrl & (BIT(1) | BIT(21))) ||
            (blend & (BIT(16) | BIT(17))) ||
            extract32(blend, 11, 3) > 5 || extract32(blend, 8, 3) > 5 ||
            extract32(ctrl, 22, 2) == 3 || extract32(dst_ctrl, 22, 2) == 3 ||
            background.width != dst.width || background.height != dst.height ||
            !ge_surface_valid(&background, false)) {
            return false;
        }
        background_pixels = ge_read_surface(&background, attrs);
        if (!background_pixels) {
            return false;
        }
    }
    if (!mode) {
        const ArtInChipYUVLayout *layout = artinchip_yuv_layout(src.format);

        if (!rot1 && !scaler_on &&
            (rot_w != dst.width || rot_h != dst.height)) {
            return false;
        }
        if (csc && layout) {
            pixels = ge_read_yuv(regs, &src, layout, scale_yuv,
                                 scale_yuv ? scaled_w : src.width,
                                 scale_yuv ? scaled_h : src.height, attrs);
        } else if (!csc && ge_surface_valid(&src, false)) {
            pixels = ge_read_surface(&src, attrs);
        }
        if (!pixels) {
            return false;
        }
    }

    for (unsigned row = 0; row < dst.height; row++) {
        hwaddr address = dst.address + (hwaddr)row * dst.stride;
        uint32_t row_color = mode == GE_FILL_VERTICAL ?
            ge_fill_color(fill_color, &regs[GE_SRC_GRADIENT / 4], row) :
            fill_color;
        unsigned first = dst.width;
        unsigned end = 0;

        for (unsigned col = 0; col < dst.width; col++) {
            uint32_t pixel;

            if (rot1) {
                int dx = (int)col - sextract32(dst_center, 0, 14);
                int dy = (int)row - sextract32(dst_center, 16, 14);
                int x = sextract32(src_center, 0, 14) +
                        ((cosine * dx + sine * dy + 2048) >> 12);
                int y = sextract32(src_center, 16, 14) +
                        ((cosine * dy - sine * dx + 2048) >> 12);

                if (x < 0 || x >= src.width || y < 0 || y >= src.height) {
                    continue;
                }
                pixel = ge_sample(&src, pixels, x, y, 0, ctrl);
            } else if (scale_rgb) {
                unsigned x = col;
                unsigned y = row;

                artinchip_pixel_unrotate(scaled_w, scaled_h, rotation,
                                         &x, &y);
                x = ge_scaled_position(regs + GE_SCALER_H / 4, x, src.width);
                y = ge_scaled_position(regs + GE_SCALER_V / 4, y, src.height);
                pixel = ge_sample_scaled_rgb(&src, pixels, x, y, ctrl,
                                             s->rgb_bilinear);
            } else if (mode == GE_SRC_BUFFER) {
                pixel = ge_sample(&src, pixels, col, row, rotation,
                                  scale_yuv ? ctrl & ~0xc0 : ctrl);
            } else if (mode == GE_FILL_HORIZONTAL) {
                pixel = ge_fill_color(fill_color, &regs[GE_SRC_GRADIENT / 4],
                                      col);
            } else {
                pixel = row_color;
            }

            if (read_background) {
                unsigned offset = (row * background.width + col) *
                                  background.bpp;
                uint32_t back = artinchip_rgb_load(background_pixels + offset,
                                                  background.format);

                if (keying && (pixel & 0xffffff) == key) {
                    pixel = back;
                } else if (blending) {
                    pixel = ge_blend(pixel, back, ctrl, dst_ctrl, blend);
                }
            }
            artinchip_rgb_store(line + col * dst.bpp, dst.format, pixel);
            first = MIN(first, col);
            end = col + 1;
        }
        if (end > first &&
            dma_memory_write(&address_space_memory, address + first * dst.bpp,
                             line + first * dst.bpp,
                             (end - first) * dst.bpp, attrs) != MEMTX_OK) {
            return false;
        }
    }
    return true;
}

static void ge_update_irq(ArtInChipGEState *s)
{
    qemu_set_irq(s->irq, clock_is_enabled(s->clock) &&
                 (s->regs[GE_STATUS / 4] & s->regs[GE_IRQ_ENABLE / 4]));
}

static bool ge_rw_register(hwaddr offset)
{
    switch (offset) {
    case 0x010 ... 0x03c:
    case 0x050 ... 0x094:
    case 0x100 ... 0x244:
    case 0x400 ... 0x7bc:
        return true;
    default:
        return false;
    }
}

static bool ge_read_commands(uint32_t base, uint32_t capacity, uint32_t offset,
                             void *data, unsigned size)
{
    MemTxAttrs attrs = { .memory = true };
    unsigned first = MIN(size, capacity - offset);

    if (dma_memory_read(&address_space_memory, base + offset, data, first,
                         attrs) != MEMTX_OK) {
        return false;
    }
    return first == size ||
           dma_memory_read(&address_space_memory, base,
                           (uint8_t *)data + first, size - first,
                           attrs) == MEMTX_OK;
}

static bool ge_queued_task(ArtInChipGEState *s)
{
    uint32_t base = s->regs[GE_CMD_BASE / 4];
    hwaddr end = (hwaddr)s->regs[GE_CMD_END / 4] + 1;
    uint32_t length = s->regs[GE_CMD_LENGTH / 4];
    uint32_t start = s->regs[GE_CMD_OFFSET / 4];
    uint32_t capacity;

    if (end <= base || end - base > GE_CMD_MAX_BYTES ||
        ((base | end | length | start) & 7)) {
        return false;
    }
    capacity = end - base;
    if (!length || length > capacity || start >= capacity ||
        !ge_dma_range(base, capacity, false)) {
        return false;
    }

    while (s->cmd_consumed < length) {
        uint32_t header;
        uint32_t payload[GE_REG_COUNT];
        uint32_t offset = (start + s->cmd_consumed) % capacity;
        unsigned reg, words, group_size;

        if (!ge_read_commands(base, capacity, offset, &header,
                              sizeof(header))) {
            return false;
        }
        header = le32_to_cpu(header);
        reg = header >> 16;
        words = extract32(header, 2, 14);
        group_size = ROUND_UP((words + 1) * sizeof(uint32_t), 8);
        if (!words || words > ARRAY_SIZE(payload) || (header & BIT(1)) ||
            (reg & 3) || group_size > length - s->cmd_consumed) {
            return false;
        }
        if (!ge_read_commands(base, capacity, (offset + 4) % capacity,
                              payload, words * sizeof(uint32_t))) {
            return false;
        }
        for (unsigned word = 0; word < words; word++, reg += 4) {
            if (!ge_rw_register(reg) ||
                (reg >= GE_CMD_BASE && reg <= GE_CMD_LENGTH)) {
                return false;
            }
            s->regs[reg / 4] = le32_to_cpu(payload[word]);
        }
        s->cmd_consumed += group_size;
        if (header & BIT(0)) {
            return ge_render(s);
        }
    }
    return false;
}

static void ge_finish(void *opaque)
{
    ArtInChipGEState *s = opaque;
    bool queued = s->regs[GE_START / 4] & GE_CMD_QUEUE;
    bool success = queued ? ge_queued_task(s) : ge_render(s);

    trace_artinchip_ge_finish(queued, success);
    if (success && queued && s->cmd_consumed < s->regs[GE_CMD_LENGTH / 4]) {
        timer_mod(&s->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + GE_JOB_NS);
        return;
    }
    s->cmd_consumed = 0;
    s->regs[GE_STATUS / 4] &= ~GE_BUSY;
    s->regs[GE_STATUS / 4] |= success ? GE_DONE : GE_ERROR;
    s->regs[GE_START / 4] &= ~GE_START_JOB;
    ge_update_irq(s);
}

static void ge_clock_update(void *opaque, ClockEvent event)
{
    ArtInChipGEState *s = opaque;

    if (clock_is_enabled(s->clock) && (s->regs[GE_STATUS / 4] & GE_BUSY)) {
        timer_mod(&s->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + GE_JOB_NS);
    } else {
        timer_del(&s->timer);
    }
    ge_update_irq(s);
}

static uint64_t ge_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipGEState *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return 0;
    }
    if (offset <= GE_START || ge_rw_register(offset)) {
        return s->regs[offset / 4];
    }
    qemu_log_mask(LOG_UNIMP, "artinchip-ge: read 0x%" HWADDR_PRIx "\n", offset);
    return 0;
}

static void ge_write(void *opaque, hwaddr offset, uint64_t value, unsigned size)
{
    ArtInChipGEState *s = opaque;
    bool busy = s->regs[GE_STATUS / 4] & GE_BUSY;

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    switch (offset) {
    case GE_IRQ_ENABLE:
        s->regs[offset / 4] = value & GE_IRQ_MASK;
        ge_update_irq(s);
        break;
    case GE_STATUS:
        s->regs[offset / 4] &= ~(value & GE_IRQ_MASK);
        ge_update_irq(s);
        break;
    case GE_START:
        if ((value & GE_SOFT_RESET) && !(value & GE_START_JOB)) {
            timer_del(&s->timer);
            s->regs[GE_STATUS / 4] = 0;
            ge_update_irq(s);
        } else if (busy) {
            break;
        }
        s->regs[offset / 4] = value & (GE_CMD_QUEUE | GE_START_JOB);
        s->cmd_consumed = 0;
        if (value & GE_START_JOB) {
            s->regs[GE_STATUS / 4] |= GE_BUSY;
            ge_clock_update(s, ClockUpdate);
        }
        break;
    default:
        if (ge_rw_register(offset)) {
            if (!busy) {
                s->regs[offset / 4] = value;
            }
        } else {
            qemu_log_mask(LOG_UNIMP, "artinchip-ge: write 0x%" HWADDR_PRIx "\n",
                          offset);
        }
        break;
    }
}

static const MemoryRegionOps ge_ops = {
    .read = ge_read,
    .write = ge_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void ge_reset_in(void *opaque, int index, int level)
{
    if (level) {
        device_cold_reset(opaque);
    }
}

static void ge_init(Object *obj)
{
    ArtInChipGEState *s = ARTINCHIP_GE(obj);

    timer_init_ns(&s->timer, QEMU_CLOCK_VIRTUAL, ge_finish, s);
    s->clock = qdev_init_clock_in(DEVICE(s), "clock", ge_clock_update,
                                  s, ClockUpdate);
    qdev_init_gpio_in_named(DEVICE(s), ge_reset_in, "reset", 1);
    memory_region_init_io(&s->mmio, obj, &ge_ops, s, TYPE_ARTINCHIP_GE, 0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
}

static void ge_reset(Object *obj, ResetType type)
{
    ArtInChipGEState *s = ARTINCHIP_GE(obj);

    memset(s->regs, 0, sizeof(s->regs));
    s->cmd_consumed = 0;
    timer_del(&s->timer);
    ge_update_irq(s);
}

static int ge_post_load(void *opaque, int version_id)
{
    ArtInChipGEState *s = opaque;

    if ((s->cmd_consumed & 7) || s->cmd_consumed > s->regs[GE_CMD_LENGTH / 4]) {
        return -EINVAL;
    }
    ge_update_irq(s);
    return 0;
}

static const VMStateDescription ge_vmstate = {
    .name = TYPE_ARTINCHIP_GE,
    .version_id = 2,
    .minimum_version_id = 1,
    .post_load = ge_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, ArtInChipGEState, GE_REG_COUNT),
        VMSTATE_CLOCK(clock, ArtInChipGEState),
        VMSTATE_TIMER(timer, ArtInChipGEState),
        VMSTATE_UINT32_V(cmd_consumed, ArtInChipGEState, 2),
        VMSTATE_END_OF_LIST()
    },
};

static const Property ge_properties[] = {
    DEFINE_PROP_BOOL("rgb-bilinear", ArtInChipGEState, rgb_bilinear, false),
};

static void ge_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->user_creatable = false;
    dc->vmsd = &ge_vmstate;
    device_class_set_props(dc, ge_properties);
    RESETTABLE_CLASS(klass)->phases.hold = ge_reset;
}

static const TypeInfo ge_types[] = {
    {
        .name = TYPE_ARTINCHIP_GE,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipGEState),
        .instance_init = ge_init,
        .class_init = ge_class_init,
    },
};

DEFINE_TYPES(ge_types)
