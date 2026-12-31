/*
 * Snake - a classic arcade game for AnnetteOS.
 *
 * Eat the apples to grow, but don't bite yourself or hit the walls.
 * Controls: Arrow keys or WASD turn, P pauses, R restarts, Esc/Q quits,
 * Enter or R starts a new game after game over.
 */
#include "annette.h"
#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "annette_game.h"

#define WIN_W 640
#define WIN_H 480
#define GRID_W 24
#define GRID_H 18
#define CELL 24
#define BOARD_X 32
#define BOARD_Y 40
#define MAX_SNAKE (GRID_W * GRID_H)

enum { DIR_UP = 0, DIR_RIGHT, DIR_DOWN, DIR_LEFT };
enum { ST_PLAY = 0, ST_PAUSE, ST_OVER, ST_WIN };

static SDL_Window *win;
static SDL_Surface *screen;

static int snake_x[MAX_SNAKE];
static int snake_y[MAX_SNAKE];
static int snake_len;
static int dir;
static int queue_dir[4];
static int queue_head, queue_tail, queue_count;

static int food_x, food_y;
static int score, best;
static int state;
static int move_interval;
static Uint32 last_move;
static int quit_requested;
static int redraw;

static unsigned char key_held[SDL_NUM_SCANCODES];

static const int dx[4] = { 0, 1, 0, -1 };
static const int dy[4] = { -1, 0, 1, 0 };

static int snake_has(int x, int y) {
    for (int i = 0; i < snake_len; i++)
        if (snake_x[i] == x && snake_y[i] == y) return 1;
    return 0;
}

static void update_interval(void) {
    int iv = 150 - (snake_len - 3) * 5;
    if (iv < 65) iv = 65;
    move_interval = iv;
}

static void spawn_food(void) {
    int cells = GRID_W * GRID_H;
    if (snake_len >= cells) {
        state = ST_WIN;
        if (score > best) best = score;
        return;
    }
    for (int tries = 0; tries < 2000; tries++) {
        int x = rand() % GRID_W;
        int y = rand() % GRID_H;
        if (!snake_has(x, y)) {
            food_x = x;
            food_y = y;
            return;
        }
    }
    for (int y = 0; y < GRID_H; y++) {
        for (int x = 0; x < GRID_W; x++) {
            if (!snake_has(x, y)) {
                food_x = x;
                food_y = y;
                return;
            }
        }
    }
}

static void reset_game(void) {
    snake_len = 3;
    dir = DIR_RIGHT;
    queue_head = queue_tail = queue_count = 0;
    snake_x[0] = 12; snake_y[0] = 9;
    snake_x[1] = 11; snake_y[1] = 9;
    snake_x[2] = 10; snake_y[2] = 9;
    score = 0;
    state = ST_PLAY;
    update_interval();
    spawn_food();
    last_move = SDL_GetTicks();
    redraw = 1;
}

static int last_queued_dir(void) {
    if (queue_count == 0) return dir;
    int idx = (queue_tail + 3) % 4;
    return queue_dir[idx];
}

static void queue_turn(int d) {
    if (d < 0 || d > 3) return;
    int prev = last_queued_dir();
    if (d == prev) return;
    if (((d + 2) & 3) == prev) return;
    if (queue_count >= 4) return;
    queue_dir[queue_tail] = d;
    queue_tail = (queue_tail + 1) % 4;
    queue_count++;
}

static void game_over(void) {
    state = ST_OVER;
    if (score > best) best = score;
    redraw = 1;
}

static void step_snake(void) {
    if (state != ST_PLAY) return;
    if (queue_count > 0) {
        int d = queue_dir[queue_head];
        queue_head = (queue_head + 1) % 4;
        queue_count--;
        if (((d + 2) & 3) != dir) dir = d;
    }
    int nx = snake_x[0] + dx[dir];
    int ny = snake_y[0] + dy[dir];
    if (nx < 0 || ny < 0 || nx >= GRID_W || ny >= GRID_H) {
        game_over();
        return;
    }
    int eat = (nx == food_x && ny == food_y);
    int check = eat ? snake_len : snake_len - 1;
    for (int i = 0; i < check; i++) {
        if (snake_x[i] == nx && snake_y[i] == ny) {
            game_over();
            return;
        }
    }
    if (eat) {
        for (int i = snake_len; i >= 1; i--) {
            snake_x[i] = snake_x[i - 1];
            snake_y[i] = snake_y[i - 1];
        }
        snake_len++;
        snake_x[0] = nx;
        snake_y[0] = ny;
        score += 10;
        if (score > best) best = score;
        update_interval();
        spawn_food();
    } else {
        for (int i = snake_len - 1; i >= 1; i--) {
            snake_x[i] = snake_x[i - 1];
            snake_y[i] = snake_y[i - 1];
        }
        snake_x[0] = nx;
        snake_y[0] = ny;
    }
    redraw = 1;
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
            if (k == SDLK_ESCAPE || k == SDLK_q) {
                quit_requested = 1;
            } else if (k == SDLK_r) {
                reset_game();
            } else if (k == SDLK_RETURN && (state == ST_OVER || state == ST_WIN)) {
                reset_game();
            } else if (k == SDLK_p) {
                if (state == ST_PLAY) { state = ST_PAUSE; redraw = 1; }
                else if (state == ST_PAUSE) { state = ST_PLAY; last_move = SDL_GetTicks(); redraw = 1; }
            } else if (k == SDLK_UP || k == SDLK_w) {
                queue_turn(DIR_UP);
            } else if (k == SDLK_RIGHT || k == SDLK_d) {
                queue_turn(DIR_RIGHT);
            } else if (k == SDLK_DOWN || k == SDLK_s) {
                queue_turn(DIR_DOWN);
            } else if (k == SDLK_LEFT || k == SDLK_a) {
                queue_turn(DIR_LEFT);
            }
        } else if (ev.type == SDL_KEYUP) {
            int sc = ev.key.keysym.scancode;
            if (sc >= 0 && sc < SDL_NUM_SCANCODES) key_held[sc] = 0;
        }
    }
}

/* ------------------------------------------------------------------ */
/* rendering                                                          */

static void draw_round_block(int x, int y, int pad, Uint32 base, Uint32 hi, Uint32 lo) {
    int px = x + pad, py = y + pad;
    int w = CELL - pad * 2;
    game_fill(screen, px + 2, py, w - 4, w, base);
    game_fill(screen, px, py + 2, w, w - 4, base);
    game_fill(screen, px + 3, py + 2, w - 6, 2, hi);
    game_fill(screen, px + 3, py + w - 4, w - 6, 2, lo);
    game_fill(screen, px + 2, py + 3, 2, w - 6, hi);
    game_fill(screen, px + w - 4, py + 3, 2, w - 6, lo);
}

static void draw_food(int x, int y) {
    int bx = x + 5, by = y + 5;
    Uint32 red = GAME_RGB(236, 76, 72);
    Uint32 dark = GAME_RGB(164, 42, 48);
    Uint32 hi = GAME_RGB(255, 156, 140);
    game_fill(screen, bx + 2, by, 10, 14, red);
    game_fill(screen, bx, by + 2, 14, 10, red);
    game_fill(screen, bx + 2, by + 10, 10, 3, dark);
    game_fill(screen, bx + 3, by + 3, 4, 4, hi);
    game_fill(screen, bx + 7, by - 4, 2, 5, GAME_RGB(116, 88, 44));
    game_fill(screen, bx + 9, by - 4, 6, 3, GAME_RGB(74, 184, 86));
    game_fill(screen, bx + 10, by - 5, 4, 2, GAME_RGB(118, 226, 112));
}

static void draw_eyes(int hx, int hy, int d) {
    Uint32 white = GAME_RGB(250, 255, 250);
    Uint32 dark = GAME_RGB(12, 30, 18);
    int ex[2], ey[2];
    if (d == DIR_UP) {
        ex[0] = hx + 5; ey[0] = hy + 4;
        ex[1] = hx + 14; ey[1] = hy + 4;
    } else if (d == DIR_DOWN) {
        ex[0] = hx + 5; ey[0] = hy + 15;
        ex[1] = hx + 14; ey[1] = hy + 15;
    } else if (d == DIR_LEFT) {
        ex[0] = hx + 4; ey[0] = hy + 6;
        ex[1] = hx + 4; ey[1] = hy + 14;
    } else {
        ex[0] = hx + 15; ey[0] = hy + 6;
        ex[1] = hx + 15; ey[1] = hy + 14;
    }
    for (int i = 0; i < 2; i++) {
        game_fill(screen, ex[i], ey[i], 4, 4, white);
        int px = ex[i] + 1, py = ey[i] + 1;
        if (d == DIR_UP) py = ey[i];
        else if (d == DIR_DOWN) py = ey[i] + 2;
        else if (d == DIR_LEFT) px = ex[i];
        else px = ex[i] + 2;
        game_fill(screen, px, py, 2, 2, dark);
    }
}

static void draw_hud(void) {
    game_fill(screen, 0, 0, WIN_W, BOARD_Y, GAME_RGB(8, 14, 24));
    game_fill(screen, 0, BOARD_Y - 1, WIN_W, 1, GAME_RGB(30, 58, 78));

    game_text(screen, 16, 12, "SNAKE", GAME_RGB(112, 238, 132), 2);

    char buf[32];
    game_text(screen, 166, 6, "SCORE", GAME_RGB(132, 158, 188), 1);
    snprintf(buf, sizeof(buf), "%d", score);
    game_text(screen, 166, 16, buf, GAME_RGB(255, 226, 104), 2);

    game_text(screen, 304, 6, "BEST", GAME_RGB(132, 158, 188), 1);
    snprintf(buf, sizeof(buf), "%d", best);
    game_text(screen, 304, 16, buf, GAME_RGB(124, 220, 255), 2);

    game_text(screen, 442, 6, "LENGTH", GAME_RGB(132, 158, 188), 1);
    snprintf(buf, sizeof(buf), "%d", snake_len);
    game_text(screen, 442, 16, buf, GAME_RGB(236, 242, 250), 2);

    game_text(screen, 566, 10, "P PAUSE", GAME_RGB(110, 134, 160), 1);
    game_text(screen, 566, 22, "R RESET", GAME_RGB(110, 134, 160), 1);
}

static void draw_board(void) {
    int bw = GRID_W * CELL, bh = GRID_H * CELL;
    game_fill(screen, BOARD_X - 2, BOARD_Y - 2, bw + 4, bh + 4, GAME_RGB(50, 98, 78));
    game_fill(screen, BOARD_X, BOARD_Y, bw, bh, GAME_RGB(10, 26, 20));
    for (int x = 0; x <= GRID_W; x++)
        game_fill(screen, BOARD_X + x * CELL, BOARD_Y, 1, bh, GAME_RGB(18, 42, 32));
    for (int y = 0; y <= GRID_H; y++)
        game_fill(screen, BOARD_X, BOARD_Y + y * CELL, bw, 1, GAME_RGB(18, 42, 32));

    draw_food(BOARD_X + food_x * CELL, BOARD_Y + food_y * CELL);

    for (int i = snake_len - 1; i >= 1; i--) {
        int x = BOARD_X + snake_x[i] * CELL;
        int y = BOARD_Y + snake_y[i] * CELL;
        Uint32 base = (i & 1) ? GAME_RGB(54, 182, 88) : GAME_RGB(64, 200, 98);
        draw_round_block(x, y, 2, base, GAME_RGB(120, 238, 146), GAME_RGB(24, 112, 54));
    }
    int hx = BOARD_X + snake_x[0] * CELL;
    int hy = BOARD_Y + snake_y[0] * CELL;
    draw_round_block(hx, hy, 1, GAME_RGB(116, 240, 128), GAME_RGB(196, 255, 198), GAME_RGB(44, 148, 70));
    draw_eyes(hx, hy, dir);
}

static void draw_overlay_box(int x, int y, int w, int h) {
    game_fill(screen, x, y, w, h, GAME_RGB(8, 16, 28));
    game_rect(screen, x, y, w, h, GAME_RGB(120, 210, 255));
    game_rect(screen, x + 3, y + 3, w - 6, h - 6, GAME_RGB(36, 72, 108));
}

static void draw_overlays(void) {
    char buf[64];
    int bx = BOARD_X, by = BOARD_Y, bw = GRID_W * CELL;
    if (state == ST_PAUSE) {
        int w = 280, h = 118;
        int x = bx + (bw - w) / 2, y = by + (GRID_H * CELL - h) / 2;
        draw_overlay_box(x, y, w, h);
        game_text_center(screen, x, y + 16, w, "PAUSED", GAME_RGB(255, 232, 120), 3);
        game_text_center(screen, x, y + 56, w, "P TO RESUME", GAME_RGB(186, 216, 240), 1);
        game_text_center(screen, x, y + 72, w, "R TO RESTART", GAME_RGB(186, 216, 240), 1);
        game_text_center(screen, x, y + 88, w, "ESC TO QUIT", GAME_RGB(140, 166, 192), 1);
    } else if (state == ST_OVER || state == ST_WIN) {
        int w = 320, h = 142;
        int x = bx + (bw - w) / 2, y = by + (GRID_H * CELL - h) / 2;
        draw_overlay_box(x, y, w, h);
        if (state == ST_WIN)
            game_text_center(screen, x, y + 16, w, "YOU WIN!", GAME_RGB(255, 220, 90), 3);
        else
            game_text_center(screen, x, y + 16, w, "GAME OVER", GAME_RGB(255, 100, 100), 3);
        snprintf(buf, sizeof(buf), "SCORE %d", score);
        game_text_center(screen, x, y + 58, w, buf, GAME_RGB(255, 232, 120), 2);
        snprintf(buf, sizeof(buf), "BEST %d", best);
        game_text_center(screen, x, y + 80, w, buf, GAME_RGB(124, 220, 255), 2);
        game_text_center(screen, x, y + 110, w, "R OR ENTER - PLAY AGAIN", GAME_RGB(196, 220, 242), 1);
    }
}

static void render_game(void) {
    game_fill(screen, 0, 0, WIN_W, WIN_H, GAME_RGB(10, 14, 24));
    draw_hud();
    draw_board();
    draw_overlays();
    SDL_UpdateWindowSurface(win);
}

int main(const char *args) {
    (void)args;
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        printf("snake: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    win = SDL_CreateWindow("Snake", 0, 0, WIN_W, WIN_H, SDL_WINDOW_SHOWN);
    if (!win) {
        printf("snake: SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    screen = SDL_GetWindowSurface(win);
    if (!screen) {
        printf("snake: no window surface\n");
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }
    srand(SDL_GetTicks() | 1u);
    best = 0;
    reset_game();

    while (!quit_requested) {
        handle_events();
        Uint32 now = SDL_GetTicks();
        if (state == ST_PLAY && (int)(now - last_move) >= move_interval) {
            last_move = now;
            step_snake();
        }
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
