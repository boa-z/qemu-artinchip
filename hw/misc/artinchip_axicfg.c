#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/misc/artinchip_axicfg.h"
#include "migration/vmstate.h"

#define AXICFG_GROUP_STRIDE 0x100
#define AXICFG_PORT_STRIDE 0x20
#define AXICFG_READ_CFG0 0x10
#define AXICFG_VERSION 0xffc
#define AXICFG_QOS_MASK 0x0f010000
#define AXICFG_V11_PORTS 5
#define AXICFG_V11_READY_MASK 0x3

static const unsigned axicfg_ports[] = { 6, 1, 1, 5, 2 };

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipAXICFG, ARTINCHIP_AXICFG)

struct ArtInChipAXICFG {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    uint32_t qos[ARRAY_SIZE(axicfg_ports) * 8 * 2];
    bool v11;
};

static uint32_t *axicfg_qos(ArtInChipAXICFG *s, hwaddr offset)
{
    unsigned group = offset / AXICFG_GROUP_STRIDE;
    unsigned port = (offset % AXICFG_GROUP_STRIDE) / AXICFG_PORT_STRIDE;
    unsigned reg = offset % AXICFG_PORT_STRIDE;

    if ((s->v11 ? (group != 0 || port >= AXICFG_V11_PORTS) :
         (group >= ARRAY_SIZE(axicfg_ports) || port >= axicfg_ports[group])) ||
        (reg != 0 && reg != AXICFG_READ_CFG0)) {
        return NULL;
    }
    return &s->qos[(group * 8 + port) * 2 + (reg == AXICFG_READ_CFG0)];
}

static uint64_t axicfg_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipAXICFG *s = opaque;
    uint32_t *qos = axicfg_qos(s, offset);

    if (offset == AXICFG_VERSION) {
        return s->v11 ? 0x101 : 0x201;
    }
    if (qos) {
        return *qos;
    }
    qemu_log_mask(LOG_UNIMP, "artinchip-axicfg: read at 0x%" HWADDR_PRIx "\n",
                  offset);
    return 0;
}

static void axicfg_write(void *opaque, hwaddr offset, uint64_t value,
                         unsigned size)
{
    ArtInChipAXICFG *s = opaque;
    uint32_t *qos = axicfg_qos(s, offset);

    if (qos) {
        *qos = value & (AXICFG_QOS_MASK | (s->v11 ? AXICFG_V11_READY_MASK : 0));
    } else if (offset != AXICFG_VERSION) {
        qemu_log_mask(LOG_UNIMP, "artinchip-axicfg: write at 0x%" HWADDR_PRIx
                      "\n", offset);
    }
}

static const MemoryRegionOps axicfg_ops = {
    .read = axicfg_read,
    .write = axicfg_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static const Property axicfg_properties[] = {
    DEFINE_PROP_BOOL("v11", ArtInChipAXICFG, v11, false),
};

static void axicfg_reset(Object *obj, ResetType type)
{
    ArtInChipAXICFG *s = ARTINCHIP_AXICFG(obj);

    memset(s->qos, 0, sizeof(s->qos));
}

static void axicfg_init(Object *obj)
{
    ArtInChipAXICFG *s = ARTINCHIP_AXICFG(obj);

    memory_region_init_io(&s->mmio, obj, &axicfg_ops, s, TYPE_ARTINCHIP_AXICFG,
                          0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->mmio);
}

static const VMStateDescription axicfg_vmstate = {
    .name = TYPE_ARTINCHIP_AXICFG,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(qos, ArtInChipAXICFG,
                            ARRAY_SIZE(axicfg_ports) * 8 * 2),
        VMSTATE_END_OF_LIST()
    },
};

static void axicfg_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->user_creatable = false;
    dc->vmsd = &axicfg_vmstate;
    device_class_set_props(dc, axicfg_properties);
    RESETTABLE_CLASS(klass)->phases.hold = axicfg_reset;
}

static const TypeInfo axicfg_types[] = {
    {
        .name = TYPE_ARTINCHIP_AXICFG,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipAXICFG),
        .instance_init = axicfg_init,
        .class_init = axicfg_class_init,
    },
};

DEFINE_TYPES(axicfg_types)
