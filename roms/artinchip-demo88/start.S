/* SPDX-License-Identifier: GPL-2.0-or-later */

.section .text.entry, "ax"
.globl _start
_start:
    li sp, 0x30140000
    call demo88_boot
1:
    wfi
    j 1b
