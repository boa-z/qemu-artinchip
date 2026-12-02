ENTRY(_start)

MEMORY { rom (rx) : ORIGIN = 0, LENGTH = 64K }
SECTIONS
{
    .text : { *(.text.entry) *(.text*) } > rom
    .rodata : { *(.rodata*) *(.srodata*) } > rom
    /DISCARD/ : { *(.note*) *(.comment) }
}
