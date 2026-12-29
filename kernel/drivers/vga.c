#include "video.h"
#include "io.h"
#include "string.h"

/* ---------------- VGA text mode 80x25 ---------------- */
#define VGA_COLS 80
#define VGA_ROWS 25
#define VGA_MEM  ((volatile uint16_t *)0xB8000)

static int vga_row, vga_col;
static uint8_t vga_attr = 0x07;

static void vga_update_cursor(void) {
    uint16_t pos = (uint16_t)(vga_row * VGA_COLS + vga_col);
    outb(0x3D4, 0x0F);
    outb(0x3D5, (uint8_t)(pos & 0xFF));
    outb(0x3D4, 0x0E);
    outb(0x3D5, (uint8_t)((pos >> 8) & 0xFF));
}

void vga_set_cursor(int visible) {
    if (!visible) {
        outb(0x3D4, 0x0A);
        outb(0x3D5, 0x20);
    } else {
        outb(0x3D4, 0x0A);
        outb(0x3D5, 0x0D);
        outb(0x3D4, 0x0B);
        outb(0x3D5, 0x0E);
        vga_update_cursor();
    }
}

void vga_init(void) {
    vga_attr = 0x07;
    vga_row = 0;
    vga_col = 0;
    for (int i = 0; i < VGA_COLS * VGA_ROWS; i++)
        VGA_MEM[i] = (uint16_t)(' ' | ((uint16_t)vga_attr << 8));
    vga_set_cursor(1);
}

void vga_clear(void) { vga_init(); }

void vga_set_color(uint8_t fg, uint8_t bg) {
    vga_attr = (uint8_t)(((bg & 0x0F) << 4) | (fg & 0x0F));
}

static void vga_scroll(void) {
    for (int i = 0; i < (VGA_ROWS - 1) * VGA_COLS; i++)
        VGA_MEM[i] = VGA_MEM[i + VGA_COLS];
    for (int i = (VGA_ROWS - 1) * VGA_COLS; i < VGA_ROWS * VGA_COLS; i++)
        VGA_MEM[i] = (uint16_t)(' ' | ((uint16_t)vga_attr << 8));
    vga_row = VGA_ROWS - 1;
}

void vga_putc(char c) {
    if (c == '\n') {
        vga_col = 0;
        vga_row++;
    } else if (c == '\r') {
        vga_col = 0;
    } else if (c == '\b') {
        if (vga_col > 0) vga_col--;
    } else if (c == '\t') {
        vga_col = (vga_col + 8) & ~7;
        if (vga_col >= VGA_COLS) { vga_col = 0; vga_row++; }
    } else {
        VGA_MEM[vga_row * VGA_COLS + vga_col] =
            (uint16_t)((uint8_t)c | ((uint16_t)vga_attr << 8));
        vga_col++;
        if (vga_col >= VGA_COLS) {
            vga_col = 0;
            vga_row++;
        }
    }
    if (vga_row >= VGA_ROWS) vga_scroll();
    vga_update_cursor();
}

/* ---------------- Framebuffer text console ---------------- */
static int fbcon_row, fbcon_col, fbcon_cols, fbcon_rows;
#define FBCON_SCALE 2
#define FBCON_FG 0xE5E7EBu
#define FBCON_BG 0x0B1220u

static void fbcon_clear_screen(void) {
    fb_fill_rect(0, 0, (int)vinfo.width, (int)vinfo.height, FBCON_BG);
}

static void fbcon_scroll(void) {
    int line_h = 8 * FBCON_SCALE;
    uint32_t row_bytes = vinfo.width * (vinfo.bpp / 8);
    int total_lines = (int)vinfo.height / line_h;
    if (total_lines < 2) return;
    for (int y = 0; y < (int)vinfo.height - line_h; y++) {
        memcpy(vinfo.lfb + (uint32_t)y * vinfo.pitch,
               vinfo.lfb + (uint32_t)(y + line_h) * vinfo.pitch, row_bytes);
    }
    fb_fill_rect(0, (int)vinfo.height - line_h, (int)vinfo.width, line_h, FBCON_BG);
    fbcon_row = fbcon_rows - 1;
}

void fbcon_init(void) {
    fbcon_cols = (int)(vinfo.width / (8 * FBCON_SCALE));
    fbcon_rows = (int)(vinfo.height / (8 * FBCON_SCALE));
    if (fbcon_cols > 200) fbcon_cols = 200;
    if (fbcon_rows > 100) fbcon_rows = 100;
    fbcon_row = 0;
    fbcon_col = 0;
    if (vinfo.graphics && vinfo.lfb) fbcon_clear_screen();
}

void fbcon_putc(char c) {
    if (!vinfo.graphics || !vinfo.lfb) return;
    if (c == '\n') {
        fbcon_col = 0;
        fbcon_row++;
    } else if (c == '\r') {
        fbcon_col = 0;
    } else if (c == '\b') {
        if (fbcon_col > 0) fbcon_col--;
        fb_fill_rect(fbcon_col * 8 * FBCON_SCALE, fbcon_row * 8 * FBCON_SCALE,
                     8 * FBCON_SCALE, 8 * FBCON_SCALE, FBCON_BG);
    } else if (c == '\t') {
        fbcon_col = (fbcon_col + 8) & ~7;
    } else {
        fb_draw_char(fbcon_col * 8 * FBCON_SCALE, fbcon_row * 8 * FBCON_SCALE, c,
                     FBCON_FG, FBCON_BG, FBCON_SCALE, 0);
        fbcon_col++;
    }
    if (fbcon_col >= fbcon_cols) {
        fbcon_col = 0;
        fbcon_row++;
    }
    while (fbcon_row >= fbcon_rows) fbcon_scroll();
}
