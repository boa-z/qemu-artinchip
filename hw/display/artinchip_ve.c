/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include <zlib.h>
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/rcu.h"
#include "qemu/timer.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/display/artinchip_ve.h"
#include "migration/vmstate.h"
#include "system/dma.h"
#include "artinchip_pixel.h"
#include "artinchip_ve_avc.h"
#include "artinchip_ve_jpeg.h"
#include "trace.h"

#define VE_CLK              0x000
#define VE_RESET            0x004
#define VE_INIT             0x008
#define VE_IRQ              0x00c
#define VE_AVC_ENABLE       0x010
#define VE_JPEG_ENABLE      0x014
#define VE_PNG_ENABLE       0x018
#define VE_VERSION          0x0fc
#define VE_TOP_WORDS        (VE_PNG_ENABLE / 4 + 1)
#define VE_PNG_BASE         0xc00
#define VE_V30_PNG_BASE     0x100
#define VE_V30_JPEG_BASE    0x200
#define VE_V30_PIC_BASE     0x600
#define VE_V30_PIC_END      0x7fc
#define VE_V30_JPEG_RGB     0x254
#define AVC_V51_CODEC       0x1000
#define AVC_V51_IRQ_ENABLE  0x1004
#define AVC_V51_STATUS      0x1008
#define AVC_V51_START       0x1010
#define AVC_V51_SPS         0x1020
#define AVC_V51_SLICE       0x1028
#define AVC_V51_FIRST_MB    0x102c
#define AVC_V51_REF_COUNT   0x1034
#define AVC_V51_DBLK        0x1038
#define AVC_V51_WEIGHT      0x103c
#define AVC_V51_WEIGHT_PRED 0x1040
#define AVC_V51_REF_LIST    0x1054
#define AVC_V51_CACHE_CTRL  0x10c0
#define AVC_V51_CACHE_SIZE  0x10c4
#define AVC_V51_CACHE_BUF   0x10c8
#define AVC_V51_CACHE_CFG   0x10cc
#define AVC_V51_CACHE_VALID BIT(5)
#define AVC_V51_CACHE_WORDS 4
#define AVC_V51_VLD_CTRL    0x1200
#define AVC_V51_START_EXT   0x1208
#define AVC_V51_END_EXT     0x1210
#define AVC_V51_CABAC       0x1230
#define AVC_V51_MB_COUNT    0x14e0
#define AVC_V51_SLICE_MASK  (0x1f00 | BIT(3) | BIT(4))
#define AVC_V51_FIRST_SLICE BIT(31)
#define AVC_V51_MB_ADDR_MASK 0x00ff00ff
#define AVC_V51_VLD_RAW     BIT(0)
#define VE_JPEG_TABLE_EN    BIT(6)
#define VE_V30_JPEG_TABLE_EN BIT(5)
#define PNG_IRQ_ENABLE      0x00
#define PNG_STATUS          0x04
#define PNG_START           0x08
#define PNG_ERROR_STATE     0x0c
#define PNG_BS_LAST_ERR     BIT(24)
#define PNG_INFLATE_ERR     BIT(25)
#define PNG_DEFILTER_ERR    BIT(26)
#define PNG_CONTROL         0x10
#define PNG_SIZE            0x14
#define PNG_STRIDE          0x18
#define PNG_FORMAT          0x1c
#define PNG_IN_START        0x20
#define PNG_IN_END          0x24
#define PNG_IN_OFFSET       0x28
#define PNG_IN_BITS         0x2c
#define PNG_OUT_ADDR        0x30
#define PNG_OUT_LIMIT       0x34
#define PNG_OUT_COUNT       0x38
#define PNG_CHECKSUM        0x3c
#define PNG_WINDOW_ADDR     0x40
#define PNG_FILTER_ADDR     0x44
#define PNG_IN_VALID        0x48
#define PNG_PALETTE_ADDR    0x4c
#define PNG_RESET           0x50
#define PNG_STATE           0x5c
#define PNG_CLIP_BASE       0x60
#define PNG_CLIP_SIZE       0x64
#define PNG_CONSUMED_BITS   0xbc
#define PNG_COUNTER         0xc0
#define PNG_REG_WORDS       (PNG_COUNTER / 4 + 1)
#define PNG_IRQ_MASK        0xf
#define PNG_DONE            BIT(0)
#define PNG_ERROR           BIT(1)
#define PNG_OVERFLOW        BIT(4)
#define PNG_V51_DECODE_ERROR BIT(4)
#define PNG_STATE_DONE      BIT(11)
#define PNG_VALID           BIT(31)
#define PNG_FIRST_LAST      (BIT(0) | BIT(1))
#define VE_MAX_DIM          2048
#define VE_MAX_INPUT        (16 * 1024 * 1024)
#define VE_MAX_OUTPUT       (32 * 1024 * 1024)
#define VE_JOB_NS           10000

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipVEState, ARTINCHIP_VE)

struct ArtInChipVEState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clock;
    QEMUTimer timer;
    QEMUTimer jpeg_timer;
    qemu_irq irq;
    uint32_t top[VE_TOP_WORDS];
    uint32_t png[PNG_REG_WORDS];
    uint32_t avc_input[AVC_INPUT_WORDS];
    uint32_t avc_control;
    uint32_t avc_status;
    uint32_t avc_mb_count;
    uint8_t avc_v51_unsupported;
    uint32_t avc_v51_cache[AVC_V51_CACHE_WORDS];
    uint32_t avc_v51_first_mb;
    uint32_t avc_pcm_next;
    uint32_t avc_pcm_sps;
    uint32_t avc_pcm_slot;
    uint32_t avc_pcm_pic[5];
    ArtInChipVEAVC avc;
    ArtInChipVEJPEG jpeg;
    uint32_t jpeg_rgb;
    uint32_t version;
    bool pending;
    bool jpeg_pending;
    bool v30;
};

typedef struct VEPNGLayout {
    unsigned width;
    unsigned height;
    unsigned clip_x;
    unsigned clip_y;
    unsigned clip_width;
    unsigned clip_height;
    unsigned depth;
    unsigned type;
    unsigned channels;
    unsigned row_bytes;
    unsigned format;
    unsigned pixel_bytes;
    unsigned stride;
    uint32_t address;
} VEPNGLayout;

bool artinchip_ve_dma_range(hwaddr address, hwaddr size, bool write)
{
    hwaddr offset, length = size;
    MemoryRegion *region;

    if (!size || address + size > UINT64_C(1) << 32) {
        return false;
    }
    RCU_READ_LOCK_GUARD();
    region = address_space_translate(&address_space_memory, address, &offset,
                                     &length, write, MEMTXATTRS_UNSPECIFIED);
    return length >= size && memory_region_is_ram(region) &&
           !memory_region_is_ram_device(region) &&
           !memory_region_is_rom(region);
}

static bool ve_png_layout(const uint32_t *regs, bool v30, VEPNGLayout *layout)
{
    static const unsigned channels[8] = { 1, 0, 3, 1, 2, 0, 4, 0 };
    static const unsigned formats[8] = { 0, 1, 2, 3, 8, 9, 14, 15 };
    uint32_t ctrl = regs[PNG_CONTROL / 4];
    uint32_t size = regs[PNG_SIZE / 4];
    uint32_t format = regs[PNG_FORMAT / 4];
    uint32_t clip = regs[PNG_CLIP_SIZE / 4];
    hwaddr limit = regs[PNG_OUT_LIMIT / 4];
    unsigned extent;

    if (format >= ARRAY_SIZE(formats)) {
        return false;
    }
    layout->width = extract32(size, 0, 13);
    layout->height = extract32(size, 16, 13);
    layout->depth = 8 >> extract32(ctrl, 11, 2);
    layout->type = extract32(ctrl, 8, 3);
    layout->channels = channels[layout->type];
    layout->row_bytes = DIV_ROUND_UP(layout->width * layout->channels *
                                    layout->depth, 8);
    layout->format = formats[format];
    layout->pixel_bytes = artinchip_rgb_bytes(layout->format);
    layout->stride = regs[PNG_STRIDE / 4];
    layout->address = regs[PNG_OUT_ADDR / 4];
    layout->clip_x = 0;
    layout->clip_y = 0;
    layout->clip_width = layout->width;
    layout->clip_height = layout->height;
    if (v30 && (clip & BIT(31))) {
        uint32_t base = regs[PNG_CLIP_BASE / 4];

        layout->clip_x = extract32(base, 16, 13);
        layout->clip_y = extract32(base, 0, 13);
        layout->clip_width = extract32(clip, 16, 13);
        layout->clip_height = extract32(clip, 0, 13);
    }

    if (!layout->width || !layout->height || !layout->channels ||
        layout->width > VE_MAX_DIM || layout->height > VE_MAX_DIM ||
        !layout->clip_width || !layout->clip_height ||
        layout->clip_x + layout->clip_width > layout->width ||
        layout->clip_y + layout->clip_height > layout->height ||
        (layout->depth != 8 && layout->type != 0 && layout->type != 3) ||
        layout->stride < layout->clip_width * layout->pixel_bytes ||
        layout->stride > UINT16_MAX) {
        return false;
    }
    extent = (layout->clip_height - 1) * layout->stride +
             layout->clip_width * layout->pixel_bytes;
    return extent + (v30 ? (hwaddr)layout->address : 0) <= limit &&
           artinchip_ve_dma_range(layout->address, extent, true);
}

static unsigned ve_paeth(int left, int above, int corner)
{
    int prediction = left + above - corner;
    int left_dist = abs(prediction - left);
    int above_dist = abs(prediction - above);
    int corner_dist = abs(prediction - corner);

    if (left_dist <= above_dist && left_dist <= corner_dist) {
        return left;
    }
    return above_dist <= corner_dist ? above : corner;
}

static void ve_defilter(uint8_t *row, const uint8_t *prev, unsigned length,
                         unsigned step, unsigned filter)
{
    for (unsigned index = 0; index < length; index++) {
        unsigned left = index >= step ? row[index - step] : 0;
        unsigned above = prev ? prev[index] : 0;
        unsigned corner = prev && index >= step ? prev[index - step] : 0;

        switch (filter) {
        case 1:
            row[index] += left;
            break;
        case 2:
            row[index] += above;
            break;
        case 3:
            row[index] += (left + above) / 2;
            break;
        case 4:
            row[index] += ve_paeth(left, above, corner);
            break;
        }
    }
}

static uint32_t ve_png_pixel(const VEPNGLayout *layout, const uint8_t *row,
                             const uint32_t *palette, unsigned index)
{
    unsigned red, green, blue, alpha = 255;

    if (layout->type == 0 || layout->type == 3) {
        unsigned bit = index * layout->depth;
        unsigned shift = 8 - layout->depth - (bit & 7);
        unsigned scale = (1 << layout->depth) - 1;
        unsigned sample = (row[bit / 8] >> shift) & scale;

        if (layout->type == 3) {
            return le32_to_cpu(palette[sample]);
        }
        red = green = blue = sample * 255 / scale;
    } else {
        const uint8_t *pixel = row + index * layout->channels;

        red = pixel[0];
        if (layout->type == 4) {
            green = blue = red;
            alpha = pixel[1];
        } else {
            green = pixel[1];
            blue = pixel[2];
            if (layout->type == 6) {
                alpha = pixel[3];
            }
        }
    }
    return (alpha << 24) | (red << 16) | (green << 8) | blue;
}

static bool ve_write_png(const VEPNGLayout *layout, uint32_t palette_address,
                         uint8_t *raw)
{
    uint8_t output[VE_MAX_DIM * 4];
    uint32_t palette[256];
    unsigned scanline = layout->row_bytes + 1;
    unsigned step = DIV_ROUND_UP(layout->channels * layout->depth, 8);
    MemTxAttrs attrs = { .memory = true };

    if (layout->type == 3 &&
        (!artinchip_ve_dma_range(palette_address, sizeof(palette), false) ||
         dma_memory_read(&address_space_memory, palette_address, palette,
                         sizeof(palette), attrs) != MEMTX_OK)) {
        return false;
    }
    for (unsigned row = 0; row < layout->clip_y + layout->clip_height; row++) {
        uint8_t *line = raw + row * scanline + 1;
        hwaddr address;

        ve_defilter(line, row ? line - scanline : NULL, layout->row_bytes,
                    step, line[-1]);
        if (row < layout->clip_y) {
            continue;
        }
        address = layout->address + (hwaddr)(row - layout->clip_y) *
                  layout->stride;
        for (unsigned col = 0; col < layout->clip_width; col++) {
            uint32_t pixel = ve_png_pixel(layout, line, palette,
                                          layout->clip_x + col);

            artinchip_rgb_store(output + col * layout->pixel_bytes,
                                layout->format, pixel);
        }
        if (dma_memory_write(&address_space_memory, address, output,
                             layout->clip_width * layout->pixel_bytes,
                             attrs) != MEMTX_OK) {
            return false;
        }
    }
    return true;
}

static unsigned ve_decode(ArtInChipVEState *s)
{
    uint32_t *regs = s->png;
    uint32_t offset = regs[PNG_IN_OFFSET / 4];
    uint32_t bits = regs[PNG_IN_BITS / 4];
    uint32_t ctrl = regs[PNG_CONTROL / 4];
    bool png = ctrl & BIT(0);
    hwaddr source = regs[PNG_IN_START / 4] + (hwaddr)(offset / 8);
    hwaddr destination = regs[PNG_OUT_ADDR / 4];
    hwaddr out_limit = regs[PNG_OUT_LIMIT / 4];
    unsigned input_bytes = bits / 8;
    unsigned capacity;
    unsigned checksum = extract32(ctrl, 2, 2);
    g_autofree uint8_t *input = NULL;
    g_autofree uint8_t *output = NULL;
    VEPNGLayout layout;
    MemTxAttrs attrs = { .memory = true };
    z_stream stream = { 0 };
    int result;

    if ((regs[PNG_IN_VALID / 4] & PNG_FIRST_LAST) != PNG_FIRST_LAST ||
        ((offset | bits) & 7) || !input_bytes || input_bytes > VE_MAX_INPUT ||
        source + input_bytes - 1 > regs[PNG_IN_END / 4] ||
        !artinchip_ve_dma_range(source, input_bytes, false) || checksum == 3 ||
        (ctrl & BIT(1))) {
        return PNG_ERROR;
    }
    if (png) {
        if (!ve_png_layout(regs, s->v30, &layout)) {
            return PNG_ERROR;
        }
        capacity = (layout.row_bytes + 1) * layout.height;
    } else {
        if (out_limit < destination ||
            out_limit - destination >= VE_MAX_OUTPUT ||
            !artinchip_ve_dma_range(destination, out_limit - destination + 1,
                                    true)) {
            return PNG_ERROR;
        }
        capacity = out_limit - destination + 1;
    }
    input = g_try_malloc(input_bytes);
    output = g_try_malloc(capacity + 1);
    if (!input || !output ||
        dma_memory_read(&address_space_memory, source, input, input_bytes,
                        attrs) != MEMTX_OK) {
        return PNG_ERROR;
    }
    stream.next_in = input;
    stream.avail_in = input_bytes;
    stream.next_out = output;
    stream.avail_out = capacity + 1;
    if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) {
        return PNG_ERROR;
    }
    result = inflate(&stream, Z_FINISH);
    inflateEnd(&stream);
    if (stream.total_out > capacity) {
        return PNG_ERROR | PNG_OVERFLOW;
    }
    if (result != Z_STREAM_END) {
        if (result == Z_DATA_ERROR) {
            regs[PNG_ERROR_STATE / 4] = PNG_INFLATE_ERR;
        } else if (result == Z_BUF_ERROR && !stream.avail_in) {
            regs[PNG_ERROR_STATE / 4] = PNG_BS_LAST_ERR;
        }
        return PNG_ERROR;
    }
    if (checksum == 1) {
        regs[PNG_CHECKSUM / 4] = adler32(1, output, stream.total_out);
    } else if (checksum == 2) {
        regs[PNG_CHECKSUM / 4] = crc32(0, output, stream.total_out);
    }
    if (png) {
        if (stream.total_out != capacity) {
            return PNG_ERROR;
        }
        for (unsigned row = 0; row < layout.height; row++) {
            if (output[row * (layout.row_bytes + 1)] > 4) {
                regs[PNG_ERROR_STATE / 4] = PNG_DEFILTER_ERR;
                return PNG_ERROR;
            }
        }
        if (!ve_write_png(&layout, regs[PNG_PALETTE_ADDR / 4], output)) {
            return PNG_ERROR;
        }
        regs[PNG_OUT_COUNT / 4] = layout.clip_width * layout.clip_height *
                                  layout.pixel_bytes;
    } else {
        if (dma_memory_write(&address_space_memory, destination, output,
                             stream.total_out, attrs) != MEMTX_OK) {
            return PNG_ERROR;
        }
        regs[PNG_OUT_COUNT / 4] = stream.total_out;
    }
    regs[PNG_CONSUMED_BITS / 4] = offset + stream.total_in * 8;
    regs[PNG_STATE / 4] = PNG_STATE_DONE;
    return PNG_DONE;
}

static bool ve_enabled(ArtInChipVEState *s, unsigned int enable)
{
    return clock_is_enabled(s->clock) && s->top[VE_CLK / 4] &&
           s->top[enable / 4];
}

static void ve_update_irq(ArtInChipVEState *s)
{
    uint32_t jpeg_irq = s->jpeg.regs[JPG_IRQ_MASK / 4];
    uint32_t jpeg_status = s->jpeg.regs[JPG_STATUS / 4] &
                           (s->v30 ? jpeg_irq : ~jpeg_irq);
    bool png = ve_enabled(s, VE_PNG_ENABLE) &&
               (s->png[PNG_STATUS / 4] & s->png[PNG_IRQ_ENABLE / 4]);
    bool jpeg = ve_enabled(s, VE_JPEG_ENABLE) && jpeg_status;
    bool avc = ve_enabled(s, VE_AVC_ENABLE) &&
               (((s->avc_control & AVC_ERROR_ENABLE) &&
                 (s->avc_status & AVC_ERROR)) ||
                ((s->avc_control & AVC_DONE_ENABLE) &&
                 (s->avc_status & AVC_DONE)));

    qemu_set_irq(s->irq, s->top[VE_IRQ / 4] && (png || jpeg || avc));
}

#ifdef CONFIG_ARTINCHIP_VE_AVC
static unsigned ve_avc_v51_pcm(ArtInChipVEState *s)
{
    const ArtInChipVEAVC *avc = &s->avc;
    uint32_t sps = avc->params[0] & ~BIT(31);
    uint32_t pps = avc->params[(AVC_PPS - AVC_SPS) / 4];
    uint32_t header = avc->params[(AVC_SLICE - AVC_SPS) / 4];
    uint32_t deblock = avc->params[(AVC_DEBLOCK - AVC_SPS) / 4];
    uint32_t first_mb = s->avc_v51_first_mb;
    unsigned width = extract32(sps, 8, 7) + 1;
    unsigned height = extract32(sps, 0, 7) + 1;
    unsigned x = extract32(first_mb, 16, 8);
    unsigned y = extract32(first_mb, 0, 8);
    unsigned first = y * width + x;
    unsigned offset_reg = (AVC_INPUT_OFFSET - AVC_INPUT_VALID) / 4;
    uint32_t length = s->avc_input[(AVC_INPUT_BITS - AVC_INPUT_VALID) / 4];
    const uint32_t *pic;
    unsigned count;

    if ((s->avc_input[0] & AVC_FIRST_LAST) != AVC_FIRST_LAST ||
        (s->avc_control & AVC_EPTB) || (pps & BIT(5)) ||
        !(sps & BIT(18)) || extract32(sps, 21, 2) != 1 ||
        extract32(header, 8, 4) != 2 || extract32(header, 3, 2) ||
        extract32(deblock, 8, 2) != 1 || x >= width || y >= height ||
        !!(first_mb & AVC_V51_FIRST_SLICE) != !first ||
        avc->output_config != (BIT(8) | (extract32(sps, 19, 2) << 2)) ||
        avc->output_frame >= VE_PIC_WORDS / 5 ||
        length > UINT32_MAX - s->avc_input[offset_reg]) {
        return 0;
    }
    pic = &s->jpeg.pic[avc->output_frame * 5];
    if (first && (first != s->avc_pcm_next || sps != s->avc_pcm_sps ||
                  avc->output_frame != s->avc_pcm_slot ||
                  memcmp(pic, s->avc_pcm_pic, sizeof(s->avc_pcm_pic)))) {
        return 0;
    }
    count = artinchip_ve_decode_pcm_slice(sps, s->avc_input, pic, first);
    if (!count) {
        return 0;
    }
    s->avc_input[offset_reg] += length;
    s->avc_pcm_next = first + count < width * height ? first + count : 0;
    s->avc_pcm_sps = sps;
    s->avc_pcm_slot = avc->output_frame;
    memcpy(s->avc_pcm_pic, pic, sizeof(s->avc_pcm_pic));
    return first + count;
}
#endif

static void ve_avc_try_start(ArtInChipVEState *s)
{
    unsigned count = 0;
    const uint32_t *picture = NULL;

    if (!ve_enabled(s, VE_AVC_ENABLE) || !s->top[VE_INIT / 4] ||
        !(s->avc_control & AVC_START) || !(s->avc_input[0] & AVC_VALID)) {
        return;
    }

    trace_artinchip_ve_avc_start(s->avc.params[0],
                                s->avc.params[(AVC_SLICE - AVC_SPS) / 4],
                                s->avc_input[0],
                                s->avc_input[(AVC_INPUT_OFFSET -
                                              AVC_INPUT_VALID) / 4],
                                s->avc_input[(AVC_INPUT_BITS -
                                              AVC_INPUT_VALID) / 4],
                                s->avc_v51_unsupported);
#ifdef CONFIG_ARTINCHIP_VE_AVC
    if (!s->avc_v51_unsupported) {
        if (s->version == 0x501) {
            if (s->avc_v51_first_mb & AVC_V51_FIRST_SLICE) {
                s->avc_pcm_next = 0;
            }
            count = ve_avc_v51_pcm(s);
        }
        if (!count) {
            count = artinchip_ve_decode_avc(&s->avc, s->avc_input,
                                           s->avc_control, s->jpeg.pic);
        }
    }
#else
    qemu_log_mask(LOG_UNIMP, "artinchip-ve: AVC requires libavcodec\n");
#endif
    s->avc_control &= ~AVC_START;
    s->avc_input[0] &= ~AVC_VALID;
    if (count) {
        s->avc_mb_count = count;
        picture = &s->jpeg.pic[s->avc.output_frame * 5];
    } else {
        s->avc_pcm_next = 0;
    }
    s->avc_status |= count ? AVC_DONE : AVC_ERROR;
    trace_artinchip_ve_avc_finish(count, s->avc.output_frame,
                                 picture ? picture[0] : 0,
                                 picture ? picture[1] : 0,
                                 picture ? picture[2] : 0,
                                 picture ? picture[3] : 0);
}

static void ve_avc_reset(ArtInChipVEState *s)
{
    s->avc_control = 0;
    s->avc_status = 0;
    s->avc_mb_count = 0;
    s->avc_v51_unsupported = 0;
    s->avc_v51_first_mb = 0;
    s->avc_pcm_next = 0;
    s->avc_pcm_sps = 0;
    s->avc_pcm_slot = 0;
    memset(s->avc_pcm_pic, 0, sizeof(s->avc_pcm_pic));
    memset(s->avc_v51_cache, 0, sizeof(s->avc_v51_cache));
    memset(&s->avc, 0, sizeof(s->avc));
    memset(s->avc_input, 0, sizeof(s->avc_input));
    ve_update_irq(s);
}

static void ve_finish(void *opaque)
{
    ArtInChipVEState *s = opaque;
    unsigned status = ve_decode(s);

    if (s->version == 0x501 && (status & PNG_ERROR)) {
        status |= PNG_V51_DECODE_ERROR;
    }
    s->png[PNG_STATUS / 4] |= status;
    s->png[PNG_IN_VALID / 4] &= ~PNG_VALID;
    s->pending = false;
    trace_artinchip_ve_png_finish(status, s->png[PNG_OUT_ADDR / 4],
                                 s->png[PNG_OUT_COUNT / 4]);
    ve_update_irq(s);
}

static void ve_jpeg_finish(void *opaque)
{
    ArtInChipVEState *s = opaque;
    unsigned control = s->jpeg.regs[JPG_CONTROL / 4];
    bool encode = (control & JPG_ENC_MODE) == JPG_ENC_MODE;
    unsigned status = JPG_ERROR;

#ifdef CONFIG_ARTINCHIP_VE_JPEG
    if (encode ? artinchip_ve_encode_jpeg(&s->jpeg) :
                 artinchip_ve_decode_jpeg(&s->jpeg, s->jpeg_rgb)) {
        status = JPG_DONE;
    }
#else
    qemu_log_mask(LOG_UNIMP, "artinchip-ve: JPEG requires libjpeg\n");
#endif
    s->jpeg.regs[JPG_STATUS / 4] |= status;
    s->jpeg_pending = false;
    trace_artinchip_ve_jpeg_finish(encode, status, s->jpeg.regs[JPG_SIZE / 4]);
    ve_update_irq(s);
}

static void ve_clock_update(void *opaque, ClockEvent event)
{
    ArtInChipVEState *s = opaque;

    if (s->pending && ve_enabled(s, VE_PNG_ENABLE)) {
        timer_mod(&s->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + VE_JOB_NS);
    } else {
        timer_del(&s->timer);
    }
    if (s->jpeg_pending && ve_enabled(s, VE_JPEG_ENABLE)) {
        timer_mod(&s->jpeg_timer,
                   qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + VE_JOB_NS);
    } else {
        timer_del(&s->jpeg_timer);
    }
    ve_avc_try_start(s);
    ve_update_irq(s);
}

static void ve_png_reset(ArtInChipVEState *s)
{
    memset(s->png, 0, sizeof(s->png));
    s->pending = false;
    timer_del(&s->timer);
    ve_update_irq(s);
}

static void ve_jpeg_reset(ArtInChipVEState *s)
{
    memset(s->jpeg.regs, 0, sizeof(s->jpeg.regs));
    memset(s->jpeg.huff, 0, sizeof(s->jpeg.huff));
    memset(s->jpeg.quant, 0, sizeof(s->jpeg.quant));
    memset(s->jpeg.enc_huff, 0, sizeof(s->jpeg.enc_huff));
    memset(s->jpeg.enc_quant, 0, sizeof(s->jpeg.enc_quant));
    s->jpeg_rgb = 0;
    s->jpeg_pending = false;
    timer_del(&s->jpeg_timer);
    ve_update_irq(s);
}

static void ve_jpeg_write(ArtInChipVEState *s, hwaddr reg, uint32_t value)
{
    uint32_t *regs = s->jpeg.regs;
    unsigned addr, bank;
    bool encode = (regs[JPG_CONTROL / 4] & JPG_ENC_MODE) == JPG_ENC_MODE;

    if (reg == JPG_STATUS) {
        regs[JPG_STATUS / 4] &= ~(value & JPG_STATUS_MASK);
        ve_update_irq(s);
        return;
    }
    if (s->jpeg_pending) {
        return;
    }
    switch (reg) {
    case JPG_START:
        if ((value & 1) && s->top[VE_INIT / 4] && !s->pending) {
            s->jpeg_pending = true;
            ve_clock_update(s, ClockUpdate);
        }
        break;
    case JPG_HUFF_VALUE:
        addr = extract32(regs[JPG_HUFF_ADDR / 4], 0, 10);
        bank = extract32(regs[JPG_HUFF_ADDR / 4], 10, 2);
        if ((regs[JPG_HUFF_INFO / 4] & 1) &&
            (encode ? !bank && addr < JPG_ENC_HUFF_WORDS :
                      addr < JPG_HUFF_WORDS)) {
            if (encode) {
                s->jpeg.enc_huff[addr] = value & 0xfffff;
            } else {
                s->jpeg.huff[bank * JPG_HUFF_WORDS + addr] = value;
            }
            if (regs[JPG_HUFF_INFO / 4] & BIT(1)) {
                regs[JPG_HUFF_ADDR / 4] = (bank << 10) | ((addr + 1) & 0x3ff);
            }
        }
        break;
    case JPG_QUANT_VALUE:
        addr = regs[JPG_QUANT_ADDR / 4] & 0xff;
        if ((regs[JPG_QUANT_INFO / 4] & 1) && addr < JPG_QUANT_BYTES) {
            if (encode) {
                s->jpeg.enc_quant[addr] = value & 0xfffff;
            } else {
                s->jpeg.quant[addr] = value;
            }
            if (regs[JPG_QUANT_INFO / 4] & BIT(1)) {
                regs[JPG_QUANT_ADDR / 4] = (addr & 0xc0) | ((addr + 1) & 0x3f);
            }
        }
        break;
    case JPG_IRQ_MASK:
        regs[reg / 4] = value & JPG_STATUS_MASK;
        ve_update_irq(s);
        break;
    case JPG_START_POS ... JPG_SCALE:
    case JPG_CLIP ... JPG_CLIP_DEST:
    case JPG_FRAME:
    case JPG_HUFF_INFO:
    case JPG_HUFF_ADDR:
    case JPG_QUANT_INFO:
    case JPG_QUANT_ADDR:
    case JPG_RESTART:
    case JPG_SUB_CONTROL:
    case JPG_MEM_FIRST ... JPG_MEM_LAST:
    case JPG_BIT_OFFSET:
    case JPG_REQUEST:
    case JPG_STREAM_END ... JPG_STREAM_COUNT:
    case JPG_BITREQ_ENABLE ... JPG_STREAM_BLOCKS:
        regs[reg / 4] = value;
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "artinchip-ve: JPEG write 0x%" HWADDR_PRIx
                      "\n", reg);
    }
}

static bool ve_png_rw(hwaddr offset, bool v30)
{
    switch (offset) {
    case PNG_CONTROL ... PNG_OUT_LIMIT:
    case PNG_WINDOW_ADDR:
    case PNG_FILTER_ADDR:
    case PNG_PALETTE_ADDR:
        return true;
    case PNG_CLIP_BASE:
    case PNG_CLIP_SIZE:
        return v30;
    default:
        return false;
    }
}

static hwaddr ve_v30_offset(hwaddr offset)
{
    static const uint16_t jpeg_registers[] = {
        [0x000 / 4] = VE_JPEG_BASE + JPG_START,
        [0x004 / 4] = VE_JPEG_BASE + JPG_STATUS,
        [0x008 / 4] = VE_JPEG_BASE + JPG_IRQ_MASK,
        [0x010 / 4] = VE_JPEG_BASE + JPG_START_POS,
        [0x014 / 4] = VE_JPEG_BASE + JPG_SIZE,
        [0x018 / 4] = VE_JPEG_BASE + JPG_CONTROL,
        [0x01c / 4] = VE_JPEG_BASE + JPG_MCU,
        [0x020 / 4] = VE_JPEG_BASE + JPG_HANDLE,
        [0x024 / 4] = VE_JPEG_BASE + JPG_QUANT_INFO,
        [0x028 / 4] = VE_JPEG_BASE + JPG_QUANT_ADDR,
        [0x02c / 4] = VE_JPEG_BASE + JPG_QUANT_VALUE,
        [0x030 / 4] = VE_JPEG_BASE + JPG_HUFF_INFO,
        [0x034 / 4] = VE_JPEG_BASE + JPG_HUFF_ADDR,
        [0x038 / 4] = VE_JPEG_BASE + JPG_HUFF_VALUE,
        [0x03c / 4] = VE_JPEG_BASE + JPG_CLIP,
        [0x040 / 4] = VE_JPEG_BASE + JPG_CLIP_SOURCE,
        [0x044 / 4] = VE_JPEG_BASE + JPG_CLIP_SIZE,
        [0x048 / 4] = VE_JPEG_BASE + JPG_CLIP_DEST,
        [0x04c / 4] = VE_JPEG_BASE + JPG_ROTATE,
        [0x050 / 4] = VE_JPEG_BASE + JPG_SCALE,
        [0x05c / 4] = VE_JPEG_BASE + JPG_RESTART,
        [0x064 / 4] = VE_JPEG_BASE + JPG_FRAME,
        [0x068 / 4] = VE_JPEG_BASE + JPG_UV,
        [0x100 / 4] = VE_JPEG_BASE + JPG_SUB_CONTROL,
        [0x104 / 4] = VE_JPEG_BASE + JPG_MEM_FIRST + 8,
        [0x108 / 4] = VE_JPEG_BASE + JPG_MEM_LAST,
        [0x11c / 4] = VE_JPEG_BASE + JPG_BIT_OFFSET,
        [0x124 / 4] = VE_JPEG_BASE + JPG_MEM_FIRST,
        [0x128 / 4] = VE_JPEG_BASE + JPG_MEM_FIRST + 4,
        [0x180 / 4] = VE_JPEG_BASE + JPG_BITREQ_ENABLE,
        [0x184 / 4] = VE_JPEG_BASE + JPG_STREAM_BLOCKS,
        [0x18c / 4] = VE_JPEG_BASE + JPG_STREAM_COUNT,
        [0x190 / 4] = VE_JPEG_BASE + JPG_BUSY,
        [0x194 / 4] = VE_JPEG_BASE + JPG_REQUEST,
        [0x198 / 4] = VE_JPEG_BASE + JPG_STREAM_END,
        [0x19c / 4] = VE_JPEG_BASE + JPG_STREAM_START,
        [0x1a0 / 4] = VE_JPEG_BASE + JPG_STREAM_BASE,
        [0x1a4 / 4] = VE_JPEG_BASE + JPG_STREAM_WRITE_PTR,
        [0x1a8 / 4] = VE_JPEG_BASE + JPG_STREAM_PTR,
        [0x1b0 / 4] = VE_JPEG_BASE + JPG_STREAM_POSITION,
        [0x1b4 / 4] = VE_JPEG_BASE + JPG_STREAM_IRQ_ADDR,
    };

    if (offset <= VE_PNG_ENABLE && offset != VE_AVC_ENABLE) {
        return offset;
    }
    if (offset >= VE_V30_PNG_BASE &&
        offset <= VE_V30_PNG_BASE + PNG_COUNTER) {
        return offset - VE_V30_PNG_BASE + VE_PNG_BASE;
    }
    if (offset >= VE_V30_PIC_BASE && offset < VE_V30_PIC_END) {
        return offset - VE_V30_PIC_BASE + VE_PIC_BASE;
    }
    if (offset >= VE_V30_JPEG_BASE &&
        offset < VE_V30_JPEG_BASE + ARRAY_SIZE(jpeg_registers) * 4) {
        uint16_t reg = jpeg_registers[(offset - VE_V30_JPEG_BASE) / 4];

        if (reg) {
            return reg;
        }
    }
    return HWADDR_MAX;
}

static hwaddr ve_v51_avc_offset(hwaddr offset)
{
    switch (offset) {
    case VE_AVC_ENABLE:
        return offset;
    case 0x1024:
        return AVC_PPS;
    case 0x1044:
        return AVC_QP;
    case AVC_V51_REF_LIST:
        return AVC_REF_LIST;
    case 0x1204:
        return AVC_INPUT_START;
    case 0x120c:
        return AVC_INPUT_END;
    case 0x1214:
        return AVC_INPUT_OFFSET;
    case 0x1218:
        return AVC_INPUT_BITS;
    case 0x121c:
        return AVC_INPUT_VALID;
    case AVC_V51_MB_COUNT:
        return AVC_MB_COUNT;
    case 0x1610:
        return AVC_SCALING;
    case 0x1c4c:
        return AVC_OUTPUT_CONFIG;
    case 0x1c50:
        return AVC_OUTPUT_FRAME;
    default:
        return HWADDR_MAX;
    }
}

static bool ve_v51_cache_load(ArtInChipVEState *s)
{
    uint32_t size = s->avc_v51_cache[1];
    uint32_t buffer = s->avc_v51_cache[2];
    uint32_t config = s->avc_v51_cache[3];
    unsigned slot = extract32(config, 16, 5);
    const uint32_t *pic = &s->jpeg.pic[slot * 5];

    return !(config & (BIT(0) | BIT(1))) && pic[1] &&
           !!(pic[0] & BIT(16)) == !!(config & BIT(2)) &&
           extract32(size, 16, 3) && extract32(size, 20, 3) &&
           extract32(buffer, 16, 8) && extract32(buffer, 8, 8) &&
           (extract32(buffer, 0, 8) || (config & BIT(2))) &&
           artinchip_ve_dma_range(pic[2], 1, false) &&
           artinchip_ve_dma_range(pic[3], 1, false) &&
           ((config & BIT(2)) || artinchip_ve_dma_range(pic[4], 1, false));
}

static bool ve_v51_avc_write(ArtInChipVEState *s, hwaddr offset, uint32_t value)
{
    uint32_t *slice = &s->avc.params[(AVC_SLICE - AVC_SPS) / 4];
    uint32_t *sps = &s->avc.params[0];
    uint32_t *deblock = &s->avc.params[(AVC_DEBLOCK - AVC_SPS) / 4];
    unsigned unsupported_bit;
    unsigned slice_type;

    switch (offset) {
    case AVC_V51_CODEC:
    case AVC_V51_START_EXT:
    case AVC_V51_END_EXT:
        unsupported_bit = offset == AVC_V51_CODEC ? 0 :
                          offset == AVC_V51_START_EXT ? 1 : 2;
        s->avc_v51_unsupported = deposit32(s->avc_v51_unsupported,
                                           unsupported_bit, 1, value != 0);
        return true;
    case AVC_V51_IRQ_ENABLE:
        s->avc_control = deposit32(s->avc_control, 3, 3, value);
        ve_update_irq(s);
        return true;
    case AVC_V51_STATUS:
        s->avc_status &= ~((value & BIT(0) ? AVC_DONE : 0) |
                           (value & BIT(1) ? AVC_ERROR : 0));
        ve_update_irq(s);
        return true;
    case AVC_V51_START:
        if (value & BIT(1)) {
            s->avc_control |= AVC_START;
            ve_avc_try_start(s);
            ve_update_irq(s);
        }
        return true;
    case AVC_V51_SPS:
        *sps = (*sps & BIT(31)) | (value & MAKE_64BIT_MASK(0, 23));
        s->avc_v51_unsupported = deposit32(s->avc_v51_unsupported, 3, 1,
                                           (value & (BIT(7) | BIT(15))) != 0);
        return true;
    case AVC_V51_SLICE:
        slice_type = extract32(value, 8, 4);
        *slice = (*slice & ~AVC_V51_SLICE_MASK) |
                 (value & 0x1f00) | ((value & 3) << 3);
        s->avc_v51_unsupported = deposit32(s->avc_v51_unsupported, 4, 1,
                                           slice_type != 2 && slice_type != 0);
        return true;
    case AVC_V51_FIRST_MB:
        trace_artinchip_ve_avc_v51_first_mb(value);
        s->avc_v51_first_mb = value & (AVC_V51_FIRST_SLICE |
                                      AVC_V51_MB_ADDR_MASK);
        *sps = (*sps & ~BIT(31)) | (value & AVC_V51_FIRST_SLICE);
        *slice = deposit32(*slice, 5, 1, value >> 31);
        *slice = deposit32(*slice, 16, 1, (value & AVC_V51_MB_ADDR_MASK) != 0);
        return true;
    case AVC_V51_REF_COUNT:
        *deblock = deposit32(*deblock, 12, 1, value & BIT(0));
        *deblock = deposit32(*deblock, 24, 5, extract32(value, 16, 5));
        return true;
    case AVC_V51_DBLK:
        *deblock = deposit32(*deblock, 0, 10, value);
        return true;
    case AVC_V51_WEIGHT:
        s->avc.params[(AVC_WEIGHT - AVC_SPS) / 4] = (value & 0x77) << 24;
        return true;
    case AVC_V51_WEIGHT_PRED: {
        unsigned index = extract32(value, 20, 8);

        if ((value & (BIT(31) | BIT(30))) == (BIT(31) | BIT(30)) &&
            index < AVC_WEIGHT_WORDS) {
            s->avc.weights[index] = value & MAKE_64BIT_MASK(0, 17);
        }
        return true;
    }
    case AVC_V51_CABAC:
        *slice = deposit32(*slice, 0, 2, value);
        return true;
    case AVC_V51_CACHE_CTRL:
        s->avc_v51_cache[0] = value & 3;
        if (s->avc_v51_cache[0] == 1 && ve_v51_cache_load(s)) {
            s->avc_v51_cache[0] |= AVC_V51_CACHE_VALID;
        }
        return true;
    case AVC_V51_CACHE_SIZE ... AVC_V51_CACHE_CFG:
        s->avc_v51_cache[(offset - AVC_V51_CACHE_CTRL) / 4] = value;
        return true;
    case AVC_V51_VLD_CTRL:
        s->avc_control = deposit32(s->avc_control, 13, 1,
                                   !(value & AVC_V51_VLD_RAW));
        return true;
    default:
        return false;
    }
}

static uint64_t ve_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipVEState *s = opaque;
    hwaddr reg;

    if (!clock_is_enabled(s->clock)) {
        return 0;
    }
    if (offset == VE_VERSION) {
        return s->version;
    }
    if (s->v30) {
        hwaddr canonical = HWADDR_MAX;

        if (s->version == 0x501) {
            if (offset >= AVC_V51_CACHE_CTRL && offset <= AVC_V51_CACHE_CFG) {
                return s->avc_v51_cache[(offset - AVC_V51_CACHE_CTRL) / 4];
            }
            if (offset == AVC_V51_IRQ_ENABLE) {
                return extract32(s->avc_control, 3, 3);
            }
            if (offset == AVC_V51_STATUS) {
                return ((s->avc_status & AVC_DONE) ? BIT(0) : 0) |
                       ((s->avc_status & AVC_ERROR) ? BIT(1) : 0);
            }
            canonical = ve_v51_avc_offset(offset);
        }

        if (offset == VE_V30_JPEG_RGB) {
            return s->jpeg_rgb;
        }
        if (offset == VE_V30_PIC_END) {
            return 0;
        }
        if (canonical == HWADDR_MAX) {
            canonical = ve_v30_offset(offset);
        }
        if (canonical == HWADDR_MAX) {
            goto unimplemented;
        }
        offset = canonical;
        if (offset == VE_JPEG_BASE + JPG_CONTROL) {
            uint32_t ctrl = s->jpeg.regs[JPG_CONTROL / 4];

            return (ctrl & ~VE_JPEG_TABLE_EN) |
                   ((ctrl & VE_JPEG_TABLE_EN) >> 1);
        }
    }
    reg = offset - VE_PNG_BASE;
    if (offset <= VE_PNG_ENABLE) {
        return s->top[offset / 4];
    }
    switch (offset) {
    case AVC_RESET:
        return 0;
    case AVC_SPS ... AVC_QP:
        return s->avc.params[(offset - AVC_SPS) / 4];
    case AVC_CONTROL:
        return s->avc_control;
    case AVC_STATUS:
        return s->avc_status;
    case AVC_MB_COUNT:
        return s->avc_mb_count;
    case AVC_INPUT_VALID ... AVC_INPUT_BITS:
        return s->avc_input[(offset - AVC_INPUT_VALID) / 4];
    case AVC_OUTPUT_CONFIG:
        return s->avc.output_config;
    case AVC_OUTPUT_FRAME:
        return s->avc.output_frame;
    }
    if (offset >= VE_PIC_BASE && offset < VE_PIC_BASE + VE_PIC_WORDS * 4) {
        return s->jpeg.pic[(offset - VE_PIC_BASE) / 4];
    }
    if (offset >= VE_JPEG_BASE && offset <= VE_JPEG_BASE + JPG_STREAM_BLOCKS) {
        return s->jpeg.regs[(offset - VE_JPEG_BASE) / 4];
    }
    if ((s->version == 0x501 && reg == PNG_ERROR_STATE) ||
        ve_png_rw(reg, s->v30) || reg <= PNG_START || reg == PNG_OUT_COUNT ||
        reg == PNG_CHECKSUM || reg == PNG_IN_VALID || reg == PNG_STATE ||
        reg == PNG_CONSUMED_BITS || reg == PNG_RESET) {
        return s->png[reg / 4];
    }
unimplemented:
    qemu_log_mask(LOG_UNIMP, "artinchip-ve: read 0x%" HWADDR_PRIx "\n", offset);
    return 0;
}

static void ve_write(void *opaque, hwaddr offset, uint64_t value, unsigned size)
{
    ArtInChipVEState *s = opaque;
    hwaddr reg;

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    if (s->v30) {
        hwaddr canonical = HWADDR_MAX;

        if (s->version == 0x501) {
            if (ve_v51_avc_write(s, offset, value)) {
                return;
            }
            canonical = ve_v51_avc_offset(offset);
        }

        if (offset == VE_V30_JPEG_RGB) {
            if (!s->jpeg_pending) {
                s->jpeg_rgb = value & 0xff0f;
            }
            return;
        }
        if (offset == VE_V30_PIC_END) {
            return;
        }
        if (canonical == HWADDR_MAX) {
            canonical = ve_v30_offset(offset);
        }
        if (canonical == HWADDR_MAX) {
            goto unimplemented;
        }
        offset = canonical;
        if (offset == VE_JPEG_BASE + JPG_CONTROL) {
            value = (value & ~(VE_V30_JPEG_TABLE_EN | VE_JPEG_TABLE_EN)) |
                    ((value & VE_V30_JPEG_TABLE_EN) << 1);
        }
    }
    reg = offset - VE_PNG_BASE;
    switch (offset) {
    case VE_RESET:
        s->top[offset / 4] = value & 0x33f;
        if (!(value & 3)) {
            ve_avc_reset(s);
        }
        if (!(value & (3 << 4))) {
            ve_png_reset(s);
        }
        if (!(value & (3 << 2))) {
            ve_jpeg_reset(s);
        }
        if (!(value & (3 << 8))) {
            memset(s->jpeg.pic, 0, sizeof(s->jpeg.pic));
        }
        return;
    case VE_CLK:
    case VE_AVC_ENABLE:
    case VE_PNG_ENABLE:
    case VE_JPEG_ENABLE:
        s->top[offset / 4] = value & 1;
        ve_clock_update(s, ClockUpdate);
        return;
    case VE_INIT:
        s->top[offset / 4] = value & 1;
        ve_avc_try_start(s);
        ve_update_irq(s);
        return;
    case VE_IRQ:
        s->top[offset / 4] = value & 1;
        ve_update_irq(s);
        return;
    case AVC_RESET:
        if (value & 1) {
            ve_avc_reset(s);
        }
        return;
    case AVC_SCALING:
        if ((value & MAKE_64BIT_MASK(30, 2)) == MAKE_64BIT_MASK(30, 2)) {
            unsigned index = extract32(value, 16, 8);

            if (index < sizeof(s->avc.scaling)) {
                s->avc.scaling[index] = value;
            }
        }
        s->avc.params[(offset - AVC_SPS) / 4] = value;
        return;
    case AVC_SPS ... AVC_WEIGHT:
    case AVC_QP:
        s->avc.params[(offset - AVC_SPS) / 4] = value;
        return;
    case AVC_WEIGHT_PRED: {
        unsigned index = extract32(value, 24, 8);

        if (index < AVC_WEIGHT_WORDS) {
            s->avc.weights[index] = value & MAKE_64BIT_MASK(0, 17);
        }
        s->avc.params[(offset - AVC_SPS) / 4] = value;
        return;
    }
    case AVC_CONTROL:
        s->avc_control = value & (AVC_START | BIT(14) | BIT(13) |
                                  BIT(5) | AVC_ERROR_ENABLE | AVC_DONE_ENABLE);
        ve_avc_try_start(s);
        ve_update_irq(s);
        return;
    case AVC_STATUS:
        s->avc_status &= ~(value & AVC_IRQ_FLAGS);
        ve_update_irq(s);
        return;
    case AVC_MB_COUNT:
        s->avc_mb_count = value;
        return;
    case AVC_INPUT_VALID:
        s->avc_input[0] = value & (AVC_VALID | AVC_FIRST_LAST);
        ve_avc_try_start(s);
        ve_update_irq(s);
        return;
    case AVC_INPUT_START ... AVC_INPUT_BITS:
        s->avc_input[(offset - AVC_INPUT_VALID) / 4] = value;
        return;
    case AVC_REF_LIST:
        if ((value & BIT(31)) && (s->version != 0x501 || (value & BIT(30)))) {
            unsigned index = extract32(value, 16, 5);

            if (index) {
                s->avc.ref_entries[index - 1] = value;
            } else {
                s->avc.list0_head = value;
            }
        }
        return;
    case AVC_OUTPUT_CONFIG:
        s->avc.output_config = value;
        return;
    case AVC_OUTPUT_FRAME:
        s->avc.output_frame = value;
        return;
    default:
        break;
    }
    if (offset >= VE_PIC_BASE && offset < VE_PIC_BASE + VE_PIC_WORDS * 4) {
        if (!s->jpeg_pending) {
            s->jpeg.pic[(offset - VE_PIC_BASE) / 4] = value;
        }
        return;
    }
    if (offset >= VE_JPEG_BASE && offset <= VE_JPEG_BASE + JPG_STREAM_BLOCKS) {
        ve_jpeg_write(s, offset - VE_JPEG_BASE, value);
        return;
    }
    switch (reg) {
    case PNG_IRQ_ENABLE:
        s->png[reg / 4] = value & PNG_IRQ_MASK;
        ve_update_irq(s);
        return;
    case PNG_STATUS:
        s->png[reg / 4] &= ~(value & (s->version == 0x501 ? PNG_IRQ_MASK :
                                      PNG_IRQ_MASK | PNG_OVERFLOW));
        ve_update_irq(s);
        return;
    case PNG_RESET:
        if (value & 1) {
            ve_png_reset(s);
        }
        return;
    case PNG_START:
        if (!s->pending) {
            s->png[reg / 4] = value & 7;
            s->png[PNG_STATE / 4] = 0;
            s->png[PNG_ERROR_STATE / 4] = 0;
            if (s->version == 0x501) {
                s->png[PNG_STATUS / 4] &= ~PNG_V51_DECODE_ERROR;
            }
            s->png[PNG_OUT_COUNT / 4] = 0;
            s->png[PNG_CHECKSUM / 4] = 0;
        }
        return;
    case PNG_IN_VALID:
        if (!s->pending && !s->jpeg_pending) {
            s->png[reg / 4] = value & (PNG_VALID | PNG_FIRST_LAST);
            s->pending = (s->png[reg / 4] & PNG_VALID) &&
                         (s->png[PNG_START / 4] & 1) && s->top[VE_INIT / 4];
            ve_clock_update(s, ClockUpdate);
        }
        return;
    default:
        if (ve_png_rw(reg, s->v30)) {
            if (!s->pending) {
                s->png[reg / 4] = value;
            }
            return;
        }
        break;
    }
unimplemented:
    qemu_log_mask(LOG_UNIMP, "artinchip-ve: write 0x%" HWADDR_PRIx "\n",
                  offset);
}

static const MemoryRegionOps ve_ops = {
    .read = ve_read,
    .write = ve_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void ve_reset_in(void *opaque, int index, int level)
{
    if (level) {
        device_cold_reset(opaque);
    }
}

static void ve_init(Object *obj)
{
    ArtInChipVEState *s = ARTINCHIP_VE(obj);

    timer_init_ns(&s->timer, QEMU_CLOCK_VIRTUAL, ve_finish, s);
    timer_init_ns(&s->jpeg_timer, QEMU_CLOCK_VIRTUAL, ve_jpeg_finish, s);
    s->clock = qdev_init_clock_in(DEVICE(s), "clock", ve_clock_update,
                                  s, ClockUpdate);
    qdev_init_gpio_in_named(DEVICE(s), ve_reset_in, "reset", 1);
    memory_region_init_io(&s->mmio, obj, &ve_ops, s, TYPE_ARTINCHIP_VE, 0x4000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
}

static void ve_reset(Object *obj, ResetType type)
{
    ArtInChipVEState *s = ARTINCHIP_VE(obj);

    memset(s->top, 0, sizeof(s->top));
    ve_avc_reset(s);
    ve_png_reset(s);
    ve_jpeg_reset(s);
    memset(s->jpeg.pic, 0, sizeof(s->jpeg.pic));
}

static int ve_post_load(void *opaque, int version_id)
{
    ve_update_irq(opaque);
    return 0;
}

static bool ve_v51_needed(void *opaque)
{
    ArtInChipVEState *s = opaque;

    return s->version == 0x501;
}

static const VMStateDescription ve_v51_cache_vmstate = {
    .name = TYPE_ARTINCHIP_VE "/v51-cache",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ve_v51_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(avc_v51_cache, ArtInChipVEState,
                             AVC_V51_CACHE_WORDS),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription ve_v51_pcm_vmstate = {
    .name = TYPE_ARTINCHIP_VE "/v51-pcm",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ve_v51_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(avc_v51_first_mb, ArtInChipVEState),
        VMSTATE_UINT32(avc_pcm_next, ArtInChipVEState),
        VMSTATE_UINT32(avc_pcm_sps, ArtInChipVEState),
        VMSTATE_UINT32(avc_pcm_slot, ArtInChipVEState),
        VMSTATE_UINT32_ARRAY(avc_pcm_pic, ArtInChipVEState, 5),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription ve_vmstate = {
    .name = TYPE_ARTINCHIP_VE,
    .version_id = 10,
    .minimum_version_id = 1,
    .post_load = ve_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(top, ArtInChipVEState, VE_TOP_WORDS),
        VMSTATE_UINT32_ARRAY(png, ArtInChipVEState, PNG_REG_WORDS),
        VMSTATE_BOOL(pending, ArtInChipVEState),
        VMSTATE_CLOCK(clock, ArtInChipVEState),
        VMSTATE_TIMER(timer, ArtInChipVEState),
        VMSTATE_UINT32_ARRAY_V(jpeg.regs, ArtInChipVEState, JPG_REG_WORDS, 2),
        VMSTATE_UINT32_ARRAY_V(jpeg.pic, ArtInChipVEState, VE_PIC_WORDS, 2),
        VMSTATE_UINT16_ARRAY_V(jpeg.huff, ArtInChipVEState,
                               4 * JPG_HUFF_WORDS, 2),
        VMSTATE_UINT8_ARRAY_V(jpeg.quant, ArtInChipVEState, JPG_QUANT_BYTES, 2),
        VMSTATE_BOOL_V(jpeg_pending, ArtInChipVEState, 2),
        VMSTATE_TIMER_V(jpeg_timer, ArtInChipVEState, 2),
        VMSTATE_UINT32_ARRAY_V(avc_input, ArtInChipVEState, AVC_INPUT_WORDS, 3),
        VMSTATE_UINT32_V(avc_control, ArtInChipVEState, 3),
        VMSTATE_UINT32_V(avc_status, ArtInChipVEState, 3),
        VMSTATE_UINT32_V(avc_mb_count, ArtInChipVEState, 3),
        VMSTATE_UINT32_ARRAY_V(jpeg.enc_huff, ArtInChipVEState,
                               JPG_ENC_HUFF_WORDS, 4),
        VMSTATE_UINT32_ARRAY_V(jpeg.enc_quant, ArtInChipVEState,
                               JPG_QUANT_BYTES, 4),
        VMSTATE_UINT32_ARRAY_V(avc.params, ArtInChipVEState,
                               AVC_PARAMS_WORDS, 5),
        VMSTATE_UINT8_ARRAY_V(avc.scaling, ArtInChipVEState,
                              AVC_SCALING_BYTES, 5),
        VMSTATE_UINT32_V(avc.output_config, ArtInChipVEState, 5),
        VMSTATE_UINT32_V(avc.output_frame, ArtInChipVEState, 5),
        VMSTATE_UINT32_V(avc.list0_head, ArtInChipVEState, 6),
        VMSTATE_UINT32_ARRAY_V(avc.weights, ArtInChipVEState,
                               AVC_WEIGHT_WORDS, 7),
        VMSTATE_UINT32_V(jpeg_rgb, ArtInChipVEState, 8),
        VMSTATE_UINT32_ARRAY_V(avc.ref_entries, ArtInChipVEState,
                               AVC_REF_ENTRIES - 1, 9),
        VMSTATE_UINT8_V(avc_v51_unsupported, ArtInChipVEState, 10),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &ve_v51_cache_vmstate,
        &ve_v51_pcm_vmstate,
        NULL,
    },
};

static const Property ve_properties[] = {
    DEFINE_PROP_BOOL("v30", ArtInChipVEState, v30, false),
    DEFINE_PROP_UINT32("version", ArtInChipVEState, version, 0),
};

static void ve_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->user_creatable = false;
    dc->vmsd = &ve_vmstate;
    device_class_set_props(dc, ve_properties);
    RESETTABLE_CLASS(klass)->phases.hold = ve_reset;
}

static const TypeInfo ve_types[] = {
    {
        .name = TYPE_ARTINCHIP_VE,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipVEState),
        .instance_init = ve_init,
        .class_init = ve_class_init,
    },
};

DEFINE_TYPES(ve_types)
