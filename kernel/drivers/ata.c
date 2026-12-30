/*
 * Minimal polled ATA PIO driver (primary/secondary master/slave, LBA28).
 *
 * The kernel has no block layer or IRQ-driven storage stack yet, so this
 * driver talks to up to four PATA/IDE disks directly with PIO reads/writes.
 * IRQ14/IRQ15 stay masked and every command is completed by polling BSY/DRQ.
 */
#include "ata.h"
#include "io.h"
#include "kernel.h"
#include "drivers.h"
#include "string.h"

#define ATA_REG_DATA      0
#define ATA_REG_ERROR     1
#define ATA_REG_SECCOUNT  2
#define ATA_REG_LBA0      3
#define ATA_REG_LBA1      4
#define ATA_REG_LBA2      5
#define ATA_REG_HDDEVSEL  6
#define ATA_REG_COMMAND   7
#define ATA_REG_STATUS    7

#define ATA_SR_ERR  0x01
#define ATA_SR_DRQ  0x08
#define ATA_SR_DF   0x20
#define ATA_SR_DRDY 0x40
#define ATA_SR_BSY  0x80

#define ATA_CMD_READ_PIO   0x20
#define ATA_CMD_WRITE_PIO  0x30
#define ATA_CMD_FLUSH      0xE7
#define ATA_CMD_IDENTIFY   0xEC

static const uint16_t g_io_base[2] = { 0x1F0, 0x170 };
static const uint16_t g_io_ctrl[2] = { 0x3F6, 0x376 };

static ata_drive_t g_drives[ATA_MAX_DRIVES];
static int g_ata_count;
static int g_ata_inited;

static int timeout_elapsed(uint32_t start, uint32_t ms) {
    return (uint32_t)(timer_ms() - start) >= ms;
}

static void ata_delay(void) {
    /* ~400ns delay: four reads of the alternate status register. */
    for (int i = 0; i < 4; i++) (void)inb(0x3F6);
}

static void drive_select(int drv) {
    int ch = drv / 2;
    int slave = drv & 1;
    outb(g_io_base[ch] + ATA_REG_HDDEVSEL, (uint8_t)(0xA0 | (slave << 4)));
    ata_delay();
}

static int wait_not_busy(uint16_t base, uint32_t timeout_ms) {
    uint32_t start = timer_ms();
    for (;;) {
        uint8_t st = inb(base + ATA_REG_STATUS);
        if (st == 0xFF) return -1;         /* floating bus / no controller */
        if (!(st & ATA_SR_BSY)) return (int)st;
        if (timeout_elapsed(start, timeout_ms)) return -1;
        cpu_pause();
    }
}

static int wait_drq(uint16_t base, uint32_t timeout_ms) {
    uint32_t start = timer_ms();
    for (;;) {
        uint8_t st = inb(base + ATA_REG_STATUS);
        if (st == 0xFF) return -1;
        if (st & (ATA_SR_ERR | ATA_SR_DF)) return -1;
        if (!(st & ATA_SR_BSY) && (st & ATA_SR_DRQ)) return 0;
        if (timeout_elapsed(start, timeout_ms)) return -1;
        cpu_pause();
    }
}

static uint16_t byte_swap16(uint16_t v) {
    return (uint16_t)((v << 8) | (v >> 8));
}

static void identify_drive(int drv) {
    int ch = drv / 2;
    uint16_t base = g_io_base[ch];
    uint16_t ctrl = g_io_ctrl[ch];
    ata_drive_t *d = &g_drives[drv];
    memset(d, 0, sizeof(*d));

    /* Disable interrupts (nIEN) and select the device. */
    outb(ctrl, 0x02);
    drive_select(drv);
    uint8_t st = inb(base + ATA_REG_STATUS);
    if (st == 0xFF || st == 0x00) return; /* floating bus or no device */

    outb(base + ATA_REG_SECCOUNT, 0);
    outb(base + ATA_REG_LBA0, 0);
    outb(base + ATA_REG_LBA1, 0);
    outb(base + ATA_REG_LBA2, 0);
    outb(base + ATA_REG_COMMAND, ATA_CMD_IDENTIFY);
    ata_delay();

    st = inb(base + ATA_REG_STATUS);
    if (st == 0x00 || st == 0xFF) return;
    if (wait_not_busy(base, 1000) < 0) return;

    uint8_t lbam = inb(base + ATA_REG_LBA1);
    uint8_t lbah = inb(base + ATA_REG_LBA2);
    if ((lbam == 0x14 && lbah == 0xEB) || (lbam == 0x69 && lbah == 0x96)) {
        /* ATAPI packet device (CD/DVD); not a block disk for FAT. */
        d->present = 1;
        d->is_atapi = 1;
        return;
    }

    if (wait_drq(base, 2000) < 0) return;

    uint16_t id[256];
    for (int i = 0; i < 256; i++) id[i] = inw(base + ATA_REG_DATA);

    /* Model string is words 27..46, big-endian bytes. */
    for (int i = 0; i < 20; i++) {
        uint16_t w = byte_swap16(id[27 + i]);
        d->model[i * 2] = (char)(w >> 8);
        d->model[i * 2 + 1] = (char)(w & 0xFF);
    }
    d->model[40] = 0;
    for (int i = 39; i > 0 && (d->model[i] == ' ' || d->model[i] == 0); i--) d->model[i] = 0;
    for (int i = 0; i < 40; i++) {
        if (d->model[i] < 32 || d->model[i] > 126) {
            if (d->model[i] == 0) break;
            d->model[i] = '?';
        }
    }

    uint16_t caps = id[49];
    uint32_t lba28 = (uint32_t)id[60] | ((uint32_t)id[61] << 16);
    if (!(caps & (1u << 9)) || lba28 == 0) return; /* no LBA support */

    d->present = 1;
    d->is_atapi = 0;
    d->sectors = lba28;
    g_ata_count++;
}

int ata_init(void) {
    if (g_ata_inited) return g_ata_count;
    g_ata_inited = 1;
    memset(g_drives, 0, sizeof(g_drives));
    g_ata_count = 0;
    for (int drv = 0; drv < ATA_MAX_DRIVES; drv++) {
        identify_drive(drv);
        ata_drive_t *d = &g_drives[drv];
        if (d->present && !d->is_atapi) {
            kprintf("ata%d: %s, %u sectors (%u MiB)\n", drv,
                    d->model[0] ? d->model : "ATA disk",
                    d->sectors, d->sectors / 2048u);
        }
    }
    /* Keep legacy IDE IRQs masked; the driver polls status. */
    pic_mask(14);
    pic_mask(15);
    return g_ata_count;
}

int ata_drive_count(void) { return g_ata_count; }

const ata_drive_t *ata_get_drive(int drv) {
    if (drv < 0 || drv >= ATA_MAX_DRIVES) return 0;
    return &g_drives[drv];
}

static int ata_check_geometry(int drv, uint32_t lba, uint32_t count) {
    if (drv < 0 || drv >= ATA_MAX_DRIVES) return -1;
    const ata_drive_t *d = &g_drives[drv];
    if (!d->present || d->is_atapi) return -1;
    if (count == 0) return 0;
    if (lba >= d->sectors || lba + count < lba) return -1;
    if (lba + count > d->sectors) return -1;
    if (lba + count > 0x10000000u) return -1; /* LBA28 limit */
    return 0;
}

static int ata_read_chunk(int drv, uint32_t lba, uint8_t count, void *buf) {
    int ch = drv / 2;
    int slave = drv & 1;
    uint16_t base = g_io_base[ch];

    if (wait_not_busy(base, 2000) < 0) return -1;
    outb(base + ATA_REG_HDDEVSEL,
         (uint8_t)(0xE0 | (slave << 4) | ((lba >> 24) & 0x0F)));
    ata_delay();
    outb(base + ATA_REG_SECCOUNT, count);
    outb(base + ATA_REG_LBA0, (uint8_t)(lba & 0xFF));
    outb(base + ATA_REG_LBA1, (uint8_t)((lba >> 8) & 0xFF));
    outb(base + ATA_REG_LBA2, (uint8_t)((lba >> 16) & 0xFF));
    outb(base + ATA_REG_COMMAND, ATA_CMD_READ_PIO);
    ata_delay();

    uint16_t *out = (uint16_t *)buf;
    for (int s = 0; s < count; s++) {
        if (wait_drq(base, 3000) < 0) return -1;
        for (int i = 0; i < 256; i++) *out++ = inw(base + ATA_REG_DATA);
    }
    return 0;
}

static int ata_write_chunk(int drv, uint32_t lba, uint8_t count, const void *buf) {
    int ch = drv / 2;
    int slave = drv & 1;
    uint16_t base = g_io_base[ch];

    if (wait_not_busy(base, 2000) < 0) return -1;
    outb(base + ATA_REG_HDDEVSEL,
         (uint8_t)(0xE0 | (slave << 4) | ((lba >> 24) & 0x0F)));
    ata_delay();
    outb(base + ATA_REG_SECCOUNT, count);
    outb(base + ATA_REG_LBA0, (uint8_t)(lba & 0xFF));
    outb(base + ATA_REG_LBA1, (uint8_t)((lba >> 8) & 0xFF));
    outb(base + ATA_REG_LBA2, (uint8_t)((lba >> 16) & 0xFF));
    outb(base + ATA_REG_COMMAND, ATA_CMD_WRITE_PIO);
    ata_delay();

    const uint16_t *in = (const uint16_t *)buf;
    for (int s = 0; s < count; s++) {
        if (wait_drq(base, 3000) < 0) return -1;
        for (int i = 0; i < 256; i++) outw(base + ATA_REG_DATA, *in++);
    }
    if (wait_not_busy(base, 3000) < 0) return -1;
    uint8_t st = inb(base + ATA_REG_STATUS);
    if (st & (ATA_SR_ERR | ATA_SR_DF)) return -1;
    return 0;
}

int ata_read_sectors(int drv, uint32_t lba, uint32_t count, void *buf) {
    if (ata_check_geometry(drv, lba, count) != 0) return -1;
    uint8_t *p = (uint8_t *)buf;
    while (count > 0) {
        uint32_t chunk = count > 128u ? 128u : count;
        if (ata_read_chunk(drv, lba, (uint8_t)chunk, p) != 0) return -1;
        lba += chunk;
        p += chunk * 512u;
        count -= chunk;
    }
    return 0;
}

int ata_flush(int drv) {
    if (drv < 0 || drv >= ATA_MAX_DRIVES) return -1;
    const ata_drive_t *d = &g_drives[drv];
    if (!d->present || d->is_atapi) return -1;
    uint16_t base = g_io_base[drv / 2];
    int slave = drv & 1;
    if (wait_not_busy(base, 2000) < 0) return -1;
    outb(base + ATA_REG_HDDEVSEL, (uint8_t)(0xE0 | (slave << 4)));
    ata_delay();
    outb(base + ATA_REG_COMMAND, ATA_CMD_FLUSH);
    ata_delay();
    if (wait_not_busy(base, 5000) < 0) return -1;
    return 0;
}

int ata_write_sectors(int drv, uint32_t lba, uint32_t count, const void *buf) {
    if (ata_check_geometry(drv, lba, count) != 0) return -1;
    const uint8_t *p = (const uint8_t *)buf;
    while (count > 0) {
        uint32_t chunk = count > 128u ? 128u : count;
        if (ata_write_chunk(drv, lba, (uint8_t)chunk, p) != 0) return -1;
        lba += chunk;
        p += chunk * 512u;
        count -= chunk;
    }
    return ata_flush(drv);
}
