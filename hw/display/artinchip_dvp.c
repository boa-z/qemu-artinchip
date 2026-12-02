/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/rcu.h"
#include "qemu/timer.h"
#include "hw/core/clock.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/display/artinchip_dvp.h"
#include "hw/display/digital-video.h"
#include "migration/vmstate.h"
#include "system/address-spaces.h"
#include "system/dma.h"

#define DVP_REGS  (0x164 / 4)
#define DVP_CTL   0x000
#define DVP_IN0_CTL 0x004
#define DVP_V22_CH_IRQ 0x00c
#define DVP_V21_CH_IRQ 0x01c
#define DVP_IEN   0x100
#define DVP_ISTA  0x104
#define DVP_ICFG  0x108
#define DVP_INCFG 0x10c
#define DVP_IH    0x110
#define DVP_IV    0x114
#define DVP_OH    0x120
#define DVP_OV    0x128
#define DVP_QOS   0x12c
#define DVP_NUM   0x130
#define DVP_CUR   0x134
#define DVP_CAP   0x138
#define DVP_UPD   0x13c
#define DVP_ADDR0 0x140
#define DVP_ADDR1 0x144
#define DVP_RD0   0x148
#define DVP_RD1   0x14c
#define DVP_STR0  0x150
#define DVP_STR1  0x154
#define DVP_SHA0  0x158
#define DVP_SHA1  0x15c
#define DVP_SHAST 0x160
#define DVP_VERT  0xffc
#define DVP_V21 21
#define DVP_V22 22

#define DVP_FRAME BIT(1)
#define DVP_LINE  BIT(2)
#define DVP_FULL  BIT(3)
#define DVP_ERROR BIT(6)
#define DVP_UPDATE BIT(7)
#define DVP_IRQS (DVP_FRAME | DVP_LINE | DVP_FULL | DVP_ERROR | DVP_UPDATE)

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipDVP, ARTINCHIP_DVP)

struct ArtInChipDVP {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clock;
    qemu_irq irq;
    QEMUTimer *finish;
    uint32_t version;
    uint8_t layout;
    uint32_t regs[DVP_REGS];
    uint32_t pending_addr[2], pending_stride[2], active_stride[2];
    bool pending;
};

static void dvp_irq(ArtInChipDVP *s)
{
    qemu_set_irq(s->irq, clock_is_enabled(s->clock) &&
                 (s->regs[DVP_IEN / 4] & s->regs[DVP_ISTA / 4]));
}

static void dvp_event(ArtInChipDVP *s, unsigned flags)
{
    s->regs[DVP_ISTA / 4] |= flags;
    if (s->layout == DVP_V22 && (flags & s->regs[DVP_IEN / 4])) {
        s->regs[DVP_V22_CH_IRQ / 4] |= BIT(0);
    }
}

static void dvp_latch(ArtInChipDVP *s)
{
    if (s->pending) {
        s->regs[DVP_SHA0 / 4] = s->pending_addr[0];
        s->regs[DVP_SHA1 / 4] = s->pending_addr[1];
        s->active_stride[0] = s->pending_stride[0];
        s->active_stride[1] = s->pending_stride[1];
        s->regs[DVP_SHAST / 4] = s->active_stride[0];
        s->pending = false;
        dvp_event(s, DVP_UPDATE);
    }
}

static void dvp_done(void *opaque)
{
    ArtInChipDVP *s = opaque;

    s->regs[DVP_CUR / 4] = (s->regs[DVP_CUR / 4] + 1) & 0x3fff;
    dvp_event(s, DVP_FRAME);
    if (!(s->regs[DVP_CTL / 4] & BIT(3)) &&
        !(s->layout == DVP_V21 && (s->regs[DVP_NUM / 4] & BIT(31)))) {
        s->regs[DVP_CAP / 4] = 0;
    }
    dvp_latch(s);
    dvp_irq(s);
}

static bool dvp_plane(hwaddr addr, unsigned stride, unsigned bytes,
                      unsigned rows)
{
    MemTxAttrs attrs = { .memory = true };
    hwaddr offset, extent = (hwaddr)(rows - 1) * stride + bytes;
    hwaddr length = extent;
    MemoryRegion *region;

    if (!addr || stride < bytes || addr + extent > (1ULL << 32)) {
        return false;
    }
    RCU_READ_LOCK_GUARD();
    region = address_space_translate(&address_space_memory, addr, &offset,
                                     &length, true, attrs);
    return memory_region_is_ram(region) && !region->readonly &&
           length == extent;
}

static bool dvp_copy(ArtInChipDVP *s, const DigitalVideoFrame *frame)
{
    MemTxAttrs attrs = { .memory = true };
    bool v21 = s->layout == DVP_V21;
    unsigned control = s->regs[(v21 ? DVP_IN0_CTL : DVP_CTL) / 4];
    unsigned input = extract32(control, v21 ? 8 : 4, 3);
    unsigned output = extract32(control, 12, 3);
    unsigned seq = extract32(control, v21 ? 16 : 8, 2);
    bool chroma_plane = output == 1 || output == 2;
    unsigned hor = s->regs[DVP_OH / 4], ver = s->regs[DVP_OV / 4];
    unsigned bytes = (hor >> 16) + 1, height = (ver >> 16) + 1;
    unsigned x = hor & 0x7fff, y = ver & 0x7fff;
    bool rgb = frame->encoding == DIGITAL_VIDEO_RGB24;
    unsigned bpp = rgb ? 3 : (input ? 2 : 1);
    unsigned width = bytes / bpp, uv_rows = output == 2 ? height / 2 : height;
    unsigned yoffset = seq >> 1, cboffset = (yoffset ^ 1) + 2 * (seq & 1);
    hwaddr first = s->regs[DVP_SHA0 / 4], second = s->regs[DVP_SHA1 / 4];
    unsigned stride0 = s->active_stride[0], stride1 = s->active_stride[1];
    uint8_t luma[4096], chroma[4096];

    if (rgb) {
        if (!v21 || input != 6 || output || extract32(control, 20, 3) ||
            (control & BIT(18)) || bytes % 3 || x % 3) {
            return false;
        }
    } else if (input != frame->encoding || (input && ((bytes | x) & 3))) {
        return false;
    }
    if (output > (s->layout == DVP_V22 ? 3 : 2) ||
        !width || width > sizeof(luma) || height > 4096 ||
        (!input && output) ||
        (output == 2 && (height & 1)) || x + bytes > frame->width * bpp ||
        y + height > frame->height || frame->stride < frame->width * bpp ||
        !dvp_plane(first, stride0, output ? width : bytes, height) ||
        (chroma_plane && !dvp_plane(second, stride1, width, uv_rows))) {
        return false;
    }
    for (unsigned row = 0; row < height; row++) {
        const uint8_t *src = frame->data + (row + y) * frame->stride + x;
        const uint8_t *line = src;

        if (output) {
            for (unsigned col = 0; col < width; col += 2) {
                unsigned pixel = col * 2;

                luma[col] = src[pixel + yoffset];
                luma[col + 1] = src[pixel + yoffset + 2];
                chroma[col] = src[pixel + cboffset];
                chroma[col + 1] = src[pixel + (cboffset ^ 2)];
            }
            line = luma;
        }
        if (dma_memory_write(&address_space_memory, first + row * stride0,
                             line, output ? width : bytes, attrs) != MEMTX_OK) {
            return false;
        }
        if (chroma_plane && (output == 1 || !(row & 1)) &&
            dma_memory_write(&address_space_memory,
                             second + (row >> (output == 2)) * stride1,
                             chroma, width, attrs) != MEMTX_OK) {
            return false;
        }
    }
    s->regs[DVP_RD0 / 4] = first;
    s->regs[DVP_RD1 / 4] = chroma_plane ? second : 0;
    return true;
}

static void dvp_frame(Object *obj, const DigitalVideoFrame *frame)
{
    ArtInChipDVP *s = ARTINCHIP_DVP(obj);
    unsigned line = extract32(s->regs[DVP_ICFG / 4], 16, 15);

    if (!clock_is_enabled(s->clock) || !(s->regs[DVP_CTL / 4] & 1) ||
        !(s->regs[DVP_CAP / 4] & 1) ||
        (s->layout == DVP_V21 && !(s->regs[DVP_IN0_CTL / 4] & BIT(0)))) {
        return;
    }
    if (timer_pending(s->finish)) {
        dvp_event(s, DVP_FULL);
    } else if ((s->layout == DVP_V21 &&
                extract32(s->regs[DVP_IN0_CTL / 4], 4, 2)) ||
               (s->layout == DVP_V22 && (s->regs[DVP_CTL / 4] & BIT(16))) ||
               !dvp_copy(s, frame)) {
        dvp_event(s, DVP_ERROR);
    } else {
        s->regs[DVP_IH / 4] = frame->width << 16 |
                              (frame->bottom_field ? BIT(6) : 0);
        s->regs[DVP_IV / 4] = frame->height << 16;
        if (line < frame->height) {
            dvp_event(s, DVP_LINE);
        }
        timer_mod_ns(s->finish,
                     qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + SCALE_MS);
    }
    dvp_irq(s);
}

static uint64_t dvp_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipDVP *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return 0;
    }
    if (offset == DVP_VERT) {
        return s->version;
    }
    if (s->layout == DVP_V21 && offset == DVP_V21_CH_IRQ) {
        return !!(s->regs[DVP_ISTA / 4] & s->regs[DVP_IEN / 4]);
    }
    return offset < sizeof(s->regs) ? s->regs[offset / 4] : 0;
}

static void dvp_write(void *opaque, hwaddr offset, uint64_t value,
                      unsigned size)
{
    ArtInChipDVP *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    switch (offset) {
    case DVP_CTL:
        if (s->layout == DVP_V21) {
            s->regs[offset / 4] = value & 0xfffd;
        } else if (s->layout == DVP_V22) {
            s->regs[offset / 4] = value & 0xffef7f7d;
        } else {
            s->regs[offset / 4] = value & 0x737d;
        }
        if ((value & BIT(1)) || !(value & 1)) {
            timer_del(s->finish);
        }
        break;
    case DVP_IN0_CTL:
        if (s->layout == DVP_V21) {
            s->regs[offset / 4] = value & 0x5f777737;
        }
        break;
    case DVP_V22_CH_IRQ:
        if (s->layout == DVP_V22) {
            s->regs[offset / 4] &= ~value;
        }
        break;
    case DVP_CAP:
        s->regs[offset / 4] = value & 1;
        if (value & BIT(1)) {
            timer_del(s->finish);
        }
        break;
    case DVP_ISTA:
        s->regs[offset / 4] &= ~value;
        break;
    case DVP_IEN:
        s->regs[offset / 4] = value & DVP_IRQS;
        break;
    case DVP_UPD:
        if (value & 1) {
            s->pending_addr[0] = s->regs[DVP_ADDR0 / 4];
            s->pending_addr[1] = s->regs[DVP_ADDR1 / 4];
            s->pending_stride[0] = s->regs[DVP_STR0 / 4];
            s->pending_stride[1] = s->regs[DVP_STR1 / 4];
            s->pending = true;
            if (!timer_pending(s->finish)) {
                dvp_latch(s);
            }
        }
        break;
    case DVP_ICFG:
    case DVP_INCFG:
    case DVP_OH:
    case DVP_OV:
    case DVP_QOS:
    case DVP_NUM:
    case DVP_ADDR0:
    case DVP_ADDR1:
    case DVP_STR0:
    case DVP_STR1:
        s->regs[offset / 4] = value;
        break;
    default:
        break;
    }
    dvp_irq(s);
}

static const MemoryRegionOps dvp_ops = {
    .read = dvp_read,
    .write = dvp_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static void dvp_clock(void *opaque, ClockEvent event)
{
    ArtInChipDVP *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        timer_del(s->finish);
    }
    dvp_irq(s);
}

static void dvp_reset(Object *obj, ResetType type)
{
    ArtInChipDVP *s = ARTINCHIP_DVP(obj);

    timer_del(s->finish);
    memset(s->regs, 0, sizeof(s->regs));
    memset(s->active_stride, 0, sizeof(s->active_stride));
    memset(s->pending_addr, 0, sizeof(s->pending_addr));
    memset(s->pending_stride, 0, sizeof(s->pending_stride));
    s->pending = false;
    dvp_irq(s);
}

static void dvp_reset_in(void *opaque, int index, int level)
{
    if (level) {
        device_cold_reset(DEVICE(opaque));
    }
}

static void dvp_init(Object *obj)
{
    ArtInChipDVP *s = ARTINCHIP_DVP(obj);

    s->finish = timer_new_ns(QEMU_CLOCK_VIRTUAL, dvp_done, s);
    s->clock = qdev_init_clock_in(DEVICE(s), "clock", dvp_clock, s,
                                 ClockUpdate);
    qdev_init_gpio_in_named(DEVICE(s), dvp_reset_in, "reset", 1);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
    memory_region_init_io(&s->mmio, obj, &dvp_ops, s, TYPE_ARTINCHIP_DVP, 4096);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
}

static void dvp_finalize(Object *obj)
{
    timer_free(ARTINCHIP_DVP(obj)->finish);
}

static int dvp_post_load(void *opaque, int version_id)
{
    dvp_irq(opaque);
    return 0;
}

static const VMStateDescription vmstate_dvp = {
    .name = TYPE_ARTINCHIP_DVP,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = dvp_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, ArtInChipDVP, DVP_REGS),
        VMSTATE_UINT32_ARRAY(pending_addr, ArtInChipDVP, 2),
        VMSTATE_UINT32_ARRAY(pending_stride, ArtInChipDVP, 2),
        VMSTATE_UINT32_ARRAY(active_stride, ArtInChipDVP, 2),
        VMSTATE_BOOL(pending, ArtInChipDVP),
        VMSTATE_TIMER_PTR(finish, ArtInChipDVP),
        VMSTATE_CLOCK(clock, ArtInChipDVP),
        VMSTATE_END_OF_LIST()
    },
};

static const Property dvp_properties[] = {
    DEFINE_PROP_UINT32("version", ArtInChipDVP, version, 0x100),
    DEFINE_PROP_UINT8("layout", ArtInChipDVP, layout, 0),
};

static void dvp_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->user_creatable = false;
    dc->vmsd = &vmstate_dvp;
    device_class_set_props(dc, dvp_properties);
    rc->phases.hold = dvp_reset;
    DIGITAL_VIDEO_SINK_CLASS(klass)->frame = dvp_frame;
}

static const TypeInfo dvp_types[] = {
    {
        .name = TYPE_ARTINCHIP_DVP,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipDVP),
        .instance_init = dvp_init,
        .instance_finalize = dvp_finalize,
        .class_init = dvp_class_init,
        .interfaces = (const InterfaceInfo[]) {
            { TYPE_DIGITAL_VIDEO_SINK }, { }
        },
    },
};
DEFINE_TYPES(dvp_types)
