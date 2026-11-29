/* SPDX-License-Identifier: GPL-2.0-or-later */

.section .text
.globl _start
_start:
    csrr t0, misa
    li t1, 0x4080112d
    bne t0, t1, fail
    csrr t0, marchid
    li t1, 0x88140e00
    bne t0, t1, fail
    csrr t0, 0x009
    bnez t0, fail
    li t1, -1
    csrw 0x009, t1
    csrr t0, 0x009
    li t1, 1
    bne t0, t1, fail
    csrr t0, mstatus
    andi t0, t0, 0x600
    bnez t0, fail

    li t0, 0x2000
    csrs mstatus, t0
    la t0, values
    fld ft0, 0(t0)
    fadd.d ft1, ft0, ft0
    fld ft2, 8(t0)
    feq.d t1, ft1, ft2
    beqz t1, fail

    li a0, -1
    li a1, 4
    li a2, 1
    li a3, 2
    .insn r 0x77, 1, 0x60, a4, a0, a2
    bnez a4, fail
    li t0, 7
    bne a5, t0, fail
    .insn r 0x77, 1, 0x61, a4, a4, a2
    bne a4, a0, fail
    bne a5, a1, fail
    .insn r 0x77, 0, 0x6f, t1, a4, x31
    li t0, 9
    bne t1, t0, fail
    li ra, 99
    .insn r 0x77, 1, 0x60, zero, a0, a2
    li t0, 99
    bne ra, t0, fail
    .insn r 0x77, 1, 0x60, a4, zero, a0
    bne a4, a0, fail
    bne a5, a1, fail

    li a2, 2
    .insn r 0x77, 1, 0x78, a4, a0, a2
    li t0, -2
    bne a4, t0, fail
    li t0, 1
    bne a5, t0, fail
    .insn r 0x77, 1, 0x52, a4, a2, a2
    bne a4, a2, fail
    bne a5, a2, fail
    .insn r 0x77, 1, 0x70, a4, a0, a2
    li t0, -2
    bne a4, t0, fail
    bne a5, a0, fail
    .insn r 0x77, 1, 0x42, a4, a2, a2
    bne a4, a2, fail
    bnez a5, fail

    .insn r 0x77, 0, 0x78, a4, a0, a2
    bne a4, a0, fail
    .insn r 0x77, 0, 0x79, a4, a0, a2
    bne a4, a2, fail
    li a0, 0x12345678
    li a2, 0x76543210
    .insn r 0x77, 0, 0x56, a4, a0, x24
    li t0, 0x34127856
    bne a4, t0, fail
    .insn r 0x77, 0, 0x56, a4, a2, x2
    li t0, 0x34107856
    bne a4, t0, fail
    .insn r 0x77, 1, 0x07, a4, a0, a2
    li t0, 0x56783210
    bne a4, t0, fail
    .insn r 0x77, 1, 0x1f, a4, a0, a2
    li t0, 0x12343210
    bne a4, t0, fail

    la t0, trap
    csrw mtvec, t0
    .word 0x01a0000b
    ecall
    j fail

.balign 4
trap:
    csrr t0, mcause
    li t1, 11
    bne t0, t1, fail
    la a0, pass_message
    j print
fail:
    la a0, fail_message
print:
    li t0, 0x10000000
next_char:
    lbu t1, 0(a0)
    beqz t1, stop
    sb t1, 0(t0)
    addi a0, a0, 1
    j next_char
stop:
    wfi
    j stop

.balign 8
values:
    .double 1.0, 2.0
pass_message:
    .asciz "E907FD PASS\r\n"
fail_message:
    .asciz "E907FD FAIL\r\n"
