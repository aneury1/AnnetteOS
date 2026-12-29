#pragma once
#include <stdint.h>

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
