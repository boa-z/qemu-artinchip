/* SPDX-License-Identifier: GPL-2.0-or-later */

.section .text.entry, "ax"
.globl _start
_start:
#ifdef ARTINCHIP_D126_ROM
    li sp, 0x30042fe0
#else
    li sp, 0x30140000
#endif
    call demo88_boot
1:
    wfi
    j 1b
