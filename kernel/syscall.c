#include "kernel.h"
#include "fs.h"
#include "mm.h"
#include "string.h"
#include "drivers.h"
#include "video.h"
#include "net.h"
#include "tcp.h"
#include "gui.h"
#include "io.h"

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

/* Keep in sync with user/include/annette.h */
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

extern void program_exit_to_kernel(void) __attribute__((noreturn));
extern int program_call(void (*entry)(const char *), const char *args);

static volatile int g_prog_active;
static volatile int g_prog_exit_code;
static prog_out_fn g_out;
static void *g_out_ctx;

static void prog_putc(char c) {
    if (g_out) g_out(g_out_ctx, c);
    else kputchar(c);
}

static void prog_puts(const char *s) {
    while (*s) prog_putc(*s++);
}

static int wait_key(void) {
    if (gui_is_active()) {
        int k;
        while (!program_input_pump(&k)) {
            program_gui_tick();
            hlt();
        }
        return k;
    }
    return keyboard_getchar_blocking();
}

void syscall_dispatch(uint32_t *regs) {
    sti(); /* allow timer/keyboard IRQs and hlt waits inside blocking syscalls */
    uint32_t num = regs[11];  /* eax */
    uint32_t a = regs[8];     /* ebx */
    uint32_t b = regs[10];    /* ecx */
    uint32_t c = regs[9];     /* edx */
    int ret = -1;

    if (!g_prog_active && num != SYS_EXIT) {
        regs[11] = (uint32_t)-1;
        return;
    }

    switch (num) {
    case SYS_EXIT:
        g_prog_exit_code = (int)a;
        program_exit_to_kernel();
        break;
    case SYS_WRITE: {
        /* args: ebx = buffer, ecx = length */
        const char *buf = (const char *)(uintptr_t)a;
        for (uint32_t i = 0; i < b; i++) prog_putc(buf[i]);
        ret = (int)b;
        break;
    }
    case SYS_GETCHAR: {
        int k = wait_key();
        if (k == '\n') prog_putc('\n');
        else if (k == '\b') prog_puts("\b \b");
        else if (k >= 32 && k < 127) prog_putc((char)k);
        ret = k;
        break;
    }
    case SYS_READLINE: {
        char *buf = (char *)(uintptr_t)a;
        uint32_t max = b;
        if (max == 0) { ret = 0; break; }
        uint32_t len = 0;
        for (;;) {
            int k = wait_key();
            if (k == '\n') {
                prog_putc('\n');
                break;
            }
            if (k == '\b') {
                if (len > 0) {
                    len--;
                    prog_puts("\b \b");
                }
                continue;
            }
            if (k >= 32 && k < 127 && len + 1 < max) {
                buf[len++] = (char)k;
                prog_putc((char)k);
            }
        }
        buf[len] = 0;
        ret = (int)len;
        break;
    }
    case SYS_UPTIME:
        ret = (int)timer_ms();
        break;
    case SYS_TICKS:
        ret = (int)timer_ticks();
        break;
    case SYS_READFILE: {
        const char *name = (const char *)(uintptr_t)a;
        char *buf = (char *)(uintptr_t)b;
        uint32_t max = c;
        const file_entry_t *f = fs_find(name);
        if (!f) { ret = -1; break; }
        uint32_t n = MIN(f->size, max);
        memcpy(buf, f->data, n);
        ret = (int)n;
        break;
    }
    case SYS_GETINFO: {
        annette_sysinfo_t *info = (annette_sysinfo_t *)(uintptr_t)a;
        if (!info) { ret = -1; break; }
        memset(info, 0, sizeof(*info));
        info->uptime_ms = timer_ms();
        info->ticks = timer_ticks();
        info->mem_upper_kb = g_mem_upper_kb;
        info->video_width = vinfo.width;
        info->video_height = vinfo.height;
        info->video_bpp = vinfo.bpp;
        info->video_graphics = (uint32_t)vinfo.graphics;
        info->initrd_files = (uint32_t)initrd_count();
        info->ramfs_files = (uint32_t)ramfs_count();
        info->ip = net.ip;
        info->gateway = net.gateway;
        info->dhcp_bound = (uint32_t)net.dhcp_bound;
        heap_stats(&info->heap_total, &info->heap_used, 0);
        strncpy(info->video_name, vinfo.name, sizeof(info->video_name) - 1);
        strncpy(info->os_name, OS_NAME, sizeof(info->os_name) - 1);
        strncpy(info->os_version, OS_VERSION, sizeof(info->os_version) - 1);
        ret = 0;
        break;
    }
    case SYS_SLEEP: {
        uint32_t target = timer_ms() + a;
        while ((int32_t)(timer_ms() - target) < 0) {
            net_poll();
            if (gui_is_active()) program_gui_tick();
            hlt();
        }
        ret = 0;
        break;
    }
    case SYS_NET_DNS: {
        const char *name = (const char *)(uintptr_t)a;
        uint32_t *ip_out = (uint32_t *)(uintptr_t)b;
        if (!name || !ip_out) { ret = TCP_E_INVAL; break; }
        uint32_t ip = 0;
        int rc = net_dns_resolve(name, &ip);
        if (rc == 0) *ip_out = ip;
        ret = rc;
        break;
    }
    case SYS_NET_CONNECT: {
        uint32_t ip = a;
        uint16_t port = (uint16_t)b;
        if (!ip || port == 0) { ret = TCP_E_INVAL; break; }
        ret = net_tcp_connect(ip, port, c);
        break;
    }
    case SYS_NET_SEND: {
        int handle = (int)a;
        const void *buf = (const void *)(uintptr_t)b;
        ret = net_tcp_send(handle, buf, c);
        break;
    }
    case SYS_NET_RECV: {
        int handle = (int)a;
        void *buf = (void *)(uintptr_t)b;
        ret = net_tcp_recv(handle, buf, c);
        break;
    }
    case SYS_NET_CLOSE: {
        ret = net_tcp_close((int)a);
        break;
    }
    default:
        ret = -1;
        break;
    }
    regs[11] = (uint32_t)ret;
}

int program_run(const char *name, const char *args, prog_out_fn out, void *ctx, int *exit_code) {
    if (!name || !name[0]) return -1;
    char fname[64];
    strncpy(fname, name, sizeof(fname) - 1);
    fname[sizeof(fname) - 1] = 0;
    const file_entry_t *f = fs_find(fname);
    if (!f && !strchr(fname, '.')) {
        size_t len = strlen(fname);
        if (len + 5 < sizeof(fname)) {
            strcpy(fname + len, ".bin");
            f = fs_find(fname);
        }
    }
    if (!f) return -1;
    if (f->size == 0 || f->size > PROGRAM_MAX_SIZE) return -2;

    memcpy((void *)(uintptr_t)PROGRAM_LOAD_ADDR, f->data, f->size);
    g_out = out;
    g_out_ctx = ctx;
    g_prog_exit_code = 0;
    g_prog_active = 1;
    program_call((void (*)(const char *))(uintptr_t)PROGRAM_LOAD_ADDR, args ? args : "");
    g_prog_active = 0;
    if (exit_code) *exit_code = g_prog_exit_code;
    return 0;
}
