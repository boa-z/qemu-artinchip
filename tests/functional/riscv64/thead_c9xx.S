/* SPDX-License-Identifier: GPL-2.0-or-later */

.equ MXSTATUS_MM, 1 << 15
.equ MXSTATUS_MAEE, 1 << 21
.equ MXSTATUS_UCME, 1 << 16
.equ MXSTATUS_THEADISAEE, 1 << 22
.equ MSTATUS_MPRV, 1 << 17
.equ MENVCFG_PBMTE, 1 << 62
.equ PTE_V, 0x01
.equ PTE_R, 0x02
.equ PTE_W, 0x04
.equ PTE_X, 0x08
.equ PTE_A, 0x40
.equ PTE_D, 0x80
.equ TEST_VALUE, 0x0123456789abcdef

.macro expect cause, address, resume
    li s0, \cause
    mv s1, \address
    la s2, \resume
.endm

.macro access_as_supervisor
    csrs mstatus, s4
.endm

.section .text
.globl _start
.balign 4
_start:
    la t0, trap
    csrw mtvec, t0
    li s0, -1
    li s4, MSTATUS_MPRV
    la a0, data_page
    li a1, TEST_VALUE

#if defined(TEST_MEMIDX)
    li a2, 3
    add a3, a0, a2
    .insn r 0x0b, 5, 0x30, a1, a0, a2
    ld a4, 0(a3)
    bne a4, a1, fail
    .insn r 0x0b, 4, 0x30, a4, a0, a2
    bne a4, a1, fail

    mv a4, a3
    .insn r 0x0b, 4, 0x3e, a5, a4, x31
    bne a5, a1, fail
    addi t0, a3, -4
    bne a4, t0, fail

    li t0, MXSTATUS_MM
    csrc 0x7c0, t0
    li a4, -1
    expect 4, a3, memidx_load_trap
    .insn r 0x0b, 4, 0x30, a4, a0, a2
    j fail
memidx_load_trap:
    li t0, -1
    bne a4, t0, fail
    expect 6, a3, memidx_store_trap
    .insn r 0x0b, 5, 0x30, a1, a0, a2
    j fail
memidx_store_trap:
    mv a4, a3
    expect 4, a3, meminc_load_trap
    .insn r 0x0b, 4, 0x3c, a5, a4, x8
    j fail
meminc_load_trap:
    bne a4, a3, fail
    bne a5, a1, fail
    expect 6, a3, meminc_store_trap
    .insn r 0x0b, 5, 0x3c, a1, a4, x8
    j fail
meminc_store_trap:
    bne a4, a3, fail
#elif defined(TEST_FMEMIDX)
    li t0, 0x2000
    csrs mstatus, t0
    fmv.d.x ft0, a1
    li a2, 3
    add a3, a0, a2
    .insn r 0x0b, 7, 0x30, x0, a0, a2
    ld a4, 0(a3)
    bne a4, a1, fail
    .insn r 0x0b, 6, 0x30, x1, a0, a2
    fmv.x.d a4, ft1
    bne a4, a1, fail

    li t0, MXSTATUS_MM
    csrc 0x7c0, t0
    expect 4, a3, fmemidx_load_trap
    .insn r 0x0b, 6, 0x30, x1, a0, a2
    j fail
fmemidx_load_trap:
    fmv.x.d a4, ft1
    bne a4, a1, fail
    expect 6, a3, fmemidx_store_trap
    .insn r 0x0b, 7, 0x30, x0, a0, a2
    j fail
fmemidx_store_trap:
#elif defined(TEST_MEMPAIR)
    addi a3, a0, 4
    not a2, a1
    .insn r 0x0b, 5, 0x7c, a1, a3, a2
    .insn r 0x0b, 4, 0x7c, a4, a3, a5
    bne a4, a1, fail
    bne a5, a2, fail
    li t0, MXSTATUS_MM
    csrc 0x5c0, t0
    csrr t1, 0x7c0
    and t1, t1, t0
    bnez t1, fail
    expect 4, a3, pair_load_trap
    .insn r 0x0b, 4, 0x7c, a4, a3, a5
    j fail
pair_load_trap:
    expect 6, a3, pair_store_trap
    .insn r 0x0b, 5, 0x7c, a1, a3, a2
    j fail
pair_store_trap:
    call map_sv39
    li a3, 4088
    li a6, 4096
    li a4, -1
    li a5, -2
    expect 13, a6, pair_second_load_trap
    access_as_supervisor
    .insn r 0x0b, 4, 0x7c, a4, a3, a5
    j fail
pair_second_load_trap:
    li t0, -1
    bne a4, t0, fail
    li t0, -2
    bne a5, t0, fail
    expect 15, a6, pair_second_store_trap
    access_as_supervisor
    .insn r 0x0b, 5, 0x7c, a1, a3, a2
    j fail
pair_second_store_trap:
    add t0, a0, a3
    ld t0, 0(t0)
    bne t0, a1, fail
#elif defined(TEST_ZERO_BASE)
    call map_sv39
    access_as_supervisor
    .insn r 0x0b, 5, 0x34, a1, zero, x8
    .insn r 0x0b, 4, 0x34, a2, zero, x8
    .insn r 0x0b, 5, 0x3c, a1, zero, x16
    .insn r 0x0b, 4, 0x3c, a3, zero, x16
    csrc mstatus, s4
    bne a2, a1, fail
    bne a3, a1, fail
    ld t0, 8(a0)
    bne t0, a1, fail
    ld t0, 0(a0)
    bne t0, a1, fail
#elif defined(TEST_AD)
    call map_sv39
    csrr a6, 0x7c0
    li a7, MXSTATUS_MAEE
    csrs 0x7c0, a7
    call check_ad
    csrc 0x7c0, a7
    call check_ad
    csrw 0x7c0, a6
#elif defined(TEST_PMP)
    li t0, 0x3ff
    csrw pmpaddr0, t0
    csrr t1, pmpaddr0
    bnez t1, fail
    li t0, 0x1f
    csrw pmpcfg0, t0
    csrr t1, pmpaddr0
    li t0, 0x3ff
    bne t0, t1, fail
#elif defined(TEST_MAEE)
    call map_sv39
    li t0, MXSTATUS_MAEE
    csrs 0x7c0, t0
    sd a1, 3(a0)
    li a3, 3
    access_as_supervisor
    ld t0, 0(a3)
    csrc mstatus, s4
    bne t0, a1, fail

    li t0, 1 << 63
    or t0, t0, s5
    sd t0, 0(s6)
    sfence.vma
    expect 4, a3, maee_cold_trap
    access_as_supervisor
    .insn r 0x0b, 4, 0x30, a4, a3, zero
    j fail
maee_cold_trap:
    access_as_supervisor
    ld t0, 0(zero)
    csrc mstatus, s4
    expect 4, a3, maee_warm_trap
    access_as_supervisor
    .insn r 0x0b, 4, 0x30, a4, a3, zero
    j fail
maee_warm_trap:
    li t0, 0x00000073
    sw t0, 0(a0)
    fence.i
    ori s5, s5, PTE_X
    li t0, 1 << 63
    or t0, t0, s5
    sd t0, 0(s6)
    sfence.vma
    expect 1, zero, maee_fetch_trap
    csrw mepc, zero
    mret
maee_fetch_trap:
    sd s5, 0(s6)
    sfence.vma
    expect 9, zero, maee_ecall_trap
    csrw mepc, zero
    mret
maee_ecall_trap:
    li t0, 1 << 63
    or t0, t0, s5
    sd t0, 0(s6)
    li t0, MXSTATUS_MAEE
    csrc 0x7c0, t0
    expect 13, a3, maee_off_trap
    access_as_supervisor
    ld t0, 0(a3)
    j fail
maee_off_trap:
#elif defined(TEST_SATP_C906) || defined(TEST_SATP_RV64)
    li t0, (8 << 60) | (0x5aa5 << 44) | ((1 << 44) - 1)
    csrw satp, t0
    csrr t1, satp
#ifdef TEST_SATP_C906
    li t2, (8 << 60) | (0x5aa5 << 44) | ((1 << 28) - 1)
    bne t1, t2, fail
    li t3, MXSTATUS_MAEE
    csrs 0x7c0, t3
    csrw satp, zero
    csrw satp, t0
    csrr t1, satp
    bne t1, t2, fail
#else
    bne t1, t0, fail
#endif
#elif defined(TEST_MAEE_IO)
    call map_sv39
    li t0, (0x100000 >> 2) | PTE_V | PTE_R | PTE_A
    sd t0, 0(s6)
    sfence.vma
    li a3, 1
    expect 4, a3, platform_io_trap
    access_as_supervisor
    lw t0, 0(a3)
    j fail
platform_io_trap:
    li t0, MXSTATUS_MAEE
    csrs 0x7c0, t0
    expect 5, a3, maee_io_trap
    access_as_supervisor
    lw t0, 0(a3)
    j fail
maee_io_trap:
#elif defined(TEST_CSR_C906) || defined(TEST_CSR_C906_RTL) || defined(TEST_CSR_C907FD)
    li a3, MXSTATUS_MM | MXSTATUS_MAEE
#if defined(TEST_CSR_C906_RTL)
    li a4, MXSTATUS_MM | MXSTATUS_MAEE
#else
    li a4, MXSTATUS_MM
#endif
    csrr t0, 0x7c0
    srli t1, t0, 30
    li t2, 3
    bne t1, t2, fail
    and t0, t0, a3
    bne t0, a4, fail
    csrr t0, 0x5c0
    and t0, t0, a3
    bne t0, a4, fail

    li a5, MXSTATUS_MAEE
    csrs 0x7c0, a5
#if defined(TEST_CSR_C907FD)
    li a5, 0
#endif
    csrr t0, 0x7c0
    li t1, MXSTATUS_MAEE
    and t0, t0, t1
    bne t0, a5, fail

    call map_sv39
    csrw satp, zero
    expect 9, zero, csr_supervisor_trap
    la t0, csr_supervisor
    csrw mepc, t0
    mret
csr_supervisor:
    li t0, MXSTATUS_MM | MXSTATUS_MAEE
    csrc 0x5c0, t0
    csrr t0, 0x5c0
    srli t1, t0, 30
    li t2, 1
    bne t1, t2, csr_supervisor_fail
    and t0, t0, a3
    bne t0, a5, csr_supervisor_fail
    ecall
csr_supervisor_fail:
    ebreak
csr_supervisor_trap:
    csrr t0, 0x7c0
    and t0, t0, a3
    bne t0, a5, fail
#elif defined(TEST_XSTATUS_GATES)
    li a2, MXSTATUS_THEADISAEE | MXSTATUS_UCME
    csrr t0, 0x7c0
    and t0, t0, a2
    bne t0, a2, fail
    sd a1, 0(a0)
    call gated_load
    bne a4, a1, fail
    csrc 0x7c0, a2
    csrr t0, 0x5c0
    and t0, t0, a2
    bnez t0, fail
    ld a4, 0(a0)
    bne a4, a1, fail
    la t0, gated_load
    lwu t1, 0(t0)
    expect 2, t1, gated_load_trap
    call gated_load
    j fail
gated_load_trap:
    li t0, MXSTATUS_THEADISAEE
    csrs 0x7c0, t0
    call gated_load
    bne a4, a1, fail

    li t0, -1
    csrw pmpaddr0, t0
    li t0, 0x1f
    csrw pmpcfg0, t0
    li t0, 3 << 11
    csrc mstatus, t0
    li t0, 1 << 11
    csrs mstatus, t0
    expect 9, zero, gated_supervisor_return
    la t0, gated_supervisor
    csrw mepc, t0
    mret
gated_supervisor:
    csrs 0x5c0, a2
    .insn i 0x0b, 0, zero, a0, 37
    ecall
gated_supervisor_return:
    csrr t0, 0x7c0
    and t0, t0, a2
    li t1, MXSTATUS_THEADISAEE
    bne t0, t1, fail
    la t0, gated_user_cva
    lwu t1, 0(t0)
    expect 2, t1, gated_ucme_trap
    li t1, 3 << 11
    csrc mstatus, t1
    csrw mepc, t0
    mret
gated_user_cva:
    .insn i 0x0b, 0, zero, a0, 37
    ecall
gated_ucme_trap:
    li t0, MXSTATUS_UCME
    csrs 0x7c0, t0
    la t0, gated_user_cva
    expect 8, zero, gated_ucme_return
    li t1, 3 << 11
    csrc mstatus, t1
    csrw mepc, t0
    mret
gated_ucme_return:
    la t0, gated_user_iva
    lwu t1, 0(t0)
    expect 2, t1, gated_iva_trap
    li t1, 3 << 11
    csrc mstatus, t1
    csrw mepc, t0
    mret
gated_user_iva:
    .insn i 0x0b, 0, zero, a0, 38
    ecall
gated_iva_trap:
    csrc 0x7c0, a2
#elif defined(TEST_XSTATUS_MIGRATION)
    li a2, MXSTATUS_UCME | MXSTATUS_THEADISAEE
    csrc 0x7c0, a2
    la a3, ready_message
    li t0, 0x10000000
1:
    lbu t1, 0(a3)
    beqz t1, 2f
    sb t1, 0(t0)
    addi a3, a3, 1
    j 1b
2:
    lbu t1, 5(t0)
    andi t1, t1, 1
    beqz t1, 2b
    lbu t1, 0(t0)
    li t2, 'g'
    bne t1, t2, fail
    csrr t0, 0x7c0
    and t0, t0, a2
    bnez t0, fail
    la t0, migrated_load
    lwu t1, 0(t0)
    expect 2, t1, migrated_load_trap
.balign 4
migrated_load:
    .insn r 0x0b, 4, 0x30, a4, a0, zero
    j fail
migrated_load_trap:
#elif defined(TEST_SV48_PBMT)
    call map_sv39
    la t0, root_sv48
    la t1, root_sv39
    srli t1, t1, 2
    ori t1, t1, PTE_V
    sd t1, 0(t0)
    srli t0, t0, 12
    li t1, 9 << 60
    or t0, t0, t1
    csrw satp, t0
    csrr t1, satp
    bne t0, t1, fail
    li t0, 1 << 61
    or t0, t0, s5
    sd t0, 0(s6)
    sfence.vma
    sd a1, 0(a0)
    access_as_supervisor
    ld t0, 0(zero)
    csrc mstatus, s4
    bne t0, a1, fail
    li t0, MENVCFG_PBMTE
    csrc 0x30a, t0
    sfence.vma
    expect 13, zero, pbmt_off_trap
    access_as_supervisor
    ld t0, 0(zero)
    j fail
pbmt_off_trap:
    li t0, MENVCFG_PBMTE
    csrs 0x30a, t0
    li t0, 3 << 61
    or t0, t0, s5
    sd t0, 0(s6)
    sfence.vma
    expect 13, zero, pbmt_reserved_trap
    access_as_supervisor
    ld t0, 0(zero)
    j fail
pbmt_reserved_trap:
#elif defined(TEST_ZBS)
    .option push
    .option arch, +zbs
    li t0, 63
    bset t1, zero, t0
    li t2, 1 << 63
    bne t1, t2, fail
    bexti t2, t1, 63
    li t3, 1
    bne t2, t3, fail
    bclr t2, t1, t0
    bnez t2, fail
    binvi t2, t1, 63
    bnez t2, fail
    .option pop
#elif defined(TEST_PMU)
    li t0, 0xfffffffd
    csrw mcountinhibit, t0
    csrr t1, mcountinhibit
    bne t1, t0, fail
    csrw mhpmcounter3, a1
    csrw mhpmcounter31, a1
    csrr t0, mhpmcounter3
    csrr t1, mhpmcounter31
    bne t0, a1, fail
    bne t1, a1, fail
#elif defined(TEST_FP)
    .option push
    .option arch, +zfh, +zfa, +zfbfmin
    li t0, 1 << 13
    csrs mstatus, t0
    fli.h ft0, 1.0
    fadd.h ft1, ft0, ft0
    fmv.x.h t0, ft1
    li t1, 0x4000
    bne t0, t1, fail
    fli.s ft0, 1.0
    fcvt.bf16.s ft1, ft0
    fmv.x.h t0, ft1
    li t1, 0x3f80
    bne t0, t1, fail
    fcvt.s.bf16 ft0, ft1
    fmv.x.w t0, ft0
    li t1, 0x3f800000
    bne t0, t1, fail
    .option pop
#elif defined(TEST_EPMP)
    li t0, 4
    csrw 0x747, t0
    li t1, 0x9f
    csrw pmpcfg0, t1
    li t1, 0x4000
    csrw pmpaddr0, t1
    csrr t2, pmpaddr0
    bne t1, t2, fail
    csrw 0x747, zero
    csrw 0x747, t0
    csrr t2, 0x747
    and t2, t2, t0
    bnez t2, fail
    csrw pmpaddr0, zero
    csrr t2, pmpaddr0
    bne t1, t2, fail
#elif defined(TEST_ZICBOP)
    .option push
    .option arch, +zicbop
    prefetch.i 0(a0)
    prefetch.r 0(a0)
    prefetch.w 0(a0)
    .option pop
#elif defined(TEST_STD_ALIGNED)
    addi a3, a0, 3
    expect 6, a3, std_store_trap
    sd a1, 0(a3)
    j fail
std_store_trap:
    expect 4, a3, std_load_trap
    ld a4, 0(a3)
    j fail
std_load_trap:
#elif defined(TEST_STD_UNALIGNED)
    sd a1, 3(a0)
    ld a4, 3(a0)
    bne a4, a1, fail
#endif

    la a0, pass_message
    j print

#if defined(TEST_XSTATUS_GATES)
.balign 4
gated_load:
    .insn r 0x0b, 4, 0x30, a4, a0, zero
    ret
#endif

#if defined(TEST_AD)
check_ad:
    andi t0, s5, ~(PTE_A | PTE_D)
    sd t0, 0(s6)
    sfence.vma
    expect 13, zero, ad_load_trap
    access_as_supervisor
    ld t0, 0(zero)
    j fail
ad_load_trap:
    ld t1, 0(s6)
    andi t1, t1, PTE_A | PTE_D
    bnez t1, fail
    andi t0, s5, ~PTE_D
    sd t0, 0(s6)
    sfence.vma
    expect 15, zero, ad_store_trap
    access_as_supervisor
    sd a1, 0(zero)
    j fail
ad_store_trap:
    ld t1, 0(s6)
    andi t1, t1, PTE_D
    bnez t1, fail
    sd s5, 0(s6)
    sfence.vma
    access_as_supervisor
    sd a1, 0(zero)
    ld t0, 0(zero)
    csrc mstatus, s4
    bne t0, a1, fail
    ret
#endif

map_sv39:
    li t0, -1
    csrw pmpaddr0, t0
    li t0, 0x1f
    csrw pmpcfg0, t0
    la t0, root_sv39
    la t1, middle_table
    la s6, leaf_table
    srli t2, t1, 2
    ori t2, t2, PTE_V
    sd t2, 0(t0)
    srli t2, s6, 2
    ori t2, t2, PTE_V
    sd t2, 0(t1)
    srli s5, a0, 2
    ori s5, s5, PTE_V | PTE_R | PTE_W | PTE_A | PTE_D
    sd s5, 0(s6)
    srli t0, t0, 12
    li t1, 8 << 60
    or t0, t0, t1
    csrw satp, t0
    sfence.vma
    li t0, 3 << 11
    csrc mstatus, t0
    li t0, 1 << 11
    csrs mstatus, t0
    ret

.balign 4
trap:
    csrc mstatus, s4
    li t0, 3 << 11
    csrc mstatus, t0
    li t0, 1 << 11
    csrs mstatus, t0
    csrr t0, mcause
    bne t0, s0, fail
    csrr t0, mtval
    bne t0, s1, fail
    li s0, -1
    jr s2

fail:
    csrc mstatus, s4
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
    .asciz "C9xx PASS\r\n"
#if defined(TEST_XSTATUS_MIGRATION)
ready_message:
    .asciz "C9xx READY\r\n"
#endif
fail_message:
    .asciz "C9xx FAIL\r\n"

.section .bss
.balign 4096
data_page:
    .space 4096
root_sv48:
    .space 4096
root_sv39:
    .space 4096
middle_table:
    .space 4096
leaf_table:
    .space 4096
