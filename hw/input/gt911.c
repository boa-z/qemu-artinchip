/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "qemu/cutils.h"
#include "qemu/timer.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/i2c/i2c.h"
#include "hw/input/gt911.h"
#include "migration/vmstate.h"
#include "qapi/error.h"
#include "ui/input.h"

#define GT911_CONFIG       0x8047
#define GT911_COMMAND      0x8040
#define GT911_ESD_CHECK    0x8041
#define GT911_ESD_TOKEN    0xaa
#define GT911_RATE         0x8056
#define GT911_REFRESH      0x8100
#define GT911_CONFIG_SIZE  (GT911_REFRESH - GT911_CONFIG + 1)
#define GT911_PRODUCT      0x8140
#define GT911_RESOLUTION   0x8146
#define GT911_STATUS       0x814e
#define GT911_POINT        0x814f
#define GT911_POINT_SIZE   8
#define GT911_MAX_CONTACTS 5
#define GT911_READY        0x80
#define GT911_QUEUE_SIZE   8
#define GT911_REPORT_MS    8

OBJECT_DECLARE_SIMPLE_TYPE(GT911State, GT911)

typedef struct GT911Contact {
    uint16_t x;
    uint16_t y;
    bool down;
} GT911Contact;

struct GT911State {
    I2CSlave parent_obj;
    qemu_irq irq;
    QEMUTimer timer;
    QEMUTimer irq_timer;
    QEMUTimer wake_timer;
    QemuInputHandlerState *input;
    uint16_t panel_width;
    uint16_t panel_height;
    uint16_t firmware_version;
    uint8_t sensor_id;
    uint8_t default_irq_mode;
    uint16_t width;
    uint16_t height;
    uint8_t irq_mode;
    uint16_t address;
    uint8_t address_bytes;
    uint8_t config[GT911_CONFIG_SIZE];
    uint8_t active_config[GT911_CONFIG_SIZE];
    uint8_t transform;
    uint8_t report_ms;
    uint8_t release_reports;
    bool int_seen;
    bool int_high;
    bool asleep;
    bool esd_initialized;
    int64_t sleep_ms;
    uint8_t status;
    uint8_t point[GT911_POINT_SIZE * GT911_MAX_CONTACTS];
    bool reset_held;
    bool input_changed;
    GT911Contact contact;
    GT911Contact queue[GT911_QUEUE_SIZE];
    GT911Contact touches[GT911_MAX_CONTACTS];
    uint8_t owners[GT911_MAX_CONTACTS];
    GT911Contact extra[GT911_QUEUE_SIZE][GT911_MAX_CONTACTS - 1];
    uint8_t contact_limit;
    uint16_t contact_size;
    uint16_t queued_sizes[GT911_QUEUE_SIZE];
    uint8_t queue_head;
    uint8_t queue_count;
};

static void gt911_update_irq(GT911State *s)
{
    bool active_low = s->irq_mode == 1 || s->irq_mode == 2;
    bool ready = s->status & GT911_READY;

    qemu_set_irq(s->irq, !s->reset_held && !s->asleep && (ready != active_low));
    if (!s->reset_held && !s->asleep && ready && s->irq_mode < 2) {
        if (!timer_pending(&s->irq_timer)) {
            timer_mod(&s->irq_timer,
                      qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + s->report_ms);
        }
    } else {
        timer_del(&s->irq_timer);
    }
}

static void gt911_repeat_irq(void *opaque)
{
    GT911State *s = opaque;

    qemu_set_irq(s->irq, s->irq_mode == 1);
    gt911_update_irq(s);
}

static bool gt911_report_wakeup(GT911State *s)
{
    if (!s->release_reports || s->asleep || s->reset_held || s->status) {
        return false;
    }
    memset(s->point, 0, sizeof(s->point));
    s->status = GT911_READY;
    s->release_reports--;
    gt911_update_irq(s);
    return true;
}

static void gt911_wake(void *opaque)
{
    GT911State *s = opaque;

    s->asleep = false;
    s->release_reports = 3;
    gt911_report_wakeup(s);
}

static void gt911_sleep(GT911State *s)
{
    timer_del(&s->timer);
    memset(&s->contact, 0, sizeof(s->contact));
    memset(s->touches, 0, sizeof(s->touches));
    memset(s->owners, 0, sizeof(s->owners));
    memset(s->point, 0, sizeof(s->point));
    s->status = 0;
    s->queue_count = 0;
    s->queue_head = 0;
    s->release_reports = 0;
    s->input_changed = false;
    s->sleep_ms = qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL);
    s->asleep = true;
    gt911_update_irq(s);
}

static void gt911_report(void *opaque)
{
    GT911State *s = opaque;
    unsigned head = s->queue_head;
    unsigned count = 0;

    if (gt911_report_wakeup(s) || !s->queue_count || s->status ||
        s->reset_held || s->asleep) {
        return;
    }
    memset(s->point, 0, sizeof(s->point));
    for (unsigned id = 0; id < GT911_MAX_CONTACTS; id++) {
        const GT911Contact *contact = id ? &s->extra[head][id - 1] :
                                           &s->queue[head];
        uint8_t *point;
        uint16_t x, y;

        if (!contact->down || id >= s->contact_limit) {
            continue;
        }
        point = s->point + count++ * GT911_POINT_SIZE;
        point[0] = id;
        x = s->transform & BIT(3) ? contact->y : contact->x;
        y = s->transform & BIT(3) ? contact->x : contact->y;
        if (s->transform & BIT(6)) {
            x = INPUT_EVENT_ABS_MAX - x;
        }
        if (s->transform & BIT(7)) {
            y = INPUT_EVENT_ABS_MAX - y;
        }
        stw_le_p(point + 1, x * (uint32_t)s->width /
                            (INPUT_EVENT_ABS_MAX + 1));
        stw_le_p(point + 3, y * (uint32_t)s->height /
                            (INPUT_EVENT_ABS_MAX + 1));
        stw_le_p(point + 5, s->queued_sizes[head] ?: 1);
    }
    s->status = GT911_READY | count;
    s->queued_sizes[s->queue_head] = 0;
    s->queue_head = (s->queue_head + 1) % GT911_QUEUE_SIZE;
    s->queue_count--;
    gt911_update_irq(s);
}

static void gt911_touch_event(GT911State *s, const InputMultiTouchEvent *event)
{
    unsigned id, available = GT911_MAX_CONTACTS;
    uint16_t *axis;
    int64_t value;

    if (event->slot < 0 || event->slot >= INPUT_EVENT_SLOTS_MAX) {
        return;
    }
    for (id = 0; id < GT911_MAX_CONTACTS; id++) {
        if (s->owners[id] == event->slot + 1) {
            break;
        }
        if (!s->owners[id] && id < s->contact_limit &&
            (available == GT911_MAX_CONTACTS || id == event->slot)) {
            available = id;
        }
    }
    if (id == GT911_MAX_CONTACTS) {
        if (event->type != INPUT_MULTI_TOUCH_TYPE_BEGIN ||
            available == GT911_MAX_CONTACTS) {
            return;
        }
        id = available;
        s->owners[id] = event->slot + 1;
        s->touches[id] = (GT911Contact) { .down = true };
        s->input_changed = true;
        return;
    }
    switch (event->type) {
    case INPUT_MULTI_TOUCH_TYPE_END:
    case INPUT_MULTI_TOUCH_TYPE_CANCEL:
        s->owners[id] = 0;
        s->touches[id].down = false;
        s->input_changed = true;
        break;
    case INPUT_MULTI_TOUCH_TYPE_DATA:
        axis = event->axis == INPUT_AXIS_X ? &s->touches[id].x :
                                             &s->touches[id].y;
        value = CLAMP(event->value, INPUT_EVENT_ABS_MIN, INPUT_EVENT_ABS_MAX);
        s->input_changed |= *axis != value;
        *axis = value;
        break;
    default:
        break;
    }
}

static void gt911_input_event(DeviceState *dev, QemuConsole *src,
                              QemuInputEvent *event)
{
    GT911State *s = GT911(dev);

    if (s->reset_held || s->asleep) {
        return;
    }
    if (event->type == INPUT_EVENT_KIND_MTT) {
        gt911_touch_event(s, &event->mtt);
    } else if (event->type == INPUT_EVENT_KIND_ABS) {
        uint16_t *axis = event->abs.axis == INPUT_AXIS_X ?
                         &s->contact.x : &s->contact.y;
        int value = CLAMP(event->abs.value, INPUT_EVENT_ABS_MIN,
                          INPUT_EVENT_ABS_MAX);

        s->input_changed |= s->contact.down && *axis != value;
        *axis = value;
    } else if (event->type == INPUT_EVENT_KIND_BTN &&
               event->btn.button == INPUT_BUTTON_LEFT) {
        s->input_changed |= s->contact.down != event->btn.down;
        s->contact.down = event->btn.down;
    }
}

static unsigned gt911_queued_mask(GT911State *s, unsigned index)
{
    unsigned mask = s->queue[index].down;

    for (unsigned id = 1; id < GT911_MAX_CONTACTS; id++) {
        mask |= (unsigned)s->extra[index][id - 1].down << id;
    }
    return mask;
}

static void gt911_input_sync(DeviceState *dev)
{
    GT911State *s = GT911(dev);
    unsigned tail, prev, older, mask = 0;
    bool mouse;

    if (!s->input_changed || s->asleep) {
        return;
    }
    s->input_changed = false;
    mouse = s->contact.down && buffer_is_zero(s->owners, sizeof(s->owners));
    for (unsigned id = 0; id < GT911_MAX_CONTACTS; id++) {
        mask |= (unsigned)s->touches[id].down << id;
    }
    mask |= mouse;
    tail = (s->queue_head + s->queue_count) % GT911_QUEUE_SIZE;
    prev = (tail + GT911_QUEUE_SIZE - 1) % GT911_QUEUE_SIZE;
    older = (prev + GT911_QUEUE_SIZE - 1) % GT911_QUEUE_SIZE;
    if (s->queue_count >= 2 && mask == gt911_queued_mask(s, prev) &&
        mask == gt911_queued_mask(s, older)) {
        tail = prev;
    } else if (s->queue_count == GT911_QUEUE_SIZE) {
        s->queue_head = (s->queue_head + 1) % GT911_QUEUE_SIZE;
    } else {
        s->queue_count++;
    }
    s->queue[tail] = s->touches[0];
    memcpy(s->extra[tail], s->touches + 1, sizeof(s->extra[tail]));
    if (mouse) {
        s->queue[tail] = s->contact;
    }
    s->queued_sizes[tail] = s->contact_size > 1 ? s->contact_size : 0;
    if (!timer_pending(&s->timer)) {
        gt911_report(s);
    }
}

static const QemuInputHandler gt911_input_handler = {
    .name = "Goodix GT911 touchscreen",
    .mask = INPUT_EVENT_MASK_ABS | INPUT_EVENT_MASK_BTN | INPUT_EVENT_MASK_MTT,
    .event = gt911_input_event,
    .sync = gt911_input_sync,
};

static uint8_t gt911_config_sum(GT911State *s)
{
    uint8_t sum = 0;

    for (unsigned index = 0; index < GT911_CONFIG_SIZE - 2; index++) {
        sum += s->config[index];
    }
    return -sum;
}

static int gt911_event(I2CSlave *slave, enum i2c_event event)
{
    GT911State *s = GT911(slave);

    if (event == I2C_START_SEND) {
        s->address_bytes = 0;
    }
    return s->reset_held || s->asleep ? -1 : 0;
}

static int gt911_send(I2CSlave *slave, uint8_t data)
{
    GT911State *s = GT911(slave);
    uint16_t address;

    if (s->reset_held || s->asleep) {
        return -1;
    }
    if (s->address_bytes < 2) {
        s->address = (s->address << 8) | data;
        s->address_bytes++;
        return 0;
    }
    address = s->address++;
    if (address == GT911_COMMAND && data == 5 && !s->int_high) {
        gt911_sleep(s);
    } else if (address == GT911_ESD_CHECK && data == GT911_ESD_TOKEN) {
        s->esd_initialized = true;
    } else if (address >= GT911_CONFIG && address < GT911_REFRESH) {
        s->config[address - GT911_CONFIG] = data;
    } else if (address == GT911_REFRESH && data == 1 &&
               s->config[GT911_CONFIG_SIZE - 2] == gt911_config_sum(s) &&
               (!s->config[0] || s->config[0] >= s->active_config[0])) {
        if (!s->config[0]) {
            s->config[0] = 'A';
            s->config[GT911_CONFIG_SIZE - 2] = gt911_config_sum(s);
        }
        memcpy(s->active_config, s->config, sizeof(s->config));
        s->width = lduw_le_p(s->config + 1) ?: s->panel_width;
        s->height = lduw_le_p(s->config + 3) ?: s->panel_height;
        s->irq_mode = s->config[6] & 3;
        s->transform = s->config[6] & (BIT(7) | BIT(6) | BIT(3));
        s->contact_limit = CLAMP(s->config[5] & 0xf, 1, GT911_MAX_CONTACTS);
        s->report_ms = 5 + (s->config[GT911_RATE - GT911_CONFIG] & 0xf);
        gt911_update_irq(s);
    } else if (address == GT911_STATUS && !data) {
        if (s->status && (s->queue_count || s->release_reports)) {
            timer_mod(&s->timer, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) +
                                 s->report_ms);
        }
        s->status = 0;
        gt911_update_irq(s);
    }
    return 0;
}

static uint8_t gt911_recv(I2CSlave *slave)
{
    static const uint8_t product[] = { '9', '1', '1', 0 };
    GT911State *s = GT911(slave);
    uint16_t address = s->address++;

    if (s->reset_held || s->asleep) {
        return 0xff;
    }
    if (address == GT911_ESD_CHECK) {
        return s->esd_initialized ? GT911_ESD_TOKEN : 0;
    }
    if (address >= GT911_CONFIG && address <= GT911_REFRESH) {
        return s->active_config[address - GT911_CONFIG];
    }
    if (address >= GT911_PRODUCT && address < GT911_PRODUCT + sizeof(product)) {
        return product[address - GT911_PRODUCT];
    }
    if (address == 0x8144 || address == 0x8145) {
        return s->firmware_version >> ((address & 1) * 8);
    }
    if (address == 0x814a) {
        return s->sensor_id;
    }
    if (address >= GT911_RESOLUTION && address < GT911_RESOLUTION + 4) {
        uint16_t resolution = address < GT911_RESOLUTION + 2 ? s->width :
                                                               s->height;

        return resolution >> ((address & 1) * 8);
    }
    if (address == GT911_STATUS) {
        return s->status;
    }
    if (address >= GT911_POINT && address < GT911_POINT + sizeof(s->point)) {
        return s->point[address - GT911_POINT];
    }
    return 0;
}

static void gt911_reset(GT911State *s)
{
    timer_del(&s->timer);
    timer_del(&s->wake_timer);
    s->release_reports = 0;
    s->asleep = false;
    s->sleep_ms = 0;
    s->esd_initialized = false;
    s->transform = 0;
    s->report_ms = GT911_REPORT_MS;
    memset(s->config, 0, sizeof(s->config));
    memset(s->point, 0, sizeof(s->point));
    memset(s->queue, 0, sizeof(s->queue));
    memset(s->touches, 0, sizeof(s->touches));
    memset(s->owners, 0, sizeof(s->owners));
    memset(s->extra, 0, sizeof(s->extra));
    memset(s->queued_sizes, 0, sizeof(s->queued_sizes));
    s->config[0] = 'A';
    stw_le_p(s->config + 1, s->panel_width);
    stw_le_p(s->config + 3, s->panel_height);
    s->contact_limit = s->config[5] = GT911_MAX_CONTACTS;
    s->config[6] = s->default_irq_mode;
    s->config[GT911_RATE - GT911_CONFIG] = GT911_REPORT_MS - 5;
    s->config[GT911_CONFIG_SIZE - 2] = gt911_config_sum(s);
    memcpy(s->active_config, s->config, sizeof(s->config));
    s->width = s->panel_width;
    s->height = s->panel_height;
    s->irq_mode = s->default_irq_mode;
    s->status = 0;
    s->address = 0;
    s->address_bytes = 0;
    s->contact = (GT911Contact) { 0 };
    s->input_changed = false;
    s->queue_head = 0;
    s->queue_count = 0;
}

static void gt911_int_drive(void *opaque, int pin, int level)
{
    GT911State *s = opaque;
    int64_t now = qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL);

    s->int_seen = level >= 0;
    if (s->asleep && level > 0 && !s->int_high && now - s->sleep_ms > 58) {
        timer_mod(&s->wake_timer, now + 2);
    } else if (level <= 0) {
        timer_del(&s->wake_timer);
    }
    s->int_high = level > 0;
}

static void gt911_reset_drive(void *opaque, int pin, int level)
{
    GT911State *s = opaque;
    bool asserted = level == 0;

    if (s->reset_held == asserted) {
        return;
    }
    s->reset_held = asserted;
    if (asserted) {
        gt911_reset(s);
    } else if (s->int_seen) {
        i2c_slave_set_address(I2C_SLAVE(s), s->int_high ? 0x14 : 0x5d);
    }
    gt911_update_irq(s);
}

static void gt911_reset_hold(Object *obj, ResetType type)
{
    GT911State *s = GT911(obj);

    gt911_reset(s);
    gt911_update_irq(s);
}

static int gt911_pre_load(void *opaque)
{
    GT911State *s = opaque;

    s->contact_size = 1;
    s->esd_initialized = false;
    memset(s->queued_sizes, 0, sizeof(s->queued_sizes));
    return 0;
}

static int gt911_post_load(void *opaque, int version_id)
{
    GT911State *s = opaque;
    unsigned occupied = 0;

    if (version_id == 1) {
        timer_del(&s->irq_timer);
        timer_del(&s->wake_timer);
        s->asleep = false;
        s->int_seen = false;
        s->int_high = false;
        s->release_reports = 0;
        s->sleep_ms = 0;
        memcpy(s->active_config, s->config, sizeof(s->active_config));
        s->report_ms = GT911_REPORT_MS;
        s->transform = 0;
        s->contact_limit = 1;
        memset(s->touches, 0, sizeof(s->touches));
        memset(s->owners, 0, sizeof(s->owners));
        memset(s->extra, 0, sizeof(s->extra));
        memset(s->point + GT911_POINT_SIZE, 0,
               sizeof(s->point) - GT911_POINT_SIZE);
    }
    for (unsigned id = 0; id < GT911_MAX_CONTACTS; id++) {
        unsigned owner = s->owners[id];

        if (owner > INPUT_EVENT_SLOTS_MAX ||
            !!owner != s->touches[id].down || (occupied & (1U << owner))) {
            return -EINVAL;
        }
        if (owner) {
            occupied |= 1U << owner;
        }
    }

    if (s->address_bytes > 2 || s->irq_mode > 3 || !s->contact_limit ||
        s->contact_limit > GT911_MAX_CONTACTS || s->report_ms < 5 ||
        s->report_ms > 20 || s->release_reports > 3 ||
        s->queue_head >= GT911_QUEUE_SIZE ||
        s->queue_count > GT911_QUEUE_SIZE) {
        return -EINVAL;
    }
    gt911_update_irq(s);
    return 0;
}

static const VMStateDescription vmstate_gt911_contact = {
    .name = "gt911/contact",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT16(x, GT911Contact),
        VMSTATE_UINT16(y, GT911Contact),
        VMSTATE_BOOL(down, GT911Contact),
        VMSTATE_END_OF_LIST()
    },
};

static bool gt911_sizes_needed(void *opaque)
{
    GT911State *s = opaque;

    if (s->contact_size != 1) {
        return true;
    }
    for (unsigned slot = 0; slot < GT911_QUEUE_SIZE; slot++) {
        if (s->queued_sizes[slot]) {
            return true;
        }
    }
    return false;
}

static const VMStateDescription vmstate_gt911_sizes = {
    .name = TYPE_GT911 "/contact-sizes",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = gt911_sizes_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT16(contact_size, GT911State),
        VMSTATE_UINT16_ARRAY(queued_sizes, GT911State, GT911_QUEUE_SIZE),
        VMSTATE_END_OF_LIST()
    },
};

static bool gt911_esd_needed(void *opaque)
{
    return GT911(opaque)->esd_initialized;
}

static const VMStateDescription vmstate_gt911_esd = {
    .name = TYPE_GT911 "/esd-check",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = gt911_esd_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(esd_initialized, GT911State),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_gt911 = {
    .name = TYPE_GT911,
    .version_id = 2,
    .minimum_version_id = 1,
    .pre_load = gt911_pre_load,
    .post_load = gt911_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_I2C_SLAVE(parent_obj, GT911State),
        VMSTATE_TIMER(timer, GT911State),
        VMSTATE_UINT16(width, GT911State),
        VMSTATE_UINT16(height, GT911State),
        VMSTATE_UINT8(irq_mode, GT911State),
        VMSTATE_UINT16(address, GT911State),
        VMSTATE_UINT8(address_bytes, GT911State),
        VMSTATE_UINT8_ARRAY(config, GT911State, GT911_CONFIG_SIZE),
        VMSTATE_UINT8(status, GT911State),
        VMSTATE_UINT8_SUB_ARRAY(point, GT911State, 0, GT911_POINT_SIZE),
        VMSTATE_BOOL(reset_held, GT911State),
        VMSTATE_BOOL(input_changed, GT911State),
        VMSTATE_STRUCT(contact, GT911State, 0, vmstate_gt911_contact,
                       GT911Contact),
        VMSTATE_STRUCT_ARRAY(queue, GT911State, GT911_QUEUE_SIZE, 0,
                             vmstate_gt911_contact, GT911Contact),
        VMSTATE_UINT8(queue_head, GT911State),
        VMSTATE_UINT8(queue_count, GT911State),
        VMSTATE_SUB_ARRAY(point, GT911State, GT911_POINT_SIZE,
                          GT911_POINT_SIZE * (GT911_MAX_CONTACTS - 1), 2,
                          vmstate_info_uint8, uint8_t),
        VMSTATE_STRUCT_ARRAY(touches, GT911State, GT911_MAX_CONTACTS, 2,
                             vmstate_gt911_contact, GT911Contact),
        VMSTATE_UINT8_ARRAY_V(owners, GT911State, GT911_MAX_CONTACTS, 2),
        VMSTATE_STRUCT_2DARRAY(extra, GT911State, GT911_QUEUE_SIZE,
                               GT911_MAX_CONTACTS - 1, 2,
                               vmstate_gt911_contact, GT911Contact),
        VMSTATE_UINT8_V(contact_limit, GT911State, 2),
        VMSTATE_UINT8_ARRAY_V(active_config, GT911State, GT911_CONFIG_SIZE, 2),
        VMSTATE_BOOL_V(asleep, GT911State, 2),
        VMSTATE_BOOL_V(int_seen, GT911State, 2),
        VMSTATE_BOOL_V(int_high, GT911State, 2),
        VMSTATE_UINT8_V(release_reports, GT911State, 2),
        VMSTATE_UINT8_V(report_ms, GT911State, 2),
        VMSTATE_UINT8_V(transform, GT911State, 2),
        VMSTATE_INT64_V(sleep_ms, GT911State, 2),
        VMSTATE_TIMER_V(irq_timer, GT911State, 2),
        VMSTATE_TIMER_V(wake_timer, GT911State, 2),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_gt911_sizes,
        &vmstate_gt911_esd,
        NULL,
    },
};

static void gt911_init(Object *obj)
{
    GT911State *s = GT911(obj);

    s->contact_size = 1;
    object_property_add_uint16_ptr(obj, "contact-size", &s->contact_size,
                                   OBJ_PROP_FLAG_READWRITE);
    object_property_set_description(obj, "contact-size",
                                    "Size reported for subsequent contacts "
                                    "(zero selects the default size of one)");
    qdev_init_gpio_in_named(DEVICE(s), gt911_reset_drive, "reset-drive", 1);
    qdev_init_gpio_in_named(DEVICE(s), gt911_int_drive, "int-drive", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->irq, "irq", 1);
    timer_init_ms(&s->timer, QEMU_CLOCK_VIRTUAL, gt911_report, s);
    timer_init_ms(&s->irq_timer, QEMU_CLOCK_VIRTUAL, gt911_repeat_irq, s);
    timer_init_ms(&s->wake_timer, QEMU_CLOCK_VIRTUAL, gt911_wake, s);
}

static void gt911_realize(DeviceState *dev, Error **errp)
{
    GT911State *s = GT911(dev);

    if (!s->panel_width || !s->panel_height) {
        error_setg(errp, "GT911 panel dimensions must be nonzero");
        return;
    }
    if (s->default_irq_mode > 3) {
        error_setg(errp, "GT911 default IRQ mode must be between 0 and 3");
        return;
    }
    if (s->sensor_id > 5) {
        error_setg(errp, "GT911 sensor-id must be between 0 and 5");
        return;
    }
    s->input = qemu_input_handler_register(dev, &gt911_input_handler);
}

static void gt911_unrealize(DeviceState *dev)
{
    GT911State *s = GT911(dev);

    timer_del(&s->timer);
    timer_del(&s->irq_timer);
    timer_del(&s->wake_timer);
    qemu_input_handler_unregister(s->input);
}

static const Property gt911_properties[] = {
    DEFINE_PROP_UINT16("width", GT911State, panel_width, 0),
    DEFINE_PROP_UINT16("height", GT911State, panel_height, 0),
    DEFINE_PROP_UINT16("firmware-version", GT911State, firmware_version, 0),
    DEFINE_PROP_UINT8("sensor-id", GT911State, sensor_id, 0),
    DEFINE_PROP_UINT8("default-irq-mode", GT911State, default_irq_mode, 0),
};

static void gt911_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    I2CSlaveClass *ic = I2C_SLAVE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "Goodix GT911 capacitive touchscreen";
    dc->realize = gt911_realize;
    dc->unrealize = gt911_unrealize;
    dc->vmsd = &vmstate_gt911;
    device_class_set_props(dc, gt911_properties);
    ic->event = gt911_event;
    ic->send = gt911_send;
    ic->recv = gt911_recv;
    rc->phases.hold = gt911_reset_hold;
}

static const TypeInfo gt911_type = {
    .name = TYPE_GT911,
    .parent = TYPE_I2C_SLAVE,
    .instance_size = sizeof(GT911State),
    .instance_init = gt911_init,
    .class_init = gt911_class_init,
};

static void gt911_register_types(void)
{
    type_register_static(&gt911_type);
}

type_init(gt911_register_types)
