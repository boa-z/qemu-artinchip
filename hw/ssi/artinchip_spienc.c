#include "qemu/osdep.h"
#include "qapi/error.h"
#include "crypto/aes.h"
#include "crypto/secret_common.h"
#include "hw/core/clock.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/ssi/artinchip_spienc.h"
#include "migration/vmstate.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"

#define SPIE_CTL 0x000
#define SPIE_ICR 0x004
#define SPIE_ISR 0x008
#define SPIE_KCNT 0x00c
#define SPIE_OCNT 0x010
#define SPIE_ADDR 0x014
#define SPIE_TWEAK 0x018
#define SPIE_CPOS 0x01c
#define SPIE_CLEN 0x020
#define SPIE_VER 0xffc

#define CTL_START BIT(0)
#define CTL_XIP BIT(16)
#define CTL_MASK (CTL_START | (3 << 12) | CTL_XIP)
#define IRQ_KEY_GEN BIT(0)
#define IRQ_FINISHED BIT(1)
#define IRQ_EMPTY BIT(2)
#define IRQ_HALF_EMPTY BIT(3)
#define IRQ_UNDERFLOW BIT(4)
#define IRQ_MASK 0x3f

struct ArtInChipSPIEncState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *bus_clock;
    Clock *module_clock;
    qemu_irq irq;
    char *key_secret;
    AES_KEY key;
    bool has_key;
    uint8_t nonce[8];
    uint8_t key_stream[16];
    uint32_t cached_block;
    bool cache_valid;
    bool key_ready;
    uint32_t ctl;
    uint32_t icr;
    uint32_t isr;
    uint32_t kcnt;
    uint32_t ocnt;
    uint32_t addr;
    uint32_t tweak;
    uint32_t cpos;
    uint32_t clen;
    uint32_t empty_count;
};

static bool spienc_enabled(ArtInChipSPIEncState *s)
{
    return clock_is_enabled(s->bus_clock) && clock_is_enabled(s->module_clock);
}

static void spienc_update_irq(ArtInChipSPIEncState *s)
{
    qemu_set_irq(s->irq, clock_is_enabled(s->bus_clock) && (s->icr & s->isr));
}

static void spienc_prepare(ArtInChipSPIEncState *s)
{
    unsigned selected = extract32(s->ctl, 12, 2);

    if (!s->key_ready && s->has_key && s->clen && spienc_enabled(s) &&
        (s->ctl & (CTL_START | CTL_XIP)) == CTL_START &&
        (selected == 1 || selected == 2)) {
        s->key_ready = true;
        s->isr |= IRQ_KEY_GEN;
    }
}

static void spienc_clock_update(void *opaque, ClockEvent event)
{
    ArtInChipSPIEncState *s = opaque;

    spienc_prepare(s);
    spienc_update_irq(s);
}

static bool spienc_mask(ArtInChipSPIEncState *s, uint32_t address,
                        uint8_t *mask)
{
    uint32_t block = address / sizeof(s->key_stream);
    uint8_t counter[16];

    if (!s->has_key) {
        s->isr |= IRQ_UNDERFLOW;
        spienc_update_irq(s);
        return false;
    }
    if (!s->cache_valid || s->cached_block != block) {
        memcpy(counter, s->nonce, sizeof(s->nonce));
        stl_le_p(counter + 8, s->tweak);
        stl_be_p(counter + 12, block);
        AES_encrypt(counter, s->key_stream, &s->key);
        s->cached_block = block;
        s->cache_valid = true;
    }
    *mask = s->key_stream[address % sizeof(s->key_stream)];
    return true;
}

static void spienc_reset_counts(ArtInChipSPIEncState *s)
{
    s->kcnt = 0;
    s->ocnt = 0;
    s->empty_count = 0;
}

static void spienc_finish(ArtInChipSPIEncState *s)
{
    s->isr |= IRQ_FINISHED;
    if (s->empty_count > s->kcnt / 2) {
        s->isr |= IRQ_HALF_EMPTY;
        if (s->empty_count == s->kcnt) {
            s->isr |= IRQ_EMPTY;
        }
    }
    spienc_update_irq(s);
}

bool artinchip_spienc_next(ArtInChipSPIEncState *s, unsigned bus,
                           uint8_t *mask)
{
    uint32_t position;

    if (!s || !spienc_enabled(s) ||
        (s->ctl & (CTL_START | CTL_XIP)) != CTL_START ||
        extract32(s->ctl, 12, 2) != bus + 1) {
        return false;
    }
    position = s->ocnt++;
    if (position < s->cpos || s->kcnt >= s->clen ||
        !spienc_mask(s, s->addr + s->kcnt, mask)) {
        return false;
    }
    s->kcnt++;
    return true;
}

void artinchip_spienc_byte_done(ArtInChipSPIEncState *s, bool receive,
                                uint8_t raw)
{
    if (receive && raw == 0xff) {
        s->empty_count++;
    }
    if (s->kcnt == s->clen) {
        spienc_finish(s);
    }
}

bool artinchip_spienc_xip_begin(ArtInChipSPIEncState *s)
{
    if (!s || !spienc_enabled(s) || !(s->ctl & CTL_XIP)) {
        return false;
    }
    spienc_reset_counts(s);
    return true;
}

uint8_t artinchip_spienc_xip_byte(ArtInChipSPIEncState *s, uint32_t address,
                                 uint8_t value)
{
    uint8_t mask;

    s->ocnt++;
    if (!spienc_mask(s, address, &mask)) {
        return value;
    }
    s->kcnt++;
    s->empty_count += value == 0xff;
    s->isr |= IRQ_KEY_GEN;
    return value ^ mask;
}

void artinchip_spienc_xip_end(ArtInChipSPIEncState *s)
{
    if (s->kcnt) {
        spienc_finish(s);
    }
}

static uint64_t spienc_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipSPIEncState *s = opaque;

    if (!clock_is_enabled(s->bus_clock)) {
        return 0;
    }
    switch (offset) {
    case SPIE_CTL:
        return s->ctl;
    case SPIE_ICR:
        return s->icr;
    case SPIE_ISR:
        return s->isr;
    case SPIE_KCNT:
        return s->kcnt;
    case SPIE_OCNT:
        return s->ocnt;
    case SPIE_ADDR:
        return s->addr;
    case SPIE_TWEAK:
        return s->tweak;
    case SPIE_CPOS:
        return s->cpos;
    case SPIE_CLEN:
        return s->clen;
    case SPIE_VER:
        return 0x101;
    default:
        return 0;
    }
}

static void spienc_write(void *opaque, hwaddr offset, uint64_t value,
                         unsigned size)
{
    ArtInChipSPIEncState *s = opaque;

    if (!clock_is_enabled(s->bus_clock)) {
        return;
    }
    switch (offset) {
    case SPIE_CTL:
        if ((value & CTL_START) && !(s->ctl & CTL_START)) {
            spienc_reset_counts(s);
        }
        if ((value ^ s->ctl) & CTL_MASK) {
            s->key_ready = false;
        }
        s->ctl = value & CTL_MASK;
        break;
    case SPIE_ICR:
        s->icr = value & IRQ_MASK;
        break;
    case SPIE_ISR:
        s->isr &= ~(value & IRQ_MASK);
        break;
    case SPIE_ADDR:
        s->addr = value;
        break;
    case SPIE_TWEAK:
        s->tweak = value;
        s->cache_valid = false;
        break;
    case SPIE_CPOS:
        s->cpos = value;
        break;
    case SPIE_CLEN:
        s->clen = value;
        break;
    }
    spienc_prepare(s);
    spienc_update_irq(s);
}

static const MemoryRegionOps spienc_ops = {
    .read = spienc_read,
    .write = spienc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void spienc_reset(Object *obj, ResetType type)
{
    ArtInChipSPIEncState *s = ARTINCHIP_SPIENC(obj);

    s->ctl = 0;
    s->icr = 0;
    s->isr = 0;
    s->addr = 0;
    s->tweak = 0;
    s->cpos = 0;
    s->clen = 0;
    s->cache_valid = false;
    s->key_ready = false;
    spienc_reset_counts(s);
    spienc_update_irq(s);
}

static void spienc_reset_input(void *opaque, int line, int level)
{
    if (level) {
        spienc_reset(OBJECT(opaque), RESET_TYPE_COLD);
    }
}

static void spienc_realize(DeviceState *dev, Error **errp)
{
    ArtInChipSPIEncState *s = ARTINCHIP_SPIENC(dev);
    g_autofree uint8_t *data = NULL;
    size_t length;

    if (!s->key_secret ||
        qcrypto_secret_lookup(s->key_secret, &data, &length, errp) < 0) {
        return;
    }
    if (length != 16 + sizeof(s->nonce)) {
        error_setg(errp, "SPI ENC requires a 16-byte key followed by an "
                   "8-byte nonce");
        return;
    }
    if (AES_set_encrypt_key(data, 128, &s->key)) {
        error_setg(errp, "Could not initialize the SPI ENC AES-128 key");
        return;
    }
    memcpy(s->nonce, data + 16, sizeof(s->nonce));
    s->has_key = true;
}

static void spienc_init(Object *obj)
{
    ArtInChipSPIEncState *s = ARTINCHIP_SPIENC(obj);

    s->bus_clock = qdev_init_clock_in(DEVICE(obj), "bus-clock",
                                     spienc_clock_update, s, ClockUpdate);
    s->module_clock = qdev_init_clock_in(DEVICE(obj), "clock",
                                        spienc_clock_update, s, ClockUpdate);
    qdev_init_gpio_in_named(DEVICE(obj), spienc_reset_input, "reset", 1);
    memory_region_init_io(&s->mmio, obj, &spienc_ops, s, TYPE_ARTINCHIP_SPIENC,
                          0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
}

static int spienc_post_load(void *opaque, int version_id)
{
    ArtInChipSPIEncState *s = opaque;

    s->cache_valid = false;
    spienc_update_irq(s);
    return 0;
}

static const VMStateDescription vmstate_spienc = {
    .name = TYPE_ARTINCHIP_SPIENC,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = spienc_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(ctl, ArtInChipSPIEncState),
        VMSTATE_UINT32(icr, ArtInChipSPIEncState),
        VMSTATE_UINT32(isr, ArtInChipSPIEncState),
        VMSTATE_UINT32(kcnt, ArtInChipSPIEncState),
        VMSTATE_UINT32(ocnt, ArtInChipSPIEncState),
        VMSTATE_UINT32(addr, ArtInChipSPIEncState),
        VMSTATE_UINT32(tweak, ArtInChipSPIEncState),
        VMSTATE_UINT32(cpos, ArtInChipSPIEncState),
        VMSTATE_UINT32(clen, ArtInChipSPIEncState),
        VMSTATE_UINT32(empty_count, ArtInChipSPIEncState),
        VMSTATE_BOOL(key_ready, ArtInChipSPIEncState),
        VMSTATE_END_OF_LIST()
    },
};

static const Property spienc_properties[] = {
    DEFINE_PROP_STRING("key-secret", ArtInChipSPIEncState, key_secret),
};

static void spienc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = spienc_realize;
    dc->vmsd = &vmstate_spienc;
    dc->user_creatable = false;
    rc->phases.hold = spienc_reset;
    device_class_set_props(dc, spienc_properties);
}

static const TypeInfo spienc_info = {
    .name = TYPE_ARTINCHIP_SPIENC,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ArtInChipSPIEncState),
    .instance_init = spienc_init,
    .class_init = spienc_class_init,
};

static void spienc_register_types(void)
{
    type_register_static(&spienc_info);
}

type_init(spienc_register_types)
