/*
 * AnnetteOS SDL2-compatible software SDK implementation.
 *
 * This single source file is compiled twice:
 *   - into native userland binaries (user/sdl/sdl.c -> build/user/sdl.o)
 *   - into the in-OS TinyCC driver (build/tcc/sdl.o), whose exported symbols
 *     are registered for programs compiled by `tcc`.
 *
 * All rendering is software based.  Window surfaces and textures use the
 * SDL_PIXELFORMAT_ARGB8888 layout (0xAARRGGBB in a 32-bit word); the kernel
 * ignores the alpha byte when presenting a window to the framebuffer.
 */
#include "annette.h"
#include <SDL2/SDL.h>

#define SDL_QUEUE_CAP 64

/* ------------------------------------------------------------------ */
/* errors and small helpers                                            */

static char sdl_error[128];

static void sdl_set_err(const char *msg) {
    if (!msg) msg = "";
    size_t i = 0;
    while (i + 1 < sizeof(sdl_error) && msg[i]) {
        sdl_error[i] = msg[i];
        i++;
    }
    sdl_error[i] = 0;
}

static void sdl_copy_str(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    size_t i = 0;
    if (src) {
        while (i + 1 < cap && src[i]) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = 0;
}

static int clamp_u8(int v) {
    if (v < 0) return 0;
    if (255 < v) return 255;
    return v;
}

static Uint32 pack_argb(Uint8 a, Uint8 r, Uint8 g, Uint8 b) {
    return ((Uint32)a << 24) | ((Uint32)r << 16) | ((Uint32)g << 8) | (Uint32)b;
}

static Uint32 blend_pixel(Uint32 dst, int mode, Uint8 sr, Uint8 sg, Uint8 sb, Uint8 sa) {
    if (mode == SDL_BLENDMODE_NONE || sa == 255)
        return pack_argb(sa, sr, sg, sb);
    if (sa == 0) return dst;
    int dr = (int)((dst >> 16) & 255);
    int dg = (int)((dst >> 8) & 255);
    int db = (int)(dst & 255);
    if (mode == SDL_BLENDMODE_ADD) {
        int r = dr + (int)sr * sa / 255;
        int g = dg + (int)sg * sa / 255;
        int b = db + (int)sb * sa / 255;
        return pack_argb(255, (Uint8)clamp_u8(r), (Uint8)clamp_u8(g), (Uint8)clamp_u8(b));
    }
    if (mode == SDL_BLENDMODE_MOD) {
        int r = dr * (int)sr / 255;
        int g = dg * (int)sg / 255;
        int b = db * (int)sb / 255;
        return pack_argb(255, (Uint8)clamp_u8(r), (Uint8)clamp_u8(g), (Uint8)clamp_u8(b));
    }
    int ia = 255 - (int)sa;
    int r = ((int)sr * sa + dr * ia) / 255;
    int g = ((int)sg * sa + dg * ia) / 255;
    int b = ((int)sb * sa + db * ia) / 255;
    return pack_argb(255, (Uint8)clamp_u8(r), (Uint8)clamp_u8(g), (Uint8)clamp_u8(b));
}

static double sdl_sin(double x) {
    const double pi = 3.141592653589793;
    const double twopi = 6.283185307179586;
    while (x > pi) x -= twopi;
    while (x < -pi) x += twopi;
    double term = x, sum = x;
    for (int i = 1; i < 12; i++) {
        term *= -(x * x) / (double)((2 * i) * (2 * i + 1));
        sum += term;
    }
    return sum;
}

static double sdl_cos(double x) {
    const double pi = 3.141592653589793;
    const double twopi = 6.283185307179586;
    while (x > pi) x -= twopi;
    while (x < -pi) x += twopi;
    double term = 1.0, sum = 1.0;
    for (int i = 1; i < 12; i++) {
        term *= -(x * x) / (double)((2 * i - 1) * (2 * i));
        sum += term;
    }
    return sum;
}

/* ------------------------------------------------------------------ */
/* pixel format / surfaces                                             */

struct SDL_Palette {
    int ncolors;
    SDL_Color *colors;
    Uint32 version;
    int refcount;
};

typedef struct {
    SDL_Surface pub;
    int owned_pixels;
    int blend;
    Uint8 rmod, gmod, bmod, amod;
} SurfaceImpl;

static SDL_PixelFormat *format_alloc(Uint32 fmt) {
    SDL_PixelFormat *f = (SDL_PixelFormat *)malloc(sizeof(SDL_PixelFormat));
    if (!f) return NULL;
    memset(f, 0, sizeof(*f));
    f->format = fmt ? fmt : SDL_PIXELFORMAT_ARGB8888;
    f->BitsPerPixel = 32;
    f->BytesPerPixel = 4;
    f->Rmask = 0x00FF0000u;
    f->Gmask = 0x0000FF00u;
    f->Bmask = 0x000000FFu;
    f->Amask = 0xFF000000u;
    f->Rshift = 16; f->Gshift = 8; f->Bshift = 0; f->Ashift = 24;
    f->refcount = 1;
    return f;
}

SDL_PixelFormat *SDL_AllocFormat(Uint32 pixel_format) {
    SDL_PixelFormat *f = format_alloc(pixel_format);
    if (!f) sdl_set_err("out of memory");
    return f;
}

void SDL_FreeFormat(SDL_PixelFormat *format) {
    if (format) free(format);
}

const char *SDL_GetPixelFormatName(Uint32 format) {
    if (format == SDL_PIXELFORMAT_ARGB8888) return "SDL_PIXELFORMAT_ARGB8888";
    if (format == SDL_PIXELFORMAT_RGBA8888) return "SDL_PIXELFORMAT_RGBA8888";
    if (format == SDL_PIXELFORMAT_ABGR8888) return "SDL_PIXELFORMAT_ABGR8888";
    if (format == SDL_PIXELFORMAT_RGB888) return "SDL_PIXELFORMAT_RGB888";
    return "SDL_PIXELFORMAT_UNKNOWN";
}

SDL_bool SDL_PixelFormatEnumToMasks(Uint32 format, int *bpp,
                                    Uint32 *Rmask, Uint32 *Gmask,
                                    Uint32 *Bmask, Uint32 *Amask) {
    (void)format;
    if (bpp) *bpp = 32;
    if (Rmask) *Rmask = 0x00FF0000u;
    if (Gmask) *Gmask = 0x0000FF00u;
    if (Bmask) *Bmask = 0x000000FFu;
    if (Amask) *Amask = 0xFF000000u;
    return SDL_TRUE;
}

Uint32 SDL_MapRGB(const SDL_PixelFormat *format, Uint8 r, Uint8 g, Uint8 b) {
    (void)format;
    return pack_argb(255, r, g, b);
}

Uint32 SDL_MapRGBA(const SDL_PixelFormat *format, Uint8 r, Uint8 g, Uint8 b, Uint8 a) {
    (void)format;
    return pack_argb(a, r, g, b);
}

static SDL_Surface *surface_create_impl(int w, int h, Uint32 fmt, Uint32 flags,
                                        void *external_pixels, int external_pitch) {
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) {
        sdl_set_err("invalid surface dimensions");
        return NULL;
    }
    SurfaceImpl *si = (SurfaceImpl *)malloc(sizeof(SurfaceImpl));
    if (!si) {
        sdl_set_err("out of memory");
        return NULL;
    }
    memset(si, 0, sizeof(*si));
    si->pub.format = format_alloc(fmt);
    if (!si->pub.format) {
        free(si);
        sdl_set_err("out of memory");
        return NULL;
    }
    si->pub.flags = flags;
    si->pub.w = w;
    si->pub.h = h;
    si->pub.pitch = external_pixels ? (external_pitch ? external_pitch : w * 4) : w * 4;
    si->pub.clip_rect.x = 0;
    si->pub.clip_rect.y = 0;
    si->pub.clip_rect.w = w;
    si->pub.clip_rect.h = h;
    if (external_pixels) {
        si->pub.pixels = external_pixels;
        si->owned_pixels = 0;
    } else {
        size_t bytes = (size_t)w * (size_t)h * 4u;
        void *p = malloc(bytes);
        if (!p) {
            free(si->pub.format);
            free(si);
            sdl_set_err("out of memory");
            return NULL;
        }
        memset(p, 0, bytes);
        si->pub.pixels = p;
        si->owned_pixels = 1;
    }
    si->blend = SDL_BLENDMODE_NONE;
    si->rmod = si->gmod = si->bmod = si->amod = 255;
    return &si->pub;
}

SDL_Surface *SDL_CreateRGBSurfaceWithFormat(Uint32 flags, int width, int height,
                                            int depth, Uint32 format) {
    (void)depth;
    return surface_create_impl(width, height, format, flags, NULL, 0);
}

SDL_Surface *SDL_CreateRGBSurfaceWithFormatFrom(void *pixels, int width, int height,
                                                int depth, int pitch, Uint32 format) {
    (void)depth;
    if (!pixels) {
        sdl_set_err("NULL pixel buffer");
        return NULL;
    }
    return surface_create_impl(width, height, format, 0, pixels, pitch);
}

SDL_Surface *SDL_CreateRGBSurface(Uint32 flags, int width, int height, int depth,
                                  Uint32 Rmask, Uint32 Gmask, Uint32 Bmask, Uint32 Amask) {
    (void)Rmask; (void)Gmask; (void)Bmask; (void)Amask;
    return SDL_CreateRGBSurfaceWithFormat(flags, width, height, depth,
                                          SDL_PIXELFORMAT_ARGB8888);
}

void SDL_FreeSurface(SDL_Surface *surface) {
    if (!surface) return;
    SurfaceImpl *si = (SurfaceImpl *)surface;
    if (si->owned_pixels && surface->pixels) free(surface->pixels);
    if (surface->format) free(surface->format);
    free(si);
}

int SDL_LockSurface(SDL_Surface *surface) { return surface ? 0 : -1; }
void SDL_UnlockSurface(SDL_Surface *surface) { (void)surface; }

int SDL_SetSurfaceBlendMode(SDL_Surface *surface, int blendMode) {
    if (!surface) return -1;
    ((SurfaceImpl *)surface)->blend = blendMode;
    return 0;
}

int SDL_GetSurfaceBlendMode(SDL_Surface *surface, int *blendMode) {
    if (!surface || !blendMode) return -1;
    *blendMode = ((SurfaceImpl *)surface)->blend;
    return 0;
}

int SDL_SetSurfaceColorMod(SDL_Surface *surface, Uint8 r, Uint8 g, Uint8 b) {
    if (!surface) return -1;
    SurfaceImpl *si = (SurfaceImpl *)surface;
    si->rmod = r; si->gmod = g; si->bmod = b;
    return 0;
}

int SDL_SetSurfaceAlphaMod(SDL_Surface *surface, Uint8 alpha) {
    if (!surface) return -1;
    ((SurfaceImpl *)surface)->amod = alpha;
    return 0;
}

int SDL_FillRect(SDL_Surface *dst, const SDL_Rect *rect, Uint32 color) {
    if (!dst || !dst->pixels) return -1;
    int x = 0, y = 0, w = dst->w, h = dst->h;
    if (rect) {
        x = rect->x; y = rect->y; w = rect->w; h = rect->h;
    }
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > dst->w) w = dst->w - x;
    if (y + h > dst->h) h = dst->h - y;
    if (w <= 0 || h <= 0) return 0;
    for (int row = 0; row < h; row++) {
        Uint32 *p = (Uint32 *)((Uint8 *)dst->pixels + (size_t)(y + row) * (size_t)dst->pitch) + x;
        for (int col = 0; col < w; col++) p[col] = color;
    }
    return 0;
}

int SDL_FillRects(SDL_Surface *dst, const SDL_Rect *rects, int count, Uint32 color) {
    if (!rects) return -1;
    for (int i = 0; i < count; i++)
        if (SDL_FillRect(dst, &rects[i], color) < 0) return -1;
    return 0;
}

static void surface_blit_impl(SDL_Surface *src, const SDL_Rect *srcrect,
                              SDL_Surface *dst, SDL_Rect *dstrect, int scaled) {
    SurfaceImpl *ssi = (SurfaceImpl *)src;
    SDL_Rect sr = { 0, 0, src->w, src->h };
    if (srcrect) sr = *srcrect;
    if (sr.x < 0) { sr.w += sr.x; sr.x = 0; }
    if (sr.y < 0) { sr.h += sr.y; sr.y = 0; }
    if (sr.x + sr.w > src->w) sr.w = src->w - sr.x;
    if (sr.y + sr.h > src->h) sr.h = src->h - sr.y;
    if (sr.w <= 0 || sr.h <= 0) return;

    int dx = 0, dy = 0, dw = sr.w, dh = sr.h;
    if (dstrect) {
        dx = dstrect->x;
        dy = dstrect->y;
        if (scaled) {
            if (dstrect->w > 0) dw = dstrect->w;
            if (dstrect->h > 0) dh = dstrect->h;
        }
    }
    if (dw <= 0 || dh <= 0) return;

    int clip_x0 = 0, clip_y0 = 0, clip_x1 = dst->w, clip_y1 = dst->h;
    if (dx < clip_x0) clip_x0 = dx;
    if (dy < clip_y0) clip_y0 = dy;
    if (dx + dw > clip_x1) clip_x1 = dx + dw;
    if (dy + dh > clip_y1) clip_y1 = dy + dh;
    if (clip_x0 < 0) clip_x0 = 0;
    if (clip_y0 < 0) clip_y0 = 0;
    if (clip_x1 > dst->w) clip_x1 = dst->w;
    if (clip_y1 > dst->h) clip_y1 = dst->h;

    int out_w = clip_x1 - clip_x0;
    int out_h = clip_y1 - clip_y0;
    if (out_w <= 0 || out_h <= 0) return;

    int raw = (ssi->blend == SDL_BLENDMODE_NONE &&
               ssi->rmod == 255 && ssi->gmod == 255 && ssi->bmod == 255 && ssi->amod == 255);
    for (int py = clip_y0; py < clip_y1; py++) {
        int sy = sr.y + ((py - dy) * sr.h) / dh;
        if (sy < 0) sy = 0;
        if (sy >= src->h) sy = src->h - 1;
        Uint32 *drow = (Uint32 *)((Uint8 *)dst->pixels + (size_t)py * (size_t)dst->pitch);
        Uint32 *srow = (Uint32 *)((Uint8 *)src->pixels + (size_t)sy * (size_t)src->pitch);
        for (int px = clip_x0; px < clip_x1; px++) {
            int sx = sr.x + ((px - dx) * sr.w) / dw;
            if (sx < 0) sx = 0;
            if (sx >= src->w) sx = src->w - 1;
            Uint32 sp = srow[sx];
            if (raw) {
                drow[px] = sp;
            } else {
                Uint8 a = (Uint8)(((sp >> 24) & 255) * ssi->amod / 255);
                Uint8 r = (Uint8)(((sp >> 16) & 255) * ssi->rmod / 255);
                Uint8 g = (Uint8)(((sp >> 8) & 255) * ssi->gmod / 255);
                Uint8 b = (Uint8)((sp & 255) * ssi->bmod / 255);
                if (ssi->blend == SDL_BLENDMODE_NONE)
                    drow[px] = pack_argb(a, r, g, b);
                else
                    drow[px] = blend_pixel(drow[px], ssi->blend, r, g, b, a);
            }
        }
    }
    if (dstrect) {
        dstrect->x = clip_x0;
        dstrect->y = clip_y0;
        dstrect->w = out_w;
        dstrect->h = out_h;
    }
}

int SDL_BlitSurface(SDL_Surface *src, const SDL_Rect *srcrect,
                    SDL_Surface *dst, SDL_Rect *dstrect) {
    if (!src || !dst || !src->pixels || !dst->pixels) return -1;
    surface_blit_impl(src, srcrect, dst, dstrect, 0);
    return 0;
}

int SDL_BlitScaled(SDL_Surface *src, const SDL_Rect *srcrect,
                   SDL_Surface *dst, SDL_Rect *dstrect) {
    if (!src || !dst || !src->pixels || !dst->pixels) return -1;
    SDL_Rect full = { 0, 0, dst->w, dst->h };
    SDL_Rect *dr = dstrect ? dstrect : &full;
    surface_blit_impl(src, srcrect, dst, dr, 1);
    if (!dstrect) dstrect = NULL;
    return 0;
}

static Uint32 rd32le(const Uint8 *p) {
    return (Uint32)p[0] | ((Uint32)p[1] << 8) | ((Uint32)p[2] << 16) | ((Uint32)p[3] << 24);
}

static Uint16 rd16le(const Uint8 *p) {
    return (Uint16)((Uint16)p[0] | ((Uint16)p[1] << 8));
}

SDL_Surface *SDL_LoadBMP(const char *file) {
    if (!file) {
        sdl_set_err("NULL filename");
        return NULL;
    }
    const int max_file = 1024 * 1024;
    Uint8 *buf = (Uint8 *)malloc((size_t)max_file);
    if (!buf) {
        sdl_set_err("out of memory");
        return NULL;
    }
    int n = sys_readfile(file, (char *)buf, (uint32_t)max_file);
    if (n < 54 || buf[0] != 'B' || buf[1] != 'M') {
        free(buf);
        sdl_set_err("not a BMP file");
        return NULL;
    }
    Uint32 off = rd32le(buf + 10);
    Sint32 w = (Sint32)rd32le(buf + 18);
    Sint32 hraw = (Sint32)rd32le(buf + 22);
    Uint16 planes = rd16le(buf + 26);
    Uint16 bpp = rd16le(buf + 28);
    Uint32 comp = rd32le(buf + 30);
    int topdown = hraw < 0;
    int h = topdown ? -hraw : hraw;
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096 || planes != 1 ||
        (bpp != 24 && bpp != 32) || comp != 0) {
        free(buf);
        sdl_set_err("unsupported BMP format");
        return NULL;
    }
    Uint32 stride = (((Uint32)w * bpp + 31u) / 32u) * 4u;
    if (off > (Uint32)n || stride > ((Uint32)n - off) / (Uint32)h) {
        free(buf);
        sdl_set_err("truncated BMP file");
        return NULL;
    }
    SDL_Surface *surf = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!surf) {
        free(buf);
        return NULL;
    }
    for (int y = 0; y < h; y++) {
        const Uint8 *src = buf + off + (Uint32)y * stride;
        int out_y = topdown ? y : (h - 1 - y);
        Uint32 *dst = (Uint32 *)((Uint8 *)surf->pixels + (size_t)out_y * (size_t)surf->pitch);
        for (int x = 0; x < w; x++) {
            const Uint8 *p = src + (size_t)x * (bpp / 8);
            Uint8 b = p[0], g = p[1], r = p[2];
            Uint8 a = (bpp == 32) ? p[3] : 255;
            if (bpp == 32 && a == 0) a = 255; /* common BMP alpha-byte quirk */
            dst[x] = pack_argb(a, r, g, b);
        }
    }
    free(buf);
    return surf;
}

/* ------------------------------------------------------------------ */
/* windows, events and input                                           */

struct SDL_Window {
    int handle;
    int w, h;
    SDL_Surface *surface;
    Uint32 flags;
    Uint32 id;
    char title[64];
};

struct SDL_Texture {
    int w, h;
    Uint32 *pixels;
    int blend;
    Uint8 rmod, gmod, bmod, amod;
};

struct SDL_Renderer {
    SDL_Window *window;
    Uint8 r, g, b, a;
    int blend;
    int logical_w, logical_h;
    float scale_x, scale_y;
    SDL_Texture *target;
};

static Uint32 sdl_init_flags;
static SDL_Window *g_window;
static SDL_Renderer *g_renderer;
static Uint8 key_state[SDL_NUM_SCANCODES];
static int text_input_active = 1;
static int relative_mouse_mode;
static Uint32 mouse_buttons;
static int mouse_x, mouse_y;
static int mouse_rel_x, mouse_rel_y;
static int event_ignore;
static SDL_Event event_queue[SDL_QUEUE_CAP];
static int event_qh, event_qt, event_qc;

static int queue_push(const SDL_Event *ev) {
    if (event_qc >= SDL_QUEUE_CAP) return 0;
    event_queue[event_qt] = *ev;
    event_qt = (event_qt + 1) % SDL_QUEUE_CAP;
    event_qc++;
    return 1;
}

static int queue_pop(SDL_Event *ev) {
    if (event_qc <= 0) return 0;
    *ev = event_queue[event_qh];
    event_qh = (event_qh + 1) % SDL_QUEUE_CAP;
    event_qc--;
    return 1;
}

const char *SDL_GetError(void) { return sdl_error; }
void SDL_ClearError(void) { sdl_error[0] = 0; }
int SDL_SetError(const char *fmt, ...) { sdl_set_err(fmt ? fmt : ""); return -1; }

void SDL_Log(const char *fmt, ...) {
    if (fmt) printf("%s\n", fmt);
}
void SDL_LogSetPriority(int category, int priority) { (void)category; (void)priority; }

void SDL_GetVersion(SDL_version *ver) {
    if (!ver) return;
    ver->major = SDL_MAJOR_VERSION;
    ver->minor = SDL_MINOR_VERSION;
    ver->patch = SDL_PATCHLEVEL;
}
const char *SDL_GetRevision(void) { return "AnnetteOS SDL2-compatible SDK"; }

int SDL_Init(Uint32 flags) {
    sdl_init_flags |= flags & SDL_INIT_EVERYTHING;
    sdl_set_err("");
    return 0;
}

int SDL_InitSubSystem(Uint32 flags) { return SDL_Init(flags); }
void SDL_QuitSubSystem(Uint32 flags) { sdl_init_flags &= ~(flags & SDL_INIT_EVERYTHING); }

void SDL_Quit(void) {
    if (g_renderer) SDL_DestroyRenderer(g_renderer);
    if (g_window) SDL_DestroyWindow(g_window);
    sdl_init_flags = 0;
    event_qh = event_qt = event_qc = 0;
    memset(key_state, 0, sizeof(key_state));
    mouse_buttons = 0;
}

Uint32 SDL_WasInit(Uint32 flags) {
    if (flags == 0) return sdl_init_flags;
    return sdl_init_flags & flags;
}

void SDL_Delay(Uint32 ms) { sys_sleep_ms(ms); }
Uint32 SDL_GetTicks(void) { return sys_uptime_ms(); }
Uint64 SDL_GetTicks64(void) { return (Uint64)sys_uptime_ms(); }
Uint64 SDL_GetPerformanceCounter(void) { return (Uint64)sys_uptime_ms() * 1000u; }
Uint64 SDL_GetPerformanceFrequency(void) { return 1000000u; }

const char *SDL_GetCurrentVideoDriver(void) { return "annette"; }
int SDL_GetNumVideoDisplays(void) { return 1; }

int SDL_GetDesktopDisplayMode(int displayIndex, SDL_DisplayMode *mode) {
    if (displayIndex != 0 || !mode) return -1;
    annette_sysinfo_t info;
    memset(&info, 0, sizeof(info));
    sys_getinfo(&info);
    mode->format = SDL_PIXELFORMAT_ARGB8888;
    mode->w = info.video_graphics ? (int)info.video_width : 640;
    mode->h = info.video_graphics ? (int)info.video_height : 480;
    mode->refresh_rate = 60;
    mode->driverdata = NULL;
    return 0;
}

int SDL_GetCurrentDisplayMode(int displayIndex, SDL_DisplayMode *mode) {
    return SDL_GetDesktopDisplayMode(displayIndex, mode);
}

SDL_Window *SDL_CreateWindow(const char *title, int x, int y, int w, int h, Uint32 flags) {
    (void)x; (void)y;
    if (g_window) {
        sdl_set_err("only one SDL window is supported");
        return NULL;
    }
    if (w <= 0 || h <= 0) {
        sdl_set_err("invalid window size");
        return NULL;
    }
    if (w > 2048) w = 2048;
    if (h > 2048) h = 2048;
    gfx_window_t req;
    req.width = w;
    req.height = h;
    req.title = title ? title : "SDL Window";
    req.flags = flags;
    int handle = sys_gfx_open(&req);
    if (handle < 0) {
        sdl_set_err("could not open graphics window");
        return NULL;
    }
    SDL_Window *win = (SDL_Window *)malloc(sizeof(SDL_Window));
    if (!win) {
        sys_gfx_close(handle);
        sdl_set_err("out of memory");
        return NULL;
    }
    memset(win, 0, sizeof(*win));
    win->handle = handle;
    win->w = req.width;
    win->h = req.height;
    win->flags = flags;
    win->id = 1;
    sdl_copy_str(win->title, sizeof(win->title), title ? title : "SDL Window");
    win->surface = surface_create_impl(win->w, win->h, SDL_PIXELFORMAT_ARGB8888, 0, NULL, 0);
    if (!win->surface) {
        sys_gfx_close(handle);
        free(win);
        return NULL;
    }
    SDL_FillRect(win->surface, NULL, pack_argb(255, 0, 0, 0));
    g_window = win;
    mouse_x = win->w / 2;
    mouse_y = win->h / 2;
    mouse_rel_x = mouse_rel_y = 0;
    mouse_buttons = 0;
    memset(key_state, 0, sizeof(key_state));
    event_qh = event_qt = event_qc = 0;
    return win;
}

void SDL_DestroyWindow(SDL_Window *window) {
    if (!window) return;
    if (g_renderer && g_renderer->window == window) SDL_DestroyRenderer(g_renderer);
    if (g_window == window) g_window = NULL;
    if (window->surface) SDL_FreeSurface(window->surface);
    sys_gfx_close(window->handle);
    free(window);
}

SDL_Surface *SDL_GetWindowSurface(SDL_Window *window) {
    return window ? window->surface : NULL;
}

int SDL_UpdateWindowSurface(SDL_Window *window) {
    if (!window || !window->surface) return -1;
    return sys_gfx_present(window->handle, window->surface->pixels) < 0 ? -1 : 0;
}

int SDL_UpdateWindowSurfaceRects(SDL_Window *window, const SDL_Rect *rects, int numrects) {
    (void)rects; (void)numrects;
    return SDL_UpdateWindowSurface(window);
}

void SDL_SetWindowTitle(SDL_Window *window, const char *title) {
    if (window) sdl_copy_str(window->title, sizeof(window->title), title ? title : "");
}

void SDL_GetWindowSize(SDL_Window *window, int *w, int *h) {
    if (w) *w = window ? window->w : 0;
    if (h) *h = window ? window->h : 0;
}

void SDL_SetWindowSize(SDL_Window *window, int w, int h) { (void)window; (void)w; (void)h; }
void SDL_SetWindowPosition(SDL_Window *window, int x, int y) { (void)window; (void)x; (void)y; }
void SDL_GetWindowPosition(SDL_Window *window, int *x, int *y) {
    (void)window;
    if (x) *x = 0;
    if (y) *y = 0;
}
int SDL_SetWindowFullscreen(SDL_Window *window, Uint32 flags) { (void)window; (void)flags; return 0; }
void SDL_RaiseWindow(SDL_Window *window) { (void)window; }
void SDL_ShowWindow(SDL_Window *window) { (void)window; }
void SDL_HideWindow(SDL_Window *window) { (void)window; }
int SDL_ShowCursor(int toggle) { (void)toggle; return 1; }
int SDL_WarpMouseInWindow(SDL_Window *window, int x, int y) {
    (void)window;
    mouse_x = x; mouse_y = y;
    return 0;
}

/* ------------------------------------------------------------------ */
/* textures and renderer                                               */

SDL_Texture *SDL_CreateTexture(SDL_Renderer *renderer, Uint32 format,
                               int access, int w, int h) {
    (void)format; (void)access;
    if (!renderer) {
        sdl_set_err("no renderer");
        return NULL;
    }
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096) {
        sdl_set_err("invalid texture size");
        return NULL;
    }
    SDL_Texture *t = (SDL_Texture *)malloc(sizeof(SDL_Texture));
    if (!t) {
        sdl_set_err("out of memory");
        return NULL;
    }
    memset(t, 0, sizeof(*t));
    t->w = w;
    t->h = h;
    t->pixels = (Uint32 *)malloc((size_t)w * (size_t)h * 4u);
    if (!t->pixels) {
        free(t);
        sdl_set_err("out of memory");
        return NULL;
    }
    memset(t->pixels, 0, (size_t)w * (size_t)h * 4u);
    t->blend = SDL_BLENDMODE_NONE;
    t->rmod = t->gmod = t->bmod = t->amod = 255;
    return t;
}

SDL_Texture *SDL_CreateTextureFromSurface(SDL_Renderer *renderer, SDL_Surface *surface) {
    if (!renderer || !surface) return NULL;
    SDL_Texture *t = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
                                       SDL_TEXTUREACCESS_STATIC, surface->w, surface->h);
    if (!t) return NULL;
    for (int y = 0; y < surface->h; y++) {
        const Uint32 *s = (const Uint32 *)((const Uint8 *)surface->pixels +
                                           (size_t)y * (size_t)surface->pitch);
        Uint32 *d = t->pixels + (size_t)y * (size_t)t->w;
        for (int x = 0; x < surface->w; x++) d[x] = s[x];
    }
    return t;
}

void SDL_DestroyTexture(SDL_Texture *texture) {
    if (!texture) return;
    if (texture->pixels) free(texture->pixels);
    free(texture);
}

int SDL_UpdateTexture(SDL_Texture *texture, const SDL_Rect *rect,
                      const void *pixels, int pitch) {
    if (!texture || !texture->pixels || !pixels) return -1;
    int x = 0, y = 0, w = texture->w, h = texture->h;
    if (rect) {
        x = rect->x; y = rect->y; w = rect->w; h = rect->h;
    }
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > texture->w) w = texture->w - x;
    if (y + h > texture->h) h = texture->h - y;
    if (w <= 0 || h <= 0) return 0;
    if (pitch <= 0) pitch = w * 4;
    for (int row = 0; row < h; row++) {
        const Uint8 *s = (const Uint8 *)pixels + (size_t)row * (size_t)pitch;
        Uint32 *d = texture->pixels + (size_t)(y + row) * (size_t)texture->w + x;
        memcpy(d, s, (size_t)w * 4u);
    }
    return 0;
}

int SDL_SetTextureBlendMode(SDL_Texture *texture, int blendMode) {
    if (!texture) return -1;
    texture->blend = blendMode;
    return 0;
}
int SDL_GetTextureBlendMode(SDL_Texture *texture, int *blendMode) {
    if (!texture || !blendMode) return -1;
    *blendMode = texture->blend;
    return 0;
}
int SDL_SetTextureColorMod(SDL_Texture *texture, Uint8 r, Uint8 g, Uint8 b) {
    if (!texture) return -1;
    texture->rmod = r; texture->gmod = g; texture->bmod = b;
    return 0;
}
int SDL_SetTextureAlphaMod(SDL_Texture *texture, Uint8 alpha) {
    if (!texture) return -1;
    texture->amod = alpha;
    return 0;
}
int SDL_GetTextureAlphaMod(SDL_Texture *texture, Uint8 *alpha) {
    if (!texture || !alpha) return -1;
    *alpha = texture->amod;
    return 0;
}
int SDL_QueryTexture(SDL_Texture *texture, Uint32 *format, int *access,
                     int *w, int *h) {
    if (!texture) return -1;
    if (format) *format = SDL_PIXELFORMAT_ARGB8888;
    if (access) *access = SDL_TEXTUREACCESS_STREAMING;
    if (w) *w = texture->w;
    if (h) *h = texture->h;
    return 0;
}

SDL_Renderer *SDL_CreateRenderer(SDL_Window *window, int index, Uint32 flags) {
    (void)index; (void)flags;
    if (!window) {
        sdl_set_err("no window");
        return NULL;
    }
    if (g_renderer) {
        sdl_set_err("only one SDL renderer is supported");
        return NULL;
    }
    SDL_Renderer *r = (SDL_Renderer *)malloc(sizeof(SDL_Renderer));
    if (!r) {
        sdl_set_err("out of memory");
        return NULL;
    }
    memset(r, 0, sizeof(*r));
    r->window = window;
    r->r = r->g = r->b = 0;
    r->a = 255;
    r->blend = SDL_BLENDMODE_NONE;
    r->scale_x = r->scale_y = 1.0f;
    g_renderer = r;
    return r;
}

void SDL_DestroyRenderer(SDL_Renderer *renderer) {
    if (!renderer) return;
    if (g_renderer == renderer) g_renderer = NULL;
    free(renderer);
}

int SDL_SetRenderDrawColor(SDL_Renderer *renderer, Uint8 r, Uint8 g, Uint8 b, Uint8 a) {
    if (!renderer) return -1;
    renderer->r = r; renderer->g = g; renderer->b = b; renderer->a = a;
    return 0;
}

int SDL_GetRenderDrawColor(SDL_Renderer *renderer, Uint8 *r, Uint8 *g, Uint8 *b, Uint8 *a) {
    if (!renderer) return -1;
    if (r) *r = renderer->r;
    if (g) *g = renderer->g;
    if (b) *b = renderer->b;
    if (a) *a = renderer->a;
    return 0;
}

int SDL_SetRenderDrawBlendMode(SDL_Renderer *renderer, int blendMode) {
    if (!renderer) return -1;
    renderer->blend = blendMode;
    return 0;
}

int SDL_GetRenderDrawBlendMode(SDL_Renderer *renderer, int *blendMode) {
    if (!renderer || !blendMode) return -1;
    *blendMode = renderer->blend;
    return 0;
}

int SDL_GetRendererOutputSize(SDL_Renderer *renderer, int *w, int *h) {
    if (!renderer || !renderer->window || !renderer->window->surface) return -1;
    if (w) *w = renderer->window->surface->w;
    if (h) *h = renderer->window->surface->h;
    return 0;
}

int SDL_SetRenderTarget(SDL_Renderer *renderer, SDL_Texture *texture) {
    if (!renderer) return -1;
    if (texture) {
        sdl_set_err("render targets are not supported");
        return -1;
    }
    renderer->target = NULL;
    return 0;
}

static SDL_Surface *renderer_surface(SDL_Renderer *r) {
    return (r && r->window) ? r->window->surface : NULL;
}

static void renderer_effective_scale(SDL_Renderer *r, double *sx, double *sy) {
    SDL_Surface *s = renderer_surface(r);
    if (!r || !s) {
        *sx = *sy = 1.0;
        return;
    }
    if (r->logical_w > 0 && r->logical_h > 0) {
        *sx = (double)s->w / (double)r->logical_w;
        *sy = (double)s->h / (double)r->logical_h;
    } else {
        *sx = r->scale_x > 0 ? (double)r->scale_x : 1.0;
        *sy = r->scale_y > 0 ? (double)r->scale_y : 1.0;
    }
}

static int scale_coord(double v) {
    return v >= 0.0 ? (int)(v + 0.0001) : (int)(v - 0.0001);
}

int SDL_RenderSetLogicalSize(SDL_Renderer *renderer, int w, int h) {
    if (!renderer) return -1;
    if (w <= 0 || h <= 0) {
        renderer->logical_w = renderer->logical_h = 0;
    } else {
        renderer->logical_w = w;
        renderer->logical_h = h;
    }
    return 0;
}

int SDL_RenderSetScale(SDL_Renderer *renderer, float scaleX, float scaleY) {
    if (!renderer) return -1;
    renderer->logical_w = renderer->logical_h = 0;
    renderer->scale_x = scaleX > 0 ? scaleX : 1.0f;
    renderer->scale_y = scaleY > 0 ? scaleY : 1.0f;
    return 0;
}

void SDL_RenderGetScale(SDL_Renderer *renderer, float *scaleX, float *scaleY) {
    double sx = 1.0, sy = 1.0;
    if (renderer) renderer_effective_scale(renderer, &sx, &sy);
    if (scaleX) *scaleX = (float)sx;
    if (scaleY) *scaleY = (float)sy;
}

void SDL_RenderGetLogicalSize(SDL_Renderer *renderer, int *w, int *h) {
    if (w) *w = renderer ? renderer->logical_w : 0;
    if (h) *h = renderer ? renderer->logical_h : 0;
}

static void put_render_pixel(SDL_Renderer *r, SDL_Surface *s, int x, int y) {
    if (!s || !s->pixels || x < 0 || y < 0 || x >= s->w || y >= s->h) return;
    Uint32 color = pack_argb(r->a, r->r, r->g, r->b);
    Uint32 *row = (Uint32 *)((Uint8 *)s->pixels + (size_t)y * (size_t)s->pitch);
    if (r->blend == SDL_BLENDMODE_NONE)
        row[x] = color;
    else
        row[x] = blend_pixel(row[x], r->blend, r->r, r->g, r->b, r->a);
}

int SDL_RenderClear(SDL_Renderer *renderer) {
    SDL_Surface *s = renderer_surface(renderer);
    if (!s) return -1;
    Uint32 color = pack_argb(renderer->a, renderer->r, renderer->g, renderer->b);
    return SDL_FillRect(s, NULL, color);
}

int SDL_RenderPresent(SDL_Renderer *renderer) {
    if (!renderer || !renderer->window) return -1;
    return SDL_UpdateWindowSurface(renderer->window);
}

int SDL_RenderFillRect(SDL_Renderer *renderer, const SDL_Rect *rect) {
    SDL_Surface *s = renderer_surface(renderer);
    if (!s) return -1;
    if (!rect) return SDL_RenderClear(renderer);
    double sx, sy;
    renderer_effective_scale(renderer, &sx, &sy);
    int x1 = scale_coord(rect->x * sx);
    int y1 = scale_coord(rect->y * sy);
    int x2 = scale_coord((rect->x + rect->w) * sx);
    int y2 = scale_coord((rect->y + rect->h) * sy);
    if (x1 > x2) { int t = x1; x1 = x2; x2 = t; }
    if (y1 > y2) { int t = y1; y1 = y2; y2 = t; }
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 > s->w) x2 = s->w;
    if (y2 > s->h) y2 = s->h;
    if (x2 <= x1 || y2 <= y1) return 0;

    Uint32 color = pack_argb(renderer->a, renderer->r, renderer->g, renderer->b);
    if (renderer->blend == SDL_BLENDMODE_NONE) {
        for (int y = y1; y < y2; y++) {
            Uint32 *row = (Uint32 *)((Uint8 *)s->pixels + (size_t)y * (size_t)s->pitch);
            for (int x = x1; x < x2; x++) row[x] = color;
        }
    } else {
        for (int y = y1; y < y2; y++)
            for (int x = x1; x < x2; x++)
                put_render_pixel(renderer, s, x, y);
    }
    return 0;
}

int SDL_RenderFillRects(SDL_Renderer *renderer, const SDL_Rect *rects, int count) {
    if (!rects) return -1;
    for (int i = 0; i < count; i++)
        if (SDL_RenderFillRect(renderer, &rects[i]) < 0) return -1;
    return 0;
}

int SDL_RenderDrawPoint(SDL_Renderer *renderer, int x, int y) {
    SDL_Surface *s = renderer_surface(renderer);
    if (!s) return -1;
    double sx, sy;
    renderer_effective_scale(renderer, &sx, &sy);
    put_render_pixel(renderer, s, scale_coord(x * sx), scale_coord(y * sy));
    return 0;
}

int SDL_RenderDrawPoints(SDL_Renderer *renderer, const SDL_Point *points, int count) {
    if (!points) return -1;
    for (int i = 0; i < count; i++)
        if (SDL_RenderDrawPoint(renderer, points[i].x, points[i].y) < 0) return -1;
    return 0;
}

static void render_line_physical(SDL_Renderer *r, SDL_Surface *s,
                                 int x0, int y0, int x1, int y1) {
    int dx = x1 - x0, dy = y1 - y0;
    int adx = dx < 0 ? -dx : dx;
    int ady = dy < 0 ? -dy : dy;
    int stepx = x0 < x1 ? 1 : -1;
    int stepy = y0 < y1 ? 1 : -1;
    int err = adx - ady;
    for (;;) {
        put_render_pixel(r, s, x0, y0);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 > -ady) { err -= ady; x0 += stepx; }
        if (e2 < adx) { err += adx; y0 += stepy; }
    }
}

int SDL_RenderDrawLine(SDL_Renderer *renderer, int x1, int y1, int x2, int y2) {
    SDL_Surface *s = renderer_surface(renderer);
    if (!s) return -1;
    double sx, sy;
    renderer_effective_scale(renderer, &sx, &sy);
    render_line_physical(renderer, s,
                         scale_coord(x1 * sx), scale_coord(y1 * sy),
                         scale_coord(x2 * sx), scale_coord(y2 * sy));
    return 0;
}

int SDL_RenderDrawLines(SDL_Renderer *renderer, const SDL_Point *points, int count) {
    if (!points || count <= 0) return count < 0 ? -1 : 0;
    for (int i = 1; i < count; i++)
        if (SDL_RenderDrawLine(renderer, points[i - 1].x, points[i - 1].y,
                               points[i].x, points[i].y) < 0) return -1;
    return 0;
}

int SDL_RenderDrawRect(SDL_Renderer *renderer, const SDL_Rect *rect) {
    if (!renderer) return -1;
    if (!rect) return 0;
    int x = rect->x, y = rect->y, w = rect->w, h = rect->h;
    if (w <= 0 || h <= 0) return 0;
    if (SDL_RenderDrawLine(renderer, x, y, x + w - 1, y) < 0) return -1;
    if (SDL_RenderDrawLine(renderer, x + w - 1, y, x + w - 1, y + h - 1) < 0) return -1;
    if (SDL_RenderDrawLine(renderer, x + w - 1, y + h - 1, x, y + h - 1) < 0) return -1;
    if (SDL_RenderDrawLine(renderer, x, y + h - 1, x, y) < 0) return -1;
    return 0;
}

int SDL_RenderDrawRects(SDL_Renderer *renderer, const SDL_Rect *rects, int count) {
    if (!rects) return -1;
    for (int i = 0; i < count; i++)
        if (SDL_RenderDrawRect(renderer, &rects[i]) < 0) return -1;
    return 0;
}

static void render_sample_texture(SDL_Renderer *r, SDL_Surface *s, SDL_Texture *t,
                                  int dx, int dy, int u, int v) {
    if (u < 0 || v < 0 || u >= t->w || v >= t->h) return;
    if (dx < 0 || dy < 0 || dx >= s->w || dy >= s->h) return;
    Uint32 sp = t->pixels[(size_t)v * (size_t)t->w + (size_t)u];
    Uint8 sr = (Uint8)(((sp >> 16) & 255) * t->rmod / 255);
    Uint8 sg = (Uint8)(((sp >> 8) & 255) * t->gmod / 255);
    Uint8 sb = (Uint8)((sp & 255) * t->bmod / 255);
    Uint8 sa = (Uint8)(((sp >> 24) & 255) * t->amod / 255);
    Uint32 *row = (Uint32 *)((Uint8 *)s->pixels + (size_t)dy * (size_t)s->pitch);
    int mode = t->blend != SDL_BLENDMODE_NONE ? t->blend : r->blend;
    if (mode == SDL_BLENDMODE_NONE) {
        row[dx] = pack_argb(sa, sr, sg, sb);
    } else {
        row[dx] = blend_pixel(row[dx], mode, sr, sg, sb, sa);
    }
}

static void render_copy_simple(SDL_Renderer *r, SDL_Surface *s, SDL_Texture *t,
                               const SDL_Rect *src, int dx, int dy, int dw, int dh,
                               int flip) {
    int clip_x0 = dx < 0 ? 0 : dx;
    int clip_y0 = dy < 0 ? 0 : dy;
    int clip_x1 = dx + dw > s->w ? s->w : dx + dw;
    int clip_y1 = dy + dh > s->h ? s->h : dy + dh;
    if (clip_x1 <= clip_x0 || clip_y1 <= clip_y0) return;
    for (int py = clip_y0; py < clip_y1; py++) {
        int v = src->y + ((py - dy) * src->h) / dh;
        if (v < 0) v = 0;
        if (v >= src->h) v = src->h - 1;
        if (flip & SDL_FLIP_VERTICAL) v = src->y + src->h - 1 - (v - src->y);
        for (int px = clip_x0; px < clip_x1; px++) {
            int u = src->x + ((px - dx) * src->w) / dw;
            if (u < 0) u = 0;
            if (u >= src->w) u = src->w - 1;
            if (flip & SDL_FLIP_HORIZONTAL) u = src->x + src->w - 1 - (u - src->x);
            render_sample_texture(r, s, t, px, py, u, v);
        }
    }
}

static void render_copy_rotated(SDL_Renderer *r, SDL_Surface *s, SDL_Texture *t,
                                const SDL_Rect *src, int dx, int dy, int dw, int dh,
                                double angle, const SDL_Point *center, int flip) {
    double rad = angle * 3.141592653589793 / 180.0;
    double co = sdl_cos(rad), si = sdl_sin(rad);
    double ccx = (double)dx + (double)dw / 2.0;
    double ccy = (double)dy + (double)dh / 2.0;
    if (center) {
        double sx, sy;
        renderer_effective_scale(r, &sx, &sy);
        ccx = (double)dx + (double)center->x * sx;
        ccy = (double)dy + (double)center->y * sy;
    }
    double hw = (double)dw / 2.0, hh = (double)dh / 2.0;
    double minx = 1e30, maxx = -1e30, miny = 1e30, maxy = -1e30;
    double corners[4][2] = {
        { -hw, -hh }, { hw, -hh }, { hw, hh }, { -hw, hh }
    };
    for (int i = 0; i < 4; i++) {
        double rx = corners[i][0] * co - corners[i][1] * si;
        double ry = corners[i][0] * si + corners[i][1] * co;
        double px = ccx + rx, py = ccy + ry;
        if (px < minx) minx = px;
        if (px > maxx) maxx = px;
        if (py < miny) miny = py;
        if (py > maxy) maxy = py;
    }
    int ix0 = scale_coord(minx) - 1;
    int iy0 = scale_coord(miny) - 1;
    int ix1 = scale_coord(maxx) + 1;
    int iy1 = scale_coord(maxy) + 1;
    if (ix0 < 0) ix0 = 0;
    if (iy0 < 0) iy0 = 0;
    if (ix1 > s->w) ix1 = s->w;
    if (iy1 > s->h) iy1 = s->h;
    for (int py = iy0; py < iy1; py++) {
        for (int px = ix0; px < ix1; px++) {
            double vx = (double)px + 0.5 - ccx;
            double vy = (double)py + 0.5 - ccy;
            double lx = vx * co + vy * si;
            double ly = -vx * si + vy * co;
            if (lx < -hw || lx >= hw || ly < -hh || ly >= hh) continue;
            double fu = (lx + hw) / (double)dw;
            double fv = (ly + hh) / (double)dh;
            int u = src->x + (int)(fu * (double)src->w);
            int v = src->y + (int)(fv * (double)src->h);
            if (u < src->x) u = src->x;
            if (u >= src->x + src->w) u = src->x + src->w - 1;
            if (v < src->y) v = src->y;
            if (v >= src->y + src->h) v = src->y + src->h - 1;
            if (flip & SDL_FLIP_HORIZONTAL) u = src->x + src->w - 1 - (u - src->x);
            if (flip & SDL_FLIP_VERTICAL) v = src->y + src->h - 1 - (v - src->y);
            render_sample_texture(r, s, t, px, py, u, v);
        }
    }
}

int SDL_RenderCopyEx(SDL_Renderer *renderer, SDL_Texture *texture,
                     const SDL_Rect *srcrect, const SDL_Rect *dstrect,
                     double angle, const SDL_Point *center, int flip) {
    SDL_Surface *s = renderer_surface(renderer);
    if (!s || !texture || !texture->pixels) return -1;
    SDL_Rect src = { 0, 0, texture->w, texture->h };
    if (srcrect) src = *srcrect;
    if (src.x < 0) { src.w += src.x; src.x = 0; }
    if (src.y < 0) { src.h += src.y; src.y = 0; }
    if (src.x + src.w > texture->w) src.w = texture->w - src.x;
    if (src.y + src.h > texture->h) src.h = texture->h - src.y;
    if (src.w <= 0 || src.h <= 0) return 0;

    double sx, sy;
    renderer_effective_scale(renderer, &sx, &sy);
    int dx = 0, dy = 0, dw, dh;
    if (dstrect) {
        dx = scale_coord(dstrect->x * sx);
        dy = scale_coord(dstrect->y * sy);
        int x2 = scale_coord((dstrect->x + dstrect->w) * sx);
        int y2 = scale_coord((dstrect->y + dstrect->h) * sy);
        dw = x2 - dx;
        dh = y2 - dy;
    } else {
        dw = (renderer->logical_w > 0) ? (int)(renderer->logical_w * sx) : s->w;
        dh = (renderer->logical_h > 0) ? (int)(renderer->logical_h * sy) : s->h;
    }
    if (dw <= 0 || dh <= 0) return 0;
    if (angle == 0.0) {
        render_copy_simple(renderer, s, texture, &src, dx, dy, dw, dh, flip);
    } else {
        render_copy_rotated(renderer, s, texture, &src, dx, dy, dw, dh, angle, center, flip);
    }
    return 0;
}

int SDL_RenderCopy(SDL_Renderer *renderer, SDL_Texture *texture,
                   const SDL_Rect *srcrect, const SDL_Rect *dstrect) {
    return SDL_RenderCopyEx(renderer, texture, srcrect, dstrect, 0.0, NULL, SDL_FLIP_NONE);
}

int SDL_RenderReadPixels(SDL_Renderer *renderer, const SDL_Rect *rect,
                         Uint32 format, void *pixels, int pitch) {
    (void)format;
    SDL_Surface *s = renderer_surface(renderer);
    if (!s || !pixels) return -1;
    int x = 0, y = 0, w = s->w, h = s->h;
    if (rect) {
        x = rect->x; y = rect->y; w = rect->w; h = rect->h;
    }
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > s->w) w = s->w - x;
    if (y + h > s->h) h = s->h - y;
    if (w <= 0 || h <= 0) return 0;
    if (pitch <= 0) pitch = w * 4;
    for (int row = 0; row < h; row++) {
        const Uint32 *src = (const Uint32 *)((const Uint8 *)s->pixels +
                                             (size_t)(y + row) * (size_t)s->pitch) + x;
        Uint8 *dst = (Uint8 *)pixels + (size_t)row * (size_t)pitch;
        memcpy(dst, src, (size_t)w * 4u);
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* event queue                                                         */

static void map_key(int k, SDL_Keycode *sym, SDL_Scancode *sc) {
    *sym = k;
    *sc = SDL_SCANCODE_UNKNOWN;
    if (k >= 'A' && k <= 'Z') {
        *sym = k - 'A' + 'a';
        *sc = SDL_SCANCODE_A + (k - 'A');
        return;
    }
    if (k >= 'a' && k <= 'z') {
        *sym = k;
        *sc = SDL_SCANCODE_A + (k - 'a');
        return;
    }
    if (k >= '1' && k <= '9') { *sc = SDL_SCANCODE_1 + (k - '1'); return; }
    if (k == '0') { *sc = SDL_SCANCODE_0; return; }
    switch (k) {
    case '\r': case '\n': *sym = SDLK_RETURN; *sc = SDL_SCANCODE_RETURN; break;
    case 27: *sym = SDLK_ESCAPE; *sc = SDL_SCANCODE_ESCAPE; break;
    case 8: *sym = SDLK_BACKSPACE; *sc = SDL_SCANCODE_BACKSPACE; break;
    case '\t': *sym = SDLK_TAB; *sc = SDL_SCANCODE_TAB; break;
    case ' ': *sym = SDLK_SPACE; *sc = SDL_SCANCODE_SPACE; break;
    case 127: *sym = SDLK_DELETE; *sc = SDL_SCANCODE_DELETE; break;
    case '-': *sc = SDL_SCANCODE_MINUS; break;
    case '=': *sc = SDL_SCANCODE_EQUALS; break;
    case '[': *sc = SDL_SCANCODE_LEFTBRACKET; break;
    case ']': *sc = SDL_SCANCODE_RIGHTBRACKET; break;
    case '\\': *sc = SDL_SCANCODE_BACKSLASH; break;
    case ';': *sc = SDL_SCANCODE_SEMICOLON; break;
    case '\'': *sc = SDL_SCANCODE_APOSTROPHE; break;
    case '`': *sc = SDL_SCANCODE_GRAVE; break;
    case ',': *sc = SDL_SCANCODE_COMMA; break;
    case '.': *sc = SDL_SCANCODE_PERIOD; break;
    case '/': *sc = SDL_SCANCODE_SLASH; break;
    case '!': *sc = SDL_SCANCODE_1; break;
    case '@': *sc = SDL_SCANCODE_2; break;
    case '#': *sc = SDL_SCANCODE_3; break;
    case '$': *sc = SDL_SCANCODE_4; break;
    case '%': *sc = SDL_SCANCODE_5; break;
    case '^': *sc = SDL_SCANCODE_6; break;
    case '&': *sc = SDL_SCANCODE_7; break;
    case '*': *sc = SDL_SCANCODE_8; break;
    case '(': *sc = SDL_SCANCODE_9; break;
    case ')': *sc = SDL_SCANCODE_0; break;
    case '_': *sc = SDL_SCANCODE_MINUS; break;
    case '+': *sc = SDL_SCANCODE_EQUALS; break;
    case '{': *sc = SDL_SCANCODE_LEFTBRACKET; break;
    case '}': *sc = SDL_SCANCODE_RIGHTBRACKET; break;
    case '|': *sc = SDL_SCANCODE_BACKSLASH; break;
    case ':': *sc = SDL_SCANCODE_SEMICOLON; break;
    case '"': *sc = SDL_SCANCODE_APOSTROPHE; break;
    case '~': *sc = SDL_SCANCODE_GRAVE; break;
    case '<': *sc = SDL_SCANCODE_COMMA; break;
    case '>': *sc = SDL_SCANCODE_PERIOD; break;
    case '?': *sc = SDL_SCANCODE_SLASH; break;
    case 0x101: *sym = SDLK_UP; *sc = SDL_SCANCODE_UP; break;
    case 0x102: *sym = SDLK_DOWN; *sc = SDL_SCANCODE_DOWN; break;
    case 0x103: *sym = SDLK_LEFT; *sc = SDL_SCANCODE_LEFT; break;
    case 0x104: *sym = SDLK_RIGHT; *sc = SDL_SCANCODE_RIGHT; break;
    case 0x105: *sym = SDLK_F1; *sc = SDL_SCANCODE_F1; break;
    case 0x106: *sym = SDLK_F2; *sc = SDL_SCANCODE_F2; break;
    case 0x107: *sym = SDLK_F3; *sc = SDL_SCANCODE_F3; break;
    case 0x108: *sym = SDLK_F4; *sc = SDL_SCANCODE_F4; break;
    case 0x109: *sym = SDLK_HOME; *sc = SDL_SCANCODE_HOME; break;
    case 0x10A: *sym = SDLK_END; *sc = SDL_SCANCODE_END; break;
    case 0x10B: *sym = SDLK_PAGEUP; *sc = SDL_SCANCODE_PAGEUP; break;
    case 0x10C: *sym = SDLK_PAGEDOWN; *sc = SDL_SCANCODE_PAGEDOWN; break;
    case 0x10D: *sym = SDLK_DELETE; *sc = SDL_SCANCODE_DELETE; break;
    default: break;
    }
}

static void pump_one_kernel_event(const gfx_event_t *kev) {
    SDL_Event e;
    memset(&e, 0, sizeof(e));
    if (kev->type == GFX_EV_KEYDOWN || kev->type == GFX_EV_KEYUP) {
        int down = (kev->type == GFX_EV_KEYDOWN);
        SDL_Keycode sym;
        SDL_Scancode sc;
        map_key(kev->a, &sym, &sc);
        if (sc >= 0 && sc < SDL_NUM_SCANCODES) key_state[sc] = down ? 1 : 0;
        e.type = down ? SDL_KEYDOWN : SDL_KEYUP;
        e.key.timestamp = SDL_GetTicks();
        e.key.windowID = g_window ? g_window->id : 0;
        e.key.state = down ? SDL_PRESSED : SDL_RELEASED;
        e.key.repeat = 0;
        e.key.keysym.scancode = sc;
        e.key.keysym.sym = sym;
        e.key.keysym.mod = 0;
        e.key.keysym.unused = 0;
        queue_push(&e);
        if (down && text_input_active && kev->a >= 32 && kev->a < 127) {
            SDL_Event te;
            memset(&te, 0, sizeof(te));
            te.type = SDL_TEXTINPUT;
            te.text.timestamp = e.key.timestamp;
            te.text.windowID = e.key.windowID;
            te.text.text[0] = (char)kev->a;
            te.text.text[1] = 0;
            queue_push(&te);
        }
    } else if (kev->type == GFX_EV_MOUSEMOTION) {
        mouse_x = kev->a;
        mouse_y = kev->b;
        mouse_rel_x += kev->c;
        mouse_rel_y += kev->d;
        e.type = SDL_MOUSEMOTION;
        e.motion.timestamp = SDL_GetTicks();
        e.motion.windowID = g_window ? g_window->id : 0;
        e.motion.which = 0;
        e.motion.state = mouse_buttons;
        e.motion.x = kev->a;
        e.motion.y = kev->b;
        e.motion.xrel = kev->c;
        e.motion.yrel = kev->d;
        queue_push(&e);
    } else if (kev->type == GFX_EV_MOUSEBUTTONDOWN || kev->type == GFX_EV_MOUSEBUTTONUP) {
        int down = (kev->type == GFX_EV_MOUSEBUTTONDOWN);
        int btn = kev->a;
        Uint32 mask = (btn >= 1 && btn <= 8) ? (1u << (btn - 1)) : 0;
        if (down) mouse_buttons |= mask;
        else mouse_buttons &= ~mask;
        mouse_x = kev->b;
        mouse_y = kev->c;
        e.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
        e.button.timestamp = SDL_GetTicks();
        e.button.windowID = g_window ? g_window->id : 0;
        e.button.which = 0;
        e.button.button = (Uint8)btn;
        e.button.state = down ? SDL_PRESSED : SDL_RELEASED;
        e.button.clicks = 1;
        e.button.x = kev->b;
        e.button.y = kev->c;
        queue_push(&e);
    } else if (kev->type == GFX_EV_QUIT) {
        e.type = SDL_QUIT;
        e.common.timestamp = SDL_GetTicks();
        queue_push(&e);
    }
}

void SDL_PumpEvents(void) {
    if (!g_window) return;
    while (event_qc <= SDL_QUEUE_CAP - 2) {
        gfx_event_t kev;
        int r = sys_gfx_poll(g_window->handle, &kev);
        if (r <= 0) break;
        pump_one_kernel_event(&kev);
    }
}

int SDL_PollEvent(SDL_Event *event) {
    SDL_PumpEvents();
    if (!event) return event_qc > 0 ? 1 : 0;
    return queue_pop(event);
}

int SDL_WaitEventTimeout(SDL_Event *event, int timeout) {
    Uint32 start = SDL_GetTicks();
    for (;;) {
        if (SDL_PollEvent(event)) return 1;
        if (timeout == 0) return 0;
        if (timeout > 0 && (int)(SDL_GetTicks() - start) >= timeout) return 0;
        sys_sleep_ms(1);
    }
}

int SDL_WaitEvent(SDL_Event *event) {
    for (;;) {
        if (SDL_PollEvent(event)) return 1;
        sys_sleep_ms(1);
    }
}

int SDL_PushEvent(SDL_Event *event) {
    if (!event) return 0;
    return queue_push(event) ? 1 : 0;
}

void SDL_SetEventFilter(int (*filter)(void *userdata, SDL_Event *event), void *userdata) {
    (void)filter; (void)userdata;
}
void SDL_AddEventWatch(int (*filter)(void *userdata, SDL_Event *event), void *userdata) {
    (void)filter; (void)userdata;
}
void SDL_DelEventWatch(int (*filter)(void *userdata, SDL_Event *event), void *userdata) {
    (void)filter; (void)userdata;
}
Uint8 SDL_EventState(Uint32 type, Uint8 state) {
    (void)type;
    int prev = event_ignore ? SDL_IGNORE : SDL_ENABLE;
    event_ignore = (state == SDL_IGNORE || state == SDL_DISABLE);
    return (Uint8)prev;
}

Uint8 *SDL_GetKeyboardState(int *numkeys) {
    if (numkeys) *numkeys = SDL_NUM_SCANCODES;
    return key_state;
}
SDL_Keymod SDL_GetModState(void) { return KMOD_NONE; }
void SDL_SetModState(SDL_Keymod modstate) { (void)modstate; }

SDL_Keycode SDL_GetKeyFromScancode(SDL_Scancode scancode) {
    if (scancode >= SDL_SCANCODE_A && scancode <= SDL_SCANCODE_Z)
        return SDLK_a + (scancode - SDL_SCANCODE_A);
    if (scancode >= SDL_SCANCODE_1 && scancode <= SDL_SCANCODE_9)
        return SDLK_1 + (scancode - SDL_SCANCODE_1);
    if (scancode == SDL_SCANCODE_0) return SDLK_0;
    switch (scancode) {
    case SDL_SCANCODE_RETURN: return SDLK_RETURN;
    case SDL_SCANCODE_ESCAPE: return SDLK_ESCAPE;
    case SDL_SCANCODE_BACKSPACE: return SDLK_BACKSPACE;
    case SDL_SCANCODE_TAB: return SDLK_TAB;
    case SDL_SCANCODE_SPACE: return SDLK_SPACE;
    case SDL_SCANCODE_DELETE: return SDLK_DELETE;
    case SDL_SCANCODE_UP: return SDLK_UP;
    case SDL_SCANCODE_DOWN: return SDLK_DOWN;
    case SDL_SCANCODE_LEFT: return SDLK_LEFT;
    case SDL_SCANCODE_RIGHT: return SDLK_RIGHT;
    case SDL_SCANCODE_F1: return SDLK_F1;
    case SDL_SCANCODE_F2: return SDLK_F2;
    case SDL_SCANCODE_F3: return SDLK_F3;
    case SDL_SCANCODE_F4: return SDLK_F4;
    case SDL_SCANCODE_HOME: return SDLK_HOME;
    case SDL_SCANCODE_END: return SDLK_END;
    case SDL_SCANCODE_PAGEUP: return SDLK_PAGEUP;
    case SDL_SCANCODE_PAGEDOWN: return SDLK_PAGEDOWN;
    default: return SDLK_UNKNOWN;
    }
}

SDL_Scancode SDL_GetScancodeFromKey(SDL_Keycode key) {
    if (key >= 'a' && key <= 'z') return SDL_SCANCODE_A + (key - 'a');
    if (key >= 'A' && key <= 'Z') return SDL_SCANCODE_A + (key - 'A');
    if (key >= '1' && key <= '9') return SDL_SCANCODE_1 + (key - '1');
    if (key == '0') return SDL_SCANCODE_0;
    switch (key) {
    case SDLK_RETURN: return SDL_SCANCODE_RETURN;
    case SDLK_ESCAPE: return SDL_SCANCODE_ESCAPE;
    case SDLK_BACKSPACE: return SDL_SCANCODE_BACKSPACE;
    case SDLK_TAB: return SDL_SCANCODE_TAB;
    case SDLK_SPACE: return SDL_SCANCODE_SPACE;
    case SDLK_DELETE: return SDL_SCANCODE_DELETE;
    case SDLK_UP: return SDL_SCANCODE_UP;
    case SDLK_DOWN: return SDL_SCANCODE_DOWN;
    case SDLK_LEFT: return SDL_SCANCODE_LEFT;
    case SDLK_RIGHT: return SDL_SCANCODE_RIGHT;
    case SDLK_F1: return SDL_SCANCODE_F1;
    case SDLK_F2: return SDL_SCANCODE_F2;
    case SDLK_F3: return SDL_SCANCODE_F3;
    case SDLK_F4: return SDL_SCANCODE_F4;
    case SDLK_HOME: return SDL_SCANCODE_HOME;
    case SDLK_END: return SDL_SCANCODE_END;
    case SDLK_PAGEUP: return SDL_SCANCODE_PAGEUP;
    case SDLK_PAGEDOWN: return SDL_SCANCODE_PAGEDOWN;
    default: return SDL_SCANCODE_UNKNOWN;
    }
}

const char *SDL_GetScancodeName(SDL_Scancode scancode) {
    SDL_Keycode k = SDL_GetKeyFromScancode(scancode);
    switch (k) {
    case SDLK_RETURN: return "Return";
    case SDLK_ESCAPE: return "Escape";
    case SDLK_BACKSPACE: return "Backspace";
    case SDLK_TAB: return "Tab";
    case SDLK_SPACE: return "Space";
    case SDLK_DELETE: return "Delete";
    case SDLK_UP: return "Up";
    case SDLK_DOWN: return "Down";
    case SDLK_LEFT: return "Left";
    case SDLK_RIGHT: return "Right";
    case SDLK_F1: return "F1";
    case SDLK_F2: return "F2";
    case SDLK_F3: return "F3";
    case SDLK_F4: return "F4";
    default:
        if (k >= 'a' && k <= 'z') {
            static char name[2];
            name[0] = (char)k;
            name[1] = 0;
            return name;
        }
        if (k >= '0' && k <= '9') {
            static char digit[2];
            digit[0] = (char)k;
            digit[1] = 0;
            return digit;
        }
        return "Unknown";
    }
}

const char *SDL_GetKeyName(SDL_Keycode key) {
    SDL_Scancode sc = SDL_GetScancodeFromKey(key);
    if (sc != SDL_SCANCODE_UNKNOWN) return SDL_GetScancodeName(sc);
    static char other[2];
    if (key >= 32 && key < 127) {
        other[0] = (char)key;
        other[1] = 0;
        return other;
    }
    return "Unknown";
}

SDL_Keycode SDL_GetKeyFromName(const char *name) {
    if (!name) return SDLK_UNKNOWN;
    if (name[0] && !name[1]) return (SDL_Keycode)(unsigned char)name[0];
    if (!strcmp(name, "return") || !strcmp(name, "enter")) return SDLK_RETURN;
    if (!strcmp(name, "escape") || !strcmp(name, "esc")) return SDLK_ESCAPE;
    if (!strcmp(name, "space")) return SDLK_SPACE;
    if (!strcmp(name, "up")) return SDLK_UP;
    if (!strcmp(name, "down")) return SDLK_DOWN;
    if (!strcmp(name, "left")) return SDLK_LEFT;
    if (!strcmp(name, "right")) return SDLK_RIGHT;
    if (!strcmp(name, "f1")) return SDLK_F1;
    if (!strcmp(name, "f2")) return SDLK_F2;
    if (!strcmp(name, "f3")) return SDLK_F3;
    if (!strcmp(name, "f4")) return SDLK_F4;
    return SDLK_UNKNOWN;
}

void SDL_StartTextInput(void) { text_input_active = 1; }
void SDL_StopTextInput(void) { text_input_active = 0; }
SDL_bool SDL_IsTextInputActive(void) { return text_input_active ? SDL_TRUE : SDL_FALSE; }
void SDL_SetTextInputRect(const SDL_Rect *rect) { (void)rect; }

Uint32 SDL_GetMouseState(int *x, int *y) {
    if (x) *x = mouse_x;
    if (y) *y = mouse_y;
    return mouse_buttons;
}

Uint32 SDL_GetGlobalMouseState(int *x, int *y) {
    return SDL_GetMouseState(x, y);
}

Uint32 SDL_GetRelativeMouseState(int *x, int *y) {
    if (x) *x = mouse_rel_x;
    if (y) *y = mouse_rel_y;
    mouse_rel_x = mouse_rel_y = 0;
    return mouse_buttons;
}

int SDL_SetRelativeMouseMode(SDL_bool enabled) {
    relative_mouse_mode = enabled ? 1 : 0;
    mouse_rel_x = mouse_rel_y = 0;
    return 0;
}

SDL_bool SDL_GetRelativeMouseMode(void) {
    return relative_mouse_mode ? SDL_TRUE : SDL_FALSE;
}
