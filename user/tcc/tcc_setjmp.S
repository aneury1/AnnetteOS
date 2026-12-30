/* Minimal i386 cdecl setjmp/longjmp for the freestanding TinyCC runtime.
 * jmp_buf layout: ebx, esi, edi, ebp, esp, eip.
 */
.section .text
.code32

.globl setjmp
.globl _setjmp
.type setjmp, @function
setjmp:
_setjmp:
    movl 4(%esp), %edx        /* jmp_buf pointer */
    movl %ebx,  0(%edx)
    movl %esi,  4(%edx)
    movl %edi,  8(%edx)
    movl %ebp, 12(%edx)
    leal 4(%esp), %eax        /* stack pointer after returning */
    movl %eax, 16(%edx)
    movl 0(%esp), %eax        /* return address */
    movl %eax, 20(%edx)
    xorl %eax, %eax
    ret
.size setjmp, .-setjmp

.globl longjmp
.globl _longjmp
.type longjmp, @function
longjmp:
_longjmp:
    movl 4(%esp), %edx        /* jmp_buf pointer */
    movl 8(%esp), %eax        /* return value */
    testl %eax, %eax
    jnz 1f
    movl $1, %eax
1:
    movl 0(%edx), %ebx
    movl 4(%edx), %esi
    movl 8(%edx), %edi
    movl 12(%edx), %ebp
    movl 20(%edx), %ecx       /* target eip */
    movl 16(%edx), %esp       /* restore stack */
    jmp *%ecx
.size longjmp, .-longjmp


/* int tcc_call_on_stack(void *stack_top, int (*fn)(const void *), const void *arg)
 * Calls fn(arg) on a caller-provided, 16-byte aligned stack top and restores
 * the original stack before returning fn's result. */
.globl tcc_call_on_stack
.type tcc_call_on_stack, @function
tcc_call_on_stack:
    pushl %ebp
    movl %esp, %ebp
    pushl %ebx
    pushl %esi
    pushl %edi
    movl %esp, %esi          /* save caller stack pointer (esi is callee-saved) */
    movl 8(%ebp), %esp       /* switch to new stack top (16-byte aligned) */
    subl $12, %esp           /* align stack before pushing the argument */
    pushl 16(%ebp)           /* fn arg */
    call *12(%ebp)           /* fn(arg) */
    movl %esi, %esp          /* restore original stack */
    popl %edi
    popl %esi
    popl %ebx
    popl %ebp
    ret
.size tcc_call_on_stack, .-tcc_call_on_stack

.section .note.GNU-stack, "", @progbits
