/* Prints system information obtained through SYS_GETINFO. */
#include "annette.h"

int main(const char *args) {
    (void)args;
    annette_sysinfo_t info;
    if (sys_getinfo(&info) != 0) {
        puts("sysinfo: SYS_GETINFO failed");
        return 1;
    }
    char ip[16], gw[16];
    format_ip(info.ip, ip);
    format_ip(info.gateway, gw);

    printf("%s %s\n", info.os_name, info.os_version);
    printf("Video      : %s (%ux%u, %u bpp, %s)\n", info.video_name,
           info.video_width, info.video_height, info.video_bpp,
           info.video_graphics ? "graphics" : "text");
    printf("Memory     : %u KiB upper, heap %u/%u KiB used\n",
           info.mem_upper_kb, info.heap_used / 1024, info.heap_total / 1024);
    printf("Files      : %u initrd, %u ramfs\n", info.initrd_files, info.ramfs_files);
    printf("Network    : %s/%s\n", ip, gw);
    printf("Uptime     : %u ms, %u ticks\n", info.uptime_ms, info.ticks);
    return 0;
}
