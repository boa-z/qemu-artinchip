/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/usb/artinchip_usb.h"
#include "hcd-ehci.h"
#include "hcd-ohci.h"
#include "migration/vmstate.h"

#define TYPE_ARTINCHIP_EHCI "artinchip-ehci"
#define USB_THRESHOLD 0x094
#define USB_OHCI_BASE  0x400
#define USB_PHY_MODE   0x800
#define USB_PHY_TUNE   0x818

OBJECT_DECLARE_SIMPLE_TYPE(ArtInChipUSBState, ARTINCHIP_USB_HOST)

struct ArtInChipUSBState {
    SysBusDevice parent_obj;
    EHCISysBusState ehci;
    OHCISysBusState ohci;
    MemoryRegion mmio;
    MemoryRegion ehci_regs;
    MemoryRegion ohci_regs;
    Clock *host_clock;
    Clock *phy_clock;
    qemu_irq irq[2];
    uint32_t threshold;
    uint32_t phy_mode;
    uint32_t phy_tune;
    bool device_mode;
};

static uint64_t artinchip_usb_read(void *opaque, hwaddr offset, unsigned size)
{
    ArtInChipUSBState *s = opaque;

    switch (offset) {
    case USB_THRESHOLD:
        return clock_is_enabled(s->host_clock) ? s->threshold : 0;
    case USB_PHY_MODE:
        return clock_is_enabled(s->phy_clock) ? s->phy_mode : 0;
    case USB_PHY_TUNE:
        return clock_is_enabled(s->phy_clock) ? s->phy_tune : 0;
    default:
        qemu_log_mask(LOG_UNIMP, "artinchip-usb: read 0x%" HWADDR_PRIx "\n",
                      offset);
        return 0;
    }
}

static void artinchip_usb_write(void *opaque, hwaddr offset, uint64_t value,
                               unsigned size)
{
    ArtInChipUSBState *s = opaque;

    switch (offset) {
    case USB_THRESHOLD:
        if (clock_is_enabled(s->host_clock)) {
            s->threshold = value & 0x00ff00ff;
        }
        break;
    case USB_PHY_MODE:
        if (clock_is_enabled(s->phy_clock)) {
            s->phy_mode = value & 0x00000f01;
        }
        break;
    case USB_PHY_TUNE:
        if (clock_is_enabled(s->phy_clock)) {
            s->phy_tune = value & 0x00000f03;
        }
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "artinchip-usb: write 0x%" HWADDR_PRIx "\n",
                      offset);
        break;
    }
}

static const MemoryRegionOps artinchip_usb_ops = {
    .read = artinchip_usb_read,
    .write = artinchip_usb_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

static void artinchip_usb_update_regions(void *opaque, ClockEvent event)
{
    ArtInChipUSBState *s = opaque;
    bool enabled = !s->device_mode && clock_is_enabled(s->host_clock);

    memory_region_set_enabled(&s->ehci_regs, enabled);
    memory_region_set_enabled(&s->ohci_regs, enabled);
}

static void artinchip_usb_reset_in(void *opaque, int index, int level)
{
    ArtInChipUSBState *s = opaque;

    if (!level) {
        return;
    }
    if (index == 0) {
        device_cold_reset(DEVICE(&s->ehci));
        device_cold_reset(DEVICE(&s->ohci));
        s->threshold = 0;
    } else {
        s->phy_mode = 0;
        s->phy_tune = 0;
    }
}

static void artinchip_usb_irq(void *opaque, int index, int level)
{
    ArtInChipUSBState *s = opaque;

    qemu_set_irq(s->irq[index], level && !s->device_mode);
}

static void artinchip_usb_role(void *opaque, int index, int level)
{
    ArtInChipUSBState *s = opaque;

    if (s->device_mode != !!level) {
        s->device_mode = level;
        if (level) {
            artinchip_usb_reset_in(s, 0, 1);
        }
        artinchip_usb_update_regions(s, ClockUpdate);
    }
}

static void artinchip_usb_init(Object *obj)
{
    ArtInChipUSBState *s = ARTINCHIP_USB_HOST(obj);
    SysBusDevice *busdev = SYS_BUS_DEVICE(s);
    DeviceState *dev = DEVICE(s);

    object_initialize_child(obj, "ehci", &s->ehci, TYPE_ARTINCHIP_EHCI);
    object_initialize_child(obj, "ohci", &s->ohci, TYPE_SYSBUS_OHCI);
    memory_region_init_io(&s->mmio, obj, &artinchip_usb_ops, s,
                          TYPE_ARTINCHIP_USB_HOST, 0x1000);
    sysbus_init_mmio(busdev, &s->mmio);
    sysbus_init_irq(busdev, &s->irq[0]);
    sysbus_init_irq(busdev, &s->irq[1]);
    qdev_init_gpio_in_named(dev, artinchip_usb_irq, "controller-irq", 2);
    s->host_clock = qdev_init_clock_in(dev, "host-clock",
                                      artinchip_usb_update_regions, s,
                                      ClockUpdate);
    s->phy_clock = qdev_init_clock_in(dev, "phy-clock", NULL, NULL, 0);
    qdev_init_gpio_in_named(dev, artinchip_usb_reset_in, "reset", 2);
    qdev_init_gpio_in_named(dev, artinchip_usb_role, "device-mode", 1);
}

static void artinchip_usb_realize(DeviceState *dev, Error **errp)
{
    ArtInChipUSBState *s = ARTINCHIP_USB_HOST(dev);
    SysBusDevice *ehci = SYS_BUS_DEVICE(&s->ehci);
    SysBusDevice *ohci = SYS_BUS_DEVICE(&s->ohci);

    qdev_prop_set_bit(DEVICE(ehci), "companion-enable", true);
    if (!sysbus_realize(ehci, errp)) {
        return;
    }
    qdev_prop_set_uint32(DEVICE(ohci), "num-ports", 1);
    qdev_prop_set_string(DEVICE(ohci), "masterbus", s->ehci.ehci.bus.qbus.name);
    if (!sysbus_realize(ohci, errp)) {
        return;
    }

    sysbus_connect_irq(ehci, 0,
                       qdev_get_gpio_in_named(dev, "controller-irq", 0));
    sysbus_connect_irq(ohci, 0,
                       qdev_get_gpio_in_named(dev, "controller-irq", 1));
    memory_region_init_alias(&s->ehci_regs, OBJECT(s), "ehci-registers",
                             sysbus_mmio_get_region(ehci, 0), 0, 0x80);
    memory_region_init_alias(&s->ohci_regs, OBJECT(s), "ohci-registers",
                             sysbus_mmio_get_region(ohci, 0), 0, 0x100);
    memory_region_add_subregion_overlap(&s->mmio, 0, &s->ehci_regs, 1);
    memory_region_add_subregion_overlap(&s->mmio, USB_OHCI_BASE,
                                        &s->ohci_regs, 1);
    artinchip_usb_update_regions(s, ClockUpdate);
}

static void artinchip_usb_reset(Object *obj, ResetType type)
{
    ArtInChipUSBState *s = ARTINCHIP_USB_HOST(obj);

    s->threshold = 0;
    s->phy_mode = 0;
    s->phy_tune = 0;
}

static int artinchip_usb_post_load(void *opaque, int version)
{
    artinchip_usb_update_regions(opaque, ClockUpdate);
    return 0;
}

static const VMStateDescription vmstate_artinchip_usb = {
    .name = TYPE_ARTINCHIP_USB_HOST,
    .version_id = 2,
    .minimum_version_id = 1,
    .post_load = artinchip_usb_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(threshold, ArtInChipUSBState),
        VMSTATE_UINT32(phy_mode, ArtInChipUSBState),
        VMSTATE_UINT32(phy_tune, ArtInChipUSBState),
        VMSTATE_CLOCK(host_clock, ArtInChipUSBState),
        VMSTATE_CLOCK(phy_clock, ArtInChipUSBState),
        VMSTATE_BOOL_V(device_mode, ArtInChipUSBState, 2),
        VMSTATE_END_OF_LIST()
    },
};

static void artinchip_usb_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = artinchip_usb_realize;
    dc->vmsd = &vmstate_artinchip_usb;
    dc->user_creatable = false;
    RESETTABLE_CLASS(klass)->phases.hold = artinchip_usb_reset;
}

static void artinchip_ehci_class_init(ObjectClass *klass, const void *data)
{
    SysBusEHCIClass *sec = SYS_BUS_EHCI_CLASS(klass);

    sec->opregbase = 0x10;
    sec->portnr = 1;
    DEVICE_CLASS(klass)->user_creatable = false;
}

static const TypeInfo artinchip_usb_types[] = {
    {
        .name = TYPE_ARTINCHIP_EHCI,
        .parent = TYPE_SYS_BUS_EHCI,
        .class_init = artinchip_ehci_class_init,
    }, {
        .name = TYPE_ARTINCHIP_USB_HOST,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(ArtInChipUSBState),
        .instance_init = artinchip_usb_init,
        .class_init = artinchip_usb_class_init,
    },
};

DEFINE_TYPES(artinchip_usb_types)
