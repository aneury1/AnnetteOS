#include "drivers.h"
#include "io.h"

#define COM1 0x3F8

void serial_init(void) {
    outb(COM1 + 1, 0x00); /* disable interrupts */
    outb(COM1 + 3, 0x80); /* enable DLAB */
    outb(COM1 + 0, 0x03); /* divisor 3 -> 38400 baud */
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03); /* 8N1 */
    outb(COM1 + 2, 0xC7); /* enable + clear FIFO */
    outb(COM1 + 4, 0x0B); /* RTS/DSR */
}

static int tx_empty(void) { return inb(COM1 + 5) & 0x20; }

void serial_putc(char c) {
    if (c == '\n') {
        while (!tx_empty()) {}
        outb(COM1, '\r');
    }
    while (!tx_empty()) {}
    outb(COM1, (uint8_t)c);
}

void serial_puts(const char *s) {
    while (*s) serial_putc(*s++);
}

int serial_has_data(void) { return (inb(COM1 + 5) & 0x01) != 0; }

int serial_read(void) {
    if (!serial_has_data()) return -1;
    return (int)inb(COM1);
}
