#pragma once
#include <stdint.h>

typedef void (*nic_rx_fn)(const uint8_t *frame, uint16_t len);

void rtl8139_set_rx_callback(nic_rx_fn cb);
int rtl8139_init(void);                       /* 0 on success */
int rtl8139_send(const void *frame, uint16_t len);
void rtl8139_poll(void);
void rtl8139_get_mac(uint8_t mac[6]);
const char *rtl8139_name(void);
