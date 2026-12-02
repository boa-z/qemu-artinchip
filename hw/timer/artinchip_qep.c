/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/timer/artinchip_qep.h"
#include "migration/vmstate.h"
#include "qapi/error.h"

enum {
    QEP_POSITION = 0x00,
    QEP_START = 0x04,
    QEP_END = 0x08,
    QEP_COMPARE = 0x0c,
    QEP_INDEX_CAPTURE = 0x10,
    QEP_STROBE_CAPTURE = 0x14,
    QEP_DECODER = 0x2c,
    QEP_POSITION_CTRL = 0x30,
    QEP_CAPTURE_CTRL = 0x34,
    QEP_COMPARE_CTRL = 0x38,
    QEP_IRQ_EN = 0x3c,
    QEP_IRQ_FLAGS = 0x40,
    QEP_IRQ_CLEAR = 0x44,
    QEP_IRQ_FORCE = 0x48,
    QEP_STATUS = 0x4c,
    QEP_CAPTURE_TIMER = 0x50,
    QEP_CAPTURE_DELTA = 0x54,
    QEP_CAPTURE_TIMER_LATCH = 0x58,
    QEP_CAPTURE_DELTA_LATCH = 0x5c,
    QEP_INPUT_CTRL = 0x68,
    QEP_INPUT_SOURCE = 0x8c,
    QEP_VERSION = 0xfc,
    QEP_STRIDE = 0x100,
};

enum {
    QEP_IRQ_SUMMARY = BIT(0),
    QEP_IRQ_POSITION_ERROR = BIT(1),
    QEP_IRQ_PHASE_ERROR = BIT(2),
    QEP_IRQ_DIRECTION = BIT(3),
    QEP_IRQ_UNDERFLOW = BIT(5),
    QEP_IRQ_OVERFLOW = BIT(6),
    QEP_IRQ_COMPARE_READY = BIT(7),
    QEP_IRQ_COMPARE = BIT(8),
    QEP_IRQ_STROBE = BIT(9),
    QEP_IRQ_INDEX = BIT(10),
    QEP_IRQ_CW_ERROR = BIT(12),
    QEP_IRQ_MASK = 0x1ffe,
    QEP_STATUS_POSITION_ERROR = BIT(0),
    QEP_STATUS_FIRST_INDEX = BIT(1),
    QEP_STATUS_CAPTURE_DIRECTION = BIT(2),
    QEP_STATUS_CAPTURE_OVERFLOW = BIT(3),
    QEP_STATUS_INDEX_DIRECTION = BIT(4),
    QEP_STATUS_DIRECTION = BIT(5),
    QEP_STATUS_FIRST_DIRECTION = BIT(6),
    QEP_STATUS_UNIT_DISTANCE = BIT(7),
    QEP_COUNT_ENABLE = BIT(3),
    QEP_CAPTURE_LATCH_ON_TIMEOUT = BIT(2),
    QEP_SW_INIT = BIT(7),
    QEP_CAPTURE_ENABLE = BIT(15),
    QEP_COMPARE_ENABLE = BIT(12),
    QEP_COMPARE_LOAD_POINT = BIT(14),
    QEP_COMPARE_SHADOW = BIT(15),
    QEP_INPUT_ENABLE = BIT(0),
    QEP_DOUBLE_EDGE = BIT(11),
    QEP_SWAP_AB = BIT(10),
    QEP_INDEX_GATE = BIT(9),
};

#define QEP_GLOBAL_IRQ 0x10
#define QEP_GLOBAL_CLOCK 0x28
#define QEP_GLOBAL_RESET 0x38
#define QEP_MAX_CHANNELS 10
#define QEP_REGS (QEP_INPUT_CTRL / 4 + 1)

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipQEPState, ARTINCHIP_QEP)

typedef struct QEPChannel {
    uint32_t regs[QEP_REGS];
    uint32_t compare;
    uint32_t capture_ticks;
    uint16_t distance;
    uint8_t pins;
    bool first_index;
    bool delta_direction_error;
    int64_t capture_epoch;
} QEPChannel;

struct ArtInChipQEPState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    MemoryRegion global;
    MemoryRegion global_regs;
    MemoryRegion global_alias[3];
    Clock *clock;
    Clock *bus_clock;
    qemu_irq irq[2];
    uint16_t enabled;
    uint16_t released;
    uint8_t channels;
    uint8_t layout;
    uint32_t version;
    uint16_t epwm_levels;
    uint32_t input_source[QEP_MAX_CHANNELS];
    QEPChannel channel[QEP_MAX_CHANNELS];
};

static bool qep_bus_enabled(ArtInChipQEPState *s)
{
    return clock_is_enabled(clock_has_source(s->bus_clock) ? s->bus_clock :
                            s->clock);
}

static bool qep_running(ArtInChipQEPState *s, unsigned index)
{
    return clock_is_enabled(s->clock) &&
           (s->enabled & s->released & BIT(index));
}

static uint16_t qep_pending(ArtInChipQEPState *s)
{
    uint16_t pending = 0;

    for (unsigned index = 0; index < s->channels; index++) {
        QEPChannel *ch = &s->channel[index];

        if (qep_running(s, index) && (ch->regs[QEP_IRQ_FLAGS / 4] &
                                      ch->regs[QEP_IRQ_EN / 4])) {
            pending |= BIT(index);
        }
    }
    return pending;
}

static void qep_irq(ArtInChipQEPState *s)
{
    uint16_t pending = qep_pending(s);

    if (s->layout == 12) {
        for (unsigned index = 0; index < s->channels; index++) {
            qemu_set_irq(s->irq[index], !!(pending & BIT(index)));
        }
    } else {
        qemu_set_irq(s->irq[0], !!pending);
    }
}

static uint64_t qep_capture_ticks(ArtInChipQEPState *s, unsigned index,
                                  int64_t now)
{
    QEPChannel *ch = &s->channel[index];
    uint32_t ctrl = ch->regs[QEP_CAPTURE_CTRL / 4];
    unsigned div = extract32(ctrl, 4, 3);

    return ch->capture_ticks +
           ((qep_running(s, index) && (ctrl & QEP_CAPTURE_ENABLE)) ?
            (clock_ns_to_ticks(s->clock, now - ch->capture_epoch) >> div) : 0);
}

static void qep_capture_snapshot(ArtInChipQEPState *s, unsigned index)
{
    QEPChannel *ch = &s->channel[index];
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint64_t ticks = qep_capture_ticks(s, index, now);

    if (ticks > UINT16_MAX) {
        ch->regs[QEP_STATUS / 4] |= QEP_STATUS_CAPTURE_OVERFLOW;
    }
    ch->capture_ticks = ticks & UINT16_MAX;
    ch->capture_epoch = now;
}

static void qep_clock_changed(void *opaque, ClockEvent event)
{
    ArtInChipQEPState *s = opaque;

    if (event == ClockPreUpdate) {
        for (unsigned index = 0; index < s->channels; index++) {
            qep_capture_snapshot(s, index);
        }
    } else {
        qep_irq(s);
    }
}

static void qep_speed_event(ArtInChipQEPState *s, unsigned index,
                            bool changed_direction)
{
    QEPChannel *ch = &s->channel[index];
    uint32_t ctrl = ch->regs[QEP_CAPTURE_CTRL / 4];
    unsigned distance = extract32(ctrl, 0, 4);

    if (!(ctrl & QEP_CAPTURE_ENABLE) || distance > 11) {
        return;
    }
    if (changed_direction) {
        ch->delta_direction_error = true;
        ch->regs[QEP_STATUS / 4] |= QEP_STATUS_CAPTURE_DIRECTION;
    }
    if (++ch->distance < (1U << distance)) {
        return;
    }
    qep_capture_snapshot(s, index);
    ch->regs[QEP_CAPTURE_DELTA / 4] = ch->capture_ticks |
                                     (ch->delta_direction_error ? BIT(16) : 0);
    ch->regs[QEP_STATUS / 4] |= QEP_STATUS_UNIT_DISTANCE;
    ch->capture_ticks = 0;
    ch->distance = 0;
    ch->delta_direction_error = false;
}

static bool qep_direction(QEPChannel *ch, bool forward)
{
    uint32_t status = ch->regs[QEP_STATUS / 4];
    bool direction_changed = forward != !!(status & QEP_STATUS_DIRECTION);

    if (direction_changed) {
        ch->regs[QEP_IRQ_FLAGS / 4] |= QEP_IRQ_DIRECTION;
    }
    ch->regs[QEP_STATUS / 4] = (status & ~QEP_STATUS_DIRECTION) |
                               (forward ? QEP_STATUS_DIRECTION : 0);
    return direction_changed;
}

static void qep_count(QEPChannel *ch, int step)
{
    uint32_t compare_ctrl = ch->regs[QEP_COMPARE_CTRL / 4];
    unsigned mode = extract32(ch->regs[QEP_POSITION_CTRL / 4], 12, 2);
    uint32_t position = ch->regs[QEP_POSITION / 4];
    uint32_t end = ch->regs[QEP_END / 4];
    bool forward = step > 0;
    bool wrap_at_end = mode == 1 || (mode == 2 && ch->first_index);
    bool match;

    if (forward && position >= (wrap_at_end ? end : UINT32_MAX)) {
        position = 0;
        ch->regs[QEP_IRQ_FLAGS / 4] |= QEP_IRQ_OVERFLOW;
    } else if (!forward && position == 0) {
        position = wrap_at_end ? end : UINT32_MAX;
        ch->regs[QEP_IRQ_FLAGS / 4] |= QEP_IRQ_UNDERFLOW;
    } else {
        position += step;
    }
    ch->regs[QEP_POSITION / 4] = position;
    match = (compare_ctrl & QEP_COMPARE_ENABLE) && position == ch->compare;
    if (match) {
        ch->regs[QEP_IRQ_FLAGS / 4] |= QEP_IRQ_COMPARE;
    }
    if ((compare_ctrl & QEP_COMPARE_SHADOW) &&
        ((compare_ctrl & QEP_COMPARE_LOAD_POINT) ? match : position == 0)) {
        ch->compare = ch->regs[QEP_COMPARE / 4];
        ch->regs[QEP_IRQ_FLAGS / 4] |= QEP_IRQ_COMPARE_READY;
    }
}

static bool qep_index_strobe(QEPChannel *ch, uint8_t old, uint8_t value,
                             int step)
{
    uint32_t decoder = ch->regs[QEP_DECODER / 4];
    uint32_t ctrl = ch->regs[QEP_POSITION_CTRL / 4];
    uint32_t input = ch->regs[QEP_INPUT_CTRL / 4];
    bool forward = ch->regs[QEP_STATUS / 4] & QEP_STATUS_DIRECTION;
    bool index = value & BIT(ARTINCHIP_QEP_INPUT_INDEX);
    bool old_index = old & BIT(ARTINCHIP_QEP_INPUT_INDEX);
    bool strobe = value & BIT(ARTINCHIP_QEP_INPUT_STROBE);
    bool strobe_edge = (old ^ value) & BIT(ARTINCHIP_QEP_INPUT_STROBE);
    bool index_edge, marker;
    bool initialized = false;
    unsigned icap = extract32(ctrl, 4, 2);
    unsigned iinit = extract32(ctrl, 8, 2);
    unsigned sinit = extract32(ctrl, 10, 2);
    unsigned reset = extract32(ctrl, 12, 2);

    if (decoder & QEP_INDEX_GATE) {
        old_index &= !!(old & BIT(ARTINCHIP_QEP_INPUT_STROBE));
        index &= strobe;
    }
    index_edge = old_index != index;
    if (input & BIT(2)) {
        marker = index_edge && index == forward;
    } else {
        marker = (step > 0 && index && !(value & 3)) ||
                 (step < 0 && old_index && !(old & 3));
    }
    if (!(input & BIT(8))) {
        if ((icap == 1 && index_edge && index) ||
            (icap == 2 && index_edge && !index) ||
            (icap == 3 && marker)) {
            ch->regs[QEP_INDEX_CAPTURE / 4] = ch->regs[QEP_POSITION / 4];
            ch->regs[QEP_IRQ_FLAGS / 4] |= QEP_IRQ_INDEX;
        }
        if (marker && (reset == 0 || (reset == 2 && !ch->first_index))) {
            uint32_t end = ch->regs[QEP_END / 4];

            if (reset == 0) {
                ch->regs[QEP_STATUS / 4] &= ~(QEP_STATUS_INDEX_DIRECTION |
                                            QEP_STATUS_POSITION_ERROR);
                if (forward) {
                    ch->regs[QEP_STATUS / 4] |= QEP_STATUS_INDEX_DIRECTION;
                    if (ch->regs[QEP_POSITION / 4] != end) {
                        ch->regs[QEP_IRQ_FLAGS / 4] |= QEP_IRQ_POSITION_ERROR;
                        ch->regs[QEP_STATUS / 4] |= QEP_STATUS_POSITION_ERROR;
                    }
                }
            }
            if (!ch->first_index) {
                ch->regs[QEP_STATUS / 4] |= QEP_STATUS_FIRST_INDEX |
                    (forward ? QEP_STATUS_FIRST_DIRECTION : 0);
                ch->first_index = true;
            }
            ch->regs[QEP_POSITION / 4] = forward ? 0 : end;
            initialized = true;
        }
        if (index_edge && iinit == (index ? 2 : 3)) {
            ch->regs[QEP_POSITION / 4] = ch->regs[QEP_START / 4];
            initialized = true;
        }
    }
    if (strobe_edge && !(input & BIT(9))) {
        if (strobe == ((ctrl & BIT(6)) ? forward : true)) {
            ch->regs[QEP_STROBE_CAPTURE / 4] = ch->regs[QEP_POSITION / 4];
            ch->regs[QEP_IRQ_FLAGS / 4] |= QEP_IRQ_STROBE;
        }
        if ((sinit == 2 && strobe) || (sinit == 3 && strobe == forward)) {
            ch->regs[QEP_POSITION / 4] = ch->regs[QEP_START / 4];
            initialized = true;
        }
    }
    return initialized;
}

static uint8_t qep_decode_pins(uint8_t pins, uint32_t decoder)
{
    uint8_t inverted = 0;

    for (unsigned signal = 0; signal < ARTINCHIP_QEP_INPUTS; signal++) {
        inverted |= ((decoder >> (8 - signal)) & 1) << signal;
    }
    pins ^= inverted;
    if (decoder & QEP_SWAP_AB) {
        pins = (pins & ~3) | ((pins & 1) << 1) | ((pins & 2) >> 1);
    }
    return pins;
}

static uint8_t qep_input_levels(ArtInChipQEPState *s, unsigned index,
                                uint16_t epwm_levels)
{
    uint32_t source = s->input_source[index];
    uint8_t pins = s->channel[index].pins;

    for (unsigned signal = 0; signal < ARTINCHIP_QEP_INPUT_STROBE; signal++) {
        unsigned sel = extract32(source, 8 * signal, 6);
        unsigned output = signal == ARTINCHIP_QEP_INPUT_B;
        bool level = false;

        if (!sel) {
            continue;
        }
        if (signal == ARTINCHIP_QEP_INPUT_INDEX && sel >= 0x11) {
            sel -= 0x10;
            output = 1;
        }
        if (sel >= 1 && sel <= 6) {
            level = epwm_levels & BIT(2 * (sel - 1) + output);
        }
        pins = deposit32(pins, signal, 1, level);
    }
    return pins;
}

static void qep_input_change(ArtInChipQEPState *s, unsigned index,
                             uint8_t old_pins, uint8_t new_pins)
{
    static const int8_t quadrature[4][4] = {
        {  0,  1, -1,  0 },
        { -1,  0,  0,  1 },
        {  1,  0,  0, -1 },
        {  0, -1,  1,  0 },
    };
    QEPChannel *ch = &s->channel[index];
    uint32_t decoder = ch->regs[QEP_DECODER / 4];
    unsigned mode = extract32(decoder, 14, 3);
    uint8_t old = qep_decode_pins(old_pins, decoder);
    uint8_t value;
    unsigned old_ab, ab;
    bool direction_changed = false;
    bool initialized;
    int step = 0;

    if (old_pins == new_pins || !qep_running(s, index) ||
        !(ch->regs[QEP_INPUT_CTRL / 4] & QEP_INPUT_ENABLE) ||
        !(ch->regs[QEP_POSITION_CTRL / 4] & QEP_COUNT_ENABLE)) {
        return;
    }
    value = qep_decode_pins(new_pins, decoder);
    old_ab = old & 3;
    ab = value & 3;
    if (mode == 0 || mode > 5) {
        step = quadrature[old_ab][ab];
        if ((old_ab ^ ab) == 3) {
            ch->regs[QEP_IRQ_FLAGS / 4] |= QEP_IRQ_PHASE_ERROR;
        }
    } else if (mode <= 3) {
        if (((old_ab ^ ab) & 1) && ((ab & 1) || (decoder & QEP_DOUBLE_EDGE))) {
            step = (mode == 2 || (mode == 1 && (ab & 2))) ? 1 : -1;
        }
    } else {
        unsigned active = mode == 4 ? ab : ab ^ 3;
        unsigned edge = active & (old_ab ^ ab);

        if (edge && active == 3) {
            ch->regs[QEP_IRQ_FLAGS / 4] |= QEP_IRQ_CW_ERROR;
        } else if (edge) {
            step = edge & 1 ? 1 : -1;
        }
    }
    if (step) {
        direction_changed = qep_direction(ch, step > 0);
    }
    initialized = qep_index_strobe(ch, old, value, step);
    if (step) {
        if (!initialized) {
            qep_count(ch, step);
        }
        qep_speed_event(s, index, direction_changed);
    }
    qep_irq(s);
}

static void qep_pin(void *opaque, int line, int level)
{
    ArtInChipQEPState *s = opaque;
    unsigned index = line / ARTINCHIP_QEP_INPUTS;
    QEPChannel *ch = &s->channel[index];
    uint8_t old = qep_input_levels(s, index, s->epwm_levels);

    ch->pins = deposit32(ch->pins, line % ARTINCHIP_QEP_INPUTS, 1, !!level);
    qep_input_change(s, index, old,
                     qep_input_levels(s, index, s->epwm_levels));
}

static void qep_epwm_pin(void *opaque, int line, int level)
{
    ArtInChipQEPState *s = opaque;
    uint16_t old = s->epwm_levels;

    s->epwm_levels = deposit32(old, line, 1, !!level);
    if (old != s->epwm_levels) {
        for (unsigned index = 0; index < s->channels; index++) {
            if (s->input_source[index]) {
                qep_input_change(s, index, qep_input_levels(s, index, old),
                                 qep_input_levels(s, index, s->epwm_levels));
            }
        }
    }
}

static uint64_t qep_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipQEPState *s = opaque;
    unsigned index = offset / QEP_STRIDE;
    unsigned reg = offset % QEP_STRIDE;
    QEPChannel *ch = &s->channel[index];

    if (!qep_bus_enabled(s)) {
        return 0;
    }
    switch (reg) {
    case QEP_POSITION:
        if (s->layout != 33 && !(ch->regs[QEP_POSITION_CTRL / 4] &
                                 QEP_CAPTURE_LATCH_ON_TIMEOUT)) {
            int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

            ch->regs[QEP_CAPTURE_TIMER_LATCH / 4] =
                qep_capture_ticks(s, index, now) & UINT16_MAX;
            ch->regs[QEP_CAPTURE_DELTA_LATCH / 4] =
                ch->regs[QEP_CAPTURE_DELTA / 4];
        }
        return ch->regs[reg / 4];
    case QEP_CAPTURE_TIMER:
        return qep_capture_ticks(s, index,
                                 qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL)) &
               UINT16_MAX;
    case QEP_STATUS:
        if (qep_capture_ticks(s, index, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL)) >
            UINT16_MAX) {
            qep_capture_snapshot(s, index);
        }
        return ch->regs[reg / 4];
    case QEP_IRQ_FLAGS:
        return ch->regs[reg / 4] |
               ((qep_pending(s) & BIT(index)) ? QEP_IRQ_SUMMARY : 0);
    case QEP_VERSION:
        return s->version;
    case QEP_INPUT_SOURCE:
        return s->input_source[index];
    default:
        return reg <= QEP_INPUT_CTRL ? ch->regs[reg / 4] : 0;
    }
}

static void qep_write(void *opaque, hwaddr offset, uint64_t value,
                      unsigned size)
{
    ArtInChipQEPState *s = opaque;
    unsigned index = offset / QEP_STRIDE;
    unsigned reg = offset % QEP_STRIDE;
    QEPChannel *ch = &s->channel[index];
    uint32_t *regs = ch->regs;

    if (!qep_bus_enabled(s) || !(s->released & BIT(index))) {
        return;
    }
    switch (reg) {
    case QEP_POSITION:
        if (!(regs[QEP_POSITION_CTRL / 4] & QEP_COUNT_ENABLE)) {
            regs[reg / 4] = value;
        }
        break;
    case QEP_START:
    case QEP_END:
        regs[reg / 4] = value;
        break;
    case QEP_COMPARE:
        regs[reg / 4] = value;
        if (!(regs[QEP_COMPARE_CTRL / 4] & QEP_COMPARE_SHADOW)) {
            ch->compare = value;
        }
        break;
    case QEP_DECODER:
        regs[reg / 4] = value & 0x1ffe0;
        break;
    case QEP_POSITION_CTRL:
        if ((regs[reg / 4] & QEP_COUNT_ENABLE) &&
            !(value & QEP_COUNT_ENABLE)) {
            regs[QEP_POSITION / 4] = 0;
        }
        if (value & QEP_SW_INIT) {
            regs[QEP_POSITION / 4] = regs[QEP_START / 4];
        }
        regs[reg / 4] = value & 0x3f78;
        break;
    case QEP_CAPTURE_CTRL:
        if ((regs[reg / 4] ^ value) & (QEP_CAPTURE_ENABLE | 0x70)) {
            qep_capture_snapshot(s, index);
        }
        if ((regs[reg / 4] ^ value) & 0x800f) {
            ch->distance = 0;
            ch->delta_direction_error = false;
        }
        regs[reg / 4] = value & 0x807f;
        break;
    case QEP_COMPARE_CTRL:
        regs[reg / 4] = value & 0xffff;
        if (!(value & QEP_COMPARE_SHADOW)) {
            ch->compare = regs[QEP_COMPARE / 4];
        }
        break;
    case QEP_CAPTURE_TIMER:
        qep_capture_snapshot(s, index);
        ch->capture_ticks = value & UINT16_MAX;
        break;
    case QEP_INPUT_CTRL:
        regs[reg / 4] = value & 0x03ff030f;
        break;
    case QEP_INPUT_SOURCE:
        if (s->layout == 33) {
            s->input_source[index] = value & 0x3f3f3f;
        }
        break;
    case QEP_IRQ_EN:
        regs[reg / 4] = value & QEP_IRQ_MASK;
        break;
    case QEP_IRQ_CLEAR:
        regs[QEP_IRQ_FLAGS / 4] &= ~(value & QEP_IRQ_MASK);
        break;
    case QEP_IRQ_FORCE:
        regs[QEP_IRQ_FLAGS / 4] |= value & QEP_IRQ_MASK;
        break;
    case QEP_STATUS:
        if (value & QEP_STATUS_CAPTURE_OVERFLOW) {
            qep_capture_snapshot(s, index);
        }
        regs[reg / 4] &= ~(value & 0x8e);
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "artinchip-qep: write to register 0x%02x\n",
                      reg);
        break;
    }
    qep_irq(s);
}

static void qep_reset_channel(ArtInChipQEPState *s, unsigned index)
{
    QEPChannel *ch = &s->channel[index];
    uint8_t pins = ch->pins;

    memset(ch, 0, sizeof(*ch));
    s->input_source[index] = 0;
    ch->pins = pins;
    ch->regs[QEP_INPUT_CTRL / 4] = BIT(1);
    ch->capture_epoch = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
}

static void qep_gate(void *opaque, int index, int level)
{
    ArtInChipQEPState *s = opaque;

    if (!!(s->enabled & BIT(index)) == !!level) {
        return;
    }
    qep_capture_snapshot(s, index);
    s->enabled = deposit32(s->enabled, index, 1, !!level);
    qep_irq(s);
}

static uint64_t qep_global_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipQEPState *s = opaque;

    if (!qep_bus_enabled(s)) {
        return 0;
    }
    switch (offset) {
    case QEP_GLOBAL_IRQ:
        return qep_pending(s);
    case QEP_GLOBAL_CLOCK:
        return s->enabled;
    case QEP_GLOBAL_RESET:
        return s->released;
    default:
        return 0;
    }
}

static void qep_global_write(void *opaque, hwaddr offset, uint64_t value,
                             unsigned size)
{
    ArtInChipQEPState *s = opaque;

    if (!qep_bus_enabled(s)) {
        return;
    }
    if (offset == QEP_GLOBAL_CLOCK) {
        for (unsigned index = 0; index < s->channels; index++) {
            if ((s->enabled ^ value) & BIT(index)) {
                qep_capture_snapshot(s, index);
            }
        }
        s->enabled = value & MAKE_64BIT_MASK(0, s->channels);
    } else if (offset == QEP_GLOBAL_RESET) {
        s->released = value & MAKE_64BIT_MASK(0, s->channels);
        for (unsigned index = 0; index < s->channels; index++) {
            if (!(s->released & BIT(index))) {
                qep_reset_channel(s, index);
            }
        }
    }
    qep_irq(s);
}

static const MemoryRegionOps qep_ops = {
    .read = qep_read,
    .write = qep_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static const MemoryRegionOps qep_global_ops = {
    .read = qep_global_read,
    .write = qep_global_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static void qep_reset(Object *obj, ResetType type)
{
    ArtInChipQEPState *s = ARTINCHIP_QEP(obj);

    s->enabled = 0;
    s->released = MAKE_64BIT_MASK(0, s->channels);
    for (unsigned index = 0; index < s->channels; index++) {
        qep_reset_channel(s, index);
    }
    qep_irq(s);
}

static void qep_reset_input(void *opaque, int line, int level)
{
    if (level) {
        device_cold_reset(DEVICE(opaque));
    }
}

static void qep_realize(DeviceState *dev, Error **errp)
{
    static const hwaddr offsets[] = {
        QEP_GLOBAL_IRQ, QEP_GLOBAL_CLOCK, QEP_GLOBAL_RESET,
    };
    ArtInChipQEPState *s = ARTINCHIP_QEP(dev);
    unsigned count;

    switch (s->layout) {
    case 10:
    case 12:
        count = 2;
        break;
    case 11:
    case 33:
        count = QEP_MAX_CHANNELS;
        break;
    default:
        error_setg(errp, "artinchip-qep: unsupported layout %u", s->layout);
        return;
    }
    if (!s->channels || s->channels > count) {
        error_setg(errp, "artinchip-qep: invalid channel count %u",
                   s->channels);
        return;
    }
    qdev_init_gpio_in_named(dev, qep_pin, "encoder-in",
                            s->channels * ARTINCHIP_QEP_INPUTS);
    if (s->layout == 33) {
        qdev_init_gpio_in_named(dev, qep_epwm_pin, "epwm-in", 12);
    }
    if (s->layout == 10) {
        qdev_init_gpio_in_named(dev, qep_gate, "clock-enable", s->channels);
        count = 1;
    } else {
        count = s->layout == 33 ? 3 : 2;
    }
    for (unsigned index = 0; index < count; index++) {
        hwaddr offset = offsets[index];

        memory_region_init_alias(&s->global_alias[index], OBJECT(dev),
                                 "artinchip-qep-global-reg", &s->global_regs,
                                 offset, 4);
        memory_region_add_subregion(&s->global, offset,
                                    &s->global_alias[index]);
    }
    memory_region_set_size(&s->mmio, s->channels * QEP_STRIDE);
    for (unsigned index = 0; index < (s->layout == 12 ? s->channels : 1);
         index++) {
        sysbus_init_irq(SYS_BUS_DEVICE(dev), &s->irq[index]);
    }
}

static void qep_init(Object *obj)
{
    ArtInChipQEPState *s = ARTINCHIP_QEP(obj);
    DeviceState *dev = DEVICE(obj);

    s->clock = qdev_init_clock_in(dev, "clock", qep_clock_changed, s,
                                 ClockPreUpdate | ClockUpdate);
    s->bus_clock = qdev_init_clock_in(dev, "bus-clock", NULL, NULL, 0);
    qdev_init_gpio_in_named(dev, qep_reset_input, "reset", 1);
    memory_region_init_io(&s->mmio, obj, &qep_ops, s, TYPE_ARTINCHIP_QEP,
                          QEP_MAX_CHANNELS * QEP_STRIDE);
    memory_region_init(&s->global, obj, "artinchip-qep-global", 0x1000);
    memory_region_init_io(&s->global_regs, obj, &qep_global_ops, s,
                          "artinchip-qep-global-regs", 0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->mmio);
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->global);
}

static int qep_post_load(void *opaque, int version_id)
{
    qep_irq(opaque);
    return 0;
}

static const VMStateDescription qep_channel_vmstate = {
    .name = TYPE_ARTINCHIP_QEP "/channel",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, QEPChannel, QEP_REGS),
        VMSTATE_UINT32(compare, QEPChannel),
        VMSTATE_UINT32(capture_ticks, QEPChannel),
        VMSTATE_UINT16(distance, QEPChannel),
        VMSTATE_UINT8(pins, QEPChannel),
        VMSTATE_BOOL(first_index, QEPChannel),
        VMSTATE_BOOL(delta_direction_error, QEPChannel),
        VMSTATE_INT64(capture_epoch, QEPChannel),
        VMSTATE_END_OF_LIST()
    },
};

static bool qep_mux_needed(void *opaque)
{
    return ARTINCHIP_QEP(opaque)->layout == 33;
}

static const VMStateDescription qep_mux_vmstate = {
    .name = TYPE_ARTINCHIP_QEP "/input-mux",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = qep_mux_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT16(epwm_levels, ArtInChipQEPState),
        VMSTATE_UINT32_ARRAY(input_source, ArtInChipQEPState, QEP_MAX_CHANNELS),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription qep_vmstate = {
    .name = TYPE_ARTINCHIP_QEP,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = qep_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT16(enabled, ArtInChipQEPState),
        VMSTATE_UINT16(released, ArtInChipQEPState),
        VMSTATE_STRUCT_ARRAY(channel, ArtInChipQEPState, QEP_MAX_CHANNELS, 1,
                             qep_channel_vmstate, QEPChannel),
        VMSTATE_CLOCK(clock, ArtInChipQEPState),
        VMSTATE_CLOCK(bus_clock, ArtInChipQEPState),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const[]) {
        &qep_mux_vmstate,
        NULL
    },
};

static const Property qep_properties[] = {
    DEFINE_PROP_UINT8("layout", ArtInChipQEPState, layout, 10),
    DEFINE_PROP_UINT8("channels", ArtInChipQEPState, channels, 2),
    DEFINE_PROP_UINT32("version", ArtInChipQEPState, version, 0x100),
};

static void qep_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = qep_realize;
    dc->vmsd = &qep_vmstate;
    device_class_set_props(dc, qep_properties);
    RESETTABLE_CLASS(klass)->phases.hold = qep_reset;
}

static const TypeInfo qep_info = {
    .name = TYPE_ARTINCHIP_QEP,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ArtInChipQEPState),
    .instance_init = qep_init,
    .class_init = qep_class_init,
};

static void qep_register(void)
{
    type_register_static(&qep_info);
}

type_init(qep_register)
