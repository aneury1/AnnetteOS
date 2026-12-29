/*
 * AnnetteOS boot entry.
 * Contains both a Multiboot 1 header (for `qemu -kernel`) and a
 * Multiboot 2 header (for GRUB2 ISO / real hardware). The bootloader
 * leaves the magic value in EAX and the info pointer in EBX.
 */

/* ---------------- Multiboot 1 header ---------------- */
.set MB1_MAGIC,    0x1BADB002
.set MB1_FLAGS,    0x00000003          /* page-align modules + memory info */
.set MB1_CHECKSUM, -(MB1_MAGIC + MB1_FLAGS)

.section .multiboot, "a"
.align 4
mb1_header:
    .long MB1_MAGIC
    .long MB1_FLAGS
    .long MB1_CHECKSUM

/* ---------------- Multiboot 2 header ---------------- */
.set MB2_MAGIC,    0xE85250D6
.set MB2_ARCH,     0
.set MB2_LEN,      (mb2_header_end - mb2_header_start)
.set MB2_CHECKSUM, -(MB2_MAGIC + MB2_ARCH + MB2_LEN)

.align 8
mb2_header_start:
    .long MB2_MAGIC
    .long MB2_ARCH
    .long MB2_LEN
    .long MB2_CHECKSUM

    /* Framebuffer request tag: 1024x768x32 linear RGB (20 bytes) */
    .short 5
    .short 0
    .long 20
    .long 1024
    .long 768
    .long 32
    .long 0                 /* padding: all MB2 tags must be 8-byte aligned */

    /* End tag */
    .short 0
    .short 0
    .long 8
mb2_header_end:

/* ---------------- GDT ----------------
 * Flat 32-bit ring-0 code/data segments. We install our own GDT because
 * bootloaders use different selectors (GRUB uses 0x10/0x18, Multiboot1 via
 * QEMU uses 0x08/0x10), while the ISR stubs and IDT expect 0x08/0x10. */
.section .rodata
.align 8
gdt_start:
    .quad 0x0000000000000000            /* 0x00: null descriptor */
    .quad 0x00CF9A000000FFFF            /* 0x08: 32-bit code, base 0, 4 GiB */
    .quad 0x00CF92000000FFFF            /* 0x10: 32-bit data, base 0, 4 GiB */
gdt_end:

.section .data
.align 4
gdt_descriptor:
    .word gdt_end - gdt_start - 1
    .long gdt_start

/* ---------------- Stack & entry ---------------- */
.section .bss
.align 16
stack_bottom:
    .skip 32768
stack_top:

.section .text
.code32
.global _start
.type _start, @function
_start:
    cli
    lgdt gdt_descriptor
    ljmp $0x08, $1f
1:
    /* Use %cx so EAX (magic) and EBX (info pointer) stay intact. */
    mov $0x10, %cx
    mov %cx, %ds
    mov %cx, %es
    mov %cx, %fs
    mov %cx, %gs
    mov %cx, %ss
    mov $stack_top, %esp
    xor %ebp, %ebp

    /* Pass (magic, info) to kernel_main(magic, info) */
    push %ebx
    push %eax
    call kernel_main

.hang:
    cli
    hlt
    jmp .hang

.section .note.GNU-stack, "", @progbits
