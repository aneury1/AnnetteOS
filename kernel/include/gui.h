#pragma once
#include <stdint.h>
#include "gfx.h"

/* Run the desktop event loop. Returns when the shell requested a video
 * mode change or leaving the GUI. */
void gui_run(void);

/* Open desktop apps from shell commands. */
void gui_shell_open_app(const char *app);
void gui_shell_open_editor(const char *name);
void gui_shell_open_browser(const char *url);
void gui_mark_dirty(void);

/* True while the desktop event loop is active. */
int gui_is_active(void);

/* Program-controlled SDL window support (used while a userland program runs
 * inside the desktop).  Only one program window is supported at a time. */
int gui_sdl_open(const char *title, int w, int h, int *out_w, int *out_h);
void gui_sdl_close(void);
int gui_sdl_present(const void *pixels, int w, int h);
int gui_sdl_poll(gfx_event_t *ev);
void gui_sdl_tick(void);
