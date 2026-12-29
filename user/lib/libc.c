#include "annette.h"
#include <stdarg.h>

size_t strlen(const char *s) {
    const char *p = s;
    while (*p) p++;
    return (size_t)(p - s);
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

char *strchr(const char *s, int c) {
    while (*s) {
        if (*s == (char)c) return (char *)s;
        s++;
    }
    return (c == 0) ? (char *)s : 0;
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

void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
    return dst;
}

void *memset(void *dst, int c, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    for (size_t i = 0; i < n; i++) d[i] = (uint8_t)c;
    return dst;
}

int atoi(const char *s) {
    while (*s == ' ' || *s == '\t') s++;
    int neg = 0;
    if (*s == '-') { neg = 1; s++; }
    else if (*s == '+') s++;
    int v = 0;
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (*s - '0');
        s++;
    }
    return neg ? -v : v;
}

int putchar(int c) {
    char ch = (char)c;
    sys_write(&ch, 1);
    return (unsigned char)ch;
}

int puts(const char *s) {
    uint32_t len = (uint32_t)strlen(s);
    sys_write(s, len);
    sys_write("\n", 1);
    return 0;
}

int getchar(void) { return sys_getchar(); }

int readline(char *buf, int max) {
    if (max <= 0) return 0;
    return sys_readline(buf, (uint32_t)max);
}

static void emit(char c, int *count) {
    sys_write(&c, 1);
    (*count)++;
}

static void emit_pad(char c, int n, int *count) {
    while (n-- > 0) emit(c, count);
}

static void emit_str(const char *s, int width, int left, int *count) {
    if (!s) s = "(null)";
    int len = (int)strlen(s);
    if (!left) emit_pad(' ', width - len, count);
    sys_write(s, (uint32_t)len);
    *count += len;
    if (left) emit_pad(' ', width - len, count);
}

static void emit_uint(uint32_t v, int base, int upper, int width, char pad, int left, int *count) {
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char tmp[16];
    int n = 0;
    if (v == 0) tmp[n++] = '0';
    while (v) {
        tmp[n++] = digits[v % (uint32_t)base];
        v /= (uint32_t)base;
    }
    int digits_n = n;
    if (!left) emit_pad(pad, width - digits_n, count);
    while (n--) emit(tmp[n], count);
    if (left) emit_pad(' ', width - digits_n, count);
}

int printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int count = 0;
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') { emit(*p, &count); continue; }
        p++;
        int left = 0, width = 0;
        char pad = ' ';
        while (*p == '-' || *p == '0') {
            if (*p == '-') left = 1;
            if (*p == '0') pad = '0';
            p++;
        }
        while (*p >= '0' && *p <= '9') { width = width * 10 + (*p - '0'); p++; }
        if (*p == 'l') p++;
        switch (*p) {
        case 's': emit_str(va_arg(ap, const char *), width, left, &count); break;
        case 'c': emit((char)va_arg(ap, int), &count); break;
        case 'd': {
            int v = va_arg(ap, int);
            if (v < 0) { emit('-', &count); emit_uint((uint32_t)(-v), 10, 0, width ? width - 1 : 0, pad, left, &count); }
            else emit_uint((uint32_t)v, 10, 0, width, pad, left, &count);
            break;
        }
        case 'u': emit_uint(va_arg(ap, uint32_t), 10, 0, width, pad, left, &count); break;
        case 'x': emit_uint(va_arg(ap, uint32_t), 16, 0, width, pad, left, &count); break;
        case 'X': emit_uint(va_arg(ap, uint32_t), 16, 1, width, pad, left, &count); break;
        case 'p': emit_uint((uint32_t)(uintptr_t)va_arg(ap, void *), 16, 0, 8, '0', 0, &count); break;
        case '%': emit('%', &count); break;
        case 0: p--; break;
        default: emit('%', &count); emit(*p, &count); break;
        }
    }
    va_end(ap);
    return count;
}

void format_ip(uint32_t ip, char *out) {
    /* ip uses network byte order stored as a host integer (e.g. 0x0A00020F). */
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
