/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/block/w25n01gv.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-properties-system.h"
#include "hw/core/resettable.h"
#include "hw/ssi/ssi.h"
#include "migration/vmstate.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "qemu/uuid.h"
#include "system/block-backend.h"
#include "system/block-backend-io.h"
#include "system/memory.h"

OBJECT_DECLARE_SIMPLE_TYPE(W25N01GVState, W25N01GV)

#define PAGE_BYTES      W25N01GV_PAGE_BYTES
#define PAGES_PER_BLOCK W25N01GV_PAGES_PER_BLOCK
#define PAGE_COUNT      W25N01GV_PAGE_COUNT
#define IMAGE_BYTES     ((int64_t)PAGE_COUNT * PAGE_BYTES)
#define DATA_IMAGE_BYTES ((int64_t)PAGE_COUNT * W25N01GV_DATA_BYTES)
#define BBM_LINKS 20
#define BBM_LINK_BYTES 4
#define BBM_LUT_BYTES (BBM_LINKS * BBM_LINK_BYTES)
#define OTP_USER_PAGES 10
#define AUX_FLAGS (OTP_USER_PAGES * PAGE_BYTES)
#define AUX_PROTECTION (AUX_FLAGS + 1)
#define AUX_LUT (AUX_FLAGS + 4)
#define AUX_BYTES (42 * 512)
#define AUX_OTP_UNLOCKED BIT(0)
#define AUX_SR1_UNLOCKED BIT(1)

#define CMD_READ_CACHE       0x03
#define CMD_WRITE_DISABLE    0x04
#define CMD_WRITE_ENABLE     0x06
#define CMD_FAST_READ_CACHE  0x0b
#define CMD_FAST_READ_4B     0x0c
#define CMD_PROGRAM_EXECUTE  0x10
#define CMD_PAGE_READ        0x13
#define CMD_PROGRAM_LOAD     0x02
#define CMD_PROGRAM_RANDOM   0x84
#define CMD_PROGRAM_QUAD     0x32
#define CMD_PROGRAM_QUAD_RND 0x34
#define CMD_READ_DUAL        0x3b
#define CMD_READ_DUAL_4B     0x3c
#define CMD_READ_QUAD        0x6b
#define CMD_READ_QUAD_4B     0x6c
#define CMD_READ_DUAL_IO     0xbb
#define CMD_READ_DUAL_IO_4B  0xbc
#define CMD_READ_QUAD_IO     0xeb
#define CMD_READ_QUAD_IO_4B  0xec
#define CMD_GET_FEATURE     0x0f
#define CMD_SET_FEATURE     0x1f
#define CMD_READ_STATUS     0x05
#define CMD_WRITE_STATUS    0x01
#define CMD_READ_ID         0x9f
#define CMD_BBM             0xa1
#define CMD_READ_LUT        0xa5
#define CMD_BLOCK_ERASE     0xd8
#define CMD_RESET           0xff

#define FEATURE_PROTECTION  0xa0
#define FEATURE_CONFIG      0xb0
#define FEATURE_STATUS      0xc0
#define PROTECTION_BP       0x78
#define PROTECTION_TB       BIT(2)
#define PROTECTION_WP_E     BIT(1)
#define PROTECTION_SRP1     BIT(0)
#define PROTECTION_SRP0     BIT(7)
#define CONFIG_BUF          BIT(3)
#define CONFIG_ECC          BIT(4)
#define CONFIG_OTP          BIT(6)
#define CONFIG_OTP_L        BIT(7)
#define CONFIG_SR1_L        BIT(5)
#define STATUS_BUSY         BIT(0)
#define STATUS_WEL          BIT(1)
#define STATUS_ERASE_FAIL   BIT(2)
#define STATUS_PROGRAM_FAIL BIT(3)
#define STATUS_ECC_CORRECTED BIT(4)
#define STATUS_ECC_FAIL     BIT(5)
#define STATUS_LUT_FULL     BIT(6)
#define BBM_ENABLED         BIT(15)
#define BBM_INVALID         BIT(14)
#define BBM_BLOCK_MASK      (PAGE_COUNT / PAGES_PER_BLOCK - 1)

struct W25N01GVState {
    SSIPeripheral parent_obj;
    BlockBackend *blk;
    BlockBackend *aux;
    QemuUUID unique_id;
    uint8_t aux_data[AUX_BYTES];
    uint8_t lut[BBM_LUT_BYTES];
    uint32_t aux_present;
    MemoryRegion programmed_bits;
    uint32_t backend_stride;
    int32_t ecc_corrected_page;
    int32_t ecc_failed_page;
    bool readonly;
    uint8_t cache[PAGE_BYTES];
    uint8_t protection;
    uint8_t config;
    uint8_t status;
    uint8_t command;
    uint8_t feature;
    uint8_t feature_value;
    uint16_t column;
    uint32_t row;
    uint32_t cache_row;
    uint32_t count;
    int64_t busy_until;
};

static bool w25n01gv_busy(W25N01GVState *s)
{
    return qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) < s->busy_until;
}

static void w25n01gv_delay(W25N01GVState *s, unsigned us)
{
    s->busy_until = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + us * SCALE_US;
}

static void w25n01gv_reset_state(W25N01GVState *s, bool power_on)
{
    if (power_on) {
        s->protection = PROTECTION_BP | PROTECTION_TB;
        s->config = CONFIG_ECC | CONFIG_BUF;
        if (!(s->aux_data[AUX_FLAGS] & AUX_SR1_UNLOCKED)) {
            s->protection = s->aux_data[AUX_PROTECTION];
        }
    } else {
        s->config &= CONFIG_ECC | CONFIG_BUF;
    }
    if (power_on && w25n01gv_read_media_page(DEVICE(s), 0, s->cache)) {
        s->cache_row = 0;
    } else {
        memset(s->cache, 0xff, sizeof(s->cache));
        s->cache_row = PAGE_COUNT;
    }
    s->status = 0;
    s->command = 0;
    s->feature = 0;
    s->feature_value = 0;
    s->column = 0;
    s->row = 0;
    s->count = 0;
    s->busy_until = 0;
}

static uint8_t w25n01gv_get_feature(W25N01GVState *s)
{
    switch (s->feature) {
    case FEATURE_PROTECTION:
        return s->protection;
    case FEATURE_CONFIG:
        return s->config |
               (s->aux_data[AUX_FLAGS] & AUX_OTP_UNLOCKED ? 0 : CONFIG_OTP_L) |
               (s->aux_data[AUX_FLAGS] & AUX_SR1_UNLOCKED ? 0 : CONFIG_SR1_L);
    case FEATURE_STATUS:
        return s->status | (w25n01gv_busy(s) ? STATUS_BUSY : 0) |
               (lduw_be_p(s->lut + BBM_LUT_BYTES - BBM_LINK_BYTES) &
                BBM_ENABLED ? STATUS_LUT_FULL : 0);
    default:
        return 0;
    }
}

static int w25n01gv_write_aux(W25N01GVState *s, size_t offset,
                              const uint8_t *data, size_t len)
{
    if (s->readonly || (s->blk && !s->aux) ||
        (s->aux && !blk_supports_write_perm(s->aux))) {
        return -EROFS;
    }
    if (s->aux) {
        int ret = blk_pwrite(s->aux, offset, len, data, 0);

        if (ret < 0) {
            return ret;
        }
    }
    memcpy(s->aux_data + offset, data, len);
    return 0;
}

static void w25n01gv_decode_lut(W25N01GVState *s)
{
    for (unsigned index = 0; index < BBM_LUT_BYTES; index++) {
        s->lut[index] = ~s->aux_data[AUX_LUT + index];
    }
}

static int w25n01gv_store_lut(W25N01GVState *s,
                              const uint8_t lut[BBM_LUT_BYTES])
{
    uint8_t encoded[BBM_LUT_BYTES];
    int ret;

    for (unsigned index = 0; index < BBM_LUT_BYTES; index++) {
        encoded[index] = ~lut[index];
    }
    ret = w25n01gv_write_aux(s, AUX_LUT, encoded, sizeof(encoded));
    if (ret >= 0) {
        memcpy(s->lut, lut, sizeof(s->lut));
    }
    return ret;
}

static uint32_t w25n01gv_physical_row(W25N01GVState *s, uint32_t row)
{
    unsigned block = row / PAGES_PER_BLOCK;

    for (unsigned offset = 0; offset < BBM_LUT_BYTES; offset += BBM_LINK_BYTES) {
        unsigned entry = lduw_be_p(s->lut + offset);
        unsigned lba = entry & BBM_BLOCK_MASK;
        unsigned pba = lduw_be_p(s->lut + offset + 2) & BBM_BLOCK_MASK;

        if ((entry & (BBM_ENABLED | BBM_INVALID)) != BBM_ENABLED) {
            continue;
        }
        if (block == lba || block == pba) {
            return (block == lba ? pba : lba) * PAGES_PER_BLOCK +
                   row % PAGES_PER_BLOCK;
        }
    }
    return row;
}

static void w25n01gv_link_blocks(W25N01GVState *s)
{
    uint8_t lut[BBM_LUT_BYTES];
    unsigned lba = (s->row >> 16) & BBM_BLOCK_MASK;
    unsigned pba = s->row & BBM_BLOCK_MASK;

    if (!(s->status & STATUS_WEL)) {
        return;
    }
    s->status &= ~STATUS_WEL;
    s->status |= STATUS_PROGRAM_FAIL;
    w25n01gv_delay(s, 250);
    if (lba == pba) {
        return;
    }
    memcpy(lut, s->lut, sizeof(lut));
    for (unsigned offset = 0; offset < sizeof(lut); offset += BBM_LINK_BYTES) {
        unsigned entry = lduw_be_p(lut + offset);
        unsigned src = entry & BBM_BLOCK_MASK;
        unsigned dst = lduw_be_p(lut + offset + 2) & BBM_BLOCK_MASK;

        if (!(entry & BBM_ENABLED)) {
            stw_be_p(lut + offset, BBM_ENABLED | lba);
            stw_be_p(lut + offset + 2, pba);
            if (w25n01gv_store_lut(s, lut) == 0) {
                s->status &= ~STATUS_PROGRAM_FAIL;
            }
            return;
        }
        if (entry & BBM_INVALID) {
            continue;
        }
        if (src == lba) {
            stw_be_p(lut + offset, entry | BBM_INVALID);
        } else if (dst == pba || src == pba || dst == lba) {
            return;
        }
    }
}

bool w25n01gv_read_media_page(DeviceState *dev, uint32_t row,
                             uint8_t page[W25N01GV_PAGE_BYTES])
{
    W25N01GVState *s = W25N01GV(dev);

    if (row >= PAGE_COUNT) {
        return false;
    }
    row = w25n01gv_physical_row(s, row);
    if (!s->blk) {
        const uint8_t *bits = memory_region_get_ram_ptr(&s->programmed_bits);

        for (unsigned index = 0; index < PAGE_BYTES; index++) {
            page[index] = ~bits[row * PAGE_BYTES + index];
        }
        return true;
    }
    if (s->backend_stride < PAGE_BYTES) {
        memset(page + s->backend_stride, 0xff, PAGE_BYTES - s->backend_stride);
    }
    return blk_pread(s->blk, (int64_t)row * s->backend_stride,
                     s->backend_stride, page, 0) >= 0;
}

static int w25n01gv_erase_block(W25N01GVState *s, uint32_t row)
{
    uint32_t first = QEMU_ALIGN_DOWN(row, PAGES_PER_BLOCK);
    size_t stride = s->blk ? s->backend_stride : PAGE_BYTES;
    size_t size = stride * PAGES_PER_BLOCK;
    int64_t offset = (int64_t)first * stride;
    g_autofree uint8_t *erased = NULL;

    if (!s->blk) {
        uint8_t *bits = memory_region_get_ram_ptr(&s->programmed_bits);

        memset(bits + offset, 0, size);
        memory_region_set_dirty(&s->programmed_bits, offset, size);
        return 0;
    }
    erased = g_malloc(size);
    memset(erased, 0xff, size);
    return blk_pwrite(s->blk, offset, size, erased, 0);
}

static int w25n01gv_program_page(W25N01GVState *s, uint32_t row)
{
    int64_t offset = (int64_t)row * (s->blk ? s->backend_stride : PAGE_BYTES);
    uint8_t page[PAGE_BYTES];
    int ret;

    if (!s->blk) {
        uint8_t *bits = memory_region_get_ram_ptr(&s->programmed_bits);

        for (unsigned index = 0; index < PAGE_BYTES; index++) {
            bits[offset + index] |= ~s->cache[index];
        }
        memory_region_set_dirty(&s->programmed_bits, offset, PAGE_BYTES);
        return 0;
    }
    for (unsigned index = s->backend_stride; index < PAGE_BYTES; index++) {
        if (s->cache[index] != 0xff) {
            return -ENOSPC;
        }
    }
    ret = blk_pread(s->blk, offset, s->backend_stride, page, 0);
    if (ret >= 0) {
        for (unsigned index = 0; index < s->backend_stride; index++) {
            page[index] &= s->cache[index];
        }
        ret = blk_pwrite(s->blk, offset, s->backend_stride, page, 0);
    }
    return ret;
}

static bool w25n01gv_read_otp(W25N01GVState *s, uint32_t row)
{
    static const uint8_t parameter[256] = {
        [0] = 'O', 'N', 'F', 'I', [8] = 2,
        [64] = 0xef, [81] = 8, [84] = 64, [92] = 64, [97] = 4,
        [100] = 1, [102] = 1, 20, [105] = 1, 6, 1, [110] = 4,
        [128] = 8, [133] = 0xbc, 2, 0x10, 0x27, 0x32,
        [254] = 0x86, 0x06,
    };

    memset(s->cache, 0xff, PAGE_BYTES);
    if (row == 0) {
        for (unsigned offset = 0; offset < 512; offset += 32) {
            for (unsigned index = 0; index < 16; index++) {
                s->cache[offset + index] = s->unique_id.data[index];
                s->cache[offset + index + 16] = ~s->unique_id.data[index];
            }
        }
    } else if (row == 1) {
        for (unsigned copy = 0; copy < 3; copy++) {
            uint8_t *page = s->cache + copy * sizeof(parameter);

            memcpy(page, parameter, sizeof(parameter));
            memcpy(page + 32, "WINBOND     W25N01GV            ", 32);
        }
    } else if (row < 2 + OTP_USER_PAGES) {
        memcpy(s->cache, s->aux_data + (row - 2) * PAGE_BYTES, PAGE_BYTES);
    } else {
        return false;
    }
    return true;
}

static int w25n01gv_program_otp(W25N01GVState *s)
{
    uint8_t page[PAGE_BYTES];
    size_t offset;

    if (s->row < 2 || s->row >= 2 + OTP_USER_PAGES ||
        !(s->aux_data[AUX_FLAGS] & AUX_OTP_UNLOCKED)) {
        return -EINVAL;
    }
    offset = (s->row - 2) * PAGE_BYTES;
    for (unsigned index = 0; index < PAGE_BYTES; index++) {
        page[index] = s->aux_data[offset + index] & s->cache[index];
    }
    return w25n01gv_write_aux(s, offset, page, sizeof(page));
}

static void w25n01gv_lock_otp(W25N01GVState *s)
{
    uint8_t lock[2] = { s->aux_data[AUX_FLAGS], s->aux_data[AUX_PROTECTION] };

    if (!(s->status & STATUS_WEL) || !(s->config & CONFIG_OTP) ||
        !(s->config & (CONFIG_OTP_L | CONFIG_SR1_L))) {
        return;
    }
    s->status &= ~(STATUS_WEL | STATUS_PROGRAM_FAIL | STATUS_ERASE_FAIL);
    if (s->config & CONFIG_OTP_L) {
        lock[0] &= ~AUX_OTP_UNLOCKED;
    }
    if (s->config & CONFIG_SR1_L) {
        lock[0] &= ~AUX_SR1_UNLOCKED;
        lock[1] = s->protection;
    }
    if (w25n01gv_write_aux(s, AUX_FLAGS, lock, sizeof(lock)) < 0) {
        s->status |= STATUS_PROGRAM_FAIL;
    }
    s->config &= ~(CONFIG_OTP_L | CONFIG_SR1_L);
    w25n01gv_delay(s, 250);
}

static void w25n01gv_load_cache(W25N01GVState *s, uint32_t row)
{
    bool ok = s->config & CONFIG_OTP ? w25n01gv_read_otp(s, row) :
              w25n01gv_read_media_page(DEVICE(s), row, s->cache);

    s->cache_row = row;
    if (!ok) {
        memset(s->cache, 0xff, sizeof(s->cache));
        s->status |= STATUS_ECC_FAIL;
    } else if ((s->config & (CONFIG_ECC | CONFIG_BUF | CONFIG_OTP)) ==
               (CONFIG_ECC | CONFIG_BUF)) {
        /* Inject only the buffered read result, using the logical page. */
        if (row == s->ecc_corrected_page) {
            s->status |= STATUS_ECC_CORRECTED;
        } else if (row == s->ecc_failed_page) {
            s->status |= STATUS_ECC_FAIL;
        }
    }
}

static bool w25n01gv_block_protected(W25N01GVState *s)
{
    unsigned bp = extract32(s->protection, 3, 4);
    unsigned block = s->row / PAGES_PER_BLOCK;
    unsigned blocks = PAGE_COUNT / PAGES_PER_BLOCK;

    if (!(s->protection & PROTECTION_TB)) {
        block = blocks - 1 - block;
    }
    return bp && block < (1U << bp);
}

static void w25n01gv_modify(W25N01GVState *s, bool erase)
{
    unsigned failure = erase ? STATUS_ERASE_FAIL : STATUS_PROGRAM_FAIL;
    int ret = -EIO;

    if (!(s->status & STATUS_WEL)) {
        return;
    }
    s->status &= ~(STATUS_WEL | STATUS_PROGRAM_FAIL | STATUS_ERASE_FAIL);
    if (s->config & CONFIG_OTP) {
        ret = erase ? -EINVAL : w25n01gv_program_otp(s);
    } else if (!s->readonly && s->row < PAGE_COUNT &&
               !w25n01gv_block_protected(s)) {
        uint32_t row = w25n01gv_physical_row(s, s->row);

        ret = erase ? w25n01gv_erase_block(s, row) :
                      w25n01gv_program_page(s, row);
    }
    if (ret < 0) {
        s->status |= failure;
    }
    w25n01gv_delay(s, erase ? 2000 : 250);
}

static unsigned w25n01gv_read_header(uint8_t command, bool buffered)
{
    switch (command) {
    case CMD_READ_CACHE:
        return 4;
    case CMD_FAST_READ_CACHE:
    case CMD_READ_DUAL:
    case CMD_READ_QUAD:
    case CMD_READ_DUAL_IO:
        return buffered ? 4 : 5;
    case CMD_FAST_READ_4B:
    case CMD_READ_DUAL_4B:
    case CMD_READ_QUAD_4B:
    case CMD_READ_DUAL_IO_4B:
        return 6;
    case CMD_READ_QUAD_IO:
        return buffered ? 5 : 7;
    case CMD_READ_QUAD_IO_4B:
        return 8;
    default:
        return 0;
    }
}

static bool w25n01gv_quad_command(uint8_t command)
{
    switch (command) {
    case CMD_READ_QUAD:
    case CMD_READ_QUAD_4B:
    case CMD_READ_QUAD_IO:
    case CMD_READ_QUAD_IO_4B:
    case CMD_PROGRAM_QUAD:
    case CMD_PROGRAM_QUAD_RND:
        return true;
    default:
        return false;
    }
}

static int w25n01gv_set_cs(SSIPeripheral *peripheral, bool high)
{
    W25N01GVState *s = W25N01GV(peripheral);

    if (!high) {
        s->count = 0;
        s->row = 0;
        s->column = 0;
        return 0;
    }
    if (!s->count) {
        return 0;
    }
    switch (s->command) {
    case CMD_BBM:
        if (s->count == 5) {
            w25n01gv_link_blocks(s);
        }
        break;
    case CMD_RESET:
        if (s->count == 1) {
            w25n01gv_reset_state(s, false);
            w25n01gv_delay(s, 500);
        }
        break;
    case CMD_WRITE_ENABLE:
        if (s->count == 1) {
            s->status |= STATUS_WEL;
        }
        break;
    case CMD_WRITE_DISABLE:
        if (s->count == 1) {
            s->status &= ~STATUS_WEL;
        }
        break;
    case CMD_SET_FEATURE:
    case CMD_WRITE_STATUS:
        if (s->count == 3) {
            bool locked = (s->protection & (PROTECTION_SRP0 | PROTECTION_SRP1))
                          == PROTECTION_SRP1;

            if (s->feature == FEATURE_PROTECTION && !locked &&
                (s->aux_data[AUX_FLAGS] & AUX_SR1_UNLOCKED)) {
                s->protection = s->feature_value;
            } else if (s->feature == FEATURE_CONFIG) {
                s->config = s->feature_value & (CONFIG_OTP | CONFIG_ECC |
                                                CONFIG_BUF);
                if (s->config & CONFIG_OTP) {
                    s->config |= s->feature_value & CONFIG_OTP_L;
                    if ((s->protection & (PROTECTION_SRP1 | PROTECTION_SRP0))
                        == (PROTECTION_SRP1 | PROTECTION_SRP0)) {
                        s->config |= s->feature_value & CONFIG_SR1_L;
                    }
                }
            }
        }
        break;
    case CMD_PAGE_READ:
        if (s->count == 4) {
            s->status &= ~(STATUS_WEL | STATUS_ECC_CORRECTED | STATUS_ECC_FAIL);
            w25n01gv_load_cache(s, s->row);
            w25n01gv_delay(s, 50);
        }
        break;
    default:
        if (!(s->config & (CONFIG_BUF | CONFIG_OTP))) {
            unsigned header = w25n01gv_read_header(s->command, false);

            if (header && s->count >= header) {
                s->cache_row = PAGE_COUNT;
                memset(s->cache, 0xff, sizeof(s->cache));
                w25n01gv_delay(s, 5);
            }
        }
        break;
    case CMD_PROGRAM_EXECUTE:
    case CMD_BLOCK_ERASE:
        if (s->command == CMD_PROGRAM_EXECUTE && s->count == 1) {
            w25n01gv_lock_otp(s);
        } else if (s->count == 4) {
            w25n01gv_modify(s, s->command == CMD_BLOCK_ERASE);
        }
        break;
    }
    s->count = 0;
    return 0;
}

static uint32_t w25n01gv_transfer(SSIPeripheral *peripheral, uint32_t value)
{
    static const uint8_t id[] = { 0xef, 0xaa, 0x21 };
    W25N01GVState *s = W25N01GV(peripheral);
    uint32_t index = s->count;
    bool buffered = s->config & (CONFIG_BUF | CONFIG_OTP);
    unsigned header;

    if (s->count < UINT32_MAX) {
        s->count++;
    }
    if (index == 0) {
        s->command = value;
        if ((w25n01gv_busy(s) && value != CMD_GET_FEATURE &&
             value != CMD_READ_STATUS && value != CMD_READ_ID &&
             value != CMD_RESET) ||
            ((s->protection & PROTECTION_WP_E) &&
             w25n01gv_quad_command(value))) {
            s->command = 0;
        }
        return 0xff;
    }

    header = w25n01gv_read_header(s->command, buffered);
    if (header) {
        if (buffered && index <= 2) {
            s->column = ((s->column << 8) | (uint8_t)value) & 0xfff;
        } else if (index >= header) {
            unsigned limit = buffered ? PAGE_BYTES : W25N01GV_DATA_BYTES;

            if (!buffered && s->column == limit &&
                s->cache_row < PAGE_COUNT - 1) {
                w25n01gv_load_cache(s, s->cache_row + 1);
                s->column = 0;
            }
            if (s->column < limit) {
                return s->cache[s->column++];
            }
        }
        return 0xff;
    }

    switch (s->command) {
    case CMD_BBM:
        if (index <= BBM_LINK_BYTES) {
            s->row = (s->row << 8) | (uint8_t)value;
        }
        break;
    case CMD_READ_LUT:
        if (index >= 2 && index < 2 + BBM_LUT_BYTES) {
            return s->lut[index - 2];
        }
        break;
    case CMD_READ_ID:
        if (index >= 2 && index < 2 + ARRAY_SIZE(id)) {
            return id[index - 2];
        }
        break;
    case CMD_GET_FEATURE:
    case CMD_READ_STATUS:
    case CMD_SET_FEATURE:
    case CMD_WRITE_STATUS:
        if (index == 1) {
            s->feature = value & 0xf0;
        } else if (s->command == CMD_GET_FEATURE ||
                   s->command == CMD_READ_STATUS) {
            return w25n01gv_get_feature(s);
        } else if (index == 2) {
            s->feature_value = value;
        }
        break;
    case CMD_PAGE_READ:
    case CMD_PROGRAM_EXECUTE:
    case CMD_BLOCK_ERASE:
        if (index == 2 || index == 3) {
            s->row = (s->row << 8) | (uint8_t)value;
        }
        break;
    case CMD_PROGRAM_LOAD:
    case CMD_PROGRAM_RANDOM:
    case CMD_PROGRAM_QUAD:
    case CMD_PROGRAM_QUAD_RND:
        if (!(s->status & STATUS_WEL)) {
            break;
        }
        if (index <= 2) {
            s->column = ((s->column << 8) | (uint8_t)value) & 0xfff;
        } else if (s->column < PAGE_BYTES) {
            if (index == 3 && (s->command == CMD_PROGRAM_LOAD ||
                               s->command == CMD_PROGRAM_QUAD)) {
                memset(s->cache, 0xff, sizeof(s->cache));
            }
            s->cache[s->column++] = value;
        }
        break;
    }
    return 0xff;
}

static void w25n01gv_realize(SSIPeripheral *peripheral, Error **errp)
{
    W25N01GVState *s = W25N01GV(peripheral);
    uint64_t perm = BLK_PERM_CONSISTENT_READ;
    int64_t length;

    if (s->ecc_corrected_page < -1 || s->ecc_corrected_page >= PAGE_COUNT ||
        s->ecc_failed_page < -1 || s->ecc_failed_page >= PAGE_COUNT) {
        error_setg(errp, "W25N01GV ECC pages must be -1 (disabled) or 0..%d",
                   PAGE_COUNT - 1);
        return;
    }
    if (s->ecc_corrected_page >= 0 &&
        s->ecc_corrected_page == s->ecc_failed_page) {
        error_setg(errp, "ecc-corrected-page and ecc-failed-page must differ");
        return;
    }
    memset(s->aux_data, 0xff, sizeof(s->aux_data));
    if (s->aux) {
        uint64_t aux_perm = BLK_PERM_CONSISTENT_READ;
        int ret;

        if (blk_getlength(s->aux) != AUX_BYTES) {
            error_setg(errp, "W25N01GV aux-drive requires a %u-byte image",
                       AUX_BYTES);
            return;
        }
        if (blk_supports_write_perm(s->aux)) {
            aux_perm |= BLK_PERM_WRITE;
        }
        if (blk_set_perm(s->aux, aux_perm,
                         BLK_PERM_ALL & ~(BLK_PERM_RESIZE | BLK_PERM_WRITE),
                         errp) < 0) {
            return;
        }
        ret = blk_pread(s->aux, 0, AUX_BYTES, s->aux_data, 0);
        if (ret < 0) {
            error_setg_errno(errp, -ret, "Cannot read W25N01GV aux-drive");
            return;
        }
        s->aux_present = 1;
    }
    w25n01gv_decode_lut(s);
    if (!s->blk) {
        g_autofree char *path = object_get_canonical_path(OBJECT(s));
        g_autofree char *name = g_strdup_printf("%s.programmed-bits", path);

        memory_region_init_ram(&s->programmed_bits, OBJECT(s), name,
                               IMAGE_BYTES, errp);
        return;
    }
    length = blk_getlength(s->blk);
    if (length < 0) {
        error_setg_errno(errp, -length, "Cannot determine W25N01GV image size");
        return;
    }
    if (length == DATA_IMAGE_BYTES) {
        s->backend_stride = W25N01GV_DATA_BYTES;
    } else if (length == IMAGE_BYTES) {
        s->backend_stride = PAGE_BYTES;
    } else {
        error_setg(errp, "W25N01GV requires a %" PRId64 "-byte data image or "
                   "a %" PRId64 "-byte image with interleaved OOB",
                   DATA_IMAGE_BYTES, IMAGE_BYTES);
        return;
    }
    s->readonly = !blk_supports_write_perm(s->blk);
    if (!s->readonly) {
        perm |= BLK_PERM_WRITE;
    }
    blk_set_perm(s->blk, perm, BLK_PERM_ALL & ~BLK_PERM_RESIZE, errp);
}

static void w25n01gv_reset(Object *obj, ResetType type)
{
    w25n01gv_reset_state(W25N01GV(obj), true);
}

static bool w25n01gv_check_layout(void *opaque, int version_id)
{
    W25N01GVState *s = opaque;

    return version_id >= 2 || s->backend_stride == PAGE_BYTES;
}

static bool w25n01gv_has_aux_state(void *opaque, int version_id)
{
    W25N01GVState *s = opaque;

    return version_id >= 3 && (s->aux || !s->blk);
}

static int w25n01gv_post_load(void *opaque, int version_id)
{
    W25N01GVState *s = opaque;

    if (version_id < 3 && s->aux) {
        return -EINVAL;
    }
    if (version_id == 1) {
        s->cache_row = PAGE_COUNT;
    } else if (s->cache_row > PAGE_COUNT) {
        return -EINVAL;
    }
    w25n01gv_decode_lut(s);
    return 0;
}

static const VMStateDescription vmstate_w25n01gv = {
    .name = TYPE_W25N01GV,
    .version_id = 3,
    .minimum_version_id = 1,
    .post_load = w25n01gv_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_SSI_PERIPHERAL(parent_obj, W25N01GVState),
        VMSTATE_UINT8_ARRAY(cache, W25N01GVState, PAGE_BYTES),
        VMSTATE_UINT8(protection, W25N01GVState),
        VMSTATE_UINT8(config, W25N01GVState),
        VMSTATE_UINT8(status, W25N01GVState),
        VMSTATE_UINT8(command, W25N01GVState),
        VMSTATE_UINT8(feature, W25N01GVState),
        VMSTATE_UINT8(feature_value, W25N01GVState),
        VMSTATE_UINT16(column, W25N01GVState),
        VMSTATE_UINT32(row, W25N01GVState),
        VMSTATE_UINT32(count, W25N01GVState),
        VMSTATE_INT64(busy_until, W25N01GVState),
        VMSTATE_VALIDATE("v1 requires data and OOB media", w25n01gv_check_layout),
        VMSTATE_UINT32_EQUAL_V(backend_stride, W25N01GVState, 2),
        VMSTATE_UINT32_V(cache_row, W25N01GVState, 2),
        VMSTATE_UINT32_EQUAL_V(aux_present, W25N01GVState, 3),
        VMSTATE_UINT8_ARRAY_V(unique_id.data, W25N01GVState, 16, 3),
        VMSTATE_BUFFER_TEST(aux_data, W25N01GVState, w25n01gv_has_aux_state),
        VMSTATE_END_OF_LIST()
    },
};

static const Property w25n01gv_properties[] = {
    DEFINE_PROP_INT32("ecc-corrected-page", W25N01GVState, ecc_corrected_page,
                      -1),
    DEFINE_PROP_INT32("ecc-failed-page", W25N01GVState, ecc_failed_page, -1),
    DEFINE_PROP_DRIVE("drive", W25N01GVState, blk),
    DEFINE_PROP_DRIVE("aux-drive", W25N01GVState, aux),
    DEFINE_PROP_UUID_NODEFAULT("unique-id", W25N01GVState, unique_id),
};

static void w25n01gv_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);
    SSIPeripheralClass *sc = SSI_PERIPHERAL_CLASS(klass);

    sc->realize = w25n01gv_realize;
    sc->transfer = w25n01gv_transfer;
    sc->set_cs = w25n01gv_set_cs;
    sc->cs_polarity = SSI_CS_LOW;
    rc->phases.hold = w25n01gv_reset;
    dc->desc = "Winbond W25N01GV 1-Gibit SPI NAND";
    dc->vmsd = &vmstate_w25n01gv;
    device_class_set_props(dc, w25n01gv_properties);
}

static const TypeInfo w25n01gv_types[] = {
    {
        .name = TYPE_W25N01GV,
        .parent = TYPE_SSI_PERIPHERAL,
        .instance_size = sizeof(W25N01GVState),
        .class_init = w25n01gv_class_init,
    },
};

DEFINE_TYPES(w25n01gv_types)
