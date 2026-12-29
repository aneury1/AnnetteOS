#include "drivers.h"
#include "io.h"

static int mouse_ready;
static volatile mouse_listener_t listener;
static uint8_t packet[3];
static int cycle;

static int wait_write(void) {
    for (int i = 0; i < 100000; i++)
        if (!(inb(0x64) & 0x02)) return 1;
    return 0;
}

static int wait_read(void) {
    for (int i = 0; i < 100000; i++)
        if (inb(0x64) & 0x01) return 1;
    return 0;
}

static int ctrl_cmd(uint8_t cmd) {
    if (!wait_write()) return 0;
    outb(0x64, cmd);
    return 1;
}

static int aux_write(uint8_t val) {
    if (!ctrl_cmd(0xD4)) return 0;
    if (!wait_write()) return 0;
    outb(0x60, val);
    return 1;
}

static int read_ack(void) {
    for (int i = 0; i < 4; i++) {
        if (!wait_read()) return 0;
        if (inb(0x60) == 0xFA) return 1;
    }
    return 0;
}

void mouse_handler(void) {
    uint8_t status = inb(0x64);
    if (!(status & 0x20)) return;
    uint8_t b = inb(0x60);
    if (cycle == 0 && !(b & 0x08)) return; /* resync on first byte */
    packet[cycle++] = b;
    if (cycle < 3) return;
    cycle = 0;
    int dx = packet[1];
    int dy = packet[2];
    if (packet[0] & 0x10) dx -= 256;
    if (packet[0] & 0x20) dy -= 256;
    int buttons = packet[0] & 0x07;
    if (listener) listener(dx, -dy, buttons); /* convert to y-down */
}

void mouse_init(void) {
    mouse_ready = 0;
    cycle = 0;
    listener = 0;

    if (!ctrl_cmd(0xA8)) return;                 /* enable auxiliary port */
    if (!ctrl_cmd(0x20)) return;
    if (!wait_read()) return;
    uint8_t status = inb(0x60);
    status |= 0x02;  /* enable IRQ12 */
    status &= ~0x20; /* enable aux clock */
    if (!ctrl_cmd(0x60)) return;
    if (!wait_write()) return;
    outb(0x60, status);

    if (!aux_write(0xF6)) return;                /* set defaults */
    if (!read_ack()) return;
    if (!aux_write(0xF4)) return;                /* enable reporting */
    if (!read_ack()) return;

    irq_register(12, mouse_handler);
    pic_unmask(12);
    mouse_ready = 1;
}

void mouse_set_listener(mouse_listener_t l) { listener = l; }
int mouse_present(void) { return mouse_ready; }
