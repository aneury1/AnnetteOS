/* Hello world userland program for AnnetteOS. */
#include "annette.h"

int main(const char *args) {
    printf("Hello from a ring-0 flat userland binary!\n");
    printf("  argv string : \"%s\"\n", args ? args : "");
    printf("  executable  : loaded at 0x00800000\n");
    printf("  uptime      : %u ms (%u ticks)\n", sys_uptime_ms(), sys_ticks());
    for (int i = 0; i < 3; i++) {
        printf("  tick %d: sleeping 60 ms...\n", i);
        sys_sleep_ms(60);
    }
    printf("Done. exit(0)\n");
    return 0;
}
