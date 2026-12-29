/* Keyboard test: echoes decoded keys (including arrows and F-keys) until ESC. */
#include "annette.h"

static const char *key_name(int c) {
    switch (c) {
    case 0x101: return "Up";
    case 0x102: return "Down";
    case 0x103: return "Left";
    case 0x104: return "Right";
    case 0x105: return "F1";
    case 0x106: return "F2";
    case 0x107: return "F3";
    case 0x108: return "F4";
    case 0x109: return "Home";
    case 0x10A: return "End";
    case 0x10B: return "PageUp";
    case 0x10C: return "PageDown";
    case 0x10D: return "Delete";
    default: return 0;
    }
}

int main(const char *args) {
    (void)args;
    puts("Keyboard test - press keys (arrows/F1..F4 supported), ESC quits.");
    int count = 0;
    for (;;) {
        int c = getchar();
        if (c == 27) break;
        count++;
        const char *name = key_name(c);
        if (name) printf("[%d] %s (0x%x)\n", count, name, c);
        else if (c == '\n') printf("[%d] Enter (10)\n", count);
        else if (c == '\b') printf("[%d] Backspace (8)\n", count);
        else if (c == '\t') printf("[%d] Tab (9)\n", count);
        else if (c >= 32 && c < 127) printf("[%d] '%c' (%d)\n", count, (char)c, c);
        else printf("[%d] control code %d\n", count, c);
    }
    printf("keytest: %d key(s) read\n", count);
    return 0;
}
