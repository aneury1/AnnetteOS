/*
 * curl - a small HTTP/1.0 client for AnnetteOS.
 *
 * Examples:
 *   run curl http://example.com/
 *   run curl -i http://10.0.2.2:8080/index.html
 *   run curl -I http://example.com/
 *
 * Only plain HTTP is supported (no TLS), and output goes to the console.
 */
#include "annette.h"

#define REQ_MAX 2048
#define TOKEN_MAX 256
#define MAX_TOKENS 8

static const char *usage_text =
    "usage: run curl [options] <http://host[:port]/path>\n"
    "options:\n"
    "  -i, --include     include response headers in the output\n"
    "  -I, --head        send a HEAD request and print response headers\n"
    "  -s, --silent      quiet mode (suppress informational messages)\n"
    "  -v, --verbose     print connection and request diagnostics\n"
    "  -m SECONDS        connection timeout (1..120, default 5)\n"
    "  -h, --help        show this help\n"
    "Plain HTTP only; HTTPS is not supported.\n";

static char tokens[MAX_TOKENS][TOKEN_MAX];
static char req_buf[REQ_MAX];
static char recv_buf[1024];

static int tokenize(const char *args) {
    int n = 0;
    const char *p = args ? args : "";
    while (*p && n < MAX_TOKENS) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        int len = 0;
        if (*p == '"' || *p == '\'') {
            char quote = *p++;
            while (*p && *p != quote && len < TOKEN_MAX - 1) tokens[n][len++] = *p++;
            if (*p == quote) p++;
        } else {
            while (*p && *p != ' ' && *p != '\t' && len < TOKEN_MAX - 1)
                tokens[n][len++] = *p++;
        }
        tokens[n][len] = 0;
        if (len > 0) n++;
    }
    return n;
}

static int starts_with_ci(const char *s, const char *prefix) {
    while (*prefix) {
        char a = *s++, b = *prefix++;
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b) return 0;
    }
    return 1;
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

static int parse_url(const char *url, char *host, size_t hostmax,
                     uint16_t *port_out, char *path, size_t pathmax) {
    const char *p = url;
    if (starts_with_ci(p, "https://")) return -2;
    if (starts_with_ci(p, "http://")) {
        p += 7;
    } else {
        const char *scheme = strstr(p, "://");
        if (scheme) return -2;
    }
    if (*p == '[') return -3; /* IPv6 literals are not supported */

    const char *slash = strchr(p, '/');
    const char *query = strchr(p, '?');
    const char *host_end = 0;
    if (slash && query) host_end = (slash < query) ? slash : query;
    else if (slash) host_end = slash;
    else if (query) host_end = query;
    else host_end = p + strlen(p);

    size_t host_len = (size_t)(host_end - p);
    if (host_len == 0 || host_len >= hostmax) return -1;

    char hostpart[TOKEN_MAX];
    if (host_len >= sizeof(hostpart)) return -1;
    memcpy(hostpart, p, host_len);
    hostpart[host_len] = 0;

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
    strcpy(host, hostpart);
    *port_out = port;

    if (slash) {
        const char *frag = strchr(slash, '#');
        size_t len = frag ? (size_t)(frag - slash) : strlen(slash);
        if (len == 0 || len >= pathmax) return -1;
        memcpy(path, slash, len);
        path[len] = 0;
    } else if (query) {
        const char *frag = strchr(query, '#');
        size_t len = frag ? (size_t)(frag - query) : strlen(query);
        if (len + 1 >= pathmax) return -1;
        path[0] = '/';
        memcpy(path + 1, query, len);
        path[len + 1] = 0;
    } else {
        if (pathmax < 2) return -1;
        strcpy(path, "/");
    }
    return 0;
}

static void append_str(char *buf, int *pos, int max, const char *s) {
    while (*s && *pos < max - 1) buf[(*pos)++] = *s++;
    buf[*pos] = 0;
}

static void append_uint(char *buf, int *pos, int max, unsigned v) {
    char tmp[12];
    int n = 0;
    if (v == 0) tmp[n++] = '0';
    while (v) {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (n > 0 && *pos < max - 1) buf[(*pos)++] = tmp[--n];
    buf[*pos] = 0;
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

int main(const char *args) {
    int argc = tokenize(args);
    int include = 0, head = 0, silent = 0, verbose = 0;
    uint32_t timeout_ms = 5000;
    const char *url = 0;

    for (int i = 0; i < argc; i++) {
        const char *a = tokens[i];
        if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
            printf("%s", usage_text);
            return 0;
        } else if (!strcmp(a, "-i") || !strcmp(a, "--include")) {
            include = 1;
        } else if (!strcmp(a, "-I") || !strcmp(a, "--head")) {
            head = 1;
            include = 1;
        } else if (!strcmp(a, "-s") || !strcmp(a, "--silent")) {
            silent = 1;
        } else if (!strcmp(a, "-v") || !strcmp(a, "--verbose")) {
            verbose = 1;
        } else if (!strcmp(a, "-m") || !strcmp(a, "--max-time")) {
            if (i + 1 >= argc) {
                printf("curl: %s requires a value in seconds\n", a);
                return 1;
            }
            int sec = atoi(tokens[++i]);
            if (sec < 1 || sec > 120) {
                printf("curl: invalid timeout '%s' (use 1..120 seconds)\n", tokens[i]);
                return 1;
            }
            timeout_ms = (uint32_t)sec * 1000u;
        } else if (a[0] == '-') {
            printf("curl: unknown option '%s' (try 'run curl --help')\n", a);
            return 1;
        } else if (!url) {
            url = a;
        } else {
            printf("curl: only one URL is supported\n");
            return 1;
        }
    }

    if (!url) {
        printf("%s", usage_text);
        return 1;
    }

    if (!silent && verbose) printf("* url: %s\n", url);

    char host[TOKEN_MAX];
    char path[TOKEN_MAX];
    uint16_t port = 80;
    int pr = parse_url(url, host, sizeof(host), &port, path, sizeof(path));
    if (pr == -2) {
        printf("curl: unsupported URL scheme (only plain http:// is supported)\n");
        return 1;
    } else if (pr == -3) {
        printf("curl: IPv6 addresses are not supported\n");
        return 1;
    } else if (pr != 0) {
        printf("curl: malformed URL '%s'\n", url);
        return 1;
    }

    uint32_t ip = 0;
    if (!parse_ipv4(host, &ip)) {
        if (verbose && !silent) printf("* Resolving %s ...\n", host);
        int dr = sys_net_dns(host, &ip);
        if (dr != 0) {
            printf("curl: could not resolve host '%s'\n", host);
            return 2;
        }
    }
    char ipstr[16];
    format_ip(ip, ipstr);

    if (!silent && verbose) {
        printf("*   Trying %s:%u ...\n", ipstr, (unsigned)port);
    }

    int h = sys_net_connect(ip, port, timeout_ms);
    if (h < 0) {
        if (!silent) {
            printf("curl: connect to %s (%s) port %u failed: %s\n",
                   host, ipstr, (unsigned)port, connect_error_str(h));
        }
        return 2;
    }
    if (!silent && verbose) {
        printf("* Connected to %s (%s) port %u\n", host, ipstr, (unsigned)port);
    }

    const char *method = head ? "HEAD" : "GET";
    int pos = 0;
    append_str(req_buf, &pos, (int)sizeof(req_buf), method);
    append_str(req_buf, &pos, (int)sizeof(req_buf), " ");
    append_str(req_buf, &pos, (int)sizeof(req_buf), path);
    append_str(req_buf, &pos, (int)sizeof(req_buf), " HTTP/1.0\r\nHost: ");
    append_str(req_buf, &pos, (int)sizeof(req_buf), host);
    if (port != 80) {
        append_str(req_buf, &pos, (int)sizeof(req_buf), ":");
        append_uint(req_buf, &pos, (int)sizeof(req_buf), (unsigned)port);
    }
    append_str(req_buf, &pos, (int)sizeof(req_buf),
               "\r\nUser-Agent: AnnetteOS-curl/1.0\r\nAccept: */*\r\nConnection: close\r\n\r\n");
    if (pos >= (int)sizeof(req_buf) - 1) {
        printf("curl: request too large\n");
        sys_net_close(h);
        return 1;
    }

    if (!silent && verbose) {
        printf("> %s %s HTTP/1.0\n> Host: %s", method, path, host);
        if (port != 80) printf(":%u", (unsigned)port);
        printf("\n> User-Agent: AnnetteOS-curl/1.0\n> Accept: */*\n> Connection: close\n>\n");
    }

    int sent = sys_net_send(h, req_buf, (uint32_t)pos);
    if (sent < 0) {
        if (!silent) printf("curl: failed to send request: %s\n", io_error_str(sent));
        sys_net_close(h);
        return 3;
    }

    int show_headers = include || head;
    int in_header = show_headers ? 0 : 1;
    int line_chars = 0;
    uint32_t total = 0;
    int rc = 0;
    for (;;) {
        int n = sys_net_recv(h, recv_buf, (uint32_t)sizeof(recv_buf));
        if (n == 0) break;
        if (n < 0) {
            if (!silent) printf("\ncurl: receive failed: %s\n", io_error_str(n));
            rc = 3;
            break;
        }
        total += (uint32_t)n;
        if (!in_header) {
            sys_write(recv_buf, (uint32_t)n);
        } else {
            int body_start = -1;
            for (int i = 0; i < n; i++) {
                char ch = recv_buf[i];
                if (ch == '\n') {
                    if (line_chars == 0) {
                        body_start = i + 1;
                        in_header = 0;
                        break;
                    }
                    line_chars = 0;
                } else if (ch != '\r') {
                    line_chars++;
                }
            }
            if (!in_header && body_start >= 0 && body_start < n)
                sys_write(recv_buf + body_start, (uint32_t)(n - body_start));
        }
    }

    sys_net_close(h);
    if (!silent && verbose) {
        printf("\n* Connection closed, %u bytes received\n", total);
    }
    return rc;
}
