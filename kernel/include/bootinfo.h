#pragma once
#include <stdint.h>

typedef struct {
    int present;
    uint64_t addr;
    uint32_t pitch, width, height;
    uint8_t bpp;
    uint8_t type; /* 1 = direct RGB, 2 = EGA text */
} boot_fb_t;

void bootinfo_parse(uint32_t magic, uint32_t info);
const boot_fb_t *bootinfo_fb(void);
