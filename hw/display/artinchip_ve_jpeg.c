/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include <jpeglib.h>
#include <jerror.h>
#include <setjmp.h>
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "system/address-spaces.h"
#include "artinchip_graphics_dma.h"
#include "artinchip_pixel.h"
#include "artinchip_ve_jpeg.h"

#define JPEG_MAX_DIM   2048
#define JPEG_MAX_INPUT (16 * 1024 * 1024)
#define JPEG_HEADER    1024

typedef struct VEJPEGPlane {
    hwaddr address;
    unsigned width;
    unsigned height;
    unsigned stride;
    unsigned pitch;
    unsigned rows;
    uint8_t *data;
} VEJPEGPlane;

typedef struct VEJPEGDecode {
    struct jpeg_decompress_struct jpeg;
    struct jpeg_error_mgr error;
    jmp_buf error_return;
    unsigned width;
    unsigned height;
    unsigned components;
    unsigned x_step;
    unsigned y_step;
    unsigned rotation;
    bool reverse_x;
    bool reverse_y;
    unsigned hfactor[3];
    unsigned vfactor[3];
    VEJPEGPlane plane[3];
    bool interleaved;
    uint32_t rgb_control;
    unsigned rgb_format;
    unsigned pixel_bytes;
    unsigned clip_x;
    unsigned clip_y;
} VEJPEGDecode;

typedef struct VEJPEGEncode {
    struct jpeg_compress_struct jpeg;
    struct jpeg_error_mgr error;
    struct jpeg_destination_mgr destination;
    jmp_buf error_return;
    uint8_t *output;
    size_t output_capacity;
    size_t output_size;
    VEJPEGPlane plane[3];
    bool interleaved;
} VEJPEGEncode;

static void jpeg_report_error(j_common_ptr decoder)
{
    jmp_buf *error_return = decoder->client_data;
    char message[JMSG_LENGTH_MAX];

    decoder->err->format_message(decoder, message);
    qemu_log_mask(LOG_GUEST_ERROR, "artinchip-ve: JPEG %s\n", message);
    longjmp(*error_return, 1);
}

static void jpeg_report_message(j_common_ptr decoder, int level)
{
    if (level < 0) {
        jpeg_report_error(decoder);
    }
}

static void jpeg_write_u16(uint8_t **position, unsigned value)
{
    *(*position)++ = value >> 8;
    *(*position)++ = value;
}

static void ve_jpeg_write_marker(uint8_t **position, unsigned marker,
                                 unsigned length)
{
    jpeg_write_u16(position, 0xff00 | marker);
    jpeg_write_u16(position, length);
}

static bool jpeg_write_huffman(const ArtInChipVEJPEG *s, unsigned table,
                               uint8_t **position)
{
    static const unsigned symbol_base[4] = { 0, 12, 24, 186 };
    unsigned limit = table < 2 ? 12 : 162;
    uint8_t counts[16] = { 0 };
    unsigned symbols = 0;
    unsigned code = 0;
    const uint16_t *values = &s->huff[3 * JPG_HUFF_WORDS + symbol_base[table]];

    for (unsigned index = 0; index < ARRAY_SIZE(counts); index++) {
        unsigned addr = table * 16 + index;
        unsigned low = s->huff[addr];
        unsigned high = s->huff[JPG_HUFF_WORDS + addr];
        unsigned offset = s->huff[2 * JPG_HUFF_WORDS + addr];

        if (low == 0xffff && high == 0xffff) {
            code <<= 1;
            continue;
        }
        if (low != code || offset != symbols) {
            return false;
        }
        if (high != (uint16_t)(low - 1)) {
            if (high < low || high >= (2U << index) - 1 ||
                high - low + 1 > limit - symbols) {
                return false;
            }
            counts[index] = high - low + 1;
            symbols += counts[index];
            code += counts[index];
        }
        code <<= 1;
    }
    if (!symbols) {
        return false;
    }
    ve_jpeg_write_marker(position, 0xc4, 19 + symbols);
    *(*position)++ = (table < 2 ? 0 : 0x10) | (table & 1);
    memcpy(*position, counts, sizeof(counts));
    *position += sizeof(counts);
    for (unsigned index = 0; index < symbols; index++) {
        *(*position)++ = values[index];
    }
    return true;
}

static size_t jpeg_write_header(const ArtInChipVEJPEG *s, VEJPEGDecode *job,
                                uint8_t *header)
{
    uint8_t *position = header;
    unsigned restart = s->regs[JPG_RESTART / 4];

    if (restart > UINT16_MAX || !(s->regs[JPG_CONTROL / 4] & BIT(6))) {
        return 0;
    }
    jpeg_write_u16(&position, 0xffd8);
    for (unsigned comp = 0; comp < job->components; comp++) {
        ve_jpeg_write_marker(&position, 0xdb, 67);
        *position++ = comp;
        memcpy(position, &s->quant[comp * 64], 64);
        position += 64;
    }
    for (unsigned table = 0; table < 4; table++) {
        if (job->components == 1 && (table & 1)) {
            continue;
        }
        if (!jpeg_write_huffman(s, table, &position)) {
            return 0;
        }
    }
    if (restart) {
        ve_jpeg_write_marker(&position, 0xdd, 4);
        jpeg_write_u16(&position, restart);
    }
    ve_jpeg_write_marker(&position, 0xc0, 8 + 3 * job->components);
    *position++ = 8;
    jpeg_write_u16(&position, job->height);
    jpeg_write_u16(&position, job->width);
    *position++ = job->components;
    for (unsigned comp = 0; comp < job->components; comp++) {
        *position++ = comp + 1;
        *position++ = job->hfactor[comp] << 4 | job->vfactor[comp];
        *position++ = comp;
    }
    ve_jpeg_write_marker(&position, 0xda, 6 + 2 * job->components);
    *position++ = job->components;
    for (unsigned comp = 0; comp < job->components; comp++) {
        *position++ = comp + 1;
        *position++ = comp ? 0x11 : 0;
    }
    *position++ = 0;
    *position++ = 63;
    *position++ = 0;
    assert(position - header <= JPEG_HEADER);
    return position - header;
}

static bool jpeg_rgb_layout(VEJPEGDecode *job, hwaddr address, unsigned stride,
                            unsigned width, unsigned height,
                            unsigned scaled_width, unsigned scaled_height,
                            const uint32_t *regs)
{
    static const unsigned formats[] = { 0, 1, 2, 3, 8, 9, 14, 15 };
    VEJPEGPlane *plane = &job->plane[0];
    bool swap = job->rotation & 1;
    unsigned cols = swap ? height : width;
    unsigned rows = swap ? width : height;
    unsigned horiz = job->reverse_x ? scaled_width - cols : 0;
    unsigned vert = job->reverse_y ? scaled_height - rows : 0;
    unsigned x_offset, y_offset;
    unsigned row_bytes;

    job->rgb_format = formats[extract32(job->rgb_control, 1, 3)];
    job->pixel_bytes = artinchip_rgb_bytes(job->rgb_format);
    x_offset = (swap ? vert : horiz) * job->pixel_bytes;
    y_offset = swap ? horiz : vert;
    if (regs[JPG_CLIP / 4]) {
        uint32_t source = regs[JPG_CLIP_SOURCE / 4];
        uint32_t size = regs[JPG_CLIP_SIZE / 4];
        uint32_t dest = regs[JPG_CLIP_DEST / 4];

        job->clip_x = source >> 16;
        job->clip_y = source & 0xffff;
        width = size >> 16;
        height = size & 0xffff;
        x_offset = dest >> 16;
        y_offset = dest & 0xffff;
        if (!width || !height || job->clip_x + width > job->width ||
            job->clip_y + height > job->height) {
            return false;
        }
    }
    row_bytes = width * job->pixel_bytes;
    plane->width = width;
    plane->height = height;
    plane->pitch = job->width * 3;
    plane->address = address + x_offset + (hwaddr)y_offset * stride;
    plane->stride = stride;
    return stride >= x_offset + row_bytes &&
           artinchip_graphics_ram32(plane->address, row_bytes +
                                  (height - 1) * stride, true);
}

static bool jpeg_job_layout(const ArtInChipVEJPEG *s, VEJPEGDecode *job)
{
    static const unsigned xs[5] = { 2, 2, 1, 1, 1 };
    static const unsigned ys[5] = { 2, 1, 2, 1, 1 };
    const uint32_t *regs = s->regs;
    unsigned frame = regs[JPG_FRAME / 4];
    unsigned mcu = regs[JPG_MCU / 4];
    unsigned mode, stride, hsub, vsub, mcu_width, mcu_height;
    unsigned out_width, out_height, padded_width, padded_height, alignment;
    unsigned scaled_width, scaled_height;
    uint32_t fmt, size, scale = regs[JPG_SCALE / 4];
    uint32_t transform = regs[JPG_ROTATE / 4];
    uint32_t clip = regs[JPG_CLIP / 4];
    bool rgb = job->rgb_control & BIT(0);
    bool swap;

    if (frame >= VE_PIC_WORDS / 5 || regs[JPG_START_POS / 4] ||
        (regs[JPG_CONTROL / 4] & (BIT(3) | BIT(4))) ||
        (clip && (clip != 2 || !rgb || (transform & BIT(4)) ||
                  (scale & BIT(4))))) {
        return false;
    }
    fmt = s->pic[5 * frame];
    size = s->pic[5 * frame + 1];
    mode = extract32(fmt, 17, 3);
    stride = extract32(fmt, 0, 16);
    out_width = size >> 16;
    out_height = size & 0xffff;
    job->x_step = scale & BIT(4) ? 1U << extract32(scale, 2, 2) : 1;
    job->y_step = scale & BIT(4) ? 1U << extract32(scale, 0, 2) : 1;
    if (transform & BIT(4)) {
        job->rotation = extract32(transform, 0, 2);
        job->reverse_x = !!(transform & BIT(3)) ^
                         (job->rotation == 1 || job->rotation == 2);
        job->reverse_y = !!(transform & BIT(2)) ^ (job->rotation >= 2);
    }
    swap = job->rotation & 1;
    job->width = (swap ? out_height : out_width) * job->x_step;
    job->height = (swap ? out_width : out_height) * job->y_step;
    job->components = extract32(mcu, 12, 3);
    job->interleaved = fmt & BIT(16);
    if (!job->width || !job->height || job->width > JPEG_MAX_DIM ||
        job->height > JPEG_MAX_DIM || mode >= ARRAY_SIZE(xs) ||
        (!clip && stride < out_width) ||
        (rgb ? (mode != 4 || (job->components != 1 && job->components != 3)) :
               (job->components != (mode == 4 ? 1 : 3) ||
                (job->interleaved && mode > 1)))) {
        return false;
    }
    hsub = swap ? ys[mode] : xs[mode];
    vsub = swap ? xs[mode] : ys[mode];

    for (unsigned comp = 0; comp < job->components; comp++) {
        unsigned shift = (2 - comp) * 4;

        job->hfactor[comp] = extract32(mcu, shift + 2, 2);
        job->vfactor[comp] = extract32(mcu, shift, 2);
        if (!job->hfactor[comp] || job->hfactor[comp] > 2 ||
            !job->vfactor[comp] || job->vfactor[comp] > 2 ||
            (!rgb && comp &&
             (job->hfactor[comp] * hsub != job->hfactor[0] ||
              job->vfactor[comp] * vsub != job->vfactor[0]))) {
            return false;
        }
    }

    mcu_width = 8 * job->hfactor[0];
    mcu_height = 8 * job->vfactor[0];
    padded_width = regs[JPG_SIZE / 4] >> 16;
    padded_height = regs[JPG_SIZE / 4] & 0xffff;
    if (padded_width > JPEG_MAX_DIM || padded_height > JPEG_MAX_DIM ||
        padded_width % mcu_width || padded_height % mcu_height ||
        padded_width < ROUND_UP(job->width, mcu_width) ||
        padded_width > ROUND_UP(job->width + job->x_step - 1, mcu_width) ||
        padded_height < ROUND_UP(job->height, mcu_height) ||
        padded_height > ROUND_UP(job->height + job->y_step - 1, mcu_height)) {
        return false;
    }
    /* A scaled size discards low bits. Keep the original MCU grid. */
    if (job->x_step > 1) {
        job->width = padded_width;
    }
    if (job->y_step > 1) {
        job->height = padded_height;
    }
    alignment = !rgb && hsub == 1 && vsub == 1 ? 8 : 16;
    scaled_width = ROUND_UP(padded_width / job->x_step, alignment);
    scaled_height = ROUND_UP(padded_height / job->y_step, alignment);
    if (rgb) {
        return jpeg_rgb_layout(job, s->pic[5 * frame + 2], stride,
                               out_width, out_height, scaled_width,
                               scaled_height, regs);
    }
    for (unsigned comp = 0; comp < job->components; comp++) {
        VEJPEGPlane *plane = &job->plane[comp];
        unsigned xsub = comp ? hsub : 1;
        unsigned ysub = comp ? vsub : 1;
        unsigned cols, rows, x_offset, y_offset, row_bytes;
        unsigned bytes_per_sample = comp && job->interleaved ? 2 : 1;

        plane->width = DIV_ROUND_UP(out_width, swap ? ysub : xsub);
        plane->height = DIV_ROUND_UP(out_height, swap ? xsub : ysub);
        plane->pitch = padded_width / xsub;
        plane->rows = padded_height / ysub;
        plane->stride = comp && !job->interleaved ? stride / xs[mode] : stride;
        cols = swap ? plane->height : plane->width;
        rows = swap ? plane->width : plane->height;
        if (cols * job->x_step > plane->pitch ||
            rows * job->y_step > plane->rows) {
            return false;
        }
        if (comp == 2 && job->interleaved) {
            continue;
        }
        x_offset = job->reverse_x ? scaled_width / xsub - cols : 0;
        y_offset = job->reverse_y ? scaled_height / ysub - rows : 0;
        if (swap) {
            unsigned offset = x_offset;

            x_offset = y_offset;
            y_offset = offset;
        }
        x_offset *= bytes_per_sample;
        row_bytes = plane->width * bytes_per_sample;
        plane->address = (hwaddr)s->pic[5 * frame + 2 + comp] + x_offset +
                         (hwaddr)y_offset * plane->stride;
        if (plane->stride < x_offset + row_bytes ||
            !artinchip_graphics_ram32(plane->address, row_bytes +
                                    (plane->height - 1) * plane->stride,
                                    true)) {
            return false;
        }
    }
    return true;
}

static uint8_t jpeg_sample(const VEJPEGDecode *job, const VEJPEGPlane *plane,
                           unsigned x, unsigned y, unsigned channels,
                           unsigned channel)
{
    bool swap = job->rotation & 1;
    unsigned width = swap ? plane->height : plane->width;
    unsigned height = swap ? plane->width : plane->height;
    unsigned col = swap ? y : x;
    unsigned row = swap ? x : y;
    unsigned sum = 0;
    unsigned area = job->x_step * job->y_step;
    const uint8_t *sample;

    if (job->reverse_x) {
        col = width - 1 - col;
    }
    if (job->reverse_y) {
        row = height - 1 - row;
    }
    sample = plane->data + row * job->y_step * plane->pitch +
             col * job->x_step * channels + channel;
    for (unsigned sy = 0; sy < job->y_step; sy++) {
        for (unsigned sx = 0; sx < job->x_step; sx++) {
            sum += sample[sy * plane->pitch + sx * channels];
        }
    }
    return (sum + area / 2) / area;
}

static bool jpeg_transformed(const VEJPEGDecode *job)
{
    return job->x_step > 1 || job->y_step > 1 || job->rotation ||
           job->reverse_x || job->reverse_y;
}

static bool jpeg_decode_rgb(VEJPEGDecode *job)
{
    struct jpeg_decompress_struct *jpeg = &job->jpeg;
    VEJPEGPlane *plane = &job->plane[0];
    MemTxAttrs attrs = { .memory = true };
    uint32_t alpha = extract32(job->rgb_control, 8, 8) << 24;
    unsigned row_bytes = plane->width * job->pixel_bytes;
    bool transformed = jpeg_transformed(job);
    uint8_t samples[JPEG_MAX_DIM * 3];
    uint8_t output[JPEG_MAX_DIM * 4];
    JSAMPROW scanline = samples;

    jpeg->out_color_space = JCS_RGB;
    if (!jpeg_start_decompress(jpeg) || jpeg->output_components != 3 ||
        jpeg->output_width != job->width ||
        jpeg->output_height != job->height) {
        return false;
    }
    if (transformed) {
        plane->data = g_try_malloc_n(job->height, plane->pitch);
        if (!plane->data) {
            return false;
        }
        for (unsigned row = 0; row < job->height; row++) {
            JSAMPROW source = plane->data + row * plane->pitch;

            if (!jpeg_read_scanlines(jpeg, &source, 1)) {
                return false;
            }
        }
    }
    for (unsigned row = 0; row < plane->height; row++) {
        hwaddr dest = plane->address + row * plane->stride;

        while (!transformed && jpeg->output_scanline <= job->clip_y + row) {
            if (!jpeg_read_scanlines(jpeg, &scanline, 1)) {
                return false;
            }
        }
        for (unsigned col = 0; col < plane->width; col++) {
            uint32_t pixel = alpha;

            for (unsigned channel = 0; channel < 3; channel++) {
                unsigned sample = transformed ?
                    jpeg_sample(job, plane, col, row, 3, channel) :
                    samples[(job->clip_x + col) * 3 + channel];

                pixel |= sample << (16 - channel * 8);
            }

            artinchip_rgb_store(output + col * job->pixel_bytes,
                                job->rgb_format, pixel);
        }
        if (dma_memory_write(&address_space_memory, dest, output, row_bytes,
                             attrs) != MEMTX_OK) {
            return false;
        }
    }
    while (jpeg->output_scanline < jpeg->output_height) {
        if (!jpeg_read_scanlines(jpeg, &scanline, 1)) {
            return false;
        }
    }
    return jpeg_finish_decompress(jpeg);
}

static bool jpeg_decode_image(VEJPEGDecode *job, uint8_t *input, size_t size)
{
    struct jpeg_decompress_struct *jpeg = &job->jpeg;

    if (setjmp(job->error_return)) {
        return false;
    }
    jpeg->err = jpeg_std_error(&job->error);
    jpeg->err->error_exit = jpeg_report_error;
    jpeg->err->emit_message = jpeg_report_message;
    jpeg->client_data = &job->error_return;
    jpeg_create_decompress(jpeg);
    jpeg_mem_src(jpeg, input, size);
    if (jpeg_read_header(jpeg, TRUE) != JPEG_HEADER_OK) {
        return false;
    }
    if (job->pixel_bytes) {
        return jpeg_decode_rgb(job);
    }
    jpeg->raw_data_out = TRUE;
    jpeg_start_decompress(jpeg);
    while (jpeg->output_scanline < jpeg->output_height) {
        JSAMPROW rows[3][2 * DCTSIZE];
        JSAMPARRAY planes[] = { rows[0], rows[1], rows[2] };
        unsigned group_height = DCTSIZE * jpeg->max_v_samp_factor;
        unsigned group = jpeg->output_scanline / group_height;

        for (unsigned comp = 0; comp < job->components; comp++) {
            VEJPEGPlane *plane = &job->plane[comp];
            unsigned height = DCTSIZE * job->vfactor[comp];
            uint8_t *start = plane->data + group * height * plane->pitch;

            for (unsigned row = 0; row < height; row++) {
                rows[comp][row] = start + row * plane->pitch;
            }
        }
        if (!jpeg_read_raw_data(jpeg, planes, group_height)) {
            return false;
        }
    }
    return jpeg_finish_decompress(jpeg);
}

static bool jpeg_store_planes(VEJPEGDecode *job)
{
    uint8_t output[JPEG_MAX_DIM * 2];
    MemTxAttrs attrs = { .memory = true };
    bool transformed = jpeg_transformed(job);

    for (unsigned comp = 0; comp < job->components; comp++) {
        VEJPEGPlane *plane = &job->plane[comp];
        bool merge = comp && job->interleaved;

        if (comp == 2 && merge) {
            break;
        }
        for (unsigned row = 0; row < plane->height; row++) {
            const uint8_t *samples;
            unsigned row_bytes = plane->width * (merge ? 2 : 1);
            hwaddr dest = plane->address + row * plane->stride;

            if (merge || transformed) {
                unsigned channels = merge ? 2 : 1;

                for (unsigned channel = 0; channel < channels; channel++) {
                    const VEJPEGPlane *src = &job->plane[comp + channel];

                    for (unsigned col = 0; col < plane->width; col++) {
                        output[col * channels + channel] =
                            jpeg_sample(job, src, col, row, 1, 0);
                    }
                }
                samples = output;
            } else {
                samples = plane->data + row * plane->pitch;
            }
            if (dma_memory_write(&address_space_memory, dest, samples,
                                 row_bytes, attrs) != MEMTX_OK) {
                return false;
            }
        }
    }
    return true;
}

bool artinchip_ve_decode_jpeg(const ArtInChipVEJPEG *s, uint32_t rgb_control)
{
    const uint32_t *regs = s->regs;
    uint32_t start = regs[JPG_STREAM_START / 4];
    uint32_t offset = regs[JPG_BIT_OFFSET / 4];
    hwaddr source = start + (hwaddr)(offset / 8);
    hwaddr end = start + 256 * (uint64_t)regs[JPG_STREAM_BLOCKS / 4];
    MemTxAttrs attrs = { .memory = true };
    g_autofree VEJPEGDecode *job = g_new0(VEJPEGDecode, 1);
    g_autofree uint8_t *input = NULL;
    uint8_t header[JPEG_HEADER];
    size_t header_size, bytes;
    bool ok;

    if (regs[JPG_STREAM_END / 4]) {
        end = MIN(end, regs[JPG_STREAM_END / 4]);
    }
    if ((start & 7) || (offset & 7) || offset >= 64 || source >= end ||
        end - source > JPEG_MAX_INPUT ||
        !artinchip_graphics_ram32(source, end - source, false)) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "artinchip-ve: invalid JPEG stream window\n");
        return false;
    }
    job->rgb_control = rgb_control;
    if (!jpeg_job_layout(s, job)) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "artinchip-ve: invalid JPEG output layout\n");
        return false;
    }
    header_size = jpeg_write_header(s, job, header);
    if (!header_size) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "artinchip-ve: unsupported JPEG tables or controls\n");
        return false;
    }
    bytes = end - source;
    input = g_try_malloc(header_size + bytes);
    if (!input || dma_memory_read(&address_space_memory, source,
                                  input + header_size, bytes,
                                  attrs) != MEMTX_OK) {
        return false;
    }
    memcpy(input, header, header_size);
    ok = true;
    if (!job->pixel_bytes) {
        for (unsigned comp = 0; comp < job->components; comp++) {
            VEJPEGPlane *plane = &job->plane[comp];

            plane->data = g_try_malloc_n(plane->rows, plane->pitch);
            ok &= plane->data != NULL;
        }
    }
    ok = ok && jpeg_decode_image(job, input, header_size + bytes) &&
         (job->pixel_bytes || jpeg_store_planes(job));
    jpeg_destroy_decompress(&job->jpeg);
    for (unsigned comp = 0; comp < job->components; comp++) {
        g_free(job->plane[comp].data);
    }
    return ok;
}

static bool jpeg_encode_huffman(JHUFF_TBL *table, const uint32_t *words,
                                unsigned symbols)
{
    unsigned code = 0;
    unsigned total = 0;

    memset(table->bits, 0, sizeof(table->bits));
    for (unsigned length = 1; length <= 16; length++) {
        uint16_t values[256] = { 0 };
        unsigned count = 0;

        for (unsigned symbol = 0; symbol < symbols; symbol++) {
            uint32_t word = words[symbol];
            unsigned bits = extract32(word, 16, 4) + 1;
            unsigned value = word & 0xffff;

            if (word == 0xf0000 || bits != length) {
                continue;
            }
            if (value < code || value - code >= ARRAY_SIZE(values) ||
                value >= (1U << length) - 1 || values[value - code]) {
                return false;
            }
            values[value - code] = symbol + 1;
            count++;
        }
        if (count > UINT8_MAX || total + count > ARRAY_SIZE(table->huffval)) {
            return false;
        }
        for (unsigned index = 0; index < count; index++) {
            if (!values[index]) {
                return false;
            }
            table->huffval[total++] = values[index] - 1;
        }
        table->bits[length] = count;
        code = (code + count) << 1;
    }
    return total > 0;
}

static bool jpeg_encode_layout(const ArtInChipVEJPEG *s, VEJPEGEncode *job)
{
    struct jpeg_compress_struct *jpeg = &job->jpeg;
    const uint32_t *regs = s->regs;
    unsigned frame = regs[JPG_FRAME / 4];
    uint32_t mcu = regs[JPG_MCU / 4];
    uint32_t size = regs[JPG_SIZE / 4];
    const uint32_t *pic;
    unsigned mode, hsub, vsub, stride, blocks = 0;

    if (frame >= VE_PIC_WORDS / 5 || regs[JPG_START_POS / 4] ||
        regs[JPG_ROTATE / 4] || regs[JPG_SCALE / 4] || regs[JPG_CLIP / 4] ||
        regs[JPG_RESTART / 4] > UINT16_MAX) {
        return false;
    }
    pic = &s->pic[5 * frame];
    mode = extract32(pic[0], 17, 3);
    stride = pic[0] & 0xffff;
    jpeg->image_width = size >> 16;
    jpeg->image_height = size & 0xffff;
    jpeg->input_components = mode == 4 ? 1 : 3;
    job->interleaved = pic[0] & BIT(16);
    if (!jpeg->image_width || !jpeg->image_height ||
        jpeg->image_width > JPEG_MAX_DIM || jpeg->image_height > JPEG_MAX_DIM ||
        jpeg->image_width % 16 || mode > 4 || mode == 2 ||
        (job->interleaved && mode != 0) ||
        job->interleaved != (regs[JPG_UV / 4] & 1) ||
        extract32(mcu, 12, 3) != jpeg->input_components ||
        jpeg->image_width > stride || stride != pic[1] >> 16 ||
        jpeg->image_height != (pic[1] & 0xffff)) {
        return false;
    }

    hsub = mode < 2 ? 2 : 1;
    vsub = mode == 0 ? 2 : 1;
    jpeg->in_color_space = mode == 4 ? JCS_GRAYSCALE : JCS_YCbCr;
    jpeg_set_defaults(jpeg);
    jpeg->raw_data_in = TRUE;
    jpeg->restart_interval = regs[JPG_RESTART / 4];
    if (stride % hsub) {
        return false;
    }
    for (unsigned comp = 0; comp < jpeg->input_components; comp++) {
        unsigned shift = (2 - comp) * 4;
        unsigned hfactor = comp ? 1 : hsub;
        unsigned vfactor = comp ? 1 : vsub;
        unsigned plane_sub = comp ? hsub : 1;
        unsigned channels = comp && job->interleaved ? 2 : 1;
        unsigned dma_plane = channels == 2 ? 1 : comp;
        VEJPEGPlane *plane = &job->plane[comp];

        if (hfactor != extract32(mcu, shift + 2, 2) ||
            vfactor != extract32(mcu, shift, 2)) {
            return false;
        }
        blocks += hfactor * vfactor;
        jpeg->comp_info[comp].h_samp_factor = hfactor;
        jpeg->comp_info[comp].v_samp_factor = vfactor;
        jpeg->comp_info[comp].quant_tbl_no = comp;
        plane->address = pic[2 + dma_plane];
        plane->width = jpeg->image_width / plane_sub;
        plane->height = DIV_ROUND_UP(jpeg->image_height, comp ? vsub : 1);
        plane->stride = stride / plane_sub * channels;
        if (!artinchip_graphics_ram32(plane->address,
                                  (plane->height - 1) * plane->stride +
                                  plane->width * channels, false)) {
            return false;
        }
    }
    return blocks == extract32(mcu, 16, 8);
}

static bool jpeg_encode_tables(const ArtInChipVEJPEG *s, VEJPEGEncode *job)
{
    static const uint8_t zigzag[] = {
         0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
        12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
        35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
        58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
    };
    struct jpeg_compress_struct *jpeg = &job->jpeg;

    for (unsigned comp = 0; comp < jpeg->input_components; comp++) {
        JQUANT_TBL **table = &jpeg->quant_tbl_ptrs[comp];

        if (!*table) {
            *table = jpeg_alloc_quant_table((j_common_ptr)jpeg);
        }
        for (unsigned index = 0; index < ARRAY_SIZE(zigzag); index++) {
            uint32_t reciprocal = s->enc_quant[comp * 64 + index];
            unsigned value;

            if (!reciprocal || reciprocal > BIT(19)) {
                return false;
            }
            value = (BIT(19) + reciprocal / 2) / reciprocal;
            if (value > 255 || BIT(19) / value != reciprocal) {
                return false;
            }
            (*table)->quantval[zigzag[index]] = value;
        }
    }
    for (unsigned table = 0; table < MIN(jpeg->input_components, 2); table++) {
        if (!jpeg_encode_huffman(jpeg->ac_huff_tbl_ptrs[table],
                                 &s->enc_huff[table * 256], 256) ||
            !jpeg_encode_huffman(jpeg->dc_huff_tbl_ptrs[table],
                                 &s->enc_huff[512 + table * 16], 12)) {
            return false;
        }
    }
    return true;
}

static bool jpeg_encode_planes(VEJPEGEncode *job)
{
    struct jpeg_compress_struct *jpeg = &job->jpeg;
    JSAMPARRAY rows[3];
    unsigned mcu_height = jpeg->max_v_samp_factor * DCTSIZE;
    uint8_t input[JPEG_MAX_DIM];
    MemTxAttrs attrs = { .memory = true };

    for (unsigned comp = 0; comp < jpeg->input_components; comp++) {
        unsigned count = jpeg->comp_info[comp].v_samp_factor * DCTSIZE;

        rows[comp] = jpeg->mem->alloc_sarray((j_common_ptr)jpeg, JPOOL_IMAGE,
                                            job->plane[comp].width, count);
    }
    while (jpeg->next_scanline < jpeg->image_height) {
        for (unsigned comp = 0; comp < jpeg->input_components; comp++) {
            VEJPEGPlane *plane = &job->plane[comp];
            unsigned count = jpeg->comp_info[comp].v_samp_factor * DCTSIZE;
            unsigned top = jpeg->next_scanline / mcu_height * count;
            bool split = comp && job->interleaved;

            for (unsigned row = 0; row < count; row++) {
                unsigned index = MIN(top + row, plane->height - 1);
                hwaddr address = plane->address + index * plane->stride;
                uint8_t *dest = rows[comp][row];

                if (dma_memory_read(&address_space_memory, address,
                                    split ? input : dest,
                                    plane->width * (split ? 2 : 1),
                                    attrs) != MEMTX_OK) {
                    return false;
                }
                if (split) {
                    for (unsigned col = 0; col < plane->width; col++) {
                        dest[col] = input[col * 2 + comp - 1];
                    }
                }
            }
        }
        if (jpeg_write_raw_data(jpeg, rows, mcu_height) != mcu_height) {
            return false;
        }
    }
    return true;
}

static size_t jpeg_scan_offset(const VEJPEGEncode *job)
{
    for (size_t offset = 2; offset + 4 <= job->output_size;) {
        const uint8_t *marker = job->output + offset;
        unsigned length = (marker[2] << 8) | marker[3];

        if (marker[0] != 0xff || length < 2 ||
            length > job->output_size - offset - 2) {
            break;
        }
        if (marker[1] == 0xda) {
            return offset;
        }
        offset += length + 2;
    }
    return 0;
}

static void jpeg_encode_init_destination(j_compress_ptr jpeg)
{
    VEJPEGEncode *job = container_of(jpeg, VEJPEGEncode, jpeg);

    jpeg->dest->next_output_byte = job->output;
    jpeg->dest->free_in_buffer = job->output_capacity;
}

static boolean jpeg_encode_full_destination(j_compress_ptr jpeg)
{
    ERREXIT(jpeg, JERR_BUFFER_SIZE);
    return FALSE;
}

static void jpeg_encode_finish_destination(j_compress_ptr jpeg)
{
    VEJPEGEncode *job = container_of(jpeg, VEJPEGEncode, jpeg);

    job->output_size = job->output_capacity - jpeg->dest->free_in_buffer;
}

static bool jpeg_encode_scan(const ArtInChipVEJPEG *s, VEJPEGEncode *job)
{
    struct jpeg_compress_struct *jpeg = &job->jpeg;

    if (setjmp(job->error_return)) {
        return false;
    }
    jpeg->err = jpeg_std_error(&job->error);
    job->error.error_exit = jpeg_report_error;
    job->error.emit_message = jpeg_report_message;
    jpeg->client_data = &job->error_return;
    jpeg_create_compress(jpeg);
    if (!jpeg_encode_layout(s, job)) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "artinchip-ve: invalid JPEG encoding input layout\n");
        return false;
    }
    if (!jpeg_encode_tables(s, job)) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "artinchip-ve: invalid JPEG encoding tables\n");
        return false;
    }
    job->destination.init_destination = jpeg_encode_init_destination;
    job->destination.empty_output_buffer = jpeg_encode_full_destination;
    job->destination.term_destination = jpeg_encode_finish_destination;
    jpeg->dest = &job->destination;
    jpeg_start_compress(jpeg, TRUE);
    if (!jpeg_encode_planes(job)) {
        return false;
    }
    jpeg_finish_compress(jpeg);
    return true;
}

bool artinchip_ve_encode_jpeg(ArtInChipVEJPEG *s)
{
    g_autofree VEJPEGEncode *job = g_new0(VEJPEGEncode, 1);
    uint32_t *regs = s->regs;
    uint32_t start = regs[JPG_STREAM_WRITE_PTR / 4];
    uint32_t end = regs[JPG_STREAM_END / 4];
    MemTxAttrs attrs = { .memory = true };
    size_t offset, size;
    bool ok = false;

    if ((start & 7) || start >= end || end - start > JPEG_MAX_INPUT ||
        start != regs[JPG_STREAM_START / 4]) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "artinchip-ve: invalid JPEG encoding stream window\n");
        return false;
    }
    job->output_capacity = end - start + 2 * JPEG_HEADER;
    job->output = g_try_malloc(job->output_capacity);
    if (!job->output) {
        return false;
    }
    if (jpeg_encode_scan(s, job)) {
        offset = jpeg_scan_offset(job);
        size = job->output_size - offset;
        if (offset && size <= end - start &&
            artinchip_graphics_ram32(start, size, true) &&
            dma_memory_write(&address_space_memory, start, job->output + offset,
                             size, attrs) == MEMTX_OK) {
            regs[JPG_STREAM_WRITE_PTR / 4] += size;
            ok = true;
        } else {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "artinchip-ve: JPEG encoding output DMA failed\n");
        }
    }
    jpeg_destroy_compress(&job->jpeg);
    g_free(job->output);
    return ok;
}
