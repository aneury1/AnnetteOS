#include "kernel.h"
#include "fs.h"
#include "mm.h"
#include "string.h"
#include "drivers.h"
#include "video.h"
#include "net.h"
#include "tcp.h"
#include "gui.h"
#include "gfx.h"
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

static const char *resolve_user_path(const char *in, char *buf, size_t bufsz) {
    if (!in) return NULL;
    if (fs_normalize_path(in, fs_get_cwd(), buf, bufsz) != 0) return NULL;
    return buf;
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
        char pathbuf[FS_PATH_MAX];
        const char *name = resolve_user_path((const char *)(uintptr_t)a,
                                             pathbuf, sizeof(pathbuf));
        char *buf = (char *)(uintptr_t)b;
        uint32_t max = c;
        uint32_t n = 0;
        if (!name || fs_read(name, buf, max, &n) != 0) { ret = -1; break; }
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
    case SYS_GFX_OPEN:
        ret = gfx_open((gfx_window_t *)(uintptr_t)a);
        break;
    case SYS_GFX_CLOSE:
        gfx_close((int)a);
        ret = 0;
        break;
    case SYS_GFX_PRESENT:
        ret = gfx_present((int)a, (const void *)(uintptr_t)b);
        break;
    case SYS_GFX_POLL:
        ret = gfx_poll((int)a, (gfx_event_t *)(uintptr_t)b);
        break;
    case SYS_WRITEFILE: {
        char pathbuf[FS_PATH_MAX];
        const char *name = resolve_user_path((const char *)(uintptr_t)a,
                                             pathbuf, sizeof(pathbuf));
        const void *buf = (const void *)(uintptr_t)b;
        uint32_t len = c;
        if (!name || (len && !buf)) { ret = -1; break; }
        ret = fs_write_file(name, buf, len);
        break;
    }
    case SYS_MKDIR: {
        char pathbuf[FS_PATH_MAX];
        const char *path = resolve_user_path((const char *)(uintptr_t)a,
                                             pathbuf, sizeof(pathbuf));
        ret = path ? fs_mkdir(path) : -1;
        break;
    }
    case SYS_RMDIR: {
        char pathbuf[FS_PATH_MAX];
        const char *path = resolve_user_path((const char *)(uintptr_t)a,
                                             pathbuf, sizeof(pathbuf));
        ret = path ? fs_rmdir(path) : -1;
        break;
    }
    case SYS_UNLINK: {
        char pathbuf[FS_PATH_MAX];
        const char *path = resolve_user_path((const char *)(uintptr_t)a,
                                             pathbuf, sizeof(pathbuf));
        ret = path ? fs_remove(path) : -1;
        break;
    }
    case SYS_READDIR: {
        char pathbuf[FS_PATH_MAX];
        const char *path = resolve_user_path((const char *)(uintptr_t)a,
                                             pathbuf, sizeof(pathbuf));
        fs_dirent_t *out = (fs_dirent_t *)(uintptr_t)b;
        int max = (int)c;
        ret = path ? fs_readdir(path, out, max) : -1;
        break;
    }
    case SYS_STAT: {
        char pathbuf[FS_PATH_MAX];
        const char *path = resolve_user_path((const char *)(uintptr_t)a,
                                             pathbuf, sizeof(pathbuf));
        fs_info_t *out = (fs_info_t *)(uintptr_t)b;
        if (!path || !out) { ret = -1; break; }
        ret = fs_get_info(path, out);
        break;
    }
    case SYS_GETCWD: {
        char *buf = (char *)(uintptr_t)a;
        uint32_t size = b;
        if (!buf || size == 0) { ret = -1; break; }
        const char *cwd = fs_get_cwd();
        size_t n = strlen(cwd);
        if (n + 1 > size) { ret = -1; break; }
        memcpy(buf, cwd, n + 1);
        ret = 0;
        break;
    }
    default:
        ret = -1;
        break;
    }
    regs[11] = (uint32_t)ret;
}

static uint16_t elf_rd16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t elf_rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Load a static ELF32 i386 executable at its PT_LOAD virtual addresses. */
static int load_elf32(const uint8_t *data, uint32_t size, uint32_t *entry_out) {
    if (size < 52) return -1;
    if (data[0] != 0x7f || data[1] != 'E' || data[2] != 'L' || data[3] != 'F') return -1;
    if (data[4] != 1 || data[5] != 1) return -1; /* ELFCLASS32, little endian */
    uint16_t e_type = elf_rd16(data + 16);
    if (e_type != 2 && e_type != 3) return -1; /* ET_EXEC or ET_DYN (static) */
    uint32_t entry = elf_rd32(data + 24);
    uint32_t phoff = elf_rd32(data + 28);
    uint16_t phentsize = elf_rd16(data + 42);
    uint16_t phnum = elf_rd16(data + 44);
    if (phentsize < 32 || phnum == 0 || phnum > 64) return -1;
    if (phoff > size || (uint32_t)phnum * phentsize > size - phoff) return -1;

    const uint32_t load_min = PROGRAM_LOAD_ADDR;
    const uint32_t load_max = PROGRAM_LOAD_ADDR + 16u * 1024u * 1024u;
    uint32_t max_end = load_min;
    uint32_t min_start = 0xFFFFFFFFu;
    int loaded = 0;
    for (uint16_t i = 0; i < phnum; i++) {
        const uint8_t *ph = data + phoff + (uint32_t)i * phentsize;
        uint32_t p_type = elf_rd32(ph + 0);
        if (p_type != 1) continue; /* PT_LOAD */
        uint32_t p_offset = elf_rd32(ph + 4);
        uint32_t p_vaddr = elf_rd32(ph + 8);
        uint32_t p_filesz = elf_rd32(ph + 16);
        uint32_t p_memsz = elf_rd32(ph + 20);
        if (p_filesz > p_memsz) return -1;
        if (p_offset > size || p_filesz > size - p_offset) return -1;
        if (p_vaddr < load_min || p_memsz > load_max - p_vaddr) return -1;
        if (p_memsz) {
            uint8_t *dst = (uint8_t *)(uintptr_t)p_vaddr;
            if (p_filesz) memcpy(dst, data + p_offset, p_filesz);
            if (p_memsz > p_filesz) memset(dst + p_filesz, 0, p_memsz - p_filesz);
            if (p_vaddr < min_start) min_start = p_vaddr;
            if (p_vaddr + p_memsz > max_end) max_end = p_vaddr + p_memsz;
            loaded = 1;
        }
    }
    if (!loaded || entry < min_start || entry >= max_end) return -1;
    *entry_out = entry;
    return 0;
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

    uint32_t entry = PROGRAM_LOAD_ADDR;
    if (f->size >= 4 && f->data[0] == 0x7f && f->data[1] == 'E' &&
        f->data[2] == 'L' && f->data[3] == 'F') {
        if (load_elf32(f->data, f->size, &entry) != 0) return -3;
    } else {
        memcpy((void *)(uintptr_t)PROGRAM_LOAD_ADDR, f->data, f->size);
    }
    g_out = out;
    g_out_ctx = ctx;
    g_prog_exit_code = 0;
    g_prog_active = 1;
    program_call((void (*)(const char *))(uintptr_t)entry, args ? args : "");
    gfx_program_cleanup();
    g_prog_active = 0;
    if (exit_code) *exit_code = g_prog_exit_code;
    return 0;
}
