#include "fs.h"
#include "kernel.h"
#include "mm.h"
#include "string.h"
#include "fat.h"

extern const uint8_t _initrd_start[];
extern const uint8_t _initrd_end[];

static file_entry_t initrd_files[INITRD_MAX_FILES];
static int initrd_nfiles;

typedef struct {
    char name[FILE_NAME_LEN];
    uint8_t *data;
    uint32_t size;
    int used;
} ramfs_entry_t;

static ramfs_entry_t ramfs[RAMFS_MAX_FILES];

void initrd_init(void) {
    initrd_nfiles = 0;
    memset(ramfs, 0, sizeof(ramfs));
    uint32_t total = (uint32_t)(_initrd_end - _initrd_start);
    if (total < 8) return;
    const uint8_t *base = _initrd_start;
    if (memcmp(base, "ANNI", 4) != 0) {
        kprintf("initrd: bad magic (size=%u)\n", total);
        return;
    }
    uint32_t count;
    memcpy(&count, base + 4, 4);
    if (count > INITRD_MAX_FILES) count = INITRD_MAX_FILES;
    const uint32_t *meta = (const uint32_t *)(base + 8);
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *e = (const uint8_t *)(meta + i * 10); /* 32 name + 4 size + 4 offset */
        if ((const uint8_t *)(e + 40) > base + total) break;
        file_entry_t *f = &initrd_files[initrd_nfiles];
        memcpy(f->name, e, FILE_NAME_LEN);
        f->name[FILE_NAME_LEN - 1] = 0;
        uint32_t size, off;
        memcpy(&size, e + 32, 4);
        memcpy(&off, e + 36, 4);
        if (off > total || size > total - off) continue;
        f->data = base + off;
        f->size = size;
        initrd_nfiles++;
    }
}

int initrd_count(void) { return initrd_nfiles; }
const file_entry_t *initrd_get(int idx) {
    if (idx < 0 || idx >= initrd_nfiles) return 0;
    return &initrd_files[idx];
}

int ramfs_count(void) {
    int n = 0;
    for (int i = 0; i < RAMFS_MAX_FILES; i++) if (ramfs[i].used) n++;
    return n;
}

static const file_entry_t *ramfs_entry_view(int idx, file_entry_t *tmp) {
    if (idx < 0 || idx >= RAMFS_MAX_FILES || !ramfs[idx].used) return 0;
    strncpy(tmp->name, ramfs[idx].name, FILE_NAME_LEN);
    tmp->data = ramfs[idx].data;
    tmp->size = ramfs[idx].size;
    return tmp;
}

/* ramfs_get returns a pointer into a rotating static buffer; use fs_find()
 * for a stable pointer (files are never reallocated while referenced). */
static file_entry_t ramfs_view;
const file_entry_t *ramfs_get(int idx) {
    return ramfs_entry_view(idx, &ramfs_view);
}

int ramfs_write(const char *name, const void *data, uint32_t size) {
    if (!name || !name[0] || size > 128u * 1024u) return -1;
    int slot = -1;
    for (int i = 0; i < RAMFS_MAX_FILES; i++) {
        if (ramfs[i].used && strcmp(ramfs[i].name, name) == 0) { slot = i; break; }
    }
    if (slot < 0) {
        for (int i = 0; i < RAMFS_MAX_FILES; i++) {
            if (!ramfs[i].used) { slot = i; break; }
        }
    }
    if (slot < 0) return -2;
    uint8_t *copy = (uint8_t *)kmalloc(size ? size : 1);
    if (!copy) return -3;
    if (size) memcpy(copy, data, size);
    if (ramfs[slot].used) kfree(ramfs[slot].data);
    ramfs[slot].used = 1;
    strncpy(ramfs[slot].name, name, FILE_NAME_LEN - 1);
    ramfs[slot].name[FILE_NAME_LEN - 1] = 0;
    ramfs[slot].data = copy;
    ramfs[slot].size = size;
    return 0;
}

int ramfs_remove(const char *name) {
    for (int i = 0; i < RAMFS_MAX_FILES; i++) {
        if (ramfs[i].used && strcmp(ramfs[i].name, name) == 0) {
            kfree(ramfs[i].data);
            memset(&ramfs[i], 0, sizeof(ramfs[i]));
            return 0;
        }
    }
    return -1;
}

int fs_is_initrd(const file_entry_t *f) {
    return f >= initrd_files && f < initrd_files + initrd_nfiles;
}

const file_entry_t *fs_find_virtual(const char *name) {
    if (!name) return 0;
    for (int i = 0; i < RAMFS_MAX_FILES; i++) {
        if (ramfs[i].used && strcmp(ramfs[i].name, name) == 0) {
            return ramfs_entry_view(i, &ramfs_view);
        }
    }
    for (int i = 0; i < initrd_nfiles; i++) {
        if (strcmp(initrd_files[i].name, name) == 0) return &initrd_files[i];
    }
    return 0;
}

/* Static view for files loaded from FAT.  Callers copy/use the data before
 * invoking fs_find() again, matching the existing ramfs/initrd contract. */
static file_entry_t fat_view;
static uint8_t *fat_view_data;
static uint32_t fat_view_cap;

static const file_entry_t *fs_find_fat(const char *name) {
    if (!fat_mounted()) return 0;
    fat_dirent_t de;
    if (fat_stat(name, &de) != FAT_OK || de.is_dir) return 0;
    uint32_t size = de.size;
    if (size > PROGRAM_MAX_SIZE) return 0;
    if (size > fat_view_cap) {
        uint8_t *p = (uint8_t *)kmalloc(size ? size : 1);
        if (!p) return 0;
        if (fat_view_data) kfree(fat_view_data);
        fat_view_data = p;
        fat_view_cap = size ? size : 1;
    }
    uint32_t got = 0;
    if (fat_read_file(name, fat_view_data, size, &got) != FAT_OK || got != size) return 0;
    memset(&fat_view, 0, sizeof(fat_view));
    strncpy(fat_view.name, de.name, FILE_NAME_LEN - 1);
    fat_view.name[FILE_NAME_LEN - 1] = 0;
    fat_view.data = fat_view_data;
    fat_view.size = size;
    return &fat_view;
}

const file_entry_t *fs_find(const char *name) {
    const file_entry_t *f = fs_find_virtual(name);
    if (f) return f;
    return fs_find_fat(name);
}

int fs_stat(const char *name, uint32_t *size) {
    if (!name) return -1;
    const file_entry_t *f = fs_find_virtual(name);
    if (f) {
        if (size) *size = f->size;
        return 0;
    }
    if (!fat_mounted()) return -1;
    fat_dirent_t de;
    if (fat_stat(name, &de) != FAT_OK || de.is_dir) return -1;
    if (size) *size = de.size;
    return 0;
}

int fs_read(const char *name, void *buf, uint32_t cap, uint32_t *out_size) {
    if (out_size) *out_size = 0;
    if (!name) return -1;
    const file_entry_t *f = fs_find_virtual(name);
    if (f) {
        uint32_t n = MIN(f->size, cap);
        if (n && !buf) return -1;
        if (n) memcpy(buf, f->data, n);
        if (out_size) *out_size = n;
        return 0;
    }
    if (!fat_mounted()) return -1;
    fat_dirent_t de;
    if (fat_stat(name, &de) != FAT_OK || de.is_dir) return -1;
    if (de.size > cap) de.size = cap;
    if (de.size && !buf) return -1;
    int n = de.size ? fat_read_at(name, 0, buf, de.size) : 0;
    if (n < 0) return -1;
    if (out_size) *out_size = (uint32_t)n;
    return 0;
}

int fs_list(char *buf, int bufsize) {
    int pos = 0;
    buf[0] = 0;
    for (int i = 0; i < RAMFS_MAX_FILES; i++) {
        if (!ramfs[i].used) continue;
        pos += ksnprintf(buf + pos, (size_t)(bufsize - pos), "%-20s %6u  [ramfs]\n",
                         ramfs[i].name, ramfs[i].size);
        if (pos >= bufsize - 1) return pos;
    }
    for (int i = 0; i < initrd_nfiles; i++) {
        pos += ksnprintf(buf + pos, (size_t)(bufsize - pos), "%-20s %6u\n",
                         initrd_files[i].name, initrd_files[i].size);
        if (pos >= bufsize - 1) return pos;
    }
    return pos;
}
