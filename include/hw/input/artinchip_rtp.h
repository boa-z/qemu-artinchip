/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef HW_INPUT_ARTINCHIP_RTP_H
#define HW_INPUT_ARTINCHIP_RTP_H

#include "hw/core/sysbus.h"

#define TYPE_ARTINCHIP_RTP "artinchip-rtp"
#define ARTINCHIP_RTP_DATA 0x24

DeviceState *artinchip_rtp_create(Object *parent, DeviceState *cmu,
                                  const char *clock, DeviceState *intc,
                                  unsigned irq, hwaddr base, uint32_t version,
                                  Error **errp);

#endif
