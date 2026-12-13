/* SPDX-License-Identifier: GPL-2.0-or-later */

.section .text
.option norelax
.globl _start
_start:
#ifdef PBP_VERIFY_MAGIC
    la t0, fail
    csrw mtvec, t0
    li t0, 0x45
    bne a0, t0, fail
    li t0, 4
    bne a2, t0, fail
    lw t0, 0(a1)
    li t1, 0x213
    bne t0, t1, fail
#ifdef PBP_GUEST_CALLBACKS
    li a0, -1
    li t0, 0x634
    jalr t0
    bnez a0, fail
#endif
    li s0, 0x9d2
    la s1, image_magic
    li s2, 0x20434941
    mv a0, s1
    mv a1, s2
    jalr s0
    bnez a0, fail

    mv a0, s1
    li a1, 0xdeadbeef20434941
    jalr s0
    bnez a0, fail

    la a0, second_magic
    mv a1, s2
    jalr s0
    li t0, -1
    bne a0, t0, fail

    la a0, second_magic
    li a1, 0xfa298436
    jalr s0
    bnez a0, fail

    li s3, 1
    li s4, 0x100000000
    li s5, -1
check_mismatch:
    mv a0, s1
    xor a1, s2, s3
    jalr s0
    bne a0, s5, fail
    slli s3, s3, 8
    bne s3, s4, check_mismatch

    la a0, pass_message
    j print
    .balign 4
#else
#ifdef NAND_BOOT
    li t0, 0x45
    bne a0, t0, fail
    beqz a1, fail
    lw t0, 0(a1)
    li t1, 0x213
    bne t0, t1, fail
    li t0, 0x24004000
    ld t1, 0(t0)
    li t2, -1
    bne t1, t2, fail
    csrr t0, mip
    andi t0, t0, 0x80
    bnez t0, fail
#endif
    li t0, 0x00100000
    li t1, 0x123456789abcdef0
    sd t1, 0(t0)
    ld t2, 0(t0)
    bne t1, t2, fail

    li t0, 0x6000
    csrs mstatus, t0
    li t1, 0x3ff0000000000000
    fmv.d.x ft0, t1
    fadd.d ft1, ft0, ft0
    fmv.x.d t1, ft1
    li t2, 0x4000000000000000
    bne t1, t2, fail

    la t0, trap
    csrw mtvec, t0
    li s0, 0
    li s1, 0x24004000
    li s2, 0x18710000
    li s3, 0x20200004

    rdtime t0
    li t1, 4000
    add t0, t0, t1
    li t1, -1
    sw t1, 4(s1)
    sw t0, 0(s1)
    srli t0, t0, 32
    sw t0, 4(s1)
    li t0, 0x80
    csrw mie, t0
    csrsi mstatus, 8
wait_timer:
    beqz s0, wait_timer

    li s0, 0
    li t0, 0x20000130
    li t1, 1
    sw t1, 0(t0)
    li t0, 0x20002008
    li t1, 0x1000
    sw t1, 0(t0)
    li t0, 0x800
    csrw mie, t0
    li t0, 2
    sw t0, 4(s2)
wait_uart:
    beqz s0, wait_uart
    li t0, 76
    bne s0, t0, fail

    csrw mie, zero
    la t0, maee_trap
    csrw mtvec, t0
    li s4, 0x00100000
    li s5, 0x8000
    csrr t0, 0x7c0
    and t0, t0, s5
    beqz t0, fail
    li t1, 0xfedcba9876543210
    sd t1, 4(s4)
    ld t2, 4(s4)
    bne t1, t2, fail

    csrc 0x7c0, s5
    li s6, 6
    la s7, mm_disabled_trap
    sd t1, 4(s4)
    j fail
mm_disabled_trap:
    csrs 0x7c0, s5
    li s6, 4
    la s7, mm_device_trap
    lw t0, 1(s2)
    j fail
mm_device_trap:
    li t0, -1
    csrw pmpaddr0, t0
    li t0, 0x1f
    csrw pmpcfg0, t0

    li s4, 0x41000000
    li t0, 0x70000000100000ef
    sd t0, 8(s4)
    li t0, 0x8000000000041000
    csrw satp, t0
    sfence.vma
    li s5, 0x200000
    csrs 0x7c0, s5
    csrr t0, 0x7c0
    and t0, t0, s5
    beqz t0, fail

    li s6, 9
    la s7, maee_disable
    j enter_supervisor

maee_disable:
    csrc 0x7c0, s5
    li s6, 12
    la s7, maee_strong_order
    j enter_supervisor

maee_strong_order:
    csrs 0x7c0, s5
    li t0, 0x80000000100000ef
    sd t0, 8(s4)
    sfence.vma
    li s6, 1
    la s7, maee_done
    j enter_supervisor

enter_supervisor:
    la t0, supervisor_maee
enter_s_mode:
    csrw mepc, t0
    li t0, 0x1800
    csrc mstatus, t0
    li t0, 0x800
    csrs mstatus, t0
    mret

supervisor_maee:
    csrr t0, 0x5c0
    and t0, t0, s5
    beqz t0, supervisor_fail
    li t0, 0x41001000
    li t1, 0x2468ace
    sd t1, 0(t0)
    ld t2, 0(t0)
    bne t1, t2, supervisor_fail
    ecall
supervisor_fail:
    ebreak

.balign 4
maee_trap:
    csrr t0, mcause
    bne t0, s6, fail
    jr s7

maee_done:
    csrw satp, zero
    sfence.vma

    /* D213ECV faults at the first S-context enable word until delegated. */
    li s1, 0x20002080
    li s2, 0x201ffffc
    li s6, 5
    la s7, plic_delegate
    la t0, supervisor_enable
    j enter_s_mode

plic_delegate:
    csrr t0, mtval
    bne t0, s1, fail
    li t0, 1
    sw t0, 0(s2)
    li s6, 7
    la s7, plic_done
    mret

supervisor_enable:
    lw t0, 0(s1)
    bnez t0, supervisor_fail
    li t1, 2
    sw t1, 0(s1)
    lw t0, 0(s1)
    bne t0, t1, supervisor_fail
    /* S-mode must not change the permission register. */
    sw zero, 0(s2)
    j supervisor_fail

plic_done:
    csrr t0, mtval
    bne t0, s2, fail
    lw t0, 0(s2)
    li t1, 1
    bne t0, t1, fail
    la a0, pass_message
    j print
#endif

fail:
    la a0, fail_message
print:
    csrw mie, zero
    li t0, 0x18710000
send:
    lbu t1, 0(a0)
    beqz t1, stop
    lw t2, 0x7c(t0)
    andi t2, t2, 2
    beqz t2, send
    sw t1, 0(t0)
    addi a0, a0, 1
    j send
stop:
    wfi
    j stop

#ifdef PBP_VERIFY_MAGIC
.balign 4
    .byte 0
image_magic:
    .ascii "AIC "
second_magic:
    .byte 0x36, 0x84, 0x29, 0xfa
pass_message:
    .asciz "D213 PBP verify magic PASS\r\n"
fail_message:
    .asciz "D213 PBP verify magic FAIL\r\n"
#else
.balign 4
trap:
    csrr t0, mcause
    bgez t0, fail
    andi t0, t0, 0xff
    li t1, 7
    beq t0, t1, timer_irq
    li t1, 11
    bne t0, t1, fail
    lw s0, 0(s3)
    sw zero, 4(s2)
    sw s0, 0(s3)
    mret
timer_irq:
    li t0, -1
    sw t0, 4(s1)
    sw t0, 0(s1)
    li s0, 1
    mret

pass_message:
    .asciz "D213 bare-metal PASS\r\n"
fail_message:
    .asciz "D213 bare-metal FAIL\r\n"
#endif
