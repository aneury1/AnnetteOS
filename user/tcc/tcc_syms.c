/*
 * Exported AnnetteOS syscall wrappers for code compiled and run by the
 * in-OS TinyCC driver.  user/include/annette.h implements these as static
 * inline asm for host-compiled programs; TCC-generated programs call these
 * ordinary functions, which are registered with tcc_add_symbol().
 */
#include "prog_include/annette.h"

int sys_write(const char *buf, uint32_t len) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_WRITE), "b"(buf), "c"(len), "d"(0)
                     : "memory");
    return ret;
}

void sys_exit(int code) {
    __asm__ volatile("int $0x80"
                     : : "a"(SYS_EXIT), "b"(code), "c"(0), "d"(0)
                     : "memory");
    for (;;) {}
}

int sys_getchar(void) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_GETCHAR), "b"(0), "c"(0), "d"(0)
                     : "memory");
    return ret;
}

int sys_readline(char *buf, uint32_t max) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_READLINE), "b"(buf), "c"(max), "d"(0)
                     : "memory");
    return ret;
}

uint32_t sys_uptime_ms(void) {
    uint32_t ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_UPTIME), "b"(0), "c"(0), "d"(0));
    return ret;
}

uint32_t sys_ticks(void) {
    uint32_t ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_TICKS), "b"(0), "c"(0), "d"(0));
    return ret;
}

int sys_readfile(const char *name, char *buf, uint32_t max) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_READFILE), "b"(name), "c"(buf), "d"(max)
                     : "memory");
    return ret;
}

int sys_getinfo(annette_sysinfo_t *info) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_GETINFO), "b"(info), "c"(0), "d"(0)
                     : "memory");
    return ret;
}

void sys_sleep_ms(uint32_t ms) {
    __asm__ volatile("int $0x80"
                     : : "a"(SYS_SLEEP), "b"(ms), "c"(0), "d"(0)
                     : "memory");
}

int sys_net_dns(const char *name, uint32_t *ip_out) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_NET_DNS), "b"(name), "c"(ip_out), "d"(0)
                     : "memory");
    return ret;
}

int sys_net_connect(uint32_t ip, uint16_t port, uint32_t timeout_ms) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_NET_CONNECT), "b"(ip), "c"((uint32_t)port), "d"(timeout_ms)
                     : "memory");
    return ret;
}

int sys_net_send(int handle, const void *buf, uint32_t len) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_NET_SEND), "b"(handle), "c"(buf), "d"(len)
                     : "memory");
    return ret;
}

int sys_net_recv(int handle, void *buf, uint32_t max) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_NET_RECV), "b"(handle), "c"(buf), "d"(max)
                     : "memory");
    return ret;
}

int sys_net_close(int handle) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_NET_CLOSE), "b"(handle), "c"(0), "d"(0)
                     : "memory");
    return ret;
}

int sys_gfx_open(gfx_window_t *req) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_GFX_OPEN), "b"(req), "c"(0), "d"(0)
                     : "memory");
    return ret;
}

void sys_gfx_close(int handle) {
    __asm__ volatile("int $0x80"
                     : : "a"(SYS_GFX_CLOSE), "b"(handle), "c"(0), "d"(0)
                     : "memory");
}

int sys_gfx_present(int handle, const void *pixels) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_GFX_PRESENT), "b"(handle), "c"(pixels), "d"(0)
                     : "memory");
    return ret;
}

int sys_gfx_poll(int handle, gfx_event_t *ev) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_GFX_POLL), "b"(handle), "c"(ev), "d"(0)
                     : "memory");
    return ret;
}

int sys_writefile(const char *name, const void *buf, uint32_t len) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_WRITEFILE), "b"(name), "c"(buf), "d"(len)
                     : "memory");
    return ret;
}

int sys_mkdir(const char *path) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_MKDIR), "b"(path), "c"(0), "d"(0)
                     : "memory");
    return ret;
}

int sys_rmdir(const char *path) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_RMDIR), "b"(path), "c"(0), "d"(0)
                     : "memory");
    return ret;
}

int sys_unlink(const char *path) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_UNLINK), "b"(path), "c"(0), "d"(0)
                     : "memory");
    return ret;
}

int sys_readdir(const char *path, void *out, uint32_t max) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_READDIR), "b"(path), "c"(out), "d"(max)
                     : "memory");
    return ret;
}

int sys_stat_path(const char *path, annette_stat_t *st) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_STAT), "b"(path), "c"(st), "d"(0)
                     : "memory");
    return ret;
}

int sys_getcwd(char *buf, uint32_t size) {
    int ret;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(SYS_GETCWD), "b"(buf), "c"(size), "d"(0)
                     : "memory");
    return ret;
}
