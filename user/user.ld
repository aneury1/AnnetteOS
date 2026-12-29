ENTRY(_start)

PHDRS
{
    text PT_LOAD FLAGS(5); /* R + X */
    data PT_LOAD FLAGS(6); /* R + W */
}

SECTIONS
{
    . = 0x00800000;

    .text : ALIGN(16)
    {
        *(.text*)
    } :text

    .rodata : ALIGN(16)
    {
        *(.rodata*)
    } :text

    .data : ALIGN(16)
    {
        *(.data*)
    } :data

    . = ALIGN(16);
    _bss_start = .;
    .bss :
    {
        *(COMMON)
        *(.bss*)
    } :data
    _bss_end = .;

    /DISCARD/ : { *(.eh_frame) *(.comment) *(.note*) }
}
