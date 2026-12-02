#include "qemu/osdep.h"
#include <libavcodec/avcodec.h>
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "artinchip_graphics_dma.h"
#include "artinchip_ve_avc.h"
#include "artinchip_ve_jpeg.h"

#define AVC_MAX_BYTES (16 * 1024 * 1024)
#define AVC_MAX_DIM 2048
#define AVC_MAX_REFS 16
#define AVC_MAX_SEED_BYTES (24 * 1024 * 1024)

typedef struct AVCBits {
    uint8_t bytes[512];
    unsigned size;
} AVCBits;

typedef struct AVCStream {
    GByteArray *data;
    unsigned zeros;
} AVCStream;

typedef struct AVCWeight {
    bool has_luma;
    bool has_chroma;
    int weight[3];
    int offset[3];
} AVCWeight;

typedef struct AVCWeights {
    unsigned luma_denom;
    unsigned chroma_denom;
    unsigned count;
    AVCWeight entries[AVC_MAX_REFS];
} AVCWeights;

typedef struct AVCReferences {
    unsigned count;
    unsigned unique;
    unsigned slots[AVC_MAX_REFS];
    unsigned indices[AVC_MAX_REFS];
} AVCReferences;

static void avc_bits(AVCBits *bits, unsigned value, unsigned count)
{
    assert(bits->size + count <= sizeof(bits->bytes) * 8);
    while (count--) {
        unsigned offset = bits->size++;

        bits->bytes[offset / 8] |= ((value >> count) & 1) << (7 - offset % 8);
    }
}

static void avc_ue(AVCBits *bits, unsigned value)
{
    unsigned width = 32 - clz32(value + 1);

    avc_bits(bits, 0, width - 1);
    avc_bits(bits, value + 1, width);
}

static void avc_se(AVCBits *bits, int value)
{
    avc_ue(bits, value <= 0 ? -2 * value : 2 * value - 1);
}

static void avc_stream_byte(AVCStream *stream, uint8_t byte)
{
    if (stream->zeros == 2 && byte <= 3) {
        const uint8_t escape = 3;

        g_byte_array_append(stream->data, &escape, 1);
        stream->zeros = 0;
    }
    g_byte_array_append(stream->data, &byte, 1);
    stream->zeros = byte ? 0 : stream->zeros + 1;
}

static void avc_stream_bytes(AVCStream *stream, const uint8_t *src,
                             unsigned count)
{
    unsigned start = stream->data->len;
    unsigned zeros = stream->zeros;
    uint8_t *dest;

    g_byte_array_set_size(stream->data, start + count + (count + 1) / 2);
    dest = stream->data->data + start;
    while (count--) {
        uint8_t byte = *src++;

        if (zeros == 2 && byte <= 3) {
            *dest++ = 3;
            zeros = 0;
        }
        *dest++ = byte;
        zeros = byte ? 0 : zeros + 1;
    }
    stream->zeros = zeros;
    g_byte_array_set_size(stream->data, dest - stream->data->data);
}

static void avc_nal(AVCStream *stream, uint8_t type, const AVCBits *bits)
{
    const uint8_t start[] = { 0, 0, 0, 1, type };

    g_byte_array_append(stream->data, start, sizeof(start));
    stream->zeros = 0;
    avc_stream_bytes(stream, bits->bytes, bits->size / 8);
}

static void avc_scaling_list(AVCBits *bits, const uint8_t *raster, int side)
{
    int previous = 8;

    for (int diagonal = 0; diagonal < 2 * side - 1; diagonal++) {
        int first = MAX(0, diagonal - side + 1);
        int last = MIN(diagonal, side - 1);

        for (int index = first; index <= last; index++) {
            int row = diagonal & 1 ? index : last + first - index;
            int value = raster[row * side + diagonal - row];
            int delta = ((value - previous + 128) & 255) - 128;

            avc_se(bits, delta);
            previous = value;
        }
    }
}

static void avc_picture_params(AVCStream *stream, unsigned id,
                               uint32_t pps, uint32_t qp, unsigned refs,
                               const uint8_t *scaling)
{
    AVCBits picture = { 0 };
    bool transform8 = pps & BIT(0);

    avc_ue(&picture, id);
    avc_ue(&picture, 0);
    avc_bits(&picture, extract32(pps, 5, 1), 1);
    avc_bits(&picture, 0, 1);
    avc_ue(&picture, 0);
    avc_ue(&picture, MAX(refs, 1) - 1);
    avc_ue(&picture, 0);
    avc_bits(&picture, extract32(pps, 4, 1), 1);
    avc_bits(&picture, 0, 2);
    avc_se(&picture, 0);
    avc_se(&picture, 0);
    avc_se(&picture, sextract32(qp, 8, 6));
    avc_bits(&picture, 1, 1);
    avc_bits(&picture, extract32(pps, 1, 1), 1);
    avc_bits(&picture, 0, 1);
    avc_bits(&picture, transform8, 1);
    avc_bits(&picture, scaling != NULL, 1);
    if (scaling) {
        unsigned count = transform8 ? 8 : 6;

        for (unsigned index = 0; index < count; index++) {
            unsigned offset = index < 6 ? index * 16 : 96 + (index - 6) * 64;

            avc_bits(&picture, 1, 1);
            avc_scaling_list(&picture, scaling + offset, index < 6 ? 4 : 8);
        }
    }
    avc_se(&picture, sextract32(qp, 16, 6));
    avc_bits(&picture, 1, 1);
    picture.size = ROUND_UP(picture.size, 8);
    avc_nal(stream, 0x68, &picture);
}

static void avc_parameter_sets(AVCStream *stream, unsigned width,
                               unsigned height, unsigned frame_bits,
                               uint32_t sps, uint32_t pps, uint32_t qp,
                               const AVCReferences *refs,
                               const uint8_t *scaling)
{
    AVCBits sequence = { 0 };

    avc_bits(&sequence, 100, 8);
    avc_bits(&sequence, 0, 8);
    avc_bits(&sequence, 51, 8);
    avc_ue(&sequence, 0);
    avc_ue(&sequence, 1);
    avc_ue(&sequence, 0);
    avc_ue(&sequence, 0);
    avc_bits(&sequence, 0, 2);
    avc_ue(&sequence, frame_bits - 4);
    avc_ue(&sequence, 2);
    avc_ue(&sequence, MAX(refs->unique, 1));
    avc_bits(&sequence, 0, 1);
    avc_ue(&sequence, width / 16 - 1);
    avc_ue(&sequence, height / 16 - 1);
    avc_bits(&sequence, 1, 1);
    avc_bits(&sequence, extract32(sps, 16, 1), 1);
    avc_bits(&sequence, 0, 2);
    avc_bits(&sequence, 1, 1);
    sequence.size = ROUND_UP(sequence.size, 8);
    avc_nal(stream, 0x67, &sequence);
    avc_picture_params(stream, 0, pps, qp, refs->count, scaling);
}

static bool avc_get_weights(const ArtInChipVEAVC *avc, AVCWeights *weights,
                            unsigned count)
{
    uint32_t denom = avc->params[(AVC_WEIGHT - AVC_SPS) / 4];

    weights->luma_denom = extract32(denom, 28, 3);
    weights->chroma_denom = extract32(denom, 24, 3);
    weights->count = count;
    for (unsigned index = 0; index < count; index++) {
        AVCWeight *weight = &weights->entries[index];

        for (unsigned comp = 0; comp < 3; comp++) {
            uint32_t entry = avc->weights[32 * comp + index];
            unsigned shift = comp ? weights->chroma_denom : weights->luma_denom;
            bool *present = comp ? &weight->has_chroma : &weight->has_luma;

            weight->weight[comp] = sextract32(entry, 8, 9);
            weight->offset[comp] = sextract32(entry, 0, 8);
            *present |= weight->weight[comp] != (1 << shift) ||
                        weight->offset[comp];
        }
        for (unsigned comp = 0; comp < 3; comp++) {
            if ((comp ? weight->has_chroma : weight->has_luma) &&
                (weight->weight[comp] < -128 || weight->weight[comp] > 127)) {
                return false;
            }
        }
    }
    return true;
}

static void avc_put_weights(AVCBits *slice, const AVCWeights *weights)
{
    avc_ue(slice, weights->luma_denom);
    avc_ue(slice, weights->chroma_denom);
    for (unsigned index = 0; index < weights->count; index++) {
        const AVCWeight *weight = &weights->entries[index];

        avc_bits(slice, weight->has_luma, 1);
        if (weight->has_luma) {
            avc_se(slice, weight->weight[0]);
            avc_se(slice, weight->offset[0]);
        }
        avc_bits(slice, weight->has_chroma, 1);
        if (weight->has_chroma) {
            for (unsigned comp = 1; comp < 3; comp++) {
                avc_se(slice, weight->weight[comp]);
                avc_se(slice, weight->offset[comp]);
            }
        }
    }
}

static AVCBits avc_slice_header(unsigned frame_bits, uint32_t deblock,
                                unsigned qp, bool predicted, int cabac_init,
                                unsigned frame_num, const AVCWeights *weights,
                                const AVCReferences *refs)
{
    AVCBits slice = { 0 };
    unsigned mode = extract32(deblock, 8, 2);

    avc_ue(&slice, 0);
    avc_ue(&slice, predicted ? 0 : 2);
    avc_ue(&slice, cabac_init >= 0);
    avc_bits(&slice, frame_num, frame_bits);
    if (predicted) {
        avc_bits(&slice, 0, 1);
        avc_bits(&slice, refs->count != refs->unique, 1);
        if (refs->count != refs->unique) {
            unsigned previous = frame_num;

            for (unsigned index = 0; index < refs->count; index++) {
                unsigned number = refs->unique - 1 - refs->indices[index];
                unsigned delta = (previous - number - 1) &
                                 ((1 << frame_bits) - 1);

                avc_ue(&slice, 0);
                avc_ue(&slice, delta);
                previous = number;
            }
            avc_ue(&slice, 3);
        }
        if (weights) {
            avc_put_weights(&slice, weights);
        }
        avc_bits(&slice, 0, 1);
    } else if (!frame_num) {
        avc_ue(&slice, 0);
        avc_bits(&slice, 0, 2);
    } else {
        avc_bits(&slice, 0, 1);
    }
    if (cabac_init >= 0) {
        avc_ue(&slice, cabac_init);
    }
    avc_se(&slice, (int)qp - 26);
    avc_ue(&slice, mode);
    if (mode != 1) {
        avc_se(&slice, sextract32(deblock, 4, 4));
        avc_se(&slice, sextract32(deblock, 0, 4));
    }
    return slice;
}

static uint8_t *avc_read_input(const uint32_t *input, unsigned prefix)
{
    MemTxAttrs attrs = { .memory = true };
    hwaddr base = input[(AVC_INPUT_START - AVC_INPUT_VALID) / 4];
    hwaddr end = input[(AVC_INPUT_END - AVC_INPUT_VALID) / 4];
    uint32_t offset = input[(AVC_INPUT_OFFSET - AVC_INPUT_VALID) / 4];
    uint32_t length = input[(AVC_INPUT_BITS - AVC_INPUT_VALID) / 4];
    unsigned shift = offset % 8;
    uint64_t bits = (uint64_t)length + shift;
    uint64_t size = bits / 8;
    hwaddr address = base + offset / 8 - prefix;
    size_t tail, head;
    g_autofree uint8_t *data = NULL;

    if (!size || size > AVC_MAX_BYTES || bits % 8 || end < base ||
        base + offset / 8 > end || size > end - base + 1) {
        return NULL;
    }
    tail = MIN(size + prefix, end - address + 1);
    head = size + prefix - tail;
    if (!artinchip_graphics_ram32(address, tail, false) ||
        (head && !artinchip_graphics_ram32(base, head, false))) {
        return NULL;
    }
    data = g_try_malloc(size + prefix);
    if (!data || dma_memory_read(&address_space_memory, address, data,
                                 tail, attrs) != MEMTX_OK ||
        (head && dma_memory_read(&address_space_memory, base, data + tail,
                                 head, attrs) != MEMTX_OK)) {
        return NULL;
    }
    return g_steal_pointer(&data);
}

static bool avc_payload(AVCStream *stream, const AVCBits *slice,
                        const uint32_t *input, uint32_t control,
                        bool predicted)
{
    uint32_t offset = input[(AVC_INPUT_OFFSET - AVC_INPUT_VALID) / 4];
    unsigned shift = offset % 8;
    unsigned prefix = MIN(offset / 8, 2);
    uint64_t size = ((uint64_t)input[(AVC_INPUT_BITS - AVC_INPUT_VALID) / 4] +
                     shift) / 8;
    g_autofree uint8_t *data = avc_read_input(input, prefix);
    unsigned zeros = 0;

    if (!data) {
        return false;
    }
    avc_nal(stream, predicted ? 0x41 : 0x65, slice);
    for (unsigned index = 0; index < prefix && data[prefix - index - 1] == 0;
         index++) {
        zeros++;
    }
    for (size_t index = prefix; index < size + prefix; index++) {
        uint8_t byte = data[index];

        if ((control & AVC_EPTB) && zeros == 2) {
            if (byte == 3 && index + 1 < size + prefix &&
                data[index + 1] <= 3) {
                if (index == prefix && shift) {
                    return false;
                }
                zeros = 0;
                continue;
            }
            if (byte <= 3) {
                return false;
            }
        }
        zeros = byte ? 0 : MIN(zeros + 1, 2);
        if (index == prefix && shift) {
            byte = (slice->bytes[slice->size / 8] & (0xff << (8 - shift))) |
                   (byte & (0xff >> shift));
        }
        avc_stream_byte(stream, byte);
    }
    return true;
}

static bool avc_picture(const uint32_t *pic, uint32_t sps, unsigned width,
                        unsigned height, bool write)
{
    unsigned stride = pic[0] & 0xffff;
    bool interleave = sps & BIT(19);
    unsigned planes = interleave ? 2 : 3;

    if (width != pic[1] >> 16 || height != (pic[1] & 0xffff) ||
        stride < width || (stride & 1) || extract32(pic[0], 17, 3) ||
        interleave != !!(pic[0] & BIT(16))) {
        return false;
    }
    for (unsigned plane = 0; plane < planes; plane++) {
        bool planar = plane && !interleave;
        unsigned bytes = width >> planar;
        unsigned pitch = stride >> planar;
        unsigned rows = height >> !!plane;

        if (!artinchip_graphics_ram32(pic[2 + plane],
                                   (rows - 1) * pitch + bytes, write)) {
            return false;
        }
    }
    return true;
}

unsigned artinchip_ve_decode_pcm_slice(uint32_t sps, const uint32_t *input,
                                      const uint32_t *pic, unsigned first)
{
    const unsigned samples = 384;
    unsigned mb_width = extract32(sps, 8, 7) + 1;
    unsigned mb_height = extract32(sps, 0, 7) + 1;
    unsigned stride = pic[0] & 0xffff;
    bool interleave = sps & BIT(19);
    unsigned order = !!(sps & BIT(20));
    unsigned shift = input[(AVC_INPUT_OFFSET - AVC_INPUT_VALID) / 4] % 8;
    uint64_t bits = (uint64_t)input[(AVC_INPUT_BITS - AVC_INPUT_VALID) / 4] +
                    shift;
    unsigned limit = mb_width * mb_height - first;
    unsigned cursor = shift;
    unsigned count = 0;
    g_autofree uint8_t *data = NULL;
    g_autoptr(GArray) offsets = NULL;
    MemTxAttrs attrs = { .memory = true };

    if (first >= mb_width * mb_height || bits % 8 ||
        bits > (limit * (samples + 2) + 1) * 8 ||
        !avc_picture(pic, sps, mb_width * 16, mb_height * 16, true)) {
        return 0;
    }
    data = avc_read_input(input, 0);
    if (!data) {
        return 0;
    }
    offsets = g_array_sized_new(false, false, sizeof(unsigned), limit);
    while (bits - cursor > 8) {
        unsigned code = 0;
        unsigned start = ROUND_UP(cursor + 9, 8) / 8;

        if (count == limit || start + samples >= bits / 8) {
            return 0;
        }
        for (unsigned bit = cursor; bit < start * 8; bit++) {
            code = (code << 1) | ((data[bit / 8] >> (7 - bit % 8)) & 1);
        }
        if (code != (26U << (start * 8 - cursor - 9))) {
            return 0;
        }
        g_array_append_val(offsets, start);
        cursor = (start + samples) * 8;
        count++;
    }
    if (bits - cursor != 8 || data[cursor / 8] != 0x80) {
        return 0;
    }

    for (unsigned index = 0; index < count; index++) {
        unsigned mb = first + index;
        unsigned x = mb % mb_width;
        unsigned y = mb / mb_width;
        const uint8_t *block = data + g_array_index(offsets, unsigned, index);

        for (unsigned plane = 0; plane < (interleave ? 2 : 3); plane++) {
            unsigned side = plane ? 8 : 16;
            bool planar = plane && !interleave;
            unsigned pitch = stride >> planar;
            unsigned bytes = side << (plane && interleave);
            hwaddr addr = (hwaddr)pic[2 + plane] +
                          y * side * pitch + x * bytes;

            for (unsigned row = 0; row < side; row++) {
                const uint8_t *src = block + (plane ? 192 + plane * 64 : 0) +
                                     row * side;
                uint8_t uv[16];

                if (plane && interleave) {
                    for (unsigned col = 0; col < side; col++) {
                        uv[col * 2 + order] = src[col];
                        uv[col * 2 + !order] = src[64 + col];
                    }
                    src = uv;
                }
                if (dma_memory_write(&address_space_memory, addr + row * pitch,
                                     src, bytes, attrs) != MEMTX_OK) {
                    return 0;
                }
            }
        }
    }
    return count;
}

static bool avc_reference(AVCStream *stream, const uint32_t *pic, uint32_t sps,
                          unsigned width, unsigned height, unsigned frame_bits,
                          unsigned frame_num)
{
    unsigned stride = pic[0] & 0xffff;
    bool interleave = sps & BIT(19);
    unsigned order = !!(sps & BIT(20));
    MemTxAttrs attrs = { .memory = true };
    g_autofree uint8_t *rows = NULL;
    AVCBits first = avc_slice_header(frame_bits, BIT(8), 26, false, -1,
                                     frame_num, NULL, NULL);
    AVCBits next = { 0 };

    if (!avc_picture(pic, sps, width, height, false)) {
        return false;
    }
    rows = g_try_malloc(24 * width);
    if (!rows) {
        return false;
    }
    avc_ue(&first, 25);
    first.size = ROUND_UP(first.size, 8);
    avc_ue(&next, 25);
    next.size = ROUND_UP(next.size, 8);
    avc_nal(stream, frame_num ? 0x41 : 0x65, &first);

    for (unsigned top = 0; top < height; top += 16) {
        for (unsigned plane = 0; plane < (interleave ? 2 : 3); plane++) {
            unsigned step = plane && !interleave ? 2 : 1;
            unsigned count = plane ? 8 : 16;
            unsigned start = plane == 2 ? 20 : plane == 1 ? 16 : 0;
            hwaddr offset = top * stride / (1U << !!plane) / step;
            hwaddr address = pic[2 + plane] + offset;

            for (unsigned row = 0; row < count; row++) {
                if (dma_memory_read(&address_space_memory,
                                    address + row * stride / step,
                                    rows + start * width + row * width / step,
                                    width / step, attrs) != MEMTX_OK) {
                    return false;
                }
            }
        }
        for (unsigned left = 0; left < width; left += 16) {
            uint8_t macroblock[16 * 16 + 2 * 8 * 8];
            uint8_t *dest = macroblock;

            if (top || left) {
                avc_stream_bytes(stream, next.bytes, next.size / 8);
            }
            for (unsigned plane = 0; plane < 3; plane++) {
                unsigned side = plane ? 8 : 16;
                unsigned start = plane == 2 && !interleave ? 20 :
                                 plane ? 16 : 0;
                unsigned row_width = plane && !interleave ? width / 2 : width;
                const uint8_t *base = rows + start * width;

                for (unsigned row = 0; row < side; row++) {
                    const uint8_t *samples = base + row * row_width;

                    if (plane && interleave) {
                        samples += left + ((plane - 1) ^ order);
                        for (unsigned col = 0; col < side; col++) {
                            *dest++ = samples[col * 2];
                        }
                    } else {
                        memcpy(dest, samples + (left >> !!plane), side);
                        dest += side;
                    }
                }
            }
            avc_stream_bytes(stream, macroblock, sizeof(macroblock));
        }
    }
    avc_stream_byte(stream, 0x80);
    return true;
}

static bool avc_output(const AVFrame *frame, const uint32_t *pic, uint32_t sps)
{
    unsigned width = frame->width;
    unsigned height = frame->height;
    unsigned stride = pic[0] & 0xffff;
    bool interleave = sps & BIT(19);
    unsigned order = !!(sps & BIT(20));
    unsigned planes = interleave ? 2 : 3;
    MemTxAttrs attrs = { .memory = true };
    uint8_t row[AVC_MAX_DIM];

    if (frame->format != AV_PIX_FMT_YUV420P || !width || !height ||
        width > AVC_MAX_DIM || height > AVC_MAX_DIM ||
        !avc_picture(pic, sps, width, height, true)) {
        return false;
    }
    for (unsigned plane = 0; plane < planes; plane++) {
        bool planar = plane && !interleave;
        unsigned bytes = width >> planar;
        unsigned pitch = stride >> planar;
        unsigned rows = height >> !!plane;
        hwaddr address = pic[2 + plane];

        for (unsigned index = 0; index < rows; index++) {
            const uint8_t *data = frame->data[plane] +
                                  index * frame->linesize[plane];

            if (plane && interleave) {
                const uint8_t *other = frame->data[2] +
                                       index * frame->linesize[2];

                for (unsigned col = 0; col < width / 2; col++) {
                    row[2 * col + order] = data[col];
                    row[2 * col + !order] = other[col];
                }
                data = row;
            }
            if (dma_memory_write(&address_space_memory, address + index * pitch,
                                 data, bytes, attrs) != MEMTX_OK) {
                return false;
            }
        }
    }
    return true;
}

static int avc_send(AVCodecContext *ctx, AVPacket *packet,
                    const GByteArray *data)
{
    int ret = av_new_packet(packet, data->len);

    if (ret >= 0) {
        memcpy(packet->data, data->data, data->len);
        ret = avcodec_send_packet(ctx, packet);
        av_packet_unref(packet);
    }
    return ret;
}

static bool avc_decode_packet(const GByteArray *data, const GPtrArray *seeds,
                              const uint32_t *pic, uint32_t sps)
{
    const AVCodec *codec = avcodec_find_decoder_by_name("h264");
    AVCodecContext *ctx = NULL;
    AVPacket *packet = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    bool ok = false;
    int ret;

    if (codec) {
        ctx = avcodec_alloc_context3(codec);
    }
    if (!ctx || !packet || !frame) {
        goto out;
    }
    ctx->thread_count = 1;
    ctx->max_pixels = AVC_MAX_DIM * AVC_MAX_DIM;
    ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;
    ctx->err_recognition = AV_EF_EXPLODE | AV_EF_BITSTREAM | AV_EF_BUFFER;
    ctx->log_level_offset = AV_LOG_DEBUG;
    if (avcodec_open2(ctx, codec, NULL) < 0) {
        goto out;
    }
    for (unsigned index = 0; seeds && index < seeds->len; index++) {
        const GByteArray *seed = seeds->pdata[index];

        if (avc_send(ctx, packet, seed) < 0 ||
            avcodec_receive_frame(ctx, frame) < 0 ||
            frame->decode_error_flags ||
            (frame->flags & AV_FRAME_FLAG_CORRUPT)) {
            goto out;
        }
        av_frame_unref(frame);
    }
    if (avc_send(ctx, packet, data) < 0) {
        goto out;
    }
    ret = avcodec_receive_frame(ctx, frame);
    if (ret == AVERROR(EAGAIN) && avcodec_send_packet(ctx, NULL) >= 0) {
        ret = avcodec_receive_frame(ctx, frame);
    }
    if (ret < 0 || frame->decode_error_flags ||
        (frame->flags & AV_FRAME_FLAG_CORRUPT)) {
        goto out;
    }
    ok = avc_output(frame, pic, sps);
out:
    av_frame_free(&frame);
    av_packet_free(&packet);
    avcodec_free_context(&ctx);
    return ok;
}

unsigned artinchip_ve_decode_avc(const ArtInChipVEAVC *avc,
                                const uint32_t *input, uint32_t control,
                                const uint32_t *pic)
{
    uint32_t sps = avc->params[0];
    uint32_t pps = avc->params[(AVC_PPS - AVC_SPS) / 4];
    uint32_t header = avc->params[(AVC_SLICE - AVC_SPS) / 4];
    uint32_t deblock = avc->params[(AVC_DEBLOCK - AVC_SPS) / 4];
    uint32_t qp = avc->params[(AVC_QP - AVC_SPS) / 4];
    uint32_t config = avc->output_config;
    unsigned scaling_count = pps & BIT(0) ? sizeof(avc->scaling) : 6 * 16;
    unsigned type = extract32(header, 8, 4);
    bool predicted = type == 0;
    unsigned width = (extract32(sps, 8, 7) + 1) * 16;
    unsigned height = (extract32(sps, 0, 7) + 1) * 16;
    unsigned shift = input[(AVC_INPUT_OFFSET - AVC_INPUT_VALID) / 4] % 8;
    bool cabac = pps & BIT(5);
    int cabac_init = cabac && predicted ? extract32(header, 0, 2) : -1;
    unsigned frame_bits = 4;
    AVCReferences refs = { 0 };
    AVCBits slice;
    AVCWeights weight_table = { 0 };
    const AVCWeights *weights = NULL;
    const uint8_t *scaling = NULL;
    g_autoptr(GByteArray) data = NULL;
    g_autoptr(GPtrArray) seeds = NULL;
    AVCStream stream;

    if ((input[0] & AVC_FIRST_LAST) != AVC_FIRST_LAST ||
        !(sps & BIT(31)) || !(sps & BIT(18)) || extract32(sps, 21, 2) != 1 ||
        !(header & BIT(5)) || extract32(header, 3, 2) || (header >> 16) ||
        (!predicted && type != 2) || extract32(deblock, 8, 2) > 2 ||
        abs(sextract32(deblock, 0, 4)) > 6 ||
        abs(sextract32(deblock, 4, 4)) > 6 ||
        cabac_init > 2 || (qp & 63) > 51 || abs(sextract32(qp, 8, 6)) > 12 ||
        abs(sextract32(qp, 16, 6)) > 12 || (cabac && shift) ||
        config != (BIT(8) | (extract32(sps, 19, 2) << 2)) ||
        avc->output_frame >= VE_PIC_WORDS / 5) {
        qemu_log_mask(LOG_UNIMP, "artinchip-ve: unsupported AVC slice\n");
        return 0;
    }
    if (predicted) {
        refs.count = 1 + (deblock & BIT(12) ? extract32(deblock, 24, 5) :
                                             extract32(pps, 16, 5));

        if (refs.count > AVC_MAX_REFS) {
            qemu_log_mask(LOG_UNIMP,
                          "artinchip-ve: too many AVC reference entries\n");
            return 0;
        }
        for (unsigned index = 0; index < refs.count; index++) {
            uint32_t entry = index ? avc->ref_entries[index - 1] :
                                     avc->list0_head;
            unsigned slot = extract32(entry, 1, 5);
            unsigned unique = 0;

            if (!(entry & BIT(31)) || (entry & BIT(0)) ||
                slot >= VE_PIC_WORDS / 5 || slot == avc->output_frame) {
                qemu_log_mask(LOG_GUEST_ERROR,
                              "artinchip-ve: invalid AVC reference entry\n");
                return 0;
            }
            while (unique < refs.unique && refs.slots[unique] != slot) {
                unique++;
            }
            refs.indices[index] = unique;
            if (unique == refs.unique) {
                refs.slots[refs.unique++] = slot;
            }
        }
        if (refs.unique * width * height * 3 / 2 > AVC_MAX_SEED_BYTES) {
            qemu_log_mask(LOG_UNIMP,
                          "artinchip-ve: too many AVC reference samples\n");
            return 0;
        }
        if (refs.unique == AVC_MAX_REFS) {
            frame_bits++;
        }
        if (pps & BIT(4)) {
            if (!avc_get_weights(avc, &weight_table, refs.count)) {
                return 0;
            }
            weights = &weight_table;
        }
    }
    for (unsigned index = 0; index < scaling_count; index++) {
        if (!avc->scaling[index]) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "artinchip-ve: zero AVC scaling coefficient\n");
            return 0;
        }
        if (avc->scaling[index] != 16) {
            scaling = avc->scaling;
        }
    }
    slice = avc_slice_header(frame_bits, deblock, qp & 63, predicted,
                             cabac_init, refs.unique, weights, &refs);
    if (cabac) {
        while (slice.size % 8) {
            avc_bits(&slice, 1, 1);
        }
    } else {
        for (unsigned extra = 0; slice.size % 8 != shift && extra < 8;
             extra++) {
            slice = avc_slice_header(++frame_bits, deblock, qp & 63, predicted,
                                     -1, refs.unique, weights, &refs);
        }
        if (slice.size % 8 != shift) {
            return 0;
        }
    }

    data = g_byte_array_new();
    stream = (AVCStream) { .data = data };
    if (!predicted) {
        avc_parameter_sets(&stream, width, height, frame_bits, sps, pps, qp,
                           &refs, scaling);
    } else if (cabac) {
        avc_picture_params(&stream, 1, pps, qp, refs.count, scaling);
    }
    if (!avc_payload(&stream, &slice, input, control, predicted)) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "artinchip-ve: invalid AVC slice payload\n");
        return 0;
    }
    if (predicted) {
        seeds = g_ptr_array_new_with_free_func(
            (GDestroyNotify)g_byte_array_unref);
        for (unsigned frame_num = 0; frame_num < refs.unique; frame_num++) {
            unsigned slot = refs.slots[refs.unique - 1 - frame_num];
            AVCStream reference = { .data = g_byte_array_new() };

            g_ptr_array_add(seeds, reference.data);
            if (!frame_num) {
                avc_parameter_sets(&reference, width, height, frame_bits, sps,
                                   pps & ~BIT(5), qp, &refs, scaling);
            }
            if (!avc_reference(&reference, &pic[slot * 5], sps, width, height,
                               frame_bits, frame_num)) {
                return 0;
            }
        }
    }
    if (!avc_decode_packet(data, seeds, &pic[avc->output_frame * 5], sps)) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "artinchip-ve: AVC slice decode failed\n");
        return 0;
    }
    return (width / 16) * (height / 16);
}

/* SPDX-License-Identifier: GPL-2.0-or-later */
