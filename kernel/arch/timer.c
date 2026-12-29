#include "drivers.h"
#include "io.h"

#define PIT_CH0 0x40
#define PIT_CMD 0x43
#define PIT_FREQ 1193182u

static volatile uint32_t g_ticks;
static uint32_t g_ms_per_tick = 10;

static void timer_irq(void) { g_ticks++; }

void timer_init(uint32_t hz) {
    if (hz == 0) hz = 100;
    g_ms_per_tick = 1000 / hz;
    if (g_ms_per_tick == 0) g_ms_per_tick = 1;
    g_ticks = 0;
    uint32_t div = PIT_FREQ / hz;
    outb(PIT_CMD, 0x36); /* channel 0, lobyte/hibyte, mode 3 */
    outb(PIT_CH0, (uint8_t)(div & 0xFF));
    outb(PIT_CH0, (uint8_t)((div >> 8) & 0xFF));
    irq_register(0, timer_irq);
    pic_unmask(0);
}

uint32_t timer_ticks(void) { return g_ticks; }
uint32_t timer_ms(void) { return g_ticks * g_ms_per_tick; }

void timer_sleep_ms(uint32_t ms) {
    uint32_t start = timer_ms();
    while ((uint32_t)(timer_ms() - start) < ms) hlt();
}
