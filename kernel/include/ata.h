#pragma once
#include <stdint.h>

/* ATA PIO (28-bit LBA) block driver for IDE disks. */
#define ATA_MAX_DRIVES 4

typedef struct {
    int present;
    int is_atapi;
    uint32_t sectors;
    char model[41];
} ata_drive_t;

int ata_init(void);
int ata_drive_count(void);
const ata_drive_t *ata_get_drive(int drv);
int ata_read_sectors(int drv, uint32_t lba, uint32_t count, void *buf);
int ata_write_sectors(int drv, uint32_t lba, uint32_t count, const void *buf);
int ata_flush(int drv);
