/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/timer.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/i2c/i2c.h"
#include "migration/vmstate.h"

#define TYPE_AW86233 "aw86233"
OBJECT_DECLARE_SIMPLE_TYPE(AW86233State, AW86233)

#define AW_RESET       0x00
#define AW_SYSST       0x01
#define AW_SYSINT      0x02
#define AW_PLAY_MODE   0x08
#define AW_PLAY        0x09
#define AW_WAVE_FIRST  0x0a
#define AW_LOOP_FIRST  0x12
#define AW_CONT_CONFIG 0x17
#define AW_F0_HIGH     0x24
#define AW_F0_LOW      0x25
#define AW_STATE       0x3f
#define AW_RAM_HIGH    0x40
#define AW_RAM_LOW     0x41
#define AW_RAM_DATA    0x42
#define AW_SYSCTRL     0x45
#define AW_ID_HIGH     0x57
#define AW_QUALIFIED   0x64
#define AW_ID_LOW      0x69
#define AW_REG_LAST    0x77
#define AW_RAM_SIZE    (1 << 14)
#define AW_RAM_ENABLE  BIT(2)
#define AW_F0_DETECT   BIT(5)
#define AW_STOP        BIT(1)
#define AW_GO          BIT(0)
#define AW_DONE        BIT(0)

struct AW86233State {
    I2CSlave parent_obj;
    QEMUTimer finish_timer;
    qemu_irq active;
    uint8_t regs[AW_REG_LAST + 1];
    uint8_t ram[AW_RAM_SIZE];
    uint8_t pointer;
    uint8_t play_state;
    bool address_next;
    uint16_t f0_tenths_hz;
};

static void aw86233_stop(AW86233State *s)
{
    timer_del(&s->finish_timer);
    s->play_state = 0;
    qemu_set_irq(s->active, 0);
}

static void aw86233_finish(void *opaque)
{
    AW86233State *s = opaque;

    aw86233_stop(s);
    s->regs[AW_SYSST] |= AW_DONE;
    s->regs[AW_SYSINT] |= AW_DONE;
}

static void aw86233_start(AW86233State *s)
{
    unsigned mode = s->regs[AW_PLAY_MODE] & 3;
    bool measure = s->regs[AW_CONT_CONFIG] & AW_F0_DETECT;
    bool loop = (s->regs[AW_LOOP_FIRST] >> 4) == 15;

    aw86233_stop(s);
    if (mode != 0 && mode != 2) {
        return;
    }
    if (mode == 0 && !s->regs[AW_WAVE_FIRST]) {
        return;
    }
    s->regs[AW_SYSST] &= ~AW_DONE;
    s->regs[AW_SYSINT] &= ~AW_DONE;
    s->play_state = mode == 0 ? 7 : 6;
    qemu_set_irq(s->active, 1);
    /* Provide completion for finite RAM playback and resonance detection. */
    if (measure || (mode == 0 && !loop)) {
        timer_mod(&s->finish_timer, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 20);
    }
}

static void aw86233_reset(Object *obj, ResetType type)
{
    AW86233State *s = AW86233(obj);

    aw86233_stop(s);
    memset(s->regs, 0, sizeof(s->regs));
    memset(s->ram, 0, sizeof(s->ram));
    s->pointer = 0;
    s->address_next = true;
}

static unsigned aw86233_ram_next(AW86233State *s)
{
    unsigned addr = (s->regs[AW_RAM_HIGH] << 8) | s->regs[AW_RAM_LOW];
    unsigned next = (addr + 1) & (AW_RAM_SIZE - 1);

    s->regs[AW_RAM_HIGH] = next >> 8;
    s->regs[AW_RAM_LOW] = next;
    return addr & (AW_RAM_SIZE - 1);
}

static int aw86233_event(I2CSlave *slave, enum i2c_event event)
{
    if (event == I2C_START_SEND) {
        AW86233(slave)->address_next = true;
    }
    return 0;
}

static uint8_t aw86233_reg_next(AW86233State *s)
{
    uint8_t reg = s->pointer;

    if (reg != AW_RAM_DATA) {
        s->pointer++;
    }
    return reg;
}

static int aw86233_send(I2CSlave *slave, uint8_t value)
{
    AW86233State *s = AW86233(slave);
    uint8_t reg;

    if (s->address_next) {
        s->pointer = value;
        s->address_next = false;
        return 0;
    }
    reg = aw86233_reg_next(s);
    switch (reg) {
    case AW_RESET:
        if (value == 0xaa) {
            aw86233_reset(OBJECT(s), RESET_TYPE_COLD);
        }
        break;
    case AW_PLAY:
        if (value & AW_STOP) {
            aw86233_stop(s);
        } else if (value & AW_GO) {
            aw86233_start(s);
        }
        break;
    case AW_RAM_HIGH:
        s->regs[reg] = value & 0x3f;
        break;
    case AW_RAM_DATA:
        if (s->regs[AW_SYSCTRL] & AW_RAM_ENABLE) {
            s->ram[aw86233_ram_next(s)] = value;
        }
        break;
    case AW_SYSST:
    case AW_SYSINT:
    case AW_STATE:
    case AW_F0_HIGH:
    case AW_F0_LOW:
    case AW_ID_HIGH:
    case AW_ID_LOW:
    case AW_QUALIFIED:
        break;
    default:
        if (reg <= AW_REG_LAST) {
            s->regs[reg] = value;
        }
        break;
    }
    return 0;
}

static uint8_t aw86233_recv(I2CSlave *slave)
{
    AW86233State *s = AW86233(slave);
    uint8_t reg = aw86233_reg_next(s);
    uint8_t status;
    unsigned f0_code = MIN(UINT16_MAX, 3840000u / MAX(s->f0_tenths_hz, 1));

    switch (reg) {
    case AW_SYSINT:
        status = s->regs[reg];
        s->regs[reg] = 0;
        return status;
    case AW_ID_HIGH:
        return 0x23;
    case AW_ID_LOW:
        return 0x30;
    case AW_QUALIFIED:
        return 0x80;
    case AW_F0_HIGH:
        return f0_code >> 8;
    case AW_F0_LOW:
        return f0_code;
    case AW_STATE:
        return s->play_state;
    case AW_RAM_DATA:
        return s->regs[AW_SYSCTRL] & AW_RAM_ENABLE ?
               s->ram[aw86233_ram_next(s)] : 0;
    default:
        return reg <= AW_REG_LAST ? s->regs[reg] : 0;
    }
}

static int aw86233_post_load(void *opaque, int version)
{
    AW86233State *s = opaque;

    qemu_set_irq(s->active, s->play_state != 0);
    return 0;
}

static const VMStateDescription vmstate_aw86233 = {
    .name = TYPE_AW86233,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = aw86233_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_I2C_SLAVE(parent_obj, AW86233State),
        VMSTATE_UINT8_ARRAY(regs, AW86233State, AW_REG_LAST + 1),
        VMSTATE_UINT8_ARRAY(ram, AW86233State, AW_RAM_SIZE),
        VMSTATE_UINT8(pointer, AW86233State),
        VMSTATE_UINT8(play_state, AW86233State),
        VMSTATE_BOOL(address_next, AW86233State),
        VMSTATE_TIMER(finish_timer, AW86233State),
        VMSTATE_END_OF_LIST()
    },
};

static void aw86233_init(Object *obj)
{
    AW86233State *s = AW86233(obj);

    timer_init_ms(&s->finish_timer, QEMU_CLOCK_VIRTUAL, aw86233_finish, s);
    qdev_init_gpio_out_named(DEVICE(s), &s->active, "active", 1);
}

static void aw86233_finalize(Object *obj)
{
    timer_del(&AW86233(obj)->finish_timer);
}

static const Property aw86233_properties[] = {
    DEFINE_PROP_UINT16("f0-tenths-hz", AW86233State, f0_tenths_hz, 1700),
};

static void aw86233_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    I2CSlaveClass *isc = I2C_SLAVE_CLASS(klass);

    dc->desc = "Awinic AW86233 haptic controller";
    dc->vmsd = &vmstate_aw86233;
    device_class_set_props(dc, aw86233_properties);
    RESETTABLE_CLASS(klass)->phases.hold = aw86233_reset;
    isc->event = aw86233_event;
    isc->send = aw86233_send;
    isc->recv = aw86233_recv;
}

static const TypeInfo aw86233_types[] = {{
    .name = TYPE_AW86233,
    .parent = TYPE_I2C_SLAVE,
    .instance_size = sizeof(AW86233State),
    .instance_init = aw86233_init,
    .instance_finalize = aw86233_finalize,
    .class_init = aw86233_class_init,
} };

DEFINE_TYPES(aw86233_types)
