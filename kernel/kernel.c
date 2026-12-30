/*
 * AnnetteOS kernel entry and main loop.
 *
 * Boot flow:
 *   1. Parse Multiboot info, pick GRUB framebuffer / Bochs VBE / VGA text.
 *   2. Bring up heap, interrupts, timer, keyboard, mouse, PCI, network,
 *      and the embedded initrd.
 *   3. Start the desktop GUI when a linear framebuffer is active, otherwise
 *      fall back to the text console shell (or use "text" on the cmdline).
 */
#include "kernel.h"
#include "drivers.h"
#include "video.h"
#include "mm.h"
#include "fs.h"
#include "fat.h"
#include "block.h"
#include "net.h"
#include "gui.h"
#include "shell.h"
#include "io.h"
#include "pci.h"
#include "string.h"
#include "bootinfo.h"

extern char _kernel_end[];

static void text_sink(void *ctx, char c) {
    (void)ctx;
    if (c == '\f') {
        if (vinfo.graphics) fbcon_init();
        else vga_clear();
        return;
    }
    kputchar(c);
}

static void run_desktop_loop(void) {
    for (;;) {
        g_request_gui = 0;
        if (g_pending_mode_w && g_pending_mode_h) {
            if (video_set_graphics_mode((uint32_t)g_pending_mode_w,
                                        (uint32_t)g_pending_mode_h,
                                        (uint16_t)(g_pending_mode_bpp ? g_pending_mode_bpp : 32)) == 0) {
                kprintf("video: mode set to %s\n", vinfo.name);
            } else {
                kprintf("video: failed to set %dx%d (keeping current mode)\n",
                        g_pending_mode_w, g_pending_mode_h);
            }
            g_pending_mode_w = g_pending_mode_h = 0;
        }
        if (!vinfo.graphics) {
            console_use_vga();
            return;
        }
        console_use_silent();
        gui_run();
        g_request_gui_restart = 0;
        if (g_request_gui_quit) {
            g_request_gui_quit = 0;
            if (vinfo.graphics) {
                fbcon_init();
                console_use_fb();
            }
            return;
        }
        /* Otherwise gui_run returned for a video mode change: restart it. */
    }
}

void kernel_main(uint32_t magic, uint32_t info) {
    console_init();
    video_init(magic, info);

    kprintf("\n");
    kprintf("==============================================\n");
    kprintf("  %s %s - mini i386 operating system\n", OS_NAME, OS_VERSION);
    kprintf("==============================================\n");
    kprintf("boot: %s, memory lower=%u KiB upper=%u KiB\n",
            g_bootloader, g_mem_lower_kb, g_mem_upper_kb);
    kprintf("video: %s (%ux%u, %u bpp, %s)\n", vinfo.name,
            vinfo.width, vinfo.height, vinfo.bpp,
            vinfo.graphics ? "graphics" : "text");
    if (g_cmdline[0]) kprintf("cmdline: %s\n", g_cmdline);

    uint32_t mem_end = 0x00100000u + g_mem_upper_kb * 1024u;
    heap_init(mem_end);
    kprintf("heap: initialized up to 0x%08x\n", MIN(mem_end, 0x007F0000u));

    interrupts_init();
    timer_init(100);
    keyboard_init();
    mouse_init();
    kprintf("input: PS/2 keyboard%s\n", mouse_present() ? " + PS/2 mouse" : " (no mouse detected)");
    sti(); /* IRQs are now safe to deliver: timer, keyboard and mouse are set up. */

    initrd_init();
    kprintf("initrd: %d file(s) embedded\n", initrd_count());

    block_init();
    fat_init();

    net_init();

    shell_session_t sh;
    shell_init(&sh, text_sink, 0);

    int want_gui = vinfo.graphics && !cmdline_has("nogui") && !cmdline_has("text");
    if (cmdline_has("nogui") || cmdline_has("text")) want_gui = 0;

    if (want_gui) {
        /* Draw a clean screen for the desktop; logs stay on COM1. */
        console_use_silent();
        run_desktop_loop();
    }

    /* Text console shell (VGA text mode or pre-GUI framebuffer console). */
    if (vinfo.graphics) fbcon_init();
    else vga_clear();
    kprintf("%s %s text console. Type 'help' for commands, 'gui' to start the desktop.\n\n",
            OS_NAME, OS_VERSION);
    shell_print_prompt(&sh);

    uint32_t last_net = timer_ms();
    for (;;) {
        int k = keyboard_getchar();
        if (k >= 0) {
            shell_feed(&sh, k);
        }
        /* Poll COM1 so headless serial sessions can type at the shell. */
        while ((k = serial_read()) >= 0) {
            shell_feed(&sh, k);
        }
        if (g_request_gui) {
            g_request_gui = 0;
            if (!vinfo.graphics && video_graphics_available()) {
                /* Started from the text console: bring up Bochs VBE if present. */
                video_set_graphics_mode(1024, 768, 32);
            }
            if (vinfo.graphics) {
                console_use_silent();
                run_desktop_loop();
                if (vinfo.graphics && !cmdline_has("nogui")) {
                    /* Desktop was closed or fell back: redraw text console. */
                    fbcon_init();
                } else if (!vinfo.graphics) {
                    vga_clear();
                }
            } else {
                kprintf("gui: no graphics mode available (VGA text only)\n");
            }
            shell_print_prompt(&sh);
        }
        uint32_t now = timer_ms();
        if ((uint32_t)(now - last_net) >= 10) {
            last_net = now;
            net_poll();
        }
        sti();
        hlt();
    }
}
