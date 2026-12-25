/* User programs: read-only code at 1 GiB, then writable data on its own page. */
ENTRY(_start)

PHDRS
{
    code PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
}

SECTIONS
{
    . = 0x40000000 + SIZEOF_HEADERS;

    .text : { *(.text.start) *(.text .text.*) } :code
    .rodata : { *(.rodata .rodata.*) } :code

    . = ALIGN(0x1000) + (. & 0xFFF);
    .data : { *(.data .data.*) } :data
    .bss : { *(COMMON) *(.bss .bss.*) } :data

    /DISCARD/ : { *(.eh_frame*) *(.note*) *(.comment*) }
}
