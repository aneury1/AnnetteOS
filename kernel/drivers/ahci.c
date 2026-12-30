/*
 * Polled AHCI (SATA) block driver.
 *
 * Supports up to two AHCI controllers and publishes each attached ATA disk
 * through block_register().  Transfers use a single shared command list/FIS/
 * command-table/bounce buffer because the kernel issues disk I/O synchronously
 * from one thread of execution.
 */
#include "ahci.h"
#include "block.h"
#include "pci.h"
#include "io.h"
#include "kernel.h"
#include "drivers.h"
#include "string.h"

#define AHCI_MAX_CTRLS   2
#define AHCI_MAX_PORTS   16
#define AHCI_BOUNCE_SECS 8

#define AHCI_GHC        0x04
#define AHCI_PI         0x0C
#define AHCI_PORT_BASE  0x100
#define AHCI_PORT_SIZE  0x80

#define PX_CLB          0x00
#define PX_CLBU         0x04
#define PX_FB           0x08
#define PX_FBU          0x0C
#define PX_IS           0x10
#define PX_IE           0x14
#define PX_CMD          0x18
#define PX_TFD          0x20
#define PX_SIG          0x24
#define PX_SSTS         0x28
#define PX_SERR         0x30
#define PX_CI           0x38

#define PX_CMD_ST       (1u << 0)
#define PX_CMD_SUD      (1u << 1)
#define PX_CMD_POD      (1u << 2)
#define PX_CMD_FRE      (1u << 4)
#define PX_CMD_FR       (1u << 14)
#define PX_CMD_CR       (1u << 15)

#define PX_IS_TFES      (1u << 30)
#define PX_IS_HBDS      (1u << 29)
#define PX_IS_HBFS      (1u << 28)
#define PX_IS_IFS       (1u << 27)
#define PX_IS_INFS      (1u << 26)
#define PX_IS_OFS       (1u << 25)
#define PX_IS_IPMS      (1u << 23)
#define PX_IS_PRCS      (1u << 22)
#define PX_IS_ERRORS    (PX_IS_TFES | PX_IS_HBDS | PX_IS_HBFS | PX_IS_IFS | \
                         PX_IS_INFS | PX_IS_OFS | PX_IS_IPMS | PX_IS_PRCS)

#define ATA_CMD_READ_DMA_EXT   0x25
#define ATA_CMD_WRITE_DMA_EXT  0x35
#define ATA_CMD_FLUSH_EXT      0xEA
#define ATA_CMD_IDENTIFY       0xEC

typedef struct __attribute__((packed)) {
    uint32_t opts;      /* CFL bits 0-4, Write bit 6, PRDTL bits 16-31 */
    uint32_t prdbc;
    uint32_t ctba;
    uint32_t ctbau;
    uint32_t reserved[4];
} ahci_cmd_hdr_t;

typedef struct __attribute__((packed)) {
    uint32_t dba;
    uint32_t dbau;
    uint32_t reserved;
    uint32_t dbc;       /* bits 0-21 byte count - 1, bit 31 interrupt */
} ahci_prdt_t;

typedef struct __attribute__((packed)) {
    uint8_t cfis[64];
    uint8_t acmd[16];
    uint8_t reserved[48];
    ahci_prdt_t prdt[2];
} ahci_cmd_table_t;

typedef struct {
    int present;
    volatile uint8_t *port;
    uint32_t sectors;
    char model[41];
} ahci_unit_t;

static uint8_t g_cmd_list[1024] __attribute__((aligned(1024)));
static uint8_t g_fis[256] __attribute__((aligned(256)));
static ahci_cmd_table_t g_cmd_table __attribute__((aligned(128)));
static uint8_t g_bounce[AHCI_BOUNCE_SECS * 512] __attribute__((aligned(4096)));
static ahci_unit_t g_units[AHCI_MAX_CTRLS * AHCI_MAX_PORTS];
static int g_unit_count;

static inline uint32_t r32(volatile uint8_t *base, uint32_t off) {
    return *(volatile uint32_t *)(base + off);
}

static inline void w32(volatile uint8_t *base, uint32_t off, uint32_t v) {
    *(volatile uint32_t *)(base + off) = v;
}

static int ahci_wait_clear(volatile uint8_t *base, uint32_t off,
                           uint32_t mask, uint32_t timeout_ms) {
    uint32_t start = timer_ms();
    while (r32(base, off) & mask) {
        if ((uint32_t)(timer_ms() - start) >= timeout_ms) return -1;
        cpu_pause();
    }
    return 0;
}

static int ahci_wait_set(volatile uint8_t *base, uint32_t off,
                         uint32_t mask, uint32_t timeout_ms) {
    uint32_t start = timer_ms();
    while ((r32(base, off) & mask) != mask) {
        if ((uint32_t)(timer_ms() - start) >= timeout_ms) return -1;
        cpu_pause();
    }
    return 0;
}

static int ahci_port_start(volatile uint8_t *p) {
    uint32_t cmd = r32(p, PX_CMD);
    w32(p, PX_CMD, cmd & ~(PX_CMD_ST | PX_CMD_FRE));
    if (ahci_wait_clear(p, PX_CMD, PX_CMD_CR | PX_CMD_FR, 500) != 0) return -1;

    w32(p, PX_CLB, (uint32_t)(uintptr_t)g_cmd_list);
    w32(p, PX_CLBU, 0);
    w32(p, PX_FB, (uint32_t)(uintptr_t)g_fis);
    w32(p, PX_FBU, 0);
    w32(p, PX_SERR, 0xFFFFFFFFu);
    w32(p, PX_IS, 0xFFFFFFFFu);
    w32(p, PX_IE, 0);

    /* Power on and spin up the device, then enable FIS reception and start. */
    cmd = r32(p, PX_CMD);
    cmd |= PX_CMD_POD;
    w32(p, PX_CMD, cmd);
    cmd = r32(p, PX_CMD);
    cmd |= PX_CMD_FRE;
    w32(p, PX_CMD, cmd);
    cmd = r32(p, PX_CMD);
    cmd |= PX_CMD_ST;
    w32(p, PX_CMD, cmd);
    if (ahci_wait_set(p, PX_CMD, PX_CMD_FR | PX_CMD_CR, 500) != 0) return -1;
    return 0;
}

static int ahci_wait_cmd(volatile uint8_t *p, uint32_t timeout_ms) {
    uint32_t start = timer_ms();
    for (;;) {
        uint32_t ci = r32(p, PX_CI);
        uint32_t is = r32(p, PX_IS);
        if (is & PX_IS_ERRORS) {
            w32(p, PX_IS, 0xFFFFFFFFu);
            return -1;
        }
        if (!(ci & 1u)) {
            uint32_t tfd = r32(p, PX_TFD);
            w32(p, PX_IS, 0xFFFFFFFFu);
            if ((tfd & 0x01u) || (tfd & 0x20u)) return -1;
            return 0;
        }
        if ((uint32_t)(timer_ms() - start) >= timeout_ms) {
            w32(p, PX_IS, 0xFFFFFFFFu);
            return -1;
        }
        cpu_pause();
    }
}

static void ahci_build_cfis(uint8_t cmd, uint32_t lba, uint32_t count) {
    memset(g_cmd_table.cfis, 0, 64);
    g_cmd_table.cfis[0] = 0x27;   /* Register H2D FIS */
    g_cmd_table.cfis[1] = 0x80;   /* command */
    g_cmd_table.cfis[2] = cmd;
    g_cmd_table.cfis[4] = (uint8_t)(lba & 0xFF);
    g_cmd_table.cfis[5] = (uint8_t)((lba >> 8) & 0xFF);
    g_cmd_table.cfis[6] = (uint8_t)((lba >> 16) & 0xFF);
    g_cmd_table.cfis[7] = 0x40;   /* LBA mode */
    g_cmd_table.cfis[8] = (uint8_t)((lba >> 24) & 0xFF);
    g_cmd_table.cfis[9] = 0;
    g_cmd_table.cfis[10] = 0;
    g_cmd_table.cfis[12] = (uint8_t)(count & 0xFF);
    g_cmd_table.cfis[13] = (uint8_t)((count >> 8) & 0xFF);
}

static int ahci_issue(volatile uint8_t *p, uint8_t cmd, uint32_t lba,
                      uint32_t count, int write, uint32_t bytes) {
    if (ahci_wait_clear(p, PX_CI, 1u, 5000) != 0) return -1;

    memset(g_cmd_list, 0, 1024);
    memset(&g_cmd_table.prdt, 0, sizeof(g_cmd_table.prdt));
    ahci_build_cfis(cmd, lba, count);

    uint32_t prdtl = 0;
    if (bytes) {
        prdtl = 1;
        g_cmd_table.prdt[0].dba = (uint32_t)(uintptr_t)g_bounce;
        g_cmd_table.prdt[0].dbau = 0;
        g_cmd_table.prdt[0].dbc = (bytes - 1u) | 0x80000000u;
    }

    ahci_cmd_hdr_t *hdr = (ahci_cmd_hdr_t *)g_cmd_list;
    hdr->opts = 5u | (write ? (1u << 6) : 0u) | (prdtl << 16);
    hdr->prdbc = 0;
    hdr->ctba = (uint32_t)(uintptr_t)&g_cmd_table;
    hdr->ctbau = 0;

    w32(p, PX_IS, 0xFFFFFFFFu);
    w32(p, PX_SERR, 0xFFFFFFFFu);
    w32(p, PX_CI, 1u);
    __sync_synchronize();
    return ahci_wait_cmd(p, 10000);
}

static int ahci_identify(volatile uint8_t *p, uint32_t *sectors_out, char *model) {
    memset(g_bounce, 0, 512);
    if (ahci_issue(p, ATA_CMD_IDENTIFY, 0, 1, 0, 512) != 0) return -1;
    uint16_t id[256];
    memcpy(id, g_bounce, 512);

    for (int i = 0; i < 20; i++) {
        uint16_t w = id[27 + i];
        model[i * 2] = (char)(w >> 8);
        model[i * 2 + 1] = (char)(w & 0xFF);
    }
    model[40] = 0;
    for (int i = 39; i > 0 && (model[i] == ' ' || model[i] == 0); i--) model[i] = 0;
    for (int i = 0; i < 40; i++) {
        if (model[i] < 32 || model[i] > 126) {
            if (model[i] == 0) break;
            model[i] = '?';
        }
    }

    uint64_t lba48 = (uint64_t)id[100] | ((uint64_t)id[101] << 16) |
                     ((uint64_t)id[102] << 32) | ((uint64_t)id[103] << 48);
    uint32_t lba28 = (uint32_t)id[60] | ((uint32_t)id[61] << 16);
    uint64_t sectors = lba48 ? lba48 : lba28;
    if (sectors == 0) return -1;
    if (sectors > 0xFFFFFFFFull) sectors = 0xFFFFFFFFull;
    *sectors_out = (uint32_t)sectors;
    return 0;
}

static int ahci_io_unit(int unit, uint32_t lba, uint32_t count, void *buf, int write) {
    if (unit < 0 || unit >= g_unit_count || !g_units[unit].present) return -1;
    ahci_unit_t *u = &g_units[unit];
    if (count == 0) return 0;
    if (lba >= u->sectors || lba + count < lba || lba + count > u->sectors) return -1;
    uint8_t *ptr = (uint8_t *)buf;

    while (count > 0) {
        uint32_t chunk = count > AHCI_BOUNCE_SECS ? AHCI_BOUNCE_SECS : count;
        uint32_t bytes = chunk * 512u;
        if (write) memcpy(g_bounce, ptr, bytes);
        int r = ahci_issue(u->port,
                           write ? ATA_CMD_WRITE_DMA_EXT : ATA_CMD_READ_DMA_EXT,
                           lba, chunk, write, bytes);
        if (r != 0) return -1;
        if (!write) memcpy(ptr, g_bounce, bytes);
        lba += chunk;
        ptr += bytes;
        count -= chunk;
    }
    return 0;
}

static int ahci_read_unit(int unit, uint32_t lba, uint32_t count, void *buf) {
    return ahci_io_unit(unit, lba, count, buf, 0);
}

static int ahci_write_unit(int unit, uint32_t lba, uint32_t count, const void *buf) {
    return ahci_io_unit(unit, lba, count, (void *)buf, 1);
}

static int ahci_flush_unit(int unit) {
    if (unit < 0 || unit >= g_unit_count || !g_units[unit].present) return -1;
    return ahci_issue(g_units[unit].port, ATA_CMD_FLUSH_EXT, 0, 0, 0, 0);
}

static void ahci_probe_controller(const pci_dev_t *dev) {
    pci_enable_bus_master(dev);
    uint32_t abar = pci_bar(dev, 5);
    if (!abar) return;
    abar &= ~0xFu;
    volatile uint8_t *base = (volatile uint8_t *)(uintptr_t)abar;

    uint32_t ghc = r32(base, AHCI_GHC);
    w32(base, AHCI_GHC, ghc | (1u << 31) | 1u);
    if (ahci_wait_clear(base, AHCI_GHC, 1u, 1000) != 0) return;
    w32(base, AHCI_GHC, r32(base, AHCI_GHC) | (1u << 31));

    uint32_t pi = r32(base, AHCI_PI);

    for (int port = 0; port < AHCI_MAX_PORTS; port++) {
        if (!(pi & (1u << port))) continue;
        volatile uint8_t *p = base + AHCI_PORT_BASE + (uint32_t)port * AHCI_PORT_SIZE;
        uint32_t ssts = r32(p, PX_SSTS);
        if ((ssts & 0x0Fu) != 0x03u) continue;
        if (ahci_port_start(p) != 0) continue;
        uint32_t sig = r32(p, PX_SIG);
        if (sig == 0xEB140101u || sig == 0xC33C0101u) continue; /* ATAPI/SEMB */
        if (g_unit_count >= (int)ARRAY_LEN(g_units)) break;
        ahci_unit_t *u = &g_units[g_unit_count];
        memset(u, 0, sizeof(*u));
        u->port = p;
        strcpy(u->model, "SATA disk");
        if (ahci_identify(p, &u->sectors, u->model) != 0) continue;
        u->present = 1;
        int unit = g_unit_count++;
        block_register("AHCI", u->model, u->sectors, 0,
                       ahci_read_unit, ahci_write_unit, ahci_flush_unit, unit);
    }
}

void ahci_probe(void) {
    memset(g_units, 0, sizeof(g_units));
    g_unit_count = 0;
    for (int idx = 0; idx < 8; idx++) {
        pci_dev_t dev;
        if (!pci_find_class(0x01, 0x06, idx, &dev)) break;
        if (dev.prog_if != 0x01) continue; /* AHCI mode only */
        ahci_probe_controller(&dev);
    }
}
