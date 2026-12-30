#ifndef _ANNETTE_SETJMP_H
#define _ANNETTE_SETJMP_H
typedef unsigned int jmp_buf[6];
int setjmp(jmp_buf env);
void longjmp(jmp_buf env, int val) __attribute__((noreturn));
#endif
