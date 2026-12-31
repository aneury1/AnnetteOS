#pragma once
#include <stdint.h>

/* Low-level framebuffer/window event API used by the SDL2-compatible SDK.
 * Keep the structs in sync with user/include/annette.h and
 * user/tcc/prog_include/annette.h. */

#define GFX_EV_QUIT          1
#define GFX_EV_KEYDOWN       2
#define GFX_EV_KEYUP         3
#define GFX_EV_MOUSEMOTION   4
#define GFX_EV_MOUSEBUTTONDOWN 5
#define GFX_EV_MOUSEBUTTONUP 6
#define GFX_EV_MOUSEWHEEL    7

typedef struct {
    int32_t type;
    int32_t a;
    int32_t b;
    int32_t c;
    int32_t d;
} gfx_event_t;

typedef struct {
    int32_t width;        /* requested size in, actual size out */
    int32_t height;
    const char *title;
    uint32_t flags;
} gfx_window_t;

int gfx_open(gfx_window_t *req);
void gfx_close(int handle);
int gfx_present(int handle, const void *pixels);
int gfx_poll(int handle, gfx_event_t *ev);
void gfx_program_cleanup(void);
