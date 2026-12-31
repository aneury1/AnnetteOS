/* C startup glue for standalone ELF programs produced by TinyCC inside
 * AnnetteOS.  Converts the kernel's single command-line string into a
 * conventional argc/argv vector and invokes the user's main(). */
#include <stddef.h>

extern int main(int argc, char **argv, char **envp);
extern void exit(int status);

static char arg_copy[1024];
static char *arg_vec[65];
static char *env_vec[1] = { NULL };

void __annette_start(const char *args) {
    /* The kernel passes only the argument string (without the program name),
     * so provide a conventional argv[0] and place parsed arguments after it. */
    static char fallback[] = "program";
    int argc = 1;
    arg_vec[0] = fallback;
    if (!args) args = "";
    size_t n = 0;
    while (args[n] && n + 1 < sizeof(arg_copy)) {
        arg_copy[n] = args[n];
        n++;
    }
    arg_copy[n] = 0;

    char *p = arg_copy;
    while (*p && argc < 64) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (!*p) break;
        char *out = p;
        char *start = out;
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
            if (*p == '\'' || *p == '"') {
                char quote = *p++;
                while (*p && *p != quote) {
                    if (quote == '"' && *p == '\\' && p[1] &&
                        (p[1] == '"' || p[1] == '\\'))
                        p++;
                    *out++ = *p++;
                }
                if (*p == quote) p++;
            } else if (*p == '\\' && p[1]) {
                p++;
                *out++ = *p++;
            } else {
                *out++ = *p++;
            }
        }
        if (out == start) {
            /* Skip an unterminated quote so parsing always advances. */
            if (*p) p++;
            continue;
        }
        if (*p) p++;
        *out = 0;
        arg_vec[argc++] = start;
    }
    arg_vec[argc] = NULL;
    exit(main(argc, arg_vec, env_vec));
    for (;;) {}
}
