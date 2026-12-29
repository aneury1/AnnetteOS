#pragma once
#include <stdint.h>

/* Error codes returned by the TCP syscalls (also in user/include/annette.h). */
#define TCP_E_NONIC   -1
#define TCP_E_TIMEOUT -2
#define TCP_E_REFUSED -3
#define TCP_E_NOSLOT  -4
#define TCP_E_CLOSED  -5
#define TCP_E_RESET   -6
#define TCP_E_INVAL   -7
#define TCP_E_IO      -8

/* Blocking client-side TCP API used by kernel/syscall.c. */
int net_tcp_connect(uint32_t ip, uint16_t port, uint32_t timeout_ms);
int net_tcp_send(int handle, const void *data, uint32_t len);
int net_tcp_recv(int handle, void *buf, uint32_t max);
int net_tcp_close(int handle);

/* Internal hooks used by kernel/net/net.c. */
void net_tcp_input(uint32_t src_ip, uint32_t dst_ip, const uint8_t *p, uint16_t len);
void net_tcp_timer(void);
