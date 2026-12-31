/*
 * Tetris - falling-block puzzle game for AnnetteOS.
 *
 * Controls: Left/Right or A/D move, Down/S soft drop, Up/W/X rotate clockwise,
 * Z rotates counter-clockwise, Space hard drop, P pauses, R restarts, Esc/Q quits.
 */
#include "annette.h"
#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "annette_game.h"

#define WIN_W 520
#define WIN_H 520
#define BOARD_X 24
#define BOARD_Y 20
#define CELL 24
#define BOARD_W 10
#define BOARD_H 20
#define PANEL_X 288
#define PANEL_W 208

enum { ST_PLAY = 0, ST_PAUSE, ST_OVER };
enum { P_I = 0, P_O, P_T, P_S, P_Z, P_J, P_L };

static const char *BASE_SHAPES[7][4] = {
    { "....", "####", "....", "...." }, /* I */
    { "....", ".##.", ".##.", "...." }, /* O */
    { "....", "###.", ".#..", "...." }, /* T */
    { "....", ".##.", "##..", "...." }, /* S */
    { "....", "##..", ".##.", "...." }, /* Z */
    { "....", "#...", "###.", "...." }, /* J */
    { "....", "..#.", "###.", "...." }  /* L */
};

static uint8_t shapes[7][4][16];
static const uint32_t PIECE_COLORS[8] = {
    0,
    GAME_RGB(48, 204, 224),  /* I cyan */
    GAME_RGB(244, 204, 60),  /* O yellow */
    GAME_RGB(168, 92, 232),  /* T purple */
    GAME_RGB(86, 204, 92),   /* S green */
    GAME_RGB(232, 84, 84),   /* Z red */
    GAME_RGB(70, 120, 232),  /* J blue */
    GAME_RGB(244, 148, 54)   /* L orange */
};

static SDL_Window *win;
static SDL_Surface *screen;

static uint8_t board[BOARD_H][BOARD_W];
static int cur_type, cur_rot, cur_x, cur_y;
static int next_type;
static int bag[7];
static int bag_pos = 7;

static int score, lines, level, best;
static int state;
static int gravity_interval;
static int drop_timer;
static int slide_dir;
static int slide_timer;
static int down_held;
static unsigned char key_held[SDL_NUM_SCANCODES];
static int quit_requested;
static int redraw;

static uint32_t shade_color(uint32_t c, int pct) {
    int r = (int)((c >> 16) & 255) * pct / 100;
    int g = (int)((c >> 8) & 255) * pct / 100;
    int b = (int)(c & 255) * pct / 100;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return GAME_RGB(r, g, b);
}

static uint32_t lighten_color(uint32_t c, int pct) {
    int r = (int)((c >> 16) & 255);
    int g = (int)((c >> 8) & 255);
    int b = (int)(c & 255);
    r += (255 - r) * pct / 100;
    g += (255 - g) * pct / 100;
    b += (255 - b) * pct / 100;
    return GAME_RGB(r, g, b);
}

static void init_shapes(void) {
    for (int t = 0; t < 7; t++) {
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 4; c++)
                shapes[t][0][r * 4 + c] = (BASE_SHAPES[t][r][c] == '#') ? 1 : 0;
        for (int rot = 1; rot < 4; rot++) {
            for (int r = 0; r < 4; r++)
                for (int c = 0; c < 4; c++)
                    shapes[t][rot][r * 4 + c] = shapes[t][rot - 1][(3 - c) * 4 + r];
        }
    }
}

static int shape_at(int type, int rot, int r, int c) {
    return shapes[type][rot][r * 4 + c];
}

static void fill_bag(void) {
    for (int i = 0; i < 7; i++) bag[i] = i;
    for (int i = 6; i > 0; i--) {
        int j = rand() % (i + 1);
        int t = bag[i]; bag[i] = bag[j]; bag[j] = t;
    }
    bag_pos = 0;
}

static int next_from_bag(void) {
    if (bag_pos >= 7) fill_bag();
    return bag[bag_pos++];
}

static int collides(int type, int rot, int x, int y) {
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            if (!shape_at(type, rot, r, c)) continue;
            int bx = x + c, by = y + r;
            if (bx < 0 || bx >= BOARD_W || by >= BOARD_H) return 1;
            if (by >= 0 && board[by][bx]) return 1;
        }
    }
    return 0;
}

static void add_score(int n) {
    score += n;
    if (score > best) best = score;
}

static int move_down_once(void) {
    if (collides(cur_type, cur_rot, cur_x, cur_y + 1)) return 0;
    cur_y++;
    return 1;
}

static int try_shift(int d) {
    if (d == 0) return 0;
    if (collides(cur_type, cur_rot, cur_x + d, cur_y)) return 0;
    cur_x += d;
    return 1;
}

static void rotate_piece(int d) {
    int nr = (cur_rot + d + 4) % 4;
    static const int kicks_x[8] = { 0, -1, 1, -2, 2, 0, -1, 1 };
    static const int kicks_y[8] = { 0, 0, 0, 0, 0, -1, -1, -1 };
    for (int i = 0; i < 8; i++) {
        int nx = cur_x + kicks_x[i];
        int ny = cur_y + kicks_y[i];
        if (!collides(cur_type, nr, nx, ny)) {
            cur_rot = nr;
            cur_x = nx;
            cur_y = ny;
            redraw = 1;
            return;
        }
    }
}

static void spawn_piece(void) {
    cur_type = next_type;
    next_type = next_from_bag();
    cur_rot = 0;
    cur_x = 3;
    cur_y = -1;
    drop_timer = 0;
    if (collides(cur_type, cur_rot, cur_x, cur_y)) {
        state = ST_OVER;
        if (score > best) best = score;
    }
    redraw = 1;
}

static void clear_lines(void) {
    int cleared = 0;
    for (int y = BOARD_H - 1; y >= 0; y--) {
        int full = 1;
        for (int x = 0; x < BOARD_W; x++) {
            if (!board[y][x]) { full = 0; break; }
        }
        if (!full) continue;
        cleared++;
        for (int yy = y; yy > 0; yy--)
            memcpy(board[yy], board[yy - 1], BOARD_W);
        memset(board[0], 0, BOARD_W);
        y++; /* re-check the row that shifted down into place */
    }
    if (cleared > 0) {
        static const int points[5] = { 0, 100, 300, 500, 800 };
        if (cleared > 4) cleared = 4;
        add_score(points[cleared] * level);
        lines += cleared;
        level = 1 + lines / 10;
        gravity_interval = 800 - (level - 1) * 65;
        if (gravity_interval < 90) gravity_interval = 90;
        redraw = 1;
    }
}

static void lock_piece(void) {
    int top_out = 0;
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            if (!shape_at(cur_type, cur_rot, r, c)) continue;
            int bx = cur_x + c, by = cur_y + r;
            if (by < 0) { top_out = 1; continue; }
            if (by < BOARD_H && bx >= 0 && bx < BOARD_W)
                board[by][bx] = (uint8_t)(cur_type + 1);
        }
    }
    clear_lines();
    if (score > best) best = score;
    if (top_out) {
        state = ST_OVER;
    } else {
        spawn_piece();
    }
    redraw = 1;
}

static void hard_drop(void) {
    while (move_down_once()) add_score(2);
    lock_piece();
}

static void reset_game(void) {
    memset(board, 0, sizeof(board));
    score = 0;
    lines = 0;
    level = 1;
    gravity_interval = 800;
    drop_timer = 0;
    slide_dir = 0;
    slide_timer = 0;
    down_held = 0;
    state = ST_PLAY;
    bag_pos = 7;
    next_type = next_from_bag();
    spawn_piece();
    redraw = 1;
}

static void refresh_down_held(void) {
    down_held = key_held[SDL_SCANCODE_DOWN] || key_held[SDL_SCANCODE_S];
}

static void refresh_slide(Uint32 now) {
    int l = key_held[SDL_SCANCODE_LEFT] || key_held[SDL_SCANCODE_A];
    int r = key_held[SDL_SCANCODE_RIGHT] || key_held[SDL_SCANCODE_D];
    int nd = slide_dir;
    if (l && r) nd = slide_dir;
    else if (l) nd = -1;
    else if (r) nd = 1;
    else nd = 0;
    if (nd != slide_dir) {
        slide_dir = nd;
        if (slide_dir) slide_timer = now + 150;
    }
}

static void press_left(Uint32 now) {
    if (state != ST_PLAY) return;
    slide_dir = -1;
    slide_timer = now + 170;
    if (try_shift(-1)) redraw = 1;
}

static void press_right(Uint32 now) {
    if (state != ST_PLAY) return;
    slide_dir = 1;
    slide_timer = now + 170;
    if (try_shift(1)) redraw = 1;
}

static void handle_events(void) {
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) {
            quit_requested = 1;
        } else if (ev.type == SDL_KEYDOWN) {
            int sc = ev.key.keysym.scancode;
            if (sc >= 0 && sc < SDL_NUM_SCANCODES) {
                if (key_held[sc]) continue;
                key_held[sc] = 1;
            }
            int k = ev.key.keysym.sym;
            Uint32 now = SDL_GetTicks();
            if (k == SDLK_ESCAPE || k == SDLK_q) {
                quit_requested = 1;
            } else if (k == SDLK_r) {
                reset_game();
            } else if (k == SDLK_RETURN && state == ST_OVER) {
                reset_game();
            } else if (k == SDLK_p) {
                if (state == ST_PLAY) {
                    state = ST_PAUSE;
                    slide_dir = 0;
                    redraw = 1;
                } else if (state == ST_PAUSE) {
                    state = ST_PLAY;
                    drop_timer = 0;
                    refresh_slide(now);
                    redraw = 1;
                }
            } else if (state == ST_PLAY) {
                if (k == SDLK_LEFT || k == SDLK_a) {
                    press_left(now);
                } else if (k == SDLK_RIGHT || k == SDLK_d) {
                    press_right(now);
                } else if (k == SDLK_DOWN || k == SDLK_s) {
                    down_held = 1;
                    drop_timer = 0;
                    if (move_down_once()) { add_score(1); redraw = 1; }
                } else if (k == SDLK_UP || k == SDLK_w || k == SDLK_x) {
                    rotate_piece(1);
                } else if (k == SDLK_z) {
                    rotate_piece(-1);
                } else if (k == SDLK_SPACE) {
                    hard_drop();
                }
            }
        } else if (ev.type == SDL_KEYUP) {
            int sc = ev.key.keysym.scancode;
            if (sc >= 0 && sc < SDL_NUM_SCANCODES) key_held[sc] = 0;
            Uint32 now = SDL_GetTicks();
            if (sc == SDL_SCANCODE_LEFT || sc == SDL_SCANCODE_A ||
                sc == SDL_SCANCODE_RIGHT || sc == SDL_SCANCODE_D) {
                refresh_slide(now);
            }
            if (sc == SDL_SCANCODE_DOWN || sc == SDL_SCANCODE_S)
                refresh_down_held();
        }
    }
}

static void game_update(Uint32 now, int dt) {
    if (state != ST_PLAY) return;
    if (slide_dir != 0 && (int)(now - slide_timer) >= 0) {
        if (try_shift(slide_dir)) redraw = 1;
        slide_timer = now + 55;
    }
    drop_timer += dt;
    int interval = down_held ? 45 : gravity_interval;
    if (drop_timer >= interval) {
        drop_timer = 0;
        if (move_down_once()) {
            if (down_held) add_score(1);
            redraw = 1;
        } else {
            lock_piece();
        }
    }
}

/* ------------------------------------------------------------------ */
/* rendering                                                          */

static void draw_block(int x, int y, int size, int color_idx) {
    uint32_t base = PIECE_COLORS[color_idx];
    uint32_t light = lighten_color(base, 58);
    uint32_t dark = shade_color(base, 52);
    game_fill(screen, x, y, size, size, dark);
    game_fill(screen, x + 1, y + 1, size - 2, size - 2, base);
    game_fill(screen, x + 1, y + 1, size - 2, 2, light);
    game_fill(screen, x + 1, y + 1, 2, size - 2, light);
    game_fill(screen, x + 1, y + size - 3, size - 2, 2, dark);
    game_fill(screen, x + size - 3, y + 1, 2, size - 2, dark);
    if (size >= 20)
        game_fill(screen, x + 5, y + 5, size - 14, 2, light);
}

static void draw_ghost(int x, int y, int size, int color_idx) {
    uint32_t base = PIECE_COLORS[color_idx];
    uint32_t edge = shade_color(base, 62);
    game_fill(screen, x + 2, y + 2, size - 4, size - 4, GAME_RGB(12, 18, 30));
    game_rect(screen, x + 2, y + 2, size - 4, size - 4, edge);
}

static void draw_board_area(void) {
    int bw = BOARD_W * CELL, bh = BOARD_H * CELL;
    game_fill(screen, 0, 0, WIN_W, WIN_H, GAME_RGB(7, 10, 20));
    game_fill(screen, BOARD_X - 3, BOARD_Y - 3, bw + 6, bh + 6, GAME_RGB(52, 70, 104));
    game_fill(screen, BOARD_X - 1, BOARD_Y - 1, bw + 2, bh + 2, GAME_RGB(16, 24, 40));
    game_fill(screen, BOARD_X, BOARD_Y, bw, bh, GAME_RGB(9, 13, 24));

    for (int x = 0; x <= BOARD_W; x++)
        game_fill(screen, BOARD_X + x * CELL, BOARD_Y, 1, bh, GAME_RGB(20, 28, 44));
    for (int y = 0; y <= BOARD_H; y++)
        game_fill(screen, BOARD_X, BOARD_Y + y * CELL, bw, 1, GAME_RGB(20, 28, 44));

    for (int y = 0; y < BOARD_H; y++) {
        for (int x = 0; x < BOARD_W; x++) {
            if (board[y][x])
                draw_block(BOARD_X + x * CELL, BOARD_Y + y * CELL, CELL, board[y][x]);
        }
    }

    if (state != ST_OVER) {
        int gy = cur_y;
        while (!collides(cur_type, cur_rot, cur_x, gy + 1)) gy++;
        if (gy > cur_y) {
            for (int r = 0; r < 4; r++) {
                for (int c = 0; c < 4; c++) {
                    if (!shape_at(cur_type, cur_rot, r, c)) continue;
                    int by = gy + r;
                    if (by < 0) continue;
                    draw_ghost(BOARD_X + (cur_x + c) * CELL, BOARD_Y + by * CELL,
                               CELL, cur_type + 1);
                }
            }
        }
        for (int r = 0; r < 4; r++) {
            for (int c = 0; c < 4; c++) {
                if (!shape_at(cur_type, cur_rot, r, c)) continue;
                int by = cur_y + r;
                if (by < 0) continue;
                draw_block(BOARD_X + (cur_x + c) * CELL, BOARD_Y + by * CELL,
                           CELL, cur_type + 1);
            }
        }
    }
}

static void draw_preview(int box_x, int box_y, int box_w, int box_h, int type) {
    game_fill(screen, box_x, box_y, box_w, box_h, GAME_RGB(8, 12, 22));
    game_rect(screen, box_x, box_y, box_w, box_h, GAME_RGB(52, 74, 112));
    game_rect(screen, box_x + 2, box_y + 2, box_w - 4, box_h - 4, GAME_RGB(24, 36, 58));

    int minr = 4, maxr = -1, minc = 4, maxc = -1;
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            if (!shape_at(type, 0, r, c)) continue;
            if (r < minr) minr = r;
            if (r > maxr) maxr = r;
            if (c < minc) minc = c;
            if (c > maxc) maxc = c;
        }
    }
    if (maxr < 0) return;
    int cell = 20;
    int pw = (maxc - minc + 1) * cell;
    int ph = (maxr - minr + 1) * cell;
    int ox = box_x + (box_w - pw) / 2 - minc * cell;
    int oy = box_y + (box_h - ph) / 2 - minr * cell;
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            if (!shape_at(type, 0, r, c)) continue;
            draw_block(ox + c * cell, oy + r * cell, cell, type + 1);
        }
    }
}

static void draw_panel(void) {
    int x = PANEL_X + 16;
    int pw = PANEL_W - 32;
    game_fill(screen, PANEL_X, BOARD_Y, PANEL_W, BOARD_H * CELL, GAME_RGB(12, 18, 32));
    game_rect(screen, PANEL_X, BOARD_Y, PANEL_W, BOARD_H * CELL, GAME_RGB(46, 66, 100));

    const char *logo = "TETRIS";
    const int logo_colors[6] = { P_I, P_O, P_T, P_S, P_L, P_Z };
    for (int i = 0; i < 6; i++)
        game_char(screen, x + i * 14, BOARD_Y + 12, logo[i],
                  PIECE_COLORS[logo_colors[i] + 1], 2);

    char buf[32];
    Uint32 label = GAME_RGB(132, 158, 190);
    Uint32 white = GAME_RGB(244, 248, 255);
    Uint32 gold = GAME_RGB(255, 224, 104);
    Uint32 cyan = GAME_RGB(124, 224, 255);

    game_text(screen, x, BOARD_Y + 40, "SCORE", label, 1);
    snprintf(buf, sizeof(buf), "%d", score);
    game_text(screen, x, BOARD_Y + 52, buf, gold, 2);

    game_text(screen, x, BOARD_Y + 78, "LINES", label, 1);
    snprintf(buf, sizeof(buf), "%d", lines);
    game_text(screen, x, BOARD_Y + 90, buf, white, 2);

    game_text(screen, x, BOARD_Y + 116, "LEVEL", label, 1);
    snprintf(buf, sizeof(buf), "%d", level);
    game_text(screen, x, BOARD_Y + 128, buf, cyan, 2);

    game_text(screen, x, BOARD_Y + 154, "BEST", label, 1);
    snprintf(buf, sizeof(buf), "%d", best);
    game_text(screen, x, BOARD_Y + 166, buf, GAME_RGB(176, 238, 186), 2);

    game_text(screen, x, BOARD_Y + 196, "NEXT", label, 1);
    draw_preview(PANEL_X + (PANEL_W - 112) / 2, BOARD_Y + 210, 112, 92, next_type);

    int cy = BOARD_Y + 316;
    game_text(screen, x, cy, "ARROWS  MOVE", GAME_RGB(188, 206, 230), 1);
    game_text(screen, x, cy + 14, "UP/X  ROTATE", GAME_RGB(188, 206, 230), 1);
    game_text(screen, x, cy + 28, "Z  ROTATE CCW", GAME_RGB(188, 206, 230), 1);
    game_text(screen, x, cy + 42, "SPACE  DROP", GAME_RGB(188, 206, 230), 1);
    game_text(screen, x, cy + 56, "P PAUSE  R RESET", GAME_RGB(188, 206, 230), 1);
    game_text(screen, x, cy + 70, "ESC QUIT", GAME_RGB(140, 166, 194), 1);

    game_fill(screen, x, cy + 90, pw, 1, GAME_RGB(36, 54, 84));
    game_text(screen, x, cy + 102, "1:100 2:300", GAME_RGB(100, 126, 158), 1);
    game_text(screen, x, cy + 114, "3:500 4:800", GAME_RGB(100, 126, 158), 1);
}

static void draw_overlay_box(int x, int y, int w, int h) {
    game_fill(screen, x, y, w, h, GAME_RGB(8, 14, 26));
    game_rect(screen, x, y, w, h, GAME_RGB(120, 210, 255));
    game_rect(screen, x + 3, y + 3, w - 6, h - 6, GAME_RGB(36, 72, 108));
}

static void draw_overlays(void) {
    int bw = BOARD_W * CELL, bh = BOARD_H * CELL;
    char buf[48];
    if (state == ST_PAUSE) {
        int w = 204, h = 122;
        int x = BOARD_X + (bw - w) / 2, y = BOARD_Y + (bh - h) / 2;
        draw_overlay_box(x, y, w, h);
        game_text_center(screen, x, y + 16, w, "PAUSED", GAME_RGB(255, 232, 120), 2);
        game_text_center(screen, x, y + 48, w, "P TO RESUME", GAME_RGB(188, 216, 242), 1);
        game_text_center(screen, x, y + 64, w, "R TO RESTART", GAME_RGB(188, 216, 242), 1);
        game_text_center(screen, x, y + 80, w, "ESC TO QUIT", GAME_RGB(144, 170, 196), 1);
    } else if (state == ST_OVER) {
        int w = 218, h = 154;
        int x = BOARD_X + (bw - w) / 2, y = BOARD_Y + (bh - h) / 2;
        draw_overlay_box(x, y, w, h);
        game_text_center(screen, x, y + 14, w, "GAME OVER", GAME_RGB(255, 100, 100), 2);
        snprintf(buf, sizeof(buf), "SCORE %d", score);
        game_text_center(screen, x, y + 46, w, buf, GAME_RGB(255, 232, 120), 2);
        snprintf(buf, sizeof(buf), "BEST %d", best);
        game_text_center(screen, x, y + 68, w, buf, GAME_RGB(124, 224, 255), 2);
        snprintf(buf, sizeof(buf), "LINES %d  LEVEL %d", lines, level);
        game_text_center(screen, x, y + 100, w, buf, GAME_RGB(190, 212, 236), 1);
        game_text_center(screen, x, y + 116, w, "R OR ENTER - RESTART", GAME_RGB(190, 212, 236), 1);
        game_text_center(screen, x, y + 132, w, "ESC - QUIT", GAME_RGB(146, 170, 198), 1);
    }
}

static void render_game(void) {
    draw_board_area();
    draw_panel();
    draw_overlays();
    SDL_UpdateWindowSurface(win);
}

int main(const char *args) {
    (void)args;
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        printf("tetris: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    win = SDL_CreateWindow("Tetris", 0, 0, WIN_W, WIN_H, SDL_WINDOW_SHOWN);
    if (!win) {
        printf("tetris: SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    screen = SDL_GetWindowSurface(win);
    if (!screen) {
        printf("tetris: no window surface\n");
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }
    init_shapes();
    srand(SDL_GetTicks() | 1u);
    best = 0;
    reset_game();

    Uint32 last = SDL_GetTicks();
    while (!quit_requested) {
        handle_events();
        Uint32 now = SDL_GetTicks();
        int dt = (int)(now - last);
        last = now;
        if (dt > 120) dt = 120;
        if (dt < 0) dt = 0;
        game_update(now, dt);
        if (redraw) {
            render_game();
            redraw = 0;
        }
        SDL_Delay(4);
    }

    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
