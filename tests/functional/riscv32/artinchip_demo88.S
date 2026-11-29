/* SPDX-License-Identifier: GPL-2.0-or-later */

.section .text
.globl _start
_start:
#ifdef BOOT_SOURCE
    li t0, BOOT_SOURCE
    bne a0, t0, fail
    li t0, 0x40000000
    lw t1, 0x40(t0)
    add t0, t0, t1
    bne a1, t0, fail
    lw t0, 0(a1)
    li t1, 0x88
    bne t0, t1, fail
#endif
    li s0, 0x20801000
    li s1, 0x20004000
    li s2, 0
    li s3, 0
    li sp, 0x407ff000
    mv s4, sp
    li s5, 0x300ff000
    csrw mscratch, s5
    csrr t0, 0x7e1
    bnez t0, fail
    li t0, 0x30000
    csrw 0x7e1, t0
    csrr t1, 0x7e1
    bne t0, t1, fail
    li t0, -1
    sw t0, 4(s1)
    sw t0, 0(s1)

    la t0, trap
    ori t0, t0, 3
    csrw mtvec, t0
    csrr t1, mtvec
    bne t0, t1, fail
    la t0, vectors
    csrw 0x307, t0

    li t0, 0x20800000
    li t1, 6
    sb t1, 0(t0)
    li t1, 0x40030100
    sw t1, 12(s0)
    li t1, 0x80000100
    sw t1, 28(s0)
    li t1, 1
    sb t1, 12(s0)
    li a4, 0x12345678
    csrsi mstatus, 8
wait_irq:
    beqz s2, wait_irq
    li t0, 1
    bne s2, t0, fail
    bne s3, t0, fail
    bne sp, s4, fail
    csrr t0, mscratch
    bne t0, s5, fail
    li t0, 0x12345678
    bne a4, t0, fail
    csrr t0, 0x346
    bnez t0, fail
    lbu t0, 12(s0)
    bnez t0, fail
    la a0, pass_message
    j print

.balign 64
trap:
    .word 0x0040000b
    addi t0, s5, -144
    bne sp, t0, fail
    csrr t0, mcause
    bgez t0, fail
    andi t0, t0, 0x3ff
    li t1, 7
    bne t0, t1, fail
    li t0, -1
    sw t0, 4(s1)
    sw t0, 0(s1)
    addi s3, s3, 1
    li a4, -1
    .word 0x0050000b

software_irq:
    .word 0x0040000b
    addi t0, s5, -72
    bne sp, t0, fail
    lw t0, 28(sp)
    li t1, 0x12345678
    bne t0, t1, fail
    csrr t0, mcause
    bgez t0, fail
    andi t0, t0, 0x3ff
    li t1, 3
    bne t0, t1, fail
    li a4, 42
    sw zero, 0(s1)
    sw zero, 4(s1)
wait_timer:
    beqz s3, wait_timer
    li t0, 42
    bne a4, t0, fail
    csrr t0, 0x346
    li t1, 0x5f000000
    bne t0, t1, fail
    addi s2, s2, 1
    .word 0x0050000b

fail:
    la a0, fail_message
print:
    csrci mstatus, 8
    li t0, 0x18710000
next_char:
    lbu t1, 0(a0)
    beqz t1, stop
    sw t1, 0(t0)
    addi a0, a0, 1
    j next_char
stop:
    wfi
    j stop

.balign 64
vectors:
    .word fail, fail, fail, software_irq
pass_message:
    .asciz "Demo88 CLIC PASS\r\n"
fail_message:
    .asciz "Demo88 CLIC FAIL\r\n"
