/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "qapi/error.h"
#include "chardev/char-fe.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-properties-system.h"
#include "hw/core/qdev.h"
#include "hw/display/digital-video.h"
#include "migration/vmstate.h"

#define TYPE_DIGITAL_VIDEO_INPUT "digital-video-input"
OBJECT_DECLARE_SIMPLE_TYPE(DigitalVideoInput, DIGITAL_VIDEO_INPUT)

struct DigitalVideoInput {
    DeviceState parent_obj;
    CharFrontend chr;
    Object *sink;
    DigitalVideoFrame frame;
    uint8_t *data;
    uint32_t used;
    uint32_t bytes;
    uint32_t width, height;
    char *encoding;
};

static int digital_video_can_read(void *opaque)
{
    DigitalVideoInput *s = opaque;

    return s->bytes - s->used;
}

static void digital_video_read(void *opaque, const uint8_t *data, int size)
{
    DigitalVideoInput *s = opaque;

    memcpy(s->data + s->used, data, size);
    s->used += size;
    if (s->used == s->bytes) {
        DIGITAL_VIDEO_SINK_GET_CLASS(s->sink)->frame(s->sink, &s->frame);
        s->used = 0;
    }
}

static void digital_video_event(void *opaque, QEMUChrEvent event)
{
    DigitalVideoInput *s = opaque;

    if (event == CHR_EVENT_CLOSED) {
        s->used = 0;
    }
}

static void digital_video_realize(DeviceState *dev, Error **errp)
{
    DigitalVideoInput *s = DIGITAL_VIDEO_INPUT(dev);
    unsigned bpp = 2;

    if (!s->sink || !qemu_chr_fe_backend_connected(&s->chr)) {
        error_setg(errp, "digital-video-input requires a sink and chardev");
        return;
    }
    if (g_strcmp0(s->encoding, "raw8") == 0) {
        s->frame.encoding = DIGITAL_VIDEO_RAW8;
        bpp = 1;
    } else if (g_strcmp0(s->encoding, "yuv422") == 0) {
        s->frame.encoding = DIGITAL_VIDEO_YUV422;
    } else if (g_strcmp0(s->encoding, "bt656") == 0) {
        s->frame.encoding = DIGITAL_VIDEO_BT656;
    } else if (g_strcmp0(s->encoding, "rgb24") == 0) {
        s->frame.encoding = DIGITAL_VIDEO_RGB24;
        bpp = 3;
    } else {
        error_setg(errp, "encoding must be raw8, yuv422, bt656, or rgb24");
        return;
    }
    if (!s->width || s->width > 4096 || !s->height || s->height > 4096 ||
        (bpp == 2 && (s->width & 1))) {
        error_setg(errp, "invalid digital video dimensions");
        return;
    }
    s->frame.width = s->width;
    s->frame.height = s->height;
    s->frame.stride = s->width * bpp;
    s->bytes = s->frame.stride * s->height;
    s->data = g_malloc(s->bytes);
    s->frame.data = s->data;
    qemu_chr_fe_set_handlers(&s->chr, digital_video_can_read,
                             digital_video_read, digital_video_event, NULL,
                             s, NULL, true);
}

static void digital_video_unrealize(DeviceState *dev)
{
    DigitalVideoInput *s = DIGITAL_VIDEO_INPUT(dev);

    qemu_chr_fe_set_handlers(&s->chr, NULL, NULL, NULL, NULL,
                             NULL, NULL, false);
    g_clear_pointer(&s->data, g_free);
}

static const Property digital_video_properties[] = {
    DEFINE_PROP_CHR("chardev", DigitalVideoInput, chr),
    DEFINE_PROP_LINK("sink", DigitalVideoInput, sink,
                     TYPE_DIGITAL_VIDEO_SINK, Object *),
    DEFINE_PROP_STRING("encoding", DigitalVideoInput, encoding),
    DEFINE_PROP_UINT32("width", DigitalVideoInput, width, 0),
    DEFINE_PROP_UINT32("height", DigitalVideoInput, height, 0),
};

static bool digital_video_valid_prefix(void *opaque, int version_id)
{
    DigitalVideoInput *s = opaque;

    return s->used < s->bytes;
}

static const VMStateDescription vmstate_digital_video_input = {
    .name = TYPE_DIGITAL_VIDEO_INPUT,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_EQUAL(width, DigitalVideoInput),
        VMSTATE_UINT32_EQUAL(height, DigitalVideoInput),
        VMSTATE_UINT32_EQUAL(frame.encoding, DigitalVideoInput),
        VMSTATE_UINT32(used, DigitalVideoInput),
        VMSTATE_VALIDATE("partial frame length", digital_video_valid_prefix),
        VMSTATE_VBUFFER_UINT32(data, DigitalVideoInput, 1, NULL, used),
        VMSTATE_END_OF_LIST()
    },
};

static void digital_video_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "Raw digital video frame input";
    dc->realize = digital_video_realize;
    dc->unrealize = digital_video_unrealize;
    dc->vmsd = &vmstate_digital_video_input;
    device_class_set_props(dc, digital_video_properties);
}

static const TypeInfo digital_video_types[] = {
    {
        .name = TYPE_DIGITAL_VIDEO_SINK,
        .parent = TYPE_INTERFACE,
        .class_size = sizeof(DigitalVideoSinkClass),
    }, {
        .name = TYPE_DIGITAL_VIDEO_INPUT,
        .parent = TYPE_DEVICE,
        .instance_size = sizeof(DigitalVideoInput),
        .class_init = digital_video_class_init,
    },
};
DEFINE_TYPES(digital_video_types)
