#include "shell.h"
#include "kernel.h"
#include "string.h"
#include "drivers.h"
#include "video.h"
#include "mm.h"
#include "fs.h"
#include "net.h"
#include "gui.h"
#include "pci.h"
#include "io.h"
#include "nic.h"

volatile int g_request_gui;
volatile int g_request_gui_restart;
volatile int g_request_gui_quit;
volatile int g_request_text_mode;
volatile int g_pending_mode_w;
volatile int g_pending_mode_h;
volatile int g_pending_mode_bpp;
volatile int g_editor_open_request;
char g_editor_open_name[64];

/* ---------------- output helpers ---------------- */
static void sh_out_cb(char c, void *ctx) {
    shell_session_t *sh = (shell_session_t *)ctx;
    sh->out(sh->ctx, c);
}

static void sh_putc(shell_session_t *sh, char c) { sh->out(sh->ctx, c); }
static void sh_puts(shell_session_t *sh, const char *s) { while (*s) sh_putc(sh, *s++); }

void sh_printf(shell_session_t *sh, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    kfmt(sh_out_cb, sh, fmt, ap);
    va_end(ap);
}

void shell_print_prompt(shell_session_t *sh) {
    sh_puts(sh, "annette> ");
}

/* ---------------- history / line editing ---------------- */
static void history_add(shell_session_t *sh, const char *line) {
    if (!line[0]) return;
    if (sh->hist_count > 0 && strcmp(sh->history[sh->hist_count - 1], line) == 0) return;
    if (sh->hist_count < SHELL_HISTORY) {
        strncpy(sh->history[sh->hist_count], line, SHELL_LINE_MAX - 1);
        sh->history[sh->hist_count][SHELL_LINE_MAX - 1] = 0;
        sh->hist_count++;
    } else {
        memmove(sh->history[0], sh->history[1], (size_t)(SHELL_HISTORY - 1) * SHELL_LINE_MAX);
        strncpy(sh->history[SHELL_HISTORY - 1], line, SHELL_LINE_MAX - 1);
        sh->history[SHELL_HISTORY - 1][SHELL_LINE_MAX - 1] = 0;
    }
}

static void replace_line(shell_session_t *sh, const char *text) {
    for (int i = 0; i < sh->line_len; i++) sh_puts(sh, "\b \b");
    strncpy(sh->line, text, SHELL_LINE_MAX - 1);
    sh->line[SHELL_LINE_MAX - 1] = 0;
    sh->line_len = (int)strlen(sh->line);
    sh_puts(sh, "annette> ");
    sh_puts(sh, sh->line);
}

static void history_navigate(shell_session_t *sh, int dir) {
    if (sh->hist_count == 0) return;
    if (dir < 0) { /* up */
        if (sh->hist_pos < 0) sh->hist_pos = sh->hist_count;
        if (sh->hist_pos > 0) sh->hist_pos--;
        else return;
    } else { /* down */
        if (sh->hist_pos < 0 || sh->hist_pos >= sh->hist_count - 1) { sh->hist_pos = -1; replace_line(sh, ""); return; }
        sh->hist_pos++;
    }
    if (sh->hist_pos >= 0) replace_line(sh, sh->history[sh->hist_pos]);
}

void shell_init(shell_session_t *sh, sh_out_fn out, void *ctx) {
    memset(sh, 0, sizeof(*sh));
    sh->out = out;
    sh->ctx = ctx;
    sh->hist_pos = -1;
}

void shell_feed(shell_session_t *sh, int key) {
    if (key == '\r') key = '\n';
    if (key == '\n') {
        sh_putc(sh, '\n');
        sh->line[sh->line_len] = 0;
        char cmd[SHELL_LINE_MAX];
        strncpy(cmd, sh->line, SHELL_LINE_MAX - 1);
        cmd[SHELL_LINE_MAX - 1] = 0;
        history_add(sh, cmd);
        sh->line_len = 0;
        sh->line[0] = 0;
        sh->hist_pos = -1;
        shell_run_line(sh, cmd);
        if (g_request_gui_restart || g_request_gui_quit) return;
        shell_print_prompt(sh);
        return;
    }
    if (key == '\b' || key == 127) {
        if (sh->line_len > 0) {
            sh->line_len--;
            sh->line[sh->line_len] = 0;
            sh_puts(sh, "\b \b");
        }
        return;
    }
    if (key == KEY_UP) { history_navigate(sh, -1); return; }
    if (key == KEY_DOWN) { history_navigate(sh, 1); return; }
    if (key >= 32 && key < 127 && sh->line_len < SHELL_LINE_MAX - 1) {
        sh->line[sh->line_len++] = (char)key;
        sh->line[sh->line_len] = 0;
        sh_putc(sh, (char)key);
    }
}

/* ---------------- commands ---------------- */
static void cmd_help(shell_session_t *sh) {
    sh_puts(sh,
        "AnnetteOS shell commands:\n"
        "  help, about, clear, echo <text>        basic utilities\n"
        "  ls, cat <file>, rm <file>              files (initrd + ramfs)\n"
        "  run <prog> [args]                      run a userland program\n"
        "  curl [options] <http://host/path>      HTTP client example (run curl --help)\n"
        "  browser [opts] [http://host/path]      tiny text web browser (run browser --help)\n"
        "  edit [file], open <app> [url]          GUI editor / apps (terminal, about, net, video, editor, browser, paint)\n"
        "  gui, video [list], video set <WxH>     switch graphics modes (Bochs VBE / GRUB fb)\n"
        "  sysinfo, mem, date, uptime, lspci      system information\n"
        "  net [dhcp|static ...|ping <host>|dns <name>|arp <ip>|send <ip> <port> <text>]\n"
        "  keys (keyboard test program), sleep <ms>\n"
        "  reboot, shutdown\n");
}

static const char *banner_art =
    "    _   _   _  _  _ _____ _____ _____   ___  ___ \n"
    "   / \\ | \\ | || \\| |_   _|_   _| ____| / _ \\/ __|\n"
    "  / _ \\|  \\| || .` | | |   | | |  _|  | | | \\__ \\\n"
    " /_/ \\_\\_|\\__||_|\\_| |_|   |_| |_____|  \\___/|___/\n";

static void cmd_about(shell_session_t *sh) {
    uint32_t ht = 0, hu = 0, hf = 0;
    heap_stats(&ht, &hu, &hf);
    sh_puts(sh, banner_art);
    sh_printf(sh, "%s %s - a small i386 operating system\n", OS_NAME, OS_VERSION);
    sh_printf(sh, "Bootloader : %s\n", g_bootloader[0] ? g_bootloader : "unknown");
    sh_printf(sh, "Video      : %s (%ux%u, %u bpp)\n", vinfo.name, vinfo.width, vinfo.height, vinfo.bpp);
    sh_printf(sh, "Memory     : %u KiB low, %u KiB upper\n", g_mem_lower_kb, g_mem_upper_kb);
    sh_printf(sh, "Heap       : %u KiB used / %u KiB total\n", hu / 1024, ht / 1024);
    sh_printf(sh, "Network    : %s (%s)\n", net.present ? "up" : "no NIC",
              net.present ? (net.dhcp_bound ? "DHCP" : "static") : "-");
    sh_printf(sh, "Initrd     : %d files (%d ramfs files)\n", initrd_count(), ramfs_count());
    sh_printf(sh, "Uptime     : %u.%03u s\n", timer_ms() / 1000, timer_ms() % 1000);
}

static void cmd_sysinfo(shell_session_t *sh) {
    cmd_about(sh);
    sh_printf(sh, "Boot magic : 0x%08x\n", g_boot_magic);
    sh_printf(sh, "Ticks      : %u (100 Hz PIT)\n", timer_ticks());
    sh_printf(sh, "Mouse      : %s\n", mouse_present() ? "PS/2 present" : "not detected");
    sh_printf(sh, "Cmdline    : %s\n", g_cmdline[0] ? g_cmdline : "(empty)");
}

static void cmd_mem(shell_session_t *sh) {
    uint32_t ht = 0, hu = 0, hf = 0;
    heap_stats(&ht, &hu, &hf);
    sh_printf(sh, "Multiboot memory : lower %u KiB, upper %u KiB (%u MiB)\n",
              g_mem_lower_kb, g_mem_upper_kb, (g_mem_upper_kb + g_mem_lower_kb) / 1024);
    sh_printf(sh, "Kernel heap      : total %u KiB, used %u KiB, free %u KiB\n", ht / 1024, hu / 1024, hf / 1024);
    sh_printf(sh, "Program load addr: 0x%08x (max %u KiB)\n", PROGRAM_LOAD_ADDR, PROGRAM_MAX_SIZE / 1024);
}

static void cmd_ls(shell_session_t *sh) {
    static char buf[2048];
    fs_list(buf, sizeof(buf));
    sh_puts(sh, buf);
}

static void cmd_cat(shell_session_t *sh, const char *name) {
    if (!name) { sh_puts(sh, "usage: cat <file>\n"); return; }
    const file_entry_t *f = fs_find(name);
    if (!f) { sh_printf(sh, "cat: %s: not found\n", name); return; }
    for (uint32_t i = 0; i < f->size; i++) {
        char c = (char)f->data[i];
        if (c == '\n' || c == '\t' || c >= 32) sh_putc(sh, c == '\r' ? ' ' : c);
    }
    if (f->size == 0 || f->data[f->size - 1] != '\n') sh_putc(sh, '\n');
}

static void cmd_run(shell_session_t *sh, const char *name, const char *args) {
    if (!name) { sh_puts(sh, "usage: run <program> [args]\n"); return; }
    if (name[0] == '.' && name[1] == '/') name += 2;
    int code = 0;
    g_request_gui_restart = 0;
    int rc = program_run(name, args, sh->out, sh->ctx, &code);
    if (rc == -1) sh_printf(sh, "run: %s: program not found (try 'ls')\n", name);
    else if (rc == -2) sh_printf(sh, "run: %s: invalid program size\n", name);
    else sh_printf(sh, "[program exited with code %d]\n", code);
}

static void cmd_date(shell_session_t *sh) {
    rtc_time_t t;
    rtc_read(&t);
    sh_printf(sh, "%04d-%02d-%02d %02d:%02d:%02d\n", t.year, t.month, t.day, t.hour, t.minute, t.second);
}

static void cmd_lspci(shell_session_t *sh) {
    int shown = 0;
    for (int bus = 0; bus < 256 && shown < 32; bus++) {
        int bus_has_dev = 0;
        for (int slot = 0; slot < 32 && shown < 32; slot++) {
            uint32_t id0 = pci_read32((uint8_t)bus, (uint8_t)slot, 0, 0);
            if ((id0 & 0xFFFF) == 0xFFFF) continue;
            bus_has_dev = 1;
            int maxf = (pci_read8((uint8_t)bus, (uint8_t)slot, 0, 0x0E) & 0x80) ? 8 : 1;
            for (int func = 0; func < maxf && shown < 32; func++) {
                uint32_t id = pci_read32((uint8_t)bus, (uint8_t)slot, (uint8_t)func, 0);
                if ((id & 0xFFFF) == 0xFFFF) continue;
                uint32_t cl = pci_read32((uint8_t)bus, (uint8_t)slot, (uint8_t)func, 8);
                sh_printf(sh, "%02x:%02x.%d %04x:%04x class %02x%02x\n", bus, slot, func,
                          id & 0xFFFF, (id >> 16) & 0xFFFF, (cl >> 24) & 0xFF, (cl >> 16) & 0xFF);
                shown++;
            }
        }
        if (bus > 0 && !bus_has_dev) break;
    }
    if (!shown) sh_puts(sh, "(no PCI devices found)\n");
}

/* ---------------- network commands ---------------- */
static void ping_cb(int seq, int ok, uint32_t ms, void *ctx) {
    shell_session_t *sh = (shell_session_t *)ctx;
    if (ok) sh_printf(sh, "  reply from host: seq=%d time=%u ms\n", seq, ms);
    else sh_printf(sh, "  request timeout: seq=%d\n", seq);
}

static void cmd_net(shell_session_t *sh, int argc, char **argv) {
    if (argc == 1) {
        char ip[16], gw[16], mask[16], dns[16];
        net_format_ip(net.ip, ip, sizeof(ip));
        net_format_ip(net.gateway, gw, sizeof(gw));
        net_format_ip(net.netmask, mask, sizeof(mask));
        net_format_ip(net.dns, dns, sizeof(dns));
        if (!net.present) { sh_puts(sh, "network: no supported NIC found (RTL8139 required)\n"); return; }
        sh_printf(sh, "driver   : %s\n", net.driver);
        sh_printf(sh, "mac      : %02x:%02x:%02x:%02x:%02x:%02x\n", net.mac[0], net.mac[1],
                  net.mac[2], net.mac[3], net.mac[4], net.mac[5]);
        sh_printf(sh, "ip       : %s/%s %s\n", ip, mask, net.dhcp_bound ? "(DHCP)" : "(static)");
        sh_printf(sh, "gateway  : %s\n", gw);
        sh_printf(sh, "dns      : %s\n", dns);
        sh_printf(sh, "packets  : tx %u (%u bytes), rx %u (%u bytes)\n",
                  net.tx_packets, net.tx_bytes, net.rx_packets, net.rx_bytes);
        sh_printf(sh, "arp      : %u requests, %u replies, %u icmp replies\n",
                  net.arp_requests, net.arp_replies, net.icmp_echoes);
        return;
    }
    if (!strcmp(argv[1], "dhcp")) {
        if (!net.present) { sh_puts(sh, "net: no NIC\n"); return; }
        sh_puts(sh, "DHCP: sending DISCOVER...\n");
        if (net_dhcp() == 0) {
            char ip[16];
            net_format_ip(net.ip, ip, sizeof(ip));
            sh_printf(sh, "DHCP: bound %s\n", ip);
        } else {
            sh_puts(sh, "DHCP: no response (keeping current settings)\n");
        }
        return;
    }
    if (!strcmp(argv[1], "static")) {
        if (argc < 6) { sh_puts(sh, "usage: net static <ip> <gateway> <mask> <dns>\n"); return; }
        uint32_t ip = net_parse_ip(argv[2]), gw = net_parse_ip(argv[3]);
        uint32_t mask = net_parse_ip(argv[4]), dns = net_parse_ip(argv[5]);
        if (!ip || !mask) { sh_puts(sh, "net: invalid IP address\n"); return; }
        net_set_static(ip, gw, mask, dns);
        sh_puts(sh, "net: static configuration applied\n");
        return;
    }
    if (!strcmp(argv[1], "ping")) {
        if (argc < 3) { sh_puts(sh, "usage: net ping <ip|hostname> [count]\n"); return; }
        if (!net.present) { sh_puts(sh, "net: no NIC\n"); return; }
        uint32_t ip = net_parse_ip(argv[2]);
        if (!ip) {
            sh_printf(sh, "Resolving %s ...\n", argv[2]);
            if (net_dns_resolve(argv[2], &ip) != 0) { sh_printf(sh, "net: cannot resolve %s\n", argv[2]); return; }
            char b[16];
            net_format_ip(ip, b, sizeof(b));
            sh_printf(sh, "Resolved %s -> %s\n", argv[2], b);
        }
        int count = (argc >= 4) ? atoi(argv[3]) : 4;
        if (count < 1) count = 1;
        if (count > 10) count = 10;
        char b[16];
        net_format_ip(ip, b, sizeof(b));
        sh_printf(sh, "PING %s (%s), %d packets\n", argv[2], b, count);
        int ok = net_ping(ip, count, ping_cb, sh);
        if (ok < 0) sh_puts(sh, "net: ping failed (ARP timeout or no link)\n");
        else sh_printf(sh, "%d/%d packets received\n", ok, count);
        return;
    }
    if (!strcmp(argv[1], "dns")) {
        if (argc < 3) { sh_puts(sh, "usage: net dns <hostname>\n"); return; }
        uint32_t ip = 0;
        if (net_dns_resolve(argv[2], &ip) != 0) { sh_printf(sh, "dns: failed to resolve %s\n", argv[2]); return; }
        char b[16];
        net_format_ip(ip, b, sizeof(b));
        sh_printf(sh, "%s -> %s\n", argv[2], b);
        return;
    }
    if (!strcmp(argv[1], "arp")) {
        if (argc < 3) { sh_puts(sh, "usage: net arp <ip>\n"); return; }
        uint32_t ip = net_parse_ip(argv[2]);
        uint8_t mac[6];
        if (!ip) { sh_puts(sh, "net: invalid IP\n"); return; }
        if (net_arp_resolve(ip, mac) != 1) { sh_puts(sh, "arp: timeout\n"); return; }
        sh_printf(sh, "%s is at %02x:%02x:%02x:%02x:%02x:%02x\n", argv[2],
                  mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        return;
    }
    if (!strcmp(argv[1], "send")) {
        if (argc < 5) { sh_puts(sh, "usage: net send <ip> <port> <text>\n"); return; }
        uint32_t ip = net_parse_ip(argv[2]);
        int port = atoi(argv[3]);
        if (!ip || port <= 0 || port > 65535) { sh_puts(sh, "net: invalid ip/port\n"); return; }
        if (net_udp_send(ip, 40000, (uint16_t)port, argv[4], (uint16_t)strlen(argv[4])) == 0)
            sh_printf(sh, "udp: sent %u bytes to %s:%d\n", (unsigned)strlen(argv[4]), argv[2], port);
        else
            sh_puts(sh, "udp: send failed\n");
        return;
    }
    sh_puts(sh, "usage: net [dhcp|static <ip> <gw> <mask> <dns>|ping <host>|dns <name>|arp <ip>|send <ip> <port> <text>]\n");
}

/* ---------------- video command ---------------- */
static const char *mode_name_for(int w, int h) {
    static const video_mode_t static_modes[] = {
        { 800, 600, 32, "800x600x32" },
        { 1024, 768, 32, "1024x768x32" },
        { 1280, 720, 32, "1280x720x32" },
        { 1280, 800, 32, "1280x800x32" },
    };
    for (size_t i = 0; i < ARRAY_LEN(static_modes); i++)
        if ((int)static_modes[i].width == w && (int)static_modes[i].height == h) return static_modes[i].name;
    return 0;
}

static void cmd_video(shell_session_t *sh, int argc, char **argv) {
    if (argc == 1 || !strcmp(argv[1], "list")) {
        sh_printf(sh, "current video mode: %s (%ux%u, %u bpp)\n", vinfo.name, vinfo.width, vinfo.height, vinfo.bpp);
        sh_puts(sh, "available modes (Bochs VBE / QEMU stdvga):\n");
        if (vbe_detect()) {
            for (int i = 0; i < vbe_mode_count(); i++) {
                const video_mode_t *m = &vbe_modes()[i];
                int cur = vinfo.graphics && vinfo.width == m->width && vinfo.height == m->height && vinfo.bpp == m->bpp;
                sh_printf(sh, "  %s%s\n", m->name, cur ? "  (current)" : "");
            }
        } else {
            sh_puts(sh, "  (Bochs VBE not detected; mode is fixed by the bootloader framebuffer)\n");
        }
        sh_puts(sh, "usage: video set <WxH>   e.g. 'video set 1024x768'\n");
        return;
    }
    if (!strcmp(argv[1], "set") || !strcmp(argv[1], "gfx") || !strcmp(argv[1], "mode")) {
        int w = 1024, h = 768;
        if (argc >= 3) {
            char *x = strchr(argv[2], 'x');
            if (!x) x = strchr(argv[2], 'X');
            if (!x) { sh_puts(sh, "video: expected WxH (e.g. 1024x768)\n"); return; }
            w = atoi(argv[2]);
            h = atoi(x + 1);
        } else if (argc >= 4) {
            w = atoi(argv[2]);
            h = atoi(argv[3]);
        }
        const char *name = mode_name_for(w, h);
        if (!name) { sh_puts(sh, "video: unsupported mode (use 'video list')\n"); return; }
        if (!video_graphics_available()) { sh_puts(sh, "video: no graphics mode available (VGA text fallback only)\n"); return; }
        g_pending_mode_w = w;
        g_pending_mode_h = h;
        g_pending_mode_bpp = 32;
        g_request_gui = 1;
        if (vinfo.graphics) g_request_gui_restart = 1;
        sh_printf(sh, "video: switching to %s ...\n", name);
        return;
    }
    sh_puts(sh, "usage: video [list] | video set <WxH>\n");
}

/* ---------------- main dispatcher ---------------- */
void shell_run_line(shell_session_t *sh, const char *line) {
    /* strip leading whitespace */
    while (*line == ' ' || *line == '\t') line++;
    if (!*line) return;

    char buf[SHELL_LINE_MAX];
    strncpy(buf, line, SHELL_LINE_MAX - 1);
    buf[SHELL_LINE_MAX - 1] = 0;

    char *argv[10];
    int argc = 0;
    char *p = buf;
    while (*p && argc < 10) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        argv[argc++] = p;
        while (*p && *p != ' ' && *p != '\t') p++;
        if (*p) *p++ = 0;
    }
    if (argc == 0) return;
    const char *cmd = argv[0];
    if (cmd[0] == '.' && cmd[1] == '/') { cmd_run(sh, argv[0] + 2, argc > 1 ? argv[1] : ""); return; }

    if (!strcmp(cmd, "help") || !strcmp(cmd, "?")) cmd_help(sh);
    else if (!strcmp(cmd, "about") || !strcmp(cmd, "banner")) cmd_about(sh);
    else if (!strcmp(cmd, "sysinfo") || !strcmp(cmd, "version")) cmd_sysinfo(sh);
    else if (!strcmp(cmd, "mem") || !strcmp(cmd, "free")) cmd_mem(sh);
    else if (!strcmp(cmd, "clear") || !strcmp(cmd, "cls")) sh_putc(sh, '\f');
    else if (!strcmp(cmd, "echo")) {
        for (int i = 1; i < argc; i++) {
            if (i > 1) sh_putc(sh, ' ');
            sh_puts(sh, argv[i]);
        }
        sh_putc(sh, '\n');
    }
    else if (!strcmp(cmd, "ls") || !strcmp(cmd, "dir")) cmd_ls(sh);
    else if (!strcmp(cmd, "cat") || !strcmp(cmd, "type")) cmd_cat(sh, argc > 1 ? argv[1] : 0);
    else if (!strcmp(cmd, "rm") || !strcmp(cmd, "del")) {
        if (argc < 2) sh_puts(sh, "usage: rm <file>\n");
        else if (ramfs_remove(argv[1]) == 0) sh_printf(sh, "removed %s\n", argv[1]);
        else sh_printf(sh, "rm: %s: not found in ramfs\n", argv[1]);
    }
    else if (!strcmp(cmd, "run") || !strcmp(cmd, "exec")) {
        const char *args = "";
        if (argc >= 3) {
            /* reconstruct the argument tail from the original line */
            const char *q = line;
            while (*q == ' ' || *q == '\t') q++;
            while (*q && *q != ' ' && *q != '\t') q++; /* skip command */
            while (*q == ' ' || *q == '\t') q++;
            while (*q && *q != ' ' && *q != '\t') q++; /* skip program name */
            while (*q == ' ' || *q == '\t') q++;
            args = q;
        }
        cmd_run(sh, argc > 1 ? argv[1] : 0, args);
    }
    else if (!strcmp(cmd, "edit")) {
        if (!vinfo.graphics) { sh_puts(sh, "edit: requires the GUI (run 'gui' first)\n"); return; }
        g_editor_open_request = 1;
        strncpy(g_editor_open_name, argc > 1 ? argv[1] : "untitled.txt", sizeof(g_editor_open_name) - 1);
        g_editor_open_name[sizeof(g_editor_open_name) - 1] = 0;
        sh_printf(sh, "edit: opening %s in editor (Ctrl+S saves to ramfs)\n", g_editor_open_name);
    }
    else if (!strcmp(cmd, "open") || !strcmp(cmd, "app")) {
        if (argc < 2) { sh_puts(sh, "usage: open <terminal|about|net|video|editor|browser|paint> [url]\n"); return; }
        if (!vinfo.graphics) { sh_puts(sh, "open: requires the GUI (run 'gui' first)\n"); return; }
        if (!strcmp(argv[1], "browser") || !strcmp(argv[1], "web")) {
            const char *url = "";
            if (argc >= 3) {
                const char *q = line;
                while (*q == ' ' || *q == '\t') q++;
                while (*q && *q != ' ' && *q != '\t') q++; /* skip command */
                while (*q == ' ' || *q == '\t') q++;
                while (*q && *q != ' ' && *q != '\t') q++; /* skip app name */
                while (*q == ' ' || *q == '\t') q++;
                url = q;
            }
            gui_shell_open_browser(url);
        } else {
            gui_shell_open_app(argv[1]);
        }
    }
    else if (!strcmp(cmd, "curl")) {
        const char *args = "";
        if (argc >= 2) {
            const char *q = line;
            while (*q == ' ' || *q == '\t') q++;
            while (*q && *q != ' ' && *q != '\t') q++; /* skip command */
            while (*q == ' ' || *q == '\t') q++;
            args = q;
        }
        cmd_run(sh, "curl", args);
    }
    else if (!strcmp(cmd, "browser") || !strcmp(cmd, "web")) {
        const char *args = "";
        if (argc >= 2) {
            const char *q = line;
            while (*q == ' ' || *q == '\t') q++;
            while (*q && *q != ' ' && *q != '\t') q++; /* skip command */
            while (*q == ' ' || *q == '\t') q++;
            args = q;
        }
        cmd_run(sh, "browser", args);
    }
    else if (!strcmp(cmd, "gui") || !strcmp(cmd, "startx") || !strcmp(cmd, "desktop")) {
        if (vinfo.graphics) sh_puts(sh, "Already running the desktop GUI.\n");
        else if (!video_graphics_available()) sh_puts(sh, "gui: no framebuffer/Bochs VBE device available\n");
        else { g_request_gui = 1; sh_puts(sh, "Starting desktop GUI...\n"); }
    }
    else if (!strcmp(cmd, "video") || !strcmp(cmd, "vbe")) cmd_video(sh, argc, argv);
    else if (!strcmp(cmd, "net") || !strcmp(cmd, "network")) cmd_net(sh, argc, argv);
    else if (!strcmp(cmd, "date") || !strcmp(cmd, "time")) cmd_date(sh);
    else if (!strcmp(cmd, "uptime")) sh_printf(sh, "up %u.%03u seconds (%u ticks)\n", timer_ms() / 1000, timer_ms() % 1000, timer_ticks());
    else if (!strcmp(cmd, "lspci")) cmd_lspci(sh);
    else if (!strcmp(cmd, "sleep")) { int ms = argc > 1 ? atoi(argv[1]) : 1000; if (ms > 0) timer_sleep_ms((uint32_t)ms); }
    else if (!strcmp(cmd, "keys") || !strcmp(cmd, "keytest")) {
        int code = 0;
        if (program_run("keytest.bin", "", sh->out, sh->ctx, &code) != 0)
            sh_puts(sh, "keys: keytest.bin not found in initrd\n");
    }
    else if (!strcmp(cmd, "reboot")) { sh_puts(sh, "Rebooting...\n"); timer_sleep_ms(100); reboot(); }
    else if (!strcmp(cmd, "shutdown") || !strcmp(cmd, "poweroff") || !strcmp(cmd, "halt")) {
        sh_puts(sh, "Powering off...\n");
        timer_sleep_ms(150);
        shutdown();
    }
    else if (!strcmp(cmd, "exit") || !strcmp(cmd, "logout")) {
        sh_puts(sh, "Use 'reboot' or 'shutdown' to leave AnnetteOS.\n");
    }
    else if (fs_find(cmd) && strstr(cmd, ".bin")) {
        cmd_run(sh, cmd, argc > 1 ? argv[1] : "");
    }
    else {
        sh_printf(sh, "Unknown command: %s (type 'help')\n", cmd);
    }
}
