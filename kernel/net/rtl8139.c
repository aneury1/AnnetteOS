#include "nic.h"
#include "pci.h"
#include "io.h"
#include "string.h"
#include "kernel.h"

#define RTL_VENDOR 0x10EC
#define RTL_DEVICE 0x8139

/* Register offsets (I/O BAR) */
#define RTL_IDR0     0x00
#define RTL_TSD0     0x10
#define RTL_TSAD0    0x20
#define RTL_RBSTART  0x30
#define RTL_CMD      0x37
#define RTL_CAPR     0x38
#define RTL_CBR      0x3A
#define RTL_IMR      0x3C
#define RTL_ISR      0x3E
#define RTL_TCR      0x40
#define RTL_RCR      0x44
#define RTL_CONFIG1  0x52

#define RTL_RX_RING_SIZE 8192u
#define RTL_RX_BUF_ALLOC (8192u + 1500u + 64u)

static uint16_t io_base;
static uint8_t mac[6];
static uint8_t rx_buf[RTL_RX_BUF_ALLOC] __attribute__((aligned(8192)));
static uint8_t tx_buf[4][2048] __attribute__((aligned(16)));
static int tx_cur;
static uint32_t rx_capr;
static nic_rx_fn rx_cb;
static int rtl_ok;

void rtl8139_set_rx_callback(nic_rx_fn cb) { rx_cb = cb; }
const char *rtl8139_name(void) { return "RTL8139"; }
void rtl8139_get_mac(uint8_t out[6]) { memcpy(out, mac, 6); }

int rtl8139_init(void) {
    pci_dev_t d;
    if (!pci_find(RTL_VENDOR, RTL_DEVICE, &d)) return -1;
    pci_enable_bus_master(&d);

    uint32_t bar0 = pci_bar(&d, 0);
    if (!(pci_read32(d.bus, d.slot, d.func, 0x10) & 1u)) return -1; /* must be I/O BAR */
    io_base = (uint16_t)(bar0 & 0xFFFCu);
    if (!io_base) return -1;

    outb(io_base + RTL_CMD, 0x10); /* software reset */
    for (int i = 0; i < 1000000; i++) {
        if (!(inb(io_base + RTL_CMD) & 0x10)) break;
    }

    for (int i = 0; i < 6; i++) mac[i] = inb(io_base + RTL_IDR0 + i);

    memset(rx_buf, 0, sizeof(rx_buf));
    memset(tx_buf, 0, sizeof(tx_buf));
    rx_capr = 0;
    tx_cur = 0;

    outl(io_base + RTL_RBSTART, (uint32_t)(uintptr_t)rx_buf);
    /* Accept physical/broadcast/multicast/all, 8K ring without wrap, 8K RBLEN=0,
     * unlimited DMA burst (MXDMA=7 << 8). */
    outl(io_base + RTL_RCR, 0x0000070Fu);
    outl(io_base + RTL_TCR, 0x03000700u);
    outw(io_base + RTL_IMR, 0x0000); /* polling mode */
    outw(io_base + RTL_ISR, 0xFFFF);
    outb(io_base + RTL_CMD, 0x0C); /* enable RX + TX */

    rtl_ok = 1;
    rtl8139_poll();
    return 0;
}

int rtl8139_send(const void *frame, uint16_t len) {
    if (!rtl_ok) return -1;
    if (len > 1518) return -1;
    uint16_t wire_len = len < 60 ? 60 : len;
    int i = tx_cur;
    tx_cur = (tx_cur + 1) & 3;

    uint16_t port = (uint16_t)(io_base + RTL_TSD0 + i * 4);
    for (int timeout = 0; timeout < 200000; timeout++) {
        uint32_t st = inl(port);
        if ((st & 0x2000u) || (st & 0x1FFFu) == 0) break;
    }
    memcpy(tx_buf[i], frame, len);
    if (wire_len > len) memset(tx_buf[i] + len, 0, wire_len - len);
    outl(io_base + RTL_TSAD0 + i * 4, (uint32_t)(uintptr_t)tx_buf[i]);
    outl(port, wire_len);
    for (int timeout = 0; timeout < 200000; timeout++) {
        if (inl(port) & 0x2000u) return 0;
    }
    return -1;
}

static void drain_rx(void) {
    static uint8_t frame[1600];
    for (int guard = 0; guard < 64; guard++) {
        uint16_t cbr = inw(io_base + RTL_CBR);
        if ((uint16_t)rx_capr == cbr) break;
        uint32_t off = rx_capr & (RTL_RX_RING_SIZE - 1);
        uint16_t status = (uint16_t)(rx_buf[off] | (rx_buf[off + 1] << 8));
        uint16_t lenfield = (uint16_t)(rx_buf[off + 2] | (rx_buf[off + 3] << 8));
        uint16_t total = (uint16_t)(lenfield & 0x1FFF);
        if (!(status & 1u) || total < 8 || total > 1600) {
            /* Corrupt descriptor: resync read pointer to hardware. */
            rx_capr = cbr;
            outw(io_base + RTL_CAPR, (uint16_t)(rx_capr - 16));
            break;
        }
        uint16_t plen = (uint16_t)(total - 4); /* strip CRC */
        uint32_t start = (off + 4) & (RTL_RX_RING_SIZE - 1);
        uint32_t first = MIN((uint32_t)plen, RTL_RX_RING_SIZE - start);
        memcpy(frame, rx_buf + start, first);
        if (plen > first) memcpy(frame + first, rx_buf, plen - first);
        rx_capr = (rx_capr + 4u + total + 3u) & ~3u;
        rx_capr &= (RTL_RX_RING_SIZE - 1);
        outw(io_base + RTL_CAPR, (uint16_t)(rx_capr - 16));
        if (rx_cb) rx_cb(frame, plen);
    }
}

void rtl8139_poll(void) {
    if (!rtl_ok) return;
    /* Acknowledge any pending interrupt status bits (we poll). */
    uint16_t isr = inw(io_base + RTL_ISR);
    if (isr) outw(io_base + RTL_ISR, isr);
    drain_rx();
}
