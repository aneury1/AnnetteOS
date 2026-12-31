/*
 * Low-level graphics/window syscall backend.
 *
 * In the desktop GUI, program windows are managed by gui.c.  Outside the
 * desktop (for example the framebuffer text console or --nogui mode), a
 * single direct framebuffer window is supported; if no linear framebuffer
 * exists the surface is virtual and input still works from the keyboard and
 * COM1.  This lets SDL2 programs run and be tested on a plain text console.
 */
#include "gfx.h"
#include "gui.h"
#include "video.h"
#include "drivers.h"
#include "io.h"
#include "string.h"

static int gfx_active;
static int gfx_in_gui;
static int gfx_direct;
static int gfx_w, gfx_h;
static int gfx_ox, gfx_oy;

static int pending_up_valid;
static int pending_up_key;

static volatile int dm_dx, dm_dy, dm_buttons;
static int dm_x, dm_y, dm_prev_buttons;

static gfx_event_t direct_q[32];
static int direct_qh, direct_qt;

static void direct_q_push(int type, int a, int b, int c, int d) {
    int next = (direct_qt + 1) % 32;
    if (next == direct_qh) return;
    gfx_event_t *ev = &direct_q[direct_qt];
    ev->type = type;
    ev->a = a; ev->b = b; ev->c = c; ev->d = d;
    direct_qt = next;
}

static int direct_q_pop(gfx_event_t *ev) {
    if (direct_qh == direct_qt) return 0;
    *ev = direct_q[direct_qh];
    direct_qh = (direct_qh + 1) % 32;
    return 1;
}

static void gfx_mouse_irq(int dx, int dy, int buttons) {
    dm_dx += dx;
    dm_dy += dy;
    dm_buttons = buttons;
}

static void gfx_process_direct_mouse(void) {
    if (!gfx_direct || !mouse_present()) return;
    uint32_t f = irq_save();
    int dx = dm_dx, dy = dm_dy, btns = dm_buttons;
    dm_dx = dm_dy = 0;
    irq_restore(f);

    if (dx || dy) {
        dm_x += dx;
        dm_y += dy;
        if (dm_x < 0) dm_x = 0;
        if (dm_x >= gfx_w) dm_x = gfx_w - 1;
        if (dm_y < 0) dm_y = 0;
        if (dm_y >= gfx_h) dm_y = gfx_h - 1;
        direct_q_push(GFX_EV_MOUSEMOTION, dm_x, dm_y, dx, dy);
    }
    int pressed = btns & ~dm_prev_buttons;
    int released = dm_prev_buttons & ~btns;
    for (int b = 0; b < 3; b++) {
        int mask = 1 << b;
        int btn = (b == 0) ? 1 : (b == 1 ? 3 : 2); /* left, right, middle */
        if (pressed & mask)
            direct_q_push(GFX_EV_MOUSEBUTTONDOWN, btn, dm_x, dm_y, 0);
        if (released & mask)
            direct_q_push(GFX_EV_MOUSEBUTTONUP, btn, dm_x, dm_y, 0);
    }
    dm_prev_buttons = btns;
}

int gfx_open(gfx_window_t *req) {
    if (!req || gfx_active) return -1;
    int w = req->width, h = req->height;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (w > 2048) w = 2048;
    if (h > 2048) h = 2048;

    pending_up_valid = 0;
    direct_qh = direct_qt = 0;

    if (gui_is_active()) {
        int aw = w, ah = h;
        if (gui_sdl_open(req->title ? req->title : "SDL Window", w, h, &aw, &ah) != 0)
            return -1;
        gfx_active = 1;
        gfx_in_gui = 1;
        gfx_direct = 0;
        gfx_w = aw;
        gfx_h = ah;
    } else {
        gfx_in_gui = 0;
        if (vinfo.graphics && vinfo.lfb) {
            if (w > (int)vinfo.width) w = (int)vinfo.width;
            if (h > (int)vinfo.height) h = (int)vinfo.height;
            gfx_direct = 1;
            gfx_w = w;
            gfx_h = h;
            gfx_ox = ((int)vinfo.width - w) / 2;
            gfx_oy = ((int)vinfo.height - h) / 2;
            fb_fill_rect(0, 0, (int)vinfo.width, (int)vinfo.height, 0x000000);
            dm_dx = dm_dy = dm_buttons = 0;
            dm_x = w / 2;
            dm_y = h / 2;
            dm_prev_buttons = 0;
            if (mouse_present()) mouse_set_listener(gfx_mouse_irq);
        } else {
            /* Virtual window on a VGA text console. */
            gfx_direct = 0;
            gfx_w = w;
            gfx_h = h;
        }
        gfx_active = 1;
    }
    req->width = gfx_w;
    req->height = gfx_h;
    return 1;
}

void gfx_close(int handle) {
    if (!gfx_active || handle != 1) return;
    if (gfx_in_gui) {
        gui_sdl_close();
    } else {
        if (gfx_direct && mouse_present()) mouse_set_listener(0);
        if (gfx_direct && vinfo.graphics && vinfo.lfb)
            fb_fill_rect(0, 0, (int)vinfo.width, (int)vinfo.height, 0x000000);
    }
    gfx_active = 0;
    gfx_in_gui = 0;
    gfx_direct = 0;
    pending_up_valid = 0;
    direct_qh = direct_qt = 0;
}

int gfx_present(int handle, const void *pixels) {
    if (!gfx_active || handle != 1 || !pixels) return -1;
    if (gfx_in_gui) {
        int r = gui_sdl_present(pixels, gfx_w, gfx_h);
        gui_sdl_tick();
        return r;
    }
    if (gfx_direct && vinfo.graphics && vinfo.lfb)
        fb_blit(gfx_ox, gfx_oy, gfx_w, gfx_h, (const uint32_t *)pixels, gfx_w);
    return 0;
}

int gfx_poll(int handle, gfx_event_t *ev) {
    if (!gfx_active || handle != 1 || !ev) return -1;
    if (gfx_in_gui) {
        int r = gui_sdl_poll(ev);
        gui_sdl_tick();
        return r;
    }

    gfx_process_direct_mouse();
    if (direct_q_pop(ev)) return 1;

    if (pending_up_valid) {
        ev->type = GFX_EV_KEYUP;
        ev->a = pending_up_key;
        ev->b = ev->c = ev->d = 0;
        pending_up_valid = 0;
        return 1;
    }
    int k = keyboard_getchar();
    if (k >= 0) {
        ev->type = GFX_EV_KEYDOWN;
        ev->a = k;
        ev->b = ev->c = ev->d = 0;
        return 1;
    }
    k = keyboard_get_release();
    if (k >= 0) {
        ev->type = GFX_EV_KEYUP;
        ev->a = k;
        ev->b = ev->c = ev->d = 0;
        return 1;
    }
    k = serial_read();
    if (k >= 0) {
        ev->type = GFX_EV_KEYDOWN;
        ev->a = k;
        ev->b = ev->c = ev->d = 0;
        pending_up_valid = 1;
        pending_up_key = k;
        return 1;
    }
    return 0;
}

void gfx_program_cleanup(void) {
    if (gfx_active) gfx_close(1);
    if (gui_is_active() && !gfx_active) {
        /* Also make sure a window left open by a crashing/misbehaving
         * program does not linger. */
    }
}
