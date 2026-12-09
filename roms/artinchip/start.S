/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "boot-config.h"

.section .text.entry, "ax"
#if defined(ARTINCHIP_ROM_D12X) || defined(ARTINCHIP_ROM_D13X) || \
    defined(ARTINCHIP_ROM_D21X)
.option norelax
#endif
.globl _start
_start:
#if defined(ARTINCHIP_ROM_D33X)
    csrr t0, mhartid
    bnez t0, 1f
    li t0, 0x24004000
    li t1, -1
    sd t1, 0(t0)
    sd t1, 8(t0)
    li sp, 0x30050000
#elif defined(ARTINCHIP_ROM_D12P)
    li sp, 0x30042fe0
#elif defined(ARTINCHIP_ROM_D12X)
    li sp, 0x3004c000
#elif defined(ARTINCHIP_ROM_D21X)
    la t0, d21x_trap
    csrw mtvec, t0
    li t0, 0x24004000
    li t1, -1
    sd t1, 0(t0)
    li sp, 0x103000
#else
    li sp, 0x30140000
#endif
    call artinchip_boot
1:
    wfi
    j 1b

#ifdef ARTINCHIP_ROM_D21X
.balign 4
d21x_trap:
    csrr a0, mcause
    csrr a1, mepc
    call d21x_report_trap
    j 1b
.org 0x5ea
    j d21x_clock_query
.org 0x634
    li a0, 0
    ret
.org 0x9d2
    j d21x_verify_magic
d21x_clock_query:
    call d21x_report_clock_query
    j 1b
#endif

#ifdef ARTINCHIP_ROM_D12X
.org 0x552
    li a0, 0
    ret
.org 0x556
    li a0, 0
    ret
.org 0x6b0
    j artinchip_pbp_check_header
.org 0x6e2
    j artinchip_pbp_checksum
.org 0xa7e
    j artinchip_pbp_init_dma
.org 0xaf2
    j artinchip_pbp_alloc_dma
.org 0xb32
    j artinchip_pbp_release_dma
.org 0xb9a
    j artinchip_pbp_submit_dma
.org 0xbfc
    j artinchip_pbp_poll_dma
.org 0xd42
    j d12x_pbp_nor_prepare
.org 0xda6
    j d12x_pbp_nor_finish
.org 0xdc0
    j d12x_pbp_nor_failed
.org 0x5000
#endif

#ifdef ARTINCHIP_ROM_D13X
.org 0x550
    j d13x_pbp_use_checksum
.org 0x562
    j d13x_pbp_use_md5
.org 0x582
    j d13x_pbp_spi_index
.org 0x594
    j d13x_pbp_spi_encryption
.org 0x5b2
    j d13x_pbp_secure_boot
.org 0x5be
    j d13x_pbp_encrypted_boot
.org 0x78e
    j artinchip_pbp_check_header
.org 0x7c0
    j artinchip_pbp_checksum
.org 0xf80
    j artinchip_pbp_init_dma
.org 0xff4
    j artinchip_pbp_alloc_dma
.org 0x1034
    j artinchip_pbp_release_dma
.org 0x109c
    j artinchip_pbp_submit_dma
.org 0x10fe
    j artinchip_pbp_poll_dma
.org 0x1244
    j d13x_pbp_nor_prepare
.org 0x12a8
    j d13x_pbp_nor_finish
.org 0x12c2
    j d13x_pbp_nor_failed
.org 0x1956
    j d13x_pbp_read_nand
.org 0x1a00
#endif
