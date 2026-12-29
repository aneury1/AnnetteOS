ENTRY(_start)

SECTIONS
{
    . = 1M;
    _kernel_start = .;

    .boot : ALIGN(4K)
    {
        KEEP(*(.multiboot))
    }

    .text : ALIGN(4K)
    {
        *(.text*)
    }

    .rodata : ALIGN(4K)
    {
        *(.rodata*)
    }

    .data : ALIGN(4K)
    {
        *(.data*)
    }

    /* Embedded initrd (built from user/ programs + data files) */
    .initrd : ALIGN(4K)
    {
        _initrd_start = .;
        KEEP(*(.initrd))
        _initrd_end = .;
    }

    .bss : ALIGN(4K)
    {
        *(COMMON)
        *(.bss*)
    }

    _kernel_end = .;
    /DISCARD/ : { *(.eh_frame) *(.comment) *(.note*) }
}
