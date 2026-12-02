/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_GPIO_ARTINCHIP_GPIO_H
#define HW_GPIO_ARTINCHIP_GPIO_H

#include "hw/core/irq.h"

#define TYPE_ARTINCHIP_GPIO "artinchip-gpio"
#define ARTINCHIP_GPIO_IRQ_COUNT 8

typedef struct ArtInChipGPIOInputMux {
    uint8_t bank;
    uint8_t pin;
    uint8_t function;
} ArtInChipGPIOInputMux;

void artinchip_gpio_connect_mux_input(DeviceState *dev, qemu_irq sink,
                                    const ArtInChipGPIOInputMux *pins,
                                    size_t count);
qemu_irq artinchip_gpio_mux_output(DeviceState *dev,
                                  const ArtInChipGPIOInputMux *pins,
                                  size_t count, qemu_irq internal_sink);

#endif
