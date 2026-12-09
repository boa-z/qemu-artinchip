/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "qemu/log.h"
#include "qemu/units.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/sd/artinchip_sdmc.h"
#include "hw/sd/sd.h"
#include "migration/vmstate.h"
#include "system/dma.h"

#define SDMC_BLOCKS     0x000
#define SDMC_BLKSIZE    0x004
#define SDMC_ARG        0x008
#define SDMC_CMD        0x00c
#define SDMC_RESP       0x010
#define SDMC_TIMEOUT    0x020
#define SDMC_CARD_BYTES 0x024
#define SDMC_HOST_BYTES 0x028
#define SDMC_STATUS     0x02c
#define SDMC_CONTROL    0x030
#define SDMC_CLK        0x034
#define SDMC_BUS        0x038
#define SDMC_MASK       0x03c
#define SDMC_MASKED     0x040
#define SDMC_RAW        0x044
#define SDMC_FIFO_CFG   0x048
#define SDMC_HOST_INFO  0x050
#define SDMC_DMA_CFG    0x080
#define SDMC_DMA_KICK   0x084
#define SDMC_DMA_DESC   0x088
#define SDMC_DMA_STAT   0x08c
#define SDMC_DMA_MASK   0x090
#define SDMC_DMA_CUR    0x094
#define SDMC_DMA_BUF    0x098
#define SDMC_THRESHOLD  0x100
#define SDMC_DELAY      0x104
#define SDMC_EMMC       0x108
#define SDMC_DATA       0x200
#define SDMC_WORDS      ((SDMC_EMMC + 4) / 4)

#define CMD_START       BIT(31)
#define CMD_CLOCK       BIT(21)
#define CMD_STOP        BIT(14)
#define CMD_AUTO_STOP   BIT(12)
#define CMD_WRITE       BIT(10)
#define CMD_DATA        BIT(9)
#define CMD_LONG_RESP   BIT(7)
#define CMD_RESP        BIT(6)
#define CLK_ENABLE      BIT(0)
#define CTRL_IDMA       BIT(25)
#define CTRL_IRQ        BIT(4)
#define CTRL_DMA_RESET  BIT(2)
#define CTRL_FIFO_RESET BIT(1)
#define CTRL_RESET      BIT(0)
#define STAT_BUSY       BIT(9)
#define STAT_EMPTY      BIT(2)
#define HOST_INFO_WIDTH_32 BIT(7)
#define IRQ_AUTO_STOP   BIT(14)
#define IRQ_LOCK        BIT(12)
#define IRQ_FIFO        BIT(11)
#define IRQ_DATA_TO     BIT(9)
#define IRQ_RESP_TO     BIT(8)
#define IRQ_RX          BIT(5)
#define IRQ_TX          BIT(4)
#define IRQ_DATA        BIT(3)
#define IRQ_CMD         BIT(2)
#define IRQ_RESP_ERR    BIT(1)
#define IRQ_CARD        BIT(0)
#define DMA_ENABLE      BIT(7)
#define DMA_RESET       BIT(0)
#define DESC_OWN        BIT(31)
#define DESC_CHAIN      BIT(4)
#define DESC_FIRST      BIT(3)
#define DESC_LAST       BIT(2)
#define DMA_ABNORMAL    BIT(9)
#define DMA_NORMAL      BIT(8)
#define DMA_UNAVAILABLE BIT(4)
#define DMA_BUS_ERROR   BIT(2)
#define DMA_RX          BIT(1)
#define DMA_TX          BIT(0)
#define FIFO_WORDS      128
#define MAX_DESCRIPTORS 8192
#define MAX_TRANSFER_BYTES (32 * MiB)

#define TYPE_ARTINCHIP_SDMC_BUS "artinchip-sdmc-bus"
OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipSDMCState, ARTINCHIP_SDMC)

struct ArtInChipSDMCState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    SDBus bus;
    char *bus_name;
    Clock *clock;
    Clock *module_clock;
    qemu_irq irq;
    uint32_t regs[SDMC_WORDS];
    uint32_t remaining;
    bool card_clock_enabled;
    bool irq_level;
};

static bool sdmc_writing(ArtInChipSDMCState *s)
{
    return s->regs[SDMC_CMD / 4] & CMD_WRITE;
}

static bool sdmc_module_enabled(ArtInChipSDMCState *s)
{
    return !clock_has_source(s->module_clock) ||
           clock_is_enabled(s->module_clock);
}

static bool sdmc_card_ready(ArtInChipSDMCState *s)
{
    return sdmc_module_enabled(s) &&
           (sdmc_writing(s) ? sdbus_receive_ready(&s->bus) :
                              sdbus_data_ready(&s->bus));
}

static void sdmc_irq(ArtInChipSDMCState *s)
{
    bool level = clock_is_enabled(s->clock) &&
                 (s->regs[SDMC_CONTROL / 4] & CTRL_IRQ) &&
                 ((s->regs[SDMC_RAW / 4] & s->regs[SDMC_MASK / 4]) ||
                  (s->regs[SDMC_DMA_STAT / 4] & s->regs[SDMC_DMA_MASK / 4]));

    if (level != s->irq_level) {
        s->irq_level = level;
        qemu_set_irq(s->irq, level);
    }
}

static void sdmc_finish_data(ArtInChipSDMCState *s)
{
    if (s->regs[SDMC_CMD / 4] & CMD_AUTO_STOP) {
        SDRequest stop = { .cmd = 12 };
        uint8_t response[16];

        if (sdbus_do_command(&s->bus, &stop, response, sizeof(response)) == 4) {
            s->regs[SDMC_RAW / 4] |= IRQ_AUTO_STOP;
        } else {
            s->regs[SDMC_RAW / 4] |= IRQ_RESP_TO;
        }
    }
    s->regs[SDMC_RAW / 4] |= IRQ_DATA;
}

static bool sdmc_transfer(ArtInChipSDMCState *s, uint8_t *data, unsigned len)
{
    if (!sdmc_card_ready(s)) {
        return false;
    }
    if (sdmc_writing(s)) {
        sdbus_write_data(&s->bus, data, len);
    } else {
        sdbus_read_data(&s->bus, data, len);
    }
    s->remaining -= len;
    s->regs[SDMC_CARD_BYTES / 4] += len;
    s->regs[SDMC_HOST_BYTES / 4] += len;
    return true;
}

static bool sdmc_dma_access(uint32_t address, void *data, unsigned len,
                           bool write)
{
    MemTxAttrs attrs = { .memory = true };
    AddressSpace *as = &address_space_memory;

    if ((uint64_t)address + len > (UINT64_C(1) << 32)) {
        return false;
    }
    return (write ? dma_memory_write(as, address, data, len, attrs) :
                    dma_memory_read(as, address, data, len, attrs)) == MEMTX_OK;
}

static uint32_t sdmc_run_dma(ArtInChipSDMCState *s)
{
    uint32_t address = s->regs[SDMC_DMA_DESC / 4];
    unsigned block = s->regs[SDMC_BLKSIZE / 4];
    bool write = sdmc_writing(s);
    uint8_t data[512];

    for (unsigned index = 0; index < MAX_DESCRIPTORS; index++) {
        uint32_t descriptor[4];
        uint32_t flags, count, buffer;

        s->regs[SDMC_DMA_CUR / 4] = address;
        if ((address & 7) ||
            !sdmc_dma_access(address, descriptor, sizeof(descriptor), false)) {
            return DMA_BUS_ERROR;
        }
        flags = le32_to_cpu(descriptor[0]);
        count = le32_to_cpu(descriptor[1]) & 0x1fff;
        buffer = le32_to_cpu(descriptor[2]);
        if (!(flags & DESC_OWN) || ((index == 0) != !!(flags & DESC_FIRST)) ||
            !count || count > s->remaining ||
            ((count == s->remaining) != !!(flags & DESC_LAST)) ||
            (!(flags & DESC_LAST) && !(flags & DESC_CHAIN))) {
            return DMA_UNAVAILABLE;
        }
        if ((uint64_t)buffer + count > (UINT64_C(1) << 32)) {
            return DMA_BUS_ERROR;
        }
        for (unsigned offset = 0; offset < count; ) {
            unsigned len = MIN(count - offset, sizeof(data));

            len = MIN(len, block - s->regs[SDMC_CARD_BYTES / 4] % block);
            s->regs[SDMC_DMA_BUF / 4] = buffer + offset;
            if (write && !sdmc_dma_access(buffer + offset, data, len, false)) {
                return DMA_BUS_ERROR;
            }
            if (!sdmc_transfer(s, data, len)) {
                s->regs[SDMC_RAW / 4] |= IRQ_DATA_TO;
                return DMA_UNAVAILABLE;
            }
            if (!write && !sdmc_dma_access(buffer + offset, data, len, true)) {
                return DMA_BUS_ERROR;
            }
            offset += len;
        }
        descriptor[0] = cpu_to_le32(flags & ~DESC_OWN);
        if (!sdmc_dma_access(address, descriptor, sizeof(descriptor[0]),
                             true)) {
            return DMA_BUS_ERROR;
        }
        if (!s->remaining) {
            sdmc_finish_data(s);
            return DMA_NORMAL | (write ? DMA_TX : DMA_RX);
        }
        address = le32_to_cpu(descriptor[3]);
    }
    return DMA_UNAVAILABLE;
}

static void sdmc_command(ArtInChipSDMCState *s, uint32_t value)
{
    SDRequest request = { .cmd = value & 0x3f, .arg = s->regs[SDMC_ARG / 4] };
    uint8_t response[16];
    size_t len;
    uint64_t bytes;

    if (s->remaining && !(value & (CMD_STOP | CMD_CLOCK))) {
        s->regs[SDMC_RAW / 4] |= IRQ_LOCK;
        return;
    }
    if (value & CMD_CLOCK) {
        if (!s->remaining) {
            s->card_clock_enabled = s->regs[SDMC_CLK / 4] & CLK_ENABLE;
            s->regs[SDMC_CMD / 4] = value & ~CMD_START;
        }
        return;
    }
    s->regs[SDMC_CMD / 4] = value & ~CMD_START;
    s->remaining = 0;
    memset(&s->regs[SDMC_RESP / 4], 0, sizeof(response));
    len = s->card_clock_enabled && sdmc_module_enabled(s) ?
          sdbus_do_command(&s->bus, &request, response, sizeof(response)) : 0;
    s->regs[SDMC_RAW / 4] |= IRQ_CMD;
    if (value & CMD_RESP) {
        unsigned expected = (value & CMD_LONG_RESP) ? 16 : 4;

        if (len != expected) {
            s->regs[SDMC_RAW / 4] |= len ? IRQ_RESP_ERR : IRQ_RESP_TO;
            return;
        }
        for (unsigned index = 0; index < len / 4; index++) {
            s->regs[SDMC_RESP / 4 + index] = ldl_be_p(response + len -
                                                      (index + 1) * 4);
        }
    }
    if (!(value & CMD_DATA)) {
        return;
    }
    bytes = (uint64_t)s->regs[SDMC_BLOCKS / 4] * s->regs[SDMC_BLKSIZE / 4];
    if (!bytes || bytes > MAX_TRANSFER_BYTES || !sdmc_card_ready(s)) {
        s->regs[SDMC_RAW / 4] |= IRQ_DATA_TO;
        return;
    }
    s->remaining = bytes;
    s->regs[SDMC_CARD_BYTES / 4] = s->regs[SDMC_HOST_BYTES / 4] = 0;
    if ((s->regs[SDMC_CONTROL / 4] & CTRL_IDMA) &&
        (s->regs[SDMC_DMA_CFG / 4] & DMA_ENABLE)) {
        uint32_t status = sdmc_run_dma(s);

        s->regs[SDMC_DMA_STAT / 4] |= status;
        if (!(status & DMA_NORMAL)) {
            s->remaining = 0;
            s->regs[SDMC_DMA_STAT / 4] |= DMA_ABNORMAL;
            s->regs[SDMC_RAW / 4] |= IRQ_FIFO;
        }
    } else {
        s->regs[SDMC_RAW / 4] |= sdmc_writing(s) ? IRQ_TX : IRQ_RX;
    }
}

static uint32_t sdmc_fifo(ArtInChipSDMCState *s, bool write, uint32_t value)
{
    uint8_t data[4];
    unsigned len = MIN(s->remaining, sizeof(data));

    if (!sdmc_module_enabled(s)) {
        return 0;
    }
    stl_le_p(data, write ? value : 0);
    if (!len || write != sdmc_writing(s) || !sdmc_transfer(s, data, len)) {
        s->remaining = 0;
        s->regs[SDMC_RAW / 4] |= IRQ_FIFO;
    } else if (!s->remaining) {
        s->regs[SDMC_RAW / 4] &= ~(IRQ_RX | IRQ_TX);
        sdmc_finish_data(s);
    }
    sdmc_irq(s);
    return ldl_le_p(data);
}

static bool sdmc_rw_register(hwaddr offset)
{
    switch (offset) {
    case SDMC_BLOCKS ... SDMC_ARG:
    case SDMC_TIMEOUT:
    case SDMC_CLK ... SDMC_MASK:
    case SDMC_FIFO_CFG:
    case SDMC_DMA_DESC:
    case SDMC_DMA_MASK:
    case SDMC_THRESHOLD ... SDMC_EMMC:
        return true;
    default:
        return false;
    }
}

static uint64_t sdmc_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipSDMCState *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return 0;
    }
    switch (offset) {
    case SDMC_MASKED:
        return s->regs[SDMC_RAW / 4] & s->regs[SDMC_MASK / 4];
    case SDMC_HOST_INFO:
        return HOST_INFO_WIDTH_32;
    case SDMC_STATUS: {
        unsigned words = 0;

        if (s->remaining && !sdmc_writing(s) && sdmc_card_ready(s)) {
            words = MIN(DIV_ROUND_UP(s->remaining, 4), FIFO_WORDS);
        }

        return (words << 17) | (!words ? STAT_EMPTY : 0) |
               (s->remaining ? STAT_BUSY : 0);
    }
    case SDMC_DATA:
        return sdmc_fifo(s, false, 0);
    case SDMC_CMD ... SDMC_RESP + 12:
    case SDMC_CARD_BYTES ... SDMC_HOST_BYTES:
    case SDMC_CONTROL:
    case SDMC_RAW:
    case SDMC_DMA_CFG:
    case SDMC_DMA_STAT:
    case SDMC_DMA_CUR ... SDMC_DMA_BUF:
        return s->regs[offset / 4];
    default:
        if (sdmc_rw_register(offset)) {
            return s->regs[offset / 4];
        }
        qemu_log_mask(LOG_UNIMP, "artinchip-sdmc: read 0x%" HWADDR_PRIx "\n",
                      offset);
        return 0;
    }
}

static void sdmc_reset_regs(ArtInChipSDMCState *s)
{
    memset(s->regs, 0, sizeof(s->regs));
    s->regs[SDMC_FIFO_CFG / 4] = (FIFO_WORDS - 1) << 16;
    s->remaining = 0;
    s->card_clock_enabled = false;
}

static void sdmc_write(void *opaque, hwaddr offset, uint64_t value,
                       unsigned size)
{
    ArtInChipSDMCState *s = opaque;

    if (!clock_is_enabled(s->clock)) {
        return;
    }
    switch (offset) {
    case SDMC_CMD:
        if (value & CMD_START) {
            sdmc_command(s, value);
        } else if (!s->remaining) {
            s->regs[offset / 4] = value;
        }
        break;
    case SDMC_CONTROL:
        if (value & CTRL_RESET) {
            s->remaining = 0;
            s->regs[SDMC_CMD / 4] = 0;
            memset(&s->regs[SDMC_RESP / 4], 0, 4 * sizeof(s->regs[0]));
            s->regs[SDMC_CARD_BYTES / 4] = 0;
            s->regs[SDMC_HOST_BYTES / 4] = 0;
            s->regs[SDMC_RAW / 4] &= IRQ_CARD;
        }
        if (value & CTRL_FIFO_RESET) {
            s->remaining = 0;
            s->regs[SDMC_RAW / 4] &= ~(IRQ_RX | IRQ_TX);
        }
        if (value & CTRL_DMA_RESET) {
            s->regs[SDMC_DMA_STAT / 4] = 0;
        }
        s->regs[offset / 4] = value & ~7;
        break;
    case SDMC_DMA_CFG:
        if (value & DMA_RESET) {
            s->regs[SDMC_DMA_STAT / 4] = 0;
        }
        s->regs[offset / 4] = value & ~DMA_RESET;
        break;
    case SDMC_DMA_KICK:
        break;
    case SDMC_RAW:
    case SDMC_DMA_STAT:
        s->regs[offset / 4] &= ~value;
        break;
    case SDMC_DATA:
        sdmc_fifo(s, true, value);
        return;
    default:
        if (sdmc_rw_register(offset)) {
            s->regs[offset / 4] = value;
        } else {
            qemu_log_mask(LOG_UNIMP, "artinchip-sdmc: write 0x%" HWADDR_PRIx
                          "\n", offset);
        }
        break;
    }
    sdmc_irq(s);
}

static const MemoryRegionOps sdmc_ops = {
    .read = sdmc_read,
    .write = sdmc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void sdmc_clock_update(void *opaque, ClockEvent event)
{
    sdmc_irq(opaque);
}

static void sdmc_reset_in(void *opaque, int index, int level)
{
    if (level) {
        device_cold_reset(opaque);
    }
}

static void sdmc_reset(Object *obj, ResetType type)
{
    ArtInChipSDMCState *s = ARTINCHIP_SDMC(obj);

    sdmc_reset_regs(s);
    sdmc_irq(s);
}

static void sdmc_bus_inserted(DeviceState *dev, bool inserted)
{
    ArtInChipSDMCState *s = ARTINCHIP_SDMC(dev);

    if (!inserted && s->remaining) {
        s->remaining = 0;
        s->regs[SDMC_RAW / 4] |= IRQ_DATA_TO;
    }
    s->regs[SDMC_RAW / 4] |= IRQ_CARD;
    sdmc_irq(s);
}

static void sdmc_bus_class_init(ObjectClass *klass, const void *data)
{
    SD_BUS_CLASS(klass)->set_inserted = sdmc_bus_inserted;
}

static void sdmc_init(Object *obj)
{
    ArtInChipSDMCState *s = ARTINCHIP_SDMC(obj);

    s->clock = qdev_init_clock_in(DEVICE(s), "clock", sdmc_clock_update,
                                  s, ClockUpdate);
    s->module_clock = qdev_init_clock_in(DEVICE(s), "module-clock", NULL,
                                         NULL, 0);
    qdev_init_gpio_in_named(DEVICE(s), sdmc_reset_in, "reset", 1);
    memory_region_init_io(&s->mmio, obj, &sdmc_ops, s, TYPE_ARTINCHIP_SDMC,
                          0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
}

static void sdmc_realize(DeviceState *dev, Error **errp)
{
    ArtInChipSDMCState *s = ARTINCHIP_SDMC(dev);

    qbus_init(&s->bus, sizeof(s->bus), TYPE_ARTINCHIP_SDMC_BUS, dev,
              s->bus_name);
}

static int sdmc_post_load(void *opaque, int version_id)
{
    ArtInChipSDMCState *s = opaque;

    if (s->remaining > MAX_TRANSFER_BYTES) {
        return -EINVAL;
    }
    if (version_id < 2) {
        s->card_clock_enabled = s->regs[SDMC_CLK / 4] & CLK_ENABLE;
    }
    sdmc_irq(s);
    return 0;
}

static const VMStateDescription vmstate_sdmc = {
    .name = TYPE_ARTINCHIP_SDMC,
    .version_id = 2,
    .minimum_version_id = 1,
    .post_load = sdmc_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, ArtInChipSDMCState, SDMC_WORDS),
        VMSTATE_UINT32(remaining, ArtInChipSDMCState),
        VMSTATE_CLOCK(clock, ArtInChipSDMCState),
        VMSTATE_BOOL_V(card_clock_enabled, ArtInChipSDMCState, 2),
        VMSTATE_END_OF_LIST()
    },
};

static const Property sdmc_properties[] = {
    DEFINE_PROP_STRING("bus-name", ArtInChipSDMCState, bus_name),
};

static void sdmc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->user_creatable = false;
    dc->realize = sdmc_realize;
    dc->vmsd = &vmstate_sdmc;
    device_class_set_props(dc, sdmc_properties);
    RESETTABLE_CLASS(klass)->phases.hold = sdmc_reset;
}

static const TypeInfo sdmc_types[] = {
    {
        .name = TYPE_ARTINCHIP_SDMC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipSDMCState),
        .instance_init = sdmc_init,
        .class_init = sdmc_class_init,
    }, {
        .name = TYPE_ARTINCHIP_SDMC_BUS,
        .parent = TYPE_SD_BUS,
        .class_init = sdmc_bus_class_init,
    },
};

DEFINE_TYPES(sdmc_types)
