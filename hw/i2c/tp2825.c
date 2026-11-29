/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/core/qdev-properties.h"
#include "hw/display/digital-video.h"
#include "hw/i2c/i2c.h"
#include "migration/vmstate.h"

#define TYPE_TP2825 "tp2825"
#define TP2825_PAGE 0x40
#define TP2825_STATUS 0x01
#define TP2825_STANDARD 0x03
OBJECT_DECLARE_SIMPLE_TYPE(TP2825State, TP2825)

struct TP2825State {
    I2CSlave parent_obj;
    Object *output;
    uint8_t regs[512];
    uint8_t pointer, page, standard;
    bool address_next, signal_locked;
};

static unsigned tp2825_index(TP2825State *s, uint8_t reg)
{
    return reg + ((s->page & 8) && reg < TP2825_PAGE ? 256 : 0);
}

static int tp2825_event(I2CSlave *slave, enum i2c_event event)
{
    TP2825State *s = TP2825(slave);

    if (event == I2C_START_SEND) {
        s->address_next = true;
    }
    return 0;
}

static int tp2825_send(I2CSlave *slave, uint8_t data)
{
    TP2825State *s = TP2825(slave);
    uint8_t reg;

    if (s->address_next) {
        s->pointer = data;
        s->address_next = false;
        return 0;
    }
    reg = s->pointer++;
    if (reg == TP2825_PAGE) {
        s->page = data;
    } else if (reg < 0xfe && tp2825_index(s, reg) != TP2825_STATUS) {
        s->regs[tp2825_index(s, reg)] = data;
    }
    return 0;
}

static uint8_t tp2825_recv(I2CSlave *slave)
{
    TP2825State *s = TP2825(slave);
    uint8_t reg = s->pointer++;

    switch (reg) {
    case TP2825_PAGE:
        return s->page;
    case 0xfe:
        return 0x28;
    case 0xff:
        return 0x25;
    default:
        break;
    }
    if (!(s->page & 8) && reg == TP2825_STATUS) {
        return s->signal_locked ? 0x60 : 0x80;
    }
    if (!(s->page & 8) && reg == TP2825_STANDARD && s->signal_locked) {
        return (s->regs[reg] & 0xf8) | (s->standard & 7);
    }
    return s->regs[tp2825_index(s, reg)];
}

static void tp2825_frame(Object *obj, const DigitalVideoFrame *frame)
{
    TP2825State *s = TP2825(obj);

    if (s->signal_locked && s->output) {
        DIGITAL_VIDEO_SINK_GET_CLASS(s->output)->frame(s->output, frame);
    }
}

static void tp2825_reset(Object *obj, ResetType type)
{
    TP2825State *s = TP2825(obj);

    memset(s->regs, 0, sizeof(s->regs));
    s->pointer = 0;
    s->page = 0;
    s->address_next = true;
}

static void tp2825_realize(DeviceState *dev, Error **errp)
{
    if (TP2825(dev)->output == OBJECT(dev)) {
        error_setg(errp, "TP2825 cannot connect to itself");
    }
}

static const VMStateDescription vmstate_tp2825 = {
    .name = TYPE_TP2825,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_I2C_SLAVE(parent_obj, TP2825State),
        VMSTATE_UINT8_ARRAY(regs, TP2825State, 512),
        VMSTATE_UINT8(pointer, TP2825State),
        VMSTATE_UINT8(page, TP2825State),
        VMSTATE_BOOL(address_next, TP2825State),
        VMSTATE_END_OF_LIST()
    },
};

static const Property tp2825_properties[] = {
    DEFINE_PROP_BOOL("signal-locked", TP2825State, signal_locked, false),
    DEFINE_PROP_UINT8("video-standard", TP2825State, standard, 0),
    DEFINE_PROP_LINK("output", TP2825State, output,
                     TYPE_DIGITAL_VIDEO_SINK, Object *),
};

static void tp2825_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    I2CSlaveClass *isc = I2C_SLAVE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    isc->event = tp2825_event;
    isc->send = tp2825_send;
    isc->recv = tp2825_recv;
    dc->desc = "Techpoint TP2825 video decoder control interface";
    dc->realize = tp2825_realize;
    dc->vmsd = &vmstate_tp2825;
    rc->phases.hold = tp2825_reset;
    device_class_set_props(dc, tp2825_properties);
    DIGITAL_VIDEO_SINK_CLASS(klass)->frame = tp2825_frame;
}

static const TypeInfo tp2825_types[] = {
    {
        .name = TYPE_TP2825,
        .parent = TYPE_I2C_SLAVE,
        .instance_size = sizeof(TP2825State),
        .class_init = tp2825_class_init,
        .interfaces = (const InterfaceInfo[]) {
            { TYPE_DIGITAL_VIDEO_SINK }, { }
        },
    },
};
DEFINE_TYPES(tp2825_types)
