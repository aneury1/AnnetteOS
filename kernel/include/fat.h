#pragma once
#include <stddef.h>
#include <stdint.h>

/* FAT12/FAT16/FAT32 filesystem support (read/write, VFAT long names). */
#define FAT_NAME_MAX 256
#define FAT_PATH_MAX 260

#define FAT_ATTR_READ_ONLY 0x01
#define FAT_ATTR_HIDDEN    0x02
#define FAT_ATTR_SYSTEM    0x04
#define FAT_ATTR_VOLUME_ID 0x08
#define FAT_ATTR_DIRECTORY 0x10
#define FAT_ATTR_ARCHIVE   0x20
#define FAT_ATTR_LFN       0x0F

/* Return codes (negative values are errors). */
#define FAT_OK          0
#define FAT_EIO        -1
#define FAT_ENOENT     -2
#define FAT_EEXIST     -3
#define FAT_ENOTDIR    -4
#define FAT_EISDIR     -5
#define FAT_ENOSPC     -6
#define FAT_EINVAL     -7
#define FAT_ENOTEMPTY  -8
#define FAT_EROFS      -9
#define FAT_ENAMETOOLONG -10

typedef struct {
    char name[FAT_NAME_MAX]; /* long name if present, otherwise 8.3 */
    char short_name[13];     /* 8.3 display name */
    uint32_t size;
    uint32_t first_cluster;
    uint8_t attr;
    int is_dir;
} fat_dirent_t;

typedef struct {
    int mounted;
    int fat_type;            /* 12, 16 or 32 */
    char label[12];
    int drive;               /* block drive index */
    uint32_t part_lba;       /* volume start LBA */
    uint32_t total_sectors;
    uint32_t bytes_per_sector;
    uint32_t sectors_per_cluster;
    uint32_t cluster_count;
    uint32_t free_clusters;
    uint32_t cluster_bytes;
    uint32_t serial;
    int has_partition;
} fat_info_t;

typedef int (*fat_dir_cb_t)(const fat_dirent_t *ent, void *ctx);

int fat_init(void);
int fat_mounted(void);
const fat_info_t *fat_get_info(void);
int fat_sync(void);
const char *fat_error_str(int err);

/* Normalize a user path (handles C:, fat:, /, \, ., .. and cwd). */
int fat_normalize_path(const char *path, const char *cwd, char *out, size_t out_size);

/* File and directory operations. Paths are relative to the FAT root unless
 * normalized absolute paths (leading '/') are given. */
int fat_stat(const char *path, fat_dirent_t *out);
int fat_list(const char *path, fat_dir_cb_t cb, void *ctx);
int fat_read_at(const char *path, uint32_t offset, void *buf, uint32_t len);
int fat_read_file(const char *path, void *buf, uint32_t cap, uint32_t *out_size);
int fat_write_file(const char *path, const void *data, uint32_t size);
int fat_delete(const char *path);
int fat_mkdir(const char *path);
int fat_rmdir(const char *path);
int fat_rename(const char *old_path, const char *new_path);
