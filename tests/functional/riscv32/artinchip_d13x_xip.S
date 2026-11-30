/* SPDX-License-Identifier: GPL-2.0-or-later */

.text
.globl _start
.option norvc
_start:
    li t0, 0x18020460
    li t1, 0x3100
    sw t1, 0(t0)
    li t0, 0x10400000
    li t1, 4
    sw t1, 8(t0)
    li t1, 0xeb22a000
    sw t1, 0x54(t0)
    li t1, 0x87
    sw t1, 4(t0)
    li t0, 0x60001000
    jr t0

.org 0x1000
.option rvc
xip_entry:
    li t0, 0x18710000
    li t1, 'X'
    sb t1, 0(t0)
    li t1, 'I'
    sb t1, 0(t0)
    li t1, 'P'
    sb t1, 0(t0)
    li t1, 10
    sb t1, 0(t0)
1:
    j 1b
