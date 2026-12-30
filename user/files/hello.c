#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    printf("Hello from C compiled inside AnnetteOS! argc=%d\n", argc);
    for (int i = 1; i < argc; i++)
        printf("arg%d = %s\n", i, argv[i]);
    char *buf = malloc(64);
    if (buf) {
        snprintf(buf, 64, "malloc works at %p", (void *)buf);
        puts(buf);
        free(buf);
    }
    return 0;
}
