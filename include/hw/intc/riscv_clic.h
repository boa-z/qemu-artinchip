/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef HW_INTC_RISCV_CLIC_H
#define HW_INTC_RISCV_CLIC_H

#include "qom/object.h"

#define TYPE_RISCV_CLIC "riscv.clic"
OBJECT_DECLARE_SIMPLE_TYPE(RISCVCLICState, RISCV_CLIC)

bool riscv_clic_get_irq(RISCVCLICState *s, uint8_t active_level,
                        unsigned int *irq, uint8_t *level, bool *vector);
int riscv_clic_next_irq(const RISCVCLICState *s, uint8_t previous_level,
                       uint8_t *level);
void riscv_clic_ack_irq(RISCVCLICState *s, unsigned int irq);

#endif
