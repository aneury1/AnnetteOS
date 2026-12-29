/*
 * AnnetteOS GUI web browser.
 *
 * A lightweight visual HTML renderer for the desktop GUI.  Pages are fetched
 * with the kernel TCP/DNS stack and turned into a display list of boxes, laid
 * out text, links, tables, forms and image placeholders with a small subset
 * of CSS (tag/class/id rules, inline styles, colors, borders, padding, radius).
 * Plain HTTP only: no TLS, JavaScript, iframes or external image codecs.
 */
#include "browser.h"
#include "kernel.h"
#include "string.h"
#include "video.h"
#include "drivers.h"
#include "net.h"
#include "tcp.h"
#include "gui.h"

#define URL_MAX       256
#define HOST_MAX      128
#define PATH_MAX      256
#define REQ_MAX       1024
#define HDR_MAX       4096
#define RECV_CHUNK    1024
#define BODY_MAX      65536
#define TEXT_POOL_MAX 65536
#define MAX_ITEMS     2048
#define MAX_BOXES     192
#define MAX_LINKS     96
#define MAX_RULES     72
#define MAX_STACK     40
#define HISTORY_MAX   12

#define TOOLBAR_H     38
#define STATUSBAR_H   18
#define SCROLLBAR_W   12
#define PAGE_MARGIN   16

#define COLOR_PAGE_BG   0xF8FAFC
#define COLOR_TEXT      0x0F172A
#define COLOR_LINK      0x1D4ED8
#define COLOR_MUTED     0x64748B
#define COLOR_BORDER    0xCBD5E1
#define COLOR_CHROME    0xE2E8F0
#define COLOR_CHROME_FG 0x0F172A

enum {
    IT_TEXT = 0,
    IT_BUTTON,
    IT_LINKBTN,
    IT_INPUT,
    IT_TEXTAREA,
    IT_SELECT,
    IT_IMAGE,
    IT_CHECK,
    IT_RADIO,
    IT_CELL
};

#define IF_BOLD        1
#define IF_UNDERLINE   2
#define IF_ITALIC      4
#define IF_PLACEHOLDER 8

enum { SEL_ANY = 0, SEL_TAG, SEL_CLASS, SEL_ID };

typedef struct {
    int x, y, w, h;
    int text_off, text_len;
    uint32_t fg, bg, border;
    int16_t link;
    int16_t radius;
    int8_t kind;
    int8_t scale;
    uint8_t flags;
} item_t;

typedef struct {
    int x, y, w, h;
    uint32_t fill, border;
    int16_t radius;
    uint8_t has_fill;
    uint8_t has_border;
    uint8_t shadow;
} box_t;

typedef struct {
    uint32_t fg, bg, border;
    uint8_t has_fg, has_bg, has_border;
    int16_t pad_x, pad_y, margin_top, margin_bottom, radius;
    uint8_t has_pad, has_margin, has_radius;
    int8_t scale;          /* 0 = unset, 1 or 2 */
    uint8_t bold, underline, italic;
    uint8_t align;         /* 0 = unset, 1 = left, 2 = center, 3 = right */
    uint8_t display_none, display_block;
} props_t;

typedef struct {
    uint8_t sel_type;
    char sel[28];
    props_t props;
} css_rule_t;

typedef struct {
    uint32_t fg, bg, border, inline_bg;
    int bold, underline, italic;
    int scale;
    int align;             /* 0 left, 1 center, 2 right */
    int link;              /* link index or -1 */
    int pre;
    int has_bg, has_border, has_inline_bg;
    int pad_x, pad_y;
    int margin_top, margin_bottom;
    int radius;
    int display_block;
    int display_none;
} style_t;

typedef struct {
    char tag[12];
    style_t saved_style;
    int saved_link;
    int saved_left, saved_right;
    int block;
    int box_idx;
    int box_y;
    int pad_x, pad_y;
    int margin_bottom;
    int is_list;
    int list_ord;
} frame_t;

typedef struct {
    char classname[64];
    char id[40];
    char style_attr[384];
    char href[URL_MAX];
    char src[URL_MAX];
    char alt[128];
    char value[160];
    char placeholder[128];
    char type[24];
    char bgcolor[24];
    char color[24];
    char align[16];
    int width, height;
    int size, rows, cols;
    int checked;
    int selected;
} attrs_t;

enum {
    CAP_NONE = 0,
    CAP_BUTTON,
    CAP_LINKBTN,
    CAP_TEXTAREA,
    CAP_SELECT,
    CAP_TD,
    CAP_TH
};

typedef struct {
    int active;
    int kind;
    char tag[12];
    char buf[320];
    int len;
    int link;
    int select_in_option;
    int option_take;
    int width, height;
    style_t style;
} capture_t;

/* ---------------- network buffers ---------------- */
static char body_buf[BODY_MAX];
static char hdr_buf[HDR_MAX];
static char recv_buf[RECV_CHUNK];
static char req_buf[REQ_MAX];

/* ---------------- rendered document ---------------- */
static const char *html_ptr;
static int html_len;
static int page_plain;
static int page_truncated;
static char page_title[128];

static css_rule_t css_rules[MAX_RULES];
static int css_rule_count;

static item_t items[MAX_ITEMS];
static int item_count;
static box_t boxes[MAX_BOXES];
static int box_count;
static char text_pool[TEXT_POOL_MAX];
static int text_used;
static char link_urls[MAX_LINKS][URL_MAX];
static int link_count;

/* ---------------- layout state ---------------- */
static style_t cur_style;
static int cur_x, cur_y;
static int content_left, content_right;
static int line_active;
static int line_scale;
static int line_height;
static int line_item_start;
static int pending_space;
static int pending_gap;
static char word_buf[256];
static int word_len;

static frame_t stack_frames[MAX_STACK];
static int stack_n;
static int list_depth;
static int list_ordered[8];
static int list_count[8];

static capture_t cap;

/* ---------------- browser UI / page state ---------------- */
static int browser_initialized;
static int loading;
static int layout_done;
static int layout_width;
static int layout_truncated;
static int page_height;
static int scroll_y;
static int view_w, view_h;

static char current_url[URL_MAX];
static char input_url[URL_MAX];
static int address_focus;
static int address_select;

static char status_msg[160];
static int status_is_error;

static char history[HISTORY_MAX][URL_MAX];
static int history_count;
static int history_pos = -1;

static char fetch_final_url[URL_MAX];

/* ---------------- small helpers ---------------- */
static char lower_ascii(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static int ci_equal_n(const char *a, const char *b, int n) {
    for (int i = 0; i < n; i++) {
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

static int is_space_c(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static int is_alpha_c(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static int is_alnum_c(char c) {
    return is_alpha_c(c) || (c >= '0' && c <= '9');
}

static int copy_str(char *dst, int max, const char *src) {
    int i = 0;
    if (!src) src = "";
    while (src[i] && i + 1 < max) {
        dst[i] = src[i];
        i++;
    }
    if (max > 0) dst[i] = 0;
    return src[i] ? -1 : 0;
}




static const char *find_ci(const char *hay, int len, const char *needle) {
    int nlen = (int)strlen(needle);
    if (nlen == 0) return hay;
    for (int i = 0; i + nlen <= len; i++) {
        if (ci_equal_n(hay + i, needle, nlen)) return hay + i;
    }
    return 0;
}

static void trim_range(const char **s, int *len) {
    while (*len > 0 && is_space_c(**s)) { (*s)++; (*len)--; }
    while (*len > 0 && is_space_c((*s)[*len - 1])) (*len)--;
}

/* ---------------- colors / CSS property parsing ---------------- */
static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int parse_color_range(const char *s, int len, uint32_t *out) {
    const char *p = s;
    int n = len;
    trim_range(&p, &n);
    if (n <= 0) return 0;
    char tmp[32];
    if (n >= (int)sizeof(tmp)) n = (int)sizeof(tmp) - 1;
    memcpy(tmp, p, (size_t)n);
    tmp[n] = 0;

    if (tmp[0] == '#') {
        int h[6];
        if (n == 4) {
            for (int i = 0; i < 3; i++) {
                int v = hex_val(tmp[i + 1]);
                if (v < 0) return 0;
                h[i] = v * 17;
            }
            *out = ((uint32_t)h[0] << 16) | ((uint32_t)h[1] << 8) | (uint32_t)h[2];
            return 1;
        }
        if (n == 7) {
            for (int i = 0; i < 6; i++) {
                h[i] = hex_val(tmp[i + 1]);
                if (h[i] < 0) return 0;
            }
            *out = ((uint32_t)h[0] << 20) | ((uint32_t)h[1] << 16) |
                   ((uint32_t)h[2] << 12) | ((uint32_t)h[3] << 8) |
                   ((uint32_t)h[4] << 4) | (uint32_t)h[5];
            return 1;
        }
        return 0;
    }
    if (starts_with_ci(tmp, "rgb(")) {
        int vals[3] = { 0, 0, 0 };
        int vi = 0, i = 4;
        while (tmp[i] && vi < 3) {
            while (tmp[i] == ' ' || tmp[i] == ',') i++;
            if (tmp[i] < '0' || tmp[i] > '9') break;
            int v = 0;
            while (tmp[i] >= '0' && tmp[i] <= '9') { v = v * 10 + (tmp[i] - '0'); i++; }
            if (v > 255) v = 255;
            vals[vi++] = v;
        }
        if (vi == 3) {
            *out = ((uint32_t)vals[0] << 16) | ((uint32_t)vals[1] << 8) | (uint32_t)vals[2];
            return 1;
        }
        return 0;
    }
    if (!strcasecmp(tmp, "transparent")) return 0;
    if (!strcasecmp(tmp, "black")) { *out = 0x000000; return 1; }
    if (!strcasecmp(tmp, "white")) { *out = 0xFFFFFF; return 1; }
    if (!strcasecmp(tmp, "red")) { *out = 0xDC2626; return 1; }
    if (!strcasecmp(tmp, "green")) { *out = 0x16A34A; return 1; }
    if (!strcasecmp(tmp, "blue")) { *out = 0x2563EB; return 1; }
    if (!strcasecmp(tmp, "navy")) { *out = 0x1E3A8A; return 1; }
    if (!strcasecmp(tmp, "teal")) { *out = 0x0D9488; return 1; }
    if (!strcasecmp(tmp, "orange")) { *out = 0xEA580C; return 1; }
    if (!strcasecmp(tmp, "yellow")) { *out = 0xFACC15; return 1; }
    if (!strcasecmp(tmp, "purple")) { *out = 0x7C3AED; return 1; }
    if (!strcasecmp(tmp, "pink")) { *out = 0xDB2777; return 1; }
    if (!strcasecmp(tmp, "gray") || !strcasecmp(tmp, "grey")) { *out = 0x6B7280; return 1; }
    if (!strcasecmp(tmp, "lightgray") || !strcasecmp(tmp, "lightgrey")) { *out = 0xD1D5DB; return 1; }
    if (!strcasecmp(tmp, "darkgray") || !strcasecmp(tmp, "darkgrey")) { *out = 0x374151; return 1; }
    if (!strcasecmp(tmp, "silver")) { *out = 0xC0C0C0; return 1; }
    if (!strcasecmp(tmp, "maroon")) { *out = 0x7F1D1D; return 1; }
    if (!strcasecmp(tmp, "lime")) { *out = 0x84CC16; return 1; }
    if (!strcasecmp(tmp, "aqua") || !strcasecmp(tmp, "cyan")) { *out = 0x06B6D4; return 1; }
    if (!strcasecmp(tmp, "fuchsia") || !strcasecmp(tmp, "magenta")) { *out = 0xC026D3; return 1; }
    if (!strcasecmp(tmp, "gold")) { *out = 0xEAB308; return 1; }
    if (!strcasecmp(tmp, "slate")) { *out = 0x475569; return 1; }
    return 0;
}

static int parse_px_range(const char *s, int len) {
    const char *p = s;
    int n = len;
    trim_range(&p, &n);
    int sign = 1;
    if (n > 0 && *p == '-') { sign = -1; p++; n--; }
    else if (n > 0 && *p == '+') { p++; n--; }
    int v = 0, digits = 0;
    while (n > 0 && *p >= '0' && *p <= '9') {
        v = v * 10 + (*p - '0');
        p++;
        n--;
        digits++;
    }
    if (!digits) return 0;
    return sign * v;
}

static void parse_box_values(const char *v, int n, int *out_count, int vals[4]) {
    int count = 0;
    int i = 0;
    while (i < n && count < 4) {
        while (i < n && is_space_c(v[i])) i++;
        if (i >= n) break;
        int start = i;
        while (i < n && !is_space_c(v[i])) i++;
        vals[count++] = parse_px_range(v + start, i - start);
    }
    *out_count = count;
}

static int ci_contains_range(const char *s, int len, const char *needle) {
    return find_ci(s, len, needle) != 0;
}

static void apply_decl_props(props_t *p, const char *decls, int len) {
    int i = 0;
    while (i < len) {
        while (i < len && (is_space_c(decls[i]) || decls[i] == ';')) i++;
        if (i >= len) break;
        int start = i;
        int paren = 0;
        while (i < len) {
            char c = decls[i];
            if (c == '(') paren++;
            else if (c == ')' && paren > 0) paren--;
            if (c == ';' && paren == 0) break;
            i++;
        }
        int end = i;
        if (i < len && decls[i] == ';') i++;
        int colon = -1;
        for (int k = start; k < end; k++) {
            if (decls[k] == ':') { colon = k; break; }
        }
        if (colon < 0) continue;
        const char *name = decls + start;
        int nlen = colon - start;
        trim_range(&name, &nlen);
        const char *val = decls + colon + 1;
        int vlen = end - colon - 1;
        trim_range(&val, &vlen);
        if (nlen <= 0 || vlen <= 0) continue;
        char namebuf[24];
        if (nlen >= (int)sizeof(namebuf)) nlen = (int)sizeof(namebuf) - 1;
        for (int k = 0; k < nlen; k++) namebuf[k] = lower_ascii(name[k]);
        namebuf[nlen] = 0;

        uint32_t col = 0;
        if (!strcmp(namebuf, "color")) {
            if (parse_color_range(val, vlen, &col)) { p->fg = col; p->has_fg = 1; }
        } else if (!strcmp(namebuf, "background-color") || !strcmp(namebuf, "background")) {
            if (parse_color_range(val, vlen, &col)) { p->bg = col; p->has_bg = 1; }
        } else if (!strcmp(namebuf, "border") || !strcmp(namebuf, "border-color") ||
                   !strcmp(namebuf, "border-top") || !strcmp(namebuf, "border-bottom") ||
                   !strcmp(namebuf, "border-left") || !strcmp(namebuf, "border-right")) {
            if (ci_contains_range(val, vlen, "none")) continue;
            if (!parse_color_range(val, vlen, &col)) {
                /* Search individual tokens for a color name / hex value. */
                int j = 0, found = 0;
                while (j < vlen && !found) {
                    while (j < vlen && is_space_c(val[j])) j++;
                    int ts = j;
                    while (j < vlen && !is_space_c(val[j])) j++;
                    if (j > ts && parse_color_range(val + ts, j - ts, &col)) found = 1;
                }
                if (!found) col = COLOR_BORDER;
            }
            p->border = col;
            p->has_border = 1;
        } else if (!strcmp(namebuf, "border-radius")) {
            p->radius = (int16_t)parse_px_range(val, vlen);
            p->has_radius = 1;
        } else if (!strcmp(namebuf, "padding")) {
            int vals[4], cnt = 0;
            parse_box_values(val, vlen, &cnt, vals);
            if (cnt > 0) {
                int py = vals[0];
                int px = (cnt >= 2) ? vals[1] : vals[0];
                p->pad_x = (int16_t)px;
                p->pad_y = (int16_t)py;
                p->has_pad = 1;
            }
        } else if (!strcmp(namebuf, "margin")) {
            int vals[4], cnt = 0;
            parse_box_values(val, vlen, &cnt, vals);
            if (cnt > 0) {
                int top = vals[0];
                int bottom = (cnt >= 3) ? vals[2] : vals[0];
                p->margin_top = (int16_t)top;
                p->margin_bottom = (int16_t)bottom;
                p->has_margin = 1;
            }
        } else if (!strcmp(namebuf, "font-size")) {
            if (ci_contains_range(val, vlen, "large") || ci_contains_range(val, vlen, "24") ||
                ci_contains_range(val, vlen, "22") || ci_contains_range(val, vlen, "20"))
                p->scale = 2;
            else
                p->scale = 1;
        } else if (!strcmp(namebuf, "font-weight")) {
            if (ci_contains_range(val, vlen, "bold") || ci_contains_range(val, vlen, "600") ||
                ci_contains_range(val, vlen, "700") || ci_contains_range(val, vlen, "800") ||
                ci_contains_range(val, vlen, "900"))
                p->bold = 1;
        } else if (!strcmp(namebuf, "font-style")) {
            if (ci_contains_range(val, vlen, "italic")) p->italic = 1;
        } else if (!strcmp(namebuf, "text-decoration")) {
            if (ci_contains_range(val, vlen, "underline")) p->underline = 1;
        } else if (!strcmp(namebuf, "text-align")) {
            if (ci_contains_range(val, vlen, "center")) p->align = 2;
            else if (ci_contains_range(val, vlen, "right")) p->align = 3;
            else if (ci_contains_range(val, vlen, "left")) p->align = 1;
        } else if (!strcmp(namebuf, "display")) {
            if (ci_contains_range(val, vlen, "none")) p->display_none = 1;
            else if (ci_contains_range(val, vlen, "block")) p->display_block = 1;
        }
    }
}

static void apply_props(style_t *s, const props_t *p) {
    if (p->has_fg) s->fg = p->fg;
    if (p->has_bg) { s->bg = p->bg; s->has_bg = 1; }
    if (p->has_border) { s->border = p->border; s->has_border = 1; }
    if (p->has_radius) s->radius = p->radius;
    if (p->has_pad) { s->pad_x = p->pad_x; s->pad_y = p->pad_y; }
    if (p->has_margin) { s->margin_top = p->margin_top; s->margin_bottom = p->margin_bottom; }
    if (p->scale) s->scale = p->scale;
    if (p->bold) s->bold = 1;
    if (p->underline) s->underline = 1;
    if (p->italic) s->italic = 1;
    if (p->align) s->align = p->align - 1;
    if (p->display_block) s->display_block = 1;
    if (p->display_none) s->display_none = 1;
}

static void parse_css_block(const char *css, int len) {
    int i = 0;
    while (i < len && css_rule_count < MAX_RULES) {
        while (i < len && is_space_c(css[i])) i++;
        if (i + 1 < len && css[i] == '/' && css[i + 1] == '*') {
            i += 2;
            while (i + 1 < len && !(css[i] == '*' && css[i + 1] == '/')) i++;
            if (i + 1 < len) i += 2;
            continue;
        }
        if (i >= len) break;
        int sel_start = i;
        while (i < len && css[i] != '{') i++;
        if (i >= len) break;
        int sel_end = i;
        i++;
        int decl_start = i;
        while (i < len && css[i] != '}') i++;
        int decl_end = i;
        if (i < len && css[i] == '}') i++;

        props_t p;
        memset(&p, 0, sizeof(p));
        apply_decl_props(&p, css + decl_start, decl_end - decl_start);
        if (!p.has_fg && !p.has_bg && !p.has_border && !p.has_pad && !p.has_margin &&
            !p.has_radius && !p.scale && !p.bold && !p.underline && !p.italic &&
            !p.align && !p.display_none && !p.display_block) {
            continue;
        }

        int pos = sel_start;
        while (pos < sel_end && css_rule_count < MAX_RULES) {
            while (pos < sel_end && (is_space_c(css[pos]) || css[pos] == ',')) pos++;
            if (pos >= sel_end) break;
            int start = pos;
            while (pos < sel_end && css[pos] != ',') pos++;
            int end = pos;
            const char *sel = css + start;
            int slen = end - start;
            trim_range(&sel, &slen);
            if (slen <= 0) continue;
            uint8_t type = SEL_ANY;
            const char *name = sel;
            int nlen = slen;
            if (sel[0] == '.') { type = SEL_CLASS; name = sel + 1; nlen = slen - 1; }
            else if (sel[0] == '#') { type = SEL_ID; name = sel + 1; nlen = slen - 1; }
            else if (sel[0] == '*') { type = SEL_ANY; nlen = 0; }
            else {
                type = SEL_TAG;
                for (int k = 0; k < slen; k++) {
                    if (!is_alnum_c(sel[k]) && sel[k] != '-') { type = 255; break; }
                }
            }
            if (type == 255) continue;
            if (nlen <= 0 && type != SEL_ANY) continue;
            if (nlen >= (int)sizeof(css_rules[0].sel)) continue;
            if (type == SEL_CLASS || type == SEL_ID) {
                int ok = 1;
                for (int k = 0; k < nlen; k++) {
                    if (!is_alnum_c(name[k]) && name[k] != '-' && name[k] != '_') { ok = 0; break; }
                }
                if (!ok) continue;
            }
            css_rule_t *r = &css_rules[css_rule_count++];
            memset(r, 0, sizeof(*r));
            r->sel_type = type;
            for (int k = 0; k < nlen; k++) r->sel[k] = lower_ascii(name[k]);
            r->sel[nlen] = 0;
            r->props = p;
        }
    }
}

/* ====================================================================
 *  URL parsing and HTTP fetching
 * ==================================================================== */

typedef struct {
    char host[HOST_MAX];
    uint16_t port;
    char path[PATH_MAX];
} parsed_url_t;

static int url_append(char *buf, int max, int *len, const char *s, int n) {
    if (*len + n >= max) return -1;
    memcpy(buf + *len, s, (size_t)n);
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
            v = v * 10u + (uint32_t)(*s - '0');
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
    int hlen = (int)(host_end - p);
    if (hlen <= 0 || hlen >= HOST_MAX) return -1;
    char hostpart[HOST_MAX];
    memcpy(hostpart, p, (size_t)hlen);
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
        int len = frag ? (int)(frag - host_end) : (int)strlen(host_end);
        if (len + 1 >= PATH_MAX) return -1;
        u->path[0] = '/';
        memcpy(u->path + 1, host_end, (size_t)len);
        u->path[len + 1] = 0;
    } else {
        const char *frag = strchr(host_end, '#');
        int len = frag ? (int)(frag - host_end) : (int)strlen(host_end);
        if (len == 0 || len >= PATH_MAX) return -1;
        memcpy(u->path, host_end, (size_t)len);
        u->path[len] = 0;
    }
    return 0;
}

/* Normalize dot segments and strip fragments from an absolute URL. */
static int finish_url(char *url, int max) {
    char *hash = strchr(url, '#');
    if (hash) *hash = 0;
    if ((int)strlen(url) >= URL_MAX) return -1;

    char raw[URL_MAX];
    copy_str(raw, sizeof(raw), url);
    char *sep = strstr(raw, "://");
    if (!sep) return -1;
    const char *auth = sep + 3;
    const char *rest = auth;
    while (*rest && *rest != '/' && *rest != '?') rest++;
    int prefix_len = (int)(rest - raw);

    const char *path_start = (*rest == '/') ? rest : 0;
    const char *query_start = strchr(rest, '?');
    char pathbuf[URL_MAX];
    int plen = 0;
    if (path_start) {
        const char *pe = query_start ? query_start : path_start + strlen(path_start);
        plen = (int)(pe - path_start);
        if (plen >= (int)sizeof(pathbuf)) return -1;
        memcpy(pathbuf, path_start, (size_t)plen);
    }
    char qbuf[URL_MAX];
    int qlen = 0;
    if (query_start) {
        qlen = (int)strlen(query_start);
        if (qlen >= (int)sizeof(qbuf)) return -1;
        memcpy(qbuf, query_start, (size_t)qlen);
    }

    int trail = (plen > 0 && pathbuf[plen - 1] == '/');
    char norm[PATH_MAX];
    int nlen = 1;
    norm[0] = '/';
    int i = 0;
    int last_dir = 0;
    while (i < plen) {
        while (i < plen && pathbuf[i] == '/') i++;
        int start = i;
        while (i < plen && pathbuf[i] != '/') i++;
        int slen = i - start;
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
            if (nlen + 1 >= (int)sizeof(norm)) return -1;
            norm[nlen++] = '/';
        }
        if (nlen + slen >= (int)sizeof(norm)) return -1;
        memcpy(norm + nlen, pathbuf + start, (size_t)slen);
        nlen += slen;
    }
    if ((trail || last_dir) && norm[nlen - 1] != '/') {
        if (nlen + 1 >= (int)sizeof(norm)) return -1;
        norm[nlen++] = '/';
    }
    int total = prefix_len + nlen + qlen;
    if (total >= max || total >= URL_MAX) return -1;
    memcpy(url, raw, (size_t)prefix_len);
    memcpy(url + prefix_len, norm, (size_t)nlen);
    if (qlen) memcpy(url + prefix_len + nlen, qbuf, (size_t)qlen);
    url[total] = 0;
    return 0;
}

/* Resolve href relative to an absolute base URL. Returns -1 for non-HTTP(S). */
static int resolve_url(const char *base, const char *href, char *out, int outmax) {
    while (is_space_c(*href)) href++;
    int hl = (int)strlen(href);
    while (hl > 0 && is_space_c(href[hl - 1])) hl--;
    if (hl == 0 || hl >= URL_MAX) return -1;
    char h[URL_MAX];
    memcpy(h, href, (size_t)hl);
    h[hl] = 0;

    if (h[0] == '#') return -1;
    if (starts_with_ci(h, "http://") || starts_with_ci(h, "https://")) {
        char tmp[URL_MAX];
        copy_str(tmp, sizeof(tmp), h);
        if (finish_url(tmp, (int)sizeof(tmp)) != 0) return -1;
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
    int rlen = 0;
    raw[0] = 0;

    if (h[0] == '/' && h[1] == '/') {
        if (url_append(raw, (int)sizeof(raw), &rlen, "http:", 5) != 0) return -1;
        if (url_append(raw, (int)sizeof(raw), &rlen, h, hl) != 0) return -1;
    } else {
        const char *sep = strstr(base, "://");
        if (!sep) return -1;
        const char *auth = sep + 3;
        const char *p = auth;
        while (*p && *p != '/' && *p != '?' && *p != '#') p++;
        int origin_len = (int)(p - base);
        if (url_append(raw, (int)sizeof(raw), &rlen, base, origin_len) != 0) return -1;

        if (h[0] == '/') {
            if (url_append(raw, (int)sizeof(raw), &rlen, h, hl) != 0) return -1;
        } else if (h[0] == '?') {
            const char *path = p;
            const char *pe = path;
            while (*pe && *pe != '?' && *pe != '#') pe++;
            if (pe == path) {
                if (url_append(raw, (int)sizeof(raw), &rlen, "/", 1) != 0) return -1;
            } else {
                if (url_append(raw, (int)sizeof(raw), &rlen, path, (int)(pe - path)) != 0) return -1;
            }
            if (url_append(raw, (int)sizeof(raw), &rlen, h, hl) != 0) return -1;
        } else {
            const char *path = p;
            const char *pe = path;
            while (*pe && *pe != '?' && *pe != '#') pe++;
            const char *last_slash = 0;
            for (const char *q = path; q < pe; q++) if (*q == '/') last_slash = q;
            if (last_slash) {
                if (url_append(raw, (int)sizeof(raw), &rlen, path,
                               (int)(last_slash + 1 - path)) != 0) return -1;
            } else {
                if (url_append(raw, (int)sizeof(raw), &rlen, "/", 1) != 0) return -1;
            }
            if (url_append(raw, (int)sizeof(raw), &rlen, h, hl) != 0) return -1;
        }
    }
    if (finish_url(raw, (int)sizeof(raw)) != 0) return -1;
    if (copy_str(out, outmax, raw) != 0) return -1;
    return 0;
}

static int normalize_user_url(const char *input, const char *base, char *out, int outmax) {
    while (is_space_c(*input)) input++;
    int len = (int)strlen(input);
    while (len > 0 && is_space_c(input[len - 1])) len--;
    if (len == 0 || len >= URL_MAX) return -1;
    char tmp[URL_MAX];
    memcpy(tmp, input, (size_t)len);
    tmp[len] = 0;

    if (tmp[0] == '/' && tmp[1] == '/') {
        if (len + 6 > outmax) return -1;
        strcpy(out, "http:");
        memcpy(out + 5, tmp, (size_t)len + 1);
        return finish_url(out, outmax);
    }
    if ((tmp[0] == '/' || tmp[0] == '?') && base && base[0])
        return resolve_url(base, tmp, out, outmax);
    if (starts_with_ci(tmp, "http://") || starts_with_ci(tmp, "https://") || strstr(tmp, "://")) {
        if (copy_str(out, outmax, tmp) != 0) return -1;
        return finish_url(out, outmax);
    }
    if (len + 8 > outmax) return -1;
    strcpy(out, "http://");
    memcpy(out + 7, tmp, (size_t)len + 1);
    return finish_url(out, outmax);
}

/* ---------------- HTML entities ---------------- */
static int entity_result(const char *rep, const char *p, const char *semi,
                         char *out, int outmax) {
    int n = (int)strlen(rep);
    if (n + 1 > outmax) return 0;
    memcpy(out, rep, (size_t)n + 1);
    return (int)(semi - p + 1);
}

static int decode_entity(const char *p, char *out, int outmax) {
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

static void html_unescape(const char *in, char *out, int outmax) {
    int o = 0;
    if (outmax <= 0) return;
    for (int i = 0; in[i] && o + 1 < outmax;) {
        if (in[i] == '&') {
            char ent[8];
            int consumed = decode_entity(in + i, ent, (int)sizeof(ent));
            if (consumed > 0) {
                for (int k = 0; ent[k] && o + 1 < outmax; k++) out[o++] = ent[k];
                i += consumed;
                continue;
            }
        }
        out[o++] = in[i++];
    }
    out[o] = 0;
}

/* ---------------- HTTP response parsing ---------------- */
static const char *tcp_error_str(int e) {
    switch (e) {
    case TCP_E_NONIC: return "network is down (no NIC or no IP address)";
    case TCP_E_TIMEOUT: return "connection timed out";
    case TCP_E_REFUSED: return "connection refused";
    case TCP_E_NOSLOT: return "too many open connections";
    case TCP_E_CLOSED: return "connection closed";
    case TCP_E_RESET: return "connection reset by peer";
    case TCP_E_INVAL: return "invalid address or port";
    case TCP_E_IO: return "could not send packet";
    default: return "connection failed";
    }
}

static int header_value(const char *hdr, const char *name, char *out, int outmax) {
    const char *p = strchr(hdr, '\n');
    int nlen = (int)strlen(name);
    while (p) {
        const char *line = p + 1;
        const char *eol = strchr(line, '\n');
        if (!eol) eol = line + strlen(line);
        if ((int)(eol - line) >= nlen && ci_equal_n(line, name, nlen) &&
            line[nlen] == ':') {
            const char *v = line + nlen + 1;
            while (v < eol && (*v == ' ' || *v == '\t')) v++;
            const char *ve = eol;
            while (ve > v && (ve[-1] == '\r' || ve[-1] == ' ' || ve[-1] == '\t')) ve--;
            int len = (int)(ve - v);
            if (len + 1 > outmax) len = outmax > 0 ? outmax - 1 : 0;
            if (len > 0) memcpy(out, v, (size_t)len);
            if (outmax > 0) out[len] = 0;
            return 1;
        }
        if (!*eol) break;
        p = eol;
    }
    if (outmax > 0) out[0] = 0;
    return 0;
}

static int parse_status_line(const char *hdr, int *status, char *text, int max) {
    if (!starts_with_ci(hdr, "HTTP/")) return -1;
    const char *p = hdr;
    while (*p && *p != ' ' && *p != '\n') p++;
    while (*p == ' ' || *p == '\t') p++;
    if (*p < '0' || *p > '9') return -1;
    int code = 0, digits = 0;
    while (*p >= '0' && *p <= '9') {
        code = code * 10 + (*p - '0');
        p++;
        digits++;
    }
    if (digits < 3) return -1;
    *status = code;
    while (*p == ' ' || *p == '\t') p++;
    int i = 0;
    while (*p && *p != '\r' && *p != '\n' && i + 1 < max) text[i++] = *p++;
    text[i] = 0;
    return 0;
}

static int ci_contains(const char *haystack, const char *needle) {
    int nlen = (int)strlen(needle);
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

static int http_get_once(const char *url, int *status_out, char *status_text, int status_text_max,
                         char *location, int location_max, char *content_type, int ct_max,
                         int *body_len, int *truncated, char *err, int err_max) {
    parsed_url_t u;
    int pr = parse_url(url, &u);
    if (pr == -2) {
        ksnprintf(err, (size_t)err_max, "Unsupported URL scheme (only plain http://)");
        return -1;
    } else if (pr == -3) {
        ksnprintf(err, (size_t)err_max, "IPv6 addresses are not supported");
        return -1;
    } else if (pr != 0) {
        ksnprintf(err, (size_t)err_max, "Malformed URL");
        return -1;
    }

    uint32_t ip = 0;
    if (!parse_ipv4(u.host, &ip)) {
        if (net_dns_resolve(u.host, &ip) != 0) {
            ksnprintf(err, (size_t)err_max, "Could not resolve host '%s'", u.host);
            return -1;
        }
    }
    int h = net_tcp_connect(ip, u.port, 5000);
    if (h < 0) {
        char ipstr[16];
        net_format_ip(ip, ipstr, (int)sizeof(ipstr));
        ksnprintf(err, (size_t)err_max, "Connect to %s (%s) port %u failed: %s",
                  u.host, ipstr, (unsigned)u.port, tcp_error_str(h));
        return -1;
    }

    char hosthdr[HOST_MAX + 8];
    copy_str(hosthdr, sizeof(hosthdr), u.host);
    if (u.port != 80) {
        int hl = (int)strlen(hosthdr);
        char tmp[8];
        int tn = 0;
        unsigned pv = u.port;
        while (pv > 0) { tmp[tn++] = (char)('0' + pv % 10u); pv /= 10u; }
        if (hl + 1 + tn < (int)sizeof(hosthdr)) {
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
    parts[partn++] = "\r\nUser-Agent: AnnetteOS-GUI-Browser/1.0\r\n"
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
        ksnprintf(err, (size_t)err_max, "Request too large");
        net_tcp_close(h);
        return -1;
    }
    req_buf[pos] = 0;

    int sent = net_tcp_send(h, req_buf, (uint32_t)pos);
    if (sent < 0) {
        ksnprintf(err, (size_t)err_max, "Failed to send request: %s", tcp_error_str(sent));
        net_tcp_close(h);
        return -1;
    }

    int hdr_len = 0, hdr_done = 0, stop = 0, blen = 0, trunc = 0;
    *status_out = 0;
    status_text[0] = 0;
    location[0] = 0;
    content_type[0] = 0;
    *body_len = 0;
    *truncated = 0;

    while (!stop) {
        int n = net_tcp_recv(h, recv_buf, (uint32_t)sizeof(recv_buf));
        if (n == 0) break;
        if (n < 0) {
            ksnprintf(err, (size_t)err_max, "Receive failed: %s", tcp_error_str(n));
            net_tcp_close(h);
            return -1;
        }
        for (int i = 0; i < n && !stop; i++) {
            char ch = recv_buf[i];
            if (!hdr_done) {
                if (hdr_len >= HDR_MAX - 1) {
                    ksnprintf(err, (size_t)err_max, "Response headers too large");
                    net_tcp_close(h);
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
                    if (parse_status_line(hdr_buf, status_out, status_text, status_text_max) != 0) {
                        ksnprintf(err, (size_t)err_max, "Invalid HTTP response");
                        net_tcp_close(h);
                        return -1;
                    }
                    header_value(hdr_buf, "Location", location, location_max);
                    header_value(hdr_buf, "Content-Type", content_type, ct_max);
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
    net_tcp_close(h);
    if (!hdr_done) {
        ksnprintf(err, (size_t)err_max, "Connection closed before response headers");
        return -1;
    }
    char te[64];
    if (header_value(hdr_buf, "Transfer-Encoding", te, (int)sizeof(te)) &&
        ci_contains(te, "chunked")) {
        blen = decode_chunked_body(blen, &trunc);
    }
    body_buf[blen] = 0;
    *body_len = blen;
    *truncated = trunc;
    return 0;
}

static int fetch_url(const char *input, const char *base, char *final_url, int final_max,
                     int *out_len, int *out_trunc, int *out_plain, char *err, int err_max) {
    char url[URL_MAX];
    if (normalize_user_url(input, base, url, (int)sizeof(url)) != 0) {
        ksnprintf(err, (size_t)err_max, "Invalid or too long URL");
        return -1;
    }
    for (int hop = 0; hop < 6; hop++) {
        int status = 0, blen = 0, trunc = 0;
        char status_text[96], loc[URL_MAX], ctype[96];
        if (http_get_once(url, &status, status_text, (int)sizeof(status_text),
                          loc, (int)sizeof(loc), ctype, (int)sizeof(ctype),
                          &blen, &trunc, err, err_max) != 0)
            return -1;
        if (status >= 300 && status < 400 && loc[0]) {
            if (hop == 5) {
                ksnprintf(err, (size_t)err_max, "Too many redirects");
                return -1;
            }
            char next[URL_MAX];
            if (resolve_url(url, loc, next, (int)sizeof(next)) != 0) {
                ksnprintf(err, (size_t)err_max, "Bad redirect location");
                return -1;
            }
            copy_str(url, sizeof(url), next);
            continue;
        }
        if (status < 200 || status >= 300) {
            ksnprintf(err, (size_t)err_max, "HTTP %d%s%s", status,
                      status_text[0] ? " " : "", status_text);
            return -1;
        }
        copy_str(final_url, final_max, url);
        *out_len = blen;
        *out_trunc = trunc;
        *out_plain = (ci_contains(ctype, "text/plain") != 0);
        return 0;
    }
    ksnprintf(err, (size_t)err_max, "Too many redirects");
    return -1;
}

/* ====================================================================
 *  HTML/CSS layout engine (builds display list of boxes + items)
 * ==================================================================== */

#define BG_NONE 0xFFFFFFFFu

static int line_align;
static int pre_line_len;
static char pre_line[512];
static uint32_t page_bg_color = COLOR_PAGE_BG;

static int table_active, table_in_row, table_cell_active;
static int table_x, table_y, table_w;
static int table_row_y, table_row_h, table_cell_cursor;
static int table_cell_x, table_cell_w;

static void handle_open_tag(const char *tag, const attrs_t *a, int *skip_subtree);
static void handle_close_tag(const char *tag);
static void finish_cell(void);
static void finish_row(void);

static int add_box(int x, int y, int w, int h, int has_fill, uint32_t fill,
                   int has_border, uint32_t border, int radius, int shadow) {
    if (box_count >= MAX_BOXES) return -1;
    box_t *b = &boxes[box_count];
    memset(b, 0, sizeof(*b));
    b->x = x; b->y = y; b->w = w; b->h = h;
    b->has_fill = (uint8_t)(has_fill ? 1 : 0);
    b->fill = fill;
    b->has_border = (uint8_t)(has_border ? 1 : 0);
    b->border = border;
    b->radius = (int16_t)radius;
    b->shadow = (uint8_t)(shadow ? 1 : 0);
    return box_count++;
}

static void apply_pending_gap(void) {
    if (pending_gap > 0) {
        cur_y += pending_gap;
        pending_gap = 0;
    }
}

static void start_line(void) {
    if (line_active) return;
    apply_pending_gap();
    line_active = 1;
    line_height = 0;
    line_item_start = item_count;
    line_scale = cur_style.scale > 1 ? 2 : 1;
    line_align = cur_style.align;
    cur_x = content_left;
    pending_space = 0;
}

static void flush_line(void) {
    if (!line_active) return;
    if (item_count > line_item_start) {
        int first = 1, minx = content_left, maxx = content_left;
        for (int i = line_item_start; i < item_count; i++) {
            if (first) { minx = items[i].x; maxx = items[i].x + items[i].w; first = 0; }
            else {
                if (items[i].x < minx) minx = items[i].x;
                if (items[i].x + items[i].w > maxx) maxx = items[i].x + items[i].w;
            }
        }
        int linew = maxx - minx;
        int avail = content_right - content_left;
        int off = 0;
        if (line_align == 1 && avail > linew) off = (avail - linew) / 2;
        else if (line_align == 2 && avail > linew) off = avail - linew;
        if (off > 0) {
            for (int i = line_item_start; i < item_count; i++) items[i].x += off;
        }
    }
    if (line_height <= 0) line_height = 8 * (line_scale > 1 ? line_scale : 1);
    cur_y += line_height;
    cur_x = content_left;
    line_active = 0;
    line_height = 0;
    pending_space = 0;
}

static void place_text_item(int x, int y, const char *s, int len, const style_t *st,
                            int scale, int link, int allow_merge) {
    if (len <= 0 || layout_truncated) return;
    int cw = 8 * scale;
    int flags = 0;
    if (st->bold) flags |= IF_BOLD;
    if (st->italic) flags |= IF_ITALIC;
    if (st->underline) flags |= IF_UNDERLINE;
    uint32_t bg = st->has_inline_bg ? st->inline_bg : BG_NONE;

    if (allow_merge && item_count > 0) {
        item_t *last = &items[item_count - 1];
        if (last->kind == IT_TEXT && last->y == y && last->link == link &&
            last->scale == scale && last->fg == st->fg && last->bg == bg &&
            last->flags == flags && last->text_off + last->text_len == text_used) {
            int gap = x - (last->x + last->w);
            if (gap >= 0 && gap % cw == 0 && gap / cw <= 8) {
                int spaces = gap / cw;
                if (text_used + spaces + len >= TEXT_POOL_MAX) {
                    layout_truncated = 1;
                    return;
                }
                for (int k = 0; k < spaces; k++) text_pool[text_used++] = ' ';
                memcpy(text_pool + text_used, s, (size_t)len);
                text_used += len;
                text_pool[text_used] = 0;
                last->text_len += spaces + len;
                last->w += gap + len * cw;
                return;
            }
        }
    }
    if (item_count >= MAX_ITEMS || text_used + len >= TEXT_POOL_MAX) {
        layout_truncated = 1;
        return;
    }
    item_t *it = &items[item_count++];
    memset(it, 0, sizeof(*it));
    it->x = x; it->y = y; it->w = len * cw;
    it->h = 8 * scale + ((flags & IF_UNDERLINE) ? 2 : 0);
    it->text_off = text_used;
    it->text_len = len;
    memcpy(text_pool + text_used, s, (size_t)len);
    text_used += len;
    text_pool[text_used] = 0;
    it->fg = st->fg;
    it->bg = bg;
    it->border = 0;
    it->link = (int16_t)link;
    it->radius = (int16_t)st->radius;
    it->kind = IT_TEXT;
    it->scale = (int8_t)scale;
    it->flags = (uint8_t)flags;
}

static void emit_word_ex(const char *word, int len, int link_override) {
    if (len <= 0 || layout_truncated) return;
    int scale = cur_style.scale > 1 ? 2 : 1;
    int cw = 8 * scale;
    int link = (link_override != -2) ? link_override : cur_style.link;

    if (!line_active) start_line();
    if (pending_space) {
        if (cur_x > content_left && item_count > line_item_start) {
            if (cur_x + cw + len * cw > content_right) {
                flush_line();
                start_line();
            } else {
                cur_x += cw;
            }
        }
        pending_space = 0;
    }

    int pos = 0;
    while (pos < len && !layout_truncated) {
        int avail = content_right - cur_x;
        if (avail < cw) {
            if (cur_x == content_left && line_height == 0) {
                avail = cw;
            } else {
                flush_line();
                start_line();
                avail = content_right - cur_x;
                if (avail < cw) avail = cw;
            }
        }
        int maxchars = avail / cw;
        if (maxchars < 1) maxchars = 1;
        int take = len - pos;
        if (take > maxchars) take = maxchars;
        place_text_item(cur_x, cur_y, word + pos, take, &cur_style, scale, link, 1);
        if (layout_truncated) break;
        cur_x += take * cw;
        int ih = 8 * scale + (cur_style.underline ? 2 : 0);
        if (line_height < ih) line_height = ih;
        pos += take;
        if (pos < len) {
            flush_line();
            start_line();
        }
    }
}

static void flush_word(void) {
    if (word_len > 0) {
        emit_word_ex(word_buf, word_len, -2);
        word_len = 0;
    }
}


static void emit_pre_line(int newline) {
    if (layout_truncated) { pre_line_len = 0; return; }
    int scale = cur_style.scale > 1 ? 2 : 1;
    int cw = 8 * scale;
    if (pre_line_len == 0) {
        if (newline) {
            if (!line_active) start_line();
            if (line_height < 8 * scale) line_height = 8 * scale;
            flush_line();
        }
        return;
    }
    int pos = 0;
    while (pos < pre_line_len && !layout_truncated) {
        if (!line_active) start_line();
        int avail = (content_right - cur_x) / cw;
        if (avail < 1) {
            if (cur_x == content_left && line_height == 0) {
                avail = 1;
            } else {
                flush_line();
                start_line();
                avail = (content_right - cur_x) / cw;
                if (avail < 1) avail = 1;
            }
        }
        int take = pre_line_len - pos;
        if (take > avail) take = avail;
        style_t tmp = cur_style;
        if (tmp.pre) tmp.has_inline_bg = 0;
        place_text_item(cur_x, cur_y, pre_line + pos, take, &tmp, scale,
                        cur_style.link, 0);
        if (layout_truncated) break;
        cur_x += take * cw;
        int ih = 8 * scale + (cur_style.underline ? 2 : 0);
        if (line_height < ih) line_height = ih;
        pos += take;
        if (pos < pre_line_len) flush_line();
    }
    pre_line_len = 0;
    flush_line();
}

static void text_char(char c) {
    if (layout_truncated) return;
    if (cur_style.pre) {
        if (c == '\r') return;
        if (c == '\t') {
            for (int k = 0; k < 4 && pre_line_len < (int)sizeof(pre_line) - 1; k++)
                pre_line[pre_line_len++] = ' ';
            return;
        }
        if (c == '\n') {
            emit_pre_line(1);
            return;
        }
        if (pre_line_len < (int)sizeof(pre_line) - 1) pre_line[pre_line_len++] = c;
        return;
    }
    if (is_space_c(c)) {
        if (word_len > 0) flush_word();
        pending_space = 1;
    } else {
        if (word_len >= (int)sizeof(word_buf) - 1) flush_word();
        word_buf[word_len++] = c;
    }
}

static void place_component(int kind, const char *text, int len, const style_t *st,
                            int link, int w, int h) {
    if (layout_truncated) return;
    int maxw = content_right - content_left;
    if (maxw < 16) maxw = 16;
    if (w > maxw) w = maxw;
    if (w < 8) w = 8;
    if (h < 8) h = 8;

    if (line_active && cur_x > content_left && cur_x + 6 + w > content_right)
        flush_line();
    if (!line_active) {
        start_line();
    } else if (pending_space && cur_x > content_left) {
        if (cur_x + 6 + w > content_right) {
            flush_line();
            start_line();
        } else {
            cur_x += 6;
        }
    }
    pending_space = 0;

    if (item_count >= MAX_ITEMS || text_used + len >= TEXT_POOL_MAX) {
        layout_truncated = 1;
        return;
    }
    item_t *it = &items[item_count++];
    memset(it, 0, sizeof(*it));
    it->x = cur_x; it->y = cur_y; it->w = w; it->h = h;
    it->kind = (int8_t)kind;
    it->text_off = text_used;
    it->text_len = len;
    if (len > 0) memcpy(text_pool + text_used, text, (size_t)len);
    text_used += len;
    text_pool[text_used] = 0;
    it->fg = st->fg;
    it->bg = st->has_bg ? st->bg : 0xE2E8F0;
    it->border = st->has_border ? st->border : 0x94A3B8;
    it->radius = (int16_t)st->radius;
    it->link = (int16_t)link;
    it->scale = 1;
    it->flags = (uint8_t)((st->bold ? IF_BOLD : 0) | (st->italic ? IF_ITALIC : 0));
    if (line_height < h) line_height = h;
    cur_x += w + 4;
    pending_space = 0;
}

/* ---------------- HTML attributes ---------------- */
static int parse_attr_px(const char *s) {
    while (is_space_c(*s)) s++;
    if (!*s) return 0;
    int v = 0, digits = 0;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; digits++; }
    while (is_space_c(*s)) s++;
    if (*s == '%') return 0;
    return digits ? v : 0;
}

static void lower_copy(char *dst, int max, const char *src) {
    int i = 0;
    if (!src) src = "";
    while (src[i] && i + 1 < max) {
        dst[i] = lower_ascii(src[i]);
        i++;
    }
    if (max > 0) dst[i] = 0;
}

static void parse_attrs(const char *ts, const char *te, attrs_t *a) {
    memset(a, 0, sizeof(*a));
    const char *p = ts;
    if (p < te && *p == '<') p++;
    if (p < te && *p == '/') p++;
    while (p < te && !is_space_c(*p) && *p != '>' && *p != '/') p++;
    while (p < te) {
        while (p < te && (is_space_c(*p) || *p == '/')) p++;
        if (p >= te || *p == '>') break;
        const char *ns = p;
        while (p < te && !is_space_c(*p) && *p != '=' && *p != '>' && *p != '/') p++;
        int nlen = (int)(p - ns);
        if (nlen <= 0) { p++; continue; }
        while (p < te && is_space_c(*p)) p++;
        const char *vs = 0;
        int vlen = 0, has_val = 0;
        if (p < te && *p == '=') {
            has_val = 1;
            p++;
            while (p < te && is_space_c(*p)) p++;
            if (p < te && (*p == '"' || *p == '\'')) {
                char q = *p++;
                vs = p;
                while (p < te && *p != q) p++;
                vlen = (int)(p - vs);
                if (p < te) p++;
            } else {
                vs = p;
                while (p < te && !is_space_c(*p) && *p != '>') p++;
                vlen = (int)(p - vs);
            }
        }
        char namebuf[24];
        int cl = nlen < (int)sizeof(namebuf) - 1 ? nlen : (int)sizeof(namebuf) - 1;
        for (int i = 0; i < cl; i++) namebuf[i] = lower_ascii(ns[i]);
        namebuf[cl] = 0;

        char raw[512];
        char val[512];
        if (has_val && vlen > 0) {
            int vl = vlen < (int)sizeof(raw) - 1 ? vlen : (int)sizeof(raw) - 1;
            memcpy(raw, vs, (size_t)vl);
            raw[vl] = 0;
            html_unescape(raw, val, (int)sizeof(val));
        } else {
            val[0] = 0;
        }

        if (!strcmp(namebuf, "class")) lower_copy(a->classname, (int)sizeof(a->classname), val);
        else if (!strcmp(namebuf, "id")) lower_copy(a->id, (int)sizeof(a->id), val);
        else if (!strcmp(namebuf, "style")) copy_str(a->style_attr, (int)sizeof(a->style_attr), val);
        else if (!strcmp(namebuf, "href")) copy_str(a->href, (int)sizeof(a->href), val);
        else if (!strcmp(namebuf, "src")) copy_str(a->src, (int)sizeof(a->src), val);
        else if (!strcmp(namebuf, "alt")) copy_str(a->alt, (int)sizeof(a->alt), val);
        else if (!strcmp(namebuf, "value")) copy_str(a->value, (int)sizeof(a->value), val);
        else if (!strcmp(namebuf, "placeholder")) copy_str(a->placeholder, (int)sizeof(a->placeholder), val);
        else if (!strcmp(namebuf, "type")) copy_str(a->type, (int)sizeof(a->type), val);
        else if (!strcmp(namebuf, "bgcolor")) copy_str(a->bgcolor, (int)sizeof(a->bgcolor), val);
        else if (!strcmp(namebuf, "color")) copy_str(a->color, (int)sizeof(a->color), val);
        else if (!strcmp(namebuf, "align")) copy_str(a->align, (int)sizeof(a->align), val);
        else if (!strcmp(namebuf, "width")) a->width = parse_attr_px(val);
        else if (!strcmp(namebuf, "height")) a->height = parse_attr_px(val);
        else if (!strcmp(namebuf, "size")) a->size = parse_attr_px(val);
        else if (!strcmp(namebuf, "rows")) a->rows = parse_attr_px(val);
        else if (!strcmp(namebuf, "cols")) a->cols = parse_attr_px(val);
        else if (!strcmp(namebuf, "checked")) {
            if (!has_val || !val[0] || !strcasecmp(val, "checked") || !strcmp(val, "1") || !strcasecmp(val, "true"))
                a->checked = 1;
        } else if (!strcmp(namebuf, "selected")) {
            if (!has_val || !val[0] || !strcasecmp(val, "selected") || !strcmp(val, "1") || !strcasecmp(val, "true"))
                a->selected = 1;
        }
    }
}

/* ---------------- CSS matching / style calculation ---------------- */
static int class_match(const char *classes, const char *sel) {
    int slen = (int)strlen(sel);
    const char *p = classes;
    while (*p) {
        while (*p && is_space_c(*p)) p++;
        const char *s = p;
        while (*p && !is_space_c(*p)) p++;
        if ((int)(p - s) == slen && strncmp(s, sel, (size_t)slen) == 0) return 1;
    }
    return 0;
}

static int matches_selector(const css_rule_t *r, const char *tag, const attrs_t *a) {
    switch (r->sel_type) {
    case SEL_ANY: return 1;
    case SEL_TAG: return strcmp(tag, r->sel) == 0;
    case SEL_CLASS: return class_match(a->classname, r->sel);
    case SEL_ID: return strcmp(a->id, r->sel) == 0;
    default: return 0;
    }
}

static int is_block_tag(const char *tag) {
    return !strcmp(tag, "body") || !strcmp(tag, "div") || !strcmp(tag, "p") ||
           !strcmp(tag, "h1") || !strcmp(tag, "h2") || !strcmp(tag, "h3") ||
           !strcmp(tag, "h4") || !strcmp(tag, "h5") || !strcmp(tag, "h6") ||
           !strcmp(tag, "blockquote") || !strcmp(tag, "pre") ||
           !strcmp(tag, "ul") || !strcmp(tag, "ol") || !strcmp(tag, "li") ||
           !strcmp(tag, "form") || !strcmp(tag, "fieldset") ||
           !strcmp(tag, "section") || !strcmp(tag, "article") ||
           !strcmp(tag, "header") || !strcmp(tag, "footer") ||
           !strcmp(tag, "main") || !strcmp(tag, "nav") ||
           !strcmp(tag, "aside") || !strcmp(tag, "figure") ||
           !strcmp(tag, "figcaption") || !strcmp(tag, "dl") ||
           !strcmp(tag, "dt") || !strcmp(tag, "dd") ||
           !strcmp(tag, "address") || !strcmp(tag, "center") ||
           !strcmp(tag, "details") || !strcmp(tag, "summary") ||
           !strcmp(tag, "legend");
}

static int is_void_tag(const char *tag) {
    return !strcmp(tag, "area") || !strcmp(tag, "base") || !strcmp(tag, "br") ||
           !strcmp(tag, "col") || !strcmp(tag, "embed") || !strcmp(tag, "hr") ||
           !strcmp(tag, "img") || !strcmp(tag, "input") || !strcmp(tag, "link") ||
           !strcmp(tag, "meta") || !strcmp(tag, "param") || !strcmp(tag, "source") ||
           !strcmp(tag, "track") || !strcmp(tag, "wbr");
}

static void apply_component_defaults(const char *tag, const attrs_t *a, style_t *s) {
    if (!strcmp(tag, "button")) {
        s->bold = 0; s->italic = 0; s->underline = 0; s->scale = 1;
        s->fg = 0xFFFFFF;
        s->bg = 0x2563EB; s->has_bg = 1;
        s->border = 0x1D4ED8; s->has_border = 1;
        s->radius = 4;
    } else if (!strcmp(tag, "input")) {
        const char *ty = a->type[0] ? a->type : "text";
        s->bold = 0; s->italic = 0; s->underline = 0; s->scale = 1;
        if (!strcasecmp(ty, "submit") || !strcasecmp(ty, "button")) {
            s->fg = 0xFFFFFF;
            s->bg = 0x2563EB; s->has_bg = 1;
            s->border = 0x1D4ED8; s->has_border = 1;
            s->radius = 4;
        } else if (!strcasecmp(ty, "reset")) {
            s->fg = COLOR_TEXT;
            s->bg = 0xE2E8F0; s->has_bg = 1;
            s->border = 0x94A3B8; s->has_border = 1;
            s->radius = 4;
        } else if (!strcasecmp(ty, "checkbox") || !strcasecmp(ty, "radio")) {
            s->fg = COLOR_TEXT;
            s->bg = 0xFFFFFF; s->has_bg = 1;
            s->border = 0x64748B; s->has_border = 1;
            s->radius = !strcasecmp(ty, "radio") ? 6 : 2;
            s->link = -1;
        } else {
            s->fg = COLOR_TEXT;
            s->bg = 0xFFFFFF; s->has_bg = 1;
            s->border = COLOR_BORDER; s->has_border = 1;
            s->radius = 3;
            s->link = -1;
        }
    } else if (!strcmp(tag, "select")) {
        s->bold = 0; s->italic = 0; s->underline = 0; s->scale = 1;
        s->fg = COLOR_TEXT;
        s->bg = 0xFFFFFF; s->has_bg = 1;
        s->border = COLOR_BORDER; s->has_border = 1;
        s->radius = 3; s->link = -1;
    } else if (!strcmp(tag, "textarea")) {
        s->bold = 0; s->italic = 0; s->underline = 0; s->scale = 1;
        s->fg = COLOR_TEXT;
        s->bg = 0xFFFFFF; s->has_bg = 1;
        s->border = COLOR_BORDER; s->has_border = 1;
        s->radius = 3; s->link = -1;
    } else if (!strcmp(tag, "img")) {
        s->bold = 0; s->italic = 0; s->underline = 0; s->scale = 1;
        s->bg = 0xF1F5F9; s->has_bg = 1;
        s->border = COLOR_BORDER; s->has_border = 1;
        s->radius = 4;
    }
}

static style_t compute_style(const char *tag, const attrs_t *a, const style_t *parent,
                             int anchor_link) {
    style_t s = *parent;
    s.has_bg = 0; s.has_border = 0; s.has_inline_bg = 0;
    s.bg = 0; s.border = 0; s.inline_bg = 0;
    s.pad_x = s.pad_y = 0;
    s.margin_top = s.margin_bottom = 0;
    s.radius = 0;
    s.display_block = 0; s.display_none = 0;
    s.link = parent->link;
    s.pre = parent->pre;

    if (anchor_link >= 0) {
        s.link = anchor_link;
        s.fg = COLOR_LINK;
        s.underline = 1;
    }

    /* tag defaults (before CSS so stylesheets can override them) */
    if (!strcmp(tag, "body")) {
        s.scale = 1; s.bold = 0; s.italic = 0; s.underline = 0;
        s.fg = COLOR_TEXT; s.align = 0; s.pre = 0; s.link = -1;
    } else if (!strcmp(tag, "h1")) {
        s.scale = 2; s.bold = 1; s.margin_bottom = 10;
    } else if (!strcmp(tag, "h2")) {
        s.scale = 2; s.bold = 1; s.margin_bottom = 8;
    } else if (!strcmp(tag, "h3") || !strcmp(tag, "h4")) {
        s.bold = 1; s.margin_bottom = 6;
    } else if (!strcmp(tag, "h5") || !strcmp(tag, "h6")) {
        s.bold = 1; s.margin_bottom = 6; s.fg = COLOR_MUTED;
    } else if (!strcmp(tag, "p")) {
        s.margin_bottom = 8;
    } else if (!strcmp(tag, "blockquote")) {
        s.margin_bottom = 8; s.pad_x = 12; s.pad_y = 6;
        s.bg = 0xF1F5F9; s.has_bg = 1;
        s.border = 0x3B82F6; s.has_border = 1; s.radius = 4;
    } else if (!strcmp(tag, "pre")) {
        s.pre = 1; s.scale = 1; s.bold = 0; s.underline = 0; s.italic = 0;
        s.fg = 0xE2E8F0; s.bg = 0x0F172A; s.has_bg = 1;
        s.border = 0x1E293B; s.has_border = 1;
        s.pad_x = 10; s.pad_y = 8; s.margin_bottom = 8; s.radius = 4;
        s.link = -1;
    } else if (!strcmp(tag, "form")) {
        s.margin_bottom = 10; s.pad_x = 12; s.pad_y = 10;
        s.bg = 0xF1F5F9; s.has_bg = 1;
        s.border = COLOR_BORDER; s.has_border = 1; s.radius = 6;
    } else if (!strcmp(tag, "fieldset")) {
        s.margin_bottom = 8; s.pad_x = 10; s.pad_y = 8;
        s.border = COLOR_BORDER; s.has_border = 1; s.radius = 4;
    } else if (!strcmp(tag, "ul") || !strcmp(tag, "ol")) {
        s.margin_bottom = 6;
    } else if (!strcmp(tag, "li")) {
        s.margin_bottom = 3;
    } else if (!strcmp(tag, "figure")) {
        s.margin_bottom = 8;
    } else if (!strcmp(tag, "figcaption")) {
        s.fg = COLOR_MUTED; s.margin_bottom = 6;
    } else if (!strcmp(tag, "dt")) {
        s.bold = 1;
    } else if (!strcmp(tag, "legend") || !strcmp(tag, "summary")) {
        s.bold = 1; s.margin_bottom = 4;
    } else if (!strcmp(tag, "center")) {
        s.align = 1;
    } else if (!strcmp(tag, "b") || !strcmp(tag, "strong")) {
        s.bold = 1;
    } else if (!strcmp(tag, "i") || !strcmp(tag, "em") || !strcmp(tag, "cite") ||
               !strcmp(tag, "var")) {
        s.italic = 1;
    } else if (!strcmp(tag, "u") || !strcmp(tag, "ins")) {
        s.underline = 1;
    } else if (!strcmp(tag, "s") || !strcmp(tag, "strike") || !strcmp(tag, "del")) {
        s.fg = COLOR_MUTED;
    } else if (!strcmp(tag, "big")) {
        s.scale = 2;
    } else if (!strcmp(tag, "small") || !strcmp(tag, "sub") || !strcmp(tag, "sup")) {
        s.scale = 1;
    } else if ((!strcmp(tag, "code") || !strcmp(tag, "kbd") || !strcmp(tag, "samp")) &&
               !parent->pre) {
        s.fg = 0xBE185D;
        s.inline_bg = 0xE2E8F0; s.has_inline_bg = 1;
    } else if (!strcmp(tag, "mark")) {
        s.fg = 0x713F12;
        s.inline_bg = 0xFEF08A; s.has_inline_bg = 1;
    } else if (!strcmp(tag, "th")) {
        s.bold = 1;
    }

    apply_component_defaults(tag, a, &s);

    /* presentational attributes */
    if (a->align[0]) {
        if (!strcasecmp(a->align, "center")) s.align = 1;
        else if (!strcasecmp(a->align, "right")) s.align = 2;
        else if (!strcasecmp(a->align, "left")) s.align = 0;
    }
    uint32_t col;
    if (a->color[0] && parse_color_range(a->color, (int)strlen(a->color), &col))
        s.fg = col;
    if (a->bgcolor[0] && parse_color_range(a->bgcolor, (int)strlen(a->bgcolor), &col)) {
        s.bg = col;
        s.has_bg = 1;
    }

    for (int i = 0; i < css_rule_count; i++) {
        if (matches_selector(&css_rules[i], tag, a))
            apply_props(&s, &css_rules[i].props);
    }
    if (a->style_attr[0]) {
        props_t p;
        memset(&p, 0, sizeof(p));
        apply_decl_props(&p, a->style_attr, (int)strlen(a->style_attr));
        apply_props(&s, &p);
    }
    return s;
}

/* ---------------- layout frames ---------------- */
static frame_t *push_frame(const char *tag, const style_t *s, int block,
                           int is_list, int list_ord) {
    if (stack_n >= MAX_STACK) {
        layout_truncated = 1;
        return 0;
    }
    frame_t *fr = &stack_frames[stack_n++];
    memset(fr, 0, sizeof(*fr));
    copy_str(fr->tag, (int)sizeof(fr->tag), tag);
    fr->saved_style = cur_style;
    fr->saved_link = cur_style.link;
    fr->saved_left = content_left;
    fr->saved_right = content_right;
    fr->block = block;
    fr->box_idx = -1;
    fr->is_list = is_list;
    fr->list_ord = list_ord;
    cur_style = *s;
    return fr;
}

static void open_block_frame(const char *tag, const style_t *s, int create_box,
                             int extra_indent, int is_list, int list_ord) {
    frame_t *fr = push_frame(tag, s, 1, is_list, list_ord);
    if (!fr) return;
    flush_word();
    flush_line();
    if (s->margin_top > pending_gap) pending_gap = s->margin_top;
    apply_pending_gap();

    fr->box_y = cur_y;
    fr->pad_x = s->pad_x;
    fr->pad_y = s->pad_y;
    fr->margin_bottom = s->margin_bottom;
    fr->saved_left = content_left;
    fr->saved_right = content_right;
    if (create_box && (s->has_bg || s->has_border)) {
        int bi = add_box(content_left, cur_y, content_right - content_left, 4,
                         s->has_bg, s->bg, s->has_border, s->border, s->radius, 0);
        fr->box_idx = bi;
    }
    if (s->pad_x > 0) {
        content_left += s->pad_x;
        content_right -= s->pad_x;
    }
    if (extra_indent > 0) content_left += extra_indent;
    if (content_right < content_left + 32) content_right = content_left + 32;
    cur_x = content_left;
    cur_y += s->pad_y;
    line_active = 0;
    pending_space = 0;
    word_len = 0;
}

static void close_top_frame(void) {
    if (stack_n <= 0) return;
    frame_t fr = stack_frames[--stack_n];
    if (fr.block) {
        flush_word();
        if (cur_style.pre && pre_line_len > 0) emit_pre_line(0);
        flush_line();
        cur_y += fr.pad_y;
        if (fr.box_idx >= 0 && fr.box_idx < box_count) {
            int h = cur_y - fr.box_y;
            if (h < 4) h = 4;
            boxes[fr.box_idx].h = h;
        }
        if (fr.margin_bottom > pending_gap) pending_gap = fr.margin_bottom;
        content_left = fr.saved_left;
        content_right = fr.saved_right;
        cur_x = content_left;
        line_active = 0;
        pending_space = 0;
    }
    if (fr.is_list && list_depth > 0) list_depth--;
    cur_style = fr.saved_style;
}

/* ---------------- capture components (button/select) ---------------- */
static void capture_char(char c) {
    if (!cap.active) return;
    if (cap.kind == CAP_SELECT && !cap.option_take) return;
    if (is_space_c(c)) {
        if (cap.len == 0) return;
        if (cap.len > 0 && cap.buf[cap.len - 1] == ' ') return;
        c = ' ';
    }
    if (cap.len >= (int)sizeof(cap.buf) - 1) return;
    cap.buf[cap.len++] = c;
    cap.buf[cap.len] = 0;
}

static void begin_capture(int kind, const char *tag, const style_t *s) {
    cap.active = 1;
    cap.kind = kind;
    copy_str(cap.tag, (int)sizeof(cap.tag), tag);
    cap.buf[0] = 0;
    cap.len = 0;
    cap.link = s->link;
    cap.select_in_option = 0;
    cap.option_take = 0;
    cap.width = 0;
    cap.height = 0;
    cap.style = *s;
}

static void finish_capture(void) {
    if (!cap.active) return;
    int kind = cap.kind;
    style_t st = cap.style;
    int link = cap.link;
    char tagbuf[12];
    copy_str(tagbuf, (int)sizeof(tagbuf), cap.tag);
    char label[320];
    int len = cap.len;
    memcpy(label, cap.buf, (size_t)len);
    label[len] = 0;
    while (len > 0 && is_space_c(label[len - 1])) len--;
    label[len] = 0;
    cap.active = 0;

    if (stack_n > 0 && !strcmp(stack_frames[stack_n - 1].tag, tagbuf))
        close_top_frame();

    if (kind == CAP_BUTTON) {
        int w = len * 8 + 24;
        if (w < 56) w = 56;
        if (w > content_right - content_left) w = content_right - content_left;
        place_component((link >= 0 && link < link_count) ? IT_LINKBTN : IT_BUTTON,
                        label, len, &st, link, w, 26);
    } else if (kind == CAP_SELECT) {
        int w = cap.width > 0 ? cap.width : (len * 8 + 42);
        if (w < 120) w = 120;
        place_component(IT_SELECT, label, len, &st, -1, w, 26);
    }
}

/* ---------------- tables ---------------- */
static void finish_cell(void) {
    if (!table_cell_active) return;
    if (stack_n > 0) {
        frame_t fr = stack_frames[--stack_n];
        flush_word();
        if (cur_style.pre && pre_line_len > 0) emit_pre_line(0);
        flush_line();
        cur_y += fr.pad_y;
        int h = cur_y - fr.box_y;
        if (h < 24) h = 24;
        if (fr.box_idx >= 0 && fr.box_idx < box_count) boxes[fr.box_idx].h = h;
        if (h > table_row_h) table_row_h = h;
        content_left = fr.saved_left;
        content_right = fr.saved_right;
        cur_style = fr.saved_style;
        cur_x = content_left;
        line_active = 0;
        pending_space = 0;
    }
    table_cell_cursor = table_cell_x + table_cell_w;
    table_cell_active = 0;
    cur_y = table_row_y;
    cur_x = content_left;
}

static void finish_row(void) {
    if (table_cell_active) finish_cell();
    cur_y = table_row_y + table_row_h + 4;
    table_row_y = cur_y;
    table_row_h = 0;
    table_cell_cursor = table_x;
    table_in_row = 0;
    line_active = 0;
    pending_space = 0;
}

static void start_row(void) {
    if (!table_active) return;
    if (table_cell_active) finish_cell();
    if (table_in_row) {
        cur_y = table_row_y + table_row_h + 4;
        table_row_y = cur_y;
        table_row_h = 0;
        table_cell_cursor = table_x;
    } else {
        table_row_y = cur_y;
        table_row_h = 0;
        table_cell_cursor = table_x;
    }
    table_in_row = 1;
    line_active = 0;
    pending_space = 0;
}

static void open_table_cell(const char *tag, const attrs_t *a, int anchor_link) {
    if (!table_active) return;
    if (!table_in_row) start_row();
    finish_cell();
    style_t s = compute_style(tag, a, &cur_style, anchor_link);

    int cw = a->width > 0 ? a->width : 180;
    int remaining = table_x + table_w - table_cell_cursor;
    if (cw > remaining) cw = remaining;
    if (cw < 60) cw = 60;
    if (cw > table_w) cw = table_w;
    table_cell_x = table_cell_cursor;
    table_cell_w = cw;

    uint32_t fill = 0xFFFFFF;
    if (!strcmp(tag, "th")) fill = 0xE2E8F0;
    if (s.has_bg) fill = s.bg;
    uint32_t border = s.has_border ? s.border : COLOR_BORDER;
    int bi = add_box(table_cell_x, table_row_y, cw, 24, 1, fill, 1, border,
                     s.radius ? s.radius : 3, 0);

    frame_t *fr = push_frame(tag, &s, 1, 0, 0);
    if (!fr) return;
    fr->saved_left = table_x;
    fr->saved_right = table_x + table_w;
    fr->box_y = table_row_y;
    fr->box_idx = bi;
    fr->pad_x = 6;
    fr->pad_y = 4;
    fr->margin_bottom = 0;

    content_left = table_cell_x + 6;
    content_right = table_cell_x + cw - 6;
    if (content_right < content_left + 16) content_right = content_left + 16;
    cur_x = content_left;
    cur_y = table_row_y + 4;
    line_active = 0;
    pending_space = 0;
    table_cell_active = 1;
}

/* ---------------- generic tag open/close ---------------- */
static void handle_open_tag(const char *tag, const attrs_t *a, int *skip_subtree) {
    *skip_subtree = 0;
    if (layout_truncated) return;

    if (!strcmp(tag, "html") || !strcmp(tag, "head")) return;
    if (!strcmp(tag, "meta") || !strcmp(tag, "link") || !strcmp(tag, "base")) return;

    /* special elements handled by parser */
    if (!strcmp(tag, "style") || !strcmp(tag, "script") || !strcmp(tag, "noscript") ||
        !strcmp(tag, "title")) return;

    if (!strcmp(tag, "table")) {
        if (table_active) return;
        flush_word();
        flush_line();
        apply_pending_gap();
        table_active = 1;
        table_in_row = 0;
        table_cell_active = 0;
        table_x = content_left;
        table_y = cur_y;
        table_w = content_right - content_left;
        table_row_y = cur_y;
        table_row_h = 0;
        table_cell_cursor = table_x;
        line_active = 0;
        pending_space = 0;
        return;
    }
    if (!strcmp(tag, "tr")) {
        if (table_active) start_row();
        return;
    }
    if (!strcmp(tag, "td") || !strcmp(tag, "th")) {
        if (table_active) open_table_cell(tag, a, -2);
        return;
    }
    if (!strcmp(tag, "tbody") || !strcmp(tag, "thead") || !strcmp(tag, "tfoot") ||
        !strcmp(tag, "caption"))
        return;

    if (!strcmp(tag, "br")) {
        flush_word();
        if (cur_style.pre) { emit_pre_line(1); return; }
        if (!line_active) start_line();
        if (line_height < 8 * (line_scale > 1 ? line_scale : 1))
            line_height = 8 * (line_scale > 1 ? line_scale : 1);
        flush_line();
        return;
    }
    if (!strcmp(tag, "hr")) {
        style_t s = compute_style(tag, a, &cur_style, -2);
        flush_word();
        if (cur_style.pre && pre_line_len > 0) emit_pre_line(0);
        flush_line();
        if (pending_gap < 8) pending_gap = 8;
        apply_pending_gap();
        uint32_t c = s.has_border ? s.border : COLOR_BORDER;
        add_box(content_left, cur_y, content_right - content_left, 2, 1, c, 0, 0, 0, 0);
        cur_y += 2;
        pending_gap = 10;
        line_active = 0;
        return;
    }
    if (!strcmp(tag, "img")) {
        style_t s = compute_style(tag, a, &cur_style, -2);
        if (s.display_none) { *skip_subtree = 1; return; }
        flush_word();
        int w = a->width > 0 ? a->width : 180;
        int h = a->height > 0 ? a->height : 100;
        if (w < 32) w = 32;
        if (h < 24) h = 24;
        char buf[200];
        int len = 0;
        const char *label = a->alt[0] ? a->alt : (a->src[0] ? a->src : "image");
        while (label[len] && len < (int)sizeof(buf) - 1) { buf[len] = label[len]; len++; }
        buf[len] = 0;
        place_component(IT_IMAGE, buf, len, &s, s.link, w, h);
        return;
    }
    if (!strcmp(tag, "input")) {
        style_t s = compute_style(tag, a, &cur_style, -2);
        if (s.display_none) { *skip_subtree = 1; return; }
        flush_word();
        const char *ty = a->type[0] ? a->type : "text";
        if (!strcasecmp(ty, "hidden")) return;
        if (!strcasecmp(ty, "checkbox") || !strcasecmp(ty, "radio")) {
            int kind = !strcasecmp(ty, "radio") ? IT_RADIO : IT_CHECK;
            char chk[2] = { a->checked ? '1' : '0', 0 };
            place_component(kind, chk, 1, &s, -1, 16, 16);
        } else if (!strcasecmp(ty, "submit") || !strcasecmp(ty, "button") ||
                   !strcasecmp(ty, "reset")) {
            const char *label = a->value[0] ? a->value :
                                (!strcasecmp(ty, "reset") ? "Reset" : "Submit");
            int len = (int)strlen(label);
            int w = len * 8 + 24;
            if (w < 64) w = 64;
            place_component(s.link >= 0 ? IT_LINKBTN : IT_BUTTON, label, len, &s,
                            s.link, w, 26);
        } else {
            int cols = a->size > 0 ? a->size : 20;
            int w = cols * 8 + 18;
            if (w < 90) w = 90;
            if (w > 360) w = 360;
            const char *txt = a->value[0] ? a->value : a->placeholder;
            int len = (int)strlen(txt);
            place_component(IT_INPUT, txt, len, &s, -1, w, 26);
            if (!a->value[0] && len > 0) {
                item_t *it = &items[item_count - 1];
                it->flags |= IF_PLACEHOLDER;
            }
        }
        return;
    }
    if (!strcmp(tag, "textarea")) {
        style_t s = compute_style(tag, a, &cur_style, -2);
        if (s.display_none) { *skip_subtree = 1; return; }
        flush_word();
        int cols = a->cols > 0 ? a->cols : 40;
        int rows = a->rows > 0 ? a->rows : 4;
        int w = cols * 8 + 18;
        int h = rows * 14 + 12;
        if (w < 120) w = 120;
        if (w > 480) w = 480;
        if (h < 48) h = 48;
        if (h > 220) h = 220;
        place_component(IT_TEXTAREA, "", 0, &s, -1, w, h);
        return;
    }
    if (!strcmp(tag, "select")) {
        style_t s = compute_style(tag, a, &cur_style, -2);
        if (s.display_none) { *skip_subtree = 1; return; }
        flush_word();
        if (stack_n >= MAX_STACK) { layout_truncated = 1; return; }
        frame_t *fr = push_frame(tag, &s, 0, 0, 0);
        if (!fr) return;
        begin_capture(CAP_SELECT, tag, &s);
        cap.width = a->width;
        return;
    }
    if (!strcmp(tag, "button")) {
        style_t s = compute_style(tag, a, &cur_style, -2);
        if (s.display_none) { *skip_subtree = 1; return; }
        flush_word();
        if (stack_n >= MAX_STACK) { layout_truncated = 1; return; }
        frame_t *fr = push_frame(tag, &s, 0, 0, 0);
        if (!fr) return;
        begin_capture(CAP_BUTTON, tag, &s);
        return;
    }

    if (is_void_tag(tag)) return;

    if (!strcmp(tag, "td") || !strcmp(tag, "th") || !strcmp(tag, "tr") ||
        !strcmp(tag, "table")) return;

    /* auto-close a previous paragraph / list item if left open */
    if ((!strcmp(tag, "p") || !strcmp(tag, "li")) && stack_n > 0 &&
        !strcmp(stack_frames[stack_n - 1].tag, tag))
        close_top_frame();

    int anchor_link = -2;
    int link_idx = -1;
    if (!strcmp(tag, "a") && a->href[0]) {
        char resolved[URL_MAX];
        const char *base = current_url[0] ? current_url : "http://localhost/";
        if (resolve_url(base, a->href, resolved, (int)sizeof(resolved)) == 0) {
            if (link_count < MAX_LINKS) {
                copy_str(link_urls[link_count], URL_MAX, resolved);
                link_idx = link_count++;
                anchor_link = link_idx;
            }
        }
    }

    style_t s = compute_style(tag, a, &cur_style, anchor_link);
    if (s.display_none) { *skip_subtree = 1; return; }

    int block = is_block_tag(tag) || s.display_block;
    if (block) {
        if (!strcmp(tag, "body") && s.has_bg) page_bg_color = s.bg;
        int is_list = 0, list_ord = 0, extra_indent = 0;
        if (!strcmp(tag, "ul") || !strcmp(tag, "ol")) {
            is_list = 1;
            list_ord = !strcmp(tag, "ol");
            if (list_depth < 8) {
                list_ordered[list_depth] = list_ord;
                list_count[list_depth] = 0;
            }
            list_depth++;
            extra_indent = 16;
        } else if (!strcmp(tag, "dd")) {
            extra_indent = 16;
        } else if (!strcmp(tag, "li")) {
            if (list_depth > 0 && list_ordered[list_depth - 1]) {
                list_count[list_depth - 1]++;
            }
        }
        open_block_frame(tag, &s, !(!strcmp(tag, "body")), extra_indent, is_list, list_ord);
        if (layout_truncated) return;
        if (!strcmp(tag, "li")) {
            char marker[16];
            int ml = 0;
            if (list_depth > 0 && list_ordered[list_depth - 1]) {
                int n = list_count[list_depth - 1];
                if (n <= 0) n = 1;
                char tmp[12];
                int tn = 0;
                while (n > 0 && tn < 10) { tmp[tn++] = (char)('0' + n % 10); n /= 10; }
                while (tn > 0 && ml < 12) marker[ml++] = tmp[--tn];
                if (ml < 12) marker[ml++] = '.';
            } else {
                marker[ml++] = '*';
            }
            marker[ml] = 0;
            emit_word_ex(marker, ml, -1);
            pending_space = 1;
        }
    } else {
        if (s.has_bg) {
            s.inline_bg = s.bg;
            s.has_inline_bg = 1;
            s.has_bg = 0;
            s.has_border = 0;
            s.pad_x = s.pad_y = 0;
            s.margin_top = s.margin_bottom = 0;
        }
        push_frame(tag, &s, 0, 0, 0);
    }
}

static void handle_close_tag(const char *tag) {
    if (layout_truncated) return;
    if (cap.active) {
        if (!strcmp(tag, cap.tag)) {
            finish_capture();
            return;
        }
        if (cap.kind == CAP_SELECT && !strcmp(tag, "option")) {
            cap.option_take = 0;
            return;
        }
        return;
    }
    if (cur_style.pre && !strcmp(tag, "pre")) {
        flush_word();
        if (pre_line_len > 0) emit_pre_line(0);
        flush_line();
    } else if (cur_style.pre && pre_line_len > 0) {
        emit_pre_line(0);
    }

    if (!strcmp(tag, "td") || !strcmp(tag, "th")) {
        finish_cell();
        return;
    }
    if (!strcmp(tag, "tr")) {
        if (table_active) finish_row();
        return;
    }
    if (!strcmp(tag, "table")) {
        if (table_active) {
            if (table_cell_active) finish_cell();
            if (table_in_row) finish_row();
            table_active = 0;
            if (!table_row_y) table_row_y = cur_y;
            cur_y = table_row_y;
            if (pending_gap < 8) pending_gap = 8;
            cur_x = content_left;
            line_active = 0;
            pending_space = 0;
        }
        return;
    }
    /* find matching open frame (close any unclosed children above it) */
    for (int i = stack_n - 1; i >= 0; i--) {
        if (!strcmp(stack_frames[i].tag, tag)) {
            while (stack_n > i) close_top_frame();
            return;
        }
    }
}

/* ---------------- document parser ---------------- */
static int find_raw_close(int start, const char *tag, int *content_end) {
    int tlen = (int)strlen(tag);
    for (int i = start; i + 2 + tlen <= html_len; i++) {
        if (body_buf[i] != '<' || body_buf[i + 1] != '/') continue;
        if (!ci_equal_n(body_buf + i + 2, tag, tlen)) continue;
        int c = i + 2 + tlen;
        if (c < html_len && body_buf[c] != '>' && !is_space_c(body_buf[c])) continue;
        int e = c;
        while (e < html_len && body_buf[e] != '>') e++;
        *content_end = i;
        return e < html_len ? e + 1 : html_len;
    }
    *content_end = html_len;
    return html_len;
}

static int skip_element_tree(int start, const char *tag) {
    int depth = 1;
    int i = start;
    int tlen = (int)strlen(tag);
    while (i < html_len && depth > 0) {
        if (body_buf[i] != '<') { i++; continue; }
        if (i + 3 < html_len && body_buf[i + 1] == '!' && body_buf[i + 2] == '-' &&
            body_buf[i + 3] == '-') {
            int j = i + 4;
            while (j + 2 < html_len &&
                   !(body_buf[j] == '-' && body_buf[j + 1] == '-' && body_buf[j + 2] == '>'))
                j++;
            i = (j + 2 < html_len) ? j + 3 : html_len;
            continue;
        }
        int j = i + 1;
        int closing = 0;
        if (j < html_len && body_buf[j] == '/') { closing = 1; j++; }
        char t2[20];
        int tn = 0;
        while (j < html_len && tn < 19) {
            char c = body_buf[j];
            if (is_space_c(c) || c == '>' || c == '/') break;
            t2[tn++] = lower_ascii(c);
            j++;
        }
        t2[tn] = 0;
        int k = j;
        char quote = 0;
        while (k < html_len) {
            char c = body_buf[k];
            if (quote) { if (c == quote) quote = 0; }
            else if (c == '"' || c == '\'') quote = c;
            else if (c == '>') break;
            k++;
        }
        if (tn == tlen && !strcmp(t2, tag)) {
            if (closing) depth--;
            else if (body_buf[k > 0 ? k - 1 : 0] != '/') depth++;
        }
        i = k < html_len ? k + 1 : html_len;
    }
    return i;
}

static void trim_copy_plain(const char *src, int len, char *dst, int dstmax) {
    while (len > 0 && is_space_c(*src)) { src++; len--; }
    while (len > 0 && is_space_c(src[len - 1])) len--;
    int n = len < dstmax - 1 ? len : dstmax - 1;
    if (n < 0) n = 0;
    memcpy(dst, src, (size_t)n);
    dst[n] = 0;
}

static void layout_init(int width) {
    item_count = 0;
    box_count = 0;
    text_used = 0;
    link_count = 0;
    css_rule_count = 0;
    stack_n = 0;
    list_depth = 0;
    table_active = table_in_row = table_cell_active = 0;
    table_x = table_y = table_w = 0;
    table_row_y = table_row_h = table_cell_cursor = 0;
    cap.active = 0;
    cap.len = 0;
    cap.buf[0] = 0;
    word_len = 0;
    word_buf[0] = 0;
    pre_line_len = 0;
    pre_line[0] = 0;
    pending_space = 0;
    pending_gap = 0;
    line_active = 0;
    line_height = 0;
    line_item_start = 0;
    line_scale = 1;
    line_align = 0;
    layout_truncated = 0;
    layout_width = width;
    page_bg_color = COLOR_PAGE_BG;

    memset(&cur_style, 0, sizeof(cur_style));
    cur_style.fg = COLOR_TEXT;
    cur_style.scale = 1;
    cur_style.align = 0;
    cur_style.link = -1;
    cur_style.pre = 0;

    int margin = width >= 280 ? PAGE_MARGIN : 6;
    content_left = margin;
    content_right = width - margin;
    if (content_right < content_left + 48) content_right = content_left + 48;
    if (content_right > width - 2) content_right = width - 2;
    if (content_right < content_left + 32) content_right = content_left + 32;
    { char dbg[128]; ksnprintf(dbg,sizeof(dbg),"[DBG layout_init width=%d left=%d right=%d]\n",width,content_left,content_right); serial_puts(dbg); }
    cur_x = content_left;
    cur_y = margin;
    html_ptr = body_buf;
    html_len = (int)strlen(body_buf);
}

static void layout_finish(int width, int margin) {
    flush_word();
    if (cur_style.pre && pre_line_len > 0) emit_pre_line(0);
    if (table_active) {
        if (table_cell_active) finish_cell();
        if (table_in_row) finish_row();
        table_active = 0;
    }
    while (stack_n > 0) close_top_frame();
    flush_line();
    if (pending_gap > 0) {
        cur_y += pending_gap;
        pending_gap = 0;
    }
    pre_line_len = 0;
    page_height = cur_y + margin;
    if (page_height < 1) page_height = 1;
    layout_width = width;
    layout_done = 1;
    if (scroll_y < 0) scroll_y = 0;
    int max_scroll = page_height > view_h ? page_height - view_h : 0;
    if (scroll_y > max_scroll) scroll_y = max_scroll;
}

static void layout_html(int width) {
    layout_init(width);
    int margin = width >= 280 ? PAGE_MARGIN : 6;
    int i = 0;
    while (i < html_len && !layout_truncated) {
        char c = body_buf[i];
        if (cap.active) {
            if (c == '<') {
                if (i + 3 < html_len && body_buf[i + 1] == '!' && body_buf[i + 2] == '-' &&
                    body_buf[i + 3] == '-') {
                    int j = i + 4;
                    while (j + 2 < html_len &&
                           !(body_buf[j] == '-' && body_buf[j + 1] == '-' && body_buf[j + 2] == '>'))
                        j++;
                    i = (j + 2 < html_len) ? j + 3 : html_len;
                    continue;
                }
                int closing = (i + 1 < html_len && body_buf[i + 1] == '/');
                int k = i + 1 + closing;
                char tag[20];
                int tn = 0;
                while (k < html_len && tn < 19) {
                    char tc = body_buf[k];
                    if (is_space_c(tc) || tc == '>' || tc == '/') break;
                    tag[tn++] = lower_ascii(tc);
                    k++;
                }
                tag[tn] = 0;
                int j = k;
                char quote = 0;
                while (j < html_len) {
                    char tc = body_buf[j];
                    if (quote) { if (tc == quote) quote = 0; }
                    else if (tc == '"' || tc == '\'') quote = tc;
                    else if (tc == '>') break;
                    j++;
                }
                if (closing) {
                    handle_close_tag(tag);
                } else if (!strcmp(tag, "option") && cap.kind == CAP_SELECT) {
                    attrs_t a;
                    parse_attrs(body_buf + i, body_buf + j, &a);
                    cap.option_take = 1;
                    if (a.selected) {
                        cap.len = 0;
                        cap.buf[0] = 0;
                    }
                }
                i = j < html_len ? j + 1 : html_len;
                continue;
            }
            if (c == '&') {
                char ent[8];
                int consumed = decode_entity(body_buf + i, ent, (int)sizeof(ent));
                if (consumed > 0) {
                    for (int q = 0; ent[q]; q++) capture_char(ent[q]);
                    i += consumed;
                    continue;
                }
            }
            if (c != '\r') capture_char(c);
            i++;
            continue;
        }

        if (c == '<') {
            if (i + 3 < html_len && body_buf[i + 1] == '!' && body_buf[i + 2] == '-' &&
                body_buf[i + 3] == '-') {
                int j = i + 4;
                while (j + 2 < html_len &&
                       !(body_buf[j] == '-' && body_buf[j + 1] == '-' && body_buf[j + 2] == '>'))
                    j++;
                i = (j + 2 < html_len) ? j + 3 : html_len;
                continue;
            }
            if (i + 1 < html_len && (body_buf[i + 1] == '!' || body_buf[i + 1] == '?')) {
                int j = i + 2;
                while (j < html_len && body_buf[j] != '>') j++;
                i = j < html_len ? j + 1 : html_len;
                continue;
            }
            int closing = (i + 1 < html_len && body_buf[i + 1] == '/');
            int k = i + 1 + closing;
            char tag[20];
            int tn = 0;
            while (k < html_len && tn < 19) {
                char tc = body_buf[k];
                if (is_space_c(tc) || tc == '>' || tc == '/') break;
                if (tc == '<') { tn = 0; break; }
                tag[tn++] = lower_ascii(tc);
                k++;
            }
            tag[tn] = 0;
            int j = k;
            char quote = 0;
            while (j < html_len) {
                char tc = body_buf[j];
                if (quote) { if (tc == quote) quote = 0; }
                else if (tc == '"' || tc == '\'') quote = tc;
                else if (tc == '>') break;
                j++;
            }
            if (tn == 0) {
                i = j < html_len ? j + 1 : html_len;
                continue;
            }
            if (closing) {
                if (cur_style.pre && pre_line_len > 0) emit_pre_line(0);
                handle_close_tag(tag);
                i = j < html_len ? j + 1 : html_len;
                continue;
            }

            if (!strcmp(tag, "style")) {
                int ce = html_len;
                int after = find_raw_close(j + 1, "style", &ce);
                parse_css_block(body_buf + j + 1, ce - (j + 1));
                i = after;
                continue;
            }
            if (!strcmp(tag, "title")) {
                int ce = html_len;
                int after = find_raw_close(j + 1, "title", &ce);
                if (!page_title[0]) {
                    char raw[256];
                    int rl = ce - (j + 1);
                    if (rl < 0) rl = 0;
                    if (rl > (int)sizeof(raw) - 1) rl = (int)sizeof(raw) - 1;
                    memcpy(raw, body_buf + j + 1, (size_t)rl);
                    raw[rl] = 0;
                    char dec[256];
                    html_unescape(raw, dec, (int)sizeof(dec));
                    trim_copy_plain(dec, (int)strlen(dec), page_title, (int)sizeof(page_title));
                }
                i = after;
                continue;
            }
            if (!strcmp(tag, "script") || !strcmp(tag, "noscript") || !strcmp(tag, "template")) {
                int ce = html_len;
                int after = find_raw_close(j + 1, tag, &ce);
                i = after;
                continue;
            }
            if (!strcmp(tag, "textarea")) {
                int ce = html_len;
                int after = find_raw_close(j + 1, "textarea", &ce);
                attrs_t a;
                parse_attrs(body_buf + i, body_buf + j, &a);
                style_t s = compute_style("textarea", &a, &cur_style, -2);
                if (!s.display_none) {
                    flush_word();
                    char tb[1024];
                    int tl = ce - (j + 1);
                    if (tl < 0) tl = 0;
                    if (tl > (int)sizeof(tb) - 1) tl = (int)sizeof(tb) - 1;
                    char raw[1024];
                    memcpy(raw, body_buf + j + 1, (size_t)tl);
                    raw[tl] = 0;
                    html_unescape(raw, tb, (int)sizeof(tb));
                    if (tb[0] == '\n') memmove(tb, tb + 1, strlen(tb));
                    if (tb[0] == '\r' && tb[1] == '\n') memmove(tb, tb + 2, strlen(tb + 2) + 1);
                    int cols = a.cols > 0 ? a.cols : 40;
                    int rows = a.rows > 0 ? a.rows : 4;
                    int w = cols * 8 + 18, h = rows * 14 + 12;
                    if (w < 120) w = 120;
                    if (w > 480) w = 480;
                    if (h < 48) h = 48;
                    if (h > 220) h = 220;
                    place_component(IT_TEXTAREA, tb, (int)strlen(tb), &s, -1, w, h);
                }
                i = after;
                continue;
            }
            if (!strcmp(tag, "option")) {
                i = j < html_len ? j + 1 : html_len;
                continue;
            }
            if (cur_style.pre && pre_line_len > 0) emit_pre_line(0);
            attrs_t a;
            parse_attrs(body_buf + i, body_buf + j, &a);
            int skip = 0;
            handle_open_tag(tag, &a, &skip);
            if (skip && !is_void_tag(tag)) {
                i = skip_element_tree(j < html_len ? j + 1 : html_len, tag);
                continue;
            }
            i = j < html_len ? j + 1 : html_len;
            continue;
        }

        if (c == '&') {
            char ent[8];
            int consumed = decode_entity(body_buf + i, ent, (int)sizeof(ent));
            if (consumed > 0) {
                for (int q = 0; ent[q]; q++) text_char(ent[q]);
                i += consumed;
                continue;
            }
        }
        if (c == '\r') { i++; continue; }
        text_char(c);
        i++;
    }
    layout_finish(width, margin);
}

static void layout_plain(int width) {
    layout_init(width);
    int margin = width >= 280 ? PAGE_MARGIN : 6;
    cur_style.pre = 1;
    cur_style.fg = COLOR_TEXT;
    cur_style.bg = 0;
    cur_style.has_bg = 0;
    cur_style.has_border = 0;
    cur_style.scale = 1;
    pre_line_len = 0;
    for (int i = 0; i < html_len && !layout_truncated; i++) {
        char c = body_buf[i];
        if (c == '\r') continue;
        if (c == '\t') {
            for (int k = 0; k < 4 && pre_line_len < (int)sizeof(pre_line) - 1; k++)
                pre_line[pre_line_len++] = ' ';
        } else if (c == '\n') {
            emit_pre_line(1);
        } else {
            if (pre_line_len < (int)sizeof(pre_line) - 1) pre_line[pre_line_len++] = c;
        }
    }
    emit_pre_line(0);
    layout_finish(width, margin);
}

static void layout_page(int width) {
    { char dbg[128]; ksnprintf(dbg,sizeof(dbg),"\n[DBG layout_page width=%d view_w=%d view_h=%d]\n",width,view_w,view_h); serial_puts(dbg); }
    if (width < 80) width = 80;
    if (page_plain) layout_plain(width);
    else layout_html(width);
}

/* ---------------- welcome / error pages, navigation ---------------- */
static const char welcome_html[] =
    "<!doctype html><html><head><title>AnnetteOS Browser</title><style>\n"
    "body { background: #f8fafc; color: #0f172a; }\n"
    ".hero { background: #1d4ed8; color: #ffffff; padding: 18px; border-radius: 10px; margin-bottom: 14px; }\n"
    ".card { background: #ffffff; border: 1px solid #cbd5e1; border-radius: 8px; padding: 16px; margin: 12px 0; }\n"
    ".muted { color: #64748b; }\n"
    ".btn { background: #16a34a; color: #ffffff; border-radius: 6px; padding: 6px 10px; }\n"
    "h1 { margin: 0; } h2 { margin-bottom: 6px; }\n"
    "</style></head><body>\n"
    "<div class=\"hero\"><h1>AnnetteOS Browser</h1>"
    "<p>A visual HTML component renderer built into the AnnetteOS desktop.</p></div>\n"
    "<div class=\"card\"><h2>Try it</h2>"
    "<p>Type an <b>http://</b> address in the bar above, or click one of these links:</p>"
    "<p><a class=\"btn\" href=\"http://example.com/\">Open example.com</a> "
    "<a href=\"http://10.0.2.2:8080/\">Local test server</a></p></div>\n"
    "<div class=\"card\"><h2>Rendered components</h2>\n"
    "<ul><li><b>Headings</b>, paragraphs, <i>italics</i>, <u>underlines</u> and <code>inline code</code></li>"
    "<li>Links, buttons, inputs, selects and tables</li>"
    "<li>CSS colors, borders, padding, margins and rounded corners</li></ul>\n"
    "<table><tr><th>Feature</th><th>Status</th></tr>"
    "<tr><td>HTML layout</td><td>Yes</td></tr>"
    "<tr><td>CSS subset</td><td>Yes</td></tr>"
    "<tr><td>JavaScript / HTTPS</td><td>Not yet</td></tr></table></div>\n"
    "<div class=\"card\"><h2>Form components</h2>"
    "<form action=\"#\"><p><label>Name: <input type=\"text\" placeholder=\"Your name\" size=\"20\"></label></p>"
    "<p><label><input type=\"checkbox\" checked> Remember this page</label> "
    "<label><input type=\"radio\" checked> Radio option</label></p>"
    "<p><select><option class=\"x\">Option one</option><option>Option two</option></select> "
    "<button>Sample button</button> <input type=\"submit\" value=\"Submit\"> "
    "<input type=\"reset\" value=\"Reset\"></p></form>"
    "<p class=\"muted\">Plain HTTP only. No TLS, JavaScript, or external image codecs. "
    "Scroll with arrow keys / Page Up / Page Down; Ctrl+L focuses the address bar.</p></div>\n"
    "</body></html>";

static void html_escape(const char *in, char *out, int max) {
    int o = 0;
    if (max <= 0) return;
    for (; in && *in && o + 1 < max; in++) {
        char c = *in;
        const char *rep = 0;
        if (c == '&') rep = "&amp;";
        else if (c == '<') rep = "&lt;";
        else if (c == '>') rep = "&gt;";
        else if (c == '"') rep = "&quot;";
        if (rep) {
            for (int k = 0; rep[k] && o + 1 < max; k++) out[o++] = rep[k];
        } else {
            out[o++] = c;
        }
    }
    out[o] = 0;
}

static void show_welcome(void) {
    copy_str(body_buf, BODY_MAX, welcome_html);
    page_plain = 0;
    page_truncated = 0;
    copy_str(page_title, (int)sizeof(page_title), "AnnetteOS Browser");
    current_url[0] = 0;
    input_url[0] = 0;
    status_msg[0] = 0;
    status_is_error = 0;
    scroll_y = 0;
    layout_page(view_w > 80 ? view_w : 700);
    gui_mark_dirty();
}

static void show_error_page(const char *msg, const char *attempted) {
    char e1[256], e2[256];
    html_escape(msg ? msg : "Unknown error", e1, (int)sizeof(e1));
    html_escape(attempted ? attempted : "", e2, (int)sizeof(e2));
    ksnprintf(body_buf, BODY_MAX,
              "<html><body><div style=\"background:#fee2e2;border:1px solid #ef4444;"
              "border-radius:8px;padding:16px;margin:8px 0\">"
              "<h2>Problem loading page</h2><p>%s</p>"
              "<p style=\"color:#64748b\">%s</p></div>"
              "<p class=\"muted\">Check the address, DNS/network settings, or try again. "
              "Plain http:// URLs are supported.</p></body></html>",
              e1, e2);
    page_plain = 0;
    page_truncated = 0;
    copy_str(page_title, (int)sizeof(page_title), "Error");
    if (attempted && attempted[0]) {
        copy_str(current_url, (int)sizeof(current_url), attempted);
        copy_str(input_url, (int)sizeof(input_url), attempted);
    } else {
        current_url[0] = 0;
        input_url[0] = 0;
    }
    copy_str(status_msg, (int)sizeof(status_msg), msg ? msg : "Unknown error");
    status_is_error = 1;
    scroll_y = 0;
    layout_page(view_w > 80 ? view_w : 700);
    gui_mark_dirty();
}

static void clamp_scroll(void) {
    if (scroll_y < 0) scroll_y = 0;
    int max_scroll = page_height > view_h ? page_height - view_h : 0;
    if (scroll_y > max_scroll) scroll_y = max_scroll;
}

static int load_url(const char *input, int record) {
    if (!input || !input[0]) {
        show_welcome();
        return 0;
    }
    char attempt[URL_MAX];
    int have_attempt = normalize_user_url(input, current_url, attempt, (int)sizeof(attempt)) == 0;
    char err[200];
    err[0] = 0;
    int blen = 0, trunc = 0, plain = 0;
    char final[URL_MAX];
    final[0] = 0;

    loading = 1;
    status_is_error = 0;
    copy_str(status_msg, (int)sizeof(status_msg), "Loading...");
    gui_mark_dirty();

    int rc = fetch_url(have_attempt ? attempt : input, current_url, final,
                       (int)sizeof(final), &blen, &trunc, &plain, err, (int)sizeof(err));
    loading = 0;
    if (rc != 0) {
        show_error_page(err[0] ? err : "Could not load page",
                        have_attempt ? attempt : input);
        return -1;
    }

    copy_str(page_title, (int)sizeof(page_title), "");
    copy_str(fetch_final_url, (int)sizeof(fetch_final_url), final);
    copy_str(current_url, (int)sizeof(current_url), final);
    copy_str(input_url, (int)sizeof(input_url), final);
    page_plain = plain;
    page_truncated = trunc;
    status_msg[0] = 0;
    status_is_error = 0;

    if (record) {
        if (history_pos + 1 < history_count) history_count = history_pos + 1;
        if (history_count < HISTORY_MAX) {
            copy_str(history[history_count], URL_MAX, final);
            history_pos = history_count;
            history_count++;
        } else {
            for (int i = 1; i < HISTORY_MAX; i++)
                copy_str(history[i - 1], URL_MAX, history[i]);
            copy_str(history[HISTORY_MAX - 1], URL_MAX, final);
            history_count = HISTORY_MAX;
            history_pos = HISTORY_MAX - 1;
        }
    }
    scroll_y = 0;
    layout_page(view_w > 80 ? view_w : 700);
    gui_mark_dirty();
    return 0;
}

static void navigate_history(int delta) {
    int target = history_pos + delta;
    if (target < 0 || target >= history_count) return;
    char url[URL_MAX];
    copy_str(url, (int)sizeof(url), history[target]);
    address_focus = 0;
    address_select = 0;
    if (load_url(url, 0) == 0) {
        history_pos = target;
        copy_str(history[target], URL_MAX, current_url);
    }
}

static void reload_page(void) {
    if (!current_url[0]) return;
    char url[URL_MAX];
    copy_str(url, (int)sizeof(url), current_url);
    if (load_url(url, 0) == 0 && history_pos >= 0 && history_pos < history_count)
        copy_str(history[history_pos], URL_MAX, current_url);
}

/* ---------------- rendering ---------------- */
typedef struct {
    int x, y, w, h;
} rect_t;

static int rect_intersect(rect_t *out, int x, int y, int w, int h, rect_t c) {
    int x1 = x > c.x ? x : c.x;
    int y1 = y > c.y ? y : c.y;
    int x2 = x + w < c.x + c.w ? x + w : c.x + c.w;
    int y2 = y + h < c.y + c.h ? y + h : c.y + c.h;
    if (x2 <= x1 || y2 <= y1) return 0;
    out->x = x1; out->y = y1; out->w = x2 - x1; out->h = y2 - y1;
    return 1;
}

static void fill_clip(int x, int y, int w, int h, uint32_t col, rect_t clip) {
    rect_t r;
    if (!rect_intersect(&r, x, y, w, h, clip)) return;
    fb_fill_rect(r.x, r.y, r.w, r.h, col);
}

static void fill_round_clip(int x, int y, int w, int h, int r, uint32_t col, rect_t clip) {
    if (w <= 0 || h <= 0) return;
    if (r <= 0) { fill_clip(x, y, w, h, col, clip); return; }
    int rr = r;
    if (rr > w / 2) rr = w / 2;
    if (rr > h / 2) rr = h / 2;
    for (int row = 0; row < h; row++) {
        int inset = 0;
        if (row < rr) inset = rr - 1 - row;
        else if (row >= h - rr) inset = row - (h - rr);
        if (inset < 0) inset = 0;
        fill_clip(x + inset, y + row, w - 2 * inset, 1, col, clip);
    }
}

static void stroke_round_clip(int x, int y, int w, int h, int r, uint32_t col, rect_t clip) {
    if (w <= 0 || h <= 0) return;
    if (r <= 0) {
        fill_clip(x, y, w, 1, col, clip);
        fill_clip(x, y + h - 1, w, 1, col, clip);
        fill_clip(x, y, 1, h, col, clip);
        fill_clip(x + w - 1, y, 1, h, col, clip);
        return;
    }
    int rr = r;
    if (rr > w / 2) rr = w / 2;
    if (rr > h / 2) rr = h / 2;
    fill_clip(x + rr, y, w - 2 * rr, 1, col, clip);
    fill_clip(x + rr, y + h - 1, w - 2 * rr, 1, col, clip);
    fill_clip(x, y + rr, 1, h - 2 * rr, col, clip);
    fill_clip(x + w - 1, y + rr, 1, h - 2 * rr, col, clip);
    for (int i = 0; i < rr; i++) {
        fill_clip(x + rr - 1 - i, y + i, 1, 1, col, clip);
        fill_clip(x + w - rr + i, y + i, 1, 1, col, clip);
        fill_clip(x + rr - 1 - i, y + h - 1 - i, 1, 1, col, clip);
        fill_clip(x + w - rr + i, y + h - 1 - i, 1, 1, col, clip);
    }
}

static void draw_glyph_clip(int x, int y, char ch, uint32_t fg, int scale, int bold,
                            int italic, rect_t clip) {
    int idx = (unsigned char)ch & 0x7F;
    int gw = 8 * scale, gh = 8 * scale;
    if (y + gh <= clip.y || y >= clip.y + clip.h) return;
    if (x + gw + 1 <= clip.x || x >= clip.x + clip.w) return;
    for (int row = 0; row < 8; row++) {
        uint8_t bits = font8x8_basic[idx][row];
        if (!bits) continue;
        for (int col = 0; col < 8; col++) {
            if (!(bits & (1u << col))) continue;
            int px = x + col * scale + (italic ? ((7 - row) * scale) / 3 : 0);
            int py = y + row * scale;
            int x1 = px < clip.x ? clip.x : px;
            int y1 = py < clip.y ? clip.y : py;
            int x2 = px + scale > clip.x + clip.w ? clip.x + clip.w : px + scale;
            int y2 = py + scale > clip.y + clip.h ? clip.y + clip.h : py + scale;
            if (x2 > x1 && y2 > y1) fb_fill_rect(x1, y1, x2 - x1, y2 - y1, fg);
            if (bold) {
                int bx = px + 1;
                x1 = bx < clip.x ? clip.x : bx;
                x2 = bx + scale > clip.x + clip.w ? clip.x + clip.w : bx + scale;
                if (x2 > x1 && y2 > y1) fb_fill_rect(x1, y1, x2 - x1, y2 - y1, fg);
            }
        }
    }
}

static void draw_text_slice(int x, int y, int off, int len, uint32_t fg, int scale,
                            uint8_t flags, rect_t clip) {
    int cw = 8 * scale;
    int cx = x;
    for (int i = 0; i < len; i++) {
        char ch = text_pool[off + i];
        if (ch == '\n') { cx = x; y += 8 * scale + 3; continue; }
        if (ch == ' ') { cx += cw; continue; }
        if (cx + cw <= clip.x) { cx += cw; continue; }
        if (cx >= clip.x + clip.w) break;
        if (y + 8 * scale <= clip.y) { cx += cw; continue; }
        if (y >= clip.y + clip.h) break;
        draw_glyph_clip(cx, y, ch, fg, scale, (flags & IF_BOLD) ? 1 : 0,
                        (flags & IF_ITALIC) ? 1 : 0, clip);
        cx += cw;
    }
}

static void draw_cstr_clip(int x, int y, const char *s, uint32_t fg, int scale,
                           uint8_t flags, rect_t clip) {
    int cw = 8 * scale;
    int cx = x;
    for (; *s; s++) {
        char ch = *s;
        if (ch == '\n') { cx = x; y += 8 * scale + 3; continue; }
        if (ch == ' ') { cx += cw; continue; }
        if (cx + cw <= clip.x) { cx += cw; continue; }
        if (cx >= clip.x + clip.w) break;
        if (y + 8 * scale <= clip.y) { cx += cw; continue; }
        if (y >= clip.y + clip.h) break;
        draw_glyph_clip(cx, y, ch, fg, scale, (flags & IF_BOLD) ? 1 : 0,
                        (flags & IF_ITALIC) ? 1 : 0, clip);
        cx += cw;
    }
}

static int br_point_in(int px, int py, int x, int y, int w, int h) {
    return px >= x && px < x + w && py >= y && py < y + h;
}

static void draw_box_viewport(const box_t *b, int px, int py, int pw, int ph) {
    int sx = px + b->x;
    int sy = py + b->y - scroll_y;
    rect_t clip = { px, py, pw, ph };
    if (sx + b->w <= px || sx >= px + pw || sy + b->h <= py || sy >= py + ph) return;
    if (b->shadow) fill_round_clip(sx + 3, sy + 3, b->w, b->h, b->radius, 0xDDE5EF, clip);
    if (b->has_fill)
        fill_round_clip(sx, sy, b->w, b->h, b->radius, b->fill, clip);
    if (b->has_border)
        stroke_round_clip(sx, sy, b->w, b->h, b->radius, b->border, clip);
}

static void draw_item_viewport(const item_t *it, int px, int py, int pw, int ph) {
    int sx = px + it->x;
    int sy = py + it->y - scroll_y;
    rect_t vp = { px, py, pw, ph };
    if (sx + it->w <= px || sx >= px + pw || sy + it->h + 3 <= py || sy >= py + ph) return;

    if (it->kind == IT_TEXT) {
        if (it->bg != BG_NONE)
            fill_round_clip(sx, sy, it->w, it->h, it->radius, it->bg, vp);
        int scale = it->scale > 1 ? 2 : 1;
        draw_text_slice(sx, sy, it->text_off, it->text_len, it->fg, scale, it->flags, vp);
        if (it->flags & IF_UNDERLINE)
            fill_clip(sx, sy + 8 * scale + 1, it->w, 1, it->fg, vp);
        return;
    }

    if (it->kind == IT_BUTTON || it->kind == IT_LINKBTN) {
        fill_round_clip(sx, sy, it->w, it->h, it->radius, it->bg, vp);
        stroke_round_clip(sx, sy, it->w, it->h, it->radius, it->border, vp);
        rect_t inner;
        rect_t itemr = { sx + 2, sy + 2, it->w - 4, it->h - 4 };
        if (!rect_intersect(&inner, itemr.x, itemr.y, itemr.w, itemr.h, vp)) return;
        int tw = it->text_len * 8;
        int tx = sx + (it->w - tw) / 2;
        int ty = sy + (it->h - 8) / 2;
        draw_text_slice(tx, ty, it->text_off, it->text_len, it->fg, 1, it->flags, inner);
        return;
    }

    if (it->kind == IT_INPUT) {
        fill_round_clip(sx, sy, it->w, it->h, it->radius, it->bg, vp);
        stroke_round_clip(sx, sy, it->w, it->h, it->radius, it->border, vp);
        rect_t inner;
        if (!rect_intersect(&inner, sx + 5, sy + 3, it->w - 10, it->h - 6, vp)) return;
        uint32_t fg = (it->flags & IF_PLACEHOLDER) ? COLOR_MUTED : it->fg;
        draw_text_slice(sx + 6, sy + (it->h - 8) / 2, it->text_off, it->text_len,
                        fg, 1, it->flags & ~IF_PLACEHOLDER, inner);
        return;
    }

    if (it->kind == IT_SELECT) {
        fill_round_clip(sx, sy, it->w, it->h, it->radius, it->bg, vp);
        stroke_round_clip(sx, sy, it->w, it->h, it->radius, it->border, vp);
        rect_t inner;
        if (!rect_intersect(&inner, sx + 4, sy + 3, it->w - 26, it->h - 6, vp)) return;
        if (it->text_len > 0)
            draw_text_slice(sx + 8, sy + (it->h - 8) / 2, it->text_off, it->text_len,
                            it->fg, 1, 0, inner);
        else
            draw_cstr_clip(sx + 8, sy + (it->h - 8) / 2, "Select...", COLOR_MUTED, 1, 0, inner);
        draw_cstr_clip(sx + it->w - 16, sy + (it->h - 8) / 2, "v", COLOR_MUTED, 1, 0, vp);
        return;
    }

    if (it->kind == IT_TEXTAREA) {
        fill_round_clip(sx, sy, it->w, it->h, it->radius, it->bg, vp);
        stroke_round_clip(sx, sy, it->w, it->h, it->radius, it->border, vp);
        rect_t inner;
        if (!rect_intersect(&inner, sx + 5, sy + 4, it->w - 10, it->h - 8, vp)) return;
        int off = it->text_off, len = it->text_len;
        int line_start = 0;
        int ly = sy + 6;
        for (int i = 0; i <= len; i++) {
            if (i == len || text_pool[off + i] == '\n') {
                if (ly >= sy + it->h - 12) break;
                draw_text_slice(sx + 6, ly, off + line_start, i - line_start, it->fg, 1, 0, inner);
                ly += 14;
                line_start = i + 1;
            }
        }
        return;
    }

    if (it->kind == IT_IMAGE) {
        fill_round_clip(sx, sy, it->w, it->h, it->radius, it->bg, vp);
        stroke_round_clip(sx, sy, it->w, it->h, it->radius, it->border, vp);
        rect_t inner;
        if (!rect_intersect(&inner, sx + 4, sy + 4, it->w - 8, it->h - 8, vp)) return;
        if (it->w >= 60 && it->h >= 34) {
            int iw = it->w - 20;
            if (iw > 48) iw = 48;
            int ix = sx + (it->w - iw) / 2;
            int iy = sy + 12;
            int ih = iw * 2 / 3;
            if (iy + ih > sy + it->h - 16) ih = sy + it->h - 16 - iy;
            if (ih > 6) {
                fill_round_clip(ix, iy, iw, ih, 2, 0xE2E8F0, inner);
                stroke_round_clip(ix, iy, iw, ih, 2, 0x94A3B8, inner);
                fill_clip(ix + 5, iy + ih / 2, 5, 5, 0xF59E0B, inner);
                fill_clip(ix + iw / 2 - 6, iy + 4, 8, 8, 0x60A5FA, inner);
            }
        }
        int tw = it->text_len * 8;
        int tx = sx + (it->w - tw) / 2;
        if (tx < sx + 4) tx = sx + 4;
        draw_text_slice(tx, sy + it->h - 16, it->text_off, it->text_len, COLOR_MUTED, 1, 0, inner);
        return;
    }

    if (it->kind == IT_CHECK || it->kind == IT_RADIO) {
        fill_round_clip(sx, sy, it->w, it->h, it->radius, it->bg, vp);
        stroke_round_clip(sx, sy, it->w, it->h, it->radius, it->border, vp);
        int checked = (it->text_len > 0 && text_pool[it->text_off] == '1');
        if (checked) {
            if (it->kind == IT_RADIO) {
                fill_round_clip(sx + 4, sy + 4, it->w - 8, it->h - 8, 4, 0x2563EB, vp);
            } else {
                draw_cstr_clip(sx + 4, sy + 4, "x", 0x2563EB, 1, IF_BOLD, vp);
            }
        }
        return;
    }
}

static void scrollbar_metrics(int client_h, int *thumb_y, int *thumb_h) {
    int track_y = TOOLBAR_H;
    int track_h = client_h - TOOLBAR_H - STATUSBAR_H;
    if (track_h < 1) track_h = 1;
    if (page_height <= view_h || page_height <= 0) {
        *thumb_y = track_y;
        *thumb_h = track_h;
        return;
    }
    int th = track_h * view_h / page_height;
    if (th < 28) th = 28;
    if (th > track_h) th = track_h;
    int maxs = page_height - view_h;
    int ty = track_y;
    if (maxs > 0) ty += scroll_y * (track_h - th) / maxs;
    *thumb_y = ty;
    *thumb_h = th;
}

static void draw_chrome_button(int x, int y, int w, int h, const char *label,
                               int enabled, rect_t clip) {
    uint32_t bg = enabled ? 0xFFFFFF : 0xE8EEF5;
    uint32_t bd = enabled ? 0x94A3B8 : 0xCBD5E1;
    uint32_t fg = enabled ? COLOR_CHROME_FG : 0x94A3B8;
    fill_round_clip(x, y, w, h, 4, bg, clip);
    stroke_round_clip(x, y, w, h, 4, bd, clip);
    int tw = (int)strlen(label) * 8;
    rect_t inner;
    if (rect_intersect(&inner, x + 2, y + 2, w - 4, h - 4, clip))
        draw_cstr_clip(x + (w - tw) / 2, y + (h - 8) / 2, label, fg, 1, 0, inner);
}

void browser_draw(int x, int y, int w, int h) {
    if (!browser_initialized) return;
    int new_vw = w - SCROLLBAR_W;
    int new_vh = h - TOOLBAR_H - STATUSBAR_H;
    { char dbg[128]; ksnprintf(dbg,sizeof(dbg),"[DBG draw w=%d h=%d newvw=%d lw=%d]\n",w,h,new_vw,layout_width); serial_puts(dbg); }
    if (new_vw < 80) new_vw = 80;
    if (new_vh < 40) new_vh = 40;
    if (new_vw != view_w || new_vh != view_h) {
        view_w = new_vw;
        view_h = new_vh;
        if (layout_done && layout_width != view_w) layout_page(view_w);
    } else if (!view_w) {
        view_w = new_vw;
        view_h = new_vh;
    }
    if (view_w + SCROLLBAR_W > w) view_w = w - SCROLLBAR_W;
    if (view_h + TOOLBAR_H + STATUSBAR_H > h) view_h = h - TOOLBAR_H - STATUSBAR_H;

    rect_t client = { x, y, w, h };
    rect_t toolbar = { x, y, w, TOOLBAR_H };
    fb_fill_rect(x, y, w, TOOLBAR_H, 0xEEF2F7);
    fill_clip(x, y + TOOLBAR_H - 1, w, 1, COLOR_BORDER, client);

    int btn = 26, gap = 4;
    int back_x = x + 6;
    int fwd_x = back_x + btn + gap;
    int rel_x = fwd_x + btn + gap;
    int addr_x = rel_x + btn + gap + 4;
    int go_w = 46;
    int go_x = x + w - go_w - 6;
    int addr_w = go_x - addr_x - 6;
    if (addr_w < 60) addr_w = 60;
    draw_chrome_button(back_x, y + 6, btn, 26, "<", history_pos > 0, toolbar);
    draw_chrome_button(fwd_x, y + 6, btn, 26, ">", history_pos + 1 < history_count, toolbar);
    draw_chrome_button(rel_x, y + 6, btn, 26, "R", current_url[0] != 0, toolbar);
    draw_chrome_button(go_x, y + 6, go_w, 26, "Go", 1, toolbar);

    uint32_t abg = address_select ? 0xDBEAFE : 0xFFFFFF;
    uint32_t abd = address_focus ? 0x2563EB : 0x94A3B8;
    fill_round_clip(addr_x, y + 6, addr_w, 26, 4, abg, client);
    stroke_round_clip(addr_x, y + 6, addr_w, 26, 4, abd, client);
    rect_t aclip;
    if (rect_intersect(&aclip, addr_x + 5, y + 8, addr_w - 10, 22, client)) {
        int ty = y + 6 + (26 - 8) / 2;
        if (input_url[0]) {
            int len = (int)strlen(input_url);
            int maxc = (addr_w - 12) / 8;
            if (maxc < 1) maxc = 1;
            const char *s = input_url;
            if (len > maxc) s += len - maxc;
            draw_cstr_clip(addr_x + 6, ty, s, COLOR_CHROME_FG, 1, 0, aclip);
        } else {
            draw_cstr_clip(addr_x + 6, ty, "Enter a URL and press Enter",
                           COLOR_MUTED, 1, 0, aclip);
        }
    }

    int px = x, py = y + TOOLBAR_H, pw = view_w, ph = view_h;
    fb_fill_rect(px, py, pw, ph, page_bg_color);
    rect_t vp = { px, py, pw, ph };

    if (layout_done) {
        for (int i = 0; i < box_count; i++) draw_box_viewport(&boxes[i], px, py, pw, ph);
        for (int i = 0; i < item_count; i++) draw_item_viewport(&items[i], px, py, pw, ph);
        if (loading) {
            int mw = 10 * 8;
            rect_t c = { px + (pw - mw) / 2 - 8, py + ph / 2 - 12, mw + 16, 30 };
            fill_round_clip(c.x, c.y, c.w, c.h, 6, 0x0F172A, vp);
            draw_cstr_clip(c.x + 8, c.y + 11, "Loading...", 0xFFFFFF, 1, 0, c);
        }
    } else {
        const char *msg = loading ? "Loading..." : (status_msg[0] ? status_msg : "No page loaded");
        if (!loading) {
            draw_cstr_clip(px + 16, py + 16, msg, status_is_error ? 0xB91C1C : COLOR_MUTED,
                           1, 0, vp);
        } else {
            draw_cstr_clip(px + 16, py + 16, msg, COLOR_MUTED, 1, 0, vp);
        }
    }

    /* scrollbar */
    int sb_x = x + view_w;
    fb_fill_rect(sb_x, py, SCROLLBAR_W, ph, 0xE2E8F0);
    fill_clip(sb_x, py, 1, ph, 0xCBD5E1, client);
    if (page_height > view_h && layout_done) {
        int ty, th;
        scrollbar_metrics(h, &ty, &th);
        fill_round_clip(sb_x + 2, y + ty, SCROLLBAR_W - 4, th, 4, 0x94A3B8, client);
    }

    /* status bar */
    int sy = y + h - STATUSBAR_H;
    fb_fill_rect(x, sy, w, STATUSBAR_H, 0xE2E8F0);
    fill_clip(x, sy, w, 1, COLOR_BORDER, client);
    char stat[260];
    if (loading) {
        copy_str(stat, (int)sizeof(stat), "Loading...");
    } else if (status_is_error && status_msg[0]) {
        copy_str(stat, (int)sizeof(stat), status_msg);
    } else if (page_title[0] && current_url[0]) {
        ksnprintf(stat, sizeof(stat), "%s - %s", page_title, current_url);
    } else if (current_url[0]) {
        copy_str(stat, (int)sizeof(stat), current_url);
    } else if (page_title[0]) {
        copy_str(stat, (int)sizeof(stat), page_title);
    } else {
        copy_str(stat, (int)sizeof(stat), "Ready");
    }
    if (page_truncated || layout_truncated) {
        int sl = (int)strlen(stat);
        if (sl + 16 < (int)sizeof(stat))
            copy_str(stat + sl, (int)sizeof(stat) - sl, " [truncated]");
    }
    rect_t sclip;
    if (rect_intersect(&sclip, x + 6, sy + 2, w - 12, STATUSBAR_H - 4, client))
        draw_cstr_clip(x + 8, sy + (STATUSBAR_H - 8) / 2, stat,
                       status_is_error ? 0xB91C1C : 0x334155, 1, 0, sclip);
}

/* ---------------- keyboard / mouse input ---------------- */
void browser_key(int key) {
    if (!browser_initialized) return;
    if (address_focus) {
        if (key == KEY_ENTER) {
            address_focus = 0;
            address_select = 0;
            if (input_url[0]) load_url(input_url, 1);
            else gui_mark_dirty();
            return;
        }
        if (key == 27) { /* Escape */
            address_focus = 0;
            address_select = 0;
            copy_str(input_url, (int)sizeof(input_url), current_url);
            gui_mark_dirty();
            return;
        }
        if (key == KEY_BACKSPACE || key == 127) {
            if (address_select) {
                input_url[0] = 0;
                address_select = 0;
            } else {
                int l = (int)strlen(input_url);
                if (l > 0) input_url[l - 1] = 0;
            }
            gui_mark_dirty();
            return;
        }
        if (key >= 32 && key < 127) {
            if (address_select) {
                input_url[0] = 0;
                address_select = 0;
            }
            int l = (int)strlen(input_url);
            if (l < URL_MAX - 2) {
                input_url[l] = (char)key;
                input_url[l + 1] = 0;
            }
            gui_mark_dirty();
            return;
        }
        if (key == KEY_UP || key == KEY_DOWN) {
            address_focus = 0;
            address_select = 0;
        } else {
            gui_mark_dirty();
            return;
        }
    }
    if (key == 12) { /* Ctrl+L */
        address_focus = 1;
        address_select = 1;
        gui_mark_dirty();
        return;
    }
    if (key == 18) { /* Ctrl+R */
        reload_page();
        return;
    }
    if (key == KEY_UP) scroll_y -= 32;
    else if (key == KEY_DOWN) scroll_y += 32;
    else if (key == KEY_PGUP) scroll_y -= view_h > 40 ? view_h - 32 : 40;
    else if (key == KEY_PGDN) scroll_y += view_h > 40 ? view_h - 32 : 40;
    else if (key == KEY_HOME) scroll_y = 0;
    else if (key == KEY_END) scroll_y = page_height;
    else if (key == KEY_BACKSPACE || key == 127) {
        if (history_pos > 0) navigate_history(-1);
        else return;
    } else {
        return;
    }
    clamp_scroll();
    gui_mark_dirty();
}

void browser_click(int mx, int my) {
    if (!browser_initialized) return;
    int w = view_w + SCROLLBAR_W;
    int h = view_h + TOOLBAR_H + STATUSBAR_H;
    int btn = 26, gap = 4;
    int back_x = 6;
    int fwd_x = back_x + btn + gap;
    int rel_x = fwd_x + btn + gap;
    int addr_x = rel_x + btn + gap + 4;
    int go_w = 46;
    int go_x = w - go_w - 6;
    int addr_w = go_x - addr_x - 6;
    if (addr_w < 60) addr_w = 60;

    if (my >= 0 && my < TOOLBAR_H) {
        if (br_point_in(mx, my, back_x, 6, btn, 26)) {
            if (history_pos > 0) navigate_history(-1);
            return;
        }
        if (br_point_in(mx, my, fwd_x, 6, btn, 26)) {
            if (history_pos + 1 < history_count) navigate_history(1);
            return;
        }
        if (br_point_in(mx, my, rel_x, 6, btn, 26)) {
            reload_page();
            return;
        }
        if (br_point_in(mx, my, go_x, 6, go_w, 26)) {
            address_focus = 0;
            address_select = 0;
            if (input_url[0]) load_url(input_url, 1);
            return;
        }
        if (br_point_in(mx, my, addr_x, 6, addr_w, 26)) {
            address_focus = 1;
            address_select = 1;
            gui_mark_dirty();
            return;
        }
        return;
    }
    if (my >= h - STATUSBAR_H) return;
    if (mx >= view_w && mx < view_w + SCROLLBAR_W) {
        int ty, th;
        scrollbar_metrics(h, &ty, &th);
        int page = view_h > 40 ? view_h - 32 : 40;
        if (my < ty) scroll_y -= page;
        else if (my >= ty + th) scroll_y += page;
        clamp_scroll();
        gui_mark_dirty();
        return;
    }
    if (mx < 0 || mx >= view_w || my < TOOLBAR_H || my >= TOOLBAR_H + view_h) return;

    int doc_x = mx;
    int doc_y = my - TOOLBAR_H + scroll_y;
    for (int i = item_count - 1; i >= 0; i--) {
        const item_t *it = &items[i];
        if (it->link < 0 || it->link >= link_count) continue;
        if (br_point_in(doc_x, doc_y, it->x, it->y, it->w, it->h)) {
            char url[URL_MAX];
            copy_str(url, (int)sizeof(url), link_urls[it->link]);
            address_focus = 0;
            address_select = 0;
            load_url(url, 1);
            return;
        }
    }
    if (address_focus) {
        address_focus = 0;
        address_select = 0;
        gui_mark_dirty();
    }
}

void browser_open(const char *url) {
    if (!browser_initialized) {
        browser_initialized = 1;
        view_w = 700;
        view_h = 420;
        layout_done = 0;
        loading = 0;
        history_count = 0;
        history_pos = -1;
        current_url[0] = 0;
        input_url[0] = 0;
        page_title[0] = 0;
        status_msg[0] = 0;
        status_is_error = 0;
        show_welcome();
    }
    if (url && url[0]) load_url(url, 1);
    gui_mark_dirty();
}
