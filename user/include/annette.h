#ifndef ANNETTE_H
#define ANNETTE_H

#include <stdint.h>
#include <stddef.h>

#define SYS_EXIT     1
#define SYS_WRITE    2
#define SYS_GETCHAR  3
#define SYS_READLINE 4
#define SYS_UPTIME   5
#define SYS_READFILE 6
#define SYS_GETINFO  7
#define SYS_SLEEP    8
#define SYS_TICKS    9
#define SYS_NET_DNS     10
#define SYS_NET_CONNECT 11
#define SYS_NET_SEND    12
#define SYS_NET_RECV    13
#define SYS_NET_CLOSE   14
#define SYS_GFX_OPEN    15
#define SYS_GFX_CLOSE   16
#define SYS_GFX_PRESENT 17
#define SYS_GFX_POLL    18
#define SYS_WRITEFILE   19
#define SYS_MKDIR       20
#define SYS_RMDIR       21
#define SYS_UNLINK      22
#define SYS_READDIR     23
#define SYS_STAT        24
#define SYS_GETCWD      25

/* Low-level framebuffer/window API used by the SDL2 SDK. */
#define GFX_EV_QUIT            1
#define GFX_EV_KEYDOWN         2
#define GFX_EV_KEYUP           3
#define GFX_EV_MOUSEMOTION     4
#define GFX_EV_MOUSEBUTTONDOWN 5
#define GFX_EV_MOUSEBUTTONUP   6
#define GFX_EV_MOUSEWHEEL      7

typedef struct {
    int32_t width;
    int32_t height;
    const char *title;
    uint32_t flags;
} gfx_window_t;

typedef struct {
    int32_t type;
    int32_t a;
    int32_t b;
    int32_t c;
    int32_t d;
} gfx_event_t;

/* Negative error codes returned by the network syscalls. */
#define NET_ERR_NONIC   -1
#define NET_ERR_TIMEOUT -2
#define NET_ERR_REFUSED -3
#define NET_ERR_NOSLOT  -4
#define NET_ERR_CLOSED  -5
#define NET_ERR_RESET   -6
#define NET_ERR_INVAL   -7
#define NET_ERR_IO      -8

/* Keep in sync with kernel/syscall.c */
typedef struct {
    uint32_t uptime_ms;
    uint32_t ticks;
    uint32_t mem_upper_kb;
    uint32_t video_width;
    uint32_t video_height;
    uint32_t video_bpp;
    uint32_t video_graphics;
    uint32_t initrd_files;
    uint32_t ramfs_files;
    uint32_t ip;
    uint32_t gateway;
    uint32_t dhcp_bound;
    uint32_t heap_total;
    uint32_t heap_used;
    char video_name[40];
    char os_name[16];
    char os_version[8];
} annette_sysinfo_t;

typedef struct {
    uint32_t size;
    uint32_t exists;
    uint32_t is_dir;
    uint32_t is_fat;
} annette_stat_t;

typedef struct {
    char name[32];
    uint32_t size;
    uint32_t is_dir;
} annette_dirent_t;


/* Raw syscalls */
static inline int sys_write(const char *buf, uint32_t len) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_WRITE), "b"(buf), "c"(len), "d"(0)
                     : "memory");
    return ret;
}

static inline void sys_exit(int code) {
    __asm__ volatile("int $0x80"
                     : : "a"(SYS_EXIT), "b"(code), "c"(0), "d"(0)
                     : "memory");
    for (;;) {}
}

static inline int sys_getchar(void) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_GETCHAR), "b"(0), "c"(0), "d"(0)
                     : "memory");
    return ret;
}

static inline int sys_readline(char *buf, uint32_t max) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_READLINE), "b"(buf), "c"(max), "d"(0)
                     : "memory");
    return ret;
}

static inline uint32_t sys_uptime_ms(void) {
    uint32_t ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_UPTIME), "b"(0), "c"(0), "d"(0));
    return ret;
}

static inline uint32_t sys_ticks(void) {
    uint32_t ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_TICKS), "b"(0), "c"(0), "d"(0));
    return ret;
}

static inline int sys_readfile(const char *name, char *buf, uint32_t max) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_READFILE), "b"(name), "c"(buf), "d"(max)
                     : "memory");
    return ret;
}

static inline int sys_getinfo(annette_sysinfo_t *info) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_GETINFO), "b"(info), "c"(0), "d"(0)
                     : "memory");
    return ret;
}

static inline void sys_sleep_ms(uint32_t ms) {
    __asm__ volatile("int $0x80"
                     : : "a"(SYS_SLEEP), "b"(ms), "c"(0), "d"(0)
                     : "memory");
}

static inline int sys_net_dns(const char *name, uint32_t *ip_out) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_NET_DNS), "b"(name), "c"(ip_out), "d"(0)
                     : "memory");
    return ret;
}

static inline int sys_net_connect(uint32_t ip, uint16_t port, uint32_t timeout_ms) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_NET_CONNECT), "b"(ip), "c"((uint32_t)port), "d"(timeout_ms)
                     : "memory");
    return ret;
}

static inline int sys_net_send(int handle, const void *buf, uint32_t len) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_NET_SEND), "b"(handle), "c"(buf), "d"(len)
                     : "memory");
    return ret;
}

static inline int sys_net_recv(int handle, void *buf, uint32_t max) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_NET_RECV), "b"(handle), "c"(buf), "d"(max)
                     : "memory");
    return ret;
}

static inline int sys_net_close(int handle) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_NET_CLOSE), "b"(handle), "c"(0), "d"(0)
                     : "memory");
    return ret;
}

static inline int sys_gfx_open(gfx_window_t *req) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_GFX_OPEN), "b"(req), "c"(0), "d"(0)
                     : "memory");
    return ret;
}

static inline void sys_gfx_close(int handle) {
    __asm__ volatile("int $0x80"
                     : : "a"(SYS_GFX_CLOSE), "b"(handle), "c"(0), "d"(0)
                     : "memory");
}

static inline int sys_gfx_present(int handle, const void *pixels) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_GFX_PRESENT), "b"(handle), "c"(pixels), "d"(0)
                     : "memory");
    return ret;
}

static inline int sys_gfx_poll(int handle, gfx_event_t *ev) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_GFX_POLL), "b"(handle), "c"(ev), "d"(0)
                     : "memory");
    return ret;
}

static inline int sys_writefile(const char *name, const void *buf, uint32_t len) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_WRITEFILE), "b"(name), "c"(buf), "d"(len)
                     : "memory");
    return ret;
}

static inline int sys_mkdir(const char *path) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_MKDIR), "b"(path), "c"(0), "d"(0)
                     : "memory");
    return ret;
}

static inline int sys_rmdir(const char *path) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_RMDIR), "b"(path), "c"(0), "d"(0)
                     : "memory");
    return ret;
}

static inline int sys_unlink(const char *path) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_UNLINK), "b"(path), "c"(0), "d"(0)
                     : "memory");
    return ret;
}

static inline int sys_readdir(const char *path, void *out, uint32_t max) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_READDIR), "b"(path), "c"(out), "d"(max)
                     : "memory");
    return ret;
}

static inline int sys_stat_path(const char *path, annette_stat_t *st) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_STAT), "b"(path), "c"(st), "d"(0)
                     : "memory");
    return ret;
}

static inline int sys_getcwd(char *buf, uint32_t size) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_GETCWD), "b"(buf), "c"(size), "d"(0)
                     : "memory");
    return ret;
}

/* libc helpers (user/lib/libc.c) */
void *malloc(size_t size);
void *calloc(size_t nmemb, size_t size);
void *realloc(void *ptr, size_t size);
void free(void *ptr);
size_t strlen(const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
char *strchr(const char *s, int c);
char *strstr(const char *haystack, const char *needle);
char *strcpy(char *dst, const char *src);
char *strncpy(char *dst, const char *src, size_t n);
void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
int atoi(const char *s);
int putchar(int c);
int puts(const char *s);
int printf(const char *fmt, ...);
int getchar(void);
int readline(char *buf, int max);
void format_ip(uint32_t ip, char *out);

#endif
