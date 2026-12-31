#include "video.h"
#include "bootinfo.h"
#include "kernel.h"
#include "string.h"
#include "io.h"
#include "pci.h"

video_info_t vinfo;

/* ---------------- Bochs VBE / QEMU stdvga ---------------- */
#define VBE_INDEX 0x1CE
#define VBE_DATA  0x1CF

#define VBE_ID       0
#define VBE_XRES     1
#define VBE_YRES     2
#define VBE_BPP      3
#define VBE_ENABLE   4
#define VBE_VIRT_W   6
#define VBE_VIRT_H   7
#define VBE_X_OFFSET 8
#define VBE_Y_OFFSET 9
#define VBE_VRAM_64K 10

static uint16_t vbe_read(uint16_t idx) {
    outw(VBE_INDEX, idx);
    return inw(VBE_DATA);
}

static void vbe_write(uint16_t idx, uint16_t val) {
    outw(VBE_INDEX, idx);
    outw(VBE_DATA, val);
}

static uint32_t vbe_lfb = 0;
static int vbe_state = -1;

static const video_mode_t modes[] = {
    { 800,  600,  32, "800x600x32"   },
    { 1024, 768,  32, "1024x768x32"  },
    { 1280, 720,  32, "1280x720x32"  },
    { 1280, 800,  32, "1280x800x32"  },
};

int vbe_detect(void) {
    if (vbe_state >= 0) return vbe_state;
    vbe_state = 0;
    outw(VBE_INDEX, VBE_ID);
    uint16_t id = inw(VBE_DATA);
    if (id < 0xB0C0 || id > 0xB0CF) return 0;

    pci_dev_t d;
    if (pci_find_class(0x03, 0x00, 0, &d) || pci_find_class(0x03, 0x80, 0, &d)) {
        pci_enable_mem(&d);
        uint32_t bar0 = pci_bar(&d, 0);
        if (bar0 && bar0 != 0xFFFFFFFFu) vbe_lfb = bar0;
    }
    if (!vbe_lfb) vbe_lfb = 0xE0000000u;
    vbe_state = 1;
    return 1;
}

int vbe_mode_count(void) { return (int)ARRAY_LEN(modes); }
const video_mode_t *vbe_modes(void) { return modes; }

int vbe_set_mode(uint32_t w, uint32_t h, uint16_t bpp) {
    if (!vbe_detect()) return -1;
    if (bpp != 32) return -1;
    uint32_t need = w * h * (bpp / 8);
    uint32_t vram = (uint32_t)vbe_read(VBE_VRAM_64K) * 64u * 1024u;
    if (vram && need > vram) return -1;

    vbe_write(VBE_ENABLE, 0);
    vbe_write(VBE_XRES, (uint16_t)w);
    vbe_write(VBE_YRES, (uint16_t)h);
    vbe_write(VBE_BPP, bpp);
    vbe_write(VBE_VIRT_W, (uint16_t)w);
    vbe_write(VBE_VIRT_H, (uint16_t)h);
    vbe_write(VBE_X_OFFSET, 0);
    vbe_write(VBE_Y_OFFSET, 0);
    vbe_write(VBE_ENABLE, 0x41); /* enabled | linear framebuffer */

    /* Verify the mode took effect. */
    outw(VBE_INDEX, VBE_XRES);
    if (inw(VBE_DATA) != (uint16_t)w) return -1;
    return 0;
}

int video_graphics_available(void) {
    const boot_fb_t *fb = bootinfo_fb();
    if (!vinfo.graphics && fb->present && fb->type == 1) return 1;
    return vbe_detect();
}

int video_set_graphics_mode(uint32_t w, uint32_t h, uint16_t bpp) {
    const boot_fb_t *fb = bootinfo_fb();
    if (vinfo.graphics && vinfo.width == w && vinfo.height == h && vinfo.bpp == bpp) return 0;
    if (vbe_detect() && vbe_set_mode(w, h, bpp) == 0) {
        vinfo.graphics = 1;
        vinfo.width = w;
        vinfo.height = h;
        vinfo.bpp = (uint8_t)bpp;
        vinfo.pitch = w * (bpp / 8);
        vinfo.phys = vbe_lfb;
        vinfo.lfb = (uint8_t *)(uintptr_t)vbe_lfb;
        ksnprintf(vinfo.name, sizeof(vinfo.name), "Bochs VBE %ux%ux%u", w, h, bpp);
        return 0;
    }
    if (fb->present && fb->type == 1 && fb->width == w && fb->height == h && fb->bpp == bpp) {
        vinfo.graphics = 1;
        vinfo.width = w;
        vinfo.height = h;
        vinfo.pitch = fb->pitch;
        vinfo.bpp = fb->bpp;
        vinfo.phys = fb->addr;
        vinfo.lfb = (uint8_t *)(uintptr_t)fb->addr;
        ksnprintf(vinfo.name, sizeof(vinfo.name), "GRUB framebuffer %ux%ux%u", w, h, bpp);
        return 0;
    }
    return -1;
}

void video_init(uint32_t mb_magic, uint32_t mb_info) {
    bootinfo_parse(mb_magic, mb_info);
    memset(&vinfo, 0, sizeof(vinfo));
    const boot_fb_t *fb = bootinfo_fb();
    int fb_ok = fb->present && fb->type == 1 && fb->addr && fb->width && fb->height &&
                (fb->bpp == 32 || fb->bpp == 24 || fb->bpp == 16) &&
                fb->pitch >= fb->width * (fb->bpp / 8);
    if (fb_ok) {
        vinfo.graphics = 1;
        vinfo.width = fb->width;
        vinfo.height = fb->height;
        vinfo.pitch = fb->pitch;
        vinfo.bpp = fb->bpp;
        vinfo.phys = fb->addr;
        vinfo.lfb = (uint8_t *)(uintptr_t)fb->addr;
        ksnprintf(vinfo.name, sizeof(vinfo.name), "GRUB framebuffer %ux%ux%u",
                  (unsigned)fb->width, (unsigned)fb->height, (unsigned)fb->bpp);
        console_use_fb();
        fbcon_init();
        return;
    }

    /* No bootloader framebuffer: fall back to VGA text, then try Bochs VBE. */
    vinfo.graphics = 0;
    vinfo.width = 80;
    vinfo.height = 25;
    strcpy(vinfo.name, "VGA text 80x25");
    vga_init();
    console_use_vga();

    if (!cmdline_has("text") && vbe_detect() && vbe_set_mode(1024, 768, 32) == 0) {
        vinfo.graphics = 1;
        vinfo.width = 1024;
        vinfo.height = 768;
        vinfo.bpp = 32;
        vinfo.pitch = 1024 * 4;
        vinfo.phys = vbe_lfb;
        vinfo.lfb = (uint8_t *)(uintptr_t)vbe_lfb;
        strcpy(vinfo.name, "Bochs VBE 1024x768x32");
        console_use_fb();
        fbcon_init();
    }
}

/* ---------------- Raw framebuffer ---------------- */
static inline uint16_t rgb_to_565(uint32_t rgb) {
    return (uint16_t)(((rgb >> 8) & 0xF800u) | ((rgb >> 5) & 0x07E0u) | ((rgb >> 3) & 0x001Fu));
}

void fb_draw_pixel(int x, int y, uint32_t rgb) {
    if (!vinfo.graphics || !vinfo.lfb) return;
    if (x < 0 || y < 0 || (uint32_t)x >= vinfo.width || (uint32_t)y >= vinfo.height) return;
    uint8_t *p = vinfo.lfb + (uint32_t)y * vinfo.pitch + (uint32_t)x * (vinfo.bpp / 8);
    if (vinfo.bpp == 32) {
        *(uint32_t *)p = rgb;
    } else if (vinfo.bpp == 24) {
        p[0] = (uint8_t)(rgb & 0xFF);
        p[1] = (uint8_t)((rgb >> 8) & 0xFF);
        p[2] = (uint8_t)((rgb >> 16) & 0xFF);
    } else if (vinfo.bpp == 16) {
        *(uint16_t *)p = rgb_to_565(rgb);
    }
}

uint32_t fb_read_pixel(int x, int y) {
    if (!vinfo.graphics || !vinfo.lfb) return 0;
    if (x < 0 || y < 0 || (uint32_t)x >= vinfo.width || (uint32_t)y >= vinfo.height) return 0;
    uint8_t *p = vinfo.lfb + (uint32_t)y * vinfo.pitch + (uint32_t)x * (vinfo.bpp / 8);
    if (vinfo.bpp == 32) return *(uint32_t *)p;
    if (vinfo.bpp == 24) return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
    if (vinfo.bpp == 16) {
        uint16_t v = *(uint16_t *)p;
        uint32_t r = (uint32_t)((v >> 11) & 0x1F) * 255 / 31;
        uint32_t g = (uint32_t)((v >> 5) & 0x3F) * 255 / 63;
        uint32_t b = (uint32_t)(v & 0x1F) * 255 / 31;
        return (r << 16) | (g << 8) | b;
    }
    return 0;
}

void fb_fill_rect(int x, int y, int w, int h, uint32_t rgb) {
    if (!vinfo.graphics || !vinfo.lfb || w <= 0 || h <= 0) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if ((uint32_t)(x + w) > vinfo.width) w = (int)vinfo.width - x;
    if ((uint32_t)(y + h) > vinfo.height) h = (int)vinfo.height - y;
    if (w <= 0 || h <= 0) return;
    if (vinfo.bpp == 32) {
        for (int row = 0; row < h; row++) {
            uint32_t *p = (uint32_t *)(vinfo.lfb + (uint32_t)(y + row) * vinfo.pitch) + x;
            for (int col = 0; col < w; col++) p[col] = rgb;
        }
    } else if (vinfo.bpp == 16) {
        uint16_t c = rgb_to_565(rgb);
        for (int row = 0; row < h; row++) {
            uint16_t *p = (uint16_t *)(vinfo.lfb + (uint32_t)(y + row) * vinfo.pitch) + x;
            for (int col = 0; col < w; col++) p[col] = c;
        }
    } else {
        for (int row = 0; row < h; row++)
            for (int col = 0; col < w; col++)
                fb_draw_pixel(x + col, y + row, rgb);
    }
}

void fb_draw_hline(int x, int y, int w, uint32_t rgb) { fb_fill_rect(x, y, w, 1, rgb); }
void fb_draw_vline(int x, int y, int h, uint32_t rgb) { fb_fill_rect(x, y, 1, h, rgb); }

void fb_draw_rect(int x, int y, int w, int h, uint32_t rgb) {
    fb_draw_hline(x, y, w, rgb);
    fb_draw_hline(x, y + h - 1, w, rgb);
    fb_draw_vline(x, y, h, rgb);
    fb_draw_vline(x + w - 1, y, h, rgb);
}

void fb_draw_line(int x0, int y0, int x1, int y1, uint32_t rgb) {
    int dx = x1 - x0, dy = y1 - y0;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int err = dx - dy;
    for (;;) {
        fb_draw_pixel(x0, y0, rgb);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 < dx) { err += dx; y0 += sy; }
    }
}

void fb_blit(int x, int y, int w, int h, const uint32_t *pixels, int stride) {
    if (!vinfo.graphics || !vinfo.lfb || !pixels || w <= 0 || h <= 0) return;
    int sx = 0, sy = 0;
    if (x < 0) { sx -= x; w += x; x = 0; }
    if (y < 0) { sy -= y; h += y; y = 0; }
    if ((uint32_t)(x + w) > vinfo.width) w = (int)vinfo.width - x;
    if ((uint32_t)(y + h) > vinfo.height) h = (int)vinfo.height - y;
    if (w <= 0 || h <= 0) return;

    for (int row = 0; row < h; row++) {
        const uint32_t *src = pixels + (uint32_t)(sy + row) * (uint32_t)stride + sx;
        uint8_t *dst = vinfo.lfb + (uint32_t)(y + row) * vinfo.pitch +
                       (uint32_t)x * (vinfo.bpp / 8);
        if (vinfo.bpp == 32) {
            uint32_t *d = (uint32_t *)dst;
            for (int col = 0; col < w; col++) d[col] = src[col] & 0x00FFFFFFu;
        } else if (vinfo.bpp == 24) {
            for (int col = 0; col < w; col++) {
                uint32_t c = src[col];
                dst[col * 3 + 0] = (uint8_t)(c & 0xFF);
                dst[col * 3 + 1] = (uint8_t)((c >> 8) & 0xFF);
                dst[col * 3 + 2] = (uint8_t)((c >> 16) & 0xFF);
            }
        } else if (vinfo.bpp == 16) {
            uint16_t *d = (uint16_t *)dst;
            for (int col = 0; col < w; col++) d[col] = rgb_to_565(src[col]);
        }
    }
}

int fb_text_width(const char *s, int scale) {
    if (scale < 1) scale = 1;
    return (int)strlen(s) * 8 * scale;
}

int fb_text_height(int scale) {
    if (scale < 1) scale = 1;
    return 8 * scale;
}

void fb_draw_char(int x, int y, char c, uint32_t fg, uint32_t bg, int scale, int transparent) {
    if (scale < 1) scale = 1;
    int idx = (unsigned char)c & 0x7F;
    if (!transparent) fb_fill_rect(x, y, 8 * scale, 8 * scale, bg);
    for (int row = 0; row < 8; row++) {
        uint8_t bits = font8x8_basic[idx][row];
        for (int col = 0; col < 8; col++) {
            if (bits & (1u << col))
                fb_fill_rect(x + col * scale, y + row * scale, scale, scale, fg);
        }
    }
}

void fb_draw_text(int x, int y, const char *s, uint32_t fg, uint32_t bg, int scale, int transparent) {
    if (scale < 1) scale = 1;
    int cx = x;
    for (; *s; s++) {
        if (*s == '\n') { cx = x; y += 8 * scale; continue; }
        fb_draw_char(cx, y, *s, fg, bg, scale, transparent);
        cx += 8 * scale;
    }
}
