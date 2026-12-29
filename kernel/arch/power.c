#include "drivers.h"
#include "io.h"

void reboot(void) {
    cli();
    /* Try the PS/2 controller reset line first. */
    for (int i = 0; i < 10000; i++) {
        if (!(inb(0x64) & 0x02)) break;
    }
    outb(0x64, 0xFE);
    io_wait();
    /* Fallback: load an empty IDT and trigger an exception (triple fault). */
    struct { uint16_t limit; uint32_t base; } __attribute__((packed)) null_idt = { 0, 0 };
    __asm__ volatile("lidt %0" : : "m"(null_idt));
    __asm__ volatile("int3");
    for (;;) { cli(); hlt(); }
}

void shutdown(void) {
    /* ACPI power-off ports used by QEMU (pc/q35), Bochs and VirtualBox. */
    outw(0x604, 0x2000);
    outw(0xB004, 0x2000);
    outw(0x4004, 0x3400);
    for (;;) { cli(); hlt(); }
}
