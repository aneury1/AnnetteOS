#include "bootinfo.h"
#include "kernel.h"
#include "string.h"

uint32_t g_boot_magic;
uint32_t g_mem_lower_kb;
uint32_t g_mem_upper_kb;
char g_bootloader[64];
char g_cmdline[256];

static boot_fb_t boot_fb;

static void copy_cstr(char *dst, size_t dst_size, const char *src) {
    if (!src) { dst[0] = 0; return; }
    size_t i = 0;
    for (; i + 1 < dst_size && src[i]; i++) dst[i] = src[i];
    dst[i] = 0;
}

static void parse_mb1(uint32_t info_addr) {
    const uint8_t *m = (const uint8_t *)(uintptr_t)info_addr;
    uint32_t flags = *(const uint32_t *)(m + 0);
    g_mem_lower_kb = *(const uint32_t *)(m + 4);
    g_mem_upper_kb = *(const uint32_t *)(m + 8);
    if (flags & (1u << 2)) {
        uint32_t cmd = *(const uint32_t *)(m + 16);
        copy_cstr(g_cmdline, sizeof(g_cmdline), (const char *)(uintptr_t)cmd);
    }
    if (flags & (1u << 9)) {
        uint32_t name = *(const uint32_t *)(m + 64);
        copy_cstr(g_bootloader, sizeof(g_bootloader), (const char *)(uintptr_t)name);
    }
    if (flags & (1u << 11)) {
        /* framebuffer info (multiboot 1, offset 88) */
        uint64_t addr = *(const uint64_t *)(m + 88);
        uint32_t pitch = *(const uint32_t *)(m + 96);
        uint32_t width = *(const uint32_t *)(m + 100);
        uint32_t height = *(const uint32_t *)(m + 104);
        uint8_t bpp = *(const uint8_t *)(m + 108);
        uint8_t type = *(const uint8_t *)(m + 112);
        if (addr && width && height) {
            boot_fb.present = 1;
            boot_fb.addr = addr;
            boot_fb.pitch = pitch;
            boot_fb.width = width;
            boot_fb.height = height;
            boot_fb.bpp = bpp;
            boot_fb.type = type;
        }
    }
}

static void parse_mb2(uint32_t info_addr) {
    const uint8_t *m = (const uint8_t *)(uintptr_t)info_addr;
    uint32_t total = *(const uint32_t *)(m + 0);
    uint32_t off = 8;
    while (off + 8 <= total) {
        const uint8_t *tag = m + off;
        uint32_t type = *(const uint32_t *)(tag + 0);
        uint32_t size = *(const uint32_t *)(tag + 4);
        if (type == 0 || size < 8) break;
        if (type == 1) {
            copy_cstr(g_cmdline, sizeof(g_cmdline), (const char *)(tag + 8));
        } else if (type == 2) {
            copy_cstr(g_bootloader, sizeof(g_bootloader), (const char *)(tag + 8));
        } else if (type == 4) {
            g_mem_lower_kb = *(const uint32_t *)(tag + 8);
            g_mem_upper_kb = *(const uint32_t *)(tag + 12);
        } else if (type == 6) {
            /* memory map: derive upper memory if basic meminfo missing */
            if (!g_mem_upper_kb) {
                uint32_t entry_size = *(const uint32_t *)(tag + 8);
                const uint8_t *e = tag + 16;
                const uint8_t *end = tag + size;
                uint64_t top = 0;
                while (e + entry_size <= end && entry_size >= 24) {
                    uint64_t base = *(const uint64_t *)(e + 0);
                    uint64_t len = *(const uint64_t *)(e + 8);
                    uint32_t mtype = *(const uint32_t *)(e + 16);
                    if (mtype == 1 && base + len > top) top = base + len;
                    e += entry_size;
                }
                if (top > 0x100000) g_mem_upper_kb = (uint32_t)((top - 0x100000) / 1024);
            }
        } else if (type == 8) {
            boot_fb.present = 1;
            boot_fb.addr = *(const uint64_t *)(tag + 8);
            boot_fb.pitch = *(const uint32_t *)(tag + 16);
            boot_fb.width = *(const uint32_t *)(tag + 20);
            boot_fb.height = *(const uint32_t *)(tag + 24);
            boot_fb.bpp = *(const uint8_t *)(tag + 28);
            boot_fb.type = *(const uint8_t *)(tag + 29);
        }
        off = (off + size + 7) & ~7u;
    }
}

void bootinfo_parse(uint32_t magic, uint32_t info) {
    memset(&boot_fb, 0, sizeof(boot_fb));
    g_boot_magic = magic;
    g_mem_lower_kb = 640;
    g_mem_upper_kb = 130048; /* fallback: 128 MiB */
    g_bootloader[0] = 0;
    g_cmdline[0] = 0;
    if (magic == 0x2BADB002u) {
        strcpy(g_bootloader, "Multiboot 1 loader");
        parse_mb1(info);
    } else if (magic == 0x36D76289u) {
        strcpy(g_bootloader, "Multiboot 2 loader");
        parse_mb2(info);
    } else if (magic == 0x2BADB002u) {
        /* unreachable */
    } else {
        ksnprintf(g_bootloader, sizeof(g_bootloader), "direct/unknown (%08x)", magic);
    }
}

const boot_fb_t *bootinfo_fb(void) { return &boot_fb; }

int cmdline_has(const char *flag) {
    /* Space separated substring match on the kernel command line. */
    const char *p = g_cmdline;
    size_t flen = strlen(flag);
    while (*p) {
        while (*p == ' ') p++;
        const char *start = p;
        while (*p && *p != ' ') p++;
        if ((size_t)(p - start) == flen && strncmp(start, flag, flen) == 0) return 1;
    }
    return 0;
}
