#include "kernel.h"
#include "drivers.h"
#include "video.h"
#include "io.h"
#include "string.h"

enum { CONSOLE_NONE = 0, CONSOLE_VGA, CONSOLE_FB, CONSOLE_SILENT };
static int console_backend = CONSOLE_NONE;

void console_init(void) {
    serial_init();
    console_backend = CONSOLE_NONE;
}

void console_use_fb(void) { console_backend = CONSOLE_FB; }
void console_use_vga(void) { console_backend = CONSOLE_VGA; }
void console_use_silent(void) { console_backend = CONSOLE_SILENT; }

void kputchar(char c) {
    serial_putc(c);
    if (console_backend == CONSOLE_VGA) vga_putc(c);
    else if (console_backend == CONSOLE_FB) fbcon_putc(c);
}

void kputs(const char *s) {
    while (*s) kputchar(*s++);
}

void kprintf(const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    kvsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    kputs(buf);
}

void panic(const char *fmt, ...) {
    cli();
    char buf[768];
    va_list ap;
    va_start(ap, fmt);
    kvsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    kprintf("\n*** KERNEL PANIC: %s ***\n", buf);
    kprintf("System halted. Reboot to continue.\n");
    for (;;) {
        cli();
        hlt();
    }
}
