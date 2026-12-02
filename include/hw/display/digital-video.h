/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_DISPLAY_DIGITAL_VIDEO_H
#define HW_DISPLAY_DIGITAL_VIDEO_H

#include "qom/object.h"

#define TYPE_DIGITAL_VIDEO_SINK "digital-video-sink"
typedef struct DigitalVideoSinkClass DigitalVideoSinkClass;
#define DIGITAL_VIDEO_SINK_CLASS(klass) \
    OBJECT_CLASS_CHECK(DigitalVideoSinkClass, klass, TYPE_DIGITAL_VIDEO_SINK)
#define DIGITAL_VIDEO_SINK_GET_CLASS(obj) \
    OBJECT_GET_CLASS(DigitalVideoSinkClass, obj, TYPE_DIGITAL_VIDEO_SINK)

typedef enum DigitalVideoEncoding {
    DIGITAL_VIDEO_RAW8,
    DIGITAL_VIDEO_YUV422,
    DIGITAL_VIDEO_BT656,
    DIGITAL_VIDEO_RGB24,
} DigitalVideoEncoding;

typedef struct DigitalVideoFrame {
    const uint8_t *data;
    size_t stride;
    unsigned width;
    unsigned height;
    DigitalVideoEncoding encoding;
    bool bottom_field;
} DigitalVideoFrame;

struct DigitalVideoSinkClass {
    InterfaceClass parent_class;
    void (*frame)(Object *sink, const DigitalVideoFrame *frame);
};

#endif
