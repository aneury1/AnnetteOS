#pragma once
#include <stdint.h>

/* Generic sector-addressed block devices behind the FAT filesystem.
 * Backends: legacy ATA PIO (IDE), AHCI (SATA) and USB mass storage (xHCI). */
#define BLOCK_MAX_DRIVES 16

typedef int (*block_read_fn)(int unit, uint32_t lba, uint32_t count, void *buf);
typedef int (*block_write_fn)(int unit, uint32_t lba, uint32_t count, const void *buf);
typedef int (*block_flush_fn)(int unit);

typedef struct {
    int present;
    uint32_t sectors;
    char model[41];
    const char *bus;       /* "ATA", "AHCI" or "USB" */
    int removable;
} block_drive_t;

/* Probe all storage backends (idempotent). */
void block_init(void);
int block_drive_count(void);
const block_drive_t *block_get_drive(int drv);
int block_read_sectors(int drv, uint32_t lba, uint32_t count, void *buf);
int block_write_sectors(int drv, uint32_t lba, uint32_t count, const void *buf);
int block_flush(int drv);

/* Used by storage drivers to publish a drive. unit is backend-private. */
int block_register(const char *bus, const char *model, uint32_t sectors,
                   int removable, block_read_fn read, block_write_fn write,
                   block_flush_fn flush, int unit);
