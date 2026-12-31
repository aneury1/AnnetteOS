#pragma once
#include <stdint.h>

typedef struct {
    int graphics;       /* 1 = linear framebuffer active, 0 = VGA text */
    uint32_t width;
    uint32_t height;
    uint32_t pitch;     /* bytes per scanline */
    uint8_t bpp;
    uint8_t *lfb;       /* physical == virtual (identity) */
    uint64_t phys;
    char name[40];
} video_info_t;

extern video_info_t vinfo;

/* Parse multiboot info, set up text or framebuffer console. */
void video_init(uint32_t mb_magic, uint32_t mb_info);
int video_graphics_available(void);
int video_set_graphics_mode(uint32_t w, uint32_t h, uint16_t bpp);

/* ---- VGA text mode (80x25) ---- */
void vga_init(void);
void vga_clear(void);
void vga_putc(char c);
void vga_set_color(uint8_t fg, uint8_t bg);
void vga_set_cursor(int visible);

/* ---- Simple framebuffer console (used before GUI starts) ---- */
void fbcon_init(void);
void fbcon_putc(char c);

/* ---- Raw framebuffer drawing ---- */
void fb_draw_pixel(int x, int y, uint32_t rgb);
uint32_t fb_read_pixel(int x, int y);
void fb_fill_rect(int x, int y, int w, int h, uint32_t rgb);
void fb_draw_rect(int x, int y, int w, int h, uint32_t rgb);
void fb_draw_hline(int x, int y, int w, uint32_t rgb);
void fb_draw_vline(int x, int y, int h, uint32_t rgb);
void fb_draw_line(int x0, int y0, int x1, int y1, uint32_t rgb);
/* Blit a 32-bit 0x00RRGGBB source image (stride in pixels) to the framebuffer. */
void fb_blit(int x, int y, int w, int h, const uint32_t *pixels, int stride);
void fb_draw_char(int x, int y, char c, uint32_t fg, uint32_t bg, int scale, int transparent);
void fb_draw_text(int x, int y, const char *s, uint32_t fg, uint32_t bg, int scale, int transparent);
int fb_text_width(const char *s, int scale);
int fb_text_height(int scale);

/* ---- Bochs VBE (QEMU stdvga / VirtualBox) ---- */
typedef struct {
    uint32_t width, height;
    uint16_t bpp;
    const char *name;
} video_mode_t;
int vbe_detect(void);
int vbe_mode_count(void);
const video_mode_t *vbe_modes(void);
int vbe_set_mode(uint32_t w, uint32_t h, uint16_t bpp);

extern const uint8_t font8x8_basic[128][8];
