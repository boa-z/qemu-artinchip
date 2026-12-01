/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/host-utils.h"
#include "qemu/timer.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/sysbus.h"
#include "hw/display/artinchip_de_v20.h"
#include "migration/vmstate.h"
#include "ui/console.h"
#include "ui/surface.h"
#include "artinchip_graphics_dma.h"
#include "artinchip_pixel.h"

#define DE_SIZE 0x12000
#define DE_CTRL 0x0000
#define DE_TOP_INT 0x0004
#define DE_TOP_STATUS 0x0008
#define DE_LAYER_SELECT 0x0010
#define DE_CMD_BASE 0x0020
#define DE_CMD_HIGH 0x0024
#define DE_CMD_CONFIG 0x0028
#define DE_LAYER_BASE 0x1000
#define DE_PORT_BASE 0x10000
#define DE_LAYER_COUNT 4
#define DE_LAYER_STRIDE 0x1000
#define DE_LAYER_END (DE_LAYER_BASE + DE_LAYER_COUNT * DE_LAYER_STRIDE)
#define DE_COMP_ORDER 0x10004
#define DE_COMP_BG 0x10008
#define DE_TIMING_CTRL 0x10100
#define DE_TIMING_INT 0x10104
#define DE_TIMING_STATUS 0x10108
#define DE_TIMING_LINE 0x1010c
#define DE_TIMING_SIZE 0x10110
#define DE_H_PORCH 0x10114
#define DE_V_PORCH 0x10118
#define DE_SYNC 0x1011c
#define DE_CONFIG_UPDATE 0x10130
#define DE_ENABLE BIT(0)
#define DE_DISPLAY_MODE_MASK (3U << 8)
#define DE_VBLANK BIT(0)
#define DE_LINE BIT(1)
#define DE_UNDERFLOW BIT(2)
#define DE_CMD_DONE BIT(4)
#define DE_CMD_ERROR BIT(5)
#define DE_INIT_DONE BIT(31)
#define DE_CMD_READY BIT(31)
#define DE_CMD_LENGTH_MASK 0xffff
#define DE_UPDATE_ENABLE BIT(0)
#define DE_CMD_NODE_SIZE 16
#define DE_MAX_CMD_NODES 64
#define DE_MAX_PAYLOAD 1008
#define DE_MAX_DIM 2048
#define DE_LAYER_CSC 0x0a0
#define DE_LAYER_CSC_ENABLE BIT(16)
#define DE_LAYER_SCALER 0x100

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipDEV20State, ARTINCHIP_DE_V20)

struct ArtInChipDEV20State {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clock;
    Clock *pixel_clock;
    QEMUTimer frame_timer;
    QEMUTimer line_timer;
    qemu_irq top_irq;
    qemu_irq port_irq;
    QemuConsole *console;
    uint32_t regs[DE_SIZE / 4];
    bool redraw;
    bool output_enabled;
};

static void de_v20_irq(ArtInChipDEV20State *s)
{
    bool clock = clock_is_enabled(s->clock);

    qemu_set_irq(s->top_irq, clock &&
                 (s->regs[DE_TOP_STATUS / 4] & s->regs[DE_TOP_INT / 4]));
    qemu_set_irq(s->port_irq, clock &&
                 (s->regs[DE_TIMING_STATUS / 4] & s->regs[DE_TIMING_INT / 4]));
}

static bool de_v20_target(unsigned offset, unsigned length)
{
    return (offset >= 0x400 && offset + length <= 0x500) ||
           (offset >= DE_LAYER_BASE &&
            offset + length <= DE_LAYER_END) ||
           (offset >= DE_PORT_BASE && offset + length <= DE_PORT_BASE + 0x1000);
}

static bool de_v20_cmdq(ArtInChipDEV20State *s)
{
    const MemTxAttrs attrs = { .memory = true };
    uint8_t list[DE_MAX_CMD_NODES * DE_CMD_NODE_SIZE];
    uint8_t payload[DE_MAX_PAYLOAD];
    hwaddr base = s->regs[DE_CMD_BASE / 4] |
                  (uint64_t)(s->regs[DE_CMD_HIGH / 4] & 0xff) << 32;
    unsigned length = s->regs[DE_CMD_CONFIG / 4] & DE_CMD_LENGTH_MASK;
    hwaddr mmio_base = SYS_BUS_DEVICE(s)->mmio[0].addr;
    g_autofree uint32_t *next = NULL;

    if (length > sizeof(list) || (length % DE_CMD_NODE_SIZE) ||
        (base & 3) || !artinchip_graphics_ram(base, length, false) ||
        dma_memory_read(&address_space_memory, base, list, length,
                        attrs) != MEMTX_OK) {
        return false;
    }
    next = g_memdup2(s->regs, sizeof(s->regs));
    for (unsigned cursor = 0; cursor < length; cursor += DE_CMD_NODE_SIZE) {
        uint32_t source = ldl_le_p(list + cursor);
        unsigned bytes = ldl_le_p(list + cursor + 4);
        hwaddr address = ldl_le_p(list + cursor + 8);
        unsigned enable = ldl_le_p(list + cursor + 12);
        unsigned offset;

        if (!enable) {
            continue;
        }
        if (enable != 1 || address < mmio_base ||
            address >= mmio_base + DE_SIZE ||
            ((source | bytes | address) & 3) ||
            !bytes || bytes > sizeof(payload)) {
            return false;
        }
        offset = address - mmio_base;
        if (!de_v20_target(offset, bytes) ||
            !artinchip_graphics_ram(source, bytes, false) ||
            dma_memory_read(&address_space_memory, source, payload, bytes,
                            attrs) != MEMTX_OK) {
            return false;
        }
        for (unsigned pos = 0; pos < bytes; pos += 4) {
            uint32_t value = ldl_le_p(payload + pos);

            if (offset + pos == DE_TIMING_STATUS) {
                next[(offset + pos) / 4] &= ~value;
            } else {
                next[(offset + pos) / 4] = value;
            }
        }
    }
    memcpy(s->regs, next, sizeof(s->regs));
    return true;
}

static unsigned de_v20_sample(const uint32_t *scaler, unsigned coord,
                              unsigned limit)
{
    uint64_t pos = (uint64_t)coord * extract32(scaler[1], 0, 21) +
                   extract32(scaler[0], 0, 20);

    return MIN(pos >> 16, limit - 1);
}

static bool de_v20_draw_yuv(DisplaySurface *surface, const uint32_t *layer,
                            const uint32_t *address, uint32_t strides,
                            unsigned x, unsigned y, unsigned width,
                            unsigned height, const ArtInChipYUVLayout *layout)
{
    const MemTxAttrs attrs = { .memory = true };
    const uint32_t *csc = layer + DE_LAYER_CSC / 4;
    const uint32_t *scaler = layer + DE_LAYER_SCALER / 4;
    hwaddr luma = address[0] | (uint64_t)extract32(address[3], 0, 8) << 32;
    hwaddr cb = address[1] | (uint64_t)extract32(address[3], 8, 8) << 32;
    hwaddr cr = address[2] | (uint64_t)extract32(address[3], 16, 8) << 32;
    unsigned luma_stride = extract32(strides, 0, 16);
    unsigned chroma_stride = extract32(strides, 16, 16);
    bool planar = layout->chroma_planes == 2;
    bool packed = layout->packed;
    unsigned luma_bytes = width * (packed ? 2 : 1);
    unsigned chroma_width = DIV_ROUND_UP(width, layout->hsub);
    unsigned chroma_height = DIV_ROUND_UP(height, layout->vsub);
    unsigned chroma_bytes = chroma_width * (planar ? 1 : 2);
    hwaddr chroma_span = (chroma_height - 1) * (hwaddr)chroma_stride +
                         chroma_bytes;
    bool scaled = scaler[0] & BIT(0);
    unsigned draw_w = scaled ? extract32(scaler[1], 0, 13) + 1 : width;
    unsigned draw_h = scaled ? extract32(scaler[1], 16, 13) + 1 : height;
    unsigned prev_y = UINT_MAX, prev_uv = UINT_MAX;
    uint8_t line_y[2 * DE_MAX_DIM], line_uv[2 * DE_MAX_DIM], line_v[DE_MAX_DIM];
    int matrix[3][4];

    if (!(layer[0] & DE_LAYER_CSC_ENABLE) || width > DE_MAX_DIM ||
        height > DE_MAX_DIM || luma_bytes > luma_stride ||
        (packed && (width & 1)) ||
        !artinchip_graphics_ram(luma, (height - 1) * (hwaddr)luma_stride +
                                luma_bytes, false) ||
        (layout->chroma_planes && (chroma_bytes > chroma_stride ||
         !artinchip_graphics_ram(cb, chroma_span, false))) ||
        (planar && !artinchip_graphics_ram(cr, chroma_span, false))) {
        return false;
    }
    for (unsigned channel = 0; channel < 3; channel++) {
        matrix[channel][3] = 0;
        for (unsigned input = 0; input < 3; input++) {
            unsigned index = channel * 3 + input;
            int coeff = sextract32(csc[index / 2], 16 * (index % 2), 14);
            int bias = sextract32(csc[(input + 9) / 2],
                                  16 * ((input + 9) % 2), 9);

            matrix[channel][input] = coeff;
            matrix[channel][3] -= coeff * bias;
        }
    }
    draw_w = MIN(draw_w, surface_width(surface) - x);
    draw_h = MIN(draw_h, surface_height(surface) - y);
    for (unsigned row = 0; row < draw_h; row++) {
        uint32_t *out = (uint32_t *)(surface_data(surface) +
                                    (y + row) * surface_stride(surface)) + x;
        unsigned row_y = scaled ? de_v20_sample(scaler + 4, row, height) : row;
        unsigned row_uv = scaled ? de_v20_sample(scaler + 8, row,
                                                 chroma_height) :
                                   row / layout->vsub;
        hwaddr row_offset = row_uv * (hwaddr)chroma_stride;
        const uint8_t *packed_uv = row_uv == row_y ? line_y : line_uv;

        if ((prev_y != row_y && dma_memory_read(&address_space_memory,
                                               luma + row_y *
                                               (hwaddr)luma_stride,
                                               line_y, luma_bytes,
                                               attrs) != MEMTX_OK) ||
            (packed && row_uv != row_y &&
             dma_memory_read(&address_space_memory,
                             luma + row_uv * (hwaddr)luma_stride,
                             line_uv, luma_bytes, attrs) != MEMTX_OK) ||
            (layout->chroma_planes && prev_uv != row_uv &&
             (dma_memory_read(&address_space_memory, cb + row_offset,
                              line_uv, chroma_bytes, attrs) != MEMTX_OK ||
              (planar && dma_memory_read(&address_space_memory,
                                         cr + row_offset, line_v, chroma_bytes,
                                         attrs) != MEMTX_OK)))) {
            return false;
        }
        prev_y = row_y;
        prev_uv = row_uv;
        for (unsigned col = 0; col < draw_w; col++) {
            unsigned col_y = scaled ? de_v20_sample(scaler + 2, col, width) :
                                      col;
            unsigned uv = scaled ? de_v20_sample(scaler + 6, col,
                                                 chroma_width) :
                                   col / layout->hsub;
            unsigned y_sample = line_y[col_y];
            unsigned u = 128, v = 128;

            if (packed) {
                unsigned offset = artinchip_yuv422_cb_offset(layout);

                y_sample = line_y[2 * col_y + layout->chroma_first];
                u = packed_uv[4 * uv + offset];
                v = packed_uv[4 * uv + (offset ^ 2)];
            } else if (planar) {
                u = line_uv[uv];
                v = line_v[uv];
            } else if (layout->chroma_planes) {
                u = line_uv[2 * uv + layout->swap_uv];
                v = line_uv[2 * uv + !layout->swap_uv];
            }
            out[col] = artinchip_yuv_rgb(matrix, y_sample, u, v);
        }
    }
    return true;
}

static bool de_v20_draw_rect(DisplaySurface *surface, const uint32_t *layer,
                             unsigned rect)
{
    const MemTxAttrs attrs = { .memory = true };
    unsigned format = extract32(layer[0], 8, 7);
    const ArtInChipYUVLayout *layout = artinchip_yuv_layout(format);
    unsigned bpp = artinchip_rgb_bytes(format);
    unsigned config = (0x20 + rect * 0x10) / 4;
    unsigned addr = (0x60 + rect * 0x10) / 4;
    unsigned size = layer[config];
    unsigned offset = layer[config + 1];
    unsigned width = extract32(size, 0, 13) + 1;
    unsigned height = extract32(size, 16, 13) + 1;
    unsigned x = extract32(layer[4], 0, 13) + extract32(offset, 0, 13);
    unsigned y = extract32(layer[4], 16, 13) + extract32(offset, 16, 13);
    unsigned stride = extract32(layer[config + 2], 0, 16);
    hwaddr base = layer[addr] | (uint64_t)(layer[addr + 3] & 0xff) << 32;
    g_autofree uint8_t *line = NULL;

    if (x >= surface_width(surface) || y >= surface_height(surface)) {
        return true;
    }
    if (layer[0] & BIT(1)) {
        return false;
    }
    if (layout) {
        return de_v20_draw_yuv(surface, layer, layer + addr,
                               layer[config + 2], x, y, width, height, layout);
    }
    width = MIN(width, surface_width(surface) - x);
    height = MIN(height, surface_height(surface) - y);
    if (!bpp || width * bpp > stride || (layer[0] & DE_LAYER_CSC_ENABLE) ||
        (layer[DE_LAYER_SCALER / 4] & BIT(0)) ||
        !artinchip_graphics_ram(base, (height - 1) * (hwaddr)stride +
                                width * bpp, false)) {
        return false;
    }
    line = g_malloc(width * bpp);
    for (unsigned row = 0; row < height; row++) {
        uint32_t *out = (uint32_t *)(surface_data(surface) +
                                    (y + row) * surface_stride(surface)) + x;

        if (dma_memory_read(&address_space_memory, base + row * (hwaddr)stride,
                            line, width * bpp, attrs) != MEMTX_OK) {
            return false;
        }
        for (unsigned col = 0; col < width; col++) {
            uint32_t pixel = artinchip_rgb_load(line + col * bpp, format);

            if (layer[0] & BIT(2)) {
                unsigned alpha = artinchip_pixel_alpha(pixel, layer[0]);
                uint32_t blended = 0;

                for (unsigned shift = 0; shift < 24; shift += 8) {
                    unsigned front = extract32(pixel, shift, 8);
                    unsigned back = extract32(out[col], shift, 8);

                    if (layer[0] & BIT(20)) {
                        front = (front * alpha + 127) / 255;
                    }
                    front += (back * (255 - alpha) + 127) / 255;
                    blended |= MIN(front, 255) << shift;
                }
                pixel = blended;
            }
            out[col] = pixel & 0xffffff;
        }
    }
    return true;
}

static uint64_t de_v20_period(ArtInChipDEV20State *s, uint64_t *line_delay)
{
    uint32_t size = s->regs[DE_TIMING_SIZE / 4];
    uint32_t hporch = s->regs[DE_H_PORCH / 4];
    uint32_t vporch = s->regs[DE_V_PORCH / 4];
    uint32_t sync = s->regs[DE_SYNC / 4];
    uint64_t horizontal = extract32(size, 0, 13) + 1 +
        extract32(hporch, 0, 13) + extract32(hporch, 16, 13) +
        extract32(sync, 0, 11);
    uint64_t vertical = extract32(size, 16, 13) + 1 +
        extract32(vporch, 0, 13) + extract32(vporch, 16, 13) +
        extract32(sync, 16, 11);
    unsigned line = extract32(s->regs[DE_TIMING_LINE / 4], 0, 13);
    uint64_t period;

    if (!clock_is_enabled(s->clock) || !clock_is_enabled(s->pixel_clock) ||
        !(s->regs[DE_CTRL / 4] & DE_ENABLE) ||
        (s->regs[DE_CTRL / 4] & DE_DISPLAY_MODE_MASK) ||
        !(s->regs[DE_TIMING_CTRL / 4] & BIT(0))) {
        return 0;
    }
    period = MAX(clock_ticks_to_ns(s->pixel_clock, horizontal * vertical),
                 SCALE_MS);
    if (line_delay) {
        *line_delay = line < vertical ? muldiv64(period, line, vertical) :
                      period;
    }
    return period;
}

static bool de_v20_scanout(ArtInChipDEV20State *s)
{
    uint32_t size = s->regs[DE_TIMING_SIZE / 4];
    unsigned width = extract32(size, 0, 13) + 1;
    unsigned height = extract32(size, 16, 13) + 1;
    uint32_t order = s->regs[DE_COMP_ORDER / 4];
    uint32_t layers = s->regs[DE_LAYER_SELECT / 4];
    uint32_t bg = s->regs[DE_COMP_BG / 4] & 0xffffff;
    DisplaySurface *surface;
    bool success = true;

    if (!de_v20_period(s, NULL) || !s->output_enabled) {
        surface = qemu_console_surface(s->console);
        memset(surface_data(surface), 0,
               surface_stride(surface) * surface_height(surface));
        qemu_console_update(s->console, 0, 0, surface_width(surface),
                            surface_height(surface));
        return true;
    }
    if (width > DE_MAX_DIM || height > DE_MAX_DIM) {
        return false;
    }
    qemu_console_resize(s->console, width, height);
    surface = qemu_console_surface(s->console);
    for (unsigned row = 0; row < height; row++) {
        uint32_t *out = (uint32_t *)(surface_data(surface) +
                                    row * surface_stride(surface));

        for (unsigned col = 0; col < width; col++) {
            out[col] = bg;
        }
    }
    for (unsigned zpos = 0; zpos < DE_LAYER_COUNT; zpos++) {
        unsigned index = extract32(order, zpos * 4, 4);
        const uint32_t *layer;
        uint32_t rects;

        if (index >= DE_LAYER_COUNT || !(layers & BIT(index))) {
            continue;
        }
        layers &= ~BIT(index);
        layer = &s->regs[(DE_LAYER_BASE + index * DE_LAYER_STRIDE) / 4];
        if (!(layer[0] & BIT(0))) {
            continue;
        }
        rects = layer[5];
        for (unsigned slot = 0; slot < 4; slot++) {
            unsigned rect = extract32(rects, 16 + slot * 4, 4);

            if (rect < 4 && (rects & BIT(rect))) {
                rects &= ~BIT(rect);
                success &= de_v20_draw_rect(surface, layer, rect);
            }
        }
    }
    qemu_console_update(s->console, 0, 0, width, height);
    return success;
}

static void de_v20_schedule(ArtInChipDEV20State *s)
{
    uint64_t line_delay;
    uint64_t delay = de_v20_period(s, &line_delay);
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint32_t cmd = s->regs[DE_CMD_CONFIG / 4];

    timer_del(&s->line_timer);
    if (delay && line_delay && line_delay < delay) {
        timer_mod(&s->line_timer, now + line_delay);
    }
    if (!delay && clock_is_enabled(s->clock) &&
        (s->regs[DE_CTRL / 4] & DE_ENABLE) &&
        (cmd & DE_CMD_READY) && (cmd & DE_CMD_LENGTH_MASK)) {
        delay = 1;
    }
    if (delay) {
        timer_mod(&s->frame_timer, now + delay);
    } else {
        timer_del(&s->frame_timer);
        s->redraw = true;
    }
}

static void de_v20_line(void *opaque)
{
    ArtInChipDEV20State *s = opaque;

    s->regs[DE_TIMING_STATUS / 4] |= DE_LINE;
    de_v20_irq(s);
}

static void de_v20_frame(void *opaque)
{
    ArtInChipDEV20State *s = opaque;
    uint64_t line_delay;
    bool vblank = de_v20_period(s, &line_delay);

    if (s->regs[DE_CMD_CONFIG / 4] & DE_CMD_READY) {
        bool direct = !(s->regs[DE_CMD_CONFIG / 4] & DE_CMD_LENGTH_MASK);
        bool success = direct ? vblank && (s->regs[DE_CONFIG_UPDATE / 4] &
                                           DE_UPDATE_ENABLE) : de_v20_cmdq(s);

        if (success && direct) {
            s->regs[DE_CONFIG_UPDATE / 4] &= ~DE_UPDATE_ENABLE;
        }
        s->regs[DE_CMD_CONFIG / 4] &= ~DE_CMD_READY;
        s->regs[DE_TIMING_STATUS / 4] |= success ? DE_CMD_DONE : DE_CMD_ERROR;
    }
    if (vblank) {
        s->regs[DE_TIMING_STATUS / 4] |= DE_VBLANK;
        if (!line_delay) {
            s->regs[DE_TIMING_STATUS / 4] |= DE_LINE;
        }
    }
    if (!de_v20_scanout(s)) {
        s->regs[DE_TIMING_STATUS / 4] |= DE_UNDERFLOW;
    }
    s->redraw = false;
    de_v20_irq(s);
    de_v20_schedule(s);
}

static void de_v20_clock(void *opaque, ClockEvent event)
{
    ArtInChipDEV20State *s = opaque;

    de_v20_schedule(s);
    de_v20_irq(s);
}

static void de_v20_output(void *opaque, int index, int level)
{
    ArtInChipDEV20State *s = opaque;

    s->output_enabled = level;
    s->redraw = true;
}

static bool de_v20_refresh(void *opaque)
{
    ArtInChipDEV20State *s = opaque;

    if (s->redraw) {
        de_v20_scanout(s);
        s->redraw = false;
    }
    return true;
}

static const GraphicHwOps de_v20_graphics = {
    .gfx_update = de_v20_refresh,
};

static uint64_t de_v20_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipDEV20State *s = opaque;

    return clock_is_enabled(s->clock) ? s->regs[offset / 4] : 0;
}

static void de_v20_write(void *opaque, hwaddr offset, uint64_t value,
                          unsigned size)
{
    ArtInChipDEV20State *s = opaque;
    uint32_t old = s->regs[offset / 4];

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    switch (offset) {
    case DE_TOP_STATUS:
    case DE_TIMING_STATUS:
        value = old & ~value;
        break;
    case DE_CTRL:
        if (!(old & DE_ENABLE) && (value & DE_ENABLE)) {
            s->regs[DE_TOP_STATUS / 4] |= DE_INIT_DONE;
        }
        break;
    }
    s->regs[offset / 4] = value;
    if (offset == DE_CTRL || offset == DE_TIMING_CTRL ||
        offset == DE_TIMING_SIZE || offset == DE_H_PORCH ||
        offset == DE_V_PORCH || offset == DE_SYNC ||
        (offset == DE_CMD_CONFIG && !timer_pending(&s->frame_timer))) {
        de_v20_schedule(s);
    } else if (offset == DE_TIMING_LINE && timer_pending(&s->frame_timer)) {
        uint64_t line_delay;
        uint64_t period = de_v20_period(s, &line_delay);

        timer_del(&s->line_timer);
        if (period && line_delay && line_delay < period) {
            int64_t deadline = timer_expire_time_ns(&s->frame_timer) -
                               (period - line_delay);

            if (deadline > qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL)) {
                timer_mod(&s->line_timer, deadline);
            }
        }
    }
    de_v20_irq(s);
}

static const MemoryRegionOps de_v20_ops = {
    .read = de_v20_read,
    .write = de_v20_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static void de_v20_reset(Object *obj, ResetType type)
{
    ArtInChipDEV20State *s = ARTINCHIP_DE_V20(obj);

    memset(s->regs, 0, sizeof(s->regs));
    de_v20_schedule(s);
    de_v20_irq(s);
}

static void de_v20_reset_input(void *opaque, int index, int level)
{
    if (level) {
        de_v20_reset(OBJECT(opaque), RESET_TYPE_COLD);
    }
}

static int de_v20_pre_load(void *opaque)
{
    ArtInChipDEV20State *s = opaque;

    timer_del(&s->line_timer);
    return 0;
}

static int de_v20_post_load(void *opaque, int version)
{
    ArtInChipDEV20State *s = opaque;

    s->redraw = true;
    de_v20_irq(s);
    return 0;
}

static bool de_v20_line_pending(void *opaque)
{
    ArtInChipDEV20State *s = opaque;

    return timer_pending(&s->line_timer);
}

static const VMStateDescription vmstate_de_v20_line = {
    .name = TYPE_ARTINCHIP_DE_V20 "/line-compare",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = de_v20_line_pending,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER(line_timer, ArtInChipDEV20State),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_de_v20 = {
    .name = TYPE_ARTINCHIP_DE_V20,
    .version_id = 1,
    .minimum_version_id = 1,
    .pre_load = de_v20_pre_load,
    .post_load = de_v20_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, ArtInChipDEV20State, DE_SIZE / 4),
        VMSTATE_TIMER(frame_timer, ArtInChipDEV20State),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_de_v20_line,
        NULL,
    },
};

static void de_v20_realize(DeviceState *dev, Error **errp)
{
    ArtInChipDEV20State *s = ARTINCHIP_DE_V20(dev);

    s->console = qemu_graphic_console_create(dev, 0, &de_v20_graphics, s);
}

static void de_v20_init(Object *obj)
{
    ArtInChipDEV20State *s = ARTINCHIP_DE_V20(obj);
    DeviceState *dev = DEVICE(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    s->clock = qdev_init_clock_in(dev, "clock", de_v20_clock, s, ClockUpdate);
    s->pixel_clock = qdev_init_clock_in(dev, "pixel-clock", de_v20_clock, s,
                                       ClockUpdate);
    timer_init_ns(&s->frame_timer, QEMU_CLOCK_VIRTUAL, de_v20_frame, s);
    timer_init_ns(&s->line_timer, QEMU_CLOCK_VIRTUAL, de_v20_line, s);
    qdev_init_gpio_in_named(dev, de_v20_reset_input, "reset", 1);
    qdev_init_gpio_in_named(dev, de_v20_output, "output-enable", 1);
    sysbus_init_irq(sbd, &s->top_irq);
    sysbus_init_irq(sbd, &s->port_irq);
    memory_region_init_io(&s->mmio, obj, &de_v20_ops, s,
                          TYPE_ARTINCHIP_DE_V20, DE_SIZE);
    sysbus_init_mmio(sbd, &s->mmio);
}

static void de_v20_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = de_v20_realize;
    dc->vmsd = &vmstate_de_v20;
    dc->user_creatable = false;
    RESETTABLE_CLASS(klass)->phases.hold = de_v20_reset;
}

static const TypeInfo de_v20_info = {
    .name = TYPE_ARTINCHIP_DE_V20,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ArtInChipDEV20State),
    .instance_init = de_v20_init,
    .class_init = de_v20_class_init,
};

static void de_v20_register_types(void)
{
    type_register_static(&de_v20_info);
}

type_init(de_v20_register_types)
