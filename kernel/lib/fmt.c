#include "kernel.h"
#include "string.h"

typedef void (*out_fn)(char, void *);

static void emit_chars(out_fn out, void *ctx, char c, int n) {
    while (n-- > 0) out(c, ctx);
}

static void emit_num(out_fn out, void *ctx, uint64_t v, unsigned base, int upper,
                     int neg, int width, int zero_pad, int left, int plus, int prefix,
                     int precision) {
    char digits[32];
    int n = 0;
    const char *tab = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    if (v == 0) {
        if (precision != 0) digits[n++] = '0';
    } else {
        while (v) {
            digits[n++] = tab[v % base];
            v /= base;
        }
    }
    while (n < precision && n < (int)sizeof(digits)) digits[n++] = '0';
    int prefix_len = 0;
    if (neg) prefix_len = 1;
    else if (plus) prefix_len = 1;
    if (prefix) prefix_len += 2;
    int pad = width - (n + prefix_len);
    if (pad < 0) pad = 0;
    if (!left && !zero_pad) emit_chars(out, ctx, ' ', pad);
    if (neg) out('-', ctx);
    else if (plus) out('+', ctx);
    if (prefix) { out('0', ctx); out(upper ? 'X' : 'x', ctx); }
    if (!left && zero_pad) emit_chars(out, ctx, '0', pad);
    while (n > 0) out(digits[--n], ctx);
    if (left) emit_chars(out, ctx, ' ', pad);
}

void kfmt(out_fn out, void *ctx, const char *fmt, va_list ap) {
    while (*fmt) {
        if (*fmt != '%') {
            out(*fmt++, ctx);
            continue;
        }
        fmt++;
        int left = 0, zero_pad = 0, plus = 0, prefix = 0;
        for (;;) {
            if (*fmt == '-') { left = 1; fmt++; }
            else if (*fmt == '0') { zero_pad = 1; fmt++; }
            else if (*fmt == '+') { plus = 1; fmt++; }
            else if (*fmt == ' ') { plus = 0; fmt++; }
            else if (*fmt == '#') { prefix = 1; fmt++; }
            else break;
        }
        int width = 0;
        while (*fmt >= '0' && *fmt <= '9') { width = width * 10 + (*fmt - '0'); fmt++; }
        int precision = -1;
        if (*fmt == '.') {
            fmt++;
            precision = 0;
            while (*fmt >= '0' && *fmt <= '9') { precision = precision * 10 + (*fmt - '0'); fmt++; }
        }
        int lng = 0;
        while (*fmt == 'l' || *fmt == 'z' || *fmt == 'h') {
            if (*fmt == 'l') lng++;
            else if (*fmt == 'z') lng = 2;
            fmt++;
        }
        char spec = *fmt ? *fmt++ : 0;
        if (spec == 0) break;
        switch (spec) {
        case '%':
            out('%', ctx);
            break;
        case 'c': {
            char c = (char)va_arg(ap, int);
            if (!left) emit_chars(out, ctx, ' ', width - 1);
            out(c, ctx);
            if (left) emit_chars(out, ctx, ' ', width - 1);
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            int len = (int)strlen(s);
            if (precision >= 0 && len > precision) len = precision;
            if (!left) emit_chars(out, ctx, ' ', width - len);
            for (int i = 0; i < len; i++) out(s[i], ctx);
            if (left) emit_chars(out, ctx, ' ', width - len);
            break;
        }
        case 'd':
        case 'i': {
            int64_t v = (lng >= 2) ? va_arg(ap, int64_t) : (int64_t)va_arg(ap, int);
            int neg = v < 0;
            uint64_t uv = neg ? (uint64_t)(-v) : (uint64_t)v;
            if (zero_pad && precision >= 0) zero_pad = 0;
            emit_num(out, ctx, uv, 10, 0, neg, width, zero_pad, left, plus, 0, precision);
            break;
        }
        case 'u':
        case 'x':
        case 'X': {
            uint64_t v = (lng >= 2) ? va_arg(ap, uint64_t) : (uint64_t)va_arg(ap, unsigned int);
            unsigned base = (spec == 'u') ? 10 : 16;
            int pre = (prefix && spec != 'u' && v != 0);
            emit_num(out, ctx, v, base, spec == 'X', 0, width, zero_pad, left, 0, pre, precision);
            break;
        }
        case 'p': {
            uint32_t v = (uint32_t)(uintptr_t)va_arg(ap, void *);
            emit_num(out, ctx, v, 16, 0, 0, width ? width : 10, zero_pad, left, 0, 1, precision);
            break;
        }
        default:
            out('%', ctx);
            out(spec, ctx);
            break;
        }
    }
}

typedef struct {
    char *buf;
    size_t size;
    size_t pos;
} sbuf_t;

static void sbuf_out(char c, void *ctx) {
    sbuf_t *s = (sbuf_t *)ctx;
    if (s->pos + 1 < s->size) s->buf[s->pos] = c;
    s->pos++;
}

int kvsnprintf(char *buf, size_t size, const char *fmt, va_list ap) {
    sbuf_t s = { buf, size, 0 };
    if (size) s.buf[0] = '\0';
    kfmt(sbuf_out, &s, fmt, ap);
    if (size) s.buf[MIN(s.pos, size - 1)] = '\0';
    return (int)s.pos;
}

int ksnprintf(char *buf, size_t size, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = kvsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return n;
}
