/* Helpers to call a flat userland program and to longjmp back to the
 * kernel when the program invokes SYS_EXIT. */
.section .text
.code32

.global program_call
.type program_call, @function
/* int program_call(void (*entry)(const char *args), const char *args) */
program_call:
    pushl %ebp
    pushl %ebx
    pushl %esi
    pushl %edi
    pushfl
    movl %esp, g_program_saved_esp
    movl 24(%esp), %eax     /* entry (4 regs + flags = 20 bytes, + ret = 24) */
    movl 28(%esp), %ecx     /* args */
    pushl %ecx
    call *%eax
    addl $4, %esp
    movl g_program_saved_esp, %esp
    popfl
    popl %edi
    popl %esi
    popl %ebx
    popl %ebp
    ret

.global program_exit_to_kernel
.type program_exit_to_kernel, @function
/* void program_exit_to_kernel(void) - never returns to its caller */
program_exit_to_kernel:
    movl g_program_saved_esp, %esp
    popfl
    popl %edi
    popl %esi
    popl %ebx
    popl %ebp
    ret

.section .bss
.align 4
.global g_program_saved_esp
g_program_saved_esp:
    .skip 4

.section .note.GNU-stack, "", @progbits
