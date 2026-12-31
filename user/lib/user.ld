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
    /* The loader rejects empty PT_LOAD segments. Section collection may
       discard every writable global, so retain one byte of zero-fill. */
    .bss : { *(COMMON) *(.bss .bss.*) . = MAX(., 1); } :data

    /DISCARD/ : { *(.eh_frame*) *(.note*) *(.comment*) }
}
