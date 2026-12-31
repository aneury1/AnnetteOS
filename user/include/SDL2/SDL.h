/*
 * AnnetteOS SDL2-compatible software SDK (source-level subset).
 *
 * This is not the upstream SDL2 library: it provides a small, self-contained
 * implementation backed directly by the AnnetteOS framebuffer/window API
 * (kernel/gui/gfx.c).  Programs can be compiled both as native userland
 * binaries and in-OS with TinyCC (`tcc`).
 *
 * Supported: software windows and surfaces, ARGB8888 pixel manipulation,
 * SDL_Renderer primitives, textures (scaled/rotated copies), keyboard/mouse/
 * quit events, timing, and BMP loading.  There is no audio, joystick, OpenGL
 * or multiple-window support.  One window and one renderer at a time.
 */
#ifndef _SDL_H
#define _SDL_H

#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* basic types                                                         */

typedef uint8_t  Uint8;
typedef int8_t   Sint8;
typedef uint16_t Uint16;
typedef int16_t  Sint16;
typedef uint32_t Uint32;
typedef int32_t  Sint32;
typedef uint64_t Uint64;
typedef int64_t  Sint64;

typedef int SDL_bool;
#define SDL_FALSE 0
#define SDL_TRUE  1

typedef struct SDL_Window SDL_Window;
typedef struct SDL_Renderer SDL_Renderer;
typedef struct SDL_Texture SDL_Texture;
typedef struct SDL_PixelFormat SDL_PixelFormat;
typedef struct SDL_Palette SDL_Palette;
typedef struct SDL_BlitMap SDL_BlitMap;
typedef struct SDL_Surface SDL_Surface;

typedef struct SDL_Rect {
    int x, y;
    int w, h;
} SDL_Rect;

typedef struct SDL_Point {
    int x, y;
} SDL_Point;

typedef struct SDL_Color {
    Uint8 r, g, b, a;
} SDL_Color;

typedef struct SDL_version {
    Uint8 major;
    Uint8 minor;
    Uint8 patch;
} SDL_version;

/* ------------------------------------------------------------------ */
/* subsystem flags                                                     */

#define SDL_INIT_TIMER          0x00000001u
#define SDL_INIT_AUDIO          0x00000010u
#define SDL_INIT_VIDEO          0x00000020u
#define SDL_INIT_JOYSTICK       0x00000200u
#define SDL_INIT_HAPTIC         0x00001000u
#define SDL_INIT_GAMECONTROLLER 0x00002000u
#define SDL_INIT_EVENTS         0x00004000u
#define SDL_INIT_SENSOR         0x00008000u
#define SDL_INIT_EVERYTHING     0x0000F231u

/* ------------------------------------------------------------------ */
/* window / renderer flags                                             */

#define SDL_WINDOW_FULLSCREEN          0x00000001u
#define SDL_WINDOW_OPENGL              0x00000002u
#define SDL_WINDOW_SHOWN               0x00000004u
#define SDL_WINDOW_HIDDEN              0x00000008u
#define SDL_WINDOW_BORDERLESS          0x00000010u
#define SDL_WINDOW_RESIZABLE           0x00000020u
#define SDL_WINDOW_MINIMIZED           0x00000040u
#define SDL_WINDOW_MAXIMIZED           0x00000080u
#define SDL_WINDOW_INPUT_GRABBED       0x00000100u
#define SDL_WINDOW_INPUT_FOCUS         0x00000200u
#define SDL_WINDOW_MOUSE_FOCUS         0x00000400u
#define SDL_WINDOW_FULLSCREEN_DESKTOP  (SDL_WINDOW_FULLSCREEN | 0x00001000u)
#define SDL_WINDOW_FOREIGN             0x00000800u
#define SDL_WINDOW_ALLOW_HIGHDPI       0x00002000u

#define SDL_RENDERER_SOFTWARE          0x00000001u
#define SDL_RENDERER_ACCELERATED       0x00000002u
#define SDL_RENDERER_PRESENTVSYNC      0x00000004u
#define SDL_RENDERER_TARGETTEXTURE     0x00000008u

#define SDL_TEXTUREACCESS_STATIC       0
#define SDL_TEXTUREACCESS_STREAMING    1
#define SDL_TEXTUREACCESS_TARGET       2

#define SDL_BLENDMODE_NONE             0x00000000u
#define SDL_BLENDMODE_BLEND            0x00000001u
#define SDL_BLENDMODE_ADD              0x00000002u
#define SDL_BLENDMODE_MOD              0x00000004u
#define SDL_BLENDMODE_MUL              0x00000008u

#define SDL_FLIP_NONE                  0x00000000
#define SDL_FLIP_HORIZONTAL            0x00000001
#define SDL_FLIP_VERTICAL              0x00000002

/* ------------------------------------------------------------------ */
/* pixel formats (ARGB8888 is the native format of this SDK)           */

typedef enum {
    SDL_PIXELFORMAT_UNKNOWN = 0,
    SDL_PIXELFORMAT_RGB332 = 0x16161804,
    SDL_PIXELFORMAT_RGB444 = 0x15121004,
    SDL_PIXELFORMAT_RGB555 = 0x15151002,
    SDL_PIXELFORMAT_ARGB4444 = 0x15321002,
    SDL_PIXELFORMAT_RGBA4444 = 0x15421002,
    SDL_PIXELFORMAT_ARGB1555 = 0x15351002,
    SDL_PIXELFORMAT_RGBA5551 = 0x15451002,
    SDL_PIXELFORMAT_RGB565 = 0x15151003,
    SDL_PIXELFORMAT_RGB24 = 0x17101803,
    SDL_PIXELFORMAT_BGR24 = 0x17401803,
    SDL_PIXELFORMAT_RGB888 = 0x16161804,
    SDL_PIXELFORMAT_RGBX8888 = 0x16261804,
    SDL_PIXELFORMAT_BGR888 = 0x16401804,
    SDL_PIXELFORMAT_BGRX8888 = 0x16501804,
    SDL_PIXELFORMAT_ARGB8888 = 0x16362004,
    SDL_PIXELFORMAT_RGBA8888 = 0x16462004,
    SDL_PIXELFORMAT_ABGR8888 = 0x16762004,
    SDL_PIXELFORMAT_BGRA8888 = 0x16862004
} SDL_PixelFormatEnum;

#define SDL_PIXELFORMAT_ABGR8888_ENUM SDL_PIXELFORMAT_ABGR8888

struct SDL_Palette {
    int ncolors;
    SDL_Color *colors;
    Uint32 version;
    int refcount;
};

struct SDL_PixelFormat {
    Uint32 format;
    SDL_Palette *palette;
    Uint8 BitsPerPixel;
    Uint8 BytesPerPixel;
    Uint8 padding[2];
    Uint32 Rmask, Gmask, Bmask, Amask;
    Uint8 Rloss, Gloss, Bloss, Aloss;
    Uint8 Rshift, Gshift, Bshift, Ashift;
    int refcount;
    SDL_PixelFormat *next;
};

struct SDL_Surface {
    Uint32 flags;
    SDL_PixelFormat *format;
    int w, h;
    int pitch;
    void *pixels;
    void *userdata;
    int locked;
    void *list_blitmap;
    SDL_Rect clip_rect;
    SDL_BlitMap *map;
    int refcount;
};

typedef struct SDL_DisplayMode {
    Uint32 format;
    int w, h;
    int refresh_rate;
    void *driverdata;
} SDL_DisplayMode;

/* ------------------------------------------------------------------ */
/* keyboard                                                            */

typedef int SDL_Scancode;
typedef int32_t SDL_Keycode;
typedef int SDL_Keymod;

#define SDL_SCANCODE_MASK (1 << 30)
#define SDL_SCANCODE_TO_KEYCODE(x) ((SDL_Keycode)((x) | SDL_SCANCODE_MASK))

#define KMOD_NONE   0x0000
#define KMOD_LSHIFT 0x0001
#define KMOD_RSHIFT 0x0002
#define KMOD_LCTRL  0x0040
#define KMOD_RCTRL  0x0080
#define KMOD_LALT   0x0100
#define KMOD_RALT   0x0200
#define KMOD_CTRL   (KMOD_LCTRL | KMOD_RCTRL)
#define KMOD_SHIFT  (KMOD_LSHIFT | KMOD_RSHIFT)
#define KMOD_ALT    (KMOD_LALT | KMOD_RALT)
#define KMOD_GUI    0x0400

#define SDLK_UNKNOWN 0
#define SDLK_RETURN  '\r'
#define SDLK_ESCAPE  '\033'
#define SDLK_BACKSPACE '\b'
#define SDLK_TAB     '\t'
#define SDLK_SPACE   ' '
#define SDLK_EXCLAIM '!'
#define SDLK_QUOTEDBL '"'
#define SDLK_HASH    '#'
#define SDLK_DOLLAR  '$'
#define SDLK_PERCENT '%'
#define SDLK_AMPERSAND '&'
#define SDLK_QUOTE   '\''
#define SDLK_LEFTPAREN '('
#define SDLK_RIGHTPAREN ')'
#define SDLK_ASTERISK '*'
#define SDLK_PLUS    '+'
#define SDLK_COMMA   ','
#define SDLK_MINUS   '-'
#define SDLK_PERIOD  '.'
#define SDLK_SLASH   '/'
#define SDLK_0 '0'
#define SDLK_1 '1'
#define SDLK_2 '2'
#define SDLK_3 '3'
#define SDLK_4 '4'
#define SDLK_5 '5'
#define SDLK_6 '6'
#define SDLK_7 '7'
#define SDLK_8 '8'
#define SDLK_9 '9'
#define SDLK_COLON   ':'
#define SDLK_SEMICOLON ';'
#define SDLK_LESS    '<'
#define SDLK_EQUALS  '='
#define SDLK_GREATER '>'
#define SDLK_QUESTION '?'
#define SDLK_AT      '@'
#define SDLK_LEFTBRACKET '['
#define SDLK_BACKSLASH '\\'
#define SDLK_RIGHTBRACKET ']'
#define SDLK_CARET   '^'
#define SDLK_UNDERSCORE '_'
#define SDLK_BACKQUOTE '`'
#define SDLK_a 'a'
#define SDLK_b 'b'
#define SDLK_c 'c'
#define SDLK_d 'd'
#define SDLK_e 'e'
#define SDLK_f 'f'
#define SDLK_g 'g'
#define SDLK_h 'h'
#define SDLK_i 'i'
#define SDLK_j 'j'
#define SDLK_k 'k'
#define SDLK_l 'l'
#define SDLK_m 'm'
#define SDLK_n 'n'
#define SDLK_o 'o'
#define SDLK_p 'p'
#define SDLK_q 'q'
#define SDLK_r 'r'
#define SDLK_s 's'
#define SDLK_t 't'
#define SDLK_u 'u'
#define SDLK_v 'v'
#define SDLK_w 'w'
#define SDLK_x 'x'
#define SDLK_y 'y'
#define SDLK_z 'z'
#define SDLK_DELETE  '\177'
#define SDLK_CAPSLOCK SDL_SCANCODE_TO_KEYCODE(57)
#define SDLK_F1  SDL_SCANCODE_TO_KEYCODE(58)
#define SDLK_F2  SDL_SCANCODE_TO_KEYCODE(59)
#define SDLK_F3  SDL_SCANCODE_TO_KEYCODE(60)
#define SDLK_F4  SDL_SCANCODE_TO_KEYCODE(61)
#define SDLK_F5  SDL_SCANCODE_TO_KEYCODE(62)
#define SDLK_F6  SDL_SCANCODE_TO_KEYCODE(63)
#define SDLK_F7  SDL_SCANCODE_TO_KEYCODE(64)
#define SDLK_F8  SDL_SCANCODE_TO_KEYCODE(65)
#define SDLK_F9  SDL_SCANCODE_TO_KEYCODE(66)
#define SDLK_F10 SDL_SCANCODE_TO_KEYCODE(67)
#define SDLK_F11 SDL_SCANCODE_TO_KEYCODE(68)
#define SDLK_F12 SDL_SCANCODE_TO_KEYCODE(69)
#define SDLK_RIGHT SDL_SCANCODE_TO_KEYCODE(79)
#define SDLK_LEFT  SDL_SCANCODE_TO_KEYCODE(80)
#define SDLK_DOWN  SDL_SCANCODE_TO_KEYCODE(81)
#define SDLK_UP    SDL_SCANCODE_TO_KEYCODE(82)
#define SDLK_HOME  SDL_SCANCODE_TO_KEYCODE(74)
#define SDLK_END   SDL_SCANCODE_TO_KEYCODE(77)
#define SDLK_PAGEUP   SDL_SCANCODE_TO_KEYCODE(75)
#define SDLK_PAGEDOWN SDL_SCANCODE_TO_KEYCODE(78)
#define SDLK_INSERT   SDL_SCANCODE_TO_KEYCODE(73)
#define SDLK_LSHIFT SDL_SCANCODE_TO_KEYCODE(225)
#define SDLK_RSHIFT SDL_SCANCODE_TO_KEYCODE(229)
#define SDLK_LCTRL  SDL_SCANCODE_TO_KEYCODE(224)
#define SDLK_RCTRL  SDL_SCANCODE_TO_KEYCODE(228)
#define SDLK_LALT   SDL_SCANCODE_TO_KEYCODE(226)
#define SDLK_RALT   SDL_SCANCODE_TO_KEYCODE(230)

#define SDL_NUM_SCANCODES 512

#define SDL_SCANCODE_UNKNOWN 0
#define SDL_SCANCODE_A 4
#define SDL_SCANCODE_B 5
#define SDL_SCANCODE_C 6
#define SDL_SCANCODE_D 7
#define SDL_SCANCODE_E 8
#define SDL_SCANCODE_F 9
#define SDL_SCANCODE_G 10
#define SDL_SCANCODE_H 11
#define SDL_SCANCODE_I 12
#define SDL_SCANCODE_J 13
#define SDL_SCANCODE_K 14
#define SDL_SCANCODE_L 15
#define SDL_SCANCODE_M 16
#define SDL_SCANCODE_N 17
#define SDL_SCANCODE_O 18
#define SDL_SCANCODE_P 19
#define SDL_SCANCODE_Q 20
#define SDL_SCANCODE_R 21
#define SDL_SCANCODE_S 22
#define SDL_SCANCODE_T 23
#define SDL_SCANCODE_U 24
#define SDL_SCANCODE_V 25
#define SDL_SCANCODE_W 26
#define SDL_SCANCODE_X 27
#define SDL_SCANCODE_Y 28
#define SDL_SCANCODE_Z 29
#define SDL_SCANCODE_1 30
#define SDL_SCANCODE_2 31
#define SDL_SCANCODE_3 32
#define SDL_SCANCODE_4 33
#define SDL_SCANCODE_5 34
#define SDL_SCANCODE_6 35
#define SDL_SCANCODE_7 36
#define SDL_SCANCODE_8 37
#define SDL_SCANCODE_9 38
#define SDL_SCANCODE_0 39
#define SDL_SCANCODE_RETURN 40
#define SDL_SCANCODE_ESCAPE 41
#define SDL_SCANCODE_BACKSPACE 42
#define SDL_SCANCODE_TAB 43
#define SDL_SCANCODE_SPACE 44
#define SDL_SCANCODE_MINUS 45
#define SDL_SCANCODE_EQUALS 46
#define SDL_SCANCODE_LEFTBRACKET 47
#define SDL_SCANCODE_RIGHTBRACKET 48
#define SDL_SCANCODE_BACKSLASH 49
#define SDL_SCANCODE_SEMICOLON 51
#define SDL_SCANCODE_APOSTROPHE 52
#define SDL_SCANCODE_GRAVE 53
#define SDL_SCANCODE_COMMA 54
#define SDL_SCANCODE_PERIOD 55
#define SDL_SCANCODE_SLASH 56
#define SDL_SCANCODE_CAPSLOCK 57
#define SDL_SCANCODE_F1 58
#define SDL_SCANCODE_F2 59
#define SDL_SCANCODE_F3 60
#define SDL_SCANCODE_F4 61
#define SDL_SCANCODE_F5 62
#define SDL_SCANCODE_F6 63
#define SDL_SCANCODE_F7 64
#define SDL_SCANCODE_F8 65
#define SDL_SCANCODE_F9 66
#define SDL_SCANCODE_F10 67
#define SDL_SCANCODE_F11 68
#define SDL_SCANCODE_F12 69
#define SDL_SCANCODE_INSERT 73
#define SDL_SCANCODE_HOME 74
#define SDL_SCANCODE_PAGEUP 75
#define SDL_SCANCODE_DELETE 76
#define SDL_SCANCODE_END 77
#define SDL_SCANCODE_PAGEDOWN 78
#define SDL_SCANCODE_RIGHT 79
#define SDL_SCANCODE_LEFT 80
#define SDL_SCANCODE_DOWN 81
#define SDL_SCANCODE_UP 82
#define SDL_SCANCODE_LCTRL 224
#define SDL_SCANCODE_LSHIFT 225
#define SDL_SCANCODE_LALT 226
#define SDL_SCANCODE_RCTRL 228
#define SDL_SCANCODE_RSHIFT 229
#define SDL_SCANCODE_RALT 230
#define SDL_SCANCODE_LGUI 227
#define SDL_SCANCODE_RGUI 231

typedef struct SDL_Keysym {
    SDL_Scancode scancode;
    SDL_Keycode sym;
    Uint16 mod;
    Uint32 unused;
} SDL_Keysym;

/* ------------------------------------------------------------------ */
/* events                                                              */

#define SDL_RELEASED 0
#define SDL_PRESSED  1

#define SDL_QUIT             0x100
#define SDL_WINDOWEVENT      0x200
#define SDL_SYSWMEVENT       0x201
#define SDL_KEYDOWN          0x300
#define SDL_KEYUP            0x301
#define SDL_TEXTEDITING      0x302
#define SDL_TEXTINPUT        0x303
#define SDL_KEYMAPCHANGED    0x304
#define SDL_MOUSEMOTION      0x400
#define SDL_MOUSEBUTTONDOWN  0x401
#define SDL_MOUSEBUTTONUP    0x402
#define SDL_MOUSEWHEEL       0x403

#define SDL_WINDOWEVENT_NONE         0
#define SDL_WINDOWEVENT_SHOWN        1
#define SDL_WINDOWEVENT_HIDDEN       2
#define SDL_WINDOWEVENT_EXPOSED      3
#define SDL_WINDOWEVENT_MOVED        4
#define SDL_WINDOWEVENT_RESIZED      5
#define SDL_WINDOWEVENT_SIZE_CHANGED 6
#define SDL_WINDOWEVENT_MINIMIZED    7
#define SDL_WINDOWEVENT_MAXIMIZED    8
#define SDL_WINDOWEVENT_RESTORED     9
#define SDL_WINDOWEVENT_ENTER        10
#define SDL_WINDOWEVENT_LEAVE        11
#define SDL_WINDOWEVENT_FOCUS_GAINED 12
#define SDL_WINDOWEVENT_FOCUS_LOST   13
#define SDL_WINDOWEVENT_CLOSE        14

#define SDL_BUTTON_LEFT   1
#define SDL_BUTTON_MIDDLE 2
#define SDL_BUTTON_RIGHT  3
#define SDL_BUTTON_X1     4
#define SDL_BUTTON_X2     5
#define SDL_BUTTON_LMASK  (1u << (SDL_BUTTON_LEFT - 1))
#define SDL_BUTTON_MMASK  (1u << (SDL_BUTTON_MIDDLE - 1))
#define SDL_BUTTON_RMASK  (1u << (SDL_BUTTON_RIGHT - 1))
#define SDL_BUTTON(X)     (1u << ((X) - 1))

typedef struct SDL_CommonEvent {
    Uint32 type;
    Uint32 timestamp;
} SDL_CommonEvent;

typedef struct SDL_WindowEvent {
    Uint32 type;
    Uint32 timestamp;
    Uint32 windowID;
    Uint8 event;
    Uint8 padding1, padding2, padding3;
    Sint32 data1;
    Sint32 data2;
} SDL_WindowEvent;

typedef struct SDL_KeyboardEvent {
    Uint32 type;
    Uint32 timestamp;
    Uint32 windowID;
    Uint8 state;
    Uint8 repeat;
    Uint8 padding2, padding3;
    SDL_Keysym keysym;
} SDL_KeyboardEvent;

typedef struct SDL_TextInputEvent {
    Uint32 type;
    Uint32 timestamp;
    Uint32 windowID;
    char text[32];
} SDL_TextInputEvent;

typedef struct SDL_MouseMotionEvent {
    Uint32 type;
    Uint32 timestamp;
    Uint32 windowID;
    Uint32 which;
    Uint32 state;
    Sint32 x, y;
    Sint32 xrel, yrel;
} SDL_MouseMotionEvent;

typedef struct SDL_MouseButtonEvent {
    Uint32 type;
    Uint32 timestamp;
    Uint32 windowID;
    Uint32 which;
    Uint8 button;
    Uint8 state;
    Uint8 clicks;
    Uint8 padding1;
    Sint32 x, y;
} SDL_MouseButtonEvent;

typedef struct SDL_MouseWheelEvent {
    Uint32 type;
    Uint32 timestamp;
    Uint32 windowID;
    Uint32 which;
    Sint32 x, y;
    Uint32 direction;
} SDL_MouseWheelEvent;

typedef union SDL_Event {
    Uint32 type;
    SDL_CommonEvent common;
    SDL_WindowEvent window;
    SDL_KeyboardEvent key;
    SDL_TextInputEvent text;
    SDL_MouseMotionEvent motion;
    SDL_MouseButtonEvent button;
    SDL_MouseWheelEvent wheel;
    Uint8 padding[64];
} SDL_Event;

/* ------------------------------------------------------------------ */
/* core / timer / error                                                */

#define SDL_MAJOR_VERSION 2
#define SDL_MINOR_VERSION 0
#define SDL_PATCHLEVEL 20
#define SDL_COMPILEDVERSION 2020

int SDL_Init(Uint32 flags);
int SDL_InitSubSystem(Uint32 flags);
void SDL_QuitSubSystem(Uint32 flags);
void SDL_Quit(void);
Uint32 SDL_WasInit(Uint32 flags);
const char *SDL_GetError(void);
void SDL_ClearError(void);
int SDL_SetError(const char *fmt, ...);
void SDL_Log(const char *fmt, ...);
void SDL_LogSetPriority(int category, int priority);
void SDL_GetVersion(SDL_version *ver);
const char *SDL_GetRevision(void);

void SDL_Delay(Uint32 ms);
Uint32 SDL_GetTicks(void);
Uint64 SDL_GetTicks64(void);
Uint64 SDL_GetPerformanceCounter(void);
Uint64 SDL_GetPerformanceFrequency(void);

/* ------------------------------------------------------------------ */
/* video / window / surface                                            */

const char *SDL_GetCurrentVideoDriver(void);
int SDL_GetNumVideoDisplays(void);
int SDL_GetDesktopDisplayMode(int displayIndex, SDL_DisplayMode *mode);
int SDL_GetCurrentDisplayMode(int displayIndex, SDL_DisplayMode *mode);

SDL_Window *SDL_CreateWindow(const char *title, int x, int y, int w, int h, Uint32 flags);
void SDL_DestroyWindow(SDL_Window *window);
SDL_Surface *SDL_GetWindowSurface(SDL_Window *window);
int SDL_UpdateWindowSurface(SDL_Window *window);
int SDL_UpdateWindowSurfaceRects(SDL_Window *window, const SDL_Rect *rects, int numrects);
void SDL_SetWindowTitle(SDL_Window *window, const char *title);
void SDL_GetWindowSize(SDL_Window *window, int *w, int *h);
void SDL_SetWindowSize(SDL_Window *window, int w, int h);
void SDL_SetWindowPosition(SDL_Window *window, int x, int y);
void SDL_GetWindowPosition(SDL_Window *window, int *x, int *y);
int SDL_SetWindowFullscreen(SDL_Window *window, Uint32 flags);
void SDL_RaiseWindow(SDL_Window *window);
void SDL_ShowWindow(SDL_Window *window);
void SDL_HideWindow(SDL_Window *window);
int SDL_ShowCursor(int toggle);
int SDL_WarpMouseInWindow(SDL_Window *window, int x, int y);

SDL_PixelFormat *SDL_AllocFormat(Uint32 pixel_format);
void SDL_FreeFormat(SDL_PixelFormat *format);
const char *SDL_GetPixelFormatName(Uint32 format);
SDL_bool SDL_PixelFormatEnumToMasks(Uint32 format, int *bpp,
                                    Uint32 *Rmask, Uint32 *Gmask,
                                    Uint32 *Bmask, Uint32 *Amask);
Uint32 SDL_MapRGB(const SDL_PixelFormat *format, Uint8 r, Uint8 g, Uint8 b);
Uint32 SDL_MapRGBA(const SDL_PixelFormat *format, Uint8 r, Uint8 g, Uint8 b, Uint8 a);

SDL_Surface *SDL_CreateRGBSurface(Uint32 flags, int width, int height, int depth,
                                  Uint32 Rmask, Uint32 Gmask, Uint32 Bmask, Uint32 Amask);
SDL_Surface *SDL_CreateRGBSurfaceWithFormat(Uint32 flags, int width, int height,
                                            int depth, Uint32 format);
SDL_Surface *SDL_CreateRGBSurfaceWithFormatFrom(void *pixels, int width, int height,
                                                int depth, int pitch, Uint32 format);
void SDL_FreeSurface(SDL_Surface *surface);
int SDL_LockSurface(SDL_Surface *surface);
void SDL_UnlockSurface(SDL_Surface *surface);
int SDL_FillRect(SDL_Surface *dst, const SDL_Rect *rect, Uint32 color);
int SDL_FillRects(SDL_Surface *dst, const SDL_Rect *rects, int count, Uint32 color);
int SDL_SetSurfaceBlendMode(SDL_Surface *surface, int blendMode);
int SDL_GetSurfaceBlendMode(SDL_Surface *surface, int *blendMode);
int SDL_SetSurfaceColorMod(SDL_Surface *surface, Uint8 r, Uint8 g, Uint8 b);
int SDL_SetSurfaceAlphaMod(SDL_Surface *surface, Uint8 alpha);
int SDL_BlitSurface(SDL_Surface *src, const SDL_Rect *srcrect,
                    SDL_Surface *dst, SDL_Rect *dstrect);
int SDL_BlitScaled(SDL_Surface *src, const SDL_Rect *srcrect,
                   SDL_Surface *dst, SDL_Rect *dstrect);
SDL_Surface *SDL_LoadBMP(const char *file);

/* ------------------------------------------------------------------ */
/* renderer / textures                                                 */

SDL_Renderer *SDL_CreateRenderer(SDL_Window *window, int index, Uint32 flags);
void SDL_DestroyRenderer(SDL_Renderer *renderer);
int SDL_SetRenderDrawColor(SDL_Renderer *renderer, Uint8 r, Uint8 g, Uint8 b, Uint8 a);
int SDL_GetRenderDrawColor(SDL_Renderer *renderer, Uint8 *r, Uint8 *g, Uint8 *b, Uint8 *a);
int SDL_SetRenderDrawBlendMode(SDL_Renderer *renderer, int blendMode);
int SDL_GetRenderDrawBlendMode(SDL_Renderer *renderer, int *blendMode);
int SDL_GetRendererOutputSize(SDL_Renderer *renderer, int *w, int *h);
int SDL_RenderClear(SDL_Renderer *renderer);
int SDL_RenderPresent(SDL_Renderer *renderer);
int SDL_RenderFillRect(SDL_Renderer *renderer, const SDL_Rect *rect);
int SDL_RenderFillRects(SDL_Renderer *renderer, const SDL_Rect *rects, int count);
int SDL_RenderDrawRect(SDL_Renderer *renderer, const SDL_Rect *rect);
int SDL_RenderDrawRects(SDL_Renderer *renderer, const SDL_Rect *rects, int count);
int SDL_RenderDrawPoint(SDL_Renderer *renderer, int x, int y);
int SDL_RenderDrawPoints(SDL_Renderer *renderer, const SDL_Point *points, int count);
int SDL_RenderDrawLine(SDL_Renderer *renderer, int x1, int y1, int x2, int y2);
int SDL_RenderDrawLines(SDL_Renderer *renderer, const SDL_Point *points, int count);
int SDL_RenderCopy(SDL_Renderer *renderer, SDL_Texture *texture,
                   const SDL_Rect *srcrect, const SDL_Rect *dstrect);
int SDL_RenderCopyEx(SDL_Renderer *renderer, SDL_Texture *texture,
                     const SDL_Rect *srcrect, const SDL_Rect *dstrect,
                     double angle, const SDL_Point *center, int flip);
int SDL_RenderReadPixels(SDL_Renderer *renderer, const SDL_Rect *rect,
                         Uint32 format, void *pixels, int pitch);
int SDL_RenderSetLogicalSize(SDL_Renderer *renderer, int w, int h);
int SDL_RenderSetScale(SDL_Renderer *renderer, float scaleX, float scaleY);
void SDL_RenderGetScale(SDL_Renderer *renderer, float *scaleX, float *scaleY);
void SDL_RenderGetLogicalSize(SDL_Renderer *renderer, int *w, int *h);
int SDL_SetRenderTarget(SDL_Renderer *renderer, SDL_Texture *texture);

SDL_Texture *SDL_CreateTexture(SDL_Renderer *renderer, Uint32 format,
                               int access, int w, int h);
SDL_Texture *SDL_CreateTextureFromSurface(SDL_Renderer *renderer, SDL_Surface *surface);
void SDL_DestroyTexture(SDL_Texture *texture);
int SDL_UpdateTexture(SDL_Texture *texture, const SDL_Rect *rect,
                      const void *pixels, int pitch);
int SDL_SetTextureBlendMode(SDL_Texture *texture, int blendMode);
int SDL_GetTextureBlendMode(SDL_Texture *texture, int *blendMode);
int SDL_SetTextureColorMod(SDL_Texture *texture, Uint8 r, Uint8 g, Uint8 b);
int SDL_SetTextureAlphaMod(SDL_Texture *texture, Uint8 alpha);
int SDL_GetTextureAlphaMod(SDL_Texture *texture, Uint8 *alpha);
int SDL_QueryTexture(SDL_Texture *texture, Uint32 *format, int *access,
                     int *w, int *h);

/* ------------------------------------------------------------------ */
/* events / input                                                      */

void SDL_PumpEvents(void);
int SDL_PollEvent(SDL_Event *event);
int SDL_WaitEvent(SDL_Event *event);
int SDL_WaitEventTimeout(SDL_Event *event, int timeout);
int SDL_PushEvent(SDL_Event *event);
void SDL_SetEventFilter(int (*filter)(void *userdata, SDL_Event *event), void *userdata);
void SDL_AddEventWatch(int (*filter)(void *userdata, SDL_Event *event), void *userdata);
void SDL_DelEventWatch(int (*filter)(void *userdata, SDL_Event *event), void *userdata);
Uint8 SDL_EventState(Uint32 type, Uint8 state);
#define SDL_QUERY  -1
#define SDL_IGNORE 0
#define SDL_DISABLE 0
#define SDL_ENABLE 1

Uint8 *SDL_GetKeyboardState(int *numkeys);
SDL_Keymod SDL_GetModState(void);
void SDL_SetModState(SDL_Keymod modstate);
SDL_Keycode SDL_GetKeyFromScancode(SDL_Scancode scancode);
SDL_Scancode SDL_GetScancodeFromKey(SDL_Keycode key);
const char *SDL_GetScancodeName(SDL_Scancode scancode);
const char *SDL_GetKeyName(SDL_Keycode key);
SDL_Keycode SDL_GetKeyFromName(const char *name);
void SDL_StartTextInput(void);
void SDL_StopTextInput(void);
SDL_bool SDL_IsTextInputActive(void);
void SDL_SetTextInputRect(const SDL_Rect *rect);

Uint32 SDL_GetMouseState(int *x, int *y);
Uint32 SDL_GetGlobalMouseState(int *x, int *y);
Uint32 SDL_GetRelativeMouseState(int *x, int *y);
int SDL_SetRelativeMouseMode(SDL_bool enabled);
SDL_bool SDL_GetRelativeMouseMode(void);

#ifdef __cplusplus
}
#endif

#endif /* _SDL_H */
