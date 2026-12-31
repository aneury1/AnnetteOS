#include "annette.h"
#include <stdarg.h>
#include <limits.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <dirent.h>
#include <time.h>
#include <math.h>
#include <assert.h>

int errno;
#define FS_PATH_MAX_LOCAL 160

/* ------------------------------------------------------------------ */
/* small first-fit heap for native userland programs */

#define USER_HEAP_SIZE (4u * 1024u * 1024u)
#define USER_BLOCK_ALIGN 16u

typedef struct UserHeapBlock {
    uint32_t size;
    uint32_t free;
    struct UserHeapBlock *next;
    struct UserHeapBlock *prev;
} UserHeapBlock;

static unsigned char user_heap[USER_HEAP_SIZE] __attribute__((aligned(16)));
static UserHeapBlock *user_heap_head;

static uint32_t user_align_up(uint32_t n) {
    return (n + (USER_BLOCK_ALIGN - 1)) & ~(USER_BLOCK_ALIGN - 1);
}

static void user_heap_init(void) {
    if (user_heap_head) return;
    user_heap_head = (UserHeapBlock *)user_heap;
    user_heap_head->size = USER_HEAP_SIZE;
    user_heap_head->free = 1;
    user_heap_head->next = 0;
    user_heap_head->prev = 0;
}

void *malloc(size_t size) {
    user_heap_init();
    if (size == 0) size = 1;
    if (size > USER_HEAP_SIZE - sizeof(UserHeapBlock) - USER_BLOCK_ALIGN) {
        errno = ENOMEM;
        return 0;
    }
    uint32_t need = user_align_up((uint32_t)size + (uint32_t)sizeof(UserHeapBlock));
    if (need < sizeof(UserHeapBlock) + USER_BLOCK_ALIGN)
        need = sizeof(UserHeapBlock) + USER_BLOCK_ALIGN;
    for (UserHeapBlock *b = user_heap_head; b; b = b->next) {
        if (!b->free || b->size < need) continue;
        if (b->size >= need + sizeof(UserHeapBlock) + USER_BLOCK_ALIGN) {
            UserHeapBlock *r = (UserHeapBlock *)((unsigned char *)b + need);
            r->size = b->size - need;
            r->free = 1;
            r->next = b->next;
            r->prev = b;
            if (b->next) b->next->prev = r;
            b->next = r;
            b->size = need;
        }
        b->free = 0;
        return (unsigned char *)b + sizeof(UserHeapBlock);
    }
    errno = ENOMEM;
    return 0;
}

void free(void *ptr) {
    if (!ptr) return;
    UserHeapBlock *b = (UserHeapBlock *)((unsigned char *)ptr - sizeof(UserHeapBlock));
    b->free = 1;
    if (b->next && b->next->free) {
        UserHeapBlock *n = b->next;
        b->size += n->size;
        b->next = n->next;
        if (n->next) n->next->prev = b;
    }
    if (b->prev && b->prev->free) {
        UserHeapBlock *p = b->prev;
        p->size += b->size;
        p->next = b->next;
        if (b->next) b->next->prev = p;
    }
}

void *calloc(size_t nmemb, size_t size) {
    if (nmemb != 0 && size > ((size_t)-1) / nmemb) { errno = ENOMEM; return 0; }
    size_t total = nmemb * size;
    void *p = malloc(total);
    if (p) memset(p, 0, total);
    return p;
}

void *realloc(void *ptr, size_t size) {
    if (!ptr) return malloc(size);
    if (size == 0) { free(ptr); return 0; }
    UserHeapBlock *b = (UserHeapBlock *)((unsigned char *)ptr - sizeof(UserHeapBlock));
    uint32_t need = user_align_up((uint32_t)size + (uint32_t)sizeof(UserHeapBlock));
    if (need < sizeof(UserHeapBlock) + USER_BLOCK_ALIGN)
        need = sizeof(UserHeapBlock) + USER_BLOCK_ALIGN;
    if (b->size >= need) return ptr;
    void *np = malloc(size);
    if (!np) return 0;
    uint32_t old = b->size - (uint32_t)sizeof(UserHeapBlock);
    memcpy(np, ptr, old < size ? old : (uint32_t)size);
    free(ptr);
    return np;
}

/* ------------------------------------------------------------------ */
/* string / memory */

size_t strlen(const char *s) {
    const char *p = s;
    while (*p) p++;
    return (size_t)(p - s);
}

size_t strnlen(const char *s, size_t maxlen) {
    size_t n = 0;
    while (n < maxlen && s[n]) n++;
    return n;
}

int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i] || !a[i]) return (unsigned char)a[i] - (unsigned char)b[i];
    }
    return 0;
}

static int lower_ascii(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

int strcasecmp(const char *a, const char *b) {
    while (*a && lower_ascii((unsigned char)*a) == lower_ascii((unsigned char)*b)) { a++; b++; }
    return lower_ascii((unsigned char)*a) - lower_ascii((unsigned char)*b);
}

int strncasecmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        int ca = lower_ascii((unsigned char)a[i]);
        int cb = lower_ascii((unsigned char)b[i]);
        if (ca != cb || !a[i]) return ca - cb;
    }
    return 0;
}

char *strchr(const char *s, int c) {
    while (*s) {
        if (*s == (char)c) return (char *)s;
        s++;
    }
    return (c == 0) ? (char *)s : 0;
}

char *strrchr(const char *s, int c) {
    const char *last = 0;
    do {
        if (*s == (char)c) last = s;
    } while (*s++);
    return (char *)last;
}

char *strstr(const char *haystack, const char *needle) {
    if (!*needle) return (char *)haystack;
    size_t nlen = strlen(needle);
    for (; *haystack; haystack++) {
        if (*haystack == *needle && strncmp(haystack, needle, nlen) == 0)
            return (char *)haystack;
    }
    return 0;
}

size_t strspn(const char *s, const char *accept) {
    size_t n = 0;
    while (s[n] && strchr(accept, s[n])) n++;
    return n;
}

size_t strcspn(const char *s, const char *reject) {
    size_t n = 0;
    while (s[n] && !strchr(reject, s[n])) n++;
    return n;
}

char *strpbrk(const char *s, const char *accept) {
    while (*s) {
        if (strchr(accept, *s)) return (char *)s;
        s++;
    }
    return 0;
}

static char *strtok_save;
char *strtok(char *str, const char *delim) {
    char *p = str ? str : strtok_save;
    if (!p) return 0;
    p += strspn(p, delim);
    if (!*p) { strtok_save = 0; return 0; }
    char *e = p + strcspn(p, delim);
    if (*e) { *e = 0; strtok_save = e + 1; }
    else strtok_save = 0;
    return p;
}

char *strcpy(char *dst, const char *src) {
    char *d = dst;
    while ((*d++ = *src++)) {}
    return dst;
}

char *strncpy(char *dst, const char *src, size_t n) {
    size_t i = 0;
    for (; i < n && src[i]; i++) dst[i] = src[i];
    for (; i < n; i++) dst[i] = 0;
    return dst;
}

char *strcat(char *dst, const char *src) {
    char *d = dst + strlen(dst);
    while ((*d++ = *src++)) {}
    return dst;
}

char *strncat(char *dst, const char *src, size_t n) {
    char *d = dst + strlen(dst);
    while (n-- && *src) *d++ = *src++;
    *d = 0;
    return dst;
}

char *strdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

char *strndup(const char *s, size_t n) {
    size_t len = strnlen(s, n);
    char *p = (char *)malloc(len + 1);
    if (p) { memcpy(p, s, len); p[len] = 0; }
    return p;
}

void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
    return dst;
}

void *memmove(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (d == s || n == 0) return dst;
    if (d < s) {
        for (size_t i = 0; i < n; i++) d[i] = s[i];
    } else {
        for (size_t i = n; i > 0; i--) d[i - 1] = s[i - 1];
    }
    return dst;
}

void *memset(void *dst, int c, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    for (size_t i = 0; i < n; i++) d[i] = (uint8_t)c;
    return dst;
}

int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *p = (const uint8_t *)a;
    const uint8_t *q = (const uint8_t *)b;
    for (size_t i = 0; i < n; i++) {
        if (p[i] != q[i]) return (int)p[i] - (int)q[i];
    }
    return 0;
}

void *memchr(const void *s, int c, size_t n) {
    const uint8_t *p = (const uint8_t *)s;
    for (size_t i = 0; i < n; i++) if (p[i] == (uint8_t)c) return (void *)(p + i);
    return 0;
}

void *memrchr(const void *s, int c, size_t n) {
    const uint8_t *p = (const uint8_t *)s;
    while (n--) if (p[n] == (uint8_t)c) return (void *)(p + n);
    return 0;
}

void bzero(void *s, size_t n) { memset(s, 0, n); }

char *strerror(int errnum) {
    switch (errnum) {
    case 0: return "Success";
    case ENOENT: return "No such file or directory";
    case EIO: return "I/O error";
    case EBADF: return "Bad file descriptor";
    case ENOMEM: return "Out of memory";
    case EACCES: return "Permission denied";
    case EEXIST: return "File exists";
    case EINVAL: return "Invalid argument";
    case ERANGE: return "Result out of range";
    case ENOSYS: return "Function not implemented";
    default: return "Error";
    }
}

/* ------------------------------------------------------------------ */
/* ctype */

int isdigit(int c) { return c >= '0' && c <= '9'; }
int isupper(int c) { return c >= 'A' && c <= 'Z'; }
int islower(int c) { return c >= 'a' && c <= 'z'; }
int isalpha(int c) { return isupper(c) || islower(c); }
int isalnum(int c) { return isalpha(c) || isdigit(c); }
int isspace(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
int isxdigit(int c) { return isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int isprint(int c) { return c >= 32 && c < 127; }
int isgraph(int c) { return c > 32 && c < 127; }
int iscntrl(int c) { return (c >= 0 && c < 32) || c == 127; }
int ispunct(int c) { return isgraph(c) && !isalnum(c); }
int toupper(int c) { return islower(c) ? c - 32 : c; }
int tolower(int c) { return isupper(c) ? c + 32 : c; }

/* ------------------------------------------------------------------ */
/* numeric conversions / stdlib */

int abs(int x) { return x < 0 ? -x : x; }
long labs(long x) { return x < 0 ? -x : x; }
long long llabs(long long x) { return x < 0 ? -x : x; }

static int digit_val(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    return -1;
}

unsigned long long strtoull(const char *nptr, char **endptr, int base) {
    const char *s = nptr;
    while (isspace((unsigned char)*s)) s++;
    int neg = 0;
    if (*s == '+' || *s == '-') { neg = (*s == '-'); s++; }
    if (base == 0) {
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; s += 2; }
        else if (s[0] == '0') base = 8;
        else base = 10;
    } else if (base == 16 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
    }
    if (base < 2 || base > 36) {
        if (endptr) *endptr = (char *)nptr;
        errno = EINVAL;
        return 0;
    }
    unsigned long long v = 0;
    int any = 0, overflow = 0;
    for (;;) {
        int d = digit_val((unsigned char)*s);
        if (d < 0 || d >= base) break;
        unsigned long long lim = UINT64_MAX / (unsigned)base;
        unsigned long long rem = UINT64_MAX % (unsigned)base;
        if (v > lim || (v == lim && (unsigned)d > rem)) overflow = 1;
        v = v * (unsigned)base + (unsigned)d;
        s++;
        any = 1;
    }
    if (overflow) errno = ERANGE;
    if (endptr) *endptr = (char *)(any ? s : nptr);
    return neg ? (unsigned long long)(-v) : v;
}

unsigned long strtoul(const char *nptr, char **endptr, int base) {
    return (unsigned long)strtoull(nptr, endptr, base);
}

long strtol(const char *nptr, char **endptr, int base) {
    return (long)strtoull(nptr, endptr, base);
}

long long strtoll(const char *nptr, char **endptr, int base) {
    return (long long)strtoull(nptr, endptr, base);
}

int atoi(const char *s) { return (int)strtol(s, 0, 10); }
long atol(const char *s) { return strtol(s, 0, 10); }

double strtod(const char *nptr, char **endptr) {
    const char *s = nptr;
    while (isspace((unsigned char)*s)) s++;
    int neg = 0;
    if (*s == '+' || *s == '-') { neg = (*s == '-'); s++; }
    double v = 0.0;
    int any = 0;
    while (*s >= '0' && *s <= '9') { v = v * 10.0 + (*s - '0'); s++; any = 1; }
    if (*s == '.') {
        double scale = 0.1;
        s++;
        while (*s >= '0' && *s <= '9') {
            v += (*s - '0') * scale;
            scale *= 0.1;
            s++;
            any = 1;
        }
    }
    if (*s == 'e' || *s == 'E') {
        const char *save = s;
        char *ep;
        long e = strtol(s + 1, &ep, 10);
        if (ep != s + 1) {
            s = ep;
            while (e > 0) { v *= 10.0; e--; }
            while (e < 0) { v /= 10.0; e++; }
        } else s = save;
    }
    if (endptr) *endptr = (char *)(any ? s : nptr);
    return neg ? -v : v;
}

float strtof(const char *nptr, char **endptr) { return (float)strtod(nptr, endptr); }
long double strtold(const char *nptr, char **endptr) { return (long double)strtod(nptr, endptr); }
double atof(const char *s) { return strtod(s, 0); }

static void swap_bytes(unsigned char *a, unsigned char *b, size_t n) {
    while (n--) { unsigned char t = *a; *a++ = *b; *b++ = t; }
}

static void sift_down(unsigned char *base, size_t start, size_t end, size_t size,
                      int (*cmp)(const void *, const void *)) {
    size_t root = start;
    while (root * 2 + 1 <= end) {
        size_t child = root * 2 + 1;
        size_t sw = root;
        if (cmp(base + sw * size, base + child * size) < 0) sw = child;
        if (child + 1 <= end && cmp(base + sw * size, base + (child + 1) * size) < 0)
            sw = child + 1;
        if (sw == root) return;
        swap_bytes(base + root * size, base + sw * size, size);
        root = sw;
    }
}

void qsort(void *base, size_t nmemb, size_t size,
           int (*compar)(const void *, const void *)) {
    if (!base || nmemb < 2 || !size || !compar) return;
    unsigned char *p = (unsigned char *)base;
    for (size_t start = nmemb / 2; start > 0; start--)
        sift_down(p, start - 1, nmemb - 1, size, compar);
    for (size_t end = nmemb - 1; end > 0; end--) {
        swap_bytes(p, p + end * size, size);
        sift_down(p, 0, end - 1, size, compar);
    }
}

void *bsearch(const void *key, const void *base, size_t nmemb, size_t size,
              int (*compar)(const void *, const void *)) {
    const unsigned char *p = (const unsigned char *)base;
    size_t lo = 0, hi = nmemb;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = compar(key, p + mid * size);
        if (c == 0) return (void *)(p + mid * size);
        if (c < 0) hi = mid;
        else lo = mid + 1;
    }
    return 0;
}

static unsigned int rand_seed = 1;
int rand(void) {
    rand_seed = rand_seed * 1103515245u + 12345u;
    return (int)((rand_seed >> 1) & 0x7fffffff);
}
void srand(unsigned int seed) { rand_seed = seed; }
char *getenv(const char *name) { (void)name; return 0; }
char *realpath(const char *path, char *resolved_path) {
    if (!path) return 0;
    size_t n = strlen(path) + 1;
    if (!resolved_path) resolved_path = (char *)malloc(n);
    if (!resolved_path) return 0;
    memcpy(resolved_path, path, n);
    return resolved_path;
}
int system(const char *command) { (void)command; return -1; }

/* ------------------------------------------------------------------ */
/* process */

static void (*atexit_funcs[16])(void);
static int atexit_count;

int atexit(void (*func)(void)) {
    if (!func || atexit_count >= 16) return -1;
    atexit_funcs[atexit_count++] = func;
    return 0;
}

void exit(int status) {
    while (atexit_count > 0) {
        void (*fn)(void) = atexit_funcs[--atexit_count];
        if (fn) fn();
    }
    sys_exit(status);
    for (;;) {}
}
void _exit(int status) { sys_exit(status); for (;;) {} }
void _Exit(int status) { sys_exit(status); for (;;) {} }
void abort(void) {
    sys_write("abort()\n", 8);
    sys_exit(134);
    for (;;) {}
}
void __assert_fail(const char *expr, const char *file, int line) {
    printf("assertion failed: %s at %s:%d\n", expr ? expr : "?", file ? file : "?", line);
    abort();
}

/* ------------------------------------------------------------------ */
/* FILE streams and descriptor table */

struct _FILE {
    int fd;
    int heap;
    int eof;
    int err;
};

static FILE std_streams[3] = {
    { 0, 0, 0, 0 },
    { 1, 0, 0, 0 },
    { 2, 0, 0, 0 },
};
FILE *stdin = &std_streams[0];
FILE *stdout = &std_streams[1];
FILE *stderr = &std_streams[2];

#define MAX_UFDS 16
#define UFILE_MAX (2u * 1024u * 1024u)
typedef struct {
    int used;
    int writable;
    int append;
    int pos;
    int size;
    int cap;
    char *data;
    char path[160];
} UFile;
static UFile ufds[MAX_UFDS];

static UFile *ufile_get(int fd) {
    int i = fd - 3;
    if (i < 0 || i >= MAX_UFDS || !ufds[i].used) return 0;
    return &ufds[i];
}

static int ufile_slot(void) {
    for (int i = 0; i < MAX_UFDS; i++) if (!ufds[i].used) return i;
    return -1;
}

static int ufile_reserve(UFile *f, int need) {
    if (need <= f->cap) return 0;
    int ncap = f->cap ? f->cap : 1024;
    while (ncap < need) {
        if (ncap > (int)UFILE_MAX / 2) { ncap = (int)UFILE_MAX; break; }
        ncap *= 2;
    }
    if (need > ncap) { errno = ENOSPC; return -1; }
    char *p = (char *)realloc(f->data, (size_t)ncap);
    if (!p) { errno = ENOMEM; return -1; }
    f->data = p;
    f->cap = ncap;
    return 0;
}

int open(const char *path, int flags, ...) {
    if (!path) { errno = EINVAL; return -1; }
    int slot = ufile_slot();
    if (slot < 0) { errno = ENOMEM; return -1; }
    UFile *f = &ufds[slot];
    memset(f, 0, sizeof(*f));
    strncpy(f->path, path, sizeof(f->path) - 1);
    int writable = (flags & (O_WRONLY | O_RDWR | O_CREAT | O_TRUNC | O_APPEND)) != 0;
    if (writable) {
        f->writable = 1;
        f->append = (flags & O_APPEND) != 0;
        if (!(flags & O_TRUNC)) {
            annette_stat_t st;
            if (sys_stat_path(path, &st) == 0 && !st.is_dir && st.size > 0 && st.size <= UFILE_MAX) {
                if (ufile_reserve(f, (int)st.size) == 0) {
                    int n = sys_readfile(path, f->data, st.size);
                    if (n > 0) f->size = n;
                }
            }
        }
        f->pos = f->append ? f->size : 0;
        f->used = 1;
        return slot + 3;
    }
    annette_stat_t st;
    if (sys_stat_path(path, &st) != 0 || st.is_dir) { errno = ENOENT; return -1; }
    if (st.size > UFILE_MAX) { errno = ENOSPC; return -1; }
    if (ufile_reserve(f, (int)st.size) != 0) return -1;
    int n = sys_readfile(path, f->data, st.size);
    if (n < 0) {
        free(f->data);
        memset(f, 0, sizeof(*f));
        errno = ENOENT;
        return -1;
    }
    f->size = n;
    f->pos = 0;
    f->used = 1;
    return slot + 3;
}

int close(int fd) {
    UFile *f = ufile_get(fd);
    if (!f) { errno = EBADF; return -1; }
    int rc = 0;
    if (f->writable) {
        if (sys_writefile(f->path, f->data, (uint32_t)f->size) != 0) rc = -1;
    }
    if (f->data) free(f->data);
    memset(f, 0, sizeof(*f));
    return rc;
}

ssize_t read(int fd, void *buf, size_t count) {
    if (fd == 0) {
        if (!count) return 0;
        int c = sys_getchar();
        if (c < 0) return 0;
        *(unsigned char *)buf = (unsigned char)c;
        return 1;
    }
    UFile *f = ufile_get(fd);
    if (!f) { errno = EBADF; return -1; }
    if (f->pos >= f->size) return 0;
    size_t n = (size_t)(f->size - f->pos);
    if (n > count) n = count;
    memcpy(buf, f->data + f->pos, n);
    f->pos += (int)n;
    return (ssize_t)n;
}

ssize_t write(int fd, const void *buf, size_t count) {
    if (fd == 1 || fd == 2 || fd == 0) {
        int r = sys_write((const char *)buf, (uint32_t)count);
        return r < 0 ? -1 : (ssize_t)r;
    }
    UFile *f = ufile_get(fd);
    if (!f || !f->writable) { errno = EBADF; return -1; }
    if (f->append) f->pos = f->size;
    int end = f->pos + (int)count;
    if (ufile_reserve(f, end) != 0) return -1;
    if (f->pos > f->size) memset(f->data + f->size, 0, (size_t)(f->pos - f->size));
    memcpy(f->data + f->pos, buf, count);
    f->pos = end;
    if (f->pos > f->size) f->size = f->pos;
    return (ssize_t)count;
}

off_t lseek(int fd, off_t offset, int whence) {
    if (fd == 0 || fd == 1 || fd == 2) return -1;
    UFile *f = ufile_get(fd);
    if (!f) { errno = EBADF; return -1; }
    long np;
    if (whence == SEEK_SET) np = offset;
    else if (whence == SEEK_CUR) np = (long)f->pos + offset;
    else if (whence == SEEK_END) np = (long)f->size + offset;
    else { errno = EINVAL; return -1; }
    if (np < 0) { errno = EINVAL; return -1; }
    f->pos = (int)np;
    return np;
}

int unlink(const char *path) {
    if (!path) { errno = EINVAL; return -1; }
    return sys_unlink(path) == 0 ? 0 : -1;
}
int remove(const char *path) { return unlink(path); }
int rename(const char *oldpath, const char *newpath) {
    if (!oldpath || !newpath) { errno = EINVAL; return -1; }
    annette_stat_t st;
    if (sys_stat_path(oldpath, &st) != 0 || st.is_dir) { errno = ENOENT; return -1; }
    if (st.size > UFILE_MAX) { errno = ENOSPC; return -1; }
    char *buf = (char *)malloc(st.size ? st.size : 1);
    if (!buf) { errno = ENOMEM; return -1; }
    int n = sys_readfile(oldpath, buf, st.size);
    if (n < 0) { free(buf); errno = ENOENT; return -1; }
    if (sys_writefile(newpath, buf, (uint32_t)n) != 0) { free(buf); return -1; }
    free(buf);
    sys_unlink(oldpath);
    return 0;
}
int mkdir(const char *path, int mode) { (void)mode; return path && sys_mkdir(path) == 0 ? 0 : -1; }
int rmdir(const char *path) { return path && sys_rmdir(path) == 0 ? 0 : -1; }
int access(const char *path, int mode) {
    (void)mode;
    annette_stat_t st;
    return (path && sys_stat_path(path, &st) == 0) ? 0 : -1;
}
int isatty(int fd) { return fd >= 0 && fd <= 2; }
char *getcwd(char *buf, size_t size) {
    char tmp[FS_PATH_MAX_LOCAL];
    if (!buf) {
        if (sys_getcwd(tmp, sizeof(tmp)) != 0) return 0;
        buf = (char *)malloc(strlen(tmp) + 1);
        if (!buf) return 0;
        strcpy(buf, tmp);
        return buf;
    }
    if (size < 2) { errno = ERANGE; return 0; }
    if (sys_getcwd(tmp, sizeof(tmp)) != 0) return 0;
    if (strlen(tmp) + 1 > size) { errno = ERANGE; return 0; }
    strcpy(buf, tmp);
    return buf;
}

int stat(const char *path, struct stat *st) {
    if (!path || !st) { errno = EINVAL; return -1; }
    annette_stat_t as;
    if (sys_stat_path(path, &as) != 0 || !as.exists) { errno = ENOENT; return -1; }
    memset(st, 0, sizeof(*st));
    st->st_size = as.size;
    st->st_isdir = as.is_dir;
    st->st_is_fat = as.is_fat;
    st->st_mode = as.is_dir ? S_IFDIR : S_IFREG;
    return 0;
}
int fstat(int fd, struct stat *st) {
    if (fd >= 3) {
        UFile *f = ufile_get(fd);
        if (!f) { errno = EBADF; return -1; }
        memset(st, 0, sizeof(*st));
        st->st_size = (uint32_t)f->size;
        st->st_mode = S_IFREG;
        return 0;
    }
    errno = EBADF;
    return -1;
}

struct __dirstream {
    annette_dirent_t entries[64];
    int count;
    int pos;
};

DIR *opendir(const char *name) {
    if (!name) { errno = EINVAL; return 0; }
    DIR *d = (DIR *)malloc(sizeof(DIR));
    if (!d) return 0;
    memset(d, 0, sizeof(*d));
    int n = sys_readdir(name, d->entries, 64);
    if (n < 0) { free(d); errno = ENOENT; return 0; }
    d->count = n;
    d->pos = 0;
    return d;
}

struct dirent *readdir(DIR *dirp) {
    static struct dirent de;
    if (!dirp || dirp->pos >= dirp->count) return 0;
    annette_dirent_t *e = &dirp->entries[dirp->pos++];
    memset(&de, 0, sizeof(de));
    strncpy(de.d_name, e->name, sizeof(de.d_name) - 1);
    de.d_type = e->is_dir ? DT_DIR : DT_REG;
    de.d_size = e->size;
    return &de;
}

int closedir(DIR *dirp) {
    if (!dirp) { errno = EINVAL; return -1; }
    free(dirp);
    return 0;
}

/* ------------------------------------------------------------------ */
/* FILE API */

FILE *fdopen(int fd, const char *mode) {
    (void)mode;
    FILE *f = (FILE *)calloc(1, sizeof(FILE));
    if (!f) return 0;
    f->fd = fd;
    f->heap = 1;
    return f;
}

FILE *fopen(const char *path, const char *mode) {
    if (!path || !mode) return 0;
    int flags = O_RDONLY;
    if (mode[0] == 'w') flags = O_WRONLY | O_CREAT | O_TRUNC;
    else if (mode[0] == 'a') flags = O_WRONLY | O_CREAT | O_APPEND;
    else if (strchr(mode, '+')) flags = O_RDWR | O_CREAT;
    int fd = open(path, flags);
    if (fd < 0) return 0;
    FILE *f = fdopen(fd, mode);
    if (!f) close(fd);
    return f;
}

FILE *freopen(const char *path, const char *mode, FILE *stream) {
    if (!stream) return 0;
    if (!path) return stream;
    FILE *nf = fopen(path, mode);
    if (!nf) return 0;
    *stream = *nf;
    free(nf);
    return stream;
}

int fclose(FILE *stream) {
    if (!stream) return EOF;
    int rc = close(stream->fd);
    if (stream->heap) free(stream);
    return rc == 0 ? 0 : EOF;
}

int fflush(FILE *stream) { (void)stream; return 0; }

size_t fread(void *ptr, size_t size, size_t nmemb, FILE *stream) {
    if (!stream || size == 0 || nmemb == 0) return 0;
    size_t total = size * nmemb;
    ssize_t n = read(stream->fd, ptr, total);
    if (n <= 0) {
        if (n == 0) stream->eof = 1;
        else stream->err = 1;
        return 0;
    }
    return (size_t)n / size;
}

size_t fwrite(const void *ptr, size_t size, size_t nmemb, FILE *stream) {
    if (!stream || size == 0 || nmemb == 0) return 0;
    size_t total = size * nmemb;
    ssize_t n = write(stream->fd, ptr, total);
    if (n < 0) { stream->err = 1; return 0; }
    return (size_t)n / size;
}

int fgetc(FILE *stream) {
    unsigned char c;
    if (!stream) return EOF;
    ssize_t n = read(stream->fd, &c, 1);
    if (n <= 0) {
        if (n == 0) stream->eof = 1;
        else stream->err = 1;
        return EOF;
    }
    return c;
}
int getc(FILE *stream) { return fgetc(stream); }
int ungetc(int c, FILE *stream) { (void)c; (void)stream; return EOF; }

int fputc(int c, FILE *stream) {
    unsigned char ch = (unsigned char)c;
    if (write(stream ? stream->fd : 1, &ch, 1) != 1) return EOF;
    return ch;
}
int putc(int c, FILE *stream) { return fputc(c, stream); }
int putchar(int c) { return fputc(c, stdout); }

char *fgets(char *s, int size, FILE *stream) {
    if (!s || size <= 0 || !stream) return 0;
    int i = 0;
    while (i < size - 1) {
        int c = fgetc(stream);
        if (c == EOF) break;
        s[i++] = (char)c;
        if (c == '\n') break;
    }
    if (i == 0) return 0;
    s[i] = 0;
    return s;
}

int fputs(const char *s, FILE *stream) {
    if (!s) return EOF;
    size_t n = strlen(s);
    if (n == 0) return 0;
    return fwrite(s, 1, n, stream) == n ? 0 : EOF;
}

int puts(const char *s) {
    if (fputs(s, stdout) == EOF) return EOF;
    return fputc('\n', stdout) == EOF ? EOF : 0;
}

int fseek(FILE *stream, long offset, int whence) {
    if (!stream) return -1;
    return lseek(stream->fd, offset, whence) < 0 ? -1 : 0;
}
long ftell(FILE *stream) {
    if (!stream) return -1;
    return (long)lseek(stream->fd, 0, SEEK_CUR);
}
void rewind(FILE *stream) { if (stream) fseek(stream, 0, SEEK_SET); }
int feof(FILE *stream) { return stream ? stream->eof : 0; }
int ferror(FILE *stream) { return stream ? stream->err : 0; }
void clearerr(FILE *stream) { if (stream) { stream->eof = 0; stream->err = 0; } }
int fileno(FILE *stream) { return stream ? stream->fd : -1; }
int getchar(void) { return sys_getchar(); }
int readline(char *buf, int max) {
    if (max <= 0) return 0;
    return sys_readline(buf, (uint32_t)max);
}

/* ------------------------------------------------------------------ */
/* printf formatting */

typedef struct {
    char *buf;
    size_t cap;
    size_t len;
    int to_buf;
    int fd;
    char tmp[256];
    int ntmp;
} Out;

static void out_flush(Out *o) {
    if (!o->to_buf && o->ntmp > 0) {
        write(o->fd, o->tmp, (size_t)o->ntmp);
        o->ntmp = 0;
    }
}

static void out_ch(Out *o, char c) {
    if (o->to_buf) {
        if (o->cap > 0 && o->len < o->cap - 1) o->buf[o->len] = c;
        o->len++;
    } else {
        if (o->ntmp == (int)sizeof(o->tmp)) out_flush(o);
        o->tmp[o->ntmp++] = c;
        o->len++;
    }
}

static void out_strn(Out *o, const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) out_ch(o, s[i]);
}
static void out_pad(Out *o, char c, int n) { while (n-- > 0) out_ch(o, c); }

static void format_fixed(Out *o, double value, int precision, int width,
                         int left, char pad) {
    char tmp[128];
    int neg = 0;
    if (value < 0) { neg = 1; value = -value; }
    if (precision < 0) precision = 6;
    if (precision > 30) precision = 30;
    double round = 0.5;
    for (int i = 0; i < precision; i++) round /= 10.0;
    value += round;
    unsigned long long ip = (unsigned long long)value;
    double frac = value - (double)ip;
    char digits[64];
    int nd = 0;
    if (ip == 0) digits[nd++] = '0';
    while (ip && nd < 60) { digits[nd++] = (char)('0' + (ip % 10)); ip /= 10; }
    int p = 0;
    if (neg) tmp[p++] = '-';
    while (nd && p < (int)sizeof(tmp) - 2) tmp[p++] = digits[--nd];
    if (precision > 0) {
        if (p < (int)sizeof(tmp) - 2) tmp[p++] = '.';
        for (int i = 0; i < precision && p < (int)sizeof(tmp) - 1; i++) {
            frac *= 10.0;
            int d = (int)frac;
            if (d < 0) d = 0;
            if (d > 9) d = 9;
            tmp[p++] = (char)('0' + d);
            frac -= d;
        }
    }
    int len = p;
    int padn = width > len ? width - len : 0;
    if (!left && pad != '-') out_pad(o, pad, padn);
    out_strn(o, tmp, (size_t)len);
    if (left) out_pad(o, ' ', padn);
}

static void format_uint(Out *o, unsigned long long v, int base, int upper,
                        int width, int precision, int left, char pad,
                        int neg, const char *prefix) {
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char num[80];
    int n = 0;
    if (v == 0) {
        if (precision != 0) num[n++] = '0';
    } else {
        while (v && n < (int)sizeof(num)) {
            num[n++] = digits[v % (unsigned)base];
            v /= (unsigned)base;
        }
    }
    int plen = prefix ? (int)strlen(prefix) : 0;
    int signlen = neg ? 1 : 0;
    int zeros = precision > n ? precision - n : 0;
    int len = signlen + plen + zeros + n;
    int padn = width > len ? width - len : 0;
    if (!left && (pad == ' ' || precision >= 0)) out_pad(o, ' ', padn);
    if (neg) out_ch(o, '-');
    if (prefix) out_strn(o, prefix, (size_t)plen);
    if (!left && pad == '0' && precision < 0) out_pad(o, '0', padn);
    out_pad(o, '0', zeros);
    while (n--) out_ch(o, num[n]);
    if (left) out_pad(o, ' ', padn);
}

static int vformat(Out *o, const char *fmt, va_list ap) {
    const char *p = fmt;
    while (*p) {
        if (*p != '%') { out_ch(o, *p++); continue; }
        p++;
        if (*p == '%') { out_ch(o, '%'); p++; continue; }
        int left = 0, plus = 0, space = 0, alt = 0, zero = 0;
        for (;;) {
            if (*p == '-') left = 1;
            else if (*p == '+') plus = 1;
            else if (*p == ' ') space = 1;
            else if (*p == '#') alt = 1;
            else if (*p == '0') zero = 1;
            else break;
            p++;
        }
        int width = 0;
        if (*p == '*') {
            width = va_arg(ap, int);
            if (width < 0) { left = 1; width = -width; }
            p++;
        } else {
            while (*p >= '0' && *p <= '9') { width = width * 10 + (*p - '0'); p++; }
        }
        int precision = -1;
        if (*p == '.') {
            p++;
            precision = 0;
            if (*p == '*') {
                precision = va_arg(ap, int);
                if (precision < 0) precision = -1;
                p++;
            } else {
                while (*p >= '0' && *p <= '9') { precision = precision * 10 + (*p - '0'); p++; }
            }
        }
        int len = 0;
        if (*p == 'h') { p++; if (*p == 'h') { p++; len = -2; } else len = -1; }
        else if (*p == 'l') { p++; if (*p == 'l') { p++; len = 2; } else len = 1; }
        else if (*p == 'L') { p++; len = 3; }
        else if (*p == 'z' || *p == 't' || *p == 'j') { p++; len = 1; }
        char spec = *p ? *p++ : 0;
        if (!spec) break;
        char pad = (zero && !left) ? '0' : ' ';
        switch (spec) {
        case 'd':
        case 'i': {
            long long v;
            if (len == 2) v = va_arg(ap, long long);
            else if (len == 1) v = va_arg(ap, long);
            else v = va_arg(ap, int);
            int neg = v < 0;
            unsigned long long u = neg ? 0ULL - (unsigned long long)v : (unsigned long long)v;
            const char *prefix = neg ? "" : (plus ? "+" : (space ? " " : ""));
            format_uint(o, u, 10, 0, width, precision, left, pad, neg, prefix);
            break;
        }
        case 'u':
        case 'o':
        case 'x':
        case 'X': {
            unsigned long long v;
            if (len == 2) v = va_arg(ap, unsigned long long);
            else if (len == 1) v = va_arg(ap, unsigned long);
            else v = va_arg(ap, unsigned int);
            const char *prefix = "";
            if (alt && spec == 'x' && v) prefix = "0x";
            if (alt && spec == 'X' && v) prefix = "0X";
            if (alt && spec == 'o' && v) prefix = "0";
            format_uint(o, v, spec == 'o' ? 8 : (spec == 'u' ? 10 : 16),
                        spec == 'X', width, precision, left, pad, 0, prefix);
            break;
        }
        case 'c': {
            char c = (char)va_arg(ap, int);
            int padn = width > 1 ? width - 1 : 0;
            if (!left) out_pad(o, ' ', padn);
            out_ch(o, c);
            if (left) out_pad(o, ' ', padn);
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            int n = (int)strlen(s);
            if (precision >= 0 && n > precision) n = precision;
            int padn = width > n ? width - n : 0;
            if (!left) out_pad(o, ' ', padn);
            out_strn(o, s, (size_t)n);
            if (left) out_pad(o, ' ', padn);
            break;
        }
        case 'p': {
            unsigned long v = (unsigned long)(uintptr_t)va_arg(ap, void *);
            format_uint(o, (unsigned long long)v, 16, 0, width, precision, left, pad, 0, "0x");
            break;
        }
        case 'f':
        case 'F':
        case 'g':
        case 'G':
        case 'e':
        case 'E': {
            double v = len == 3 ? (double)va_arg(ap, long double)
                                : va_arg(ap, double);
            format_fixed(o, v, precision < 0 ? 6 : precision, width, left, pad);
            break;
        }
        case 'n': {
            int *ip = va_arg(ap, int *);
            if (ip) *ip = (int)o->len;
            break;
        }
        default:
            out_ch(o, '%');
            out_ch(o, spec);
            break;
        }
    }
    if (o->to_buf) {
        if (o->cap > 0) {
            size_t pos = o->len < o->cap ? o->len : o->cap - 1;
            o->buf[pos] = 0;
        }
    } else {
        out_flush(o);
    }
    return (int)o->len;
}

int vsnprintf(char *str, size_t size, const char *fmt, va_list ap) {
    Out o;
    memset(&o, 0, sizeof(o));
    o.buf = str;
    o.cap = size;
    o.to_buf = 1;
    return vformat(&o, fmt, ap);
}

int vsprintf(char *str, const char *fmt, va_list ap) {
    return vsnprintf(str, (size_t)-1, fmt, ap);
}

int snprintf(char *str, size_t size, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(str, size, fmt, ap);
    va_end(ap);
    return r;
}

int sprintf(char *str, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(str, (size_t)-1, fmt, ap);
    va_end(ap);
    return r;
}

int vfprintf(FILE *stream, const char *fmt, va_list ap) {
    Out o;
    memset(&o, 0, sizeof(o));
    o.to_buf = 0;
    o.fd = stream ? stream->fd : 1;
    return vformat(&o, fmt, ap);
}

int fprintf(FILE *stream, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vfprintf(stream, fmt, ap);
    va_end(ap);
    return r;
}

int printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vfprintf(stdout, fmt, ap);
    va_end(ap);
    return r;
}

int vprintf(const char *fmt, va_list ap) { return vfprintf(stdout, fmt, ap); }

void perror(const char *s) {
    if (s && *s) {
        fputs(s, stderr);
        fputs(": ", stderr);
    }
    fputs(strerror(errno), stderr);
    fputc('\n', stderr);
}

/* ------------------------------------------------------------------ */
/* time / math / misc */

time_t time(time_t *tloc) {
    time_t t = 1767225600L + (time_t)(sys_uptime_ms() / 1000u);
    if (tloc) *tloc = t;
    return t;
}

static struct tm tm_storage;
struct tm *localtime(const time_t *timep) {
    time_t t = timep ? *timep : time(0);
    long days = (long)(t / 86400);
    long secs = (long)(t % 86400);
    if (secs < 0) { secs += 86400; days--; }
    tm_storage.tm_hour = (int)(secs / 3600);
    tm_storage.tm_min = (int)((secs % 3600) / 60);
    tm_storage.tm_sec = (int)(secs % 60);
    tm_storage.tm_wday = (int)((days + 4) % 7);
    if (tm_storage.tm_wday < 0) tm_storage.tm_wday += 7;
    long z = days + 719468;
    long era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long y = (long)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    unsigned d = doy - (153 * mp + 2) / 5 + 1;
    unsigned m = mp + (mp < 10 ? 3 : -9);
    if (m <= 2) y++;
    tm_storage.tm_year = (int)(y - 1900);
    tm_storage.tm_mon = (int)(m - 1);
    tm_storage.tm_mday = (int)d;
    tm_storage.tm_yday = (int)doy;
    tm_storage.tm_isdst = 0;
    return &tm_storage;
}
struct tm *gmtime(const time_t *timep) { return localtime(timep); }
clock_t clock(void) { return (clock_t)(sys_uptime_ms() * 1000u); }
int gettimeofday(struct timeval *tv, void *tz) {
    (void)tz;
    if (tv) {
        uint32_t ms = sys_uptime_ms();
        tv->tv_sec = (long)(ms / 1000u);
        tv->tv_usec = (long)((ms % 1000u) * 1000u);
    }
    return 0;
}
size_t strftime(char *s, size_t max, const char *format, const struct tm *tm) {
    if (!s || max == 0 || !format || !tm) return 0;
    size_t pos = 0;
#define PUT(ch) do { if (pos + 1 < max) s[pos] = (ch); pos++; } while (0)
    for (const char *p = format; *p; p++) {
        if (*p != '%' || !p[1]) { PUT(*p); continue; }
        p++;
        char tmp[32];
        int n = 0;
        switch (*p) {
        case 'Y': n = snprintf(tmp, sizeof(tmp), "%04d", tm->tm_year + 1900); break;
        case 'm': n = snprintf(tmp, sizeof(tmp), "%02d", tm->tm_mon + 1); break;
        case 'd': n = snprintf(tmp, sizeof(tmp), "%02d", tm->tm_mday); break;
        case 'H': n = snprintf(tmp, sizeof(tmp), "%02d", tm->tm_hour); break;
        case 'M': n = snprintf(tmp, sizeof(tmp), "%02d", tm->tm_min); break;
        case 'S': n = snprintf(tmp, sizeof(tmp), "%02d", tm->tm_sec); break;
        case '%': tmp[0] = '%'; n = 1; break;
        default: tmp[0] = '%'; tmp[1] = *p; n = 2; break;
        }
        for (int i = 0; i < n; i++) PUT(tmp[i]);
    }
    if (pos < max) s[pos] = 0; else s[max - 1] = 0;
    return pos;
#undef PUT
}

double fabs(double x) { return x < 0 ? -x : x; }
float fabsf(float x) { return x < 0 ? -x : x; }
double floor(double x) { long long i = (long long)x; if ((double)i > x) i--; return (double)i; }
double ceil(double x) { long long i = (long long)x; if ((double)i < x) i++; return (double)i; }
double fmod(double x, double y) {
    if (y == 0.0) return 0.0;
    long long q = (long long)(x / y);
    return x - (double)q * y;
}
double sqrt(double x) {
    if (x <= 0.0) return 0.0;
    double r = x;
    for (int i = 0; i < 30; i++) r = 0.5 * (r + x / r);
    return r;
}
double ldexp(double x, int exp) {
    if (exp > 0) while (exp--) x *= 2.0;
    else while (exp++) x /= 2.0;
    return x;
}
double frexp(double x, int *exp) {
    int e = 0;
    if (x == 0.0) { if (exp) *exp = 0; return 0.0; }
    while (x >= 1.0) { x /= 2.0; e++; }
    while (x < 0.5 && x > -0.5) { x *= 2.0; e--; }
    if (exp) *exp = e;
    return x;
}
double round(double x) { return x < 0.0 ? ceil(x - 0.5) : floor(x + 0.5); }
double trunc(double x) { return x < 0.0 ? ceil(x) : floor(x); }
double fmin(double x, double y) { return x < y ? x : y; }
double fmax(double x, double y) { return x > y ? x : y; }
double exp(double x) {
    if (x > 709.0) return 1.0e308 * 10.0;
    if (x < -745.0) return 0.0;
    int k = (int)(x / 0.6931471805599453 + (x >= 0 ? 0.5 : -0.5));
    double r = x - k * 0.6931471805599453;
    double term = 1.0, sum = 1.0;
    for (int i = 1; i < 20; i++) { term *= r / (double)i; sum += term; }
    while (k > 0) { sum *= 2.0; k--; }
    while (k < 0) { sum *= 0.5; k++; }
    return sum;
}
double log(double x) {
    if (x <= 0.0) return x == 0.0 ? -1.0e308 * 10.0 : 0.0;
    int k = 0;
    while (x > 2.0) { x *= 0.5; k++; }
    while (x < 0.5) { x *= 2.0; k--; }
    double z = (x - 1.0) / (x + 1.0);
    double z2 = z * z;
    double term = z, sum = 0.0;
    for (int i = 1; i < 40; i += 2) { sum += term / (double)i; term *= z2; }
    return 2.0 * sum + k * 0.6931471805599453;
}
double log10(double x) { return log(x) / 2.302585092994046; }
double pow(double x, double y) {
    if (y == 0.0) return 1.0;
    if (y == (double)(long long)y) {
        long long n = (long long)y;
        int neg = n < 0;
        unsigned long long un = neg ? (unsigned long long)-n : (unsigned long long)n;
        double r = 1.0, b = x;
        while (un) { if (un & 1) r *= b; b *= b; un >>= 1; }
        return neg ? 1.0 / r : r;
    }
    if (x <= 0.0) return 0.0;
    return exp(y * log(x));
}
static double sin_cos_series(double x, int cosine) {
    const double twopi = 6.283185307179586;
    while (x > 3.141592653589793) x -= twopi;
    while (x < -3.141592653589793) x += twopi;
    double x2 = x * x;
    double term = cosine ? 1.0 : x;
    double sum = term;
    for (int i = 1; i < 18; i++) {
        int d = cosine ? (2 * i - 1) * (2 * i) : (2 * i) * (2 * i + 1);
        term *= -x2 / (double)d;
        sum += term;
    }
    return sum;
}
double sin(double x) { return sin_cos_series(x, 0); }
double cos(double x) { return sin_cos_series(x, 1); }
double tan(double x) { return sin(x) / cos(x); }
int isnan(double x) { return x != x; }
int isinf(double x) { return !isnan(x) && (x == x + 1.0 || x == x - 1.0); }

void format_ip(uint32_t ip, char *out) {
    char *p = out;
    for (int shift = 24; shift >= 0; shift -= 8) {
        uint32_t part = (ip >> shift) & 0xFF;
        char tmp[4];
        int n = 0;
        if (part == 0) tmp[n++] = '0';
        while (part) { tmp[n++] = (char)('0' + part % 10); part /= 10; }
        while (n--) *p++ = tmp[n];
        *p++ = shift ? '.' : 0;
    }
}
