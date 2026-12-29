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

/* libc helpers (user/lib/libc.c) */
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
