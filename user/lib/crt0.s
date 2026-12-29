/* Userland entry point for AnnetteOS flat binaries.
 * The kernel calls _start(args) with the command line string.
 */
.section .text
.code32
.global _start
.type _start, @function
_start:
    movl 4(%esp), %edx        /* args pointer */
    movl $_bss_start, %edi
    movl $_bss_end, %ecx
    subl %edi, %ecx
    xorl %eax, %eax
    cld
    rep stosb                 /* zero .bss */
    pushl %edx
    call main
    addl $4, %esp
    movl %eax, %ebx
    movl $1, %eax             /* SYS_EXIT */
    int $0x80
1:  jmp 1b

.section .note.GNU-stack, "", @progbits
