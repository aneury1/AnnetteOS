/*
 * Minimal client-side TCP implementation for AnnetteOS.
 *
 * The stack is single-threaded and cooperative: blocking operations call
 * net_poll() + hlt() until a packet arrives or the PIT wakes them. Only active
 * opens are supported (enough for HTTP/other simple client programs).
 */
#include "tcp.h"
#include "net.h"
#include "kernel.h"
#include "string.h"
#include "drivers.h"
#include "io.h"
#include "fs.h"
#include "gui.h"

#define TCP_MAX_CONNS 4
#define TCP_RX_BUF_SIZE 8192
#define TCP_MSS 1460
#define TCP_RTO_INIT 500
#define TCP_RTO_MAX 4000
#define TCP_MAX_RETRIES 5
#define TCP_SEND_TIMEOUT_MS 10000
#define TCP_RECV_TIMEOUT_MS 15000
#define TCP_CLEANUP_MS 5000

#define IP_PROTO_TCP 6

#define TH_FIN 0x01
#define TH_SYN 0x02
#define TH_RST 0x04
#define TH_PSH 0x08
#define TH_ACK 0x10

enum {
    TCP_CLOSED = 0,
    TCP_SYN_SENT,
    TCP_ESTABLISHED,
    TCP_FIN_WAIT_1,
    TCP_FIN_WAIT_2,
    TCP_CLOSE_WAIT,
    TCP_LAST_ACK,
    TCP_TIME_WAIT,
};

typedef struct {
    uint16_t src, dst;
    uint32_t seq, ack;
    uint8_t off, flags;
    uint16_t window, checksum, urgent;
} PACKED tcp_hdr_t;

typedef struct {
    int used;
    int state;
    int error;
    uint16_t local_port;
    uint16_t remote_port;
    uint32_t remote_ip;
    uint16_t peer_mss;
    int peer_fin;

    uint32_t iss;
    uint32_t snd_una, snd_nxt, snd_wnd;
    uint32_t rcv_nxt;

    uint8_t rx[TCP_RX_BUF_SIZE];
    uint16_t rx_head, rx_tail, rx_count;

    int retrans_active;
    uint8_t retrans_flags;
    uint32_t retrans_seq;
    uint16_t retrans_len;
    uint16_t retrans_seq_len;
    uint8_t retrans_data[TCP_MSS];
    uint32_t rto_ms;
    uint32_t rto_deadline;
    int retrans_count;

    uint32_t cleanup_deadline;
} tcp_conn_t;

static tcp_conn_t conns[TCP_MAX_CONNS];
static uint16_t tcp_next_port = 49152;
static uint32_t tcp_next_isn = 0x12345678u;
static volatile int tcp_timer_busy;

/* ---------------- byte order / sequence helpers ---------------- */
static inline uint16_t htons_tcp(uint16_t x) { return (uint16_t)((x >> 8) | (x << 8)); }
static inline uint16_t ntohs_tcp(uint16_t x) { return htons_tcp(x); }
static inline uint32_t htonl_tcp(uint32_t x) {
    return ((x & 0x000000FFu) << 24) | ((x & 0x0000FF00u) << 8) |
           ((x & 0x00FF0000u) >> 8) | ((x & 0xFF000000u) >> 24);
}
static inline uint32_t ntohl_tcp(uint32_t x) { return htonl_tcp(x); }

static int seq_lt(uint32_t a, uint32_t b) { return (int32_t)(a - b) < 0; }
static int seq_le(uint32_t a, uint32_t b) { return (int32_t)(a - b) <= 0; }
static int seq_gt(uint32_t a, uint32_t b) { return (int32_t)(a - b) > 0; }

/* ---------------- checksum ---------------- */
static uint32_t csum_add(uint32_t sum, const uint8_t *p, int len) {
    while (len > 1) {
        sum += ((uint32_t)p[0] << 8) | p[1];
        p += 2;
        len -= 2;
    }
    if (len) sum += (uint32_t)p[0] << 8;
    return sum;
}

/* Returns a value ready to be stored directly in the network-order field. */
static uint16_t tcp_checksum(uint32_t src_ip, uint32_t dst_ip, const void *seg, uint16_t len) {
    uint8_t ph[12];
    ph[0] = (uint8_t)(src_ip >> 24); ph[1] = (uint8_t)(src_ip >> 16);
    ph[2] = (uint8_t)(src_ip >> 8);  ph[3] = (uint8_t)src_ip;
    ph[4] = (uint8_t)(dst_ip >> 24); ph[5] = (uint8_t)(dst_ip >> 16);
    ph[6] = (uint8_t)(dst_ip >> 8);  ph[7] = (uint8_t)dst_ip;
    ph[8] = 0;
    ph[9] = IP_PROTO_TCP;
    ph[10] = (uint8_t)(len >> 8);
    ph[11] = (uint8_t)len;

    uint32_t sum = csum_add(0, ph, 12);
    sum = csum_add(sum, (const uint8_t *)seg, (int)len);
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    uint16_t c = (uint16_t)~sum;
    return (uint16_t)((c >> 8) | (c << 8));
}

static uint16_t tcp_parse_mss(const uint8_t *opts, int optlen) {
    int i = 0;
    while (i < optlen) {
        uint8_t kind = opts[i];
        if (kind == 0) break;
        if (kind == 1) { i++; continue; }
        if (i + 1 >= optlen) break;
        uint8_t olen = opts[i + 1];
        if (olen < 2 || i + olen > optlen) break;
        if (kind == 2 && olen == 4) {
            uint16_t mss = (uint16_t)((opts[i + 2] << 8) | opts[i + 3]);
            if (mss < 64) mss = 64;
            if (mss > TCP_MSS) mss = TCP_MSS;
            return mss;
        }
        i += olen;
    }
    return 536; /* IPv4 default when the peer sends no MSS option */
}

/* ---------------- connection table helpers ---------------- */
static void tcp_reset(tcp_conn_t *c) { memset(c, 0, sizeof(*c)); }

static uint16_t tcp_alloc_port(void) {
    for (int tries = 0; tries < 512; tries++) {
        if (tcp_next_port < 49152) tcp_next_port = 49152;
        uint16_t p = tcp_next_port++;
        int used = 0;
        for (int i = 0; i < TCP_MAX_CONNS; i++) {
            if (conns[i].used && conns[i].local_port == p) { used = 1; break; }
        }
        if (!used) return p;
    }
    return 0;
}

static uint32_t tcp_make_isn(const tcp_conn_t *c) {
    tcp_next_isn += 64000u + (timer_ms() ^ ((uint32_t)net.mac[3] << 8) ^ c->local_port);
    return tcp_next_isn;
}

static void tcp_wait_tick(void) {
    net_poll();
    if (gui_is_active()) program_gui_tick();
    hlt();
}

static int tcp_send_segment(tcp_conn_t *c, uint8_t flags, uint32_t seq,
                            const void *data, uint16_t len, int store_retrans) {
    if (len > TCP_MSS) return -1;
    uint8_t seg[20 + TCP_MSS];
    tcp_hdr_t *h = (tcp_hdr_t *)seg;
    h->src = htons_tcp(c->local_port);
    h->dst = htons_tcp(c->remote_port);
    h->seq = htonl_tcp(seq);
    h->ack = htonl_tcp((flags & TH_ACK) ? c->rcv_nxt : 0);
    h->off = 0x50; /* 5 x 32-bit words, no options */
    h->flags = flags;
    uint16_t win = (uint16_t)(TCP_RX_BUF_SIZE - c->rx_count);
    h->window = htons_tcp(win);
    h->checksum = 0;
    h->urgent = 0;
    if (len) memcpy(seg + 20, data, len);
    h->checksum = tcp_checksum(net.ip, c->remote_ip, seg, (uint16_t)(20 + len));

    if (net_ip_send(c->remote_ip, IP_PROTO_TCP, seg, (uint16_t)(20 + len)) != 0)
        return -1;

    if (store_retrans) {
        c->retrans_active = 1;
        c->retrans_flags = flags;
        c->retrans_seq = seq;
        c->retrans_len = len;
        c->retrans_seq_len = (uint16_t)(len + ((flags & TH_SYN) ? 1 : 0) +
                                        ((flags & TH_FIN) ? 1 : 0));
        if (len) memcpy(c->retrans_data, data, len);
        c->rto_ms = TCP_RTO_INIT;
        c->retrans_count = 0;
        c->rto_deadline = timer_ms() + c->rto_ms;
    }
    return 0;
}

static void tcp_send_ack(tcp_conn_t *c) {
    if (c->state == TCP_CLOSED) return;
    tcp_send_segment(c, TH_ACK, c->snd_nxt, 0, 0, 0);
}

/* ---------------- receive path ---------------- */
void net_tcp_input(uint32_t src_ip, uint32_t dst_ip, const uint8_t *p, uint16_t len) {
    if (len < 20) return;
    tcp_hdr_t h;
    memcpy(&h, p, sizeof(h));
    int doff = (int)((h.off >> 4) * 4);
    if (doff < 20 || doff > (int)len) return;
    if (tcp_checksum(src_ip, dst_ip, p, len) != 0) return;

    uint16_t sport = ntohs_tcp(h.src);
    uint16_t dport = ntohs_tcp(h.dst);
    uint32_t seq = ntohl_tcp(h.seq);
    uint32_t ack = ntohl_tcp(h.ack);
    uint8_t flags = h.flags;
    uint16_t win = ntohs_tcp(h.window);
    const uint8_t *data = p + doff;
    uint16_t dlen = (uint16_t)(len - (uint16_t)doff);

    for (int i = 0; i < TCP_MAX_CONNS; i++) {
        tcp_conn_t *c = &conns[i];
        if (!c->used || c->local_port != dport || c->remote_port != sport ||
            c->remote_ip != src_ip)
            continue;

        if (flags & TH_RST) {
            c->error = (c->state == TCP_SYN_SENT) ? TCP_E_REFUSED : TCP_E_RESET;
            c->state = TCP_CLOSED;
            c->retrans_active = 0;
            c->cleanup_deadline = timer_ms() + TCP_CLEANUP_MS;
            return;
        }

        if (c->state == TCP_SYN_SENT) {
            if ((flags & (TH_SYN | TH_ACK)) == (TH_SYN | TH_ACK) &&
                ack == c->snd_nxt) {
                c->snd_una = ack;
                c->snd_wnd = win;
                c->rcv_nxt = seq + 1;
                c->peer_mss = tcp_parse_mss(p + 20, doff - 20);
                c->retrans_active = 0;
                c->state = TCP_ESTABLISHED;
                tcp_send_ack(c);
            }
            return;
        }

        if (flags & TH_SYN) return; /* unexpected SYN on established connection */

        if (flags & TH_ACK) {
            if (!seq_gt(ack, c->snd_nxt)) {
                if (seq_gt(ack, c->snd_una)) c->snd_una = ack;
                c->snd_wnd = win;
                if (c->retrans_active &&
                    seq_le(c->retrans_seq + c->retrans_seq_len, c->snd_una))
                    c->retrans_active = 0;

                if (c->state == TCP_FIN_WAIT_1 && seq_le(c->snd_nxt, c->snd_una)) {
                    c->state = TCP_FIN_WAIT_2;
                } else if (c->state == TCP_LAST_ACK && seq_le(c->snd_nxt, c->snd_una)) {
                    c->state = TCP_CLOSED;
                    c->cleanup_deadline = timer_ms() + TCP_CLEANUP_MS;
                }
            }
        }

        int data_state = (c->state == TCP_ESTABLISHED || c->state == TCP_CLOSE_WAIT ||
                          c->state == TCP_FIN_WAIT_1 || c->state == TCP_FIN_WAIT_2);
        int need_ack = 0;

        if (dlen > 0 && data_state) {
            need_ack = 1;
            if (seq_le(seq, c->rcv_nxt)) {
                uint32_t end = seq + dlen;
                if (seq_gt(end, c->rcv_nxt)) {
                    uint32_t skip = c->rcv_nxt - seq;
                    uint32_t avail = dlen - skip;
                    uint32_t space = TCP_RX_BUF_SIZE - c->rx_count;
                    uint32_t take = MIN(avail, space);
                    for (uint32_t k = 0; k < take; k++) {
                        c->rx[c->rx_head] = data[skip + k];
                        c->rx_head = (uint16_t)((c->rx_head + 1) % TCP_RX_BUF_SIZE);
                    }
                    c->rx_count = (uint16_t)(c->rx_count + take);
                    c->rcv_nxt += take;
                }
            }
        }

        if ((flags & TH_FIN) && data_state) {
            need_ack = 1;
            uint32_t fin_seq = seq + dlen;
            if (!c->peer_fin && fin_seq == c->rcv_nxt) {
                c->rcv_nxt++;
                c->peer_fin = 1;
                if (c->state == TCP_ESTABLISHED) {
                    c->state = TCP_CLOSE_WAIT;
                } else if (c->state == TCP_FIN_WAIT_1 || c->state == TCP_FIN_WAIT_2) {
                    c->state = TCP_TIME_WAIT;
                    c->cleanup_deadline = timer_ms() + 3000;
                }
            }
        }

        if (need_ack) tcp_send_ack(c);
        return;
    }
}

/* ---------------- retransmission / timeout timer ---------------- */
void net_tcp_timer(void) {
    if (tcp_timer_busy) return;
    tcp_timer_busy = 1;
    uint32_t now = timer_ms();

    for (int i = 0; i < TCP_MAX_CONNS; i++) {
        tcp_conn_t *c = &conns[i];
        if (!c->used) continue;

        if (c->state == TCP_CLOSED || c->state == TCP_TIME_WAIT) {
            if (c->cleanup_deadline && (int32_t)(now - c->cleanup_deadline) >= 0)
                tcp_reset(c);
            continue;
        }

        if (c->retrans_active && (int32_t)(now - c->rto_deadline) >= 0) {
            if (c->retrans_count >= TCP_MAX_RETRIES) {
                c->retrans_active = 0;
                c->error = TCP_E_TIMEOUT;
                c->state = TCP_CLOSED;
                c->cleanup_deadline = now + TCP_CLEANUP_MS;
                continue;
            }
            c->retrans_count++;
            uint32_t rto = c->rto_ms * 2;
            if (rto > TCP_RTO_MAX) rto = TCP_RTO_MAX;
            c->rto_ms = rto;
            c->rto_deadline = now + rto;
            uint8_t flags = c->retrans_flags;
            uint32_t seq = c->retrans_seq;
            uint16_t len = c->retrans_len;
            tcp_send_segment(c, flags, seq, c->retrans_data, len, 0);
        }
    }
    tcp_timer_busy = 0;
}

/* ---------------- public blocking API ---------------- */
int net_tcp_connect(uint32_t ip, uint16_t port, uint32_t timeout_ms) {
    if (!net.present || net.ip == 0) return TCP_E_NONIC;
    if (!ip || port == 0) return TCP_E_INVAL;
    if (timeout_ms == 0) timeout_ms = 5000;

    int idx = -1;
    for (int i = 0; i < TCP_MAX_CONNS; i++) {
        if (!conns[i].used) { idx = i; break; }
    }
    if (idx < 0) return TCP_E_NOSLOT;

    tcp_conn_t *c = &conns[idx];
    memset(c, 0, sizeof(*c));
    c->used = 1;
    c->remote_ip = ip;
    c->remote_port = port;
    c->local_port = tcp_alloc_port();
    if (!c->local_port) {
        memset(c, 0, sizeof(*c));
        return TCP_E_NOSLOT;
    }
    c->state = TCP_SYN_SENT;
    c->peer_mss = 536;
    c->iss = tcp_make_isn(c);
    if (!c->iss) c->iss = 1;
    c->snd_una = c->iss;
    c->snd_nxt = c->iss + 1;
    c->rcv_nxt = 0;

    if (tcp_send_segment(c, TH_SYN, c->iss, 0, 0, 1) != 0) {
        memset(c, 0, sizeof(*c));
        return TCP_E_IO;
    }

    uint32_t start = timer_ms();
    while (c->state == TCP_SYN_SENT && !c->error) {
        if ((uint32_t)(timer_ms() - start) >= timeout_ms) {
            c->error = TCP_E_TIMEOUT;
            break;
        }
        tcp_wait_tick();
    }
    if (c->state != TCP_ESTABLISHED || c->error) {
        int err = c->error ? c->error : TCP_E_TIMEOUT;
        memset(c, 0, sizeof(*c));
        return err;
    }
    return idx;
}

int net_tcp_send(int handle, const void *data, uint32_t len) {
    if (handle < 0 || handle >= TCP_MAX_CONNS) return TCP_E_INVAL;
    tcp_conn_t *c = &conns[handle];
    if (!c->used) return TCP_E_CLOSED;
    if (c->error) return c->error;
    if (!data && len) return TCP_E_INVAL;
    if (len == 0) return 0;
    if (c->state != TCP_ESTABLISHED && c->state != TCP_CLOSE_WAIT)
        return TCP_E_CLOSED;

    const uint8_t *p = (const uint8_t *)data;
    uint32_t done = 0;
    while (done < len) {
        if (c->error) return c->error;
        if (c->state != TCP_ESTABLISHED && c->state != TCP_CLOSE_WAIT)
            return TCP_E_CLOSED;

        uint16_t mss = c->peer_mss ? c->peer_mss : 536;
        if (mss > TCP_MSS) mss = TCP_MSS;
        uint32_t chunk = len - done;
        if (chunk > mss) chunk = mss;

        uint32_t seq = c->snd_nxt;
        c->snd_nxt = seq + chunk;
        if (tcp_send_segment(c, TH_ACK | TH_PSH, seq, p + done, (uint16_t)chunk, 1) != 0) {
            c->snd_nxt = seq;
            c->error = TCP_E_IO;
            return TCP_E_IO;
        }

        uint32_t t0 = timer_ms();
        while (seq_lt(c->snd_una, c->snd_nxt)) {
            if (c->error) return c->error;
            if (c->state != TCP_ESTABLISHED && c->state != TCP_CLOSE_WAIT)
                return TCP_E_CLOSED;
            if ((uint32_t)(timer_ms() - t0) >= TCP_SEND_TIMEOUT_MS) {
                c->error = TCP_E_TIMEOUT;
                return TCP_E_TIMEOUT;
            }
            tcp_wait_tick();
        }
        done += chunk;
    }
    return (int)done;
}

int net_tcp_recv(int handle, void *buf, uint32_t max) {
    if (handle < 0 || handle >= TCP_MAX_CONNS) return TCP_E_INVAL;
    tcp_conn_t *c = &conns[handle];
    if (!c->used) return TCP_E_CLOSED;
    if (!buf && max) return TCP_E_INVAL;
    if (max == 0) return 0;

    uint32_t start = timer_ms();
    while (c->rx_count == 0) {
        if (c->error) return c->error;
        if (c->peer_fin) return 0;
        if (c->state == TCP_CLOSED) return TCP_E_CLOSED;
        if (c->state == TCP_TIME_WAIT) return 0;
        if ((uint32_t)(timer_ms() - start) >= TCP_RECV_TIMEOUT_MS)
            return TCP_E_TIMEOUT;
        tcp_wait_tick();
    }

    uint8_t *out = (uint8_t *)buf;
    uint32_t n = MIN(max, (uint32_t)c->rx_count);
    for (uint32_t i = 0; i < n; i++) {
        out[i] = c->rx[c->rx_tail];
        c->rx_tail = (uint16_t)((c->rx_tail + 1) % TCP_RX_BUF_SIZE);
    }
    c->rx_count = (uint16_t)(c->rx_count - n);
    /* Advertise the newly available receive window. */
    if (c->state != TCP_CLOSED && !c->error) tcp_send_ack(c);
    return (int)n;
}

int net_tcp_close(int handle) {
    if (handle < 0 || handle >= TCP_MAX_CONNS) return TCP_E_INVAL;
    tcp_conn_t *c = &conns[handle];
    if (!c->used) return TCP_E_CLOSED;
    if (c->error) {
        tcp_reset(c);
        return 0;
    }

    if (c->state == TCP_ESTABLISHED || c->state == TCP_CLOSE_WAIT) {
        uint32_t seq = c->snd_nxt;
        c->snd_nxt = seq + 1;
        c->state = c->peer_fin ? TCP_LAST_ACK : TCP_FIN_WAIT_1;
        if (tcp_send_segment(c, TH_FIN | TH_ACK, seq, 0, 0, 1) != 0) {
            tcp_reset(c);
            return 0;
        }

        uint32_t t0 = timer_ms();
        while ((c->state == TCP_FIN_WAIT_1 || c->state == TCP_LAST_ACK) &&
               (uint32_t)(timer_ms() - t0) < 1000) {
            tcp_wait_tick();
        }
    }
    tcp_reset(c);
    return 0;
}
