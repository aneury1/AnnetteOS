#include "drivers.h"
#include "io.h"

static const char keymap[128] = {
    [0x01] = 27,  /* Escape */
    [0x02] = '1', [0x03] = '2', [0x04] = '3', [0x05] = '4', [0x06] = '5',
    [0x07] = '6', [0x08] = '7', [0x09] = '8', [0x0A] = '9', [0x0B] = '0',
    [0x0C] = '-', [0x0D] = '=', [0x0E] = '\b', [0x0F] = '\t',
    [0x10] = 'q', [0x11] = 'w', [0x12] = 'e', [0x13] = 'r', [0x14] = 't',
    [0x15] = 'y', [0x16] = 'u', [0x17] = 'i', [0x18] = 'o', [0x19] = 'p',
    [0x1A] = '[', [0x1B] = ']', [0x1C] = '\n',
    [0x1E] = 'a', [0x1F] = 's', [0x20] = 'd', [0x21] = 'f', [0x22] = 'g',
    [0x23] = 'h', [0x24] = 'j', [0x25] = 'k', [0x26] = 'l', [0x27] = ';',
    [0x28] = '\'', [0x29] = '`', [0x2B] = '\\',
    [0x2C] = 'z', [0x2D] = 'x', [0x2E] = 'c', [0x2F] = 'v', [0x30] = 'b',
    [0x31] = 'n', [0x32] = 'm', [0x33] = ',', [0x34] = '.', [0x35] = '/',
    [0x39] = ' ',
};

static const char shiftmap[128] = {
    [0x02] = '!', [0x03] = '@', [0x04] = '#', [0x05] = '$', [0x06] = '%',
    [0x07] = '^', [0x08] = '&', [0x09] = '*', [0x0A] = '(', [0x0B] = ')',
    [0x0C] = '_', [0x0D] = '+',
    [0x1A] = '{', [0x1B] = '}', [0x1C] = '\n',
    [0x27] = ':', [0x28] = '"', [0x29] = '~', [0x2B] = '|',
    [0x33] = '<', [0x34] = '>', [0x35] = '?',
    [0x39] = ' ',
};

static volatile int shift_l, shift_r, caps, extended, ctrl;
static volatile key_listener_t listener;

#define KBD_RING_SIZE 128
static volatile int ring[KBD_RING_SIZE];
static volatile int ring_head, ring_tail;

static void deliver(int key) {
    if (listener) {
        listener(key);
        return;
    }
    int next = (ring_head + 1) % KBD_RING_SIZE;
    if (next != ring_tail) {
        ring[ring_head] = key;
        ring_head = next;
    }
}

static void handle_extended(uint8_t code) {
    switch (code) {
    case 0x48: deliver(KEY_UP); break;
    case 0x50: deliver(KEY_DOWN); break;
    case 0x4B: deliver(KEY_LEFT); break;
    case 0x4D: deliver(KEY_RIGHT); break;
    case 0x47: deliver(KEY_HOME); break;
    case 0x4F: deliver(KEY_END); break;
    case 0x49: deliver(KEY_PGUP); break;
    case 0x51: deliver(KEY_PGDN); break;
    case 0x53: deliver(KEY_DELETE); break;
    case 0x1C: deliver('\n'); break;
    case 0x35: deliver('/'); break;
    case 0x3B: deliver(KEY_F1); break;
    case 0x3C: deliver(KEY_F2); break;
    case 0x3D: deliver(KEY_F3); break;
    case 0x3E: deliver(KEY_F4); break;
    default: break;
    }
}

void keyboard_handler(void) {
    uint8_t sc = inb(0x60);

    if (sc == 0xE0) { extended = 1; return; }
    if (extended) {
        extended = 0;
        if (!(sc & 0x80)) handle_extended(sc & 0x7F);
        return;
    }
    if (sc & 0x80) { /* key release */
        uint8_t code = sc & 0x7F;
        if (code == 0x2A) shift_l = 0;
        else if (code == 0x36) shift_r = 0;
        else if (code == 0x1D) ctrl = 0;
        return;
    }
    if (sc == 0x2A) { shift_l = 1; return; }
    if (sc == 0x36) { shift_r = 1; return; }
    if (sc == 0x1D) { ctrl = 1; return; }
    if (sc == 0x3A) { caps = !caps; return; }
    if (sc >= 0x3B && sc <= 0x3E) { /* F1..F4 are single-byte scancodes */
        deliver(KEY_F1 + (sc - 0x3B));
        return;
    }

    int shift = shift_l || shift_r;
    char base = keymap[sc];
    char c = 0;
    if (base >= 'a' && base <= 'z' && ctrl) {
        deliver(base - 'a' + 1); /* Ctrl+A..Z -> control codes */
        return;
    }
    if (base >= 'a' && base <= 'z') {
        c = (shift ^ caps) ? (char)(base - 32) : base;
    } else if (shift) {
        c = shiftmap[sc];
    } else {
        c = base;
    }
    if (c) deliver((unsigned char)c);
}

void keyboard_init(void) {
    /* Flush pending controller output. */
    for (int i = 0; i < 16 && (inb(0x64) & 1); i++) (void)inb(0x60);
    shift_l = shift_r = caps = extended = ctrl = 0;
    ring_head = ring_tail = 0;
    listener = 0;
    irq_register(1, keyboard_handler);
    pic_unmask(1);
}

void keyboard_set_listener(key_listener_t l) { listener = l; }

int keyboard_getchar(void) {
    if (ring_head == ring_tail) return -1;
    int c = ring[ring_tail];
    ring_tail = (ring_tail + 1) % KBD_RING_SIZE;
    return c;
}

int keyboard_getchar_blocking(void) {
    for (;;) {
        uint32_t f = irq_save();
        if (ring_head != ring_tail) {
            int c = ring[ring_tail];
            ring_tail = (ring_tail + 1) % KBD_RING_SIZE;
            irq_restore(f);
            return c;
        }
        irq_restore(f);
        hlt();
    }
}
