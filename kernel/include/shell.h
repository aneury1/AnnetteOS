#pragma once
#include <stddef.h>
#include "fat.h"

typedef void (*sh_out_fn)(void *ctx, char c);

#define SHELL_LINE_MAX 256
#define SHELL_HISTORY  8

typedef struct shell_session {
    sh_out_fn out;
    void *ctx;
    char line[SHELL_LINE_MAX];
    int line_len;
    int hist_count;
    int hist_pos;
    char history[SHELL_HISTORY][SHELL_LINE_MAX];
    char cwd[FAT_PATH_MAX];
    int running_program;
} shell_session_t;

void shell_init(shell_session_t *sh, sh_out_fn out, void *ctx);
void shell_feed(shell_session_t *sh, int key);
void shell_run_line(shell_session_t *sh, const char *line);
void sh_printf(shell_session_t *sh, const char *fmt, ...);
void shell_print_prompt(shell_session_t *sh);

/* Requests consumed by the kernel main loop. */
extern volatile int g_request_gui;
extern volatile int g_request_gui_restart;
extern volatile int g_request_gui_quit;
extern volatile int g_request_text_mode;
extern volatile int g_pending_mode_w;
extern volatile int g_pending_mode_h;
extern volatile int g_pending_mode_bpp;
extern volatile int g_editor_open_request;
extern char g_editor_open_name[64];
