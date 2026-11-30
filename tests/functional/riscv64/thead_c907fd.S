/* SPDX-License-Identifier: GPL-2.0-or-later */

.section .text
.globl _start
.balign 4
_start:
    la t0, fail
    csrw mtvec, t0
    csrr t0, mvendorid
    li t1, 0x5b7
    bne t0, t1, fail
    csrr t0, marchid
    li t1, 0x8000000009180e00
    bne t0, t1, fail
    csrr t0, misa
    li t1, 0x34112d
    and t0, t0, t1
    li t1, 0x14112d
    bne t0, t1, fail

    li t0, 8
    slli t0, t0, 60
    csrw satp, t0
    csrr t1, satp
    bne t0, t1, fail
    csrw satp, zero
    li t0, 0x20000000
    csrw pmpaddr0, t0
    csrr t1, pmpaddr0
    bne t0, t1, fail

    li a0, -1
    .insn 4, 0x7c05350b
    li t0, 0xffffffff
    bne a0, t0, fail

    csrr t0, 0x7c0
    li t1, 0x8000
    and t0, t0, t1
    bne t0, t1, fail
    la t0, ram_scratch
    li t1, 0x0123456789abcdef
    sd t1, 4(t0)
    ld t2, 4(t0)
    bne t1, t2, fail
    la t3, expect_misaligned_load
    csrw mtvec, t3
    li t3, 0x8000
    csrc 0x7c0, t3
    ld t2, 4(t0)
    j fail
.balign 4
expect_misaligned_load:
    csrr t3, mcause
    li t4, 4
    bne t3, t4, fail
    csrr t3, mtval
    addi t0, t0, 4
    bne t3, t0, fail
    la t3, fail
    csrw mtvec, t3
    li t3, 0x8000
    csrs 0x7c0, t3

    li t0, 0x2000
    csrs mstatus, t0
    li t0, 0x3ff8000000000000
    fmv.d.x ft0, t0
    fadd.d ft1, ft0, ft0
    fmv.x.d t1, ft1
    li t0, 0x4008000000000000
    bne t0, t1, fail
    li t0, 0x3fc00000
    fmv.w.x ft0, t0
    fadd.s ft1, ft0, ft0
    fmv.x.w t1, ft1
    li t0, 0x40400000
    bne t0, t1, fail

    la a0, pass_message
    j print
.balign 4
fail:
    la a0, fail_message
print:
    li t0, 0x10000000
1:
    lbu t1, 0(a0)
    beqz t1, 2f
    sb t1, 0(t0)
    addi a0, a0, 1
    j 1b
2:
    wfi
    j 2b

pass_message:
    .asciz "C907FD PASS\r\n"
fail_message:
    .asciz "C907FD FAIL\r\n"

.section .bss
.balign 8
ram_scratch:
    .space 16
