#pragma once
#include <stdint.h>

typedef struct {
    int present;
    char driver[16];
    uint8_t mac[6];
    uint32_t ip, gateway, netmask, dns;
    int dhcp_bound;
    uint32_t tx_packets, rx_packets, tx_bytes, rx_bytes;
    uint32_t arp_requests, arp_replies;
    uint32_t icmp_echoes;
} net_info_t;

extern net_info_t net;

void net_init(void);
int net_is_up(void);
void net_poll(void);
int net_link_up(void);

uint32_t net_parse_ip(const char *s);
void net_format_ip(uint32_t ip, char *buf, int buflen); /* buf >= 16 */

void net_set_static(uint32_t ip, uint32_t gw, uint32_t mask, uint32_t dns);
int net_dhcp(void);
int net_arp_resolve(uint32_t ip, uint8_t mac_out[6]);
int net_ping(uint32_t ip, int count, void (*cb)(int seq, int ok, uint32_t ms, void *ctx), void *ctx);
int net_dns_resolve(const char *name, uint32_t *ip_out);
int net_udp_send(uint32_t ip, uint16_t sport, uint16_t dport, const void *data, uint16_t len);
int net_ip_send(uint32_t dst_ip, uint8_t proto, const void *payload, uint16_t len);
