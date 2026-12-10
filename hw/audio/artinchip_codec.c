/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/audio.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "hw/audio/artinchip_codec.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "migration/vmstate.h"

#define CODEC_DMIC_IF       0x00
#define CODEC_DMIC_SHIFT    BIT(15)
#define CODEC_TX_IF         0x24
#define CODEC_DMIC_FIFO     0x30
#define CODEC_TX_FIFO       0x34
#define CODEC_TX_UNDERRUN_ZERO BIT(2)
#define CODEC_FIFO_ENABLE   0x38
#define CODEC_FIFO_STATUS   0x3c
#define CODEC_TX_IRQ_SHIFT  20
#define CODEC_TX_EMPTY      BIT(24)
#define CODEC_TX_OVERFLOW   BIT(25)
#define CODEC_TX_UNDERFLOW  BIT(26)
#define CODEC_TX_IRQ_MASK   (CODEC_TX_EMPTY | CODEC_TX_OVERFLOW | \
                             CODEC_TX_UNDERFLOW)
#define CODEC_DMIC_COUNT    0x44
#define CODEC_TX_COUNT      0x4c
#define CODEC_GLOBAL        0x60
#define CODEC_GLOBAL_RESET  BIT(2)
#define CODEC_GLOBAL_TX     BIT(1)
#define CODEC_GLOBAL_RX     BIT(0)
#define CODEC_ADC_IF        0x70
#define CODEC_ADC_FIFO      0x84
#define CODEC_ADC_ENABLE    0x88
#define CODEC_ADC_STATUS    0x8c
#define CODEC_ADC_COUNT     0x94
#define CODEC_ANALOG_POWER  0xa0
#define CODEC_ANALOG_GAIN   0xa4
#define CODEC_VERSION       0xfc
#define CODEC_FLUSH         BIT(31)
#define CODEC_FIFO_DEPTH    128
#define CODEC_REG_COUNT     (CODEC_ANALOG_GAIN / 4 + 1)

typedef enum CodecChannel {
    CODEC_TX = ARTINCHIP_CODEC_TX_DRQ,
    CODEC_DMIC = ARTINCHIP_CODEC_DMIC_DRQ,
    CODEC_ADC = ARTINCHIP_CODEC_ADC_DRQ,
    CODEC_CHANNELS,
} CodecChannel;

typedef struct CodecFifo {
    uint32_t sample[CODEC_FIFO_DEPTH];
    uint32_t start;
    uint32_t used;
    uint32_t transferred;
} CodecFifo;

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipCodecState, ARTINCHIP_CODEC)

typedef struct CodecInput {
    ArtInChipCodecState *codec;
    CodecChannel channel;
    SWVoiceIn *voice;
    unsigned rate;
    unsigned channels;
} CodecInput;

struct ArtInChipCodecState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *bus_clock;
    Clock *module_clock;
    AudioBackend *audio_be;
    SWVoiceOut *output;
    unsigned rate;
    unsigned channels;
    uint32_t last_tx_frame;
    CodecInput input[2];
    qemu_irq irq;
    qemu_irq request[CODEC_CHANNELS];
    uint32_t regs[CODEC_REG_COUNT];
    CodecFifo fifo[CODEC_CHANNELS];
    bool v11;
    bool tx_fifo_irq;
    bool realized;
};

static unsigned codec_rate(uint32_t control)
{
    static const unsigned rate[][8] = {
        { 48000, 32000, 24000, 16000, 12000, 8000 },
        { 44100,     0, 22050,     0, 11025,    0 },
    };

    return rate[control & 1][extract32(control, 1, 3)];
}

static bool codec_enabled(const ArtInChipCodecState *s, CodecChannel channel)
{
    static const unsigned fifo_regs[] = { CODEC_TX_FIFO, CODEC_DMIC_FIFO,
                                          CODEC_ADC_FIFO };
    unsigned gate = channel == CODEC_TX ? CODEC_GLOBAL_TX : CODEC_GLOBAL_RX;

    return clock_is_enabled(s->bus_clock) &&
           clock_is_enabled(s->module_clock) &&
           (s->regs[CODEC_GLOBAL / 4] & gate) &&
           (s->regs[fifo_regs[channel] / 4] & 3);
}

static bool codec_dmic_packed(const ArtInChipCodecState *s)
{
    return (s->regs[CODEC_DMIC_IF / 4] & CODEC_DMIC_SHIFT) &&
           (s->regs[CODEC_DMIC_FIFO / 4] & 3) == 3;
}

static bool codec_tx_has_space(const ArtInChipCodecState *s)
{
    unsigned threshold = extract32(s->regs[CODEC_TX_FIFO / 4], 8, 8);

    return CODEC_FIFO_DEPTH - s->fifo[CODEC_TX].used > threshold;
}

static void codec_update_tx_status(ArtInChipCodecState *s, bool had_space)
{
    if (s->tx_fifo_irq && !had_space && codec_tx_has_space(s)) {
        s->regs[CODEC_FIFO_STATUS / 4] |= CODEC_TX_EMPTY;
    }
}

static void codec_update_requests(ArtInChipCodecState *s)
{
    uint32_t enable = s->regs[CODEC_FIFO_ENABLE / 4];
    uint32_t status = s->regs[CODEC_FIFO_STATUS / 4];

    qemu_set_irq(s->irq, s->tx_fifo_irq && clock_is_enabled(s->bus_clock) &&
                 (status & CODEC_TX_IRQ_MASK & (enable << CODEC_TX_IRQ_SHIFT)));
    qemu_set_irq(s->request[CODEC_TX], codec_enabled(s, CODEC_TX) &&
                 (enable & BIT(7)) &&
                 (s->tx_fifo_irq ? codec_tx_has_space(s) :
                                  s->fifo[CODEC_TX].used < CODEC_FIFO_DEPTH));
    qemu_set_irq(s->request[CODEC_DMIC], codec_enabled(s, CODEC_DMIC) &&
                 (s->regs[CODEC_FIFO_ENABLE / 4] & BIT(3)) &&
                 s->fifo[CODEC_DMIC].used >= (codec_dmic_packed(s) ? 2 : 1));
    qemu_set_irq(s->request[CODEC_ADC], !s->v11 &&
                 codec_enabled(s, CODEC_ADC) &&
                 (s->regs[CODEC_ADC_ENABLE / 4] & BIT(3)) &&
                 s->fifo[CODEC_ADC].used);
}

static void codec_push(CodecFifo *fifo, uint32_t sample)
{
    if (fifo->used < CODEC_FIFO_DEPTH) {
        fifo->sample[(fifo->start + fifo->used++) % CODEC_FIFO_DEPTH] = sample;
    }
}

static void codec_pop(CodecFifo *fifo, unsigned count, bool account)
{
    fifo->start = (fifo->start + count) % CODEC_FIFO_DEPTH;
    fifo->used -= count;
    if (account) {
        fifo->transferred += count;
    }
}

static void codec_playback_underrun(ArtInChipCodecState *s, unsigned frames)
{
    uint16_t samples[CODEC_FIFO_DEPTH * 2];
    uint32_t frame = (s->regs[CODEC_TX_FIFO / 4] & CODEC_TX_UNDERRUN_ZERO)
                     ? 0 : s->last_tx_frame;
    unsigned frame_bytes = s->channels * sizeof(samples[0]);
    unsigned chunk = MIN(frames, CODEC_FIFO_DEPTH);

    for (unsigned index = 0; index < chunk; index++) {
        samples[index * s->channels] = frame;
        if (s->channels == 2) {
            samples[index * 2 + 1] = frame >> 16;
        }
    }
    while (frames) {
        chunk = MIN(frames, CODEC_FIFO_DEPTH);
        if (audio_be_write(s->audio_be, s->output, samples,
                           chunk * frame_bytes) < chunk * frame_bytes) {
            break;
        }
        frames -= chunk;
    }
}

static void codec_playback(void *opaque, int available)
{
    ArtInChipCodecState *s = opaque;
    CodecFifo *fifo = &s->fifo[CODEC_TX];
    uint16_t samples[CODEC_FIFO_DEPTH * 2];
    unsigned frame_bytes = s->channels * sizeof(samples[0]);
    unsigned frames = available / frame_bytes;
    unsigned count = MIN(fifo->used, frames);
    bool had_space = codec_tx_has_space(s);
    unsigned written;

    if (s->tx_fifo_irq && count < frames) {
        s->regs[CODEC_FIFO_STATUS / 4] |= CODEC_TX_UNDERFLOW;
    }
    for (unsigned index = 0; index < count; index++) {
        uint32_t frame = fifo->sample[(fifo->start + index) % CODEC_FIFO_DEPTH];

        samples[index * s->channels] = frame;
        if (s->channels == 2) {
            samples[index * 2 + 1] = frame >> 16;
        }
    }
    written = audio_be_write(s->audio_be, s->output, samples,
                             count * frame_bytes) / frame_bytes;
    if (s->tx_fifo_irq && written) {
        s->last_tx_frame =
            fifo->sample[(fifo->start + written - 1) % CODEC_FIFO_DEPTH];
    }
    codec_pop(fifo, written, !s->tx_fifo_irq);
    if (s->tx_fifo_irq && written == count && count < frames) {
        codec_playback_underrun(s, frames - count);
    }
    codec_update_tx_status(s, had_space);
    codec_update_requests(s);
}

static void codec_capture(void *opaque, int available)
{
    CodecInput *input = opaque;
    ArtInChipCodecState *s = input->codec;
    CodecFifo *fifo = &s->fifo[input->channel];
    uint32_t samples[CODEC_FIFO_DEPTH];
    unsigned count = MIN(CODEC_FIFO_DEPTH - fifo->used,
                         available / sizeof(uint32_t));
    size_t received;

    count -= count % input->channels;
    received = audio_be_read(s->audio_be, input->voice, samples,
                             count * sizeof(uint32_t));
    for (unsigned index = 0; index < received / sizeof(uint32_t); index++) {
        codec_push(fifo, samples[index]);
    }
    codec_update_requests(s);
}

static void codec_update_audio(void *opaque, ClockEvent event)
{
    ArtInChipCodecState *s = opaque;
    unsigned rate = codec_rate(s->regs[CODEC_TX_IF / 4]);
    unsigned channels = ctpop32(s->regs[CODEC_TX_FIFO / 4] & 3);
    bool tx = codec_enabled(s, CODEC_TX) &&
              (s->regs[CODEC_TX_IF / 4] & BIT(4)) && rate;

    if (!s->realized) {
        return;
    }
    if (tx && (!s->output || rate != s->rate || channels != s->channels)) {
        struct audsettings settings = { rate, channels, AUDIO_FORMAT_S16,
                                         HOST_BIG_ENDIAN };

        s->rate = rate;
        s->channels = channels;
        s->output = audio_be_open_out(s->audio_be, s->output, "codec.out",
                                      s, codec_playback, &settings);
    }
    if (s->output) {
        audio_be_set_active_out(s->audio_be, s->output, tx);
    }
    for (unsigned index = 0; index < (s->v11 ? 1 : 2); index++) {
        CodecInput *input = &s->input[index];
        bool dmic = input->channel == CODEC_DMIC;
        unsigned control = s->regs[(dmic ? CODEC_DMIC_IF : CODEC_ADC_IF) / 4];
        unsigned enable = dmic ? BIT(4) : BIT(6);
        bool rx;

        rate = codec_rate(control);
        channels = dmic ? ctpop32(s->regs[CODEC_DMIC_FIFO / 4] & 3) : 1;
        rx = codec_enabled(s, input->channel) && (control & enable) && rate;
        if (rx && (!input->voice || rate != input->rate ||
                   channels != input->channels)) {
            struct audsettings settings = { rate, channels, AUDIO_FORMAT_S32,
                                             HOST_BIG_ENDIAN };

            input->rate = rate;
            input->channels = channels;
            input->voice = audio_be_open_in(s->audio_be, input->voice,
                                            dmic ? "codec.dmic" : "codec.adc",
                                            input, codec_capture, &settings);
        }
        if (input->voice) {
            audio_be_set_active_in(s->audio_be, input->voice, rx);
        }
    }
    codec_update_requests(s);
}

static bool codec_uses_fifo(hwaddr offset, bool write)
{
    return write ? offset == ARTINCHIP_CODEC_TX_DATA :
                   offset == ARTINCHIP_CODEC_DMIC_DATA ||
                   offset == ARTINCHIP_CODEC_ADC_DATA;
}

static bool codec_accepts(void *opaque, hwaddr offset, unsigned size,
                           bool write, MemTxAttrs attrs)
{
    return !(offset & 3) && (size == 4 ||
           (size == 2 && codec_uses_fifo(offset, write)));
}

static bool codec_rw_register(hwaddr offset)
{
    switch (offset) {
    case 0x00 ... CODEC_FIFO_ENABLE:
    case 0x58 ... CODEC_GLOBAL:
    case CODEC_ADC_IF ... 0x74:
    case 0x80 ... CODEC_ADC_ENABLE:
    case CODEC_ANALOG_POWER ... CODEC_ANALOG_GAIN:
        return true;
    default:
        return false;
    }
}

static uint64_t codec_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipCodecState *s = opaque;

    if (!clock_is_enabled(s->bus_clock) ||
        (s->v11 && offset >= CODEC_ADC_IF && offset <= CODEC_ANALOG_GAIN)) {
        return 0;
    }
    switch (offset) {
    case CODEC_FIFO_STATUS:
        return s->regs[CODEC_FIFO_STATUS / 4] |
               ((CODEC_FIFO_DEPTH - s->fifo[CODEC_TX].used) << 16) |
               s->fifo[CODEC_DMIC].used;
    case CODEC_ADC_STATUS:
        return s->fifo[CODEC_ADC].used;
    case CODEC_DMIC_COUNT:
        return s->fifo[CODEC_DMIC].transferred;
    case CODEC_TX_COUNT:
        return s->fifo[CODEC_TX].transferred;
    case CODEC_ADC_COUNT:
        return s->fifo[CODEC_ADC].transferred;
    case ARTINCHIP_CODEC_DMIC_DATA:
    case ARTINCHIP_CODEC_ADC_DATA: {
        bool dmic = offset == ARTINCHIP_CODEC_DMIC_DATA;
        CodecFifo *fifo = &s->fifo[dmic ? CODEC_DMIC : CODEC_ADC];
        bool packed = dmic && size == 4 && codec_dmic_packed(s);
        unsigned count = packed ? 2 : 1;
        uint32_t sample;

        if (fifo->used < count) {
            return 0;
        }
        sample = fifo->sample[fifo->start];
        if (packed) {
            uint32_t right = fifo->sample[(fifo->start + 1) % CODEC_FIFO_DEPTH];

            sample = (sample >> 16) | (right & 0xffff0000);
        }
        codec_pop(fifo, count, true);
        codec_update_requests(s);
        return size == 2 ? sample >> 16 : sample;
    }
    case CODEC_VERSION:
        return s->v11 ? 0x101 : 0x100;
    default:
        if (codec_rw_register(offset)) {
            return s->regs[offset / 4];
        }
        qemu_log_mask(LOG_UNIMP, "artinchip-codec: read 0x%" HWADDR_PRIx "\n",
                      offset);
        return 0;
    }
}

static void codec_write(void *opaque, hwaddr offset, uint64_t value,
                        unsigned size)
{
    ArtInChipCodecState *s = opaque;
    bool had_space = codec_tx_has_space(s);

    if (!clock_is_enabled(s->bus_clock) ||
        (s->v11 && offset >= CODEC_ADC_IF && offset <= CODEC_ANALOG_GAIN)) {
        return;
    }
    switch (offset) {
    case ARTINCHIP_CODEC_TX_DATA:
        if (s->regs[CODEC_TX_FIFO / 4] & 3) {
            if (s->tx_fifo_irq && s->fifo[CODEC_TX].used == CODEC_FIFO_DEPTH) {
                s->regs[CODEC_FIFO_STATUS / 4] |= CODEC_TX_OVERFLOW;
            } else {
                codec_push(&s->fifo[CODEC_TX], value);
                if (s->tx_fifo_irq) {
                    s->fifo[CODEC_TX].transferred++;
                }
            }
            codec_update_requests(s);
        }
        return;
    case CODEC_TX_COUNT:
        if (s->tx_fifo_irq) {
            s->fifo[CODEC_TX].transferred = value;
        }
        return;
    case CODEC_FIFO_STATUS:
        if (s->tx_fifo_irq) {
            s->regs[CODEC_FIFO_STATUS / 4] &= ~(value & CODEC_TX_IRQ_MASK);
            codec_update_requests(s);
        }
        return;
    case CODEC_GLOBAL:
        if (value & CODEC_GLOBAL_RESET) {
            device_cold_reset(DEVICE(s));
        }
        value &= CODEC_GLOBAL_TX | CODEC_GLOBAL_RX;
        break;
    case CODEC_TX_FIFO:
    case CODEC_DMIC_FIFO:
    case CODEC_ADC_FIFO:
        if (value & CODEC_FLUSH) {
            CodecChannel channel = CODEC_ADC;

            if (offset == CODEC_TX_FIFO) {
                channel = CODEC_TX;
            } else if (offset == CODEC_DMIC_FIFO) {
                channel = CODEC_DMIC;
            }

            s->fifo[channel].used = 0;
            s->fifo[channel].start = 0;
        }
        value &= ~CODEC_FLUSH;
        break;
    default:
        if (!codec_rw_register(offset)) {
            qemu_log_mask(LOG_UNIMP,
                          "artinchip-codec: write 0x%" HWADDR_PRIx "\n", offset);
            return;
        }
        break;
    }
    s->regs[offset / 4] = value;
    codec_update_tx_status(s, had_space);
    codec_update_audio(s, ClockUpdate);
}

static const MemoryRegionOps codec_ops = {
    .read = codec_read,
    .write = codec_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 2,
    .valid.max_access_size = 4,
    .valid.accepts = codec_accepts,
    .impl.min_access_size = 2,
    .impl.max_access_size = 4,
};

static void codec_reset_in(void *opaque, int index, int level)
{
    if (level) {
        device_cold_reset(opaque);
    }
}

static void codec_init(Object *obj)
{
    ArtInChipCodecState *s = ARTINCHIP_CODEC(obj);

    s->input[0].codec = s;
    s->input[0].channel = CODEC_DMIC;
    s->input[1].codec = s;
    s->input[1].channel = CODEC_ADC;
    s->bus_clock = qdev_init_clock_in(DEVICE(s), "bus-clock",
                                      codec_update_audio, s, ClockUpdate);
    s->module_clock = qdev_init_clock_in(DEVICE(s), "module-clock",
                                         codec_update_audio, s, ClockUpdate);
    qdev_init_gpio_in_named(DEVICE(s), codec_reset_in, "reset", 1);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
    qdev_init_gpio_out_named(DEVICE(s), s->request, "dma-request",
                            CODEC_CHANNELS);
    memory_region_init_io(&s->mmio, obj, &codec_ops, s, TYPE_ARTINCHIP_CODEC,
                          0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
}

static void codec_realize(DeviceState *dev, Error **errp)
{
    ArtInChipCodecState *s = ARTINCHIP_CODEC(dev);

    if (!audio_be_check(&s->audio_be, NULL)) {
        Audiodev *silent = g_new0(Audiodev, 1);

        silent->id = g_strdup("#default");
        silent->driver = AUDIODEV_DRIVER_NONE;
        audio_add_default_audiodev(silent, &error_abort);
        if (!audio_be_check(&s->audio_be, errp)) {
            return;
        }
    }
    s->realized = true;
}

static void codec_unrealize(DeviceState *dev)
{
    ArtInChipCodecState *s = ARTINCHIP_CODEC(dev);

    s->realized = false;
    if (s->output) {
        audio_be_close_out(s->audio_be, s->output);
        s->output = NULL;
    }
    for (unsigned index = 0; index < ARRAY_SIZE(s->input); index++) {
        if (s->input[index].voice) {
            audio_be_close_in(s->audio_be, s->input[index].voice);
            s->input[index].voice = NULL;
        }
    }
}

static void codec_reset(Object *obj, ResetType type)
{
    ArtInChipCodecState *s = ARTINCHIP_CODEC(obj);

    memset(s->fifo, 0, sizeof(s->fifo));
    memset(s->regs, 0, sizeof(s->regs));
    s->last_tx_frame = 0;
    s->regs[0x08 / 4] = s->regs[0x0c / 4] = 0xffaa45;
    s->regs[0x10 / 4] = s->regs[0x14 / 4] = 0xffd522;
    s->regs[0x18 / 4] = s->regs[0x20 / 4] = 0xa0a00000;
    s->regs[CODEC_TX_IF / 4] = 0x300;
    s->regs[0x28 / 4] = 0x01101100;
    s->regs[0x2c / 4] = 0x00130700;
    s->regs[CODEC_DMIC_FIFO / 4] = s->regs[CODEC_TX_FIFO / 4] = 0x4000;
    if (s->tx_fifo_irq) {
        s->regs[CODEC_FIFO_STATUS / 4] = CODEC_TX_EMPTY;
    }
    s->regs[0x58 / 4] = 0x804000;
    s->regs[0x5c / 4] = 0x7fff7fff;
    if (!s->v11) {
        s->regs[0x80 / 4] = 0xa00000;
        s->regs[CODEC_ADC_FIFO / 4] = 0x4000;
    }
    codec_update_audio(s, ClockUpdate);
}

static int codec_post_load(void *opaque, int version_id)
{
    ArtInChipCodecState *s = opaque;

    for (unsigned index = 0; index < CODEC_CHANNELS; index++) {
        if (s->fifo[index].start >= CODEC_FIFO_DEPTH ||
            s->fifo[index].used > CODEC_FIFO_DEPTH) {
            return -EINVAL;
        }
    }
    if (version_id == 1 && (s->regs[CODEC_TX_FIFO / 4] & 3) != 3) {
        CodecFifo *fifo = &s->fifo[CODEC_TX];

        for (unsigned index = 0; index < fifo->used; index++) {
            fifo->sample[(fifo->start + index) % CODEC_FIFO_DEPTH] >>= 16;
        }
    }
    codec_update_audio(s, ClockUpdate);
    return 0;
}

static const VMStateDescription codec_fifo_vmstate = {
    .name = "artinchip-codec-fifo",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(sample, CodecFifo, CODEC_FIFO_DEPTH),
        VMSTATE_UINT32(start, CodecFifo),
        VMSTATE_UINT32(used, CodecFifo),
        VMSTATE_UINT32(transferred, CodecFifo),
        VMSTATE_END_OF_LIST()
    },
};

static int codec_pre_load(void *opaque)
{
    ArtInChipCodecState *s = opaque;

    s->last_tx_frame = 0;
    return 0;
}

static bool codec_last_tx_frame_needed(void *opaque)
{
    ArtInChipCodecState *s = opaque;

    return s->tx_fifo_irq && s->last_tx_frame;
}

static const VMStateDescription codec_last_tx_frame_vmstate = {
    .name = TYPE_ARTINCHIP_CODEC "/last-tx-frame",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = codec_last_tx_frame_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(last_tx_frame, ArtInChipCodecState),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription codec_vmstate = {
    .name = TYPE_ARTINCHIP_CODEC,
    .version_id = 2,
    .minimum_version_id = 1,
    .pre_load = codec_pre_load,
    .post_load = codec_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, ArtInChipCodecState, CODEC_REG_COUNT),
        VMSTATE_STRUCT_ARRAY(fifo, ArtInChipCodecState, CODEC_CHANNELS, 1,
                             codec_fifo_vmstate, CodecFifo),
        VMSTATE_CLOCK(bus_clock, ArtInChipCodecState),
        VMSTATE_CLOCK(module_clock, ArtInChipCodecState),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &codec_last_tx_frame_vmstate,
        NULL
    },
};

static const Property codec_properties[] = {
    DEFINE_PROP_BOOL("v11", ArtInChipCodecState, v11, false),
    DEFINE_PROP_BOOL("tx-fifo-irq", ArtInChipCodecState, tx_fifo_irq, false),
    DEFINE_AUDIO_PROPERTIES(ArtInChipCodecState, audio_be),
};

static void codec_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = codec_realize;
    dc->unrealize = codec_unrealize;
    dc->user_creatable = false;
    dc->vmsd = &codec_vmstate;
    RESETTABLE_CLASS(klass)->phases.hold = codec_reset;
    device_class_set_props(dc, codec_properties);
}

static const TypeInfo codec_types[] = {
    {
        .name = TYPE_ARTINCHIP_CODEC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipCodecState),
        .instance_init = codec_init,
        .class_init = codec_class_init,
    },
};

DEFINE_TYPES(codec_types)
