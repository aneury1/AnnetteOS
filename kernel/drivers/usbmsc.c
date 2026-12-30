/*
 * Polled xHCI USB mass-storage (Bulk-Only Transport) driver.
 *
 * Supports one USB flash drive / USB disk attached to a root port of an
 * xHCI controller (PCI class 0x0C subclass 0x03 prog-if 0x30).  All USB
 * transfers are issued synchronously and event rings are polled, so no
 * interrupt routing is required.  Disks with 512-byte logical sectors are
 * published through block_register().
 */
#include "usbmsc.h"
#include "block.h"
#include "pci.h"
#include "io.h"
#include "kernel.h"
#include "drivers.h"
#include "string.h"

#define XHCI_CMD_TRBS   64
#define XHCI_EVT_TRBS   64
#define XHCI_EP0_TRBS   32
#define XHCI_BULK_TRBS  32
#define XHCI_BOUNCE     4096
#define XHCI_MAX_PORTS  255
#define XHCI_MAX_SCRATCH 31

/* Capability registers. */
#define CAP_CAPLENGTH   0x00
#define CAP_HCSPARAMS1  0x04
#define CAP_HCSPARAMS2  0x08
#define CAP_HCCPARAMS1  0x10
#define CAP_DBOFF       0x14
#define CAP_RTSOFF      0x18

/* Operational register offsets (relative to operational base). */
#define OP_USBCMD       0x00
#define OP_USBSTS       0x04
#define OP_PAGESIZE     0x08
#define OP_CRCR         0x18
#define OP_DCBAAP       0x30
#define OP_CONFIG       0x38
#define OP_PORTSC(n)    (0x400u + ((n) - 1u) * 0x10u)

#define CMD_RS          (1u << 0)
#define CMD_HCRST       (1u << 1)

#define STS_HCH         (1u << 0)
#define STS_CNR         (1u << 11)
#define STS_HCE         (1u << 12)

#define PORT_CCS        (1u << 0)
#define PORT_PED        (1u << 1)
#define PORT_PR         (1u << 4)
#define PORT_PP         (1u << 9)
#define PORT_SPEED_SHIFT 10
#define PORT_SPEED_MASK (0xFu << 10)
#define PORT_CHANGE_MASK (0x7Fu << 17) /* CSC..CEC (RW1C) */

/* Runtime interrupter 0 offsets from runtime base. */
#define RT_IR0          0x20
#define IR_IMAN         0x00
#define IR_IMOD         0x04
#define IR_ERSTSZ       0x08
#define IR_ERSTBA       0x10
#define IR_ERDP         0x18

/* TRB types. */
#define TRB_NORMAL      1
#define TRB_SETUP       2
#define TRB_DATA        3
#define TRB_STATUS      4
#define TRB_LINK        6
#define TRB_ENABLE_SLOT 9
#define TRB_DISABLE_SLOT 10
#define TRB_ADDRESS_DEV 11
#define TRB_CONFIG_EP   12
#define TRB_EVALUATE    13
#define TRB_TRANSFER_EVT 32
#define TRB_CMD_EVT     33

/* TRB control bits. */
#define TRB_CYCLE       (1u << 0)
#define TRB_TC          (1u << 1)
#define TRB_CHAIN       (1u << 4)
#define TRB_IOC         (1u << 5)
#define TRB_IDT         (1u << 6)
#define TRB_DIR_IN      (1u << 16)

/* Endpoint context types. */
#define EP_TYPE_BULK_OUT 2
#define EP_TYPE_CTRL     4
#define EP_TYPE_BULK_IN  6

typedef struct __attribute__((packed)) {
    uint64_t param;
    uint32_t status;
    uint32_t control;
} xhci_trb_t;

typedef struct __attribute__((packed)) {
    uint64_t base;
    uint32_t size;
    uint32_t reserved;
} xhci_erst_t;

typedef struct {
    xhci_trb_t *ring;
    uint32_t size;
    uint32_t idx;
    uint32_t cycle;
} xhci_ring_t;

typedef struct {
    int present;
    int slot;
    int port;
    uint32_t speed;
    uint32_t sectors;
    uint8_t bulk_in_dci;
    uint8_t bulk_out_dci;
    uint16_t bulk_in_mps;
    uint16_t bulk_out_mps;
    uint8_t max_burst;
    uint32_t tag;
    xhci_ring_t ep0;
    xhci_ring_t bin;
    xhci_ring_t bout;
    char model[41];
} usb_unit_t;

static volatile uint8_t *g_base;
static uint32_t g_op;
static uint32_t g_rt;
static uint32_t g_db;
static uint32_t g_ctx_size;
static uint32_t g_max_slots;
static uint32_t g_max_ports;
static int g_ready;

static uint64_t g_dcbaa[256] __attribute__((aligned(64)));
static uint8_t g_dev_ctx[4096] __attribute__((aligned(64)));
static uint8_t g_in_ctx[4096] __attribute__((aligned(64)));
static xhci_trb_t g_cmd_ring[XHCI_CMD_TRBS] __attribute__((aligned(64)));
static xhci_trb_t g_evt_ring[XHCI_EVT_TRBS] __attribute__((aligned(64)));
static xhci_trb_t g_ep0_ring[XHCI_EP0_TRBS] __attribute__((aligned(64)));
static xhci_trb_t g_bin_ring[XHCI_BULK_TRBS] __attribute__((aligned(64)));
static xhci_trb_t g_bout_ring[XHCI_BULK_TRBS] __attribute__((aligned(64)));
static xhci_erst_t g_erst[1] __attribute__((aligned(64)));
static uint64_t g_scratch_ptrs[XHCI_MAX_SCRATCH] __attribute__((aligned(64)));
static uint8_t g_scratch_buf[XHCI_MAX_SCRATCH][4096] __attribute__((aligned(4096)));
static uint8_t g_bounce[XHCI_BOUNCE] __attribute__((aligned(4096)));
static uint8_t g_cbw[32] __attribute__((aligned(64)));
static uint8_t g_csw[16] __attribute__((aligned(64)));
static uint8_t g_cfg_buf[1024] __attribute__((aligned(64)));
static uint8_t g_dev_desc[32] __attribute__((aligned(64)));

static xhci_ring_t g_cmd;
static uint32_t g_evt_idx;
static uint32_t g_evt_cycle;
static usb_unit_t g_unit;
static int g_registered;

static inline uint32_t xr32(uint32_t off) {
    return *(volatile uint32_t *)(g_base + off);
}

static inline void xw32(uint32_t off, uint32_t v) {
    *(volatile uint32_t *)(g_base + off) = v;
}

static inline uint16_t rd16le(const uint8_t *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t rd32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint32_t rd32be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static inline void wr32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static inline void wr16be(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static inline void wr32be(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void xw64(uint32_t off, uint64_t v) {
    xw32(off, (uint32_t)v);
    xw32(off + 4, (uint32_t)(v >> 32));
}

static int wait_mask(uint32_t off, uint32_t mask, uint32_t want,
                     uint32_t timeout_ms) {
    uint32_t start = timer_ms();
    for (;;) {
        if ((xr32(off) & mask) == want) return 0;
        if ((uint32_t)(timer_ms() - start) >= timeout_ms) return -1;
        cpu_pause();
    }
}

static void ring_reset(xhci_ring_t *r, xhci_trb_t *mem, uint32_t count) {
    memset(mem, 0, count * sizeof(xhci_trb_t));
    r->ring = mem;
    r->size = count;
    r->idx = 0;
    r->cycle = 1;
}

static uint32_t ring_enqueue(xhci_ring_t *r, uint64_t param, uint32_t status,
                             uint32_t control) {
    /* The last entry of every ring is a Link TRB back to the first entry. */
    if (r->idx >= r->size - 1u) {
        xhci_trb_t *link = &r->ring[r->size - 1u];
        link->param = (uint64_t)(uintptr_t)r->ring;
        link->status = 0;
        link->control = (TRB_LINK << 10) | TRB_TC | (r->cycle & 1u);
        r->idx = 0;
        r->cycle ^= 1u;
        __sync_synchronize();
    }
    xhci_trb_t *t = &r->ring[r->idx];
    uint64_t addr = (uint64_t)(uintptr_t)t;
    t->param = param;
    t->status = status;
    t->control = (control & ~TRB_CYCLE) | (r->cycle & 1u);
    r->idx++;
    __sync_synchronize();
    return (uint32_t)addr;
}

static void doorbell(uint32_t target, uint32_t value) {
    __sync_synchronize();
    xw32(g_db + target * 4u, value);
}

static int event_pop(xhci_trb_t *out) {
    volatile xhci_trb_t *t = &g_evt_ring[g_evt_idx];
    uint32_t ctrl = t->control;
    if ((ctrl & TRB_CYCLE) != g_evt_cycle) return 0;
    out->param = t->param;
    out->status = t->status;
    out->control = ctrl;
    g_evt_idx++;
    if (g_evt_idx >= XHCI_EVT_TRBS) {
        g_evt_idx = 0;
        g_evt_cycle ^= 1u;
    }
    uint32_t erdp = (uint32_t)(uintptr_t)&g_evt_ring[g_evt_idx];
    xw64(g_rt + RT_IR0 + IR_ERDP, (uint64_t)erdp | 8u);
    __sync_synchronize();
    return 1;
}

static int wait_event(uint32_t want_type, uint32_t want_trb,
                      xhci_trb_t *out, uint32_t timeout_ms) {
    uint32_t start = timer_ms();
    xhci_trb_t ev;
    for (;;) {
        while (event_pop(&ev)) {
            uint32_t type = (ev.control >> 10) & 0x3Fu;
            if (type != want_type) continue; /* ignore port change events */
            if (want_trb && ev.param != want_trb) continue;
            *out = ev;
            return 0;
        }
        if ((uint32_t)(timer_ms() - start) >= timeout_ms) return -1;
        cpu_pause();
    }
}

static int xhci_command(uint32_t type, uint32_t slot, uint64_t param,
                        uint32_t *slot_out) {
    uint32_t control = (type << 10) | ((slot & 0xFFu) << 24);
    uint32_t trb = ring_enqueue(&g_cmd, param, 0, control);
    doorbell(0, 0);
    xhci_trb_t ev;
    if (wait_event(TRB_CMD_EVT, trb, &ev, 3000) != 0) {
        kprintf("xhci: command %u timed out\n", type);
        return -1;
    }
    uint32_t code = ev.status >> 24;
    if (slot_out) *slot_out = (ev.control >> 24) & 0xFFu;
    if (code != 1) {
        kprintf("xhci: command %u failed (code %u)\n", type, code);
        return -1;
    }
    return 0;
}

static int ep0_transfer(usb_unit_t *u, uint8_t req_type, uint8_t req,
                        uint16_t value, uint16_t index, void *data,
                        uint16_t len) {
    int dir_in = (req_type & 0x80) != 0;
    if (len > XHCI_BOUNCE) return -1;
    if (len && !dir_in) memcpy(g_bounce, data, len);

    uint32_t trt = len ? (dir_in ? 2u : 1u) : 0u;
    uint64_t setup = (uint64_t)req_type |
                     ((uint64_t)req << 8) |
                     ((uint64_t)value << 16) |
                     ((uint64_t)index << 32) |
                     ((uint64_t)len << 48);

    ring_enqueue(&u->ep0, setup, 8,
                 (TRB_SETUP << 10) | (trt << 16) | TRB_IDT | TRB_CHAIN);
    if (len) {
        ring_enqueue(&u->ep0, (uint64_t)(uintptr_t)g_bounce, len,
                     (TRB_DATA << 10) | (dir_in ? TRB_DIR_IN : 0) | TRB_CHAIN);
    }
    uint32_t status_dir = (!len || !dir_in) ? TRB_DIR_IN : 0;
    uint32_t status_trb = ring_enqueue(&u->ep0, 0, 0,
                                       (TRB_STATUS << 10) | status_dir | TRB_IOC);
    doorbell((uint32_t)u->slot, 1);

    xhci_trb_t ev;
    if (wait_event(TRB_TRANSFER_EVT, status_trb, &ev, 3000) != 0) {
        kprintf("xhci: ep0 control transfer timed out\n");
        return -1;
    }
    uint32_t code = ev.status >> 24;
    if (code != 1 && code != 13) {
        kprintf("xhci: ep0 control transfer failed (code %u)\n", code);
        return -1;
    }
    if (len && dir_in) memcpy(data, g_bounce, len);
    return 0;
}

static int bulk_transfer(usb_unit_t *u, int dir_in, const void *out_data,
                         void *in_data, uint32_t len) {
    if (len == 0) return 0;
    if (len > XHCI_BOUNCE) return -1;
    if (dir_in) {
        memset(g_bounce, 0, len);
    } else {
        memcpy(g_bounce, out_data, len);
    }
    xhci_ring_t *r = dir_in ? &u->bin : &u->bout;
    uint8_t dci = dir_in ? u->bulk_in_dci : u->bulk_out_dci;
    uint32_t trb = ring_enqueue(r, (uint64_t)(uintptr_t)g_bounce, len,
                                (TRB_NORMAL << 10) | TRB_IOC);
    doorbell((uint32_t)u->slot, dci);

    xhci_trb_t ev;
    if (wait_event(TRB_TRANSFER_EVT, trb, &ev, 5000) != 0) {
        kprintf("xhci: bulk transfer timed out\n");
        return -1;
    }
    uint32_t code = ev.status >> 24;
    if (code != 1 && code != 13) {
        kprintf("xhci: bulk transfer failed (code %u)\n", code);
        return -1;
    }
    if (dir_in) memcpy(in_data, g_bounce, len);
    return 0;
}

static uint32_t *input_ctx(uint32_t index) {
    return (uint32_t *)(g_in_ctx + index * g_ctx_size);
}

static int xhci_address_device(usb_unit_t *u) {
    memset(g_dev_ctx, 0, sizeof(g_dev_ctx));
    memset(g_in_ctx, 0, sizeof(g_in_ctx));
    g_dcbaa[u->slot] = (uint64_t)(uintptr_t)g_dev_ctx;
    ring_reset(&u->ep0, g_ep0_ring, XHCI_EP0_TRBS);

    uint16_t mps = u->speed >= 4 ? 512 : (u->speed == 3 ? 64 : 8);
    uint32_t *icc = input_ctx(0);
    icc[0] = 0;
    icc[1] = 1u | (1u << 1); /* add slot and EP0 contexts */
    uint32_t *slot = input_ctx(1);
    slot[0] = ((uint32_t)u->speed << 20) | (1u << 27);
    slot[1] = ((uint32_t)u->port) << 16;
    uint32_t *ep0 = input_ctx(2);
    ep0[0] = 0;
    ep0[1] = (EP_TYPE_CTRL << 3) | (3u << 1) | ((uint32_t)mps << 16);
    ep0[2] = (uint32_t)(uintptr_t)g_ep0_ring | 1u;
    ep0[3] = 0;
    ep0[4] = 8;
    __sync_synchronize();
    if (xhci_command(TRB_ADDRESS_DEV, (uint32_t)u->slot,
                     (uint64_t)(uintptr_t)g_in_ctx, 0) != 0) return -1;
    return 0;
}

static int xhci_read_descriptors(usb_unit_t *u) {
    uint8_t *dd = g_dev_desc;
    memset(dd, 0, sizeof(g_dev_desc));
    if (ep0_transfer(u, 0x80, 6, 0x0100, 0, dd, 8) != 0) return -1;
    if (dd[0] < 8 || dd[1] != 1) return -1;
    if (ep0_transfer(u, 0x80, 6, 0x0100, 0, dd, 18) != 0) return -1;
    if (dd[0] < 18 || dd[1] != 1) return -1;

    memset(g_cfg_buf, 0, sizeof(g_cfg_buf));
    if (ep0_transfer(u, 0x80, 6, 0x0200, 0, g_cfg_buf, 9) != 0) return -1;
    uint16_t total = rd16le(g_cfg_buf + 2);
    if (total < 9 || total > sizeof(g_cfg_buf)) return -1;
    if (ep0_transfer(u, 0x80, 6, 0x0200, 0, g_cfg_buf, total) != 0) return -1;

    uint8_t cfg_value = g_cfg_buf[5];
    uint8_t in_ep = 0, out_ep = 0;
    uint16_t in_mps = 0, out_mps = 0;
    uint8_t max_burst = 0;
    int bot_iface = 0;
    uint32_t off = 0;
    while (off + 2 <= total) {
        uint8_t blen = g_cfg_buf[off];
        uint8_t dtype = g_cfg_buf[off + 1];
        if (blen < 2 || off + blen > total) break;
        if (dtype == 4 && blen >= 9) {
            bot_iface = (g_cfg_buf[off + 5] == 8 &&
                         g_cfg_buf[off + 6] == 6 &&
                         g_cfg_buf[off + 7] == 0x50);
        } else if (dtype == 5 && blen >= 7 && bot_iface) {
            uint8_t addr = g_cfg_buf[off + 2];
            uint8_t attr = g_cfg_buf[off + 3];
            if ((attr & 3u) == 2u) {
                uint16_t mps = rd16le(g_cfg_buf + off + 4) & 0x7FFu;
                if ((addr & 0x80) && !in_ep) {
                    in_ep = addr & 0x0Fu;
                    in_mps = mps;
                } else if (!(addr & 0x80) && !out_ep) {
                    out_ep = addr & 0x0Fu;
                    out_mps = mps;
                }
            }
        } else if (dtype == 0x30 && blen >= 6 && bot_iface) {
            max_burst = g_cfg_buf[off + 2];
        }
        off += blen;
    }
    if (!in_ep || !out_ep || !in_mps || !out_mps) {
        kprintf("xhci: no bulk-only interface found\n");
        return -1;
    }

    if (ep0_transfer(u, 0x00, 9, cfg_value, 0, 0, 0) != 0) return -1;

    u->bulk_in_dci = (uint8_t)(in_ep * 2 + 1);
    u->bulk_out_dci = (uint8_t)(out_ep * 2);
    u->bulk_in_mps = in_mps;
    u->bulk_out_mps = out_mps;
    u->max_burst = max_burst;
    ring_reset(&u->bin, g_bin_ring, XHCI_BULK_TRBS);
    ring_reset(&u->bout, g_bout_ring, XHCI_BULK_TRBS);

    memset(g_in_ctx, 0, sizeof(g_in_ctx));
    uint32_t *icc = input_ctx(0);
    uint32_t dci_in = u->bulk_in_dci;
    uint32_t dci_out = u->bulk_out_dci;
    uint32_t max_dci = dci_in > dci_out ? dci_in : dci_out;
    if (max_dci < 1) max_dci = 1;
    icc[0] = 0;
    icc[1] = 1u | (1u << dci_in) | (1u << dci_out);
    uint32_t *slot = input_ctx(1);
    slot[0] = ((uint32_t)u->speed << 20) | (max_dci << 27);
    slot[1] = ((uint32_t)u->port) << 16;

    uint32_t *epi = input_ctx(dci_in + 1);
    epi[0] = 0;
    epi[1] = (EP_TYPE_BULK_IN << 3) | (3u << 1) |
             ((uint32_t)u->max_burst << 8) | ((uint32_t)in_mps << 16);
    epi[2] = (uint32_t)(uintptr_t)g_bin_ring | 1u;
    epi[3] = 0;
    epi[4] = in_mps;
    uint32_t *epo = input_ctx(dci_out + 1);
    epo[0] = 0;
    epo[1] = (EP_TYPE_BULK_OUT << 3) | (3u << 1) |
             ((uint32_t)u->max_burst << 8) | ((uint32_t)out_mps << 16);
    epo[2] = (uint32_t)(uintptr_t)g_bout_ring | 1u;
    epo[3] = 0;
    epo[4] = out_mps;
    __sync_synchronize();
    if (xhci_command(TRB_CONFIG_EP, (uint32_t)u->slot,
                     (uint64_t)(uintptr_t)g_in_ctx, 0) != 0) return -1;
    return 0;
}

static int bot_command(usb_unit_t *u, const uint8_t *cb, uint8_t cb_len,
                       int dir_in, void *data, uint32_t len) {
    memset(g_cbw, 0, 31);
    wr32le(g_cbw + 0, 0x43425355u);
    u->tag++;
    if (u->tag == 0) u->tag = 1;
    wr32le(g_cbw + 4, u->tag);
    wr32le(g_cbw + 8, len);
    g_cbw[12] = dir_in ? 0x80 : 0x00;
    g_cbw[13] = 0;
    g_cbw[14] = cb_len;
    memcpy(g_cbw + 15, cb, cb_len);

    if (bulk_transfer(u, 0, g_cbw, 0, 31) != 0) return -1;
    if (len) {
        if (bulk_transfer(u, dir_in ? 1 : 0, dir_in ? 0 : data,
                          dir_in ? data : 0, len) != 0) return -1;
    }
    memset(g_csw, 0, 13);
    if (bulk_transfer(u, 1, 0, g_csw, 13) != 0) return -1;
    if (rd32le(g_csw) != 0x53425355u) return -1;
    if (rd32le(g_csw + 4) != u->tag) return -1;
    if (g_csw[12] != 0) return -1;
    return 0;
}

static void trim_copy(char *dst, const uint8_t *src, size_t max) {
    while (max > 0 && (src[max - 1] == ' ' || src[max - 1] == 0)) max--;
    if (max > 40) max = 40;
    memcpy(dst, src, max);
    dst[max] = 0;
}

static int scsi_identify(usb_unit_t *u, uint32_t *sectors_out) {
    uint8_t inq_cb[6] = { 0x12, 0, 0, 0, 36, 0 };
    uint8_t inq[36];
    strcpy(u->model, "USB disk");
    if (bot_command(u, inq_cb, 6, 1, inq, 36) == 0) {
        trim_copy(u->model, inq + 8, 8);
        size_t vl = strlen(u->model);
        if (vl < 40) {
            trim_copy(u->model + vl, inq + 16, 16);
            if (vl && u->model[vl - 1]) {
                /* put a separator between vendor and product */
                memmove(u->model + vl + 1, u->model + vl, strlen(u->model + vl) + 1);
                u->model[vl] = ' ';
            }
        }
    }

    uint8_t tur_cb[6] = { 0, 0, 0, 0, 0, 0 };
    for (int i = 0; i < 3; i++) {
        if (bot_command(u, tur_cb, 6, 0, 0, 0) == 0) break;
        timer_sleep_ms(20);
    }

    uint8_t cap_cb[10] = { 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    uint8_t cap[8];
    memset(cap, 0, sizeof(cap));
    if (bot_command(u, cap_cb, 10, 1, cap, 8) != 0) return -1;
    uint32_t last_lba = rd32be(cap);
    uint32_t block_len = rd32be(cap + 4);
    if (block_len != 512) {
        kprintf("usb: unsupported block size %u\n", block_len);
        return -1;
    }
    uint64_t sectors = (uint64_t)last_lba + 1;
    if (sectors > 0xFFFFFFFFull) sectors = 0xFFFFFFFFull;
    if (sectors == 0) return -1;
    *sectors_out = (uint32_t)sectors;
    return 0;
}

static int scsi_rw(usb_unit_t *u, uint32_t lba, uint32_t count, void *buf,
                   int write) {
    uint8_t *p = (uint8_t *)buf;
    while (count > 0) {
        uint32_t chunk = count > 8u ? 8u : count;
        uint8_t cb[10];
        memset(cb, 0, sizeof(cb));
        cb[0] = write ? 0x2A : 0x28;
        wr32be(cb + 2, lba);
        wr16be(cb + 7, (uint16_t)chunk);
        uint32_t bytes = chunk * 512u;
        if (bot_command(u, cb, 10, write ? 0 : 1, p, bytes) != 0) return -1;
        lba += chunk;
        p += bytes;
        count -= chunk;
    }
    return 0;
}

static int usb_read_unit(int unit, uint32_t lba, uint32_t count, void *buf) {
    if (unit != 0 || !g_unit.present) return -1;
    return scsi_rw(&g_unit, lba, count, buf, 0);
}

static int usb_write_unit(int unit, uint32_t lba, uint32_t count,
                          const void *buf) {
    if (unit != 0 || !g_unit.present) return -1;
    return scsi_rw(&g_unit, lba, count, (void *)buf, 1);
}

static int usb_flush_unit(int unit) {
    if (unit != 0 || !g_unit.present) return -1;
    uint8_t cb[10];
    memset(cb, 0, sizeof(cb));
    cb[0] = 0x35; /* SYNCHRONIZE CACHE(10) */
    return bot_command(&g_unit, cb, 10, 0, 0, 0);
}

static int xhci_reset_port(int port, uint32_t *speed_out) {
    uint32_t off = g_op + OP_PORTSC(port);
    uint32_t p = xr32(off);
    if (!(p & PORT_CCS)) return -1;
    if (!(p & PORT_PP)) {
        xw32(off, p | PORT_PP);
        timer_sleep_ms(20);
        p = xr32(off);
    }
    xw32(off, p | PORT_PR | PORT_CHANGE_MASK);
    uint32_t start = timer_ms();
    for (;;) {
        p = xr32(off);
        if (!(p & PORT_CCS)) return -1;
        if (!(p & PORT_PR) && (p & PORT_PED)) break;
        if ((uint32_t)(timer_ms() - start) >= 1000) return -1;
        cpu_pause();
    }
    xw32(off, p | PORT_CHANGE_MASK);
    uint32_t speed = (p & PORT_SPEED_MASK) >> PORT_SPEED_SHIFT;
    if (speed == 0) return -1;
    *speed_out = speed;
    timer_sleep_ms(10);
    return 0;
}

static int xhci_find_port(void) {
    for (int port = 1; port <= (int)g_max_ports && port <= XHCI_MAX_PORTS;
         port++) {
        uint32_t off = g_op + OP_PORTSC((uint32_t)port);
        uint32_t p = xr32(off);
        if (!(p & PORT_CCS)) continue;
        uint32_t speed = 0;
        if (xhci_reset_port(port, &speed) != 0) continue;
        uint32_t slot = 0;
        if (xhci_command(TRB_ENABLE_SLOT, 0, 0, &slot) != 0) continue;
        if (slot == 0) continue;

        memset(&g_unit, 0, sizeof(g_unit));
        g_unit.slot = (int)slot;
        g_unit.port = port;
        g_unit.speed = speed;

        if (xhci_address_device(&g_unit) != 0) {
            xhci_command(TRB_DISABLE_SLOT, slot, 0, 0);
            continue;
        }
        if (xhci_read_descriptors(&g_unit) != 0) {
            xhci_command(TRB_DISABLE_SLOT, slot, 0, 0);
            continue;
        }
        uint32_t sectors = 0;
        if (scsi_identify(&g_unit, &sectors) != 0) {
            xhci_command(TRB_DISABLE_SLOT, slot, 0, 0);
            continue;
        }
        g_unit.sectors = sectors;
        g_unit.present = 1;
        return 0;
    }
    return -1;
}

static int xhci_controller_init(const pci_dev_t *dev) {
    pci_enable_bus_master(dev);
    pci_enable_mem(dev);
    uint32_t raw = pci_read32(dev->bus, dev->slot, dev->func, 0x10);
    if (raw & 1u) return -1;
    uint64_t bar = raw & ~0xFu;
    if (((raw >> 1) & 3u) == 2u) {
        uint32_t hi = pci_read32(dev->bus, dev->slot, dev->func, 0x14);
        bar |= ((uint64_t)hi << 32);
    }
    if (!bar || (bar >> 32)) return -1;
    g_base = (volatile uint8_t *)(uintptr_t)(uint32_t)bar;

    uint32_t caplen = *(volatile uint8_t *)(g_base + CAP_CAPLENGTH);
    if (caplen < 0x20 || caplen > 0xFF) return -1;
    g_op = caplen;
    uint32_t hcsp1 = xr32(CAP_HCSPARAMS1);
    g_max_slots = hcsp1 & 0xFFu;
    g_max_ports = (hcsp1 >> 24) & 0xFFu;
    g_ctx_size = (xr32(CAP_HCCPARAMS1) & (1u << 2)) ? 64u : 32u;
    g_db = xr32(CAP_DBOFF);
    g_rt = xr32(CAP_RTSOFF);
    if (!g_max_slots || !g_max_ports || !g_db || !g_rt) return -1;
    uint32_t hcsp2 = xr32(CAP_HCSPARAMS2);
    uint32_t nscratch = (hcsp2 >> 21) & 0x1Fu;
    if (nscratch > XHCI_MAX_SCRATCH) nscratch = XHCI_MAX_SCRATCH;

    uint32_t cmd = xr32(g_op + OP_USBCMD);
    xw32(g_op + OP_USBCMD, cmd & ~CMD_RS);
    wait_mask(g_op + OP_USBSTS, STS_HCH, STS_HCH, 1000);
    xw32(g_op + OP_USBCMD, xr32(g_op + OP_USBCMD) | CMD_HCRST);
    uint32_t start = timer_ms();
    while ((xr32(g_op + OP_USBCMD) & CMD_HCRST) ||
           (xr32(g_op + OP_USBSTS) & STS_CNR)) {
        if ((uint32_t)(timer_ms() - start) >= 2000) return -1;
        cpu_pause();
    }

    xw32(g_op + OP_CONFIG, g_max_slots & 0xFFu);
    memset(g_dcbaa, 0, sizeof(g_dcbaa));
    if (nscratch) {
        for (uint32_t i = 0; i < nscratch; i++) {
            memset(g_scratch_buf[i], 0, 4096);
            g_scratch_ptrs[i] = (uint64_t)(uintptr_t)g_scratch_buf[i];
        }
        g_dcbaa[0] = (uint64_t)(uintptr_t)g_scratch_ptrs;
    }
    xw64(g_op + OP_DCBAAP, (uint64_t)(uintptr_t)g_dcbaa);

    memset(g_evt_ring, 0, sizeof(g_evt_ring));
    g_evt_idx = 0;
    g_evt_cycle = 1;
    memset(g_erst, 0, sizeof(g_erst));
    g_erst[0].base = (uint64_t)(uintptr_t)g_evt_ring;
    g_erst[0].size = XHCI_EVT_TRBS;
    xw32(g_rt + RT_IR0 + IR_IMOD, 0);
    xw32(g_rt + RT_IR0 + IR_IMAN, 0);
    xw32(g_rt + RT_IR0 + IR_ERSTSZ, 1);
    xw64(g_rt + RT_IR0 + IR_ERSTBA, (uint64_t)(uintptr_t)g_erst);
    xw64(g_rt + RT_IR0 + IR_ERDP, (uint64_t)(uintptr_t)g_evt_ring | 8u);

    ring_reset(&g_cmd, g_cmd_ring, XHCI_CMD_TRBS);
    xw64(g_op + OP_CRCR, (uint64_t)(uintptr_t)g_cmd_ring | 1u);
    __sync_synchronize();
    xw32(g_op + OP_USBCMD, CMD_RS);
    if (wait_mask(g_op + OP_USBSTS, STS_HCH, 0, 2000) != 0) return -1;
    return 0;
}

void usb_storage_probe(void) {
    if (g_registered) return;
    for (int idx = 0; idx < 4; idx++) {
        pci_dev_t dev;
        if (!pci_find_class(0x0C, 0x03, idx, &dev)) break;
        if (dev.prog_if != 0x30) continue; /* xHCI only */
        if (xhci_controller_init(&dev) != 0) continue;
        g_ready = 1;
        if (xhci_find_port() != 0) {
            kprintf("xhci: no USB mass-storage device found\n");
            continue;
        }
        const char *model = g_unit.model[0] ? g_unit.model : "USB disk";
        int r = block_register("USB", model, g_unit.sectors, 1,
                               usb_read_unit, usb_write_unit,
                               usb_flush_unit, 0);
        if (r >= 0) {
            g_registered = 1;
            return;
        }
    }
    UNUSED(g_ready);
}
