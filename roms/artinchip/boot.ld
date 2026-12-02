/* SPDX-License-Identifier: GPL-2.0-or-later */

ENTRY(_start)

SECTIONS
{
    . = 0x30000000;
    .text : { *(.text.entry) *(.text*) }
    .rodata : { *(.rodata*) *(.srodata*) }
    .pbp_blocks 0x30009448 : { *(.pbp_blocks) }
    /DISCARD/ : { *(.note*) *(.comment) }
}
