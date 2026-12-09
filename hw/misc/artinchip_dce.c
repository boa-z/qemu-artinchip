#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "qemu/host-utils.h"
#include "qemu/rcu.h"
#include "qemu/units.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/sysbus.h"
#include "hw/misc/artinchip_dce.h"
#include "migration/vmstate.h"
#include "system/address-spaces.h"
#include <zlib.h>

#define DCE_CTL           0x000
#define DCE_CFG           0x004
#define DCE_IRQ_EN        0x008
#define DCE_IRQ_STATUS    0x00c
#define DCE_DATA_ADDR     0x010
#define DCE_DATA_LEN      0x014
#define DCE_RESULT        0x040
#define DCE_CRC_CFG       0x080
#define DCE_CRC_INIT      0x084
#define DCE_CRC_XOROUT    0x088
#define DCE_CRC_RESULT    0x0c0
#define DCE_SUM_RESULT    0x140
#define DCE_VERSION       0xffc
#define DCE_CRC           BIT(0)
#define DCE_SUM           BIT(1)
#define DCE_ADDRESS_ERROR BIT(24)
#define DCE_ALIGN_ERROR   BIT(25)
#define DCE_LENGTH_ERROR  BIT(26)
#define DCE_IRQ_MASK      (DCE_CRC | DCE_SUM | DCE_ADDRESS_ERROR | \
                           DCE_ALIGN_ERROR | DCE_LENGTH_ERROR)
#define DCE_OUTPUT_BITS   BIT(0)
#define DCE_INPUT_BITS    BIT(1)
#define DCE_INPUT_WORD    BIT(2)
#define DCE_INPUT_BYTES   BIT(3)
#define DCE_MAX_LEN       (256 * MiB)

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipDCEState, ARTINCHIP_DCE)

struct ArtInChipDCEState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clock;
    qemu_irq irq;
    uint32_t mode;
    uint32_t irq_enable;
    uint32_t irq_status;
    uint32_t address;
    uint32_t length;
    uint32_t crc_config;
    uint32_t crc_init;
    uint32_t crc_xorout;
    uint32_t crc_result;
    uint32_t sum_result;
};

static void dce_update_irq(void *opaque, ClockEvent event)
{
    ArtInChipDCEState *s = opaque;

    qemu_set_irq(s->irq, clock_is_enabled(s->clock) &&
                 (s->irq_enable & s->irq_status));
}

static uint32_t dce_calculate(ArtInChipDCEState *s)
{
    const MemTxAttrs attrs = { .memory = true };
    hwaddr translated = MAX(s->length, 1);
    hwaddr region_offset;
    MemoryRegion *region;
    uint32_t sum = 0;
    uint32_t crc = revbit32(s->crc_init) ^ UINT32_MAX;

    if (!(s->mode & (DCE_CRC | DCE_SUM))) {
        return 0;
    }
    if (s->address & 3) {
        return DCE_ALIGN_ERROR;
    }
    RCU_READ_LOCK_GUARD();
    region = address_space_translate(&address_space_memory, s->address,
                                     &region_offset, &translated, false,
                                     attrs);
    if (!memory_region_is_ram(region) || memory_region_is_ram_device(region)) {
        return DCE_ADDRESS_ERROR;
    }
    if (!s->length || s->length > DCE_MAX_LEN ||
        (uint64_t)s->address + s->length > (UINT64_C(1) << 32) ||
        translated < s->length) {
        return DCE_LENGTH_ERROR;
    }

    for (uint32_t done = 0; done < s->length; ) {
        uint8_t buffer[4096];
        unsigned count = MIN(sizeof(buffer), s->length - done);
        unsigned padded = ROUND_UP(count, 4);

        if (address_space_read(&address_space_memory,
                               (hwaddr)s->address + done, attrs,
                               buffer, count) != MEMTX_OK) {
            return DCE_LENGTH_ERROR;
        }
        memset(buffer + count, 0, padded - count);
        if (s->mode & DCE_SUM) {
            for (unsigned offset = 0; offset < padded; offset += 4) {
                sum += ldl_le_p(buffer + offset);
            }
        }
        if (s->mode & DCE_CRC) {
            for (unsigned offset = 0; offset < padded; offset += 4) {
                uint32_t word = ldl_le_p(buffer + offset);

                if (s->crc_config & DCE_INPUT_BYTES) {
                    word = bswap32(word);
                }
                if (s->crc_config & DCE_INPUT_WORD) {
                    word = revbit32(word);
                }
                stl_be_p(buffer + offset, word);
            }
            if (!(s->crc_config & DCE_INPUT_BITS)) {
                for (unsigned offset = 0; offset < padded; offset++) {
                    buffer[offset] = revbit8(buffer[offset]);
                }
            }
            crc = crc32(crc, buffer, padded);
        }
        done += count;
    }
    if (s->mode & DCE_CRC) {
        crc ^= UINT32_MAX;
        if (!(s->crc_config & DCE_OUTPUT_BITS)) {
            crc = revbit32(crc);
        }
        s->crc_result = crc ^ s->crc_xorout;
    }
    if (s->mode & DCE_SUM) {
        s->sum_result = sum;
    }
    return s->mode & (DCE_CRC | DCE_SUM);
}

static uint64_t dce_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipDCEState *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return 0;
    }
    switch (offset) {
    case DCE_CFG:        return s->mode;
    case DCE_IRQ_EN:     return s->irq_enable;
    case DCE_IRQ_STATUS: return s->irq_status;
    case DCE_DATA_ADDR:  return s->address;
    case DCE_DATA_LEN:   return s->length;
    case DCE_CRC_CFG:    return s->crc_config;
    case DCE_CRC_INIT:   return s->crc_init;
    case DCE_CRC_XOROUT: return s->crc_xorout;
    case DCE_CRC_RESULT: return s->crc_result;
    case DCE_SUM_RESULT: return s->sum_result;
    case DCE_RESULT:
        return s->mode & DCE_CRC ? s->crc_result : s->sum_result;
    case DCE_VERSION:    return 0x100;
    default:             return 0;
    }
}

static void dce_write(void *opaque, hwaddr offset, uint64_t value,
                      unsigned size)
{
    ArtInChipDCEState *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    switch (offset) {
    case DCE_CTL:
        if (value & 1) {
            s->irq_status |= dce_calculate(s);
        }
        break;
    case DCE_CFG:
        s->mode = value & 0xf;
        break;
    case DCE_IRQ_EN:
        s->irq_enable = value & DCE_IRQ_MASK;
        break;
    case DCE_IRQ_STATUS:
        s->irq_status &= ~value;
        break;
    case DCE_DATA_ADDR:
        s->address = value;
        break;
    case DCE_DATA_LEN:
        s->length = value & MAKE_64BIT_MASK(0, 29);
        break;
    case DCE_CRC_CFG:
        s->crc_config = value & 0xf;
        break;
    case DCE_CRC_INIT:
        s->crc_init = value;
        break;
    case DCE_CRC_XOROUT:
        s->crc_xorout = value;
        break;
    }
    dce_update_irq(s, ClockUpdate);
}

static const MemoryRegionOps dce_ops = {
    .read = dce_read,
    .write = dce_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

static void dce_reset(Object *obj, ResetType type)
{
    ArtInChipDCEState *s = ARTINCHIP_DCE(obj);

    s->mode = 0;
    s->irq_enable = 0;
    s->irq_status = 0;
    s->address = 0;
    s->length = 0;
    s->crc_config = 0xb;
    s->crc_init = UINT32_MAX;
    s->crc_xorout = UINT32_MAX;
    s->crc_result = 0;
    s->sum_result = 0;
    dce_update_irq(s, ClockUpdate);
}

static void dce_reset_in(void *opaque, int line, int level)
{
    if (level) {
        device_cold_reset(DEVICE(opaque));
    }
}

static void dce_init(Object *obj)
{
    ArtInChipDCEState *s = ARTINCHIP_DCE(obj);

    s->clock = qdev_init_clock_in(DEVICE(s), "clock", dce_update_irq, s,
                                  ClockUpdate);
    qdev_init_gpio_in_named(DEVICE(s), dce_reset_in, "reset", 1);
    memory_region_init_io(&s->mmio, obj, &dce_ops, s, TYPE_ARTINCHIP_DCE,
                          0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
}

static int dce_post_load(void *opaque, int version_id)
{
    dce_update_irq(opaque, ClockUpdate);
    return 0;
}

static const VMStateDescription vmstate_dce = {
    .name = TYPE_ARTINCHIP_DCE,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = dce_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_CLOCK(clock, ArtInChipDCEState),
        VMSTATE_UINT32(mode, ArtInChipDCEState),
        VMSTATE_UINT32(irq_enable, ArtInChipDCEState),
        VMSTATE_UINT32(irq_status, ArtInChipDCEState),
        VMSTATE_UINT32(address, ArtInChipDCEState),
        VMSTATE_UINT32(length, ArtInChipDCEState),
        VMSTATE_UINT32(crc_config, ArtInChipDCEState),
        VMSTATE_UINT32(crc_init, ArtInChipDCEState),
        VMSTATE_UINT32(crc_xorout, ArtInChipDCEState),
        VMSTATE_UINT32(crc_result, ArtInChipDCEState),
        VMSTATE_UINT32(sum_result, ArtInChipDCEState),
        VMSTATE_END_OF_LIST()
    },
};

static void dce_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "ArtInChip data check engine";
    dc->vmsd = &vmstate_dce;
    RESETTABLE_CLASS(klass)->phases.hold = dce_reset;
}

static const TypeInfo dce_types[] = {
    {
        .name = TYPE_ARTINCHIP_DCE,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipDCEState),
        .instance_init = dce_init,
        .class_init = dce_class_init,
    },
};

DEFINE_TYPES(dce_types)
