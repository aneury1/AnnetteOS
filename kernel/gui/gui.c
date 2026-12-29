/*
 * AnnetteOS desktop GUI: framebuffer window manager with a software mouse
 * cursor, draggable windows, desktop icons, taskbar and built-in apps
 * (Terminal, System, Network, Video, Editor).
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

#define TITLE_H    24
#define TASKBAR_H  34
#define MAX_WINDOWS 8
#define TERM_COLS  100
#define TERM_ROWS  64
#define EDIT_BUF_SIZE 8192

enum { APP_TERMINAL = 0, APP_ABOUT, APP_NET, APP_VIDEO, APP_EDITOR, APP_BROWSER };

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
    /* network app */
    char net_msg[384];
    void (*draw)(window_t *);
    void (*on_key)(window_t *, int);
    void (*on_click)(window_t *, int mx, int my);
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
static int drag_off_x, drag_off_y;
static int cursor_x, cursor_y;
static volatile int dirty = 1;
volatile int g_gui_active;

/* ---------------- event queues filled from IRQs ---------------- */
#define KEY_RING 64
static volatile int key_ring[KEY_RING];
static volatile int key_head, key_tail;
static volatile int m_acc_dx, m_acc_dy, m_buttons;
static int prev_buttons;
static int last_blink = -1;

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

static void gui_key_irq(int key) {
    int next = (key_head + 1) % KEY_RING;
    if (next != key_tail) {
        key_ring[key_head] = key;
        key_head = next;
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
    windows[idx].used = 0;
    int pos = -1;
    for (int i = 0; i < norder; i++) if (order[i] == idx) { pos = i; break; }
    if (pos >= 0) {
        for (int i = pos; i < norder - 1; i++) order[i] = order[i + 1];
        norder--;
    }
    if (dragging == idx) dragging = -1;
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

static void editor_key(window_t *win, int key) {
    if (key == 19) { /* Ctrl+S */
        int rc = ramfs_write(win->edit_name, win->edit_text, (uint32_t)win->edit_len);
        if (rc == 0)
            ksnprintf(win->edit_status, sizeof(win->edit_status), "Saved %d bytes to ramfs:%s", win->edit_len, win->edit_name);
        else
            ksnprintf(win->edit_status, sizeof(win->edit_status), "Save failed (%d)", rc);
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

/* ---------------- app dispatcher & shell hooks ---------------- */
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
};
#define N_ICONS ((int)ARRAY_LEN(desktop_icons))

static void icon_rect(int i, int *x, int *y, int *w, int *h) {
    *x = 12;
    *y = 16 + i * 80;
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
        if (win->on_click)
            win->on_click(win, cursor_x - CX(win), cursor_y - CY(win));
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
    taskbar_n = 0;
    key_head = key_tail = 0;
    m_acc_dx = m_acc_dy = m_buttons = 0;
    prev_buttons = 0;
    last_blink = -1;
    dirty = 1;
    cursor_x = (int)vinfo.width / 2;
    cursor_y = (int)vinfo.height / 2;
    g_gui_active = 1;
    keyboard_set_listener(gui_key_irq);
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
    mouse_set_listener(0);
    g_gui_active = 0;
    int dx, dy, btns;
    take_mouse(&dx, &dy, &btns);
    (void)dx; (void)dy; (void)btns;
}
