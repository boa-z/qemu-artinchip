/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#ifdef CONFIG_ARTINCHIP_CE_RSA
#include <gmp.h>
#endif
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "qemu/units.h"
#include "crypto/aes.h"
#include "crypto/aes-helpers.h"
#include "hw/core/clock.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/sysbus.h"
#include "hw/misc/artinchip_ce.h"
#include "migration/vmstate.h"
#include "system/address-spaces.h"
#include "system/dma.h"
#include "trace.h"

#define CE_IRQ_CTL      0x000
#define CE_IRQ_STA      0x004
#define CE_TASK_ADDR    0x008
#define CE_TASK_CTL     0x00c
#define CE_TASK_STA     0x010
#define CE_TASK_ERR     0x014
#define CE_VERSION      0xffc
#define CE_LOAD         BIT(31)
#define CE_IRQ_MASK     7

#define CE_AES_ECB      0x00
#define CE_AES_CBC      0x01
#define CE_AES_CTR      0x02
#define CE_AES_XTS      0x03
#define CE_RSA          0x30
#define CE_BAD_ALG      BIT(0)
#define CE_BAD_LEN      BIT(1)
#define CE_BAD_ADDR     BIT(2)
#define CE_UNALIGNED    BIT(3)
#define CE_BAD_KEY      BIT(4)

#define CE_DESC_SIZE    64
#define CE_DESC_LIMIT   256
#define CE_DATA_LIMIT   MiB
#define CE_RSA_LIMIT    256
#define CE_DATA_FIRST   BIT(0)
#define CE_DATA_LAST    BIT(1)

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipCE, ARTINCHIP_CE)

struct ArtInChipCE {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Clock *clock;
    qemu_irq irq;
    uint32_t irq_enable;
    uint32_t irq_status;
    uint32_t task_addr;
    uint32_t task_ctl;
    uint32_t task_error;
};

typedef struct CETask {
    uint32_t config;
    uint32_t key;
    uint32_t param;
    uint32_t counter_out;
    uint32_t flags;
    uint32_t input;
    uint32_t input_len;
    uint32_t output;
    uint32_t output_len;
    uint32_t next;
} CETask;

static const MemTxAttrs ce_dma_attrs = { .memory = true };

static bool ce_dma_read(uint32_t addr, void *buf, size_t len)
{
    return (uint64_t)addr + len <= (UINT64_C(1) << 32) &&
           dma_memory_read(&address_space_memory, addr, buf, len,
                           ce_dma_attrs) == MEMTX_OK;
}

static bool ce_dma_write(uint32_t addr, const void *buf, size_t len)
{
    return (uint64_t)addr + len <= (UINT64_C(1) << 32) &&
           dma_memory_write(&address_space_memory, addr, buf, len,
                            ce_dma_attrs) == MEMTX_OK;
}

static unsigned ce_read_task(uint32_t address, CETask *task)
{
    uint8_t desc[CE_DESC_SIZE];

    if (address & 7) {
        return CE_UNALIGNED;
    }
    if (!ce_dma_read(address, desc, sizeof(desc))) {
        return CE_BAD_ADDR;
    }
    *task = (CETask) {
        .config = ldl_le_p(desc),
        .key = ldl_le_p(desc + 4),
        .param = ldl_le_p(desc + 8),
        .counter_out = ldl_le_p(desc + 12),
        .flags = ldl_le_p(desc + 36),
        .input = ldl_le_p(desc + 44),
        .input_len = ldl_le_p(desc + 48),
        .output = ldl_le_p(desc + 52),
        .output_len = ldl_le_p(desc + 56),
        .next = ldl_le_p(desc + 60),
    };
    return 0;
}

static unsigned ce_aes(const CETask *task, unsigned alg, size_t remaining,
                       bool first, uint8_t tweak[AES_BLOCK_SIZE])
{
    unsigned key_size = extract32(task->config, 20, 4);
    bool decrypt = task->config & BIT(8);
    bool ctr = alg == CE_AES_CTR;
    bool xts = alg == CE_AES_XTS;
    g_autofree uint8_t *buffer = NULL;
    uint8_t key[64], iv[AES_BLOCK_SIZE];
    unsigned key_len;
    AES_KEY expanded;

    if (extract32(task->config, 16, 4)) {
        return CE_BAD_ALG;
    }
    if (key_size < 1 || key_size > 3) {
        return CE_BAD_KEY;
    }
    if (!task->input_len || task->input_len > remaining ||
        task->input_len != task->output_len || task->input_len % 16) {
        return CE_BAD_LEN;
    }
    if (xts && ((!!(task->flags & CE_DATA_FIRST) != first) ||
                (!!(task->flags & CE_DATA_LAST) != !task->next))) {
        return CE_BAD_LEN;
    }
    key_len = 8 * (key_size + 1);
    if (!ce_dma_read(task->key, key, xts && first ? 2 * key_len : key_len)) {
        return CE_BAD_ADDR;
    }
    if ((ctr || alg == CE_AES_CBC || (xts && first)) &&
        !ce_dma_read(task->param, iv, sizeof(iv))) {
        return CE_BAD_ADDR;
    }
    buffer = g_malloc(task->input_len);
    if (!ce_dma_read(task->input, buffer, task->input_len)) {
        return CE_BAD_ADDR;
    }
    if (xts && first) {
        AES_set_encrypt_key(key + key_len, key_len * 8, &expanded);
        AES_encrypt(iv, tweak, &expanded);
    }
    if (decrypt && !ctr) {
        AES_set_decrypt_key(key, key_len * 8, &expanded);
    } else {
        AES_set_encrypt_key(key, key_len * 8, &expanded);
    }
    for (size_t offset = 0; offset < task->input_len; offset += 16) {
        uint8_t *block = buffer + offset;

        if (ctr) {
            AES_ctr_encrypt(block, block, iv, &expanded);
            for (unsigned byte = sizeof(iv); byte > 0; byte--) {
                if (++iv[byte - 1]) {
                    break;
                }
            }
        } else if (xts) {
            if (decrypt) {
                AES_xts_decrypt(block, block, tweak, &expanded);
            } else {
                AES_xts_encrypt(block, block, tweak, &expanded);
            }
            AES_xts_prep_next_tweak(tweak);
        } else if (alg == CE_AES_CBC) {
            if (decrypt) {
                uint8_t plaintext[AES_BLOCK_SIZE];

                AES_cbc_decrypt(block, plaintext, iv, &expanded);
                memcpy(block, plaintext, sizeof(plaintext));
            } else {
                AES_cbc_encrypt(block, block, iv, &expanded);
            }
        } else if (decrypt) {
            AES_decrypt(block, block, &expanded);
        } else {
            AES_encrypt(block, block, &expanded);
        }
    }
    if (!ce_dma_write(task->output, buffer, task->output_len) ||
        (ctr && !ce_dma_write(task->counter_out, iv, sizeof(iv)))) {
        return CE_BAD_ADDR;
    }
    return 0;
}

static unsigned ce_rsa(const CETask *task)
{
#ifdef CONFIG_ARTINCHIP_CE_RSA
    unsigned size_code = extract32(task->config, 20, 4);
    unsigned len, error = CE_BAD_KEY;
    uint8_t modulus[CE_RSA_LIMIT], exponent[CE_RSA_LIMIT], data[CE_RSA_LIMIT];
    mpz_t number, power, mod;

    if (size_code < 4 || size_code > 6) {
        return CE_BAD_KEY;
    }
    len = 64U << (size_code - 4);
    if (task->input_len != len || task->output_len != len || task->next) {
        return CE_BAD_LEN;
    }
    if (!ce_dma_read(task->key, modulus, len) ||
        !ce_dma_read(task->param, exponent, len) ||
        !ce_dma_read(task->input, data, len)) {
        return CE_BAD_ADDR;
    }

    mpz_inits(number, power, mod, NULL);
    mpz_import(mod, len, -1, 1, 0, 0, modulus);
    mpz_import(power, len, -1, 1, 0, 0, exponent);
    mpz_import(number, len, -1, 1, 0, 0, data);
    if (mpz_cmp_ui(mod, 1) > 0 && mpz_odd_p(mod) && mpz_sgn(power) > 0) {
        mpz_powm_sec(number, number, power, mod);
        memset(data, 0, len);
        mpz_export(data, NULL, -1, 1, 0, 0, number);
        error = ce_dma_write(task->output, data, len) ? 0 : CE_BAD_ADDR;
    }
    mpz_clears(number, power, mod, NULL);
    return error;
#else
    return CE_BAD_ALG;
#endif
}

static unsigned ce_execute(unsigned alg, uint32_t address)
{
    uint8_t tweak[AES_BLOCK_SIZE];
    size_t remaining = CE_DATA_LIMIT;

    if (alg > CE_AES_XTS && alg != CE_RSA) {
        return CE_BAD_ALG;
    }
    for (unsigned count = 0; count < CE_DESC_LIMIT; count++) {
        CETask task;
        unsigned error = ce_read_task(address, &task);

        if (error) {
            return error;
        }
        if (extract32(task.config, 0, 8) != alg) {
            return CE_BAD_ALG;
        }
        if (alg == CE_RSA) {
            return ce_rsa(&task);
        }
        error = ce_aes(&task, alg, remaining, count == 0, tweak);
        if (error || !task.next) {
            return error;
        }
        address = task.next;
        remaining -= task.input_len;
    }
    return CE_BAD_LEN;
}

static unsigned ce_unit(unsigned alg)
{
    if (alg >= 0x30 && alg < 0x40) {
        return 2;
    }
    return alg >= 0x40 && alg < 0x50 ? 1 : 0;
}

static void ce_update_irq(ArtInChipCE *s)
{
    qemu_set_irq(s->irq, clock_is_enabled(s->clock) &&
                 (s->irq_enable & s->irq_status));
}

static uint64_t ce_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipCE *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return 0;
    }
    switch (offset) {
    case CE_IRQ_CTL:
        return s->irq_enable;
    case CE_IRQ_STA:
        return s->irq_status;
    case CE_TASK_ADDR:
        return s->task_addr;
    case CE_TASK_CTL:
        return s->task_ctl;
    case CE_TASK_STA:
        return 0x00ffffff;
    case CE_TASK_ERR:
        return s->task_error;
    case CE_VERSION:
        return 0x100;
    default:
        return 0;
    }
}

static void ce_write(void *opaque, hwaddr offset, uint64_t value, unsigned size)
{
    ArtInChipCE *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    switch (offset) {
    case CE_IRQ_CTL:
        s->irq_enable = value & CE_IRQ_MASK;
        break;
    case CE_IRQ_STA:
        s->irq_status &= ~(value & CE_IRQ_MASK);
        break;
    case CE_TASK_ADDR:
        s->task_addr = value;
        break;
    case CE_TASK_CTL:
        s->task_ctl = value & 0xff;
        if (value & CE_LOAD) {
            unsigned alg = s->task_ctl;
            unsigned unit = ce_unit(alg);
            unsigned error = ce_execute(alg, s->task_addr);

            trace_artinchip_ce_task(alg, s->task_addr, error);
            s->task_error = deposit32(s->task_error, 8 * unit, 8, error);
            s->irq_status |= BIT(unit);
        }
        break;
    }
    ce_update_irq(s);
}

static const MemoryRegionOps ce_ops = {
    .read = ce_read,
    .write = ce_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void ce_clock_changed(void *opaque, ClockEvent event)
{
    ce_update_irq(opaque);
}

static void ce_reset_in(void *opaque, int index, int level)
{
    if (level) {
        device_cold_reset(opaque);
    }
}

static void ce_reset(Object *obj, ResetType type)
{
    ArtInChipCE *s = ARTINCHIP_CE(obj);

    s->irq_enable = 0;
    s->irq_status = 0;
    s->task_addr = 0;
    s->task_ctl = 0;
    s->task_error = 0;
    ce_update_irq(s);
}

static void ce_init(Object *obj)
{
    ArtInChipCE *s = ARTINCHIP_CE(obj);

    s->clock = qdev_init_clock_in(DEVICE(obj), "clock", ce_clock_changed, s,
                                  ClockUpdate);
    qdev_init_gpio_in_named(DEVICE(obj), ce_reset_in, "reset", 1);
    memory_region_init_io(&s->mmio, obj, &ce_ops, s,
                          TYPE_ARTINCHIP_CE, 4 * KiB);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
}

static int ce_post_load(void *opaque, int version)
{
    ce_update_irq(opaque);
    return 0;
}

static const VMStateDescription vmstate_ce = {
    .name = TYPE_ARTINCHIP_CE,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = ce_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_CLOCK(clock, ArtInChipCE),
        VMSTATE_UINT32(irq_enable, ArtInChipCE),
        VMSTATE_UINT32(irq_status, ArtInChipCE),
        VMSTATE_UINT32(task_addr, ArtInChipCE),
        VMSTATE_UINT32(task_ctl, ArtInChipCE),
        VMSTATE_UINT32(task_error, ArtInChipCE),
        VMSTATE_END_OF_LIST()
    },
};

static void ce_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->vmsd = &vmstate_ce;
    dc->user_creatable = false;
    RESETTABLE_CLASS(klass)->phases.hold = ce_reset;
}

static const TypeInfo ce_info = {
    .name = TYPE_ARTINCHIP_CE,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(ArtInChipCE),
    .instance_init = ce_init,
    .class_init = ce_class_init,
};

static void ce_register_types(void)
{
    type_register_static(&ce_info);
}

type_init(ce_register_types)
