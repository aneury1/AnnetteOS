/*
 * browser - tiny text-mode web browser for AnnetteOS.
 *
 * Fetches plain HTTP/1.0 pages with the userland TCP/DNS syscalls, strips
 * HTML into readable text, numbers links, and offers simple navigation.
 *
 * Examples:
 *   run browser http://example.com/
 *   run browser -d http://10.0.2.2:8080/index.html
 *   browser http://example.com/
 *
 * Limitations: HTTP only (no TLS/HTTPS), no CSS, JavaScript, images or forms.
 */
#include "annette.h"

#define URL_MAX 256
#define HOST_MAX 128
#define PATH_MAX 256
#define REQ_MAX 1024
#define HDR_MAX 4096
#define BODY_MAX 32768
#define TEXT_MAX 49152
#define MAX_LINKS 48
#define LINE_WIDTH 78
#define HISTORY_MAX 12
#define RECV_CHUNK 1024

typedef struct {
    char host[HOST_MAX];
    uint16_t port;
    char path[PATH_MAX];
} parsed_url_t;

typedef struct {
    char url[URL_MAX];
} link_t;

static char body_buf[BODY_MAX];
static char text_buf[TEXT_MAX];
static char recv_buf[RECV_CHUNK];
static char req_buf[REQ_MAX];
static char hdr_buf[HDR_MAX];

static link_t links[MAX_LINKS];
static int link_count;
static char base_url[URL_MAX];
static char current_url[URL_MAX];
static char history[HISTORY_MAX][URL_MAX];
static int history_count;
static int history_pos = -1;
static uint32_t timeout_ms = 5000;

/* Renderer state */
static int text_len;
static int pending_space;
static int in_pre;
static int text_overflow;

/* Buffered console output */
static char out_buf[512];
static int out_len;

static const char *usage_text =
    "usage: run browser [options] [http://host[:port]/path]\n"
    "options:\n"
    "  -d, --dump     render the page once and exit\n"
    "  -m SECONDS     connection timeout (1..120, default 5)\n"
    "  -h, --help     show this help\n"
    "interactive commands:\n"
    "  <number>       follow a link\n"
    "  b, back        previous page\n"
    "  f, forward     next page\n"
    "  r, reload      reload current page\n"
    "  u <url>        open a URL\n"
    "  l, links       list links on the page\n"
    "  h, help        show this help\n"
    "  q, quit        exit\n"
    "Plain HTTP only; HTTPS, CSS, JavaScript and images are not supported.\n";

static void out_flush(void) {
    if (out_len > 0) {
        sys_write(out_buf, (uint32_t)out_len);
        out_len = 0;
    }
}

static void out_char(char c) {
    if (out_len >= (int)sizeof(out_buf)) out_flush();
    out_buf[out_len++] = c;
}

static void out_str(const char *s) {
    while (*s) out_char(*s++);
}

static int is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static char lower_ascii(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static int ci_equal_n(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (lower_ascii(a[i]) != lower_ascii(b[i])) return 0;
    }
    return 1;
}

static int starts_with_ci(const char *s, const char *prefix) {
    while (*prefix) {
        if (lower_ascii(*s++) != lower_ascii(*prefix++)) return 0;
    }
    return 1;
}

static int copy_str(char *dst, size_t max, const char *src) {
    size_t i = 0;
    if (!src) src = "";
    while (src[i] && i + 1 < max) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = 0;
    return src[i] ? -1 : 0;
}

static int url_append(char *buf, size_t max, size_t *len, const char *s, size_t n) {
    if (*len + n >= max) return -1;
    memcpy(buf + *len, s, n);
    *len += n;
    buf[*len] = 0;
    return 0;
}

static int parse_ipv4(const char *s, uint32_t *out) {
    uint32_t parts[4] = { 0, 0, 0, 0 };
    int n = 0;
    while (*s && n < 4) {
        if (*s < '0' || *s > '9') return 0;
        uint32_t v = 0;
        int digits = 0;
        while (*s >= '0' && *s <= '9') {
            v = v * 10 + (uint32_t)(*s - '0');
            if (++digits > 3 || v > 255) return 0;
            s++;
        }
        parts[n++] = v;
        if (*s == '.') s++;
        else break;
    }
    if (n != 4 || *s != 0) return 0;
    *out = (parts[0] << 24) | (parts[1] << 16) | (parts[2] << 8) | parts[3];
    return 1;
}

static int parse_url(const char *url, parsed_url_t *u) {
    if (starts_with_ci(url, "https://")) return -2;
    if (!starts_with_ci(url, "http://")) {
        if (strstr(url, "://")) return -2;
        return -1;
    }
    const char *p = url + 7;
    if (*p == '[') return -3;
    const char *host_end = p;
    while (*host_end && *host_end != '/' && *host_end != '?' && *host_end != '#')
        host_end++;
    size_t hlen = (size_t)(host_end - p);
    if (hlen == 0 || hlen >= HOST_MAX) return -1;
    char hostpart[HOST_MAX];
    memcpy(hostpart, p, hlen);
    hostpart[hlen] = 0;

    uint16_t port = 80;
    char *colon = strchr(hostpart, ':');
    if (colon) {
        if (strchr(colon + 1, ':')) return -3;
        *colon = 0;
        const char *ps = colon + 1;
        if (!*ps) return -1;
        unsigned v = 0;
        while (*ps) {
            if (*ps < '0' || *ps > '9') return -1;
            v = v * 10u + (unsigned)(*ps - '0');
            if (v > 65535u) return -1;
            ps++;
        }
        if (v == 0) return -1;
        port = (uint16_t)v;
    }
    if (!hostpart[0]) return -1;
    if (copy_str(u->host, sizeof(u->host), hostpart) != 0) return -1;
    u->port = port;

    if (*host_end == 0 || *host_end == '#') {
        copy_str(u->path, sizeof(u->path), "/");
    } else if (*host_end == '?') {
        const char *frag = strchr(host_end, '#');
        size_t len = frag ? (size_t)(frag - host_end) : strlen(host_end);
        if (len + 1 >= PATH_MAX) return -1;
        u->path[0] = '/';
        memcpy(u->path + 1, host_end, len);
        u->path[len + 1] = 0;
    } else {
        const char *frag = strchr(host_end, '#');
        size_t len = frag ? (size_t)(frag - host_end) : strlen(host_end);
        if (len == 0 || len >= PATH_MAX) return -1;
        memcpy(u->path, host_end, len);
        u->path[len] = 0;
    }
    return 0;
}

/* Normalize dot segments and strip fragments from an absolute URL. */
static int finish_url(char *url, size_t max) {
    char *hash = strchr(url, '#');
    if (hash) *hash = 0;
    if (strlen(url) >= URL_MAX) return -1;

    char raw[URL_MAX];
    copy_str(raw, sizeof(raw), url);
    char *sep = strstr(raw, "://");
    if (!sep) return -1;
    const char *auth = sep + 3;
    const char *rest = auth;
    while (*rest && *rest != '/' && *rest != '?') rest++;
    size_t prefix_len = (size_t)(rest - raw);

    const char *path_start = (*rest == '/') ? rest : 0;
    const char *query_start = strchr(rest, '?');
    char pathbuf[URL_MAX];
    size_t plen = 0;
    if (path_start) {
        const char *pe = query_start ? query_start : path_start + strlen(path_start);
        plen = (size_t)(pe - path_start);
        if (plen >= sizeof(pathbuf)) return -1;
        memcpy(pathbuf, path_start, plen);
    }
    char qbuf[URL_MAX];
    size_t qlen = 0;
    if (query_start) {
        qlen = strlen(query_start);
        if (qlen >= sizeof(qbuf)) return -1;
        memcpy(qbuf, query_start, qlen);
    }

    int trail = (plen > 0 && pathbuf[plen - 1] == '/');
    char norm[PATH_MAX];
    size_t nlen = 1;
    norm[0] = '/';
    size_t i = 0;
    int last_dir = 0;
    while (i < plen) {
        while (i < plen && pathbuf[i] == '/') i++;
        size_t start = i;
        while (i < plen && pathbuf[i] != '/') i++;
        size_t slen = i - start;
        if (slen == 0) continue;
        if (slen == 1 && pathbuf[start] == '.') { last_dir = 1; continue; }
        if (slen == 2 && pathbuf[start] == '.' && pathbuf[start + 1] == '.') {
            while (nlen > 1 && norm[nlen - 1] != '/') nlen--;
            if (nlen > 1) nlen--;
            last_dir = 1;
            continue;
        }
        last_dir = 0;
        if (nlen > 1 && norm[nlen - 1] != '/') {
            if (nlen + 1 >= sizeof(norm)) return -1;
            norm[nlen++] = '/';
        }
        if (nlen + slen >= sizeof(norm)) return -1;
        memcpy(norm + nlen, pathbuf + start, slen);
        nlen += slen;
    }
    if ((trail || last_dir) && norm[nlen - 1] != '/') {
        if (nlen + 1 >= sizeof(norm)) return -1;
        norm[nlen++] = '/';
    }
    size_t total = prefix_len + nlen + qlen;
    if (total >= max || total >= URL_MAX) return -1;
    memcpy(url, raw, prefix_len);
    memcpy(url + prefix_len, norm, nlen);
    if (qlen) memcpy(url + prefix_len + nlen, qbuf, qlen);
    url[total] = 0;
    return 0;
}

/* Resolve href relative to an absolute base URL. Returns -1 for non-HTTP(S). */
static int resolve_url(const char *base, const char *href, char *out, size_t outmax) {
    while (is_space(*href)) href++;
    size_t hl = strlen(href);
    while (hl > 0 && is_space(href[hl - 1])) hl--;
    if (hl == 0 || hl >= URL_MAX) return -1;
    char h[URL_MAX];
    memcpy(h, href, hl);
    h[hl] = 0;

    if (h[0] == '#') return -1;
    if (starts_with_ci(h, "http://") || starts_with_ci(h, "https://")) {
        char tmp[URL_MAX];
        copy_str(tmp, sizeof(tmp), h);
        if (finish_url(tmp, sizeof(tmp)) != 0) return -1;
        if (copy_str(out, outmax, tmp) != 0) return -1;
        return 0;
    }
    if (strstr(h, "://")) return -1;
    if (h[0] != '/' && h[0] != '?' && h[0] != '.') {
        const char *colon = strchr(h, ':');
        if (colon) {
            const char *slash = strchr(h, '/');
            const char *q = strchr(h, '?');
            if ((!slash || colon < slash) && (!q || colon < q)) return -1;
        }
    }

    char raw[URL_MAX];
    size_t rlen = 0;
    raw[0] = 0;

    if (h[0] == '/' && h[1] == '/') {
        if (url_append(raw, sizeof(raw), &rlen, "http:", 5) != 0) return -1;
        if (url_append(raw, sizeof(raw), &rlen, h, hl) != 0) return -1;
    } else {
        const char *sep = strstr(base, "://");
        if (!sep) return -1;
        const char *auth = sep + 3;
        const char *p = auth;
        while (*p && *p != '/' && *p != '?' && *p != '#') p++;
        size_t origin_len = (size_t)(p - base);
        if (url_append(raw, sizeof(raw), &rlen, base, origin_len) != 0) return -1;

        if (h[0] == '/') {
            if (url_append(raw, sizeof(raw), &rlen, h, hl) != 0) return -1;
        } else if (h[0] == '?') {
            const char *path = p;
            const char *pe = path;
            while (*pe && *pe != '?' && *pe != '#') pe++;
            if (pe == path) {
                if (url_append(raw, sizeof(raw), &rlen, "/", 1) != 0) return -1;
            } else {
                if (url_append(raw, sizeof(raw), &rlen, path, (size_t)(pe - path)) != 0) return -1;
            }
            if (url_append(raw, sizeof(raw), &rlen, h, hl) != 0) return -1;
        } else {
            const char *path = p;
            const char *pe = path;
            while (*pe && *pe != '?' && *pe != '#') pe++;
            const char *last_slash = 0;
            for (const char *q = path; q < pe; q++) if (*q == '/') last_slash = q;
            if (last_slash) {
                if (url_append(raw, sizeof(raw), &rlen, path,
                               (size_t)(last_slash + 1 - path)) != 0) return -1;
            } else {
                if (url_append(raw, sizeof(raw), &rlen, "/", 1) != 0) return -1;
            }
            if (url_append(raw, sizeof(raw), &rlen, h, hl) != 0) return -1;
        }
    }
    if (finish_url(raw, sizeof(raw)) != 0) return -1;
    if (copy_str(out, outmax, raw) != 0) return -1;
    return 0;
}

static int normalize_user_url(const char *input, char *out, size_t outmax) {
    while (is_space(*input)) input++;
    size_t len = strlen(input);
    while (len > 0 && is_space(input[len - 1])) len--;
    if (len == 0 || len >= URL_MAX) return -1;
    char tmp[URL_MAX];
    memcpy(tmp, input, len);
    tmp[len] = 0;

    if (tmp[0] == '/' && tmp[1] == '/') {
        if (len + 6 > outmax) return -1;
        strcpy(out, "http:");
        memcpy(out + 5, tmp, len + 1);
        return finish_url(out, outmax);
    }
    if ((tmp[0] == '/' || tmp[0] == '?') && base_url[0])
        return resolve_url(base_url, tmp, out, outmax);
    if (starts_with_ci(tmp, "http://") || starts_with_ci(tmp, "https://") || strstr(tmp, "://")) {
        if (copy_str(out, outmax, tmp) != 0) return -1;
        return finish_url(out, outmax);
    }
    if (len + 8 > outmax) return -1;
    strcpy(out, "http://");
    memcpy(out + 7, tmp, len + 1);
    return finish_url(out, outmax);
}

static int entity_result(const char *rep, const char *p, const char *semi,
                         char *out, size_t outmax) {
    size_t n = strlen(rep);
    if (n + 1 > outmax) return 0;
    memcpy(out, rep, n + 1);
    return (int)(semi - p + 1);
}

static int decode_entity(const char *p, char *out, size_t outmax) {
    if (*p != '&' || outmax < 2) return 0;
    const char *semi = 0;
    for (int i = 1; i <= 12 && p[i]; i++) {
        if (p[i] == ';') { semi = p + i; break; }
    }
    if (!semi) return 0;
    const char *e = p + 1;
    int n = (int)(semi - e);
    if (n <= 0) return 0;

    if (*e == '#') {
        unsigned cp = 0;
        e++;
        if (e >= semi) return 0;
        if (*e == 'x' || *e == 'X') {
            e++;
            if (e >= semi) return 0;
            while (e < semi) {
                char c = *e++;
                unsigned d;
                if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
                else if (c >= 'a' && c <= 'f') d = (unsigned)(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') d = (unsigned)(c - 'A' + 10);
                else return 0;
                cp = cp * 16u + d;
                if (cp > 0x10FFFFu) return 0;
            }
        } else {
            while (e < semi) {
                char c = *e++;
                if (c < '0' || c > '9') return 0;
                cp = cp * 10u + (unsigned)(c - '0');
                if (cp > 0x10FFFFu) return 0;
            }
        }
        const char *rep = "?";
        char one[2] = { 0, 0 };
        if (cp >= 32 && cp < 127) { one[0] = (char)cp; rep = one; }
        else if (cp == 160) rep = " ";
        else if (cp == 169) rep = "(c)";
        else if (cp == 174) rep = "(R)";
        else if (cp == 183) rep = "*";
        else if (cp == 8211 || cp == 8212) rep = "-";
        else if (cp == 8216 || cp == 8217) rep = "'";
        else if (cp == 8220 || cp == 8221) rep = "\"";
        else if (cp == 8230) rep = "...";
        else if (cp == 8482) rep = "TM";
        return entity_result(rep, p, semi, out, outmax);
    }

    if (n == 2 && ci_equal_n(e, "lt", 2)) return entity_result("<", p, semi, out, outmax);
    if (n == 2 && ci_equal_n(e, "gt", 2)) return entity_result(">", p, semi, out, outmax);
    if (n == 3 && ci_equal_n(e, "amp", 3)) return entity_result("&", p, semi, out, outmax);
    if (n == 4 && ci_equal_n(e, "quot", 4)) return entity_result("\"", p, semi, out, outmax);
    if (n == 4 && ci_equal_n(e, "apos", 4)) return entity_result("'", p, semi, out, outmax);
    if (n == 4 && ci_equal_n(e, "nbsp", 4)) return entity_result(" ", p, semi, out, outmax);
    if (n == 4 && ci_equal_n(e, "copy", 4)) return entity_result("(c)", p, semi, out, outmax);
    if (n == 3 && ci_equal_n(e, "reg", 3)) return entity_result("(R)", p, semi, out, outmax);
    if (n == 5 && ci_equal_n(e, "trade", 5)) return entity_result("TM", p, semi, out, outmax);
    if (n == 6 && ci_equal_n(e, "hellip", 6)) return entity_result("...", p, semi, out, outmax);
    if (n == 5 && ci_equal_n(e, "mdash", 5)) return entity_result("-", p, semi, out, outmax);
    if (n == 5 && ci_equal_n(e, "ndash", 5)) return entity_result("-", p, semi, out, outmax);
    if (n == 5 && ci_equal_n(e, "lsquo", 5)) return entity_result("'", p, semi, out, outmax);
    if (n == 5 && ci_equal_n(e, "rsquo", 5)) return entity_result("'", p, semi, out, outmax);
    if (n == 5 && ci_equal_n(e, "ldquo", 5)) return entity_result("\"", p, semi, out, outmax);
    if (n == 5 && ci_equal_n(e, "rdquo", 5)) return entity_result("\"", p, semi, out, outmax);
    if (n == 4 && ci_equal_n(e, "bull", 4)) return entity_result("*", p, semi, out, outmax);
    return 0;
}

static void html_unescape(const char *in, char *out, size_t outmax) {
    size_t o = 0;
    if (outmax == 0) return;
    for (size_t i = 0; in[i] && o + 1 < outmax;) {
        if (in[i] == '&') {
            char ent[8];
            int consumed = decode_entity(in + i, ent, sizeof(ent));
            if (consumed > 0) {
                for (int k = 0; ent[k] && o + 1 < outmax; k++) out[o++] = ent[k];
                i += (size_t)consumed;
                continue;
            }
        }
        out[o++] = in[i++];
    }
    out[o] = 0;
}

static void text_break(int blank) {
    pending_space = 0;
    while (text_len > 0 && text_buf[text_len - 1] == ' ') text_len--;
    if (text_len == 0 || text_overflow) return;
    int want = blank;
    int have = 0;
    while (have < want && text_len - have > 0 && text_buf[text_len - 1 - have] == '\n')
        have++;
    if (have >= want) return;
    text_len -= have;
    while (have < want && text_len < TEXT_MAX - 1) {
        text_buf[text_len++] = '\n';
        have++;
    }
}

static void emit_literal_char(char c) {
    if (text_overflow) return;
    if (pending_space) {
        if (text_len > 0 && text_buf[text_len - 1] != '\n') {
            if (text_len < TEXT_MAX - 1) text_buf[text_len++] = ' ';
        }
        pending_space = 0;
    }
    if (text_len < TEXT_MAX - 1) text_buf[text_len++] = c;
    else text_overflow = 1;
}

static void emit_literal_str(const char *s) {
    while (*s) emit_literal_char(*s++);
}

static void emit_text_char(char c) {
    if (is_space(c)) {
        if (text_len > 0) pending_space = 1;
        return;
    }
    emit_literal_char(c);
}

static void emit_marker(const char *s) {
    if (text_len > 0 && text_buf[text_len - 1] != '\n' && !pending_space)
        pending_space = 1;
    emit_literal_str(s);
    pending_space = 1;
}

static int tag_attr(const char *tag_start, const char *tag_end, const char *want,
                    char *out, size_t outmax) {
    const char *p = tag_start + 1;
    if (p < tag_end && *p == '/') p++;
    while (p < tag_end && !is_space(*p) && *p != '>') p++;
    size_t wlen = strlen(want);
    while (p < tag_end) {
        while (p < tag_end && (is_space(*p) || *p == '/')) p++;
        if (p >= tag_end || *p == '>') break;
        const char *nstart = p;
        while (p < tag_end && !is_space(*p) && *p != '=' && *p != '>' && *p != '/') p++;
        size_t nlen = (size_t)(p - nstart);
        while (p < tag_end && is_space(*p)) p++;
        const char *vstart = 0;
        size_t vlen = 0;
        if (p < tag_end && *p == '=') {
            p++;
            while (p < tag_end && is_space(*p)) p++;
            if (p < tag_end && (*p == '"' || *p == '\'')) {
                char q = *p++;
                vstart = p;
                while (p < tag_end && *p != q) p++;
                vlen = (size_t)(p - vstart);
                if (p < tag_end) p++;
            } else {
                vstart = p;
                while (p < tag_end && !is_space(*p) && *p != '>') p++;
                vlen = (size_t)(p - vstart);
            }
        }
        if (nlen == wlen && ci_equal_n(nstart, want, wlen)) {
            char raw[URL_MAX];
            if (vlen >= sizeof(raw)) vlen = sizeof(raw) - 1;
            if (vstart && vlen) memcpy(raw, vstart, vlen);
            raw[vlen] = 0;
            html_unescape(raw, out, outmax);
            return 1;
        }
    }
    out[0] = 0;
    return 0;
}

static int is_blank_block(const char *t) {
    return !strcmp(t, "p") || !strcmp(t, "h1") || !strcmp(t, "h2") ||
           !strcmp(t, "h3") || !strcmp(t, "h4") || !strcmp(t, "h5") ||
           !strcmp(t, "h6") || !strcmp(t, "blockquote") || !strcmp(t, "table") ||
           !strcmp(t, "ul") || !strcmp(t, "ol") || !strcmp(t, "form");
}

static int is_line_block(const char *t) {
    return !strcmp(t, "div") || !strcmp(t, "tr") || !strcmp(t, "section") ||
           !strcmp(t, "article") || !strcmp(t, "header") || !strcmp(t, "footer") ||
           !strcmp(t, "nav") || !strcmp(t, "main") || !strcmp(t, "aside") ||
           !strcmp(t, "dl") || !strcmp(t, "dt") || !strcmp(t, "dd");
}

static void append_number_marker(int n) {
    char buf[8];
    int i = 0;
    buf[i++] = '[';
    char tmp[8];
    int tn = 0;
    if (n == 0) tmp[tn++] = '0';
    while (n > 0) { tmp[tn++] = (char)('0' + n % 10); n /= 10; }
    while (tn > 0) buf[i++] = tmp[--tn];
    buf[i++] = ']';
    buf[i] = 0;
    emit_marker(buf);
}

static void html_to_text(int len, const char *page_url) {
    text_len = 0;
    pending_space = 0;
    in_pre = 0;
    text_overflow = 0;
    link_count = 0;

    int i = 0;
    while (i < len && !text_overflow) {
        char c = body_buf[i];
        if (c == '<') {
            if (i + 3 < len && body_buf[i + 1] == '!' && body_buf[i + 2] == '-' &&
                body_buf[i + 3] == '-') {
                int j = i + 4;
                int found = len;
                for (; j + 2 < len; j++) {
                    if (body_buf[j] == '-' && body_buf[j + 1] == '-' && body_buf[j + 2] == '>') {
                        found = j + 3;
                        break;
                    }
                }
                i = found;
                continue;
            }
            if (i + 1 < len && (body_buf[i + 1] == '!' || body_buf[i + 1] == '?')) {
                int j = i + 2;
                while (j < len && body_buf[j] != '>') j++;
                i = (j < len) ? j + 1 : len;
                continue;
            }
            int closing = (i + 1 < len && body_buf[i + 1] == '/');
            int k = i + 1 + closing;
            char tag[20];
            int tn = 0;
            while (k < len && tn < 19) {
                char tc = body_buf[k];
                if (is_space(tc) || tc == '>' || tc == '/') break;
                tag[tn++] = lower_ascii(tc);
                k++;
            }
            tag[tn] = 0;
            int j = k;
            char quote = 0;
            while (j < len) {
                char tc = body_buf[j];
                if (quote) {
                    if (tc == quote) quote = 0;
                } else if (tc == '"' || tc == '\'') {
                    quote = tc;
                } else if (tc == '>') {
                    break;
                }
                j++;
            }
            const char *tag_start = body_buf + i;
            const char *tag_end = body_buf + ((j < len) ? j : len);
            if (tn == 0) {
                i = (j < len) ? j + 1 : len;
                continue;
            }

            if (closing) {
                if (!strcmp(tag, "pre")) {
                    in_pre = 0;
                    text_break(2);
                } else if (is_blank_block(tag)) {
                    text_break(2);
                } else if (is_line_block(tag) || !strcmp(tag, "li")) {
                    text_break(1);
                }
            } else {
                if (!strcmp(tag, "script") || !strcmp(tag, "style") ||
                    !strcmp(tag, "noscript") || !strcmp(tag, "title")) {
                    int found = len;
                    for (int m = j + 1; m < len; m++) {
                        if (body_buf[m] != '<' || m + 2 >= len || body_buf[m + 1] != '/')
                            continue;
                        int ok = 1;
                        for (int t = 0; t < tn; t++) {
                            if (m + 2 + t >= len ||
                                lower_ascii(body_buf[m + 2 + t]) != tag[t]) {
                                ok = 0;
                                break;
                            }
                        }
                        if (ok) {
                            int e = m + 2 + tn;
                            while (e < len && body_buf[e] != '>') e++;
                            found = (e < len) ? e + 1 : len;
                            break;
                        }
                    }
                    i = found;
                    continue;
                }
                if (!strcmp(tag, "br")) {
                    text_break(1);
                } else if (!strcmp(tag, "hr")) {
                    text_break(2);
                    emit_marker("-----");
                    text_break(2);
                } else if (!strcmp(tag, "img")) {
                    char alt[160];
                    if (tag_attr(tag_start, tag_end, "alt", alt, sizeof(alt)) && alt[0]) {
                        char tmp[180];
                        size_t p = 0;
                        const char *pre = "[image: ";
                        while (*pre && p + 1 < sizeof(tmp)) tmp[p++] = *pre++;
                        for (size_t q = 0; alt[q] && p + 2 < sizeof(tmp); q++)
                            tmp[p++] = alt[q];
                        tmp[p++] = ']';
                        tmp[p] = 0;
                        emit_marker(tmp);
                    }
                } else if (!strcmp(tag, "a")) {
                    char href[URL_MAX];
                    if (tag_attr(tag_start, tag_end, "href", href, sizeof(href)) && href[0]) {
                        char resolved[URL_MAX];
                        if (resolve_url(page_url, href, resolved, sizeof(resolved)) == 0 &&
                            link_count < MAX_LINKS) {
                            copy_str(links[link_count].url, URL_MAX, resolved);
                            link_count++;
                            append_number_marker(link_count);
                        }
                    }
                } else if (!strcmp(tag, "li")) {
                    text_break(1);
                    emit_marker("*");
                } else if (!strcmp(tag, "pre")) {
                    text_break(2);
                    in_pre = 1;
                } else if (is_blank_block(tag)) {
                    text_break(2);
                } else if (is_line_block(tag)) {
                    text_break(1);
                } else if (!strcmp(tag, "td") || !strcmp(tag, "th")) {
                    if (text_len > 0) emit_marker("|");
                }
            }
            i = (j < len) ? j + 1 : len;
            continue;
        }

        if (c == '&') {
            char ent[8];
            int consumed = decode_entity(body_buf + i, ent, sizeof(ent));
            if (consumed > 0) {
                for (int q = 0; ent[q]; q++) {
                    if (in_pre) emit_literal_char(ent[q]);
                    else emit_text_char(ent[q]);
                }
                i += consumed;
                continue;
            }
        }
        if (c == '\r') { i++; continue; }
        if (in_pre) {
            if (c == '\t') {
                pending_space = 0;
                for (int q = 0; q < 4; q++) emit_literal_char(' ');
            } else if (c == '\n') {
                pending_space = 0;
                if (text_len < TEXT_MAX - 1) text_buf[text_len++] = '\n';
                else text_overflow = 1;
            } else {
                emit_literal_char(c);
            }
        } else {
            emit_text_char(c);
        }
        i++;
    }

    pending_space = 0;
    while (text_len > 0 && (text_buf[text_len - 1] == ' ' || text_buf[text_len - 1] == '\n'))
        text_len--;
    text_buf[text_len] = 0;
}

static void print_wrapped(const char *s, int len) {
    int col = 0;
    int i = 0;
    while (i < len) {
        if (s[i] == '\n') {
            out_char('\n');
            col = 0;
            i++;
            continue;
        }
        if (s[i] == ' ') {
            if (col < LINE_WIDTH) {
                out_char(' ');
                col++;
            }
            i++;
            continue;
        }
        int j = i;
        while (j < len && s[j] != ' ' && s[j] != '\n') j++;
        int wl = j - i;
        if (col > 0 && col + wl > LINE_WIDTH) {
            out_char('\n');
            col = 0;
        }
        while (i < j) {
            if (col >= LINE_WIDTH) {
                out_char('\n');
                col = 0;
            }
            out_char(s[i++]);
            col++;
        }
    }
    if (col > 0) out_char('\n');
}

static void print_links(int force_empty) {
    out_flush();
    if (link_count == 0) {
        if (force_empty) printf("\n(no links on this page)\n");
        return;
    }
    printf("\nLinks (type a number to follow):\n");
    for (int i = 0; i < link_count; i++)
        printf("  [%d] %s\n", i + 1, links[i].url);
}

static void show_page(int body_len, int truncated) {
    html_to_text(body_len, base_url);
    out_flush();
    printf("\n== %s ==\n", base_url);
    if (text_len > 0) print_wrapped(text_buf, text_len);
    else out_str("(empty page)\n");
    out_flush();
    if (text_overflow) printf("[page text truncated]\n");
    if (truncated) printf("[page truncated at %d bytes]\n", BODY_MAX - 1);
    print_links(0);
    out_flush();
}

static const char *connect_error_str(int e) {
    switch (e) {
    case NET_ERR_NONIC: return "network is down (no NIC or no IP address)";
    case NET_ERR_TIMEOUT: return "connection timed out";
    case NET_ERR_REFUSED: return "connection refused";
    case NET_ERR_NOSLOT: return "too many open connections";
    case NET_ERR_CLOSED: return "connection closed";
    case NET_ERR_RESET: return "connection reset by peer";
    case NET_ERR_INVAL: return "invalid address or port";
    case NET_ERR_IO: return "could not send packet";
    default: return "connection failed";
    }
}

static const char *io_error_str(int e) {
    switch (e) {
    case NET_ERR_TIMEOUT: return "timed out";
    case NET_ERR_REFUSED: return "connection refused";
    case NET_ERR_CLOSED: return "connection closed";
    case NET_ERR_RESET: return "connection reset by peer";
    case NET_ERR_NONIC: return "network is down";
    case NET_ERR_INVAL: return "invalid argument";
    case NET_ERR_IO: return "packet send failed";
    default: return "network error";
    }
}

static int header_value(const char *hdr, const char *name, char *out, size_t outmax) {
    const char *p = strchr(hdr, '\n');
    size_t nlen = strlen(name);
    while (p) {
        const char *line = p + 1;
        const char *eol = strchr(line, '\n');
        if (!eol) eol = line + strlen(line);
        if ((size_t)(eol - line) >= nlen && ci_equal_n(line, name, nlen) &&
            line[nlen] == ':') {
            const char *v = line + nlen + 1;
            while (v < eol && (*v == ' ' || *v == '\t')) v++;
            const char *ve = eol;
            while (ve > v && (ve[-1] == '\r' || ve[-1] == ' ' || ve[-1] == '\t')) ve--;
            size_t len = (size_t)(ve - v);
            if (len + 1 > outmax) len = outmax > 0 ? outmax - 1 : 0;
            if (len) memcpy(out, v, len);
            if (outmax) out[len] = 0;
            return 1;
        }
        if (!*eol) break;
        p = eol;
    }
    if (outmax) out[0] = 0;
    return 0;
}

static int parse_status_line(const char *hdr, int *status, char *text, size_t max) {
    if (!starts_with_ci(hdr, "HTTP/")) return -1;
    const char *p = hdr;
    while (*p && *p != ' ' && *p != '\n') p++;
    while (*p == ' ' || *p == '\t') p++;
    if (*p < '0' || *p > '9') return -1;
    int code = 0;
    int digits = 0;
    while (*p >= '0' && *p <= '9') {
        code = code * 10 + (*p - '0');
        p++;
        digits++;
    }
    if (digits < 3) return -1;
    *status = code;
    while (*p == ' ' || *p == '\t') p++;
    size_t i = 0;
    while (*p && *p != '\r' && *p != '\n' && i + 1 < max) text[i++] = *p++;
    text[i] = 0;
    return 0;
}

static int ci_contains(const char *haystack, const char *needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0) return 1;
    for (const char *p = haystack; *p; p++) {
        if (ci_equal_n(p, needle, nlen)) return 1;
    }
    return 0;
}

static int decode_chunked_body(int len, int *truncated) {
    int in = 0, out = 0;
    while (in < len) {
        unsigned long size = 0;
        int digits = 0;
        while (in < len) {
            char c = body_buf[in];
            unsigned d;
            if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') d = (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') d = (unsigned)(c - 'A' + 10);
            else break;
            if (size > ((unsigned long)BODY_MAX >> 4)) { *truncated = 1; return out; }
            size = size * 16ul + d;
            in++;
            digits++;
        }
        if (!digits) break;
        while (in < len && body_buf[in] != '\n') in++;
        if (in >= len) break;
        in++;
        if (size == 0) break;
        int take = (size > (unsigned long)(BODY_MAX - 1 - out))
                       ? (BODY_MAX - 1 - out) : (int)size;
        if (take > len - in) take = len - in;
        for (int i = 0; i < take; i++) body_buf[out++] = body_buf[in++];
        if ((unsigned long)take < size) {
            *truncated = 1;
            break;
        }
        while (in < len && (body_buf[in] == '\r' || body_buf[in] == '\n')) in++;
    }
    body_buf[out] = 0;
    return out;
}

static int http_get_once(const char *url, int *status_out, char *status_text,
                         size_t status_text_max, char *location, size_t location_max,
                         int *body_len, int *truncated) {
    parsed_url_t u;
    int pr = parse_url(url, &u);
    if (pr == -2) {
        printf("browser: unsupported URL scheme (only plain http:// is supported)\n");
        return -1;
    } else if (pr == -3) {
        printf("browser: IPv6 addresses are not supported\n");
        return -1;
    } else if (pr != 0) {
        printf("browser: malformed URL '%s'\n", url);
        return -1;
    }

    uint32_t ip = 0;
    if (!parse_ipv4(u.host, &ip)) {
        if (sys_net_dns(u.host, &ip) != 0) {
            printf("browser: could not resolve host '%s'\n", u.host);
            return -1;
        }
    }
    int h = sys_net_connect(ip, u.port, timeout_ms);
    if (h < 0) {
        char ipstr[16];
        format_ip(ip, ipstr);
        printf("browser: connect to %s (%s) port %u failed: %s\n",
               u.host, ipstr, (unsigned)u.port, connect_error_str(h));
        return -1;
    }

    char hosthdr[HOST_MAX + 8];
    copy_str(hosthdr, sizeof(hosthdr), u.host);
    if (u.port != 80) {
        size_t hl = strlen(hosthdr);
        char tmp[8];
        int tn = 0;
        unsigned pv = u.port;
        while (pv > 0) { tmp[tn++] = (char)('0' + pv % 10u); pv /= 10u; }
        if (hl + 1 + (size_t)tn < sizeof(hosthdr)) {
            hosthdr[hl++] = ':';
            while (tn > 0) hosthdr[hl++] = tmp[--tn];
            hosthdr[hl] = 0;
        }
    }

    int pos = 0;
    const char *parts[8];
    int partn = 0;
    parts[partn++] = "GET ";
    parts[partn++] = u.path;
    parts[partn++] = " HTTP/1.0\r\nHost: ";
    parts[partn++] = hosthdr;
    parts[partn++] = "\r\nUser-Agent: AnnetteOS-browser/1.0\r\n"
                     "Accept: text/html, text/plain;q=0.9, */*;q=0.5\r\n"
                     "Connection: close\r\n\r\n";
    for (int i = 0; i < partn; i++) {
        const char *s = parts[i];
        while (*s) {
            if (pos < REQ_MAX - 1) req_buf[pos++] = *s;
            s++;
        }
    }
    if (pos >= REQ_MAX - 1) {
        printf("browser: request too large\n");
        sys_net_close(h);
        return -1;
    }
    req_buf[pos] = 0;

    int sent = sys_net_send(h, req_buf, (uint32_t)pos);
    if (sent < 0) {
        printf("browser: failed to send request: %s\n", io_error_str(sent));
        sys_net_close(h);
        return -1;
    }

    int hdr_len = 0, hdr_done = 0, stop = 0, blen = 0, trunc = 0;
    *status_out = 0;
    status_text[0] = 0;
    location[0] = 0;
    *body_len = 0;
    *truncated = 0;

    while (!stop) {
        int n = sys_net_recv(h, recv_buf, (uint32_t)sizeof(recv_buf));
        if (n == 0) break;
        if (n < 0) {
            printf("browser: receive failed: %s\n", io_error_str(n));
            sys_net_close(h);
            return -1;
        }
        for (int i = 0; i < n && !stop; i++) {
            char ch = recv_buf[i];
            if (!hdr_done) {
                if (hdr_len >= HDR_MAX - 1) {
                    printf("browser: response headers too large\n");
                    sys_net_close(h);
                    return -1;
                }
                hdr_buf[hdr_len++] = ch;
                int end_crlf = (hdr_len >= 4 && hdr_buf[hdr_len - 1] == '\n' &&
                                hdr_buf[hdr_len - 2] == '\r' && hdr_buf[hdr_len - 3] == '\n' &&
                                hdr_buf[hdr_len - 4] == '\r');
                int end_lf = (hdr_len >= 2 && hdr_buf[hdr_len - 1] == '\n' &&
                              hdr_buf[hdr_len - 2] == '\n');
                if (end_crlf || end_lf) {
                    hdr_buf[hdr_len] = 0;
                    hdr_done = 1;
                    if (parse_status_line(hdr_buf, status_out, status_text,
                                          status_text_max) != 0) {
                        printf("browser: invalid HTTP response\n");
                        sys_net_close(h);
                        return -1;
                    }
                    header_value(hdr_buf, "Location", location, location_max);
                    if (*status_out < 200 || *status_out >= 300) stop = 1;
                }
            } else {
                if (blen < BODY_MAX - 1) {
                    body_buf[blen++] = ch;
                } else {
                    trunc = 1;
                    stop = 1;
                }
            }
        }
    }
    sys_net_close(h);
    if (!hdr_done) {
        printf("browser: connection closed before response headers\n");
        return -1;
    }
    char te[64];
    if (header_value(hdr_buf, "Transfer-Encoding", te, sizeof(te)) &&
        ci_contains(te, "chunked")) {
        blen = decode_chunked_body(blen, &trunc);
    }
    body_buf[blen] = 0;
    *body_len = blen;
    *truncated = trunc;
    return 0;
}

static int fetch_page(const char *input, int *out_len, int *out_trunc) {
    char url[URL_MAX];
    if (normalize_user_url(input, url, sizeof(url)) != 0) {
        printf("browser: invalid or too long URL\n");
        return -1;
    }
    for (int hop = 0; hop < 6; hop++) {
        int status = 0, blen = 0, trunc = 0;
        char status_text[96];
        char loc[URL_MAX];
        if (http_get_once(url, &status, status_text, sizeof(status_text),
                          loc, sizeof(loc), &blen, &trunc) != 0)
            return -1;
        if (status >= 300 && status < 400 && loc[0]) {
            if (hop == 5) {
                printf("browser: too many redirects\n");
                return -1;
            }
            char next[URL_MAX];
            if (resolve_url(url, loc, next, sizeof(next)) != 0) {
                printf("browser: bad redirect location '%s'\n", loc);
                return -1;
            }
            copy_str(url, sizeof(url), next);
            continue;
        }
        if (status < 200 || status >= 300) {
            printf("browser: HTTP %d%s%s\n", status, status_text[0] ? " " : "", status_text);
            return -2;
        }
        copy_str(base_url, sizeof(base_url), url);
        *out_len = blen;
        *out_trunc = trunc;
        return 0;
    }
    printf("browser: too many redirects\n");
    return -1;
}

static int load_page(const char *url, int record) {
    int body_len = 0, trunc = 0;
    if (fetch_page(url, &body_len, &trunc) != 0) return -1;
    copy_str(current_url, sizeof(current_url), base_url);
    if (record) {
        if (history_pos + 1 < history_count) history_count = history_pos + 1;
        if (history_count < HISTORY_MAX) {
            copy_str(history[history_count], URL_MAX, base_url);
            history_count++;
            history_pos = history_count - 1;
        } else {
            for (int i = 1; i < HISTORY_MAX; i++)
                copy_str(history[i - 1], URL_MAX, history[i]);
            copy_str(history[HISTORY_MAX - 1], URL_MAX, base_url);
            history_pos = HISTORY_MAX - 1;
            history_count = HISTORY_MAX;
        }
    }
    show_page(body_len, trunc);
    return 0;
}

static int all_digits(const char *s) {
    if (!*s) return 0;
    while (*s) {
        if (*s < '0' || *s > '9') return 0;
        s++;
    }
    return 1;
}

static void interactive_loop(void) {
    char line[URL_MAX];
    int show_help = 1;
    for (;;) {
        if (show_help) {
            printf("Tiny text browser. Commands: <number>, u <url>, b, f, r, l, h, q\n");
            show_help = 0;
        }
        printf("browser> ");
        out_flush();
        int n = readline(line, (int)sizeof(line));
        if (n < 0) break;
        char *p = line;
        while (*p && is_space(*p)) p++;
        size_t len = strlen(p);
        while (len > 0 && is_space(p[len - 1])) p[--len] = 0;
        if (!*p) continue;

        if (!strcmp(p, "q") || !strcmp(p, "quit") || !strcmp(p, "exit")) break;
        if (!strcmp(p, "h") || !strcmp(p, "help") || !strcmp(p, "?")) {
            printf("%s", usage_text);
            continue;
        }
        if (!strcmp(p, "b") || !strcmp(p, "back")) {
            if (history_pos > 0) {
                int target = history_pos - 1;
                char url[URL_MAX];
                copy_str(url, sizeof(url), history[target]);
                if (load_page(url, 0) == 0) history_pos = target;
            } else {
                printf("browser: no previous page\n");
            }
            continue;
        }
        if (!strcmp(p, "f") || !strcmp(p, "forward")) {
            if (history_pos + 1 < history_count) {
                int target = history_pos + 1;
                char url[URL_MAX];
                copy_str(url, sizeof(url), history[target]);
                if (load_page(url, 0) == 0) history_pos = target;
            } else {
                printf("browser: no next page\n");
            }
            continue;
        }
        if (!strcmp(p, "r") || !strcmp(p, "reload")) {
            if (!current_url[0]) {
                printf("browser: no page loaded\n");
            } else if (load_page(current_url, 0) == 0 && history_pos >= 0 &&
                       history_pos < history_count) {
                copy_str(history[history_pos], URL_MAX, current_url);
            }
            continue;
        }
        if (!strcmp(p, "l") || !strcmp(p, "links")) {
            print_links(1);
            continue;
        }
        const char *rest = 0;
        if ((rest = strchr(p, ' '))) {
            if (!strncmp(p, "u ", 2) || !strncmp(p, "open ", 5) || !strncmp(p, "go ", 3)) {
                while (*rest == ' ') rest++;
                if (*rest) {
                    if (load_page(rest, 1) != 0)
                        printf("browser: navigation failed\n");
                } else {
                    printf("browser: usage: u <url>\n");
                }
                continue;
            }
        }
        if (!strcmp(p, "u") || !strcmp(p, "open") || !strcmp(p, "go")) {
            printf("browser: usage: u <url>\n");
            continue;
        }
        if (all_digits(p)) {
            int idx = atoi(p);
            if (idx >= 1 && idx <= link_count) {
                if (load_page(links[idx - 1].url, 1) != 0)
                    printf("browser: navigation failed\n");
            } else {
                printf("browser: no link number %d (try 'l')\n", idx);
            }
            continue;
        }
        if (strstr(p, ".txt") || strchr(p, '.') || strchr(p, ':') || strchr(p, '/') ||
            starts_with_ci(p, "http://") || starts_with_ci(p, "https://")) {
            if (load_page(p, 1) != 0)
                printf("browser: navigation failed\n");
            continue;
        }
        printf("browser: unknown command '%s' (type 'h' for help)\n", p);
    }
    out_flush();
}

static void tokenize_args(const char *args, char toks[][URL_MAX], int max, int *count) {
    int n = 0;
    const char *p = args ? args : "";
    while (*p && n < max) {
        while (*p && is_space(*p)) p++;
        if (!*p) break;
        int len = 0;
        if (*p == '"' || *p == '\'') {
            char quote = *p++;
            while (*p && *p != quote && len < URL_MAX - 1) toks[n][len++] = *p++;
            if (*p == quote) p++;
        } else {
            while (*p && !is_space(*p) && len < URL_MAX - 1) toks[n][len++] = *p++;
        }
        toks[n][len] = 0;
        if (len > 0) n++;
    }
    *count = n;
}

int main(const char *args) {
    static char toks[8][URL_MAX];
    int argc = 0;
    tokenize_args(args, toks, 8, &argc);
    int dump = 0;
    const char *url = 0;
    for (int i = 0; i < argc; i++) {
        const char *a = toks[i];
        if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
            printf("%s", usage_text);
            return 0;
        } else if (!strcmp(a, "-d") || !strcmp(a, "--dump")) {
            dump = 1;
        } else if (!strcmp(a, "-m") || !strcmp(a, "--max-time")) {
            if (i + 1 >= argc) {
                printf("browser: %s requires a value in seconds\n", a);
                return 1;
            }
            int sec = atoi(toks[++i]);
            if (sec < 1 || sec > 120) {
                printf("browser: invalid timeout '%s' (use 1..120 seconds)\n", toks[i]);
                return 1;
            }
            timeout_ms = (uint32_t)sec * 1000u;
        } else if (a[0] == '-' && a[1]) {
            printf("browser: unknown option '%s' (try 'run browser --help')\n", a);
            return 1;
        } else if (!url) {
            url = a;
        } else {
            printf("browser: only one URL is supported\n");
            return 1;
        }
    }

    if (!url && dump) {
        printf("browser: -d requires a URL\n");
        return 2;
    }
    if (!url) {
        interactive_loop();
        return 0;
    }
    if (dump) {
        if (load_page(url, 0) != 0) return 1;
        return 0;
    }
    load_page(url, 1);
    interactive_loop();
    return 0;
}
