/*
 * Battle City - a tank arcade game for AnnetteOS.
 *
 * Defend the eagle at the bottom of the 13x13 playfield from waves of enemy
 * tanks.  Bricks can be blasted away, steel blocks shots, water blocks tanks
 * and trees are passable cover.
 *
 * Controls: Arrow keys or WASD move, Space fires, P pauses, R restarts,
 * Esc or Q quits.
 */
#include "annette.h"
#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "annette_game.h"

#define GRID 13
#define TILE 32
#define FIELD_PX (GRID * TILE)
#define HUD_W 160
#define WIN_W (FIELD_PX + HUD_W)
#define WIN_H FIELD_PX

#define TANK_SIZE 24
#define TANK_OFF 4
#define MAX_ENEMIES 6
#define MAX_ACTIVE_ENEMIES 4
#define MAX_BULLETS 24
#define MAX_EXPLOSIONS 12

enum { T_EMPTY = 0, T_BRICK, T_STEEL, T_WATER, T_TREE, T_BASE, T_BASE_DEAD };
enum { DIR_UP = 0, DIR_RIGHT, DIR_DOWN, DIR_LEFT };
enum { ST_PLAY = 0, ST_PAUSE, ST_OVER, ST_CLEAR };

#define BASE_COL 6
#define BASE_ROW 12

typedef struct {
    int active;
    int x, y;
    int dir;
    int spawn;      /* spawn protection / blinking frames */
    int fire_cd;
    int dir_ticks;
    int is_enemy;
    int speed;
    int variant;
} tank_t;

typedef struct {
    int active;
    int enemy;
    int x, y;
    int dir;
    int speed;
} bullet_t;

typedef struct {
    int active;
    int x, y;
    int ticks;
    int size;
} explosion_t;

static const char *stage_maps[3][GRID] = {
    {
        ".............",
        "..B.B...B.B..",
        "..B.B.S.B.B..",
        "....B...B....",
        "BB.........BB",
        "BB.B.W.W.B.BB",
        "...B.W.W.B...",
        "SS.........SS",
        ".BB.W.W.W.BB.",
        ".BB.W...W.BB.",
        ".....B.B.....",
        ".....BBB.....",
        ".....BEB....."
    },
    {
        ".............",
        "..B..S.S..B..",
        "..B.......B..",
        "..B.BB.BB.B..",
        "....W...W....",
        ".BB.W.S.W.BB.",
        ".BB.W.S.W.BB.",
        "....W...W....",
        "..B.BB.BB.B..",
        "..B.......B..",
        "..B..B.B..B..",
        ".....BBB.....",
        ".....BEB....."
    },
    {
        ".............",
        ".B.B.....B.B.",
        ".B.B.SSS.B.B.",
        ".B.B.....B.B.",
        ".B.BBB.BBB.B.",
        ".B..W...W..B.",
        "...WWW.WWW...",
        ".B..W...W..B.",
        ".B.BBB.BBB.B.",
        ".B.B.....B.B.",
        ".B.B.BBB.B.B.",
        ".....BBB.....",
        ".....BEB....."
    }
};

static SDL_Window *win;
static SDL_Surface *screen;
static uint8_t map[GRID][GRID];
static tank_t player;
static tank_t enemies[MAX_ENEMIES];
static bullet_t bullets[MAX_BULLETS];
static explosion_t explosions[MAX_EXPLOSIONS];

static int lives;
static int score;
static int stage;
static int state;
static int enemies_to_spawn;
static int spawn_timer;
static int spawn_index;
static int player_respawn;
static int clear_ticks;
static int banner_ticks;
static int frame_ticks;
static int quit_requested;

static int key_down[4];
static int key_seq[4];
static int seq_counter;
static unsigned char key_held[SDL_NUM_SCANCODES];
static int tap_dir;
static int tap_ticks;
static int fire_held;
static int want_fire;
static int dirty_render;

static int dir_dx(int d) {
    if (d == DIR_RIGHT) return 1;
    if (d == DIR_LEFT) return -1;
    return 0;
}

static int dir_dy(int d) {
    if (d == DIR_DOWN) return 1;
    if (d == DIR_UP) return -1;
    return 0;
}

static int tile_blocks_tank(uint8_t t) {
    return t == T_BRICK || t == T_STEEL || t == T_WATER ||
           t == T_BASE || t == T_BASE_DEAD;
}

static int tile_blocks_bullet(uint8_t t) {
    return t == T_BRICK || t == T_STEEL || t == T_BASE || t == T_BASE_DEAD;
}

static void add_explosion(int x, int y, int size) {
    for (int i = 0; i < MAX_EXPLOSIONS; i++) {
        if (!explosions[i].active) {
            explosions[i].active = 1;
            explosions[i].x = x;
            explosions[i].y = y;
            explosions[i].ticks = 18;
            explosions[i].size = size;
            return;
        }
    }
}

static int active_enemy_count(void) {
    int n = 0;
    for (int i = 0; i < MAX_ENEMIES; i++)
        if (enemies[i].active) n++;
    return n;
}

static void spawn_player(void) {
    memset(&player, 0, sizeof(player));
    player.active = 1;
    player.is_enemy = 0;
    player.x = 4 * TILE + TANK_OFF;
    player.y = 12 * TILE + TANK_OFF;
    player.dir = DIR_UP;
    player.speed = 2;
    player.spawn = 90;
    player.fire_cd = 0;
}

static void start_stage(int s) {
    stage = s;
    state = ST_PLAY;
    banner_ticks = 110;
    clear_ticks = 0;
    spawn_timer = 40;
    spawn_index = 0;
    player_respawn = 0;
    enemies_to_spawn = 6 + s * 2;
    if (enemies_to_spawn > 16) enemies_to_spawn = 16;

    int mi = (s - 1) % 3;
    for (int r = 0; r < GRID; r++) {
        for (int c = 0; c < GRID; c++) {
            char ch = stage_maps[mi][r][c];
            uint8_t t = T_EMPTY;
            if (ch == 'B') t = T_BRICK;
            else if (ch == 'S') t = T_STEEL;
            else if (ch == 'W') t = T_WATER;
            else if (ch == 'T') t = T_TREE;
            else if (ch == 'E') t = T_BASE;
            map[r][c] = t;
        }
    }
    map[BASE_ROW][BASE_COL] = T_BASE;

    memset(enemies, 0, sizeof(enemies));
    memset(bullets, 0, sizeof(bullets));
    memset(explosions, 0, sizeof(explosions));
    spawn_player();
}

static void reset_game(void) {
    lives = 3;
    score = 0;
    memset(key_down, 0, sizeof(key_down));
    memset(key_seq, 0, sizeof(key_seq));
    tap_ticks = 0;
    fire_held = 0;
    want_fire = 0;
    start_stage(1);
    dirty_render = 1;
}

static int rect_hits_map(int x, int y, int w, int h) {
    if (x < 0 || y < 0 || x + w > FIELD_PX || y + h > FIELD_PX) return 1;
    int c0 = x / TILE;
    int c1 = (x + w - 1) / TILE;
    int r0 = y / TILE;
    int r1 = (y + h - 1) / TILE;
    for (int r = r0; r <= r1; r++) {
        for (int c = c0; c <= c1; c++) {
            if (tile_blocks_tank(map[r][c])) return 1;
        }
    }
    return 0;
}

static int tanks_overlap(int ax, int ay, int bx, int by) {
    return !(ax + TANK_SIZE <= bx || bx + TANK_SIZE <= ax ||
             ay + TANK_SIZE <= by || by + TANK_SIZE <= ay);
}

static int bullet_hits_tank(int bx, int by, int tx, int ty) {
    return !(bx + 4 <= tx || tx + TANK_SIZE <= bx ||
             by + 4 <= ty || ty + TANK_SIZE <= by);
}

static int tank_can_move(tank_t *self, int nx, int ny) {
    if (rect_hits_map(nx, ny, TANK_SIZE, TANK_SIZE)) return 0;
    if (self != &player && player.active &&
        tanks_overlap(nx, ny, player.x, player.y)) return 0;
    for (int i = 0; i < MAX_ENEMIES; i++) {
        tank_t *e = &enemies[i];
        if (!e->active || e == self) continue;
        if (tanks_overlap(nx, ny, e->x, e->y)) return 0;
    }
    return 1;
}

static int spawn_point_free(int x, int y) {
    if (player.active && tanks_overlap(x, y, player.x, player.y)) return 0;
    for (int i = 0; i < MAX_ENEMIES; i++) {
        if (enemies[i].active &&
            tanks_overlap(x, y, enemies[i].x, enemies[i].y)) return 0;
    }
    return 1;
}

static void fire_bullet(tank_t *t, int enemy) {
    int slot = -1;
    for (int i = 0; i < MAX_BULLETS; i++) {
        if (!bullets[i].active) { slot = i; break; }
    }
    if (slot < 0) return;
    bullet_t *b = &bullets[slot];
    memset(b, 0, sizeof(*b));
    b->active = 1;
    b->enemy = enemy;
    b->dir = t->dir;
    b->speed = 6;
    int cx = t->x + TANK_SIZE / 2;
    int cy = t->y + TANK_SIZE / 2;
    b->x = cx - 2;
    b->y = cy - 2;
    if (t->dir == DIR_UP) b->y = t->y - 4;
    else if (t->dir == DIR_DOWN) b->y = t->y + TANK_SIZE;
    else if (t->dir == DIR_LEFT) b->x = t->x - 4;
    else if (t->dir == DIR_RIGHT) b->x = t->x + TANK_SIZE;
}

static void kill_player(void) {
    if (!player.active || player.spawn > 0) return;
    add_explosion(player.x, player.y, 26);
    player.active = 0;
    lives--;
    if (lives <= 0) {
        lives = 0;
        state = ST_OVER;
    } else {
        player_respawn = 90;
    }
}

static void kill_enemy(int idx) {
    tank_t *e = &enemies[idx];
    add_explosion(e->x, e->y, 26);
    e->active = 0;
    score += 100 + (stage - 1) * 50;
}

static void kill_base(void) {
    map[BASE_ROW][BASE_COL] = T_BASE_DEAD;
    add_explosion(BASE_COL * TILE + 4, BASE_ROW * TILE + 4, 32);
    state = ST_OVER;
}

static int enemy_choose_dir(tank_t *e, int force_change) {
    int tx = BASE_COL * TILE + TANK_OFF;
    int ty = BASE_ROW * TILE + TANK_OFF;
    if (player.active && (rand() % 100) < 35) {
        tx = player.x;
        ty = player.y;
    }
    int dx = tx - e->x;
    int dy = ty - e->y;
    int want_h = dx < 0 ? DIR_LEFT : DIR_RIGHT;
    int want_v = dy < 0 ? DIR_UP : DIR_DOWN;
    int prefer_h = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy);
    int dirs[6];
    int n = 0;
    if (prefer_h) {
        dirs[n++] = want_h;
        dirs[n++] = want_v;
    } else {
        dirs[n++] = want_v;
        dirs[n++] = want_h;
    }
    for (int d = 0; d < 4; d++) dirs[n++] = d;

    int best = -1;
    int best_score = -9999;
    for (int i = 0; i < n; i++) {
        int d = dirs[i];
        int w = 0;
        if (d == dirs[0]) w += 3;
        else if (d == dirs[1]) w += 2;
        if (!force_change && d == e->dir) w -= 1;
        if (force_change && d == ((e->dir + 2) & 3)) w -= 2;
        /* Prefer directions that are currently open. */
        int nx = e->x + dir_dx(d) * e->speed;
        int ny = e->y + dir_dy(d) * e->speed;
        if (!tank_can_move(e, nx, ny)) w -= 5;
        w += rand() % 3;
        if (w > best_score) { best_score = w; best = d; }
    }
    return best < 0 ? (rand() & 3) : best;
}

static int sym_to_dir(int k) {
    if (k == SDLK_UP || k == SDLK_w) return DIR_UP;
    if (k == SDLK_RIGHT || k == SDLK_d) return DIR_RIGHT;
    if (k == SDLK_DOWN || k == SDLK_s) return DIR_DOWN;
    if (k == SDLK_LEFT || k == SDLK_a) return DIR_LEFT;
    return -1;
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
            } else if (k == SDLK_p) {
                if (state == ST_PLAY) state = ST_PAUSE;
                else if (state == ST_PAUSE) state = ST_PLAY;
                dirty_render = 1;
            } else if (k == SDLK_r) {
                reset_game();
            } else if (k == SDLK_SPACE) {
                want_fire = 1;
                fire_held = 1;
            } else {
                int d = sym_to_dir(k);
                if (d >= 0) {
                    key_down[d] = 1;
                    key_seq[d] = ++seq_counter;
                    tap_dir = d;
                    tap_ticks = 7;
                }
            }
        } else if (ev.type == SDL_KEYUP) {
            int sc = ev.key.keysym.scancode;
            if (sc >= 0 && sc < SDL_NUM_SCANCODES) key_held[sc] = 0;
            int k = ev.key.keysym.sym;
            if (k == SDLK_SPACE) {
                fire_held = 0;
            } else {
                int d = sym_to_dir(k);
                if (d >= 0) key_down[d] = 0;
            }
        }
    }
}

static int desired_player_dir(void) {
    int best = -1, best_seq = -1;
    for (int d = 0; d < 4; d++) {
        if (key_down[d] && key_seq[d] > best_seq) {
            best = d;
            best_seq = key_seq[d];
        }
    }
    if (best >= 0) return best;
    if (tap_ticks > 0) return tap_dir;
    return -1;
}

static void update_player(void) {
    if (player_respawn > 0) {
        player_respawn--;
        if (player_respawn == 0) spawn_player();
        return;
    }
    if (!player.active) return;
    if (player.spawn > 0) {
        player.spawn--;
        return;
    }
    if (player.fire_cd > 0) player.fire_cd--;

    int nd = desired_player_dir();
    if (nd >= 0) {
        if (nd != player.dir) {
            player.dir = nd;
            if (nd == DIR_LEFT || nd == DIR_RIGHT) {
                int ny = ((player.y - TANK_OFF + TILE / 2) / TILE) * TILE + TANK_OFF;
                if (ny < TANK_OFF) ny = TANK_OFF;
                if (ny > (GRID - 1) * TILE + TANK_OFF) ny = (GRID - 1) * TILE + TANK_OFF;
                if (tank_can_move(&player, player.x, ny)) player.y = ny;
            } else {
                int nx = ((player.x - TANK_OFF + TILE / 2) / TILE) * TILE + TANK_OFF;
                if (nx < TANK_OFF) nx = TANK_OFF;
                if (nx > (GRID - 1) * TILE + TANK_OFF) nx = (GRID - 1) * TILE + TANK_OFF;
                if (tank_can_move(&player, nx, player.y)) player.x = nx;
            }
        }
        int nx = player.x + dir_dx(player.dir) * player.speed;
        int ny = player.y + dir_dy(player.dir) * player.speed;
        if (tank_can_move(&player, nx, ny)) {
            player.x = nx;
            player.y = ny;
        }
    }
    if ((fire_held || want_fire) && player.fire_cd <= 0) {
        fire_bullet(&player, 0);
        player.fire_cd = 20;
    }
    want_fire = 0;
    if (tap_ticks > 0) tap_ticks--;
}

static void spawn_enemies(void) {
    if (enemies_to_spawn <= 0) return;
    if (active_enemy_count() >= MAX_ACTIVE_ENEMIES) return;
    if (spawn_timer > 0) {
        spawn_timer--;
        return;
    }
    int cols[3] = { 0, 6, 12 };
    int c = cols[spawn_index % 3];
    int x = c * TILE + TANK_OFF;
    int y = TANK_OFF;
    if (!spawn_point_free(x, y)) {
        spawn_timer = 20;
        return;
    }
    int slot = -1;
    for (int i = 0; i < MAX_ENEMIES; i++) {
        if (!enemies[i].active) { slot = i; break; }
    }
    if (slot < 0) return;
    tank_t *e = &enemies[slot];
    memset(e, 0, sizeof(*e));
    e->active = 1;
    e->is_enemy = 1;
    e->x = x;
    e->y = y;
    e->dir = DIR_DOWN;
    e->speed = stage >= 3 ? 2 : 1;
    e->spawn = 60;
    e->fire_cd = 50 + rand() % 70;
    e->dir_ticks = 20 + rand() % 40;
    e->variant = spawn_index & 1;
    spawn_index++;
    enemies_to_spawn--;
    spawn_timer = 110;
    if (spawn_timer > 45 + stage * 5) spawn_timer = 45 + stage * 5;
    if (spawn_timer < 45) spawn_timer = 45;
}

static void update_enemies(void) {
    for (int i = 0; i < MAX_ENEMIES; i++) {
        tank_t *e = &enemies[i];
        if (!e->active) continue;
        if (e->spawn > 0) {
            e->spawn--;
            continue;
        }
        if (e->fire_cd > 0) e->fire_cd--;

        if (e->dir_ticks > 0) e->dir_ticks--;
        if (e->dir_ticks <= 0) {
            e->dir = enemy_choose_dir(e, 0);
            e->dir_ticks = 35 + rand() % 80;
        }
        int nx = e->x + dir_dx(e->dir) * e->speed;
        int ny = e->y + dir_dy(e->dir) * e->speed;
        if (tank_can_move(e, nx, ny)) {
            e->x = nx;
            e->y = ny;
        } else {
            e->dir = enemy_choose_dir(e, 1);
            e->dir_ticks = 25 + rand() % 50;
        }

        if (e->fire_cd <= 0) {
            int aligned = 0;
            if (player.active) {
                int dx = player.x - e->x;
                int dy = player.y - e->y;
                if ((dx < 0 ? -dx : dx) < 20 || (dy < 0 ? -dy : dy) < 20) aligned = 1;
            }
            int bx = BASE_COL * TILE - e->x;
            int by = BASE_ROW * TILE - e->y;
            if ((bx < 0 ? -bx : bx) < 20 || (by < 0 ? -by : by) < 20) aligned = 1;
            if (aligned || (rand() % 100) < 45) fire_bullet(e, 1);
            e->fire_cd = 55 + rand() % 95;
        }
    }
}

static void update_bullets(void) {
    for (int i = 0; i < MAX_BULLETS; i++) {
        bullet_t *b = &bullets[i];
        if (!b->active) continue;
        for (int step = 0; step < b->speed && b->active; step++) {
            b->x += dir_dx(b->dir);
            b->y += dir_dy(b->dir);
            if (b->x < 0 || b->y < 0 || b->x >= FIELD_PX || b->y >= FIELD_PX) {
                b->active = 0;
                break;
            }
            int cx = b->x + 2, cy = b->y + 2;
            int tc = cx / TILE, tr = cy / TILE;
            if (tc < 0 || tr < 0 || tc >= GRID || tr >= GRID) {
                b->active = 0;
                break;
            }
            uint8_t tile = map[tr][tc];
            if (tile_blocks_bullet(tile)) {
                if (tile == T_BRICK) {
                    map[tr][tc] = T_EMPTY;
                    add_explosion(tc * TILE + 10, tr * TILE + 10, 12);
                } else if (tile == T_BASE) {
                    /* Only enemy shells can destroy the eagle; the player's
                     * own shots just glance off it. */
                    if (b->enemy) kill_base();
                    else add_explosion(cx - 4, cy - 4, 8);
                } else {
                    add_explosion(cx - 4, cy - 4, 8);
                }
                b->active = 0;
                break;
            }
            if (b->enemy) {
                if (player.active && player.spawn <= 0 &&
                    bullet_hits_tank(b->x, b->y, player.x, player.y)) {
                    b->active = 0;
                    kill_player();
                    break;
                }
            } else {
                for (int j = 0; j < MAX_ENEMIES; j++) {
                    tank_t *e = &enemies[j];
                    if (!e->active || e->spawn > 0) continue;
                    if (bullet_hits_tank(b->x, b->y, e->x, e->y)) {
                        b->active = 0;
                        kill_enemy(j);
                        break;
                    }
                }
                if (!b->active) break;
            }
        }
    }
}

static void update_explosions(void) {
    for (int i = 0; i < MAX_EXPLOSIONS; i++) {
        if (!explosions[i].active) continue;
        explosions[i].ticks--;
        if (explosions[i].ticks <= 0) explosions[i].active = 0;
    }
}

static void game_tick(void) {
    frame_ticks++;
    if (state == ST_PLAY) {
        if (banner_ticks > 0) banner_ticks--;
        update_player();
        spawn_enemies();
        update_enemies();
        update_bullets();
        update_explosions();
        if (state == ST_PLAY && enemies_to_spawn == 0 && active_enemy_count() == 0) {
            state = ST_CLEAR;
            clear_ticks = 120;
        }
    } else if (state == ST_CLEAR) {
        update_explosions();
        if (clear_ticks > 0) clear_ticks--;
        if (clear_ticks == 0) start_stage(stage + 1);
    } else if (state == ST_OVER) {
        update_explosions();
    }
}

/* ------------------------------------------------------------------ */
/* rendering                                                          */

static void draw_brick_tile(int x, int y) {
    game_fill(screen, x, y, TILE, TILE, GAME_RGB(154, 74, 34));
    for (int row = 0; row < TILE; row += 8) {
        game_fill(screen, x, y + row, TILE, 2, GAME_RGB(92, 42, 20));
        int off = ((row / 8) & 1) ? 8 : 0;
        for (int col = off; col < TILE; col += 16)
            game_fill(screen, x + col, y + row, 2, 8, GAME_RGB(112, 50, 24));
    }
    game_fill(screen, x, y, TILE, 2, GAME_RGB(190, 102, 50));
}

static void draw_steel_tile(int x, int y) {
    game_fill(screen, x, y, TILE, TILE, GAME_RGB(120, 132, 148));
    game_rect(screen, x, y, TILE, TILE, GAME_RGB(210, 218, 228));
    game_fill(screen, x + 7, y + 7, TILE - 14, TILE - 14, GAME_RGB(156, 168, 184));
    game_rect(screen, x + 7, y + 7, TILE - 14, TILE - 14, GAME_RGB(88, 98, 112));
    game_fill(screen, x + 4, y + 4, TILE - 8, 2, GAME_RGB(230, 236, 244));
}

static void draw_water_tile(int x, int y, int c, int r) {
    game_fill(screen, x, y, TILE, TILE, GAME_RGB(20, 92, 170));
    int phase = (frame_ticks / 6 + c * 3 + r * 5) & 15;
    for (int i = 0; i < 3; i++) {
        int wy = y + 5 + i * 9;
        int wx = x + ((phase + i * 7) % 12);
        game_fill(screen, wx, wy, 12, 2, GAME_RGB(112, 188, 244));
        game_fill(screen, wx + 14, wy + 3, 7, 2, GAME_RGB(64, 146, 218));
    }
}

static void draw_tree_tile(int x, int y, int c, int r) {
    game_fill(screen, x, y, TILE, TILE, GAME_RGB(24, 94, 42));
    for (int i = 0; i < 4; i++) {
        int tx = x + 4 + ((i * 11 + c * 5 + r * 3) & 15);
        int ty = y + 4 + ((i * 7 + r * 5 + c * 2) & 15);
        game_fill(screen, tx, ty, 9, 9, (i & 1) ? GAME_RGB(46, 142, 64) : GAME_RGB(18, 70, 34));
        game_fill(screen, tx + 2, ty + 2, 4, 4, GAME_RGB(88, 180, 88));
    }
}

static void draw_base_tile(int x, int y, int dead) {
    game_fill(screen, x, y, TILE, TILE, GAME_RGB(26, 34, 46));
    game_rect(screen, x + 3, y + 3, TILE - 6, TILE - 6, GAME_RGB(82, 94, 112));
    if (dead) {
        game_fill(screen, x + 8, y + 8, TILE - 16, TILE - 16, GAME_RGB(54, 60, 70));
        game_line(screen, x + 8, y + 8, x + 23, y + 23, GAME_RGB(180, 54, 54));
        game_line(screen, x + 23, y + 8, x + 8, y + 23, GAME_RGB(180, 54, 54));
        return;
    }
    /* Stylised eagle: wings, body and head. */
    Uint32 gold = GAME_RGB(246, 204, 74);
    Uint32 light = GAME_RGB(255, 240, 170);
    game_fill(screen, x + 5, y + 11, 6, 12, gold);
    game_fill(screen, x + 21, y + 11, 6, 12, gold);
    game_fill(screen, x + 10, y + 8, 12, 15, light);
    game_fill(screen, x + 13, y + 5, 6, 6, gold);
    game_fill(screen, x + 7, y + 22, 18, 4, GAME_RGB(178, 132, 44));
    game_fill(screen, x + 14, y + 18, 4, 6, GAME_RGB(120, 82, 26));
}

static void draw_field(void) {
    game_fill(screen, 0, 0, FIELD_PX, FIELD_PX, GAME_RGB(10, 15, 20));
    for (int y = 0; y < FIELD_PX; y += TILE)
        game_fill(screen, 0, y, FIELD_PX, 1, GAME_RGB(18, 26, 34));
    for (int x = 0; x < FIELD_PX; x += TILE)
        game_fill(screen, x, 0, 1, FIELD_PX, GAME_RGB(18, 26, 34));

    for (int r = 0; r < GRID; r++) {
        for (int c = 0; c < GRID; c++) {
            int x = c * TILE, y = r * TILE;
            switch (map[r][c]) {
            case T_BRICK: draw_brick_tile(x, y); break;
            case T_STEEL: draw_steel_tile(x, y); break;
            case T_WATER: draw_water_tile(x, y, c, r); break;
            case T_TREE: draw_tree_tile(x, y, c, r); break;
            case T_BASE: draw_base_tile(x, y, 0); break;
            case T_BASE_DEAD: draw_base_tile(x, y, 1); break;
            default: break;
            }
        }
    }
}

static void draw_tank(tank_t *t) {
    if (!t->active) return;
    if (t->spawn > 0 && ((t->spawn / 4) & 1) == 0) {
        /* Blinking spawn shield. */
        int cx = t->x + TANK_SIZE / 2, cy = t->y + TANK_SIZE / 2;
        Uint32 c = GAME_RGB(120, 230, 255);
        game_fill(screen, cx - 2, t->y + 1, 4, TANK_SIZE - 2, c);
        game_fill(screen, t->x + 1, cy - 2, TANK_SIZE - 2, 4, c);
        return;
    }
    Uint32 body = t->is_enemy
        ? (t->variant ? GAME_RGB(214, 82, 82) : GAME_RGB(192, 196, 204))
        : GAME_RGB(232, 190, 64);
    Uint32 dark = t->is_enemy
        ? (t->variant ? GAME_RGB(130, 34, 34) : GAME_RGB(110, 118, 130))
        : GAME_RGB(136, 102, 26);
    Uint32 light = t->is_enemy ? GAME_RGB(255, 150, 150) : GAME_RGB(255, 232, 140);

    int x = t->x, y = t->y;
    /* Shadow */
    game_fill(screen, x + 2, y + 2, TANK_SIZE, TANK_SIZE, GAME_RGB(4, 8, 12));
    if (t->dir == DIR_UP || t->dir == DIR_DOWN) {
        game_fill(screen, x, y, 5, TANK_SIZE, dark);
        game_fill(screen, x + TANK_SIZE - 5, y, 5, TANK_SIZE, dark);
        for (int i = 2; i < TANK_SIZE; i += 5) {
            game_fill(screen, x, y + i, 5, 2, GAME_RGB(20, 24, 28));
            game_fill(screen, x + TANK_SIZE - 5, y + i, 5, 2, GAME_RGB(20, 24, 28));
        }
        game_fill(screen, x + 4, y + 4, TANK_SIZE - 8, TANK_SIZE - 8, body);
        game_fill(screen, x + 7, y + 7, TANK_SIZE - 14, TANK_SIZE - 14, light);
        game_fill(screen, x + 9, y + 9, TANK_SIZE - 18, TANK_SIZE - 18, body);
        int bx = x + TANK_SIZE / 2 - 2;
        if (t->dir == DIR_UP) game_fill(screen, bx, y - 1, 4, 13, light);
        else game_fill(screen, bx, y + TANK_SIZE - 12, 4, 13, light);
    } else {
        game_fill(screen, x, y, TANK_SIZE, 5, dark);
        game_fill(screen, x, y + TANK_SIZE - 5, TANK_SIZE, 5, dark);
        for (int i = 2; i < TANK_SIZE; i += 5) {
            game_fill(screen, x + i, y, 2, 5, GAME_RGB(20, 24, 28));
            game_fill(screen, x + i, y + TANK_SIZE - 5, 2, 5, GAME_RGB(20, 24, 28));
        }
        game_fill(screen, x + 4, y + 4, TANK_SIZE - 8, TANK_SIZE - 8, body);
        game_fill(screen, x + 7, y + 7, TANK_SIZE - 14, TANK_SIZE - 14, light);
        game_fill(screen, x + 9, y + 9, TANK_SIZE - 18, TANK_SIZE - 18, body);
        int by = y + TANK_SIZE / 2 - 2;
        if (t->dir == DIR_LEFT) game_fill(screen, x - 1, by, 13, 4, light);
        else game_fill(screen, x + TANK_SIZE - 12, by, 13, 4, light);
    }
}

static void draw_bullets(void) {
    for (int i = 0; i < MAX_BULLETS; i++) {
        if (!bullets[i].active) continue;
        bullet_t *b = &bullets[i];
        Uint32 c = b->enemy ? GAME_RGB(255, 150, 64) : GAME_RGB(255, 246, 170);
        game_fill(screen, b->x, b->y, 4, 4, c);
        game_fill(screen, b->x + 1, b->y + 1, 2, 2, GAME_RGB(255, 255, 255));
    }
}

static void draw_explosions(void) {
    for (int i = 0; i < MAX_EXPLOSIONS; i++) {
        explosion_t *e = &explosions[i];
        if (!e->active) continue;
        int t = 18 - e->ticks;
        int rad = 4 + t * (e->size / 18);
        int half = e->size / 2;
        int cx = e->x + half, cy = e->y + half;
        Uint32 c1 = (t & 2) ? GAME_RGB(255, 230, 120) : GAME_RGB(255, 150, 40);
        Uint32 c2 = GAME_RGB(255, 90, 30);
        game_fill(screen, cx - rad, cy - 3, rad * 2, 6, c1);
        game_fill(screen, cx - 3, cy - rad, 6, rad * 2, c1);
        game_fill(screen, cx - rad / 2, cy - rad / 2, rad, rad, c2);
        game_fill(screen, cx - rad / 3, cy - rad / 3, (rad * 2) / 3, (rad * 2) / 3, c1);
    }
}

static void draw_hud(void) {
    int x0 = FIELD_PX;
    game_fill(screen, x0, 0, HUD_W, WIN_H, GAME_RGB(13, 20, 34));
    game_fill(screen, x0, 0, 2, WIN_H, GAME_RGB(42, 64, 96));
    int x = x0 + 12;
    char buf[40];

    game_text(screen, x, 14, "BATTLE", GAME_RGB(255, 208, 78), 2);
    game_text(screen, x, 34, "CITY", GAME_RGB(255, 208, 78), 2);
    game_fill(screen, x, 58, HUD_W - 24, 1, GAME_RGB(42, 64, 96));

    game_text(screen, x, 70, "SCORE", GAME_RGB(148, 176, 210), 1);
    snprintf(buf, sizeof(buf), "%d", score);
    game_text(screen, x, 82, buf, GAME_RGB(255, 255, 255), 2);

    game_text(screen, x, 110, "STAGE", GAME_RGB(148, 176, 210), 1);
    snprintf(buf, sizeof(buf), "%d", stage);
    game_text(screen, x, 122, buf, GAME_RGB(120, 230, 255), 2);

    game_text(screen, x, 150, "LIVES", GAME_RGB(148, 176, 210), 1);
    for (int i = 0; i < lives; i++) {
        int lx = x + i * 18;
        game_fill(screen, lx + 3, 164, 10, 12, GAME_RGB(232, 190, 64));
        game_fill(screen, lx + 7, 158, 2, 8, GAME_RGB(255, 232, 140));
        game_fill(screen, lx + 1, 164, 3, 12, GAME_RGB(136, 102, 26));
        game_fill(screen, lx + 12, 164, 3, 12, GAME_RGB(136, 102, 26));
    }

    game_text(screen, x, 186, "ENEMIES", GAME_RGB(148, 176, 210), 1);
    int remaining = enemies_to_spawn + active_enemy_count();
    snprintf(buf, sizeof(buf), "%d", remaining);
    game_text(screen, x, 198, buf, GAME_RGB(255, 120, 120), 2);

    game_fill(screen, x, 224, HUD_W - 24, 1, GAME_RGB(42, 64, 96));
    game_text(screen, x, 234, "MOVE  ARROWS/WASD", GAME_RGB(190, 208, 228), 1);
    game_text(screen, x, 248, "FIRE  SPACE", GAME_RGB(190, 208, 228), 1);
    game_text(screen, x, 262, "PAUSE P", GAME_RGB(190, 208, 228), 1);
    game_text(screen, x, 276, "RESET R", GAME_RGB(190, 208, 228), 1);
    game_text(screen, x, 290, "QUIT  ESC/Q", GAME_RGB(190, 208, 228), 1);

    game_text(screen, x, 316, "DEFEND THE", GAME_RGB(255, 170, 80), 1);
    game_text(screen, x, 328, "EAGLE!", GAME_RGB(255, 170, 80), 1);
    game_text(screen, x, 356, "BRICK BREAKS", GAME_RGB(120, 144, 170), 1);
    game_text(screen, x, 370, "STEEL HOLDS", GAME_RGB(120, 144, 170), 1);
    game_text(screen, x, 384, "WATER BLOCKS", GAME_RGB(120, 144, 170), 1);
}

static void draw_overlay_box(int y, int h) {
    game_fill(screen, 58, y, FIELD_PX - 116, h, GAME_RGB(8, 16, 28));
    game_rect(screen, 58, y, FIELD_PX - 116, h, GAME_RGB(120, 210, 255));
    game_rect(screen, 61, y + 3, FIELD_PX - 122, h - 6, GAME_RGB(36, 72, 108));
}

static void draw_overlays(void) {
    char buf[48];
    if (banner_ticks > 0 && state == ST_PLAY) {
        snprintf(buf, sizeof(buf), "STAGE %d", stage);
        int y = FIELD_PX / 2 - 18;
        game_fill(screen, 108, y, FIELD_PX - 216, 36, GAME_RGB(8, 16, 28));
        game_rect(screen, 108, y, FIELD_PX - 216, 36, GAME_RGB(120, 210, 255));
        game_text_center(screen, 0, y + 9, FIELD_PX, buf, GAME_RGB(255, 232, 120), 2);
    }
    if (state == ST_PAUSE) {
        draw_overlay_box(142, 108);
        game_text_center(screen, 0, 158, FIELD_PX, "PAUSED", GAME_RGB(255, 232, 120), 3);
        game_text_center(screen, 0, 198, FIELD_PX, "P TO RESUME", GAME_RGB(180, 214, 240), 1);
        game_text_center(screen, 0, 214, FIELD_PX, "R TO RESTART", GAME_RGB(180, 214, 240), 1);
    } else if (state == ST_OVER) {
        draw_overlay_box(126, 140);
        game_text_center(screen, 0, 142, FIELD_PX, "GAME OVER", GAME_RGB(255, 96, 96), 3);
        snprintf(buf, sizeof(buf), "SCORE %d", score);
        game_text_center(screen, 0, 190, FIELD_PX, buf, GAME_RGB(255, 232, 120), 2);
        game_text_center(screen, 0, 222, FIELD_PX, "R RESTART   ESC QUIT", GAME_RGB(190, 214, 236), 1);
    } else if (state == ST_CLEAR) {
        draw_overlay_box(142, 108);
        game_text_center(screen, 0, 158, FIELD_PX, "STAGE CLEAR", GAME_RGB(140, 255, 160), 2);
        snprintf(buf, sizeof(buf), "SCORE %d", score);
        game_text_center(screen, 0, 190, FIELD_PX, buf, GAME_RGB(255, 232, 120), 2);
        game_text_center(screen, 0, 218, FIELD_PX, "GET READY...", GAME_RGB(180, 214, 240), 1);
    }
}

static void render_game(void) {
    draw_field();
    for (int i = 0; i < MAX_ENEMIES; i++) draw_tank(&enemies[i]);
    draw_tank(&player);
    draw_bullets();
    draw_explosions();
    draw_hud();
    draw_overlays();
    SDL_UpdateWindowSurface(win);
}

int main(const char *args) {
    (void)args;
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        printf("battle: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    win = SDL_CreateWindow("Battle City", 0, 0, WIN_W, WIN_H, SDL_WINDOW_SHOWN);
    if (!win) {
        printf("battle: SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    screen = SDL_GetWindowSurface(win);
    if (!screen) {
        printf("battle: no window surface\n");
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }
    srand(SDL_GetTicks() | 1u);
    reset_game();

    Uint32 last = SDL_GetTicks();
    Uint32 last_render = last;
    int acc = 0;
    dirty_render = 1;
    while (!quit_requested) {
        handle_events();
        Uint32 now = SDL_GetTicks();
        int dt = (int)(now - last);
        last = now;
        if (dt > 120) dt = 120;
        if (dt < 0) dt = 0;
        acc += dt;
        int steps = 0;
        while (acc >= 16 && steps < 6) {
            game_tick();
            acc -= 16;
            steps++;
        }
        if (steps == 6) acc = 0;
        /* Logic runs at 60 Hz, but the full 576x416 redraw is capped at
         * roughly 30 fps so software rendering stays smooth in QEMU. */
        if (dirty_render || (steps > 0 && (Uint32)(now - last_render) >= 30u)) {
            render_game();
            last_render = now;
            dirty_render = 0;
        }
        SDL_Delay(4);
    }

    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
