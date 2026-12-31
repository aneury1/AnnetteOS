/*
 * AnnetteOS desktop GUI: framebuffer window manager with a software mouse
 * cursor, draggable windows, desktop icons, taskbar and built-in apps
 * (Terminal, System, Network, Video, Editor, Browser, Paint).
 */
#include "gui.h"
#include "video.h"
#include "kernel.h"
#include "string.h"
#include "drivers.h"
#include "mm.h"
#include "fs.h"
#include "net.h"
#include "shell.h"
#include "io.h"
#include "browser.h"
#include "fat.h"

#define TITLE_H    24
#define TASKBAR_H  34
#define MAX_WINDOWS 8
#define TERM_COLS  100
#define TERM_ROWS  64
#define EDIT_BUF_SIZE 8192

enum { APP_TERMINAL = 0, APP_ABOUT, APP_NET, APP_VIDEO, APP_EDITOR, APP_BROWSER,
       APP_PAINT, APP_FILES, APP_BATTLE, APP_SNAKE, APP_TETRIS, APP_SDL };

typedef struct window window_t;
struct window {
    int used;
    int app;
    char title[48];
    int x, y, w, h;
    /* terminal */
    shell_session_t sh;
    char term_cells[TERM_ROWS][TERM_COLS];
    int term_cx, term_cy;
    /* editor */
    char edit_text[EDIT_BUF_SIZE];
    int edit_len;
    char edit_name[48];
    char edit_status[96];
    int edit_is_fat;
    char edit_fat_path[FAT_PATH_MAX];
    /* network app */
    char net_msg[384];
    void (*draw)(window_t *);
    void (*on_key)(window_t *, int);
    void (*on_click)(window_t *, int mx, int my);
    /* Mouse events for interactive canvases: 0=drag, 1=press, 2=release. */
    void (*on_mouse)(window_t *, int mx, int my, int event);
    /* Program-controlled SDL window backing store. */
    uint32_t *sdl_pixels;
    int sdl_w, sdl_h;
};

#define CX(win) ((win)->x + 1)
#define CY(win) ((win)->y + TITLE_H)
#define CW(win) ((win)->w - 2)
#define CH(win) ((win)->h - TITLE_H - 1)

static window_t windows[MAX_WINDOWS];
static int order[MAX_WINDOWS];
static int norder;
static int focused = -1;
static int dragging = -1;
static int mouse_capture = -1;
static int drag_off_x, drag_off_y;
static int cursor_x, cursor_y;
static volatile int dirty = 1;
volatile int g_gui_active;

/* ---------------- event queues filled from IRQs ---------------- */
#define KEY_RING 64
static volatile int key_ring[KEY_RING];
static volatile int key_head, key_tail;
static volatile int key_up_ring[KEY_RING];
static volatile int key_up_head, key_up_tail;
static volatile int m_acc_dx, m_acc_dy, m_buttons;
static int prev_buttons;
static int last_blink = -1;

/* Program-controlled SDL window state (one at a time). */
static int sdl_win = -1;
static int sdl_quit_pending;
static int sdl_prev_buttons;
static gfx_event_t sdl_mouse_q[32];
static int sdl_mouse_qh, sdl_mouse_qt;

static int taskbar_n;
static int taskbar_win[MAX_WINDOWS];
static int taskbar_x[MAX_WINDOWS];
static int taskbar_w[MAX_WINDOWS];

static void gui_draw(void);
static void open_app(int app);
static void open_terminal(void);
static void open_about(void);
static void open_net(void);
static void open_video(void);
static void open_editor(const char *name);
static void open_browser(const char *url);
static void open_paint(void);
static void open_files(void);
static void sdl_window_draw(window_t *win);
static void clamp_cursor(void);

static void gui_key_irq(int key) {
    int next = (key_head + 1) % KEY_RING;
    if (next != key_tail) {
        key_ring[key_head] = key;
        key_head = next;
    }
}

static void gui_key_release_irq(int key) {
    int next = (key_up_head + 1) % KEY_RING;
    if (next != key_up_tail) {
        key_up_ring[key_up_head] = key;
        key_up_head = next;
    }
}

static void gui_mouse_irq(int dx, int dy, int buttons) {
    m_acc_dx += dx;
    m_acc_dy += dy;
    m_buttons = buttons;
    dirty = 1;
}

static int pop_key(void) {
    uint32_t f = irq_save();
    int r = -1;
    if (key_head != key_tail) {
        r = key_ring[key_tail];
        key_tail = (key_tail + 1) % KEY_RING;
    }
    irq_restore(f);
    return r;
}

static int pop_key_up(void) {
    uint32_t f = irq_save();
    int r = -1;
    if (key_up_head != key_up_tail) {
        r = key_up_ring[key_up_tail];
        key_up_tail = (key_up_tail + 1) % KEY_RING;
    }
    irq_restore(f);
    return r;
}

static void take_mouse(int *dx, int *dy, int *btns) {
    uint32_t f = irq_save();
    *dx = m_acc_dx;
    *dy = m_acc_dy;
    *btns = m_buttons;
    m_acc_dx = 0;
    m_acc_dy = 0;
    irq_restore(f);
}

/* ---------------- small drawing helpers ---------------- */
static int point_in(int px, int py, int x, int y, int w, int h) {
    return px >= x && px < x + w && py >= y && py < y + h;
}

static uint32_t blend(uint32_t a, uint32_t b, int t) {
    int ar = (int)((a >> 16) & 0xFF), ag = (int)((a >> 8) & 0xFF), ab = (int)(a & 0xFF);
    int br = (int)((b >> 16) & 0xFF), bg = (int)((b >> 8) & 0xFF), bb = (int)(b & 0xFF);
    int r = ar + (br - ar) * t / 255;
    int g = ag + (bg - ag) * t / 255;
    int bl = ab + (bb - ab) * t / 255;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
}

static void draw_button(int x, int y, int w, int h, const char *label, int enabled) {
    int hover = enabled && point_in(cursor_x, cursor_y, x, y, w, h);
    uint32_t bg = !enabled ? 0x334155 : (hover ? 0x3B82F6 : 0x1D4ED8);
    fb_fill_rect(x, y, w, h, bg);
    fb_draw_rect(x, y, w, h, enabled ? 0x60A5FA : 0x475569);
    int tw = fb_text_width(label, 1);
    fb_draw_text(x + (w - tw) / 2, y + (h - 8) / 2, label, enabled ? 0xFFFFFF : 0x94A3B8,
                 bg, 1, 0);
}

static void draw_text_clipped(int x, int y, const char *s, int max_chars, uint32_t fg, uint32_t bg) {
    char buf[192];
    int i = 0;
    for (; s[i] && i < max_chars && i < (int)sizeof(buf) - 1; i++) buf[i] = s[i];
    buf[i] = 0;
    fb_draw_text(x, y, buf, fg, bg, 1, 1);
}

/* ---------------- window management ---------------- */
static void focus_window(int idx) {
    if (idx < 0 || idx >= MAX_WINDOWS || !windows[idx].used) return;
    int pos = -1;
    for (int i = 0; i < norder; i++) if (order[i] == idx) { pos = i; break; }
    if (pos >= 0) {
        for (int i = pos; i < norder - 1; i++) order[i] = order[i + 1];
        order[norder - 1] = idx;
    }
    focused = idx;
    dirty = 1;
}

static int find_app(int app) {
    for (int i = 0; i < norder; i++) {
        int w = order[i];
        if (windows[w].used && windows[w].app == app) return w;
    }
    return -1;
}

static void close_window(int idx) {
    if (idx < 0 || idx >= MAX_WINDOWS || !windows[idx].used) return;
    if (windows[idx].app == APP_SDL) {
        if (windows[idx].sdl_pixels) {
            kfree(windows[idx].sdl_pixels);
            windows[idx].sdl_pixels = 0;
        }
        if (sdl_win == idx) {
            sdl_win = -1;
            sdl_quit_pending = 1;
        }
    }
    windows[idx].used = 0;
    int pos = -1;
    for (int i = 0; i < norder; i++) if (order[i] == idx) { pos = i; break; }
    if (pos >= 0) {
        for (int i = pos; i < norder - 1; i++) order[i] = order[i + 1];
        norder--;
    }
    if (dragging == idx) dragging = -1;
    if (mouse_capture == idx) mouse_capture = -1;
    if (focused == idx) focused = norder ? order[norder - 1] : -1;
    dirty = 1;
}

static window_t *alloc_window(int app, const char *title, int w, int h) {
    int slot = -1;
    for (int i = 0; i < MAX_WINDOWS; i++) if (!windows[i].used) { slot = i; break; }
    if (slot < 0) return 0;
    window_t *win = &windows[slot];
    memset(win, 0, sizeof(*win));
    win->used = 1;
    win->app = app;
    strncpy(win->title, title, sizeof(win->title) - 1);

    int sw = (int)vinfo.width;
    int sh = (int)vinfo.height - TASKBAR_H;
    if (w > sw - 16) w = sw - 16;
    if (h > sh - 16) h = sh - 16;
    if (w < 240) w = 240;
    if (h < 120) h = 120;
    int cascade = (norder % 5) * 26;
    win->w = w;
    win->h = h;
    win->x = (sw - w) / 2 - 70 + cascade;
    win->y = (sh - h) / 2 - 30 + cascade;
    if (win->x < 8) win->x = 8;
    if (win->y < 8) win->y = 8;
    if (win->x + w > sw - 4) win->x = sw - w - 4;
    if (win->y + h > sh - 4) win->y = sh - h - 4;
    order[norder++] = slot;
    focused = slot;
    dirty = 1;
    return win;
}

/* ---------------- Terminal app ---------------- */
static int term_cols(window_t *win) {
    int c = (CW(win) - 20) / 8;
    if (c > TERM_COLS) c = TERM_COLS;
    if (c < 10) c = 10;
    return c;
}

static int term_rows(window_t *win) {
    int r = (CH(win) - 16) / 8;
    if (r > TERM_ROWS) r = TERM_ROWS;
    if (r < 4) r = 4;
    return r;
}

static void term_newline(window_t *win) {
    int rows = term_rows(win);
    win->term_cx = 0;
    win->term_cy++;
    if (win->term_cy >= rows) {
        for (int y = 1; y < rows; y++)
            memcpy(win->term_cells[y - 1], win->term_cells[y], TERM_COLS);
        memset(win->term_cells[rows - 1], ' ', TERM_COLS);
        win->term_cy = rows - 1;
    }
}

static void term_putc(window_t *win, char c) {
    int cols = term_cols(win);
    if (c == '\f') {
        for (int y = 0; y < TERM_ROWS; y++) memset(win->term_cells[y], ' ', TERM_COLS);
        win->term_cx = win->term_cy = 0;
        dirty = 1;
        return;
    }
    if (c == '\r') {
        win->term_cx = 0;
    } else if (c == '\n') {
        term_newline(win);
    } else if (c == '\b') {
        if (win->term_cx > 0) win->term_cx--;
    } else if (c == '\t') {
        win->term_cx = (win->term_cx + 8) & ~7;
        if (win->term_cx >= cols) term_newline(win);
    } else {
        if (win->term_cx >= cols) term_newline(win);
        if (win->term_cy < TERM_ROWS && win->term_cx < TERM_COLS)
            win->term_cells[win->term_cy][win->term_cx] = c;
        win->term_cx++;
        if (win->term_cx >= cols) term_newline(win);
    }
    dirty = 1;
}

static void term_out_cb(void *ctx, char c) {
    window_t *win = (window_t *)ctx;
    serial_putc(c); /* mirror terminal output to COM1 for logging/tests */
    term_putc(win, c);
}

static void terminal_draw(window_t *win) {
    int x = CX(win), y = CY(win);
    fb_fill_rect(x, y, CW(win), CH(win), 0x0B1220);
    int cols = term_cols(win), rows = term_rows(win);
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            char ch = win->term_cells[r][c];
            if (ch == ' ' || ch == 0) continue;
            fb_draw_char(x + 10 + c * 8, y + 8 + r * 8, ch, 0xE2E8F0, 0x0B1220, 1, 1);
        }
    }
    if (focused >= 0 && &windows[focused] == win && ((timer_ms() / 500) & 1)) {
        if (win->term_cx < cols && win->term_cy < rows) {
            fb_fill_rect(x + 10 + win->term_cx * 8, y + 8 + win->term_cy * 8, 8, 9, 0xE2E8F0);
            char ch = win->term_cells[win->term_cy][win->term_cx];
            if (ch != ' ' && ch != 0)
                fb_draw_char(x + 10 + win->term_cx * 8, y + 8 + win->term_cy * 8, ch,
                             0x0B1220, 0xE2E8F0, 1, 0);
        }
    }
}

static void terminal_on_key(window_t *win, int key) {
    shell_feed(&win->sh, key);
    dirty = 1;
}

static void open_terminal(void) {
    int ex = find_app(APP_TERMINAL);
    if (ex >= 0) { focus_window(ex); return; }
    window_t *win = alloc_window(APP_TERMINAL, "Terminal", 660, 450);
    if (!win) return;
    win->draw = terminal_draw;
    win->on_key = terminal_on_key;
    win->on_click = 0;
    for (int r = 0; r < TERM_ROWS; r++) memset(win->term_cells[r], ' ', TERM_COLS);
    shell_init(&win->sh, term_out_cb, win);
    sh_printf(&win->sh, "%s %s Terminal\n", OS_NAME, OS_VERSION);
    sh_printf(&win->sh, "Type 'help' for commands. 'ls' lists programs, 'run hello' runs one.\n");
    sh_printf(&win->sh, "Games: type 'battle', 'snake' or 'tetris' (or click the desktop icons).\n");
    sh_printf(&win->sh, "Try 'net', 'video list', 'sysinfo', 'edit notes.txt', F1..F4 shortcuts.\n\n");
    shell_print_prompt(&win->sh);
    dirty = 1;
}

/* ---------------- System (About) app ---------------- */
static void about_draw(window_t *win) {
    int x = CX(win), y = CY(win), w = CW(win), h = CH(win);
    fb_fill_rect(x, y, w, h, 0x0F172A);
    fb_draw_text(x + 16, y + 12, "AnnetteOS 1.0", 0x38BDF8, 0x0F172A, 2, 1);
    fb_draw_text(x + 16, y + 38, "Mini i386 OS - keyboard, video, GUI, networking", 0x94A3B8, 0x0F172A, 1, 1);
    fb_fill_rect(x + 16, y + 54, w - 32, 1, 0x1E293B);

    uint32_t ht = 0, hu = 0, hf = 0;
    heap_stats(&ht, &hu, &hf);
    char lines[10][96];
    int n = 0;
    ksnprintf(lines[n++], 96, "Video    : %.52s", vinfo.name);
    ksnprintf(lines[n++], 96, "Display  : %ux%u, %u bpp", vinfo.width, vinfo.height, vinfo.bpp);
    ksnprintf(lines[n++], 96, "Memory   : %u MiB (lower %u KiB, upper %u KiB)",
              (g_mem_lower_kb + g_mem_upper_kb) / 1024, g_mem_lower_kb, g_mem_upper_kb);
    ksnprintf(lines[n++], 96, "Heap     : %u KiB used of %u KiB", hu / 1024, ht / 1024);
    ksnprintf(lines[n++], 96, "Boot     : %.36s (0x%08x)", g_bootloader, g_boot_magic);
    ksnprintf(lines[n++], 96, "Mouse    : %s", mouse_present() ? "PS/2 mouse active" : "not detected");
    ksnprintf(lines[n++], 96, "Network  : %s, %s", net.present ? "RTL8139 up" : "no NIC",
              net.present ? (net.dhcp_bound ? "DHCP" : "static") : "-");
    ksnprintf(lines[n++], 96, "Files    : %d initrd, %d ramfs", initrd_count(), ramfs_count());
    ksnprintf(lines[n++], 96, "Uptime   : %u.%03u s (%u ticks)", timer_ms() / 1000, timer_ms() % 1000, timer_ticks());
    ksnprintf(lines[n++], 96, "Programs : flat i386 binaries at 0x%08x", PROGRAM_LOAD_ADDR);
    for (int i = 0; i < n; i++)
        fb_draw_text(x + 16, y + 66 + i * 16, lines[i], 0xE2E8F0, 0x0F172A, 1, 1);

    int by = y + h - 34;
    draw_button(x + 16, by, 150, 24, "Open Terminal", 1);
    draw_button(x + 176, by, 150, 24, "Open Network", 1);
    draw_button(x + 336, by, 140, 24, "Open Video", 1);
}

static void about_click(window_t *win, int mx, int my) {
    int by = CH(win) - 34;
    if (point_in(mx, my, 16, by, 150, 24)) open_terminal();
    else if (point_in(mx, my, 176, by, 150, 24)) open_net();
    else if (point_in(mx, my, 336, by, 140, 24)) open_video();
}

static void open_about(void) {
    int ex = find_app(APP_ABOUT);
    if (ex >= 0) { focus_window(ex); return; }
    window_t *win = alloc_window(APP_ABOUT, "System Information", 560, 336);
    if (!win) return;
    win->draw = about_draw;
    win->on_click = about_click;
    win->on_key = 0;
}

/* ---------------- Network app ---------------- */
#define NET_BTN_Y 142

static void append_net_msg(window_t *win, const char *s) {
    size_t len = strlen(win->net_msg);
    if (len > 0 && len + 2 < sizeof(win->net_msg)) {
        win->net_msg[len++] = '\n';
        win->net_msg[len] = 0;
    }
    if (len + 1 < sizeof(win->net_msg))
        ksnprintf(win->net_msg + len, sizeof(win->net_msg) - len, "%s", s);
    dirty = 1;
}

static void net_ping_gui_cb(int seq, int ok, uint32_t ms, void *ctx) {
    window_t *win = (window_t *)ctx;
    char b[64];
    if (ok) ksnprintf(b, sizeof(b), "ping seq=%d: reply in %u ms", seq, ms);
    else ksnprintf(b, sizeof(b), "ping seq=%d: timeout", seq);
    append_net_msg(win, b);
}

static void net_draw(window_t *win) {
    int x = CX(win), y = CY(win), w = CW(win), h = CH(win);
    fb_fill_rect(x, y, w, h, 0x0F172A);
    fb_draw_text(x + 16, y + 12, "Network", 0xF59E0B, 0x0F172A, 2, 1);
    fb_fill_rect(x + 16, y + 34, w - 32, 1, 0x1E293B);
    if (!net.present) {
        fb_draw_text(x + 16, y + 50, "No supported NIC found (RTL8139 required).", 0xF87171, 0x0F172A, 1, 1);
        return;
    }
    char ip[16], gw[16], mask[16], dns[16], b[96];
    net_format_ip(net.ip, ip, sizeof(ip));
    net_format_ip(net.gateway, gw, sizeof(gw));
    net_format_ip(net.netmask, mask, sizeof(mask));
    net_format_ip(net.dns, dns, sizeof(dns));
    int ty = y + 46;
    ksnprintf(b, sizeof(b), "%s  MAC %02x:%02x:%02x:%02x:%02x:%02x", net.driver,
              net.mac[0], net.mac[1], net.mac[2], net.mac[3], net.mac[4], net.mac[5]);
    fb_draw_text(x + 16, ty, b, 0xE2E8F0, 0x0F172A, 1, 1); ty += 17;
    ksnprintf(b, sizeof(b), "IPv4   : %s   netmask %s", ip, mask);
    fb_draw_text(x + 16, ty, b, 0xE2E8F0, 0x0F172A, 1, 1); ty += 17;
    ksnprintf(b, sizeof(b), "Gateway: %s   DNS %s", gw, dns);
    fb_draw_text(x + 16, ty, b, 0xE2E8F0, 0x0F172A, 1, 1); ty += 17;
    ksnprintf(b, sizeof(b), "Mode   : %s", net.dhcp_bound ? "DHCP" : "static");
    fb_draw_text(x + 16, ty, b, 0xE2E8F0, 0x0F172A, 1, 1); ty += 17;
    ksnprintf(b, sizeof(b), "Traffic: tx %u pkts / %u B   rx %u pkts / %u B",
              net.tx_packets, net.tx_bytes, net.rx_packets, net.rx_bytes);
    fb_draw_text(x + 16, ty, b, 0x94A3B8, 0x0F172A, 1, 1); ty += 17;
    ksnprintf(b, sizeof(b), "ARP %u req / %u rep   ICMP replies %u",
              net.arp_requests, net.arp_replies, net.icmp_echoes);
    fb_draw_text(x + 16, ty, b, 0x94A3B8, 0x0F172A, 1, 1);

    draw_button(x + 16, y + NET_BTN_Y, 150, 24, "Ping gateway", 1);
    draw_button(x + 176, y + NET_BTN_Y, 130, 24, "Renew DHCP", 1);
    draw_button(x + 316, y + NET_BTN_Y, 162, 24, "Resolve example.com", 1);

    /* message log */
    int my = y + NET_BTN_Y + 36;
    char line[80];
    int li = 0;
    const char *m = win->net_msg;
    for (int i = 0;; i++) {
        char c = m[i];
        if (c == '\n' || c == 0) {
            line[li] = 0;
            if (li && my + 8 < y + h - 2) {
                fb_draw_text(x + 16, my, line, 0x86EFAC, 0x0F172A, 1, 1);
                my += 16;
            }
            li = 0;
            if (c == 0) break;
        } else if (li < 72) {
            line[li++] = c;
        }
    }
}

static void net_click(window_t *win, int mx, int my) {
    if (!net.present) return;
    if (point_in(mx, my, 16, NET_BTN_Y, 150, 24)) {
        append_net_msg(win, "Pinging gateway...");
        char b[96];
        int ok = net_ping(net.gateway, 3, net_ping_gui_cb, win);
        if (ok < 0) append_net_msg(win, "ping failed (ARP timeout / no link)");
        else ksnprintf(b, sizeof(b), "%d/3 replies", ok), append_net_msg(win, b);
    } else if (point_in(mx, my, 176, NET_BTN_Y, 130, 24)) {
        append_net_msg(win, "DHCP: sending DISCOVER...");
        int r = net_dhcp();
        char b[96];
        if (r == 0) {
            char ip[16];
            net_format_ip(net.ip, ip, sizeof(ip));
            ksnprintf(b, sizeof(b), "DHCP: bound %s", ip);
        } else {
            ksnprintf(b, sizeof(b), "DHCP: no response (kept old config)");
        }
        append_net_msg(win, b);
    } else if (point_in(mx, my, 316, NET_BTN_Y, 162, 24)) {
        append_net_msg(win, "DNS: resolving example.com...");
        uint32_t ip = 0;
        char b[96];
        if (net_dns_resolve("example.com", &ip) == 0) {
            char s[16];
            net_format_ip(ip, s, sizeof(s));
            ksnprintf(b, sizeof(b), "example.com -> %s", s);
        } else {
            ksnprintf(b, sizeof(b), "DNS: resolution failed");
        }
        append_net_msg(win, b);
    }
}

static void open_net(void) {
    int ex = find_app(APP_NET);
    if (ex >= 0) { focus_window(ex); return; }
    window_t *win = alloc_window(APP_NET, "Network", 600, 360);
    if (!win) return;
    win->draw = net_draw;
    win->on_click = net_click;
    win->on_key = 0;
}

/* ---------------- Video app ---------------- */
#define VIDEO_BTN_Y 96

static void video_draw(window_t *win) {
    int x = CX(win), y = CY(win), w = CW(win), h = CH(win);
    fb_fill_rect(x, y, w, h, 0x0F172A);
    fb_draw_text(x + 16, y + 12, "Video / Display", 0xA855F7, 0x0F172A, 2, 1);
    fb_fill_rect(x + 16, y + 34, w - 32, 1, 0x1E293B);
    char b[96];
    ksnprintf(b, sizeof(b), "Current: %.40s (%ux%u, %u bpp)", vinfo.name, vinfo.width, vinfo.height, vinfo.bpp);
    fb_draw_text(x + 16, y + 44, b, 0xE2E8F0, 0x0F172A, 1, 1);
    fb_draw_text(x + 16, y + 60, "Select a mode (Bochs VBE / QEMU stdvga):", 0x94A3B8, 0x0F172A, 1, 1);
    if (!vbe_detect()) {
        fb_draw_text(x + 16, y + 86, "Bochs VBE not available; mode fixed by bootloader.", 0xF87171, 0x0F172A, 1, 1);
        return;
    }
    for (int i = 0; i < vbe_mode_count(); i++) {
        const video_mode_t *m = &vbe_modes()[i];
        int bx = x + 20, by = y + VIDEO_BTN_Y + i * 34;
        int cur = vinfo.graphics && vinfo.width == m->width && vinfo.height == m->height && vinfo.bpp == m->bpp;
        draw_button(bx, by, 260, 26, m->name, 1);
        if (cur) fb_draw_text(bx + 272, by + 9, "(current)", 0x4ADE80, 0x0F172A, 1, 1);
    }
}

static void video_click(window_t *win, int mx, int my) {
    (void)win;
    if (!vbe_detect()) return;
    for (int i = 0; i < vbe_mode_count(); i++) {
        if (!point_in(mx, my, 20, VIDEO_BTN_Y + i * 34, 260, 26)) continue;
        const video_mode_t *m = &vbe_modes()[i];
        if (vinfo.graphics && vinfo.width == m->width && vinfo.height == m->height && vinfo.bpp == m->bpp)
            return;
        g_pending_mode_w = (int)m->width;
        g_pending_mode_h = (int)m->height;
        g_pending_mode_bpp = m->bpp;
        g_request_gui_restart = 1;
        dirty = 1;
        return;
    }
}

static void open_video(void) {
    int ex = find_app(APP_VIDEO);
    if (ex >= 0) { focus_window(ex); return; }
    window_t *win = alloc_window(APP_VIDEO, "Video Mode", 420, 290);
    if (!win) return;
    win->draw = video_draw;
    win->on_click = video_click;
    win->on_key = 0;
}

/* ---------------- Editor app ---------------- */
static void editor_load(window_t *win, const char *name) {
    memset(win->edit_text, 0, sizeof(win->edit_text));
    win->edit_len = 0;
    win->edit_is_fat = 0;
    win->edit_fat_path[0] = 0;
    strncpy(win->edit_name, name, sizeof(win->edit_name) - 1);
    win->edit_name[sizeof(win->edit_name) - 1] = 0;
    const file_entry_t *f = fs_find(name);
    if (f) {
        int n = (int)MIN(f->size, (uint32_t)(EDIT_BUF_SIZE - 1));
        memcpy(win->edit_text, f->data, (size_t)n);
        win->edit_len = n;
        ksnprintf(win->edit_status, sizeof(win->edit_status), "Loaded %d bytes - Ctrl+S saves to ramfs", n);
    } else {
        ksnprintf(win->edit_status, sizeof(win->edit_status), "New file - Ctrl+S saves to ramfs");
    }
    ksnprintf(win->title, sizeof(win->title), "Editor - %.34s", name);
}

static void editor_load_fat(window_t *win, const char *path) {
    memset(win->edit_text, 0, sizeof(win->edit_text));
    win->edit_len = 0;
    win->edit_is_fat = 1;
    strncpy(win->edit_fat_path, path, sizeof(win->edit_fat_path) - 1);
    win->edit_fat_path[sizeof(win->edit_fat_path) - 1] = 0;
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    strncpy(win->edit_name, base, sizeof(win->edit_name) - 1);
    win->edit_name[sizeof(win->edit_name) - 1] = 0;
    fat_dirent_t de;
    int r = fat_stat(path, &de);
    if (r == FAT_OK && !de.is_dir) {
        int n = (int)MIN(de.size, (uint32_t)(EDIT_BUF_SIZE - 1));
        if (n > 0) {
            int got = fat_read_at(path, 0, win->edit_text, (uint32_t)n);
            if (got < 0) n = 0;
            else n = got;
        }
        win->edit_len = n;
        win->edit_text[n] = 0;
        ksnprintf(win->edit_status, sizeof(win->edit_status),
                  "Loaded %d bytes from FAT - Ctrl+S saves to FAT", n);
    } else {
        ksnprintf(win->edit_status, sizeof(win->edit_status), "Cannot read FAT file: %s",
                  fat_error_str(r));
    }
    ksnprintf(win->title, sizeof(win->title), "Editor - %.34s", base);
}

static void editor_key(window_t *win, int key) {
    if (key == 19) { /* Ctrl+S */
        if (win->edit_is_fat) {
            int r = fat_write_file(win->edit_fat_path, win->edit_text, (uint32_t)win->edit_len);
            if (r == FAT_OK) {
                fat_sync();
                ksnprintf(win->edit_status, sizeof(win->edit_status),
                          "Saved %d bytes to FAT:%.60s", win->edit_len, win->edit_fat_path);
            } else {
                ksnprintf(win->edit_status, sizeof(win->edit_status),
                          "FAT save failed: %s", fat_error_str(r));
            }
        } else {
            int rc = ramfs_write(win->edit_name, win->edit_text, (uint32_t)win->edit_len);
            if (rc == 0)
                ksnprintf(win->edit_status, sizeof(win->edit_status), "Saved %d bytes to ramfs:%s", win->edit_len, win->edit_name);
            else
                ksnprintf(win->edit_status, sizeof(win->edit_status), "Save failed (%d)", rc);
        }
        dirty = 1;
        return;
    }
    if (key == '\b') {
        if (win->edit_len <= 0) return;
        win->edit_len--;
    } else if (key == '\n' || (key >= 32 && key < 127)) {
        if (win->edit_len >= EDIT_BUF_SIZE - 1) {
            ksnprintf(win->edit_status, sizeof(win->edit_status), "Buffer full (%d bytes)", EDIT_BUF_SIZE - 1);
            dirty = 1;
            return;
        }
        win->edit_text[win->edit_len++] = (char)key;
    } else {
        return;
    }
    win->edit_text[win->edit_len] = 0;
    dirty = 1;
}

static void editor_draw(window_t *win) {
    int x = CX(win), y = CY(win), w = CW(win), h = CH(win);
    fb_fill_rect(x, y, w, h, 0x0B1220);
    int cols = (w - 20) / 8;
    if (cols > 150) cols = 150;
    if (cols < 10) cols = 10;
    int rows = (h - 26) / 8;
    if (rows < 2) rows = 2;

    /* First pass: find cursor row and total rows. */
    int row = 0, col = 0;
    for (int i = 0; i < win->edit_len; i++) {
        char c = win->edit_text[i];
        if (c == '\n') { row++; col = 0; }
        else {
            if (col >= cols) { row++; col = 0; }
            col++;
        }
    }
    if (col >= cols) { row++; col = 0; }
    int cursor_row = row, cursor_col = col;
    int total = row + 1;
    int skip = total > rows ? total - rows : 0;

    int x0 = x + 10, y0 = y + 8;
    row = 0; col = 0;
    for (int i = 0; i < win->edit_len; i++) {
        char c = win->edit_text[i];
        if (c == '\n') { row++; col = 0; continue; }
        if (col >= cols) { row++; col = 0; }
        if (row >= skip && row - skip < rows)
            fb_draw_char(x0 + col * 8, y0 + (row - skip) * 8, c, 0xE2E8F0, 0x0B1220, 1, 1);
        col++;
    }
    if (focused >= 0 && &windows[focused] == win && ((timer_ms() / 500) & 1)) {
        if (cursor_row >= skip && cursor_row - skip < rows)
            fb_fill_rect(x0 + cursor_col * 8, y0 + (cursor_row - skip) * 8, 8, 9, 0xE2E8F0);
    }

    /* Status bar */
    int sy = y + h - 20;
    fb_fill_rect(x, sy, w, 20, 0x1E293B);
    char status[160];
    ksnprintf(status, sizeof(status), "%.36s | %d bytes | Ctrl+S save | %.60s",
              win->edit_name, win->edit_len, win->edit_status);
    draw_text_clipped(x + 8, sy + 6, status, (w - 16) / 8, 0x94A3B8, 0x1E293B);
}

static void open_editor(const char *name) {
    if (!name || !name[0]) name = "untitled.txt";
    window_t *win = 0;
    int ex = find_app(APP_EDITOR);
    if (ex >= 0) {
        win = &windows[ex];
        focus_window(ex);
    } else {
        win = alloc_window(APP_EDITOR, "Editor", 620, 420);
        if (!win) return;
        win->draw = editor_draw;
        win->on_key = editor_key;
        win->on_click = 0;
    }
    editor_load(win, name);
    dirty = 1;
}

static void open_editor_fat(const char *path) {
    if (!path || !path[0]) return;
    window_t *win = 0;
    int ex = find_app(APP_EDITOR);
    if (ex >= 0) {
        win = &windows[ex];
        focus_window(ex);
    } else {
        win = alloc_window(APP_EDITOR, "Editor", 620, 420);
        if (!win) return;
        win->draw = editor_draw;
        win->on_key = editor_key;
        win->on_click = 0;
    }
    editor_load_fat(win, path);
    dirty = 1;
}

/* ---------------- Browser app ---------------- */
static void browser_window_draw(window_t *win) {
    browser_draw(CX(win), CY(win), CW(win), CH(win));
}

static void browser_window_key(window_t *win, int key) {
    (void)win;
    browser_key(key);
}

static void browser_window_click(window_t *win, int mx, int my) {
    (void)win;
    browser_click(mx, my);
}

static void open_browser(const char *url) {
    int ex = find_app(APP_BROWSER);
    if (ex >= 0) {
        focus_window(ex);
        if (url && url[0]) browser_open(url);
        return;
    }
    window_t *win = alloc_window(APP_BROWSER, "Browser", 860, 580);
    if (!win) return;
    win->draw = browser_window_draw;
    win->on_key = browser_window_key;
    win->on_click = browser_window_click;
    browser_open(url);
    dirty = 1;
}

/* ---------------- Paint app ---------------- */
#define PAINT_W 480
#define PAINT_H 300
#define PAINT_BYTES (PAINT_W * PAINT_H)
#define PAINT_TOOLBAR_Y 6
#define PAINT_TOOLBAR_H 22
#define PAINT_PALETTE_Y 32
#define PAINT_PALETTE_H 20
#define PAINT_CANVAS_Y 58
#define PAINT_FILE "paint.img"
#define PAINT_FILE_SIZE (12 + (PAINT_BYTES + 1) / 2)

enum { TOOL_BRUSH = 0, TOOL_ERASER, TOOL_LINE, TOOL_RECT };

static const uint32_t paint_palette[16] = {
    0xFFFFFF, 0x000000, 0xEF4444, 0xF97316,
    0xFACC15, 0x22C55E, 0x06B6D4, 0x3B82F6,
    0x8B5CF6, 0xEC4899, 0x78350F, 0x94A3B8,
    0x1E293B, 0xFBCFE8, 0xBBF7D0, 0xBFDBFE,
};

static uint8_t paint_canvas[PAINT_BYTES];
static uint8_t paint_backup[PAINT_BYTES];
static int paint_inited;
static int paint_tool = TOOL_BRUSH;
static int paint_color = 1;
static int paint_size = 1;
static int paint_active;
static int paint_start_x, paint_start_y;
static int paint_last_x, paint_last_y;
static int paint_pos_x = -1, paint_pos_y = -1;
static char paint_status[48] = "New canvas";

static void paint_put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)(v >> 8);
}
static uint16_t paint_get16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static int paint_abs(int v) { return v < 0 ? -v : v; }
static int paint_canvas_x(window_t *win) {
    int ox = (CW(win) - PAINT_W) / 2;
    return ox > 0 ? ox : 0;
}
static int paint_palette_x(window_t *win) {
    int ox = (CW(win) - (16 * 28 - 4)) / 2;
    return ox > 0 ? ox : 0;
}
static int paint_thickness(void) {
    if (paint_size <= 1) return 1;
    if (paint_size == 2) return 2;
    if (paint_size == 3) return 4;
    return 6;
}
static const char *paint_tool_name(void) {
    if (paint_tool == TOOL_ERASER) return "Eraser";
    if (paint_tool == TOOL_LINE) return "Line";
    if (paint_tool == TOOL_RECT) return "Rect";
    return "Brush";
}
static void paint_set_status(const char *s) {
    strncpy(paint_status, s, sizeof(paint_status) - 1);
    paint_status[sizeof(paint_status) - 1] = 0;
    dirty = 1;
}

static void paint_set_px(int x, int y, uint8_t idx) {
    if (x < 0 || y < 0 || x >= PAINT_W || y >= PAINT_H) return;
    paint_canvas[y * PAINT_W + x] = (uint8_t)(idx & 0x0F);
}
static void paint_stamp(int cx, int cy, uint8_t idx, int thick) {
    int off = (thick - 1) / 2;
    for (int y = cy - off; y < cy - off + thick; y++)
        for (int x = cx - off; x < cx - off + thick; x++)
            paint_set_px(x, y, idx);
}
static void paint_draw_line_shape(int x0, int y0, int x1, int y1, uint8_t idx, int thick) {
    int dx = paint_abs(x1 - x0), dy = paint_abs(y1 - y0);
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int err = dx - dy;
    for (;;) {
        paint_stamp(x0, y0, idx, thick);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 < dx) { err += dx; y0 += sy; }
    }
}
static void paint_draw_rect_shape(int x0, int y0, int x1, int y1, uint8_t idx, int thick) {
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    paint_draw_line_shape(x0, y0, x1, y0, idx, thick);
    paint_draw_line_shape(x1, y0, x1, y1, idx, thick);
    paint_draw_line_shape(x1, y1, x0, y1, idx, thick);
    paint_draw_line_shape(x0, y1, x0, y0, idx, thick);
}

static void paint_do_save(void) {
    uint8_t *buf = (uint8_t *)kmalloc(PAINT_FILE_SIZE);
    if (!buf) { paint_set_status("Save failed: out of memory"); return; }
    memset(buf, 0, PAINT_FILE_SIZE);
    memcpy(buf, "ANTP", 4);
    paint_put16(buf + 4, PAINT_W);
    paint_put16(buf + 6, PAINT_H);
    for (int i = 0; i < PAINT_BYTES; i += 2) {
        uint8_t lo = (uint8_t)(paint_canvas[i] & 0x0F);
        uint8_t hi = (i + 1 < PAINT_BYTES) ? (uint8_t)(paint_canvas[i + 1] & 0x0F) : 0;
        buf[12 + i / 2] = (uint8_t)(lo | (hi << 4));
    }
    int rc = ramfs_write(PAINT_FILE, buf, PAINT_FILE_SIZE);
    kfree(buf);
    char msg[48];
    if (rc == 0) ksnprintf(msg, sizeof(msg), "Saved %s", PAINT_FILE);
    else ksnprintf(msg, sizeof(msg), "Save failed (%d)", rc);
    paint_set_status(msg);
}
static int paint_load_file(void) {
    const file_entry_t *f = fs_find(PAINT_FILE);
    if (!f || f->size < PAINT_FILE_SIZE) return -1;
    const uint8_t *d = f->data;
    if (memcmp(d, "ANTP", 4) != 0) return -1;
    if (paint_get16(d + 4) != PAINT_W || paint_get16(d + 6) != PAINT_H) return -1;
    for (int i = 0; i < PAINT_BYTES; i += 2) {
        uint8_t b = d[12 + i / 2];
        paint_canvas[i] = (uint8_t)(b & 0x0F);
        if (i + 1 < PAINT_BYTES) paint_canvas[i + 1] = (uint8_t)((b >> 4) & 0x0F);
    }
    return 0;
}
static void paint_ensure_init(void) {
    if (paint_inited) return;
    paint_inited = 1;
    memset(paint_canvas, 0, PAINT_BYTES);
    paint_tool = TOOL_BRUSH;
    paint_color = 1;
    paint_size = 1;
    if (paint_load_file() == 0)
        paint_set_status("Loaded paint.img");
    else
        paint_set_status("New canvas");
}

static void paint_tool_button(int x, int y, int w, const char *label, int active) {
    draw_button(x, y, w, PAINT_TOOLBAR_H, label, 1);
    if (active) fb_draw_rect(x, y, w, PAINT_TOOLBAR_H, 0xFACC15);
}
static void paint_draw(window_t *win) {
    int x = CX(win), y = CY(win), w = CW(win), h = CH(win);
    fb_fill_rect(x, y, w, h, 0x0F172A);

    int tb = y + PAINT_TOOLBAR_Y;
    paint_tool_button(x + 8,   tb, 54, "Brush",  paint_tool == TOOL_BRUSH);
    paint_tool_button(x + 66,  tb, 58, "Eraser", paint_tool == TOOL_ERASER);
    paint_tool_button(x + 128, tb, 44, "Line",   paint_tool == TOOL_LINE);
    paint_tool_button(x + 176, tb, 44, "Rect",   paint_tool == TOOL_RECT);
    char sbuf[16];
    ksnprintf(sbuf, sizeof(sbuf), "Size %d", paint_size);
    draw_button(x + 224, tb, 68, PAINT_TOOLBAR_H, sbuf, 1);
    draw_button(x + 296, tb, 54, PAINT_TOOLBAR_H, "Clear", 1);
    draw_button(x + 354, tb, 48, PAINT_TOOLBAR_H, "Save", 1);
    draw_button(x + 406, tb, 48, PAINT_TOOLBAR_H, "Load", 1);

    int px = x + paint_palette_x(win), py = y + PAINT_PALETTE_Y;
    for (int i = 0; i < 16; i++) {
        int sx = px + i * 28;
        fb_fill_rect(sx, py, 24, PAINT_PALETTE_H, paint_palette[i]);
        fb_draw_rect(sx, py, 24, PAINT_PALETTE_H, i == paint_color ? 0xFACC15 : 0x475569);
        if (i == paint_color) fb_draw_rect(sx - 2, py - 2, 28, PAINT_PALETTE_H + 4, 0xFACC15);
    }

    int cx = x + paint_canvas_x(win), cy = y + PAINT_CANVAS_Y;
    fb_draw_rect(cx - 2, cy - 2, PAINT_W + 4, PAINT_H + 4, 0x64748B);
    for (int ry = 0; ry < PAINT_H; ry++) {
        const uint8_t *row = &paint_canvas[ry * PAINT_W];
        int rx = 0;
        while (rx < PAINT_W) {
            uint8_t idx = row[rx];
            int run = 1;
            while (rx + run < PAINT_W && row[rx + run] == idx) run++;
            fb_fill_rect(cx + rx, cy + ry, run, 1, paint_palette[idx & 0x0F]);
            rx += run;
        }
    }

    int sy = y + h - 22;
    fb_fill_rect(x, sy, w, 22, 0x1E293B);
    char msg[192];
    ksnprintf(msg, sizeof(msg), "%.12s | Size %d | Color #%06x | %s",
              paint_tool_name(), paint_size, paint_palette[paint_color],
              paint_status);
    draw_text_clipped(x + 8, sy + 7, msg, (w - 16) / 8, 0x94A3B8, 0x1E293B);
}

static void paint_mouse(window_t *win, int mx, int my, int event) {
    if (event == 1) { /* press */
        int tb = PAINT_TOOLBAR_Y;
        if (my >= tb && my < tb + PAINT_TOOLBAR_H) {
            if (point_in(mx, my, 8, tb, 54, PAINT_TOOLBAR_H)) paint_tool = TOOL_BRUSH;
            else if (point_in(mx, my, 66, tb, 58, PAINT_TOOLBAR_H)) paint_tool = TOOL_ERASER;
            else if (point_in(mx, my, 128, tb, 44, PAINT_TOOLBAR_H)) paint_tool = TOOL_LINE;
            else if (point_in(mx, my, 176, tb, 44, PAINT_TOOLBAR_H)) paint_tool = TOOL_RECT;
            else if (point_in(mx, my, 224, tb, 68, PAINT_TOOLBAR_H)) {
                paint_size = paint_size >= 4 ? 1 : paint_size + 1;
            } else if (point_in(mx, my, 296, tb, 54, PAINT_TOOLBAR_H)) {
                memset(paint_canvas, 0, PAINT_BYTES);
                paint_active = 0;
                paint_set_status("Cleared canvas");
            } else if (point_in(mx, my, 354, tb, 48, PAINT_TOOLBAR_H)) {
                paint_do_save();
            } else if (point_in(mx, my, 406, tb, 48, PAINT_TOOLBAR_H)) {
                if (paint_load_file() == 0) paint_set_status("Loaded paint.img");
                else paint_set_status("Load failed (no paint.img)");
            }
            dirty = 1;
            return;
        }
        int px = paint_palette_x(win);
        if (my >= PAINT_PALETTE_Y && my < PAINT_PALETTE_Y + PAINT_PALETTE_H) {
            for (int i = 0; i < 16; i++) {
                if (point_in(mx, my, px + i * 28, PAINT_PALETTE_Y, 24, PAINT_PALETTE_H)) {
                    paint_color = i;
                    dirty = 1;
                    return;
                }
            }
        }
        int cx = mx - paint_canvas_x(win);
        int cy = my - PAINT_CANVAS_Y;
        if (cx < 0 || cy < 0 || cx >= PAINT_W || cy >= PAINT_H) return;
        uint8_t col = (paint_tool == TOOL_ERASER) ? 0 : (uint8_t)paint_color;
        int th = paint_thickness();
        paint_active = 1;
        paint_start_x = paint_last_x = cx;
        paint_start_y = paint_last_y = cy;
        paint_pos_x = cx;
        paint_pos_y = cy;
        if (paint_tool == TOOL_LINE || paint_tool == TOOL_RECT) {
            memcpy(paint_backup, paint_canvas, PAINT_BYTES);
            if (paint_tool == TOOL_LINE) paint_draw_line_shape(cx, cy, cx, cy, col, th);
            else paint_draw_rect_shape(cx, cy, cx, cy, col, th);
        } else {
            paint_stamp(cx, cy, col, th);
        }
        dirty = 1;
        return;
    }

    if (!paint_active) return;
    int cx = mx - paint_canvas_x(win);
    int cy = my - PAINT_CANVAS_Y;
    if (cx < 0) cx = 0;
    if (cy < 0) cy = 0;
    if (cx >= PAINT_W) cx = PAINT_W - 1;
    if (cy >= PAINT_H) cy = PAINT_H - 1;
    paint_pos_x = cx;
    paint_pos_y = cy;
    uint8_t col = (paint_tool == TOOL_ERASER) ? 0 : (uint8_t)paint_color;
    int th = paint_thickness();

    if (paint_tool == TOOL_LINE || paint_tool == TOOL_RECT) {
        memcpy(paint_canvas, paint_backup, PAINT_BYTES);
        if (paint_tool == TOOL_LINE)
            paint_draw_line_shape(paint_start_x, paint_start_y, cx, cy, col, th);
        else
            paint_draw_rect_shape(paint_start_x, paint_start_y, cx, cy, col, th);
    } else if (event == 0) { /* drag */
        paint_draw_line_shape(paint_last_x, paint_last_y, cx, cy, col, th);
        paint_last_x = cx;
        paint_last_y = cy;
    }
    if (event == 2) paint_active = 0;
    dirty = 1;
}

static void paint_key(window_t *win, int key) {
    (void)win;
    if (key == 19) { /* Ctrl+S */
        paint_do_save();
        return;
    }
    if (key == 'b' || key == 'B') paint_tool = TOOL_BRUSH;
    else if (key == 'e' || key == 'E') paint_tool = TOOL_ERASER;
    else if (key == 'l' || key == 'L') paint_tool = TOOL_LINE;
    else if (key == 'r' || key == 'R') paint_tool = TOOL_RECT;
    else if (key == '[') { if (paint_size > 1) paint_size--; }
    else if (key == ']') { if (paint_size < 4) paint_size++; }
    else return;
    dirty = 1;
}

static void open_paint(void) {
    int ex = find_app(APP_PAINT);
    if (ex >= 0) { focus_window(ex); return; }
    paint_ensure_init();
    window_t *win = alloc_window(APP_PAINT, "Paint", 540, 430);
    if (!win) return;
    paint_active = 0;
    win->draw = paint_draw;
    win->on_key = paint_key;
    win->on_click = 0;
    win->on_mouse = paint_mouse;
    dirty = 1;
}

/* ---------------- File Manager app ---------------- */
#define FM_MAX_ENTRIES 96
#define FM_TOOLBAR_Y 8
#define FM_TOOLBAR_H 26
#define FM_HEADER_Y 64
#define FM_LIST_Y 80
#define FM_ROW_H 22
#define FM_STATUS_H 24

typedef struct {
    char path[FAT_PATH_MAX];
    fat_dirent_t entries[FM_MAX_ENTRIES];
    int count;
    int sel;
    int scroll;
    int input_mode; /* 1 = new folder, 2 = rename */
    char input[64];
    int input_len;
    char status[128];
    int last_click_row;
    uint32_t last_click_ms;
} fm_state_t;

static fm_state_t fm;

static void fm_set_status(const char *msg) {
    ksnprintf(fm.status, sizeof(fm.status), "%s", msg);
}

static void fm_join(const char *base, const char *name, char *out, size_t out_size) {
    if (base[0] == '/' && base[1] == 0)
        ksnprintf(out, out_size, "/%s", name);
    else
        ksnprintf(out, out_size, "%s/%s", base, name);
}

static int fm_visible_rows(window_t *win) {
    int rows = (CH(win) - FM_LIST_Y - FM_STATUS_H - 4) / FM_ROW_H;
    if (rows < 1) rows = 1;
    return rows;
}

static int fm_list_cb(const fat_dirent_t *ent, void *ctx) {
    (void)ctx;
    if (fm.count >= FM_MAX_ENTRIES) return 1;
    fm.entries[fm.count++] = *ent;
    return 0;
}

static int fm_entry_before(const fat_dirent_t *a, const fat_dirent_t *b) {
    if (a->is_dir != b->is_dir) return a->is_dir > b->is_dir;
    int c = strcasecmp(a->name, b->name);
    if (c != 0) return c < 0;
    return strcmp(a->name, b->name) < 0;
}

static void fm_sort_entries(void) {
    for (int i = 0; i < fm.count - 1; i++) {
        for (int j = i + 1; j < fm.count; j++) {
            if (!fm_entry_before(&fm.entries[i], &fm.entries[j])) {
                fat_dirent_t tmp = fm.entries[i];
                fm.entries[i] = fm.entries[j];
                fm.entries[j] = tmp;
            }
        }
    }
}

static void fm_clamp_selection(int rows) {
    if (fm.count == 0) {
        fm.sel = -1;
        fm.scroll = 0;
        return;
    }
    if (fm.sel < 0) fm.sel = 0;
    if (fm.sel >= fm.count) fm.sel = fm.count - 1;
    if (fm.scroll > fm.sel) fm.scroll = fm.sel;
    if (fm.sel >= fm.scroll + rows) fm.scroll = fm.sel - rows + 1;
    if (fm.scroll < 0) fm.scroll = 0;
    if (fm.scroll > fm.count - rows) fm.scroll = fm.count > rows ? fm.count - rows : 0;
}

static void fm_refresh(window_t *win) {
    if (!fm.path[0]) strcpy(fm.path, "/");
    fm.count = 0;
    if (fm.sel < 0) fm.sel = 0;
    if (!fat_mounted()) {
        fm.sel = -1;
        fm.scroll = 0;
        fm_set_status("No FAT volume mounted - start QEMU with: run_vm.sh --fat image.img");
        dirty = 1;
        return;
    }
    fat_dirent_t de;
    int r = fat_stat(fm.path, &de);
    if (r != FAT_OK || !de.is_dir) {
        strcpy(fm.path, "/");
        r = fat_list("/", fm_list_cb, 0);
    } else {
        r = fat_list(fm.path, fm_list_cb, 0);
    }
    if (r != FAT_OK) {
        fm.count = 0;
        fm.sel = -1;
        fm.scroll = 0;
        char b[96];
        ksnprintf(b, sizeof(b), "Cannot list %.80s: %s", fm.path, fat_error_str(r));
        fm_set_status(b);
        dirty = 1;
        return;
    }
    fm_sort_entries();
    fm_clamp_selection(win ? fm_visible_rows(win) : 12);
    dirty = 1;
}

static void fm_go_up(window_t *win) {
    if (!strcmp(fm.path, "/")) {
        fm_set_status("Already at FAT root");
        dirty = 1;
        return;
    }
    char *slash = strrchr(fm.path, '/');
    if (!slash || slash == fm.path) strcpy(fm.path, "/");
    else *slash = 0;
    fm.sel = 0;
    fm.scroll = 0;
    fm_refresh(win);
    char b[96];
    ksnprintf(b, sizeof(b), "Opened %.70s (%d items)", fm.path, fm.count);
    fm_set_status(b);
}

static void fm_selected_path(char *out, size_t out_size) {
    if (fm.sel < 0 || fm.sel >= fm.count) {
        out[0] = 0;
        return;
    }
    fm_join(fm.path, fm.entries[fm.sel].name, out, out_size);
}

static void fm_open_selected(window_t *win) {
    if (fm.sel < 0 || fm.sel >= fm.count) {
        fm_set_status("Select a file or folder first");
        dirty = 1;
        return;
    }
    char full[FAT_PATH_MAX];
    fm_selected_path(full, sizeof(full));
    fat_dirent_t *ent = &fm.entries[fm.sel];
    if (ent->is_dir) {
        strncpy(fm.path, full, sizeof(fm.path) - 1);
        fm.path[sizeof(fm.path) - 1] = 0;
        fm.sel = 0;
        fm.scroll = 0;
        fm_refresh(win);
        char b[96];
        ksnprintf(b, sizeof(b), "Opened %.70s (%d items)", fm.path, fm.count);
        fm_set_status(b);
    } else {
        open_editor_fat(full);
        char b[112];
        ksnprintf(b, sizeof(b), "Opened %.70s in Editor", full);
        fm_set_status(b);
    }
    dirty = 1;
}

static void fm_begin_input(int mode) {
    if (!fat_mounted()) {
        fm_set_status("No FAT volume mounted");
        dirty = 1;
        return;
    }
    if (mode == 2) {
        if (fm.sel < 0 || fm.sel >= fm.count) {
            fm_set_status("Select a file or folder to rename");
            dirty = 1;
            return;
        }
    }
    fm.input_mode = mode;
    fm.input_len = 0;
    fm.input[0] = 0;
    fm_set_status(mode == 1 ? "Enter a name for the new folder" : "Enter the new name");
    dirty = 1;
}

static void fm_apply_input(window_t *win) {
    if (fm.input_len == 0) {
        fm_set_status("Name cannot be empty");
        dirty = 1;
        return;
    }
    fm.input[fm.input_len] = 0;
    char target[FAT_PATH_MAX];
    fm_join(fm.path, fm.input, target, sizeof(target));
    char oldpath[FAT_PATH_MAX];
    oldpath[0] = 0;
    if (fm.input_mode == 2) fm_selected_path(oldpath, sizeof(oldpath));
    int r;
    char b[160];
    if (fm.input_mode == 1) {
        r = fat_mkdir(target);
        if (r == FAT_OK) {
            fat_sync();
            ksnprintf(b, sizeof(b), "Created folder %.110s", target);
        } else {
            ksnprintf(b, sizeof(b), "mkdir failed: %s", fat_error_str(r));
        }
    } else {
        r = fat_rename(oldpath, target);
        if (r == FAT_OK) {
            fat_sync();
            ksnprintf(b, sizeof(b), "Renamed %.55s -> %.55s", oldpath, target);
        } else {
            ksnprintf(b, sizeof(b), "rename failed: %s", fat_error_str(r));
        }
    }
    if (r == FAT_OK) {
        fm.input_mode = 0;
        fm.input_len = 0;
        fm_refresh(win);
    }
    fm_set_status(b);
    dirty = 1;
}

static void fm_delete_selected(window_t *win) {
    if (!fat_mounted()) {
        fm_set_status("No FAT volume mounted");
        dirty = 1;
        return;
    }
    if (fm.sel < 0 || fm.sel >= fm.count) {
        fm_set_status("Select a file or folder to delete");
        dirty = 1;
        return;
    }
    char full[FAT_PATH_MAX];
    fm_selected_path(full, sizeof(full));
    int is_dir = fm.entries[fm.sel].is_dir;
    int r = is_dir ? fat_rmdir(full) : fat_delete(full);
    char b[160];
    if (r == FAT_OK) {
        fat_sync();
        ksnprintf(b, sizeof(b), "Deleted %.120s", full);
        fm_refresh(win);
    } else if (r == FAT_ENOTEMPTY) {
        ksnprintf(b, sizeof(b), "Folder is not empty: %.100s", full);
    } else {
        ksnprintf(b, sizeof(b), "Delete failed: %s", fat_error_str(r));
    }
    fm_set_status(b);
    dirty = 1;
}

static void fm_draw(window_t *win) {
    int x = CX(win), y = CY(win), w = CW(win), h = CH(win);
    fb_fill_rect(x, y, w, h, 0x0F172A);

    int tb = y + FM_TOOLBAR_Y;
    draw_button(x + 8, tb, 46, FM_TOOLBAR_H, "Up", 1);
    draw_button(x + 60, tb, 96, FM_TOOLBAR_H, "New Folder", 1);
    draw_button(x + 162, tb, 72, FM_TOOLBAR_H, "Rename", 1);
    draw_button(x + 240, tb, 64, FM_TOOLBAR_H, "Delete", 1);
    draw_button(x + 310, tb, 70, FM_TOOLBAR_H, "Refresh", 1);
    if (fm.input_mode) {
        draw_button(x + 386, tb, 52, FM_TOOLBAR_H, "OK", 1);
        draw_button(x + 444, tb, 62, FM_TOOLBAR_H, "Cancel", 1);
    }

    char line[192];
    const fat_info_t *fi = fat_get_info();
    if (fi) {
        ksnprintf(line, sizeof(line), "FAT%d  %s  Path: %s  (%d items)",
                  fi->fat_type, fi->label[0] ? fi->label : "NO NAME", fm.path, fm.count);
    } else {
        ksnprintf(line, sizeof(line), "No FAT volume mounted");
    }
    draw_text_clipped(x + 10, y + 42, line, (w - 20) / 8, 0x93C5FD, 0x0F172A);

    /* Column header */
    int hy = y + FM_HEADER_Y;
    fb_fill_rect(x + 6, hy - 3, w - 12, 1, 0x1E293B);
    fb_draw_text(x + 34, hy + 4, "Name", 0x94A3B8, 0x0F172A, 1, 0);
    fb_draw_text(x + w - 148, hy + 4, "Type", 0x94A3B8, 0x0F172A, 1, 0);
    fb_draw_text(x + w - 76, hy + 4, "Size", 0x94A3B8, 0x0F172A, 1, 0);
    fb_fill_rect(x + 6, hy + 17, w - 12, 1, 0x1E293B);

    int list_y = y + FM_LIST_Y;
    int rows = fm_visible_rows(win);
    fm_clamp_selection(rows);
    int list_bottom = y + h - FM_STATUS_H;
    if (!fat_mounted()) {
        fb_draw_text(x + 18, list_y + 18, "No FAT disk attached.", 0xF87171, 0x0F172A, 1, 1);
        fb_draw_text(x + 18, list_y + 38, "Launch QEMU with --fat <fat-image>.", 0x94A3B8, 0x0F172A, 1, 1);
    } else if (fm.count == 0) {
        fb_draw_text(x + 18, list_y + 18, "(empty folder)", 0x94A3B8, 0x0F172A, 1, 1);
    } else {
        int cmx = cursor_x - CX(win), cmy = cursor_y - CY(win);
        for (int r = 0; r < rows; r++) {
            int idx = fm.scroll + r;
            if (idx >= fm.count) break;
            int ry = list_y + r * FM_ROW_H;
            int hover = point_in(cmx, cmy, 6, ry, w - 20, FM_ROW_H - 2);
            uint32_t bg = (idx == fm.sel) ? 0x1D4ED8 : (hover ? 0x1E293B : 0x0F172A);
            if (bg != 0x0F172A) fb_fill_rect(x + 6, ry, w - 20, FM_ROW_H - 2, bg);
            const fat_dirent_t *ent = &fm.entries[idx];
            /* Folder / file badge */
            uint32_t badge = ent->is_dir ? 0xD97706 : 0x0EA5E9;
            fb_fill_rect(x + 12, ry + 4, 14, 14, badge);
            fb_draw_char(x + 16, ry + 7, ent->is_dir ? 'D' : 'F', 0xFFFFFF, badge, 1, 0);
            int name_chars = (w - 200) / 8;
            if (name_chars < 4) name_chars = 4;
            draw_text_clipped(x + 34, ry + 7, ent->name, name_chars, 0xE2E8F0, bg);
            const char *type = ent->is_dir ? "Folder" : "File";
            fb_draw_text(x + w - 148, ry + 7, type, ent->is_dir ? 0xFBBF24 : 0x7DD3FC, bg, 1, 0);
            if (ent->is_dir) {
                fb_draw_text(x + w - 76, ry + 7, "<DIR>", 0x94A3B8, bg, 1, 0);
            } else {
                char sbuf[24];
                ksnprintf(sbuf, sizeof(sbuf), "%u B", ent->size);
                fb_draw_text(x + w - 76, ry + 7, sbuf, 0xE2E8F0, bg, 1, 0);
            }
        }
        /* Scrollbar track */
        int max_scroll = fm.count > rows ? fm.count - rows : 0;
        if (max_scroll > 0) {
            int track_x = x + w - 11;
            int track_y = list_y;
            int track_h = rows * FM_ROW_H;
            fb_fill_rect(track_x, track_y, 5, track_h, 0x1E293B);
            int thumb_h = track_h * rows / fm.count;
            if (thumb_h < 18) thumb_h = 18;
            int thumb_y = track_y + (track_h - thumb_h) * fm.scroll / max_scroll;
            fb_fill_rect(track_x, thumb_y, 5, thumb_h, 0x60A5FA);
        }
    }
    (void)list_bottom;

    /* Input prompt overlay */
    if (fm.input_mode) {
        int bw = w - 80;
        if (bw > 460) bw = 460;
        if (bw < 240) bw = 240;
        int bh = 112;
        int bx = x + (w - bw) / 2;
        int by = y + (h - bh) / 2;
        fb_fill_rect(bx + 4, by + 4, bw, bh, 0x07101F);
        fb_fill_rect(bx, by, bw, bh, 0x1E293B);
        fb_draw_rect(bx, by, bw, bh, 0x60A5FA);
        const char *label = fm.input_mode == 1 ? "New folder name:" : "Rename to:";
        fb_draw_text(bx + 14, by + 14, label, 0xE2E8F0, 0x1E293B, 1, 0);
        fb_fill_rect(bx + 14, by + 38, bw - 28, 28, 0x0B1220);
        fb_draw_rect(bx + 14, by + 38, bw - 28, 28, 0x475569);
        draw_text_clipped(bx + 22, by + 48, fm.input, (bw - 44) / 8, 0xFFFFFF, 0x0B1220);
        if (((timer_ms() / 500) & 1) && fm.input_len < (int)sizeof(fm.input) - 1)
            fb_fill_rect(bx + 22 + fm.input_len * 8, by + 48, 2, 10, 0xFFFFFF);
        fb_draw_text(bx + 14, by + 82, "Enter = confirm   Esc = cancel", 0x94A3B8, 0x1E293B, 1, 0);
    }

    /* Status bar */
    int sy = y + h - FM_STATUS_H;
    fb_fill_rect(x, sy, w, FM_STATUS_H, 0x1E293B);
    if (fm.status[0]) {
        draw_text_clipped(x + 8, sy + 8, fm.status, (w - 16) / 8, 0x94A3B8, 0x1E293B);
    } else {
        draw_text_clipped(x + 8, sy + 8,
            "Double-click/Enter opens | N new folder | R rename | Del delete | Backspace up",
            (w - 16) / 8, 0x94A3B8, 0x1E293B);
    }
}

static void fm_click(window_t *win, int mx, int my) {
    if (fm.input_mode) {
        int tb = FM_TOOLBAR_Y;
        if (my >= tb && my < tb + FM_TOOLBAR_H) {
            if (point_in(mx, my, 386, tb, 52, FM_TOOLBAR_H)) {
                fm_apply_input(win);
            } else if (point_in(mx, my, 444, tb, 62, FM_TOOLBAR_H)) {
                fm.input_mode = 0;
                fm.input_len = 0;
                fm_set_status("Cancelled");
                dirty = 1;
            }
        }
        return;
    }
    int tb = FM_TOOLBAR_Y;
    if (my >= tb && my < tb + FM_TOOLBAR_H) {
        if (point_in(mx, my, 8, tb, 46, FM_TOOLBAR_H)) {
            fm_go_up(win);
        } else if (point_in(mx, my, 60, tb, 96, FM_TOOLBAR_H)) {
            fm_begin_input(1);
        } else if (point_in(mx, my, 162, tb, 72, FM_TOOLBAR_H)) {
            fm_begin_input(2);
        } else if (point_in(mx, my, 240, tb, 64, FM_TOOLBAR_H)) {
            fm_delete_selected(win);
        } else if (point_in(mx, my, 310, tb, 70, FM_TOOLBAR_H)) {
            fm_refresh(win);
            if (fat_mounted()) {
                char b[96];
                ksnprintf(b, sizeof(b), "Refreshed %.70s (%d items)", fm.path, fm.count);
                fm_set_status(b);
            }
            dirty = 1;
        }
        return;
    }
    if (my >= FM_LIST_Y && my < CH(win) - FM_STATUS_H) {
        int row = (my - FM_LIST_Y) / FM_ROW_H;
        int idx = fm.scroll + row;
        int rows = fm_visible_rows(win);
        if (row >= 0 && row < rows && idx >= 0 && idx < fm.count) {
            uint32_t now = timer_ms();
            int dbl = (fm.last_click_row == idx &&
                       (uint32_t)(now - fm.last_click_ms) < 500u);
            fm.sel = idx;
            fm.last_click_row = idx;
            fm.last_click_ms = now;
            if (dbl) {
                fm.last_click_row = -1;
                fm_open_selected(win);
            } else {
                const fat_dirent_t *ent = &fm.entries[idx];
                char b[128];
                if (ent->is_dir)
                    ksnprintf(b, sizeof(b), "Selected folder: %.80s", ent->name);
                else
                    ksnprintf(b, sizeof(b), "Selected file: %.80s (%u bytes)", ent->name, ent->size);
                fm_set_status(b);
            }
            dirty = 1;
        }
    }
}

static void fm_key(window_t *win, int key) {
    if (fm.input_mode) {
        if (key == '\n') {
            fm_apply_input(win);
        } else if (key == 27) {
            fm.input_mode = 0;
            fm.input_len = 0;
            fm_set_status("Cancelled");
            dirty = 1;
        } else if (key == '\b' || key == 127) {
            if (fm.input_len > 0) {
                fm.input_len--;
                fm.input[fm.input_len] = 0;
                dirty = 1;
            }
        } else if (key >= 32 && key < 127 && fm.input_len < (int)sizeof(fm.input) - 1) {
            char c = (char)key;
            if (c != '/' && c != '\\') {
                fm.input[fm.input_len++] = c;
                fm.input[fm.input_len] = 0;
                dirty = 1;
            }
        }
        return;
    }
    int rows = fm_visible_rows(win);
    if (key == KEY_UP) {
        if (fm.sel > 0) fm.sel--;
    } else if (key == KEY_DOWN) {
        if (fm.sel < fm.count - 1) fm.sel++;
    } else if (key == KEY_PGUP) {
        fm.sel -= rows;
        if (fm.sel < 0) fm.sel = 0;
    } else if (key == KEY_PGDN) {
        fm.sel += rows;
        if (fm.sel >= fm.count) fm.sel = fm.count > 0 ? fm.count - 1 : -1;
    } else if (key == KEY_HOME) {
        fm.sel = fm.count > 0 ? 0 : -1;
    } else if (key == KEY_END) {
        fm.sel = fm.count > 0 ? fm.count - 1 : -1;
    } else if (key == '\n') {
        fm_open_selected(win);
        return;
    } else if (key == '\b' || key == 127) {
        fm_go_up(win);
        return;
    } else if (key == KEY_DELETE || key == 'd' || key == 'D') {
        fm_delete_selected(win);
        return;
    } else if (key == 'n' || key == 'N') {
        fm_begin_input(1);
        return;
    } else if (key == 'r' || key == 'R') {
        fm_begin_input(2);
        return;
    } else {
        return;
    }
    fm_clamp_selection(rows);
    if (fm.sel >= 0 && fm.sel < fm.count) {
        const fat_dirent_t *ent = &fm.entries[fm.sel];
        char b[128];
        ksnprintf(b, sizeof(b), "%s: %.80s (%u bytes)", ent->is_dir ? "Folder" : "File",
                  ent->name, ent->size);
        fm_set_status(b);
    }
    dirty = 1;
}

static void open_files(void) {
    int ex = find_app(APP_FILES);
    if (ex >= 0) {
        fm_refresh(&windows[ex]);
        focus_window(ex);
        return;
    }
    if (!fm.path[0]) strcpy(fm.path, "/");
    fm.input_mode = 0;
    fm.input_len = 0;
    fm.sel = 0;
    fm.scroll = 0;
    fm.last_click_row = -1;
    window_t *win = alloc_window(APP_FILES, "File Manager", 700, 480);
    if (!win) return;
    win->draw = fm_draw;
    win->on_key = fm_key;
    win->on_click = fm_click;
    fm_refresh(win);
    char b[96];
    ksnprintf(b, sizeof(b), "%s - %d items", fm.path, fm.count);
    fm_set_status(b);
    dirty = 1;
}

/* ---------------- app dispatcher & shell hooks ---------------- */
static void game_out_cb(void *ctx, char c) {
    (void)ctx;
    serial_putc(c);
}

static void launch_game(const char *prog) {
    if (sdl_win >= 0) return;
    int code = 0;
    int rc = program_run(prog, "", game_out_cb, 0, &code);
    if (rc != 0) {
        open_terminal();
        int ti = find_app(APP_TERMINAL);
        if (ti >= 0)
            sh_printf(&windows[ti].sh, "game: %s not found (error %d)\n", prog, rc);
    }
    dirty = 1;
}

static void open_app(int app) {
    switch (app) {
    case APP_TERMINAL: open_terminal(); break;
    case APP_ABOUT: open_about(); break;
    case APP_NET: open_net(); break;
    case APP_VIDEO: open_video(); break;
    case APP_EDITOR: {
        int ex = find_app(APP_EDITOR);
        if (ex >= 0) focus_window(ex);
        else open_editor("untitled.txt");
        break;
    }
    case APP_BROWSER: open_browser(""); break;
    case APP_PAINT: open_paint(); break;
    case APP_FILES: open_files(); break;
    case APP_BATTLE: launch_game("battle.bin"); break;
    case APP_SNAKE: launch_game("snake.bin"); break;
    case APP_TETRIS: launch_game("tetris.bin"); break;
    default: break;
    }
}

void gui_shell_open_app(const char *app) {
    if (!g_gui_active) return;
    if (!strcmp(app, "terminal") || !strcmp(app, "term")) open_app(APP_TERMINAL);
    else if (!strcmp(app, "about") || !strcmp(app, "system") || !strcmp(app, "sysinfo")) open_app(APP_ABOUT);
    else if (!strcmp(app, "net") || !strcmp(app, "network")) open_app(APP_NET);
    else if (!strcmp(app, "video") || !strcmp(app, "display")) open_app(APP_VIDEO);
    else if (!strcmp(app, "editor") || !strcmp(app, "edit")) open_editor("untitled.txt");
    else if (!strcmp(app, "browser") || !strcmp(app, "web")) open_browser("");
    else if (!strcmp(app, "paint") || !strcmp(app, "draw")) open_paint();
    else if (!strcmp(app, "files") || !strcmp(app, "filemanager") ||
             !strcmp(app, "file-manager") || !strcmp(app, "fm")) open_files();
    else if (!strcmp(app, "battle") || !strcmp(app, "battlecity")) launch_game("battle.bin");
    else if (!strcmp(app, "snake")) launch_game("snake.bin");
    else if (!strcmp(app, "tetris")) launch_game("tetris.bin");
}

void gui_shell_open_browser(const char *url) {
    if (!g_gui_active) return;
    open_browser(url ? url : "");
}

void gui_shell_open_editor(const char *name) {
    if (!g_gui_active) return;
    open_editor(name);
}

int gui_is_active(void) { return g_gui_active; }

void gui_mark_dirty(void) { dirty = 1; }

/* ---------------- program-controlled SDL window ---------------- */
static void sdl_mouse_push(int type, int a, int b, int c, int d) {
    int next = (sdl_mouse_qt + 1) % 32;
    if (next == sdl_mouse_qh) return;
    gfx_event_t *ev = &sdl_mouse_q[sdl_mouse_qt];
    ev->type = type;
    ev->a = a;
    ev->b = b;
    ev->c = c;
    ev->d = d;
    sdl_mouse_qt = next;
}

static int sdl_mouse_pop(gfx_event_t *ev) {
    if (sdl_mouse_qh == sdl_mouse_qt) return 0;
    *ev = sdl_mouse_q[sdl_mouse_qh];
    sdl_mouse_qh = (sdl_mouse_qh + 1) % 32;
    return 1;
}

static void sdl_process_mouse(void) {
    if (sdl_win < 0 || !windows[sdl_win].used) return;
    window_t *win = &windows[sdl_win];
    int dx, dy, btns;
    take_mouse(&dx, &dy, &btns);
    if (dx || dy) {
        cursor_x += dx;
        cursor_y += dy;
        clamp_cursor();
        dirty = 1;
    }

    int left = btns & 1;
    if (dragging == sdl_win) {
        if (left) {
            win->x = cursor_x - drag_off_x;
            win->y = cursor_y - drag_off_y;
            int sw = (int)vinfo.width, sh = (int)vinfo.height;
            if (win->x > sw - 100) win->x = sw - 100;
            if (win->x + win->w < 100) win->x = 100 - win->w;
            if (win->y < 0) win->y = 0;
            if (win->y > sh - TASKBAR_H - TITLE_H) win->y = sh - TASKBAR_H - TITLE_H;
            dirty = 1;
        } else {
            dragging = -1;
        }
    }

    int cmx = cursor_x - CX(win);
    int cmy = cursor_y - CY(win);
    if (dx || dy) sdl_mouse_push(GFX_EV_MOUSEMOTION, cmx, cmy, dx, dy);

    int pressed = btns & ~sdl_prev_buttons;
    int released = sdl_prev_buttons & ~btns;
    for (int b = 0; b < 3; b++) {
        int mask = 1 << b;
        int btn = (b == 0) ? 1 : (b == 1 ? 3 : 2); /* SDL button number */
        if (pressed & mask) {
            if (b == 0 &&
                point_in(cursor_x, cursor_y, win->x + win->w - 23, win->y + 3, 18, 18)) {
                close_window(sdl_win);
                sdl_prev_buttons = btns;
                prev_buttons = btns;
                return;
            }
            if (b == 0 && cursor_y >= win->y && cursor_y < win->y + TITLE_H &&
                point_in(cursor_x, cursor_y, win->x, win->y, win->w, TITLE_H)) {
                focus_window(sdl_win);
                dragging = sdl_win;
                drag_off_x = cursor_x - win->x;
                drag_off_y = cursor_y - win->y;
            } else if (point_in(cursor_x, cursor_y, CX(win), CY(win), CW(win), CH(win))) {
                sdl_mouse_push(GFX_EV_MOUSEBUTTONDOWN, btn, cmx, cmy, 0);
            }
        }
        if (released & mask) {
            if (sdl_win >= 0)
                sdl_mouse_push(GFX_EV_MOUSEBUTTONUP, btn, cmx, cmy, 0);
        }
    }
    sdl_prev_buttons = btns;
    prev_buttons = btns;
}

int gui_sdl_open(const char *title, int w, int h, int *out_w, int *out_h) {
    if (!g_gui_active || sdl_win >= 0) return -1;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    window_t *win = alloc_window(APP_SDL, title ? title : "SDL Window",
                                 w + 2, h + TITLE_H + 1);
    if (!win) return -1;
    int idx = (int)(win - windows);
    int cw = CW(win), ch = CH(win);
    if (cw < 1 || ch < 1) {
        close_window(idx);
        sdl_quit_pending = 0;
        return -1;
    }
    uint32_t *buf = (uint32_t *)kzalloc((size_t)cw * (size_t)ch * 4u);
    if (!buf) {
        close_window(idx);
        sdl_quit_pending = 0;
        return -1;
    }
    win->sdl_pixels = buf;
    win->sdl_w = cw;
    win->sdl_h = ch;
    win->draw = sdl_window_draw;
    sdl_win = idx;
    sdl_quit_pending = 0;
    sdl_mouse_qh = sdl_mouse_qt = 0;

    int dx, dy, bt;
    take_mouse(&dx, &dy, &bt);
    (void)dx; (void)dy;
    prev_buttons = bt;
    sdl_prev_buttons = bt;
    if (out_w) *out_w = cw;
    if (out_h) *out_h = ch;
    dirty = 1;
    return 0;
}

void gui_sdl_close(void) {
    if (sdl_win >= 0) close_window(sdl_win);
    sdl_win = -1;
    sdl_quit_pending = 0;
    sdl_mouse_qh = sdl_mouse_qt = 0;
    sdl_prev_buttons = 0;
    dragging = -1;
    dirty = 1;
}

int gui_sdl_present(const void *pixels, int w, int h) {
    if (sdl_win < 0 || !pixels) return -1;
    window_t *win = &windows[sdl_win];
    if (!win->used || win->app != APP_SDL || !win->sdl_pixels) return -1;
    int cw = w < win->sdl_w ? w : win->sdl_w;
    int ch = h < win->sdl_h ? h : win->sdl_h;
    if (cw <= 0 || ch <= 0) return 0;
    const uint32_t *src = (const uint32_t *)pixels;
    for (int row = 0; row < ch; row++)
        memcpy(win->sdl_pixels + row * win->sdl_w, src + row * w, (size_t)cw * 4u);
    dirty = 1;
    return 0;
}

int gui_sdl_poll(gfx_event_t *ev) {
    if (!ev) return -1;
    if (sdl_win >= 0) sdl_process_mouse();
    if (sdl_mouse_pop(ev)) return 1;
    int k = pop_key();
    if (k >= 0) {
        ev->type = GFX_EV_KEYDOWN;
        ev->a = k; ev->b = ev->c = ev->d = 0;
        return 1;
    }
    k = pop_key_up();
    if (k >= 0) {
        ev->type = GFX_EV_KEYUP;
        ev->a = k; ev->b = ev->c = ev->d = 0;
        return 1;
    }
    if (sdl_quit_pending) {
        sdl_quit_pending = 0;
        ev->type = GFX_EV_QUIT;
        ev->a = ev->b = ev->c = ev->d = 0;
        return 1;
    }
    return 0;
}

void gui_sdl_tick(void) {
    program_gui_tick();
}

/* ---------------- desktop ---------------- */
typedef struct {
    int app;
    const char *label;
    uint32_t color;
    char glyph;
} icon_def_t;

static const icon_def_t desktop_icons[] = {
    { APP_TERMINAL, "Terminal", 0x16A34A, '>' },
    { APP_ABOUT,    "System",   0x2563EB, 'i' },
    { APP_NET,      "Network",  0xD97706, '@' },
    { APP_VIDEO,    "Video",    0x7C3AED, 'V' },
    { APP_EDITOR,   "Editor",   0xDB2777, 'E' },
    { APP_BROWSER,  "Browser",  0x0EA5E9, 'W' },
    { APP_PAINT,    "Paint",    0xEA580C, 'P' },
    { APP_FILES,    "Files",    0x0891B2, 'F' },
    { APP_BATTLE,   "Battle",   0xDC2626, 'B' },
    { APP_SNAKE,    "Snake",    0x65A30D, 'S' },
    { APP_TETRIS,   "Tetris",   0x9333EA, 'T' },
};
#define N_ICONS ((int)ARRAY_LEN(desktop_icons))

static void icon_rect(int i, int *x, int *y, int *w, int *h) {
    int col = i / 7;
    int row = i % 7;
    *x = 12 + col * 100;
    *y = 16 + row * 74;
    *w = 88;
    *h = 72;
}

static void draw_desktop(void) {
    int w = (int)vinfo.width, h = (int)vinfo.height - TASKBAR_H;
    for (int y = 0; y < h; y++) {
        int t = y * 255 / (h > 1 ? h - 1 : 1);
        fb_fill_rect(0, y, w, 1, blend(0x0A1A33, 0x16345E, t));
    }
    /* watermark */
    const char *wm = "AnnetteOS";
    int scale = (w >= 1000) ? 4 : 3;
    int tw = fb_text_width(wm, scale), th = fb_text_height(scale);
    fb_draw_text((w - tw) / 2, h / 2 - th, wm, 0x21446F, 0x21446F, scale, 1);
    fb_draw_text((w - fb_text_width("mini operating system", 1)) / 2, h / 2 + 12,
                 "mini operating system", 0x325C8C, 0x325C8C, 1, 1);

    for (int i = 0; i < N_ICONS; i++) {
        const icon_def_t *ic = &desktop_icons[i];
        int x, y, iw, ih;
        icon_rect(i, &x, &y, &iw, &ih);
        int hover = point_in(cursor_x, cursor_y, x, y, iw, ih);
        if (hover) fb_fill_rect(x, y, iw, ih, 0x1B3B63);
        int sx = x + 22, sy = y + 2;
        fb_fill_rect(sx, sy, 44, 44, ic->color);
        fb_draw_rect(sx, sy, 44, 44, hover ? 0xFFFFFF : 0x0B1220);
        fb_draw_text(sx + 14, sy + 14, (char[]){ ic->glyph, 0 }, 0xFFFFFF, ic->color, 2, 0);
        int lw = fb_text_width(ic->label, 1);
        fb_draw_text(x + (iw - lw) / 2, y + 52, ic->label, 0xE2E8F0, hover ? 0x1B3B63 : 0x123058, 1, 1);
    }
}

static const char *cursor_bmp[19] = {
    "X           ",
    "XX          ",
    "X.X         ",
    "X..X        ",
    "X...X       ",
    "X....X      ",
    "X.....X     ",
    "X......X    ",
    "X.......X   ",
    "X........X  ",
    "X.........X ",
    "X.....XXXXXX",
    "X..X..X     ",
    "X.XX..X     ",
    "XX X..X     ",
    "X  X..X     ",
    "   X..X     ",
    "    XX      ",
    "            ",
};

static void draw_cursor(void) {
    for (int r = 0; r < 19; r++) {
        for (int c = 0; c < 12; c++) {
            char ch = cursor_bmp[r][c];
            if (ch == 'X') fb_draw_pixel(cursor_x + c, cursor_y + r, 0x000000);
            else if (ch == '.') fb_draw_pixel(cursor_x + c, cursor_y + r, 0xFFFFFF);
        }
    }
}

static void draw_taskbar(void) {
    int w = (int)vinfo.width, h = (int)vinfo.height;
    int y0 = h - TASKBAR_H;
    fb_fill_rect(0, y0, w, TASKBAR_H, 0x0F172A);
    fb_fill_rect(0, y0, w, 1, 0x1E293B);

    /* Start button */
    int hover = point_in(cursor_x, cursor_y, 6, y0 + 5, 92, 24);
    fb_fill_rect(6, y0 + 5, 92, 24, hover ? 0x3B82F6 : 0x2563EB);
    fb_draw_text(16, y0 + 13, "AnnetteOS", 0xFFFFFF, hover ? 0x3B82F6 : 0x2563EB, 1, 0);

    /* Window buttons */
    taskbar_n = 0;
    int x = 106;
    for (int i = 0; i < norder && x + 80 < w - 84; i++) {
        int wi = order[i];
        window_t *win = &windows[wi];
        if (!win->used) continue;
        int bw = fb_text_width(win->title, 1) + 20;
        if (bw > 150) bw = 150;
        if (bw < 70) bw = 70;
        taskbar_win[taskbar_n] = wi;
        taskbar_x[taskbar_n] = x;
        taskbar_w[taskbar_n] = bw;
        taskbar_n++;
        uint32_t bg = (wi == focused) ? 0x1D4ED8 : (point_in(cursor_x, cursor_y, x, y0 + 5, bw, 24) ? 0x334155 : 0x1E293B);
        fb_fill_rect(x, y0 + 5, bw, 24, bg);
        draw_text_clipped(x + 8, y0 + 13, win->title, (bw - 12) / 8, 0xE2E8F0, bg);
        x += bw + 4;
    }

    /* Clock */
    rtc_time_t t;
    rtc_read(&t);
    char clock[16];
    ksnprintf(clock, sizeof(clock), "%02d:%02d:%02d", t.hour, t.minute, t.second);
    fb_draw_text(w - 78, y0 + 13, clock, 0xE2E8F0, 0x0F172A, 1, 0);
    (void)h;
}

static void sdl_window_draw(window_t *win) {
    int cw = CW(win), ch = CH(win);
    fb_fill_rect(CX(win), CY(win), cw, ch, 0x000000);
    if (!win->sdl_pixels || win->sdl_w <= 0 || win->sdl_h <= 0) return;
    int w = win->sdl_w < cw ? win->sdl_w : cw;
    int h = win->sdl_h < ch ? win->sdl_h : ch;
    fb_blit(CX(win), CY(win), w, h, win->sdl_pixels, win->sdl_w);
}

static void draw_window(window_t *win) {
    int x = win->x, y = win->y, w = win->w, h = win->h;
    int is_focused = (focused >= 0 && &windows[focused] == win);
    fb_fill_rect(x + 5, y + 5, w, h, 0x07101F); /* shadow */
    fb_fill_rect(x, y, w, h, 0x1E293B);         /* frame */
    uint32_t title_bg = is_focused ? 0x2563EB : 0x334155;
    fb_fill_rect(x + 1, y + 1, w - 2, TITLE_H - 1, title_bg);
    if (win->draw) win->draw(win);
    draw_text_clipped(x + 8, y + 8, win->title, (w - 40) / 8, 0xFFFFFF, title_bg);

    int bx = x + w - 23, by = y + 3;
    int ch = point_in(cursor_x, cursor_y, bx, by, 18, 18);
    fb_fill_rect(bx, by, 18, 18, ch ? 0xEF4444 : 0xDC2626);
    fb_draw_text(bx + 5, by + 5, "x", 0xFFFFFF, ch ? 0xEF4444 : 0xDC2626, 1, 0);
}

static void gui_draw(void) {
    draw_desktop();
    for (int i = 0; i < norder; i++) {
        int wi = order[i];
        if (windows[wi].used) draw_window(&windows[wi]);
    }
    draw_taskbar();
    draw_cursor();
}

/* ---------------- mouse ---------------- */
static void handle_press(void) {
    int sh = (int)vinfo.height;
    int tb_y = sh - TASKBAR_H;
    if (cursor_y >= tb_y) {
        if (point_in(cursor_x, cursor_y, 6, tb_y + 5, 92, 24)) { open_terminal(); return; }
        for (int i = 0; i < taskbar_n; i++) {
            if (point_in(cursor_x, cursor_y, taskbar_x[i], tb_y + 5, taskbar_w[i], 24)) {
                focus_window(taskbar_win[i]);
                return;
            }
        }
        return;
    }
    for (int i = norder - 1; i >= 0; i--) {
        int wi = order[i];
        window_t *win = &windows[wi];
        if (!win->used || !point_in(cursor_x, cursor_y, win->x, win->y, win->w, win->h)) continue;
        if (point_in(cursor_x, cursor_y, win->x + win->w - 23, win->y + 3, 18, 18)) {
            close_window(wi);
            return;
        }
        focus_window(wi);
        if (cursor_y < win->y + TITLE_H) {
            dragging = wi;
            drag_off_x = cursor_x - win->x;
            drag_off_y = cursor_y - win->y;
            return;
        }
        int cmx = cursor_x - CX(win), cmy = cursor_y - CY(win);
        if (win->on_click)
            win->on_click(win, cmx, cmy);
        if (win->on_mouse) {
            mouse_capture = wi;
            win->on_mouse(win, cmx, cmy, 1);
            dirty = 1;
        }
        return;
    }
    for (int i = 0; i < N_ICONS; i++) {
        int ix, iy, iw, ih;
        icon_rect(i, &ix, &iy, &iw, &ih);
        if (point_in(cursor_x, cursor_y, ix, iy, iw, ih)) {
            open_app(desktop_icons[i].app);
            return;
        }
    }
}

static void clamp_cursor(void) {
    int sw = (int)vinfo.width, sh = (int)vinfo.height;
    if (cursor_x < 0) cursor_x = 0;
    if (cursor_y < 0) cursor_y = 0;
    if (cursor_x > sw - 1) cursor_x = sw - 1;
    if (cursor_y > sh - 1) cursor_y = sh - 1;
}

static void process_mouse(void) {
    int dx, dy, btns;
    take_mouse(&dx, &dy, &btns);
    if (dx || dy) {
        cursor_x += dx;
        cursor_y += dy;
        clamp_cursor();
        dirty = 1;
    }
    int left = btns & 1;
    int prev_left = prev_buttons & 1;
    int pressed = left && !prev_left;
    prev_buttons = btns;

    if (dragging >= 0 && left) {
        window_t *win = &windows[dragging];
        win->x = cursor_x - drag_off_x;
        win->y = cursor_y - drag_off_y;
        int sw = (int)vinfo.width, sh = (int)vinfo.height;
        if (win->x > sw - 100) win->x = sw - 100;
        if (win->x + win->w < 100) win->x = 100 - win->w;
        if (win->y < 0) win->y = 0;
        if (win->y > sh - TASKBAR_H - TITLE_H) win->y = sh - TASKBAR_H - TITLE_H;
        dirty = 1;
    } else if (dragging >= 0 && !left) {
        dragging = -1;
    }
    if (mouse_capture >= 0 && dragging < 0) {
        window_t *win = &windows[mouse_capture];
        if (!win->used || !win->on_mouse) {
            mouse_capture = -1;
        } else {
            int cmx = cursor_x - CX(win), cmy = cursor_y - CY(win);
            int shifted = (dx || dy);
            if (!left) {
                if (!pressed) {
                    win->on_mouse(win, cmx, cmy, 2);
                    mouse_capture = -1;
                    dirty = 1;
                }
            } else if (shifted) {
                win->on_mouse(win, cmx, cmy, 0);
                dirty = 1;
            }
        }
    }
    if (pressed) handle_press();
}

/* ---------------- program input pumping (called from syscalls) ---------------- */
void program_gui_tick(void) {
    if (dirty) {
        gui_draw();
        dirty = 0;
    }
}

int program_input_pump(int *key) {
    /* Keep the cursor responsive while a userland program waits for keys;
     * clicks are ignored until the program returns. */
    int dx, dy, btns;
    take_mouse(&dx, &dy, &btns);
    if (dx || dy) {
        cursor_x += dx;
        cursor_y += dy;
        clamp_cursor();
        dirty = 1;
    }
    prev_buttons = btns;
    int k = pop_key();
    if (k >= 0) {
        *key = k;
        return 1;
    }
    return 0;
}

static void process_key_event(int key) {
    if (g_editor_open_request) {
        g_editor_open_request = 0;
        open_editor(g_editor_open_name);
    }
    if (key == KEY_F1) { open_app(APP_ABOUT); return; }
    if (key == KEY_F2) { open_app(APP_NET); return; }
    if (key == KEY_F3) { open_app(APP_VIDEO); return; }
    if (key == KEY_F4) { open_app(APP_EDITOR); return; }
    if (focused >= 0 && windows[focused].used && windows[focused].on_key)
        windows[focused].on_key(&windows[focused], key);
}

/* ---------------- main loop ---------------- */
void gui_run(void) {
    for (int i = 0; i < MAX_WINDOWS; i++) windows[i].used = 0;
    norder = 0;
    focused = -1;
    dragging = -1;
    mouse_capture = -1;
    taskbar_n = 0;
    key_head = key_tail = 0;
    key_up_head = key_up_tail = 0;
    m_acc_dx = m_acc_dy = m_buttons = 0;
    prev_buttons = 0;
    sdl_win = -1;
    sdl_quit_pending = 0;
    sdl_mouse_qh = sdl_mouse_qt = 0;
    sdl_prev_buttons = 0;
    last_blink = -1;
    dirty = 1;
    cursor_x = (int)vinfo.width / 2;
    cursor_y = (int)vinfo.height / 2;
    g_gui_active = 1;
    keyboard_set_listener(gui_key_irq);
    keyboard_set_release_listener(gui_key_release_irq);
    mouse_set_listener(gui_mouse_irq);

    open_terminal();

    while (!g_request_gui_restart && !g_request_gui_quit) {
        int key;
        while ((key = pop_key()) >= 0) {
            process_key_event(key);
            if (g_request_gui_restart) break;
        }
        if (g_request_gui_restart) break;
        if (g_editor_open_request) {
            g_editor_open_request = 0;
            open_editor(g_editor_open_name);
        }
        process_mouse();
        if (g_request_gui_restart) break;

        int blink = (int)((timer_ms() / 500) & 1);
        if (blink != last_blink) {
            last_blink = blink;
            dirty = 1;
        }
        if (dirty) {
            gui_draw();
            dirty = 0;
        }
        if (key_head == key_tail && m_acc_dx == 0 && m_acc_dy == 0 && !dirty) {
            sti();
            hlt();
        }
    }

    keyboard_set_listener(0);
    keyboard_set_release_listener(0);
    mouse_set_listener(0);
    g_gui_active = 0;
    int dx, dy, btns;
    take_mouse(&dx, &dy, &btns);
    (void)dx; (void)dy; (void)btns;
}
