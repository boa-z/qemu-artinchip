/* SPDX-License-Identifier: GPL-2.0-or-later */

.section .text.entry, "ax"
#if !defined(ARTINCHIP_D33X_ROM) && !defined(ARTINCHIP_D126_ROM)
.option norelax
#endif
.globl _start
_start:
#if defined(ARTINCHIP_D33X_ROM)
    csrr t0, mhartid
    bnez t0, 1f
    li t0, 0x24004000
    li t1, -1
    sd t1, 0(t0)
    sd t1, 8(t0)
    li sp, 0x30050000
#elif defined(ARTINCHIP_D126_ROM)
    li sp, 0x30042fe0
#else
    li sp, 0x30140000
#endif
    call demo88_boot
1:
    wfi
    j 1b

#if !defined(ARTINCHIP_D33X_ROM) && !defined(ARTINCHIP_D126_ROM)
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
    j d13x_pbp_check_header
.org 0x7c0
    j d13x_pbp_checksum
.org 0xf80
    j d13x_pbp_init_dma
.org 0xff4
    j d13x_pbp_alloc_dma
.org 0x1034
    j d13x_pbp_release_dma
.org 0x109c
    j d13x_pbp_submit_dma
.org 0x10fe
    j d13x_pbp_poll_dma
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
