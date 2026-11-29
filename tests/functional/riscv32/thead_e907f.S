/* SPDX-License-Identifier: GPL-2.0-or-later */

.section .text
.globl _start
_start:
    la t0, trap
    csrw mtvec, t0
    csrr t0, misa
    li t1, 0x40801125
    bne t0, t1, fail
    csrr t0, marchid
    li t1, 0x88140e00
    bne t0, t1, fail

    li t0, 0x2000
    csrs mstatus, t0
    li t0, 0x3f800000
    fmv.w.x ft0, t0
    fadd.s ft0, ft0, ft0
    fmv.x.w t0, ft0
    li t1, 0x40000000
    bne t0, t1, fail
    .word 0x01a0000b

    li s0, 0
    la t0, operand
try_double:
    fld ft0, 0(t0)
after_double:
    li t0, 1
    bne s0, t0, fail
try_packed:
    .insn r 0x77, 1, 0x60, a4, a0, a2
after_packed:
    li t0, 2
    bne s0, t0, fail

    la t0, operand
    srli t1, t0, 2
    csrw pmpaddr0, t1
    addi t1, t1, 1
    csrw pmpaddr1, t1
    li t1, 0x8800
    csrw pmpcfg0, t1
    csrw pmpcfg0, zero
    csrr t2, pmpcfg0
    bne t1, t2, fail
try_pmp:
    lw t1, 0(t0)
    j fail

.balign 4
trap:
    csrr t0, mcause
    li t1, 5
    beq t0, t1, pmp_trap
    li t1, 2
    bne t0, t1, fail
    csrr t0, mepc
    la t1, try_double
    la t2, after_double
    beq t0, t1, resume
    la t1, try_packed
    la t2, after_packed
    bne t0, t1, fail
resume:
    addi s0, s0, 1
    csrw mepc, t2
    mret
pmp_trap:
    csrr t0, mepc
    la t1, try_pmp
    bne t0, t1, fail
    csrr t0, mtval
    la t1, operand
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
operand:
    .double 1.0
pass_message:
    .asciz "E907F PASS\r\n"
fail_message:
    .asciz "E907F FAIL\r\n"
