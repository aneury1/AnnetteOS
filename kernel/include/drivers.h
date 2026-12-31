#pragma once
#include <stdint.h>

/* ---- Serial (COM1) ---- */
void serial_init(void);
void serial_putc(char c);
void serial_puts(const char *s);
int serial_has_data(void);
int serial_read(void);

/* ---- Interrupts / PIC / PIT ---- */
void interrupts_init(void);
void pic_unmask(uint8_t irq);
void pic_mask(uint8_t irq);
void irq_register(uint8_t irq, void (*handler)(void));
void timer_init(uint32_t hz);
uint32_t timer_ticks(void);
uint32_t timer_ms(void);
void timer_sleep_ms(uint32_t ms);

/* ---- PS/2 keyboard ---- */
#define KEY_UP     0x101
#define KEY_DOWN   0x102
#define KEY_LEFT   0x103
#define KEY_RIGHT  0x104
#define KEY_F1     0x105
#define KEY_F2     0x106
#define KEY_F3     0x107
#define KEY_F4     0x108
#define KEY_HOME   0x109
#define KEY_END    0x10A
#define KEY_PGUP   0x10B
#define KEY_PGDN   0x10C
#define KEY_DELETE 0x10D
#define KEY_TAB    '\t'
#define KEY_ENTER  '\n'
#define KEY_BACKSPACE '\b'

typedef void (*key_listener_t)(int key);
typedef void (*key_release_listener_t)(int key);
void keyboard_init(void);
void keyboard_set_listener(key_listener_t listener);
void keyboard_set_release_listener(key_release_listener_t listener);
int keyboard_getchar(void);              /* non-blocking, -1 if empty */
int keyboard_get_release(void);          /* non-blocking key-up, -1 if empty */
int keyboard_getchar_blocking(void);
void keyboard_handler(void);

/* ---- PS/2 mouse ---- */
typedef void (*mouse_listener_t)(int dx, int dy, int buttons);
void mouse_init(void);
void mouse_set_listener(mouse_listener_t listener);
int mouse_present(void);
void mouse_handler(void);

/* ---- Real-time clock ---- */
typedef struct {
    int year, month, day, hour, minute, second;
} rtc_time_t;
void rtc_read(rtc_time_t *t);

/* ---- Power ---- */
void reboot(void);
void shutdown(void) __attribute__((noreturn));
