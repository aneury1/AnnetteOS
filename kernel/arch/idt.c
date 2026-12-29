#include "drivers.h"
#include "kernel.h"
#include "io.h"
#include "string.h"

typedef struct {
    uint16_t off_low;
    uint16_t sel;
    uint8_t zero;
    uint8_t flags;
    uint16_t off_high;
} PACKED idt_entry_t;

typedef struct {
    uint16_t limit;
    uint32_t base;
} PACKED idt_ptr_t;

static idt_entry_t idt[256];
static void (*irq_handlers[16])(void);

extern void syscall_dispatch(uint32_t *regs);

#define DECL_ISR(n) extern void isr##n(void)
DECL_ISR(0);  DECL_ISR(1);  DECL_ISR(2);  DECL_ISR(3);  DECL_ISR(4);  DECL_ISR(5);
DECL_ISR(6);  DECL_ISR(7);  DECL_ISR(8);  DECL_ISR(9);  DECL_ISR(10); DECL_ISR(11);
DECL_ISR(12); DECL_ISR(13); DECL_ISR(14); DECL_ISR(15); DECL_ISR(16); DECL_ISR(17);
DECL_ISR(18); DECL_ISR(19); DECL_ISR(20); DECL_ISR(21); DECL_ISR(22); DECL_ISR(23);
DECL_ISR(24); DECL_ISR(25); DECL_ISR(26); DECL_ISR(27); DECL_ISR(28); DECL_ISR(29);
DECL_ISR(30); DECL_ISR(31);
DECL_ISR(32); DECL_ISR(33); DECL_ISR(34); DECL_ISR(35); DECL_ISR(36); DECL_ISR(37);
DECL_ISR(38); DECL_ISR(39); DECL_ISR(40); DECL_ISR(41); DECL_ISR(42); DECL_ISR(43);
DECL_ISR(44); DECL_ISR(45); DECL_ISR(46); DECL_ISR(47);
DECL_ISR(128);

static void idt_set(uint8_t n, uint32_t handler, uint8_t flags) {
    idt[n].off_low = (uint16_t)(handler & 0xFFFF);
    idt[n].sel = 0x08; /* kernel code segment */
    idt[n].zero = 0;
    idt[n].flags = flags;
    idt[n].off_high = (uint16_t)((handler >> 16) & 0xFFFF);
}

void irq_register(uint8_t irq, void (*handler)(void)) {
    if (irq < 16) irq_handlers[irq] = handler;
}

void isr_dispatch(uint32_t *regs) {
    uint32_t int_no = regs[12];
    if (int_no == 0x80) {
        syscall_dispatch(regs);
        return;
    }
    if (int_no >= 32 && int_no < 48) {
        uint32_t irq = int_no - 32;
        if (irq >= 8) outb(0xA0, 0x20);
        outb(0x20, 0x20);
        if (irq_handlers[irq]) irq_handlers[irq]();
        return;
    }
    uint32_t err = regs[13];
    uint32_t eip = regs[14];
    uint32_t cr2 = 0;
    if (int_no == 14) __asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
    panic("CPU exception %u at eip=%08x err=%08x cr2=%08x", int_no, eip, err, cr2);
}

/* ---------------- 8259 PIC ---------------- */
#define PIC1_CMD  0x20
#define PIC1_DATA 0x21
#define PIC2_CMD  0xA0
#define PIC2_DATA 0xA1

static void pic_remap(void) {
    outb(PIC1_CMD, 0x11); io_wait();
    outb(PIC2_CMD, 0x11); io_wait();
    outb(PIC1_DATA, 0x20); io_wait(); /* master vector offset 32 */
    outb(PIC2_DATA, 0x28); io_wait(); /* slave vector offset 40 */
    outb(PIC1_DATA, 0x04); io_wait();
    outb(PIC2_DATA, 0x02); io_wait();
    outb(PIC1_DATA, 0x01); io_wait();
    outb(PIC2_DATA, 0x01); io_wait();
    outb(PIC1_DATA, 0xFF);
    outb(PIC2_DATA, 0xFF);
}

void pic_mask(uint8_t irq) {
    uint16_t port = (irq < 8) ? PIC1_DATA : PIC2_DATA;
    uint8_t bit = (uint8_t)(1u << (irq & 7));
    outb(port, (uint8_t)(inb(port) | bit));
}

void pic_unmask(uint8_t irq) {
    if (irq >= 8) outb(PIC1_DATA, (uint8_t)(inb(PIC1_DATA) & ~(1u << 2)));
    uint16_t port = (irq < 8) ? PIC1_DATA : PIC2_DATA;
    uint8_t bit = (uint8_t)(1u << (irq & 7));
    outb(port, (uint8_t)(inb(port) & ~bit));
}

void interrupts_init(void) {
    memset(idt, 0, sizeof(idt));
    memset(irq_handlers, 0, sizeof(irq_handlers));
    for (int i = 0; i < 32; i++) {
        uint32_t h;
        switch (i) {
#define CASE(n) case n: h = (uint32_t)(uintptr_t)isr##n; break
        CASE(0); CASE(1); CASE(2); CASE(3); CASE(4); CASE(5); CASE(6); CASE(7);
        CASE(8); CASE(9); CASE(10); CASE(11); CASE(12); CASE(13); CASE(14); CASE(15);
        CASE(16); CASE(17); CASE(18); CASE(19); CASE(20); CASE(21); CASE(22); CASE(23);
        CASE(24); CASE(25); CASE(26); CASE(27); CASE(28); CASE(29); CASE(30); CASE(31);
#undef CASE
        default: h = 0; break;
        }
        idt_set((uint8_t)i, h, 0x8E);
    }
    for (int i = 0; i < 16; i++) {
        uint32_t h;
        switch (i + 32) {
#define CASE(n) case n: h = (uint32_t)(uintptr_t)isr##n; break
        CASE(32); CASE(33); CASE(34); CASE(35); CASE(36); CASE(37); CASE(38); CASE(39);
        CASE(40); CASE(41); CASE(42); CASE(43); CASE(44); CASE(45); CASE(46); CASE(47);
#undef CASE
        default: h = 0; break;
        }
        idt_set((uint8_t)(32 + i), h, 0x8E);
    }
    /* Trap gate: keeps interrupts enabled during syscalls (needed for hlt waits). */
    idt_set(0x80, (uint32_t)(uintptr_t)isr128, 0xEF);

    idt_ptr_t ptr = { (uint16_t)(sizeof(idt) - 1), (uint32_t)(uintptr_t)idt };
    pic_remap();
    __asm__ volatile("lidt %0" : : "m"(ptr));
}
