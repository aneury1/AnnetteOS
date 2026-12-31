/*
 * TinyCC in-OS driver for AnnetteOS.
 *
 * Usage:
 *   tcc [options] <file.c> [program args...]
 *   tcc [options] -e '<C source>' [program args...]
 *   tcc [options] -o <out.elf> <file.c> [file2.c ...]
 *   tcc [options] -o <out.elf> -e '<C source>'
 *   cc  ... (shell alias for tcc)
 *
 * Without -o the driver compiles the source in memory with libtcc
 * (TCC_OUTPUT_MEMORY), relocates it, resolves main(), runs it in the current
 * flat userland address space, and returns main's exit status to the shell.
 * With -o it links a standalone static ELF32 executable against the
 * AnnetteOS runtime image (annette_rt.o), with entry point _start at
 * 0x00800000, and writes it through the VFS write syscall.
 */
#include "annette.h"
#include "libtcc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

void tcc_register_runtime(TCCState *s);
void __tcc_run_atexit(void);

#define MAX_TOKENS 128
#define MAX_OPTS   32
#define MAX_OPT_LEN 512
#define MAX_SOURCES 8

static char tok_src[2048];
static char tok_dst[2048];
static char *tokens[MAX_TOKENS];
static int ntokens;

static char opt_storage[MAX_OPTS][MAX_OPT_LEN];
static const char *opts[MAX_OPTS];
static int nopts;

static void usage(void) {
    printf(
        "TinyCC compiler/runner for AnnetteOS\n"
        "Usage: tcc [options] <file.c> [program args...]\n"
        "       tcc [options] -e '<C source>' [program args...]\n"
        "       tcc [options] -o <out.elf> <file.c> ...\n"
        "Options: -I<dir> -D<name>[=val] -U<name> -include <file>\n"
        "         -o <file> (emit standalone static ELF executable)\n"
        "         -O0/-O1/-O2 -Wall/-W... -std=... -g -f... -m... -nostdinc -w\n"
        "Notes: source files come from initrd, ramfs or FAT; standard headers\n"
        "       are built into tcc.bin.  With -o the output ELF is linked at\n"
        "       0x00800000 with entry _start and can be run with 'run' or './'.\n"
        "Example: tcc -run hello.c\n"
        "         tcc -e 'int main(){ printf(\"hi\\n\"); return 0; }'\n"
        "         tcc -o hello.elf hello.c && run hello.elf\n");
}

static void tokenize(const char *args) {
    ntokens = 0;
    if (!args) args = "";
    size_t n = strlen(args);
    if (n >= sizeof(tok_src)) n = sizeof(tok_src) - 1;
    memcpy(tok_src, args, n);
    tok_src[n] = 0;

    char *r = tok_src;
    char *w = tok_dst;
    char *end = tok_dst + sizeof(tok_dst) - 1;
    while (*r && ntokens < MAX_TOKENS - 1) {
        while (*r == ' ' || *r == '\t') r++;
        if (!*r) break;
        char *start = w;
        while (*r && *r != ' ' && *r != '\t') {
            char c = *r;
            if (c == '\'' || c == '"') {
                char quote = c;
                r++;
                while (*r && *r != quote) {
                    if (quote == '"' && *r == '\\' &&
                        (r[1] == '"' || r[1] == '\\'))
                        r++;
                    if (w < end) *w++ = *r;
                    r++;
                }
                if (*r == quote) r++;
            } else if (c == '\\' && r[1]) {
                r++;
                if (w < end) *w++ = *r++;
            } else {
                if (w < end) *w++ = c;
                r++;
            }
        }
        if (w < end) *w++ = 0;
        tokens[ntokens++] = start;
    }
    tokens[ntokens] = NULL;
}

static void add_opt(const char *a, const char *b) {
    if (nopts >= MAX_OPTS) return;
    char *dst = opt_storage[nopts];
    if (b) {
        size_t la = strlen(a), lb = strlen(b);
        if (la + lb + 1 >= MAX_OPT_LEN) return;
        memcpy(dst, a, la);
        memcpy(dst + la, b, lb);
        dst[la + lb] = 0;
    } else {
        strncpy(dst, a, MAX_OPT_LEN - 1);
        dst[MAX_OPT_LEN - 1] = 0;
    }
    opts[nopts++] = dst;
}

static void compiler_msg(void *opaque, const char *msg) {
    (void)opaque;
    if (!strncmp(msg, "tcc: ", 5))
        fprintf(stderr, "%s\n", msg);
    else
        fprintf(stderr, "tcc: %s\n", msg);
}

static int apply_opts(TCCState *s) {
    for (int i = 0; i < nopts; i++) {
        const char *o = opts[i];
        if (!strncmp(o, "-I", 2) && o[2]) {
            if (tcc_add_include_path(s, o + 2) < 0)
                return -1;
        } else if (!strncmp(o, "-D", 2) && o[2]) {
            tcc_define_symbol(s, o + 2, NULL);
        } else if (!strncmp(o, "-U", 2) && o[2]) {
            tcc_undefine_symbol(s, o + 2);
        } else if (tcc_set_options(s, o) < 0) {
            return -1;
        }
    }
    return 0;
}

static int tcc_driver_main(const char *args) {
    tokenize(args);

    const char *source_files[MAX_SOURCES];
    int nsource_files = 0;
    const char *inline_source = NULL;
    const char *prog_name = "program";
    int source_arg = -1;
    int source_done = 0;
    int opt_error = 0;
    const char *output_file = NULL;
    int output_mode = 0;

    /* Pre-scan for -o / --output so it may appear before or after sources. */
    for (int i = 0; i < ntokens; i++) {
        const char *a = tokens[i];
        if (!strcmp(a, "-o") || !strcmp(a, "-output") || !strcmp(a, "--output")) {
            if (i + 1 >= ntokens) {
                fprintf(stderr, "tcc: option '%s' needs an output file\n", a);
                return 2;
            }
            output_file = tokens[++i];
            output_mode = 1;
        } else if (!strncmp(a, "-o", 2) && a[2]) {
            output_file = a + 2;
            output_mode = 1;
        }
    }

    /* args comes from the shell without the "tcc"/"cc" command word;
     * tokens[0] is the first option or source file. */
    for (int i = 0; i < ntokens; i++) {
        const char *a = tokens[i];
        if (source_done) break; /* remaining tokens are program arguments */
        if (!strcmp(a, "-o") || !strcmp(a, "-output") || !strcmp(a, "--output")) {
            i++; /* value already captured by pre-scan */
            continue;
        }
        if (!strncmp(a, "-o", 2) && a[2])
            continue;
        if (!strcmp(a, "-h") || !strcmp(a, "--help") || !strcmp(a, "-help")) {
            usage();
            return 0;
        }
        if (!strcmp(a, "-run")) {
            continue;
        }
        if (!strcmp(a, "-e") || !strcmp(a, "-eval") || !strcmp(a, "--eval")) {
            if (i + 1 >= ntokens) {
                fprintf(stderr, "tcc: %s needs a source string\n", a);
                return 2;
            }
            inline_source = tokens[++i];
            if (!output_mode) {
                source_arg = i + 1;
                prog_name = "<eval>";
                source_done = 1;
            }
            continue;
        }
        if (!strcmp(a, "--")) {
            if (i + 1 >= ntokens) {
                fprintf(stderr, "tcc: '--' must be followed by a source file\n");
                return 2;
            }
            const char *sf = tokens[++i];
            if (output_mode) {
                if (nsource_files < MAX_SOURCES) source_files[nsource_files++] = sf;
            } else {
                source_files[0] = sf;
                nsource_files = 1;
                source_arg = i + 1;
                prog_name = sf;
                source_done = 1;
            }
            continue;
        }
        if (a[0] == '-' && a[1]) {
            if (!strncmp(a, "-I", 2) || !strncmp(a, "-D", 2) ||
                !strncmp(a, "-U", 2)) {
                if (a[2]) {
                    add_opt(a, NULL);
                } else if (i + 1 < ntokens) {
                    add_opt(a, tokens[++i]);
                } else {
                    fprintf(stderr, "tcc: option '%s' needs an argument\n", a);
                    return 2;
                }
                continue;
            }
            if (!strcmp(a, "-include") || !strcmp(a, "-isystem")) {
                if (i + 1 >= ntokens) {
                    fprintf(stderr, "tcc: option '%s' needs an argument\n", a);
                    return 2;
                }
                char buf[MAX_OPT_LEN];
                snprintf(buf, sizeof(buf), "%s %s", a, tokens[++i]);
                add_opt(buf, NULL);
                continue;
            }
            if (!strcmp(a, "-nostdinc") || !strcmp(a, "-w") ||
                !strcmp(a, "-v") || !strcmp(a, "-vv") ||
                !strncmp(a, "-W", 2) || !strncmp(a, "-O", 2) ||
                !strncmp(a, "-std=", 5) || !strncmp(a, "-f", 2) ||
                !strncmp(a, "-m", 2) || !strncmp(a, "-g", 2)) {
                add_opt(a, NULL);
                continue;
            }
            fprintf(stderr, "tcc: unsupported option '%s'\n", a);
            opt_error = 1;
            break;
        }
        if (output_mode) {
            if (nsource_files >= MAX_SOURCES) {
                fprintf(stderr, "tcc: too many source files\n");
                return 2;
            }
            source_files[nsource_files++] = a;
            prog_name = a;
            continue;
        }
        source_files[0] = a;
        nsource_files = 1;
        source_arg = i + 1;
        prog_name = a;
        source_done = 1;
    }

    if (opt_error) return 2;
    if (output_mode) {
        if (!output_file || !output_file[0]) {
            fprintf(stderr, "tcc: missing output file for -o\n");
            return 2;
        }
        if (!inline_source && nsource_files == 0) {
            usage();
            return 2;
        }
    } else if (!inline_source && nsource_files == 0) {
        usage();
        return 2;
    }

    if (!output_mode) {
        /* Build argv for the compiled program. */
        char *prog_argv[MAX_TOKENS + 2];
        int prog_argc = 0;
        prog_argv[prog_argc++] = (char *)(inline_source ? "<eval>" : prog_name);
        if (source_arg < 0) source_arg = ntokens;
        for (int i = source_arg; i < ntokens && prog_argc < MAX_TOKENS; i++)
            prog_argv[prog_argc++] = tokens[i];
        prog_argv[prog_argc] = NULL;

        TCCState *s = tcc_new();
        if (!s) {
            fprintf(stderr, "tcc: cannot create compiler state (out of memory)\n");
            return 1;
        }
        tcc_set_error_func(s, NULL, compiler_msg);
        if (tcc_set_options(s, "-nostdlib") < 0 || apply_opts(s) != 0) {
            tcc_delete(s);
            return 1;
        }
        if (tcc_set_output_type(s, TCC_OUTPUT_MEMORY) < 0) {
            fprintf(stderr, "tcc: cannot initialize output\n");
            tcc_delete(s);
            return 1;
        }
        tcc_register_runtime(s);

        int rc;
        if (inline_source) {
            rc = tcc_compile_string(s, inline_source);
        } else {
            rc = tcc_add_file(s, source_files[0]);
        }
        if (rc < 0) {
            tcc_delete(s);
            return 1;
        }
        if (tcc_relocate(s) < 0) {
            fprintf(stderr, "tcc: relocation failed\n");
            tcc_delete(s);
            return 1;
        }

        void *entry = tcc_get_symbol(s, "main");
        if (!entry) {
            fprintf(stderr, "tcc: main() not defined\n");
            tcc_delete(s);
            return 1;
        }

        int (*prog_main)(int, char **, char **) =
            (int (*)(int, char **, char **))entry;
        static char *envp[] = { NULL };
        errno = 0;
        int ret = prog_main(prog_argc, prog_argv, envp);
        __tcc_run_atexit();
        tcc_delete(s);
        return ret;
    }

    /* Standalone ELF output mode. */
    TCCState *s = tcc_new();
    if (!s) {
        fprintf(stderr, "tcc: cannot create compiler state (out of memory)\n");
        return 1;
    }
    tcc_set_error_func(s, NULL, compiler_msg);
    if (tcc_set_options(s, "-nostdlib -static -Wl,-Ttext=0x00800000") < 0 ||
        apply_opts(s) != 0) {
        tcc_delete(s);
        return 1;
    }
    if (tcc_set_output_type(s, TCC_OUTPUT_EXE) < 0) {
        fprintf(stderr, "tcc: cannot initialize ELF output\n");
        tcc_delete(s);
        return 1;
    }

    /* Link against the self-contained runtime object embedded in initrd.
     * Do not register tcc.bin-hosted runtime symbols in ELF output mode:
     * they would bake addresses from this process into the output file. */
    if (tcc_add_file(s, "/annette_rt.o") < 0) {
        fprintf(stderr, "tcc: cannot load runtime object /annette_rt.o\n");
        tcc_delete(s);
        return 1;
    }
    if (inline_source) {
        if (tcc_compile_string(s, inline_source) < 0) {
            tcc_delete(s);
            return 1;
        }
    }
    for (int i = 0; i < nsource_files; i++) {
        if (tcc_add_file(s, source_files[i]) < 0) {
            tcc_delete(s);
            return 1;
        }
    }
    if (tcc_output_file(s, output_file) < 0) {
        fprintf(stderr, "tcc: failed to write '%s'\n", output_file);
        tcc_delete(s);
        return 1;
    }
    tcc_delete(s);
    printf("tcc: wrote %s\n", output_file);
    return 0;
}

/* Run the driver on a dedicated stack so TCC's recursive parser never
 * presses against the kernel's 32 KiB boot stack.  Generated programs also
 * inherit this roomy stack while they execute. */
static unsigned char driver_stack[256 * 1024] __attribute__((aligned(16)));
extern int tcc_call_on_stack(void *stack_top, int (*fn)(const char *), const char *arg);

int main(const char *args) {
    void *top = driver_stack + sizeof(driver_stack);
    return tcc_call_on_stack(top, tcc_driver_main, args ? args : "");
}
