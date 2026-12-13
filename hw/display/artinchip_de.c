/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/host-utils.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/display/artinchip_de.h"
#include "migration/vmstate.h"
#include "system/dma.h"
#include "ui/console.h"
#include "ui/surface.h"
#include "artinchip_pixel.h"

/* D21x register layout, cross-checked with the Luban-Lite and Luban HALs. */
#define DE_CONTROL          0x000
#define DE_GAMMA_ENABLE     BIT(1)
#define DE_CCM_ENABLE       BIT(2)
#define DE_CONFIG_UPDATE    0x008
#define DE_COLOR_DEPTH      0x00c
#define DE_DEPTH_MASK       0x030303
#define DE_VERSION          0x010
#define DE_VIDEO_CTRL       0x020
#define DE_VIDEO_SIZE       0x024
#define DE_VIDEO_STRIDE     0x030
#define DE_VIDEO_ADDR       0x040
#define DE_VIDEO_CSC        0x070
#define DE_VIDEO_CSC_LAST   0x09c
#define DE_UI_CTRL          0x0a0
#define DE_UI_SIZE          0x0a4
#define DE_UI_KEY           0x0ac
#define DE_UI_RECTS         0x0b0
#define DE_UI_RECT0         0x0c0
#define DE_RECT_COUNT       4
#define DE_BG_COLOR         0x100
#define DE_OUTPUT_SIZE      0x104
#define DE_UI_OFFSET        0x10c
#define DE_VIDEO_OFFSET     0x114
#define DE_LAYER_END        0x118
#define DE_SCALER_CTRL      0x120
#define DE_SCALER_CH0       0x130
#define DE_SCALER_CH1       0x150
#define DE_SCALER_END       0x168
#define DE_WB_CTRL          0x170
#define DE_SW_RESET         BIT(16)
#define DE_TIMING_CTRL      0x1d0
#define DE_IRQ_ENABLE       0x1d4
#define DE_IRQ_STATUS       0x1d8
#define DE_TIMING_LINE      0x1dc
#define DE_LINE_MASK        0x1fff1fff
#define DE_TIMING_SIZE      0x1e0
#define DE_H_PORCH          0x1e4
#define DE_V_PORCH          0x1e8
#define DE_SYNC             0x1ec
#define DE_POLARITY         0x1f0
#define DE_QOS_FIRST        0x880
#define DE_QOS_LAST         0x890
#define DE_CCM_FIRST        0x900
#define DE_CCM_LAST         0x92c
#define DE_CCM_WORDS        12
#define DE_GAMMA_FIRST      0x940
#define DE_GAMMA_LAST       0x9fc
#define DE_GAMMA_POINTS     64
#define DE_GAMMA_WORDS      (DE_GAMMA_POINTS / 4)
#define DE_VBLANK           BIT(0)
#define DE_LINE             BIT(1)
#define DE_UNDERFLOW        BIT(2)
#define DE_CONFIG_DONE      BIT(3)
#define DE_IRQ_W1C_MASK     (DE_VBLANK | DE_UNDERFLOW)
#define DE_MAX_DIM          2048
#define DE_REG_COUNT        ((DE_QOS_LAST + 4) / 4)
#define DE_LAYER_WORDS      (DE_LAYER_END / 4)
#define DE_SCALER_WORDS     ((DE_SCALER_END - DE_SCALER_CTRL) / 4)
#define DE_SCALE_OUT_SIZE   1
#define DE_SCALE_H_PHASE    2
#define DE_SCALE_V_PHASE    4

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipDEState, ARTINCHIP_DE)

struct ArtInChipDEState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *bus_clock;
    Clock *pixel_clock;
    qemu_irq irq;
    QEMUTimer frame_timer;
    QEMUTimer line_timer;
    QemuConsole *console;
    uint32_t regs[DE_REG_COUNT];
    uint32_t active[DE_LAYER_WORDS];
    uint32_t scaler[DE_SCALER_WORDS];
    uint32_t ccm[DE_CCM_WORDS];
    uint32_t gamma[3][DE_GAMMA_WORDS];
    bool color_correction;
    bool output_enabled;
    bool redraw;
};

static unsigned de_width(uint32_t word)
{
    return extract32(word, 0, 13);
}

static unsigned de_height(uint32_t word)
{
    return extract32(word, 16, 13);
}

static uint32_t de_blend(uint32_t dst, uint32_t src, unsigned alpha)
{
    uint32_t result = 0;

    for (unsigned shift = 0; shift < 24; shift += 8) {
        unsigned foreground = extract32(src, shift, 8);
        unsigned background = extract32(dst, shift, 8);

        result |= ((foreground * alpha + background * (255 - alpha) + 127) /
                   255) << shift;
    }
    return result;
}

static bool de_draw_rect(DisplaySurface *surface, uint32_t ctrl, uint32_t key,
                         uint32_t addr, unsigned stride, uint32_t size,
                         unsigned x, unsigned y, unsigned limit_x,
                         unsigned limit_y)
{
    unsigned format = extract32(ctrl, 8, 7);
    unsigned bpp = artinchip_rgb_bytes(format);
    unsigned width = de_width(size);
    unsigned height = de_height(size);
    unsigned alpha_mode = extract32(ctrl, 22, 2);
    unsigned global_alpha = ctrl >> 24;
    uint8_t line[DE_MAX_DIM * 4];
    unsigned bytes;

    if (x >= limit_x || y >= limit_y || !width || !height) {
        return true;
    }
    if (!bpp) {
        qemu_log_mask(LOG_UNIMP, "artinchip-de: pixel format 0x%x\n", format);
        return true;
    }
    if (stride < width * bpp) {
        return false;
    }
    width = MIN(width, limit_x - x);
    height = MIN(height, limit_y - y);
    bytes = width * bpp;
    if ((uint64_t)addr + (uint64_t)(height - 1) * stride + bytes >
        UINT64_C(1) << 32) {
        return false;
    }

    for (unsigned row = 0; row < height; row++) {
        uint32_t *dst = (uint32_t *)((uint8_t *)surface_data(surface) +
                        (y + row) * surface_stride(surface)) + x;
        MemTxAttrs attrs = { .memory = true };
        hwaddr row_addr = addr + (hwaddr)row * stride;

        if (dma_memory_read(&address_space_memory, row_addr, line, bytes,
                            attrs) != MEMTX_OK) {
            return false;
        }
        for (unsigned col = 0; col < width; col++) {
            uint32_t pixel = artinchip_rgb_load(line + col * bpp, format);
            unsigned alpha = 255;

            if ((ctrl & BIT(1)) && (pixel & 0xffffff) == key) {
                continue;
            }
            if (ctrl & BIT(2)) {
                alpha = pixel >> 24;
                if (alpha_mode == 1) {
                    alpha = global_alpha;
                } else if (alpha_mode == 2) {
                    alpha = (alpha * global_alpha + 127) / 255;
                }
            }
            dst[col] = alpha == 255 ? pixel & 0xffffff :
                       de_blend(dst[col], pixel, alpha);
        }
    }
    return true;
}

static void de_update_irq(ArtInChipDEState *s)
{
    qemu_set_irq(s->irq, clock_is_enabled(s->bus_clock) &&
                  (s->regs[DE_IRQ_STATUS / 4] & s->regs[DE_IRQ_ENABLE / 4]));
}

static bool de_plane_valid(uint32_t addr, unsigned stride, unsigned width,
                           unsigned height)
{
    return stride >= width &&
           (uint64_t)addr + (uint64_t)(height - 1) * stride + width <=
           (UINT64_C(1) << 32);
}

static bool de_read_plane(uint32_t addr, unsigned stride, unsigned row,
                          uint8_t *line, unsigned bytes)
{
    MemTxAttrs attrs = { .memory = true };
    hwaddr row_addr = addr + (hwaddr)row * stride;

    return dma_memory_read(&address_space_memory, row_addr, line, bytes,
                           attrs) == MEMTX_OK;
}

static unsigned de_scaled_coord(const uint32_t *phase_ratio, unsigned coord,
                                unsigned input_size)
{
    unsigned phase = extract32(phase_ratio[0], 0, 20);
    unsigned ratio = extract32(phase_ratio[1], 0, 21);
    uint64_t pos = (uint64_t)coord * ratio + phase;

    return MIN(pos >> 16, input_size - 1);
}

static bool de_draw_yuv(ArtInChipDEState *s, DisplaySurface *surface,
                        const ArtInChipYUVLayout *layout, unsigned x,
                        unsigned y, unsigned limit_x, unsigned limit_y)
{
    const uint32_t *regs = s->active;
    const uint32_t *addr = regs + DE_VIDEO_ADDR / 4;
    const uint32_t *luma = s->scaler + (DE_SCALER_CH0 - DE_SCALER_CTRL) / 4;
    const uint32_t *chroma = s->scaler + (DE_SCALER_CH1 - DE_SCALER_CTRL) / 4;
    uint32_t size = regs[DE_VIDEO_SIZE / 4];
    uint32_t stride = regs[DE_VIDEO_STRIDE / 4];
    unsigned width = de_width(size);
    unsigned height = de_height(size);
    unsigned chroma_width = DIV_ROUND_UP(width, layout->hsub);
    unsigned chroma_height = DIV_ROUND_UP(height, layout->vsub);
    bool planar = layout->chroma_planes == 2;
    bool packed = layout->packed;
    bool scaled = s->scaler[0] & BIT(0);
    unsigned luma_bytes = width * (packed ? 2 : 1);
    unsigned chroma_bytes = chroma_width * (planar ? 1 : 2);
    unsigned stride_y = de_width(stride);
    unsigned stride_uv = de_height(stride);
    unsigned draw_w = scaled ? de_width(luma[DE_SCALE_OUT_SIZE]) : width;
    unsigned draw_h = scaled ? de_height(luma[DE_SCALE_OUT_SIZE]) : height;
    int matrix[3][4];
    uint8_t line_y[DE_MAX_DIM * 2], line_uv[DE_MAX_DIM * 2], line_v[DE_MAX_DIM];

    if (x >= limit_x || y >= limit_y || !draw_w || !draw_h) {
        return true;
    }
    if (!width || !height || width > DE_MAX_DIM || height > DE_MAX_DIM ||
        (packed && (width & 1)) ||
        !de_plane_valid(addr[0], stride_y, luma_bytes, height) ||
        (layout->chroma_planes &&
         !de_plane_valid(addr[1], stride_uv, chroma_bytes, chroma_height)) ||
        (planar && !de_plane_valid(addr[2], stride_uv, chroma_bytes,
                                  chroma_height))) {
        return false;
    }
    artinchip_yuv_matrix(matrix, regs + DE_VIDEO_CSC / 4);
    draw_w = MIN(draw_w, limit_x - x);
    draw_h = MIN(draw_h, limit_y - y);
    for (unsigned row = 0; row < draw_h; row++) {
        uint32_t *dst = (uint32_t *)(surface_data(surface) +
                        (y + row) * surface_stride(surface)) + x;
        unsigned row_y = scaled ?
            de_scaled_coord(luma + DE_SCALE_V_PHASE, row, height) : row;
        unsigned row_uv = scaled ?
            de_scaled_coord(chroma + DE_SCALE_V_PHASE, row, chroma_height) :
            row / layout->vsub;
        const uint8_t *packed_uv = row_uv == row_y ? line_y : line_uv;

        if (!de_read_plane(addr[0], stride_y, row_y, line_y, luma_bytes) ||
            (packed && row_uv != row_y &&
             !de_read_plane(addr[0], stride_y, row_uv, line_uv, luma_bytes)) ||
            (layout->chroma_planes &&
             !de_read_plane(addr[1], stride_uv, row_uv, line_uv,
                            chroma_bytes)) ||
            (planar && !de_read_plane(addr[2], stride_uv, row_uv, line_v,
                                      chroma_bytes))) {
            return false;
        }
        for (unsigned col = 0; col < draw_w; col++) {
            unsigned col_y = scaled ?
                de_scaled_coord(luma + DE_SCALE_H_PHASE, col, width) : col;
            unsigned col_uv = scaled ?
                de_scaled_coord(chroma + DE_SCALE_H_PHASE, col, chroma_width) :
                col / layout->hsub;

            dst[col] = artinchip_yuv_sample(layout, matrix, line_y, col_y,
                                            packed ? packed_uv : line_uv,
                                            col_uv, line_v);
        }
    }
    return true;
}

static void de_correct_color(ArtInChipDEState *s, DisplaySurface *surface,
                             unsigned width, unsigned height)
{
    uint32_t control = s->active[DE_CONTROL / 4];
    uint32_t depth = s->active[DE_COLOR_DEPTH / 4];
    int32_t ccm[3][4];
    uint8_t gamma[3][256];

    for (unsigned channel = 0; channel < 3; channel++) {
        for (unsigned coeff = 0; coeff < 4; coeff++) {
            ccm[channel][coeff] = sextract32(s->ccm[4 * channel + coeff],
                                            0, coeff == 3 ? 9 : 12);
        }
        if (control & DE_GAMMA_ENABLE) {
            const uint32_t *table = s->gamma[channel];

            for (unsigned value = 0; value < 256; value++) {
                unsigned index = value >> 2;
                unsigned next = MIN(index + 1, DE_GAMMA_POINTS - 1);
                unsigned fraction = value & 3;
                unsigned low = extract32(table[index / 4], 8 * (index % 4), 8);
                unsigned high = extract32(table[next / 4], 8 * (next % 4), 8);

                gamma[channel][value] =
                    (low * (4 - fraction) + high * fraction) / 4;
            }
        }
    }
    for (unsigned row = 0; row < height; row++) {
        uint32_t *dst = (uint32_t *)(surface_data(surface) +
                                     row * surface_stride(surface));

        for (unsigned col = 0; col < width; col++) {
            uint32_t pixel = dst[col];
            int rgb[] = { extract32(pixel, 16, 8), extract32(pixel, 8, 8),
                          extract32(pixel, 0, 8) };

            dst[col] = 0;
            for (unsigned channel = 0; channel < 3; channel++) {
                unsigned shift = 16 - 8 * channel;
                int value = rgb[channel];

                if (control & DE_CCM_ENABLE) {
                    const int32_t *coeff = ccm[channel];

                    value = ((coeff[0] * rgb[0] + coeff[1] * rgb[1] +
                              coeff[2] * rgb[2]) >> 8) + coeff[3];
                    value = CLAMP(value, 0, 255);
                }
                if (control & DE_GAMMA_ENABLE) {
                    value = gamma[channel][value];
                }
                switch (extract32(depth, shift, 2)) {
                case 1:
                    value = (value & 0xfc) | (value >> 6);
                    break;
                case 2:
                    value = artinchip_expand_5bit(value >> 3);
                    break;
                }
                dst[col] |= (uint32_t)value << shift;
            }
        }
    }
}

static bool de_scanout(ArtInChipDEState *s, bool blank)
{
    uint32_t *regs = s->active;
    DisplaySurface *surface = qemu_console_surface(s->console);
    uint32_t size = regs[DE_OUTPUT_SIZE / 4];
    unsigned width = de_width(size);
    unsigned height = de_height(size);
    uint32_t bg = regs[DE_BG_COLOR / 4] & 0xffffff;
    uint32_t ctrl = regs[DE_UI_CTRL / 4];
    uint32_t origin = regs[DE_UI_OFFSET / 4];
    uint32_t ui_size = regs[DE_UI_SIZE / 4];
    bool ok = true;

    if (blank || !width || !height ||
        width > DE_MAX_DIM || height > DE_MAX_DIM) {
        memset(surface_data(surface), 0,
               surface_stride(surface) * surface_height(surface));
        qemu_console_update(s->console, 0, 0, surface_width(surface),
                            surface_height(surface));
        return true;
    }
    qemu_console_resize(s->console, width, height);
    surface = qemu_console_surface(s->console);
    for (unsigned row = 0; row < height; row++) {
        uint32_t *dst = (uint32_t *)((uint8_t *)surface_data(surface) +
                                   row * surface_stride(surface));

        for (unsigned col = 0; col < width; col++) {
            dst[col] = bg;
        }
    }
    if (regs[DE_VIDEO_CTRL / 4] & BIT(0)) {
        uint32_t offset = regs[DE_VIDEO_OFFSET / 4];
        uint32_t video_ctrl = regs[DE_VIDEO_CTRL / 4];
        unsigned format = extract32(video_ctrl, 8, 7);
        unsigned x = de_width(offset);
        unsigned y = de_height(offset);
        const ArtInChipYUVLayout *layout = artinchip_yuv_layout(format);

        if (layout) {
            ok = de_draw_yuv(s, surface, layout, x, y, width, height);
        } else {
            ok = de_draw_rect(surface, video_ctrl & ~6, 0,
                              regs[DE_VIDEO_ADDR / 4],
                              de_width(regs[DE_VIDEO_STRIDE / 4]),
                              regs[DE_VIDEO_SIZE / 4], x, y, width, height);
        }
    }
    if (ctrl & BIT(0)) {
        unsigned limit_x = MIN(width, de_width(origin) + de_width(ui_size));
        unsigned limit_y = MIN(height, de_height(origin) + de_height(ui_size));
        uint32_t key = regs[DE_UI_KEY / 4] & 0xffffff;

        for (unsigned rect = 0; rect < DE_RECT_COUNT; rect++) {
            uint32_t *desc = regs + DE_UI_RECT0 / 4 + 4 * rect;

            if (regs[DE_UI_RECTS / 4] & BIT(rect)) {
                ok &= de_draw_rect(surface, ctrl, key,
                                   desc[3], desc[2] & 0x7fff, desc[0],
                                   de_width(origin) + de_width(desc[1]),
                                   de_height(origin) + de_height(desc[1]),
                                   limit_x, limit_y);
            }
        }
    }
    if (!s->output_enabled) {
        memset(surface_data(surface), 0, surface_stride(surface) * height);
    } else if (s->color_correction &&
               ((regs[DE_CONTROL / 4] & (DE_CCM_ENABLE | DE_GAMMA_ENABLE)) ||
                regs[DE_COLOR_DEPTH / 4])) {
        de_correct_color(s, surface, width, height);
    }
    qemu_console_update(s->console, 0, 0, width, height);
    return ok;
}

static uint64_t de_frame_period(ArtInChipDEState *s, uint64_t *line_delay)
{
    uint32_t size = s->regs[DE_TIMING_SIZE / 4];
    uint32_t hporch = s->regs[DE_H_PORCH / 4];
    uint32_t vporch = s->regs[DE_V_PORCH / 4];
    uint32_t sync = s->regs[DE_SYNC / 4];
    unsigned htotal = de_width(size) + de_width(hporch) + de_height(hporch) +
                      extract32(sync, 0, 11);
    unsigned vtotal = de_height(size) + de_width(vporch) + de_height(vporch) +
                      extract32(sync, 16, 11);
    unsigned line = de_width(s->regs[DE_TIMING_LINE / 4]);
    uint64_t period;

    if (!clock_is_enabled(s->bus_clock) || !clock_is_enabled(s->pixel_clock) ||
        !(s->regs[DE_TIMING_CTRL / 4] & BIT(0)) ||
        !de_width(size) || !de_height(size)) {
        return 0;
    }
    period = MAX(clock_ticks_to_ns(s->pixel_clock, (uint64_t)htotal * vtotal),
                 SCALE_MS);
    if (line_delay) {
        *line_delay = line < vtotal ? MAX(1, muldiv64(period, line, vtotal)) :
                      period;
    }
    return period;
}

static void de_schedule_line(ArtInChipDEState *s, uint64_t period,
                             uint64_t line_delay)
{
    int64_t deadline;

    timer_del(&s->line_timer);
    if (!s->color_correction || !timer_pending(&s->frame_timer) ||
        !period || line_delay >= period) {
        return;
    }
    deadline = timer_expire_time_ns(&s->frame_timer) - (period - line_delay);
    if (deadline > qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL)) {
        timer_mod(&s->line_timer, deadline);
    }
}

static void de_line_expire(void *opaque)
{
    ArtInChipDEState *s = opaque;

    s->regs[DE_IRQ_STATUS / 4] |= DE_LINE;
    de_update_irq(s);
}

static void de_schedule(ArtInChipDEState *s)
{
    uint64_t line_delay = 0;
    uint64_t period = de_frame_period(s, &line_delay);

    if (period) {
        timer_mod(&s->frame_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + period);
    } else {
        timer_del(&s->frame_timer);
        s->redraw = true;
    }
    de_schedule_line(s, period, line_delay);
}

static void de_frame(void *opaque)
{
    ArtInChipDEState *s = opaque;

    if (s->regs[DE_CONFIG_UPDATE / 4] & BIT(0)) {
        memcpy(s->active, s->regs, sizeof(s->active));
        memcpy(s->scaler, s->regs + DE_SCALER_CTRL / 4, sizeof(s->scaler));
        if (s->color_correction) {
            s->regs[DE_CONFIG_UPDATE / 4] = 0;
            s->regs[DE_IRQ_STATUS / 4] |= DE_CONFIG_DONE;
        }
    }
    /* Host scanout work must not extend the programmed frame period. */
    de_schedule(s);
    if (!de_scanout(s, false)) {
        s->regs[DE_IRQ_STATUS / 4] |= DE_UNDERFLOW;
    }
    s->redraw = false;
    s->regs[DE_IRQ_STATUS / 4] |= DE_VBLANK;
    de_update_irq(s);
}

static void de_clock_update(void *opaque, ClockEvent event)
{
    ArtInChipDEState *s = opaque;

    de_schedule(s);
    de_update_irq(s);
}

static bool de_refresh(void *opaque)
{
    ArtInChipDEState *s = opaque;

    if (s->redraw) {
        de_scanout(s, !de_frame_period(s, NULL));
        s->redraw = false;
    }
    return true;
}

static const GraphicHwOps de_graphic_ops = {
    .gfx_update = de_refresh,
};

static bool de_rw_register(hwaddr offset)
{
    switch (offset) {
    case DE_VIDEO_CTRL:
    case DE_VIDEO_SIZE:
    case DE_VIDEO_STRIDE:
    case DE_VIDEO_ADDR ... DE_VIDEO_ADDR + 8:
    case DE_VIDEO_CSC ... DE_VIDEO_CSC_LAST:
    case DE_UI_CTRL ... DE_UI_RECTS:
    case DE_UI_RECT0 ... DE_LAYER_END - 4:
    case DE_SCALER_CTRL ... DE_SCALER_END - 4:
    case DE_TIMING_CTRL ... DE_IRQ_ENABLE:
    case DE_TIMING_LINE ... DE_POLARITY:
    case DE_QOS_FIRST ... DE_QOS_LAST:
        return true;
    default:
        return false;
    }
}

static uint64_t de_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipDEState *s = opaque;

    if (!clock_is_enabled(s->bus_clock)) {
        return 0;
    }
    if (s->color_correction) {
        if (offset == DE_CONTROL || offset == DE_COLOR_DEPTH) {
            return s->regs[offset / 4];
        }
        if (offset == DE_VERSION) {
            return 0x102;
        }
        if (offset >= DE_CCM_FIRST && offset <= DE_CCM_LAST) {
            return s->ccm[(offset - DE_CCM_FIRST) / 4];
        }
        if (offset >= DE_GAMMA_FIRST && offset <= DE_GAMMA_LAST) {
            unsigned index = (offset - DE_GAMMA_FIRST) / 4;

            return s->gamma[index / DE_GAMMA_WORDS][index % DE_GAMMA_WORDS];
        }
    }
    if (offset == DE_IRQ_STATUS || offset == DE_CONFIG_UPDATE ||
        offset == DE_WB_CTRL || de_rw_register(offset)) {
        return s->regs[offset / 4];
    }
    qemu_log_mask(LOG_UNIMP, "artinchip-de: read 0x%" HWADDR_PRIx "\n", offset);
    return 0;
}

static void de_write(void *opaque, hwaddr offset, uint64_t value, unsigned size)
{
    ArtInChipDEState *s = opaque;
    uint32_t config_irq = s->color_correction ? DE_CONFIG_DONE : 0;
    uint32_t w1c_mask = DE_IRQ_W1C_MASK | (s->color_correction ? DE_LINE : 0);

    if (!clock_is_enabled(s->bus_clock)) {
        return;
    }
    if (s->color_correction) {
        if (offset == DE_CONTROL) {
            s->regs[DE_CONTROL / 4] = value & 7;
            return;
        }
        if (offset == DE_COLOR_DEPTH) {
            s->regs[DE_COLOR_DEPTH / 4] = value & DE_DEPTH_MASK;
            return;
        }
        if (offset >= DE_CCM_FIRST && offset <= DE_CCM_LAST) {
            unsigned index = (offset - DE_CCM_FIRST) / 4;

            s->ccm[index] = value & (index % 4 == 3 ? 0x1ff : 0xfff);
            return;
        }
        if (offset >= DE_GAMMA_FIRST && offset <= DE_GAMMA_LAST) {
            unsigned index = (offset - DE_GAMMA_FIRST) / 4;

            s->gamma[index / DE_GAMMA_WORDS][index % DE_GAMMA_WORDS] = value;
            return;
        }
    }
    switch (offset) {
    case DE_CONFIG_UPDATE:
        s->regs[offset / 4] = value & BIT(0);
        break;
    case DE_IRQ_STATUS:
        s->regs[offset / 4] &= ~((value & w1c_mask) | config_irq);
        s->regs[offset / 4] |= value & config_irq;
        de_update_irq(s);
        break;
    case DE_IRQ_ENABLE:
        s->regs[offset / 4] = value & (w1c_mask | config_irq);
        de_update_irq(s);
        break;
    case DE_TIMING_LINE: {
        uint64_t line_delay = 0;
        uint64_t period;

        s->regs[offset / 4] = value &
            (s->color_correction ? DE_LINE_MASK : UINT32_MAX);
        period = de_frame_period(s, &line_delay);
        de_schedule_line(s, period, line_delay);
        break;
    }
    case DE_TIMING_CTRL:
    case DE_TIMING_SIZE ... DE_SYNC:
        s->regs[offset / 4] = value;
        de_schedule(s);
        break;
    case DE_WB_CTRL:
        s->regs[offset / 4] = value & DE_SW_RESET;
        if (value & ~DE_SW_RESET) {
            qemu_log_mask(LOG_UNIMP, "artinchip-de: writeback control\n");
        }
        break;
    default:
        if (de_rw_register(offset)) {
            s->regs[offset / 4] = value;
        } else {
            qemu_log_mask(LOG_UNIMP, "artinchip-de: write 0x%" HWADDR_PRIx "\n",
                          offset);
        }
        break;
    }
}

static const MemoryRegionOps de_mmio_ops = {
    .read = de_read,
    .write = de_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void de_reset_in(void *opaque, int index, int level)
{
    if (level) {
        device_cold_reset(opaque);
    }
}

static void de_output_enable(void *opaque, int index, int level)
{
    ArtInChipDEState *s = opaque;

    s->output_enabled = level;
    s->redraw = true;
}

static void de_init(Object *obj)
{
    ArtInChipDEState *s = ARTINCHIP_DE(obj);

    timer_init_ns(&s->frame_timer, QEMU_CLOCK_VIRTUAL, de_frame, s);
    timer_init_ns(&s->line_timer, QEMU_CLOCK_VIRTUAL, de_line_expire, s);
    s->bus_clock = qdev_init_clock_in(DEVICE(s), "bus-clock", de_clock_update,
                                      s, ClockUpdate);
    s->pixel_clock = qdev_init_clock_in(DEVICE(s), "pixel-clock",
                                        de_clock_update, s, ClockUpdate);
    qdev_init_gpio_in_named(DEVICE(s), de_reset_in, "reset", 1);
    qdev_init_gpio_in_named(DEVICE(s), de_output_enable, "output-enable", 1);
    memory_region_init_io(&s->mmio, obj, &de_mmio_ops, s, TYPE_ARTINCHIP_DE,
                          0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
}

static void de_realize(DeviceState *dev, Error **errp)
{
    ArtInChipDEState *s = ARTINCHIP_DE(dev);

    s->console = qemu_graphic_console_create(dev, 0, &de_graphic_ops, s);
}

static void de_reset(Object *obj, ResetType type)
{
    ArtInChipDEState *s = ARTINCHIP_DE(obj);

    memset(s->regs, 0, sizeof(s->regs));
    memset(s->active, 0, sizeof(s->active));
    memset(s->scaler, 0, sizeof(s->scaler));
    memset(s->ccm, 0, sizeof(s->ccm));
    memset(s->gamma, 0, sizeof(s->gamma));
    s->ccm[0] = s->ccm[5] = s->ccm[10] = 0x100;
    if (s->color_correction) {
        s->regs[DE_TIMING_LINE / 4] = 2 << 16;
    }
    de_schedule(s);
    de_update_irq(s);
}

static int de_post_load(void *opaque, int version_id)
{
    ArtInChipDEState *s = opaque;

    s->redraw = true;
    de_update_irq(s);
    return 0;
}

static int de_pre_load(void *opaque)
{
    ArtInChipDEState *s = opaque;

    timer_del(&s->line_timer);
    return 0;
}

static bool de_color_correction_needed(void *opaque)
{
    return ARTINCHIP_DE(opaque)->color_correction;
}

static const VMStateDescription de_vmstate_color_correction = {
    .name = TYPE_ARTINCHIP_DE "/color-correction",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = de_color_correction_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(ccm, ArtInChipDEState, DE_CCM_WORDS),
        VMSTATE_UINT32_2DARRAY(gamma, ArtInChipDEState, 3, DE_GAMMA_WORDS),
        VMSTATE_END_OF_LIST()
    },
};

static bool de_line_pending(void *opaque)
{
    return timer_pending(&ARTINCHIP_DE(opaque)->line_timer);
}

static const VMStateDescription de_vmstate_line = {
    .name = TYPE_ARTINCHIP_DE "/line-compare",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = de_line_pending,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER(line_timer, ArtInChipDEState),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription de_vmstate = {
    .name = TYPE_ARTINCHIP_DE,
    .version_id = 2,
    .minimum_version_id = 1,
    .pre_load = de_pre_load,
    .post_load = de_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, ArtInChipDEState, DE_REG_COUNT),
        VMSTATE_UINT32_ARRAY(active, ArtInChipDEState, DE_LAYER_WORDS),
        VMSTATE_CLOCK(bus_clock, ArtInChipDEState),
        VMSTATE_CLOCK(pixel_clock, ArtInChipDEState),
        VMSTATE_TIMER(frame_timer, ArtInChipDEState),
        VMSTATE_UINT32_ARRAY_V(scaler, ArtInChipDEState, DE_SCALER_WORDS, 2),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &de_vmstate_color_correction,
        &de_vmstate_line,
        NULL,
    },
};

static const Property de_properties[] = {
    DEFINE_PROP_BOOL("color-correction", ArtInChipDEState,
                     color_correction, false),
};

static void de_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = de_realize;
    dc->user_creatable = false;
    dc->vmsd = &de_vmstate;
    device_class_set_props(dc, de_properties);
    rc->phases.hold = de_reset;
}

static const TypeInfo de_types[] = {
    {
        .name = TYPE_ARTINCHIP_DE,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipDEState),
        .instance_init = de_init,
        .class_init = de_class_init,
    },
};

DEFINE_TYPES(de_types)
