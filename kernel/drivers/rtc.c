#include "drivers.h"
#include "io.h"

static uint8_t cmos_read(uint8_t reg) {
    outb(0x70, reg);
    return inb(0x71);
}

static int rtc_updating(void) {
    outb(0x70, 0x0A);
    return (inb(0x71) & 0x80) != 0;
}

static uint8_t bcd_to_bin(uint8_t v) {
    return (uint8_t)((v & 0x0F) + ((v >> 4) * 10));
}

void rtc_read(rtc_time_t *t) {
    uint8_t sec, min, hour, day, month, year, regb;
    int guard = 0;
    do {
        while (rtc_updating() && guard++ < 1000000) {}
        sec = cmos_read(0x00);
        min = cmos_read(0x02);
        hour = cmos_read(0x04);
        day = cmos_read(0x07);
        month = cmos_read(0x08);
        year = cmos_read(0x09);
        regb = cmos_read(0x0B);
    } while (rtc_updating() && guard++ < 2000000);

    int pm = (hour & 0x80) != 0;
    hour &= 0x7F;
    if (!(regb & 0x04)) { /* BCD */
        sec = bcd_to_bin(sec);
        min = bcd_to_bin(min);
        hour = bcd_to_bin(hour);
        day = bcd_to_bin(day);
        month = bcd_to_bin(month);
        year = bcd_to_bin(year);
    }
    if (!(regb & 0x02)) { /* 12h mode */
        hour %= 12;
        if (pm) hour += 12;
    }
    t->second = sec;
    t->minute = min;
    t->hour = hour;
    t->day = day;
    t->month = month;
    t->year = 2000 + year;
}
