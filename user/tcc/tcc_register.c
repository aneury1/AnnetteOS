/*
 * Register the AnnetteOS/TinyCC userland runtime symbol table with a
 * libtcc state.  Generated code resolves libc, syscall, and 64-bit helper
 * calls against these absolute addresses.
 */
#include "libtcc.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <setjmp.h>
#include <time.h>
#include <math.h>
#include <sys/time.h>
#include <sys/mman.h>
#include "prog_include/annette.h"

extern void *alloca(size_t);
extern void *__alloca(size_t);

/* GCC/libgcc 32-bit helpers used by TCC-generated code. */
extern long long __divdi3(long long, long long);
extern long long __moddi3(long long, long long);
extern unsigned long long __udivdi3(unsigned long long, unsigned long long);
extern unsigned long long __umoddi3(unsigned long long, unsigned long long);
extern long long __ashldi3(long long, int);
extern long long __ashrdi3(long long, int);
extern unsigned long long __lshrdi3(unsigned long long, int);
extern float __floatundisf(unsigned long long);
extern double __floatundidf(unsigned long long);
extern long double __floatundixf(unsigned long long);
extern unsigned long long __fixunssfdi(float);
extern long long __fixsfdi(float);
extern unsigned long long __fixunsdfdi(double);
extern long long __fixdfdi(double);
extern unsigned long long __fixunsxfdi(long double);
extern long long __fixxfdi(long double);
extern unsigned int __fixunsdfsi(double);

/* Extra setjmp aliases from tcc_setjmp.S */
extern int _setjmp(jmp_buf env);
extern void _longjmp(jmp_buf env, int val);

void tcc_register_runtime(TCCState *s) {
#define SYM(name) tcc_add_symbol(s, #name, (const void *)(uintptr_t)&(name))
    /* data symbols */
    SYM(stdin);
    SYM(stdout);
    SYM(stderr);
    SYM(errno);
    SYM(environ);

    /* memory / stdlib */
    SYM(malloc);
    SYM(calloc);
    SYM(realloc);
    SYM(free);
    SYM(exit);
    SYM(_Exit);
    SYM(_exit);
    SYM(abort);
    SYM(atexit);
    SYM(atoi);
    SYM(atol);
    SYM(atof);
    SYM(strtol);
    SYM(strtoul);
    SYM(strtoll);
    SYM(strtoull);
    SYM(strtod);
    SYM(strtof);
    SYM(strtold);
    SYM(qsort);
    SYM(bsearch);
    SYM(abs);
    SYM(labs);
    SYM(llabs);
    SYM(rand);
    SYM(srand);
    SYM(getenv);
    SYM(realpath);
    SYM(system);
    SYM(alloca);
    SYM(__alloca);

    /* string and memory */
    SYM(memcpy);
    SYM(memmove);
    SYM(memset);
    SYM(memcmp);
    SYM(memchr);
    SYM(memrchr);
    SYM(bzero);
    SYM(strlen);
    SYM(strnlen);
    SYM(strcpy);
    SYM(strncpy);
    SYM(strcat);
    SYM(strncat);
    SYM(strcmp);
    SYM(strncmp);
    SYM(strcasecmp);
    SYM(strncasecmp);
    SYM(strchr);
    SYM(strrchr);
    SYM(strstr);
    SYM(strpbrk);
    SYM(strspn);
    SYM(strcspn);
    SYM(strtok);
    SYM(strdup);
    SYM(strndup);
    SYM(strerror);

    /* ctype */
    SYM(isalpha);
    SYM(isdigit);
    SYM(isalnum);
    SYM(isspace);
    SYM(isxdigit);
    SYM(isupper);
    SYM(islower);
    SYM(isprint);
    SYM(isgraph);
    SYM(ispunct);
    SYM(iscntrl);
    SYM(toupper);
    SYM(tolower);

    /* stdio */
    SYM(fopen);
    SYM(fdopen);
    SYM(freopen);
    SYM(fclose);
    SYM(fflush);
    SYM(fread);
    SYM(fwrite);
    SYM(fgetc);
    SYM(getc);
    SYM(getchar);
    SYM(ungetc);
    SYM(fgets);
    SYM(fputc);
    SYM(putc);
    SYM(putchar);
    SYM(fputs);
    SYM(puts);
    SYM(fseek);
    SYM(ftell);
    SYM(rewind);
    SYM(feof);
    SYM(ferror);
    SYM(clearerr);
    SYM(fileno);
    SYM(printf);
    SYM(fprintf);
    SYM(sprintf);
    SYM(snprintf);
    SYM(vprintf);
    SYM(vfprintf);
    SYM(vsprintf);
    SYM(vsnprintf);
    SYM(perror);

    /* files / POSIX */
    SYM(open);
    SYM(close);
    SYM(read);
    SYM(write);
    SYM(lseek);
    SYM(unlink);
    SYM(remove);
    SYM(rename);
    SYM(mkdir);
    SYM(rmdir);
    SYM(access);
    SYM(isatty);
    SYM(getcwd);

    /* time */
    SYM(time);
    SYM(localtime);
    SYM(gmtime);
    SYM(clock);
    SYM(gettimeofday);
    SYM(strftime);

    /* math */
    SYM(fabs);
    SYM(fabsf);
    SYM(floor);
    SYM(ceil);
    SYM(fmod);
    SYM(sqrt);
    SYM(ldexp);
    SYM(ldexpl);
    SYM(frexp);
    SYM(exp);
    SYM(log);
    SYM(log10);
    SYM(pow);
    SYM(sin);
    SYM(cos);
    SYM(tan);
    SYM(round);
    SYM(trunc);
    SYM(fmin);
    SYM(fmax);
    SYM(isnan);
    SYM(isinf);

    /* mmap stubs */
    SYM(mmap);
    SYM(munmap);
    SYM(mprotect);

    /* setjmp */
    SYM(setjmp);
    SYM(_setjmp);
    SYM(longjmp);
    SYM(_longjmp);

    /* AnnetteOS userland API */
    SYM(sys_write);
    SYM(sys_exit);
    SYM(sys_getchar);
    SYM(sys_readline);
    SYM(sys_uptime_ms);
    SYM(sys_ticks);
    SYM(sys_readfile);
    SYM(sys_getinfo);
    SYM(sys_sleep_ms);
    SYM(sys_net_dns);
    SYM(sys_net_connect);
    SYM(sys_net_send);
    SYM(sys_net_recv);
    SYM(sys_net_close);
    SYM(readline);
    SYM(format_ip);

    /* 64-bit integer and conversion helpers */
    SYM(__divdi3);
    SYM(__moddi3);
    SYM(__udivdi3);
    SYM(__umoddi3);
    SYM(__ashldi3);
    SYM(__ashrdi3);
    SYM(__lshrdi3);
    SYM(__floatundisf);
    SYM(__floatundidf);
    SYM(__floatundixf);
    SYM(__fixunssfdi);
    SYM(__fixsfdi);
    SYM(__fixunsdfdi);
    SYM(__fixdfdi);
    SYM(__fixunsxfdi);
    SYM(__fixxfdi);
    SYM(__fixunsdfsi);
#undef SYM
}
