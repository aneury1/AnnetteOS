#include "block.h"
#include "ata.h"
#include "ahci.h"
#include "usbmsc.h"
#include "string.h"
#include "kernel.h"

typedef struct {
    block_drive_t info;
    block_read_fn read;
    block_write_fn write;
    block_flush_fn flush;
    int unit;
} block_dev_t;

static block_dev_t g_devs[BLOCK_MAX_DRIVES];
static int g_count;
static int g_inited;

void block_init(void) {
    if (g_inited) return;
    g_inited = 1;
    memset(g_devs, 0, sizeof(g_devs));
    g_count = 0;
    ata_probe();
    ahci_probe();
    usb_storage_probe();
}

int block_register(const char *bus, const char *model, uint32_t sectors,
                   int removable, block_read_fn read, block_write_fn write,
                   block_flush_fn flush, int unit) {
    if (g_count >= BLOCK_MAX_DRIVES || sectors == 0) return -1;
    int idx = g_count++;
    block_dev_t *d = &g_devs[idx];
    memset(d, 0, sizeof(*d));
    d->info.present = 1;
    d->info.sectors = sectors;
    d->info.bus = bus;
    d->info.removable = removable;
    strncpy(d->info.model, model ? model : "disk", sizeof(d->info.model) - 1);
    d->info.model[sizeof(d->info.model) - 1] = 0;
    d->read = read;
    d->write = write;
    d->flush = flush;
    d->unit = unit;
    kprintf("%s%d: %s, %u sectors (%u MiB)%s\n", bus, idx,
            d->info.model, sectors, sectors / 2048u,
            removable ? " [removable]" : "");
    return idx;
}

int block_drive_count(void) { return g_count; }

const block_drive_t *block_get_drive(int drv) {
    if (drv < 0 || drv >= g_count) return 0;
    return &g_devs[drv].info;
}

static int valid_io(int drv, uint32_t lba, uint32_t count) {
    if (drv < 0 || drv >= g_count) return 0;
    const block_dev_t *d = &g_devs[drv];
    if (!d->info.present || !d->read) return 0;
    if (count == 0) return 1;
    if (lba >= d->info.sectors || lba + count < lba) return 0;
    if (lba + count > d->info.sectors) return 0;
    return 1;
}

int block_read_sectors(int drv, uint32_t lba, uint32_t count, void *buf) {
    if (!valid_io(drv, lba, count)) return -1;
    const block_dev_t *d = &g_devs[drv];
    if (count == 0) return 0;
    return d->read ? d->read(d->unit, lba, count, buf) : -1;
}

int block_write_sectors(int drv, uint32_t lba, uint32_t count, const void *buf) {
    if (!valid_io(drv, lba, count)) return -1;
    const block_dev_t *d = &g_devs[drv];
    if (count == 0) return 0;
    return d->write ? d->write(d->unit, lba, count, buf) : -1;
}

int block_flush(int drv) {
    if (drv < 0 || drv >= g_count) return -1;
    const block_dev_t *d = &g_devs[drv];
    if (!d->info.present) return -1;
    return d->flush ? d->flush(d->unit) : 0;
}
