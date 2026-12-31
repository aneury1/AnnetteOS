/* Startup stub linked into standalone ELF executables produced by the
 * in-OS TinyCC driver.  The kernel enters with a single const char *args
 * argument at 4(%esp), matching program_call() in kernel/arch/program.s.
 */
.section .text
.code32
.global _start
.type _start, @function
_start:
    movl 4(%esp), %eax
    pushl %eax
    call __annette_start
1:  hlt
    jmp 1b
.size _start, . - _start

.section .note.GNU-stack, "", @progbits
