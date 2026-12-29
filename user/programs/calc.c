/* Small integer expression calculator.
 * Usage: run calc 12 + 30 * 2
 * With no arguments, prompts for expressions until an empty line.
 */
#include "annette.h"

static const char *p;

static void skip_ws(void) { while (*p == ' ' || *p == '\t') p++; }

static long parse_expr(void);

static long parse_factor(void) {
    skip_ws();
    if (*p == '(') {
        p++;
        long v = parse_expr();
        skip_ws();
        if (*p == ')') p++;
        return v;
    }
    if (*p == '-') { p++; return -parse_factor(); }
    if (*p == '+') { p++; return parse_factor(); }
    long v = 0;
    int any = 0;
    while (*p >= '0' && *p <= '9') {
        v = v * 10 + (*p - '0');
        p++;
        any = 1;
    }
    if (!any) { p = 0; return 0; }
    return v;
}

static long parse_term(void) {
    long v = parse_factor();
    while (p) {
        skip_ws();
        if (*p == '*') { p++; v *= parse_factor(); }
        else if (*p == '/') {
            p++;
            long d = parse_factor();
            if (d == 0) { p = 0; return 0; }
            v /= d;
        } else if (*p == '%') {
            p++;
            long d = parse_factor();
            if (d == 0) { p = 0; return 0; }
            v %= d;
        } else break;
    }
    return v;
}

static long parse_expr(void) {
    long v = parse_term();
    while (p) {
        skip_ws();
        if (*p == '+') { p++; v += parse_term(); }
        else if (*p == '-') { p++; v -= parse_term(); }
        else break;
    }
    return v;
}

static int evaluate(const char *s, long *out) {
    p = s;
    long v = parse_expr();
    if (!p) { printf("error: invalid expression near \"%s\"\n", s); return -1; }
    skip_ws();
    if (*p) { printf("error: unexpected '%c'\n", *p); return -1; }
    *out = v;
    return 0;
}

int main(const char *args) {
    if (args && *args) {
        long v = 0;
        if (evaluate(args, &v) != 0) return 1;
        printf("%s = %d\n", args, (int)v);
        return 0;
    }
    puts("AnnetteOS calculator - integers, + - * / % and parentheses");
    char line[128];
    for (;;) {
        printf("calc> ");
        int n = readline(line, sizeof(line));
        if (n <= 0) break;
        long v = 0;
        if (evaluate(line, &v) == 0) printf("= %d\n", (int)v);
    }
    return 0;
}
