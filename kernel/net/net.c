#include "net.h"
#include "tcp.h"
#include "nic.h"
#include "kernel.h"
#include "string.h"
#include "drivers.h"
#include "io.h"

/* ---------------- byte order / checksums ---------------- */
static inline uint16_t htons(uint16_t x) { return (uint16_t)((x >> 8) | (x << 8)); }
static inline uint16_t ntohs(uint16_t x) { return htons(x); }
static inline uint32_t htonl(uint32_t x) {
    return ((x & 0x000000FFu) << 24) | ((x & 0x0000FF00u) << 8) |
           ((x & 0x00FF0000u) >> 8) | ((x & 0xFF000000u) >> 24);
}
static inline uint32_t ntohl(uint32_t x) { return htonl(x); }

/* Returns a value ready to be stored directly in the packet field. */
static uint16_t inet_checksum(const void *data, int len) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t sum = 0;
    while (len > 1) {
        sum += ((uint32_t)p[0] << 8) | p[1];
        p += 2;
        len -= 2;
    }
    if (len) sum += (uint32_t)p[0] << 8;
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    uint16_t c = (uint16_t)~sum;
    return (uint16_t)((c >> 8) | (c << 8));
}

/* ---------------- packet headers ---------------- */
typedef struct {
    uint8_t dst[6], src[6];
    uint16_t type;
} PACKED eth_hdr_t;

typedef struct {
    uint16_t htype, ptype;
    uint8_t hlen, plen;
    uint16_t op;
    uint8_t sha[6];
    uint32_t spa;
    uint8_t tha[6];
    uint32_t tpa;
} PACKED arp_pkt_t;

typedef struct {
    uint8_t ver_ihl, tos;
    uint16_t total_len, id, flags_frag;
    uint8_t ttl, proto;
    uint16_t checksum;
    uint32_t src, dst;
} PACKED ip_hdr_t;

typedef struct {
    uint8_t type, code;
    uint16_t checksum, id, seq;
} PACKED icmp_hdr_t;

typedef struct {
    uint16_t src, dst, len, checksum;
} PACKED udp_hdr_t;

#define ETH_TYPE_IP  0x0800
#define ETH_TYPE_ARP 0x0806
#define IP_PROTO_ICMP 1
#define IP_PROTO_TCP  6
#define IP_PROTO_UDP  17

net_info_t net;

static uint8_t our_mac[6];
static const uint8_t bcast_mac[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
static uint16_t ip_id_counter;

/* ---------------- ARP cache ---------------- */
#define ARP_CACHE_SIZE 8
typedef struct {
    uint32_t ip;
    uint8_t mac[6];
    int valid;
    uint32_t stamp;
} arp_entry_t;
static arp_entry_t arp_cache[ARP_CACHE_SIZE];
static uint32_t arp_clock;

static void arp_update(uint32_t ip, const uint8_t mac[6]) {
    if (ip == 0 || ip == 0xFFFFFFFFu) return;
    if (mac[0] == 0xFF && mac[1] == 0xFF) return;
    int slot = -1;
    for (int i = 0; i < ARP_CACHE_SIZE; i++) {
        if (arp_cache[i].valid && arp_cache[i].ip == ip) { slot = i; break; }
        if (!arp_cache[i].valid && slot < 0) slot = i;
    }
    if (slot < 0) { /* evict oldest */
        slot = 0;
        for (int i = 1; i < ARP_CACHE_SIZE; i++)
            if (arp_cache[i].stamp < arp_cache[slot].stamp) slot = i;
    }
    arp_cache[slot].ip = ip;
    memcpy(arp_cache[slot].mac, mac, 6);
    arp_cache[slot].valid = 1;
    arp_cache[slot].stamp = ++arp_clock;
}

static int arp_lookup(uint32_t ip, uint8_t mac_out[6]) {
    for (int i = 0; i < ARP_CACHE_SIZE; i++) {
        if (arp_cache[i].valid && arp_cache[i].ip == ip) {
            memcpy(mac_out, arp_cache[i].mac, 6);
            return 1;
        }
    }
    return 0;
}

static int eth_send_frame(const uint8_t dst[6], uint16_t type, const void *payload, uint16_t len) {
    static uint8_t frame[1518];
    if (len > 1500) return -1;
    eth_hdr_t *e = (eth_hdr_t *)frame;
    memcpy(e->dst, dst, 6);
    memcpy(e->src, our_mac, 6);
    e->type = htons(type);
    memcpy(frame + sizeof(eth_hdr_t), payload, len);
    net.tx_packets++;
    net.tx_bytes += (uint32_t)len + sizeof(eth_hdr_t);
    return rtl8139_send(frame, (uint16_t)(len + sizeof(eth_hdr_t)));
}

static void arp_send_request(uint32_t target_ip) {
    arp_pkt_t a;
    memset(&a, 0, sizeof(a));
    a.htype = htons(1);
    a.ptype = htons(ETH_TYPE_IP);
    a.hlen = 6;
    a.plen = 4;
    a.op = htons(1);
    memcpy(a.sha, our_mac, 6);
    a.spa = htonl(net.ip);
    a.tpa = htonl(target_ip);
    net.arp_requests++;
    eth_send_frame(bcast_mac, ETH_TYPE_ARP, &a, sizeof(a));
}

static uint32_t arp_next_hop(uint32_t ip) {
    if (net.netmask && (ip & net.netmask) != (net.ip & net.netmask) && net.gateway)
        return net.gateway;
    return ip;
}

static void handle_arp(const uint8_t *p, uint16_t len) {
    if (len < sizeof(arp_pkt_t)) return;
    arp_pkt_t a;
    memcpy(&a, p, sizeof(a));
    if (ntohs(a.htype) != 1 || ntohs(a.ptype) != ETH_TYPE_IP || a.hlen != 6 || a.plen != 4) return;
    uint32_t spa = ntohl(a.spa);
    uint32_t tpa = ntohl(a.tpa);
    arp_update(spa, a.sha);
    if (ntohs(a.op) == 1 && net.ip && tpa == net.ip) {
        arp_pkt_t r;
        memset(&r, 0, sizeof(r));
        r.htype = htons(1);
        r.ptype = htons(ETH_TYPE_IP);
        r.hlen = 6;
        r.plen = 4;
        r.op = htons(2);
        memcpy(r.sha, our_mac, 6);
        r.spa = htonl(net.ip);
        memcpy(r.tha, a.sha, 6);
        r.tpa = a.spa;
        net.arp_replies++;
        eth_send_frame(a.sha, ETH_TYPE_ARP, &r, sizeof(r));
    }
}

static int arp_resolve_blocking(uint32_t ip, uint8_t mac_out[6]) {
    if (ip == 0xFFFFFFFFu) { memcpy(mac_out, bcast_mac, 6); return 1; }
    uint32_t next = arp_next_hop(ip);
    if (arp_lookup(next, mac_out)) return 1;
    if (!net.present) return 0;
    arp_send_request(next);
    uint32_t t0 = timer_ms();
    while ((uint32_t)(timer_ms() - t0) < 800) {
        net_poll();
        if (arp_lookup(next, mac_out)) return 1;
        hlt();
    }
    return 0;
}

int net_arp_resolve(uint32_t ip, uint8_t mac_out[6]) {
    return arp_resolve_blocking(ip, mac_out);
}

/* ---------------- IPv4 ---------------- */
static int ip_send(uint32_t dst_ip, uint8_t proto, const void *payload, uint16_t len) {
    uint8_t buf[1500];
    if (len > 1480) return -1;
    ip_hdr_t *ip = (ip_hdr_t *)buf;
    memset(ip, 0, sizeof(*ip));
    ip->ver_ihl = 0x45;
    ip->total_len = htons((uint16_t)(len + 20));
    ip->id = htons(++ip_id_counter);
    ip->flags_frag = 0;
    ip->ttl = 64;
    ip->proto = proto;
    ip->src = htonl(net.ip);
    ip->dst = htonl(dst_ip);
    ip->checksum = 0;
    ip->checksum = inet_checksum(ip, 20);
    memcpy(buf + 20, payload, len);

    uint8_t mac[6];
    if (dst_ip == 0xFFFFFFFFu) {
        memcpy(mac, bcast_mac, 6);
    } else if (!arp_resolve_blocking(dst_ip, mac)) {
        return -1;
    }
    return eth_send_frame(mac, ETH_TYPE_IP, buf, (uint16_t)(20 + len));
}

/* ---------------- UDP ---------------- */
static uint16_t udp_ephemeral = 40000;

static int udp_send_to(uint32_t dst_ip, uint16_t sport, uint16_t dport, const void *data, uint16_t len) {
    static uint8_t buf[1480];
    if (len > 1472) return -1;
    udp_hdr_t *u = (udp_hdr_t *)buf;
    u->src = htons(sport);
    u->dst = htons(dport);
    u->len = htons((uint16_t)(len + 8));
    u->checksum = 0;
    memcpy(buf + 8, data, len);
    return ip_send(dst_ip, IP_PROTO_UDP, buf, (uint16_t)(len + 8));
}

int net_udp_send(uint32_t ip, uint16_t sport, uint16_t dport, const void *data, uint16_t len) {
    if (!net.present || net.ip == 0) return -1;
    return udp_send_to(ip, sport, dport, data, len);
}

int net_ip_send(uint32_t dst_ip, uint8_t proto, const void *payload, uint16_t len) {
    if (!net.present || net.ip == 0) return -1;
    return ip_send(dst_ip, proto, payload, len);
}

/* ---------------- ICMP / ping ---------------- */
static uint16_t ping_ident;
static volatile int ping_reply;
static volatile uint16_t ping_reply_seq;
static volatile uint32_t ping_reply_src;
static volatile uint32_t ping_reply_time;
static uint16_t ping_seq_counter;

static void handle_icmp(uint32_t src, const uint8_t *p, uint16_t len) {
    if (len < 8) return;
    icmp_hdr_t h;
    memcpy(&h, p, sizeof(h));
    if (inet_checksum(p, len) != 0) return;
    if (h.type == 8 && h.code == 0) { /* echo request */
        static uint8_t reply[1500];
        if (len > sizeof(reply)) return;
        memcpy(reply, p, len);
        icmp_hdr_t *rh = (icmp_hdr_t *)reply;
        rh->type = 0;
        rh->code = 0;
        rh->checksum = 0;
        rh->checksum = inet_checksum(reply, len);
        ip_send(src, IP_PROTO_ICMP, reply, len);
    } else if (h.type == 0 && h.code == 0) { /* echo reply */
        if (ntohs(h.id) == ping_ident) {
            ping_reply_seq = ntohs(h.seq);
            ping_reply_src = src;
            ping_reply_time = timer_ms();
            ping_reply = 1;
            net.icmp_echoes++;
        }
    }
}

int net_ping(uint32_t ip, int count, void (*cb)(int seq, int ok, uint32_t ms, void *ctx), void *ctx) {
    if (!net.present || net.ip == 0) return -1;
    uint8_t mac[6];
    if (!arp_resolve_blocking(ip, mac)) return -2;
    if (count <= 0) count = 1;
    if (count > 20) count = 20;
    ping_ident = (uint16_t)((timer_ms() & 0x7FFF) ^ 0x4E41);
    int ok_count = 0;
    for (int seq = 1; seq <= count; seq++) {
        uint8_t buf[64];
        memset(buf, 0, sizeof(buf));
        icmp_hdr_t *h = (icmp_hdr_t *)buf;
        h->type = 8;
        h->code = 0;
        h->id = htons(ping_ident);
        h->seq = htons((uint16_t)seq);
        memcpy(buf + 8, "AnnetteOS ping!", 15);
        h->checksum = 0;
        h->checksum = inet_checksum(buf, 8 + 15);
        ping_reply = 0;
        uint32_t t0 = timer_ms();
        if (ip_send(ip, IP_PROTO_ICMP, buf, 8 + 15) != 0) {
            if (cb) cb(seq, 0, 0, ctx);
            continue;
        }
        int ok = 0;
        uint32_t rtt = 0;
        while ((uint32_t)(timer_ms() - t0) < 1000) {
            net_poll();
            if (ping_reply && ping_reply_seq == (uint16_t)seq && ping_reply_src == ip) {
                rtt = (uint32_t)(ping_reply_time - t0);
                ok = 1;
                break;
            }
            hlt();
        }
        if (ok) ok_count++;
        if (cb) cb(seq, ok, rtt, ctx);
        if (seq < count) timer_sleep_ms(200);
    }
    (void)ping_seq_counter;
    return ok_count;
}

/* ---------------- DHCP ---------------- */
typedef struct {
    uint8_t op, htype, hlen, hops;
    uint32_t xid;
    uint16_t secs, flags;
    uint32_t ciaddr, yiaddr, siaddr, giaddr;
    uint8_t chaddr[16];
    uint8_t sname[64];
    uint8_t file[128];
    uint32_t magic;
    uint8_t options[312];
} PACKED dhcp_pkt_t;

static uint32_t dhcp_xid;
static volatile int dhcp_state; /* 1 discover, 2 offer got, 3 request, 4 bound */
static uint32_t dhcp_offer_ip, dhcp_server_ip, dhcp_mask, dhcp_gw, dhcp_dns, dhcp_lease;

static int dhcp_add_opt(uint8_t *o, int pos, uint8_t code, const void *data, uint8_t len) {
    o[pos++] = code;
    o[pos++] = len;
    memcpy(o + pos, data, len);
    return pos + len;
}

static void dhcp_send(int msg_type) {
    static dhcp_pkt_t d;
    memset(&d, 0, sizeof(d));
    d.op = 1;
    d.htype = 1;
    d.hlen = 6;
    d.xid = htonl(dhcp_xid);
    d.flags = htons(0x8000); /* broadcast */
    memcpy(d.chaddr, our_mac, 6);
    d.magic = htonl(0x63825363u);
    int pos = 0;
    uint8_t t = (uint8_t)msg_type;
    pos = dhcp_add_opt(d.options, pos, 53, &t, 1);
    uint8_t cid[7] = { 1, 0, 0, 0, 0, 0, 0 };
    memcpy(cid + 1, our_mac, 6);
    pos = dhcp_add_opt(d.options, pos, 61, cid, 7);
    uint8_t params[3] = { 1, 3, 6 };
    pos = dhcp_add_opt(d.options, pos, 55, params, 3);
    if (msg_type == 3) {
        uint32_t req = htonl(dhcp_offer_ip);
        uint32_t srv = htonl(dhcp_server_ip);
        pos = dhcp_add_opt(d.options, pos, 50, &req, 4);
        pos = dhcp_add_opt(d.options, pos, 54, &srv, 4);
    }
    d.options[pos++] = 255;
    uint16_t total = (uint16_t)(240 + pos);
    udp_send_to(0xFFFFFFFFu, 68, 67, &d, total);
}

static void handle_dhcp(const uint8_t *p, uint16_t len) {
    if (len < 240) return;
    dhcp_pkt_t d;
    memset(&d, 0, sizeof(d));
    memcpy(&d, p, MIN((uint16_t)sizeof(d), len));
    if (d.op != 2 || ntohl(d.xid) != dhcp_xid || ntohl(d.magic) != 0x63825363u) return;

    uint8_t msg = 0;
    uint32_t mask = 0, gw = 0, dns = 0, server = 0;
    int off = 240;
    while (off < len) {
        uint8_t code = p[off++];
        if (code == 0) continue;
        if (code == 255) break;
        if (off >= len) break;
        uint8_t olen = p[off++];
        if (off + olen > len) break;
        if (code == 53 && olen == 1) msg = p[off];
        else if (code == 1 && olen == 4) memcpy(&mask, p + off, 4);
        else if (code == 3 && olen >= 4) memcpy(&gw, p + off, 4);
        else if (code == 6 && olen >= 4) memcpy(&dns, p + off, 4);
        else if (code == 54 && olen == 4) memcpy(&server, p + off, 4);
        else if (code == 51 && olen == 4) { uint32_t l; memcpy(&l, p + off, 4); dhcp_lease = ntohl(l); }
        off += olen;
    }
    uint32_t yi = ntohl(d.yiaddr);
    if (msg == 2 && dhcp_state == 1) { /* OFFER */
        dhcp_offer_ip = yi;
        dhcp_server_ip = server ? ntohl(server) : ntohl(d.siaddr);
        dhcp_mask = mask ? ntohl(mask) : 0xFFFFFF00u;
        dhcp_gw = gw ? ntohl(gw) : dhcp_server_ip;
        dhcp_dns = dns ? ntohl(dns) : dhcp_server_ip;
        dhcp_state = 2;
    } else if (msg == 5 && dhcp_state == 3) { /* ACK */
        net.ip = yi;
        net.netmask = mask ? ntohl(mask) : dhcp_mask;
        net.gateway = gw ? ntohl(gw) : dhcp_gw;
        net.dns = dns ? ntohl(dns) : dhcp_dns;
        dhcp_server_ip = server ? ntohl(server) : dhcp_server_ip;
        net.dhcp_bound = 1;
        dhcp_state = 4;
    } else if (msg == 6) { /* NAK */
        dhcp_state = 1;
    }
}

int net_dhcp(void) {
    if (!net.present) return -1;
    net.dhcp_bound = 0;
    dhcp_xid = (timer_ms() * 2654435761u) ^ ((uint32_t)our_mac[3] << 16) ^ ((uint32_t)our_mac[5] << 8) ^ 0x414E4E00u;
    if (!dhcp_xid) dhcp_xid = 1;
    dhcp_offer_ip = dhcp_server_ip = 0;
    dhcp_state = 1;
    uint32_t saved_ip = net.ip, saved_gw = net.gateway, saved_mask = net.netmask, saved_dns = net.dns;
    net.ip = 0;

    for (int attempt = 0; attempt < 2 && dhcp_state < 2; attempt++) {
        dhcp_state = 1;
        dhcp_send(1); /* DISCOVER */
        uint32_t t0 = timer_ms();
        while ((uint32_t)(timer_ms() - t0) < 1000 && dhcp_state == 1) {
            net_poll();
            if (dhcp_state != 1) break;
            hlt();
        }
    }
    if (dhcp_state != 2) {
        net.ip = saved_ip; net.gateway = saved_gw; net.netmask = saved_mask; net.dns = saved_dns;
        return -1;
    }
    dhcp_state = 3;
    dhcp_send(3); /* REQUEST */
    uint32_t t0 = timer_ms();
    while ((uint32_t)(timer_ms() - t0) < 1200 && dhcp_state == 3) {
        net_poll();
        if (dhcp_state != 3) break;
        hlt();
    }
    if (dhcp_state != 4) {
        net.ip = saved_ip; net.gateway = saved_gw; net.netmask = saved_mask; net.dns = saved_dns;
        return -1;
    }
    return 0;
}

/* ---------------- DNS ---------------- */
#define DNS_REPLY_MAX 512
static uint8_t dns_reply[DNS_REPLY_MAX];
static volatile int dns_got;
static volatile int dns_reply_len;
static volatile uint16_t dns_client_port;

static void handle_dns(const uint8_t *p, uint16_t len) {
    if (len < 12) return;
    int n = len > DNS_REPLY_MAX ? DNS_REPLY_MAX : len;
    memcpy(dns_reply, p, n);
    dns_reply_len = n;
    dns_got = 1;
}

static int dns_skip_name(const uint8_t *msg, int len, int off) {
    int guard = 0;
    while (off < len && guard++ < 128) {
        uint8_t b = msg[off];
        if (b == 0) return off + 1;
        if ((b & 0xC0) == 0xC0) return off + 2;
        off += 1 + b;
    }
    return -1;
}

int net_dns_resolve(const char *name, uint32_t *ip_out) {
    if (!net.present || net.ip == 0 || net.dns == 0) return -1;
    if (!name || !name[0]) return -1;
    uint8_t q[512];
    memset(q, 0, sizeof(q));
    uint16_t id = (uint16_t)((timer_ms() & 0xFFFF) ^ 0x5A5A);
    q[0] = (uint8_t)(id >> 8);
    q[1] = (uint8_t)(id & 0xFF);
    q[2] = 0x01; q[3] = 0x00; /* recursion desired */
    q[4] = 0x00; q[5] = 0x01; /* QDCOUNT = 1 */
    int pos = 12;
    const char *p = name;
    while (*p) {
        const char *dot = strchr(p, '.');
        int lab = dot ? (int)(dot - p) : (int)strlen(p);
        if (lab <= 0 || lab > 63 || pos + 1 + lab + 5 >= (int)sizeof(q)) return -2;
        q[pos++] = (uint8_t)lab;
        memcpy(q + pos, p, (size_t)lab);
        pos += lab;
        if (!dot) break;
        p = dot + 1;
    }
    q[pos++] = 0;
    q[pos++] = 0x00; q[pos++] = 0x01; /* QTYPE A */
    q[pos++] = 0x00; q[pos++] = 0x01; /* QCLASS IN */

    dns_got = 0;
    uint16_t sport = (uint16_t)(udp_ephemeral++);
    if (sport < 40000) sport = 40000;
    dns_client_port = sport;
    if (udp_send_to(net.dns, sport, 53, q, (uint16_t)pos) != 0) {
        dns_client_port = 0;
        return -3;
    }
    uint32_t t0 = timer_ms();
    while ((uint32_t)(timer_ms() - t0) < 2000) {
        net_poll();
        if (dns_got) break;
        hlt();
    }
    dns_client_port = 0;
    if (!dns_got) return -4;
    const uint8_t *r = dns_reply;
    int rlen = dns_reply_len;
    if ((uint16_t)((r[0] << 8) | r[1]) != id) return -5;
    if ((r[3] & 0x0F) != 0) return -6;
    int qd = (r[4] << 8) | r[5];
    int an = (r[6] << 8) | r[7];
    int off = 12;
    for (int i = 0; i < qd; i++) {
        off = dns_skip_name(r, rlen, off);
        if (off < 0) return -7;
        off += 4;
    }
    for (int i = 0; i < an; i++) {
        off = dns_skip_name(r, rlen, off);
        if (off < 0 || off + 10 > rlen) break;
        uint16_t type = (uint16_t)((r[off] << 8) | r[off + 1]);
        uint16_t cls = (uint16_t)((r[off + 2] << 8) | r[off + 3]);
        uint16_t rdlen = (uint16_t)((r[off + 8] << 8) | r[off + 9]);
        off += 10;
        if (off + rdlen > rlen) break;
        if (type == 1 && cls == 1 && rdlen == 4) {
            if (ip_out) *ip_out = ((uint32_t)r[off] << 24) | ((uint32_t)r[off + 1] << 16) |
                                  ((uint32_t)r[off + 2] << 8) | r[off + 3];
            return 0;
        }
        off += rdlen;
    }
    return -8;
}

/* ---------------- UDP demux / IP input ---------------- */
static void handle_udp(uint32_t src_ip, const uint8_t *p, uint16_t len) {
    if (len < 8) return;
    udp_hdr_t u;
    memcpy(&u, p, sizeof(u));
    uint16_t dport = ntohs(u.dst);
    uint16_t ulen = ntohs(u.len);
    if (ulen < 8) return;
    uint16_t plen = (uint16_t)(ulen - 8);
    if ((uint32_t)plen + 8 > len) plen = (uint16_t)(len - 8);
    const uint8_t *payload = p + 8;
    if (dport == 68) handle_dhcp(payload, plen);
    else if (dns_client_port && dport == dns_client_port) handle_dns(payload, plen);
    (void)src_ip;
}

static void handle_ip(const uint8_t *eth_src, const uint8_t *p, uint16_t len) {
    if (len < 20) return;
    ip_hdr_t ip;
    memcpy(&ip, p, sizeof(ip));
    if ((ip.ver_ihl >> 4) != 4) return;
    int ihl = (ip.ver_ihl & 0x0F) * 4;
    if (ihl < 20 || (uint16_t)ihl > len) return;
    if (inet_checksum(p, ihl) != 0) return;
    uint32_t src = ntohl(ip.src);
    uint32_t dst = ntohl(ip.dst);
    if (net.ip && dst != net.ip && dst != 0xFFFFFFFFu) return;
    uint16_t total = ntohs(ip.total_len);
    if (total > len) total = len;
    if (total < (uint16_t)ihl) return;
    arp_update(src, eth_src);
    const uint8_t *payload = p + ihl;
    uint16_t plen = (uint16_t)(total - ihl);
    if (ip.proto == IP_PROTO_ICMP) handle_icmp(src, payload, plen);
    else if (ip.proto == IP_PROTO_UDP) handle_udp(src, payload, plen);
    else if (ip.proto == IP_PROTO_TCP) net_tcp_input(src, dst, payload, plen);
}

static void net_rx_frame(const uint8_t *frame, uint16_t len) {
    if (len < sizeof(eth_hdr_t)) return;
    eth_hdr_t e;
    memcpy(&e, frame, sizeof(e));
    net.rx_packets++;
    net.rx_bytes += len;
    uint16_t type = ntohs(e.type);
    const uint8_t *payload = frame + sizeof(eth_hdr_t);
    uint16_t plen = (uint16_t)(len - sizeof(eth_hdr_t));
    if (type == ETH_TYPE_ARP) handle_arp(payload, plen);
    else if (type == ETH_TYPE_IP) handle_ip(e.src, payload, plen);
}

/* ---------------- public API ---------------- */
void net_poll(void) {
    if (!net.present) return;
    rtl8139_poll();
    net_tcp_timer();
}

int net_is_up(void) { return net.present; }
int net_link_up(void) { return net.present; }

uint32_t net_parse_ip(const char *s) {
    uint32_t parts[4] = { 0, 0, 0, 0 };
    int n = 0;
    if (!s) return 0;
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
    return (parts[0] << 24) | (parts[1] << 16) | (parts[2] << 8) | parts[3];
}

void net_format_ip(uint32_t ip, char *buf, int buflen) {
    ksnprintf(buf, (size_t)buflen, "%u.%u.%u.%u",
              (ip >> 24) & 0xFF, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF);
}

void net_set_static(uint32_t ip, uint32_t gw, uint32_t mask, uint32_t dns) {
    net.ip = ip;
    net.gateway = gw;
    net.netmask = mask;
    net.dns = dns;
    net.dhcp_bound = 0;
}

void net_init(void) {
    memset(&net, 0, sizeof(net));
    memset(arp_cache, 0, sizeof(arp_cache));
    net.ip = 0;
    rtl8139_set_rx_callback(net_rx_frame);
    if (rtl8139_init() != 0) {
        net.present = 0;
        return;
    }
    net.present = 1;
    strncpy(net.driver, rtl8139_name(), sizeof(net.driver) - 1);
    rtl8139_get_mac(our_mac);
    memcpy(net.mac, our_mac, 6);
    kprintf("net: %s mac %02x:%02x:%02x:%02x:%02x:%02x\n", net.driver,
            our_mac[0], our_mac[1], our_mac[2], our_mac[3], our_mac[4], our_mac[5]);

    if (net_dhcp() == 0) {
        char b[16];
        net_format_ip(net.ip, b, sizeof(b));
        kprintf("net: DHCP bound, ip %s\n", b);
    } else {
        /* QEMU user-mode networking defaults. */
        net_set_static(0x0A00020Fu, 0x0A000202u, 0xFFFFFF00u, 0x0A000203u);
        kprintf("net: DHCP failed, using fallback 10.0.2.15/24 gw 10.0.2.2\n");
    }
}
