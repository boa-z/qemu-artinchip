/* SPDX-License-Identifier: GPL-2.0-or-later */

.section .text.entry, "ax"
.globl _start
_start:
#if defined(ARTINCHIP_D33X_ROM)
    csrr t0, mhartid
    bnez t0, 1f
    li t0, 0x24004000
    li t1, -1
    sd t1, 0(t0)
    sd t1, 8(t0)
    li sp, 0x30050000
#elif defined(ARTINCHIP_D126_ROM)
    li sp, 0x30042fe0
#else
    li sp, 0x30140000
#endif
    call demo88_boot
1:
    wfi
    j 1b
