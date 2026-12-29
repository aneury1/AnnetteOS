#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define PACKED __attribute__((packed))
#define UNUSED(x) ((void)(x))
#define ALIGN_UP(x, a) (((x) + ((a) - 1)) & ~((a) - 1))

#define OS_NAME "AnnetteOS"
#define OS_VERSION "1.0"

/* Formatting core: works with any character sink. */
void kfmt(void (*out)(char, void *), void *ctx, const char *fmt, va_list ap);
int kvsnprintf(char *buf, size_t size, const char *fmt, va_list ap);
int ksnprintf(char *buf, size_t size, const char *fmt, ...);

/* Kernel console (serial + current video console). */
void console_init(void);
void console_use_fb(void);
void console_use_vga(void);
void console_use_silent(void);
void kputchar(char c);
void kputs(const char *s);
void kprintf(const char *fmt, ...);
void panic(const char *fmt, ...) __attribute__((noreturn));

/* Boot information gathered from Multiboot. */
extern uint32_t g_boot_magic;
extern uint32_t g_mem_lower_kb;
extern uint32_t g_mem_upper_kb;
extern char g_bootloader[64];
extern char g_cmdline[256];

/* Kernel command line flags (from bootloader). */
int cmdline_has(const char *flag);
