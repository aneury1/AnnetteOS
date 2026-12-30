/*
 * FAT12 / FAT16 / FAT32 filesystem with VFAT long-file-name support.
 *
 * The implementation is self-contained and sits on top of the generic block
 * layer (legacy ATA PIO, AHCI SATA and xHCI USB mass storage).  It supports
 * reading, writing, creating,
 * deleting and renaming files, subdirectories, long names, FAT32 FSInfo
 * hints, MBR primary/extended partitions and GPT partition tables.
 *
 * Only 512-byte logical sectors are accepted (the standard for FAT volumes
 * created by mkfs.vfat/dosfstools and every other common FAT tool).
 */
#include "fat.h"
#include "block.h"
#include "kernel.h"
#include "drivers.h"
#include "string.h"
#include <stdint.h>
#include <stddef.h>

/* ---------------- little-endian helpers ---------------- */
static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t rd64(const uint8_t *p) {
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}
static void wr16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)(v >> 8);
}
static void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}
static char lower_ascii(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}
static int starts_with_ci(const char *s, const char *prefix) {
    while (*prefix) {
        if (lower_ascii(*s) != lower_ascii(*prefix)) return 0;
        s++; prefix++;
    }
    return 1;
}
static int str_eq_ci(const char *a, const char *b) {
    return strcasecmp(a, b) == 0;
}

const char *fat_error_str(int err) {
    switch (err) {
    case FAT_OK: return "ok";
    case FAT_EIO: return "I/O error";
    case FAT_ENOENT: return "not found";
    case FAT_EEXIST: return "already exists";
    case FAT_ENOTDIR: return "not a directory";
    case FAT_EISDIR: return "is a directory";
    case FAT_ENOSPC: return "no space left on device";
    case FAT_EINVAL: return "invalid argument";
    case FAT_ENOTEMPTY: return "directory not empty";
    case FAT_EROFS: return "read-only file";
    case FAT_ENAMETOOLONG: return "name too long";
    default: return "unknown error";
    }
}

/* ---------------- path normalization ---------------- */
static int push_component(char *out, int *olen, const char *comp, int clen, int outsz) {
    if (clen == 0) return 0;
    if (clen == 1 && comp[0] == '.') return 0;
    if (clen == 2 && comp[0] == '.' && comp[1] == '.') {
        while (*olen > 0 && out[*olen - 1] != '/') (*olen)--;
        if (*olen > 0) (*olen)--;
        out[*olen] = 0;
        return 0;
    }
    if (clen > 255) return FAT_ENAMETOOLONG;
    if (*olen + 1 + clen >= outsz) return FAT_ENAMETOOLONG;
    out[(*olen)++] = '/';
    for (int i = 0; i < clen; i++) {
        char c = comp[i];
        if (c == '\\') c = '/';
        out[(*olen)++] = c;
    }
    out[*olen] = 0;
    return 0;
}

static int push_path_text(char *out, int *olen, const char *s, int outsz) {
    const char *p = s;
    while (*p) {
        while (*p == '/' || *p == '\\') p++;
        if (!*p) break;
        const char *start = p;
        while (*p && *p != '/' && *p != '\\') p++;
        int r = push_component(out, olen, start, (int)(p - start), outsz);
        if (r) return r;
    }
    return 0;
}

int fat_normalize_path(const char *path, const char *cwd, char *out, size_t out_size) {
    if (!path || !out || out_size < 2) return FAT_EINVAL;
    if (out_size > (size_t)0x7FFFFFFF) out_size = 0x7FFFFFFF;
    int outsz = (int)out_size;
    int olen = 0;
    out[0] = 0;

    const char *p = path;
    int prefixed = 0;
    int absolute = 0;
    if ((p[0] == 'C' || p[0] == 'c') && p[1] == ':') {
        p += 2;
        prefixed = 1;
        absolute = 1;
    } else if (starts_with_ci(p, "fat:") && (p[0] == 'f' || p[0] == 'F')) {
        p += 4;
        prefixed = 1;
        absolute = 1;
    }
    if (*p == '/' || *p == '\\') absolute = 1;

    if (!absolute && cwd && cwd[0]) {
        /* cwd is normally already canonical and starts with '/'. */
        const char *b = cwd;
        if ((b[0] == 'C' || b[0] == 'c') && b[1] == ':') b += 2;
        else if (starts_with_ci(b, "fat:")) b += 4;
        int r = push_path_text(out, &olen, b, outsz);
        if (r) return r;
    }
    int r = push_path_text(out, &olen, p, outsz);
    if (r) return r;
    if (olen == 0) {
        if (outsz < 2) return FAT_ENAMETOOLONG;
        out[0] = '/';
        out[1] = 0;
    }
    (void)prefixed;
    return 0;
}

/* ---------------- volume state ---------------- */
typedef struct {
    fat_info_t info;
    uint32_t reserved_sectors;
    uint8_t num_fats;
    uint32_t fat_sectors;
    uint32_t fat_start_lba;      /* volume-relative */
    uint32_t root_entries;
    uint32_t root_dir_sectors;
    uint32_t root_dir_lba;       /* volume-relative */
    uint32_t root_cluster;
    uint32_t data_lba;           /* volume-relative */
    uint32_t fsinfo_sector;
    int fsinfo_valid;
    int fsinfo_dirty;
    uint32_t next_free;
    int fat_cache_valid;
    uint32_t fat_cache_lba;
    uint8_t fat_cache[512];
} fat_vol_t;

static fat_vol_t g_vol;

static int vol_read_rel(uint32_t rel_lba, void *buf) {
    if (!g_vol.info.mounted) return -1;
    if (rel_lba >= g_vol.info.total_sectors) return -1;
    return block_read_sectors(g_vol.info.drive, g_vol.info.part_lba + rel_lba, 1, buf);
}
static int vol_write_rel(uint32_t rel_lba, const void *buf) {
    if (!g_vol.info.mounted) return -1;
    if (rel_lba >= g_vol.info.total_sectors) return -1;
    return block_write_sectors(g_vol.info.drive, g_vol.info.part_lba + rel_lba, 1, buf);
}

static int fat_load_sector(uint32_t sec) {
    if (sec >= g_vol.fat_sectors) return FAT_EIO;
    if (g_vol.fat_cache_valid && g_vol.fat_cache_lba == sec) return FAT_OK;
    if (vol_read_rel(g_vol.fat_start_lba + sec, g_vol.fat_cache) != 0) {
        g_vol.fat_cache_valid = 0;
        return FAT_EIO;
    }
    g_vol.fat_cache_lba = sec;
    g_vol.fat_cache_valid = 1;
    return FAT_OK;
}

static int fat_read_bytes(uint32_t off, uint8_t *dst, uint32_t n) {
    while (n > 0) {
        uint32_t sec = off / 512u;
        uint32_t so = off % 512u;
        uint32_t chunk = 512u - so;
        if (chunk > n) chunk = n;
        int r = fat_load_sector(sec);
        if (r) return r;
        memcpy(dst, g_vol.fat_cache + so, chunk);
        off += chunk;
        dst += chunk;
        n -= chunk;
    }
    return FAT_OK;
}

static int fat_write_bytes(uint32_t off, const uint8_t *src, uint32_t n) {
    while (n > 0) {
        uint32_t sec = off / 512u;
        uint32_t so = off % 512u;
        uint32_t chunk = 512u - so;
        if (chunk > n) chunk = n;
        int r = fat_load_sector(sec);
        if (r) return r;
        memcpy(g_vol.fat_cache + so, src, chunk);
        for (uint8_t f = 0; f < g_vol.num_fats; f++) {
            uint32_t rel = g_vol.fat_start_lba + (uint32_t)f * g_vol.fat_sectors + sec;
            if (vol_write_rel(rel, g_vol.fat_cache) != 0) {
                g_vol.fat_cache_valid = 0;
                return FAT_EIO;
            }
        }
        off += chunk;
        src += chunk;
        n -= chunk;
    }
    return FAT_OK;
}

static int is_eoc(uint32_t v) {
    if (g_vol.info.fat_type == 12) return v >= 0xFF8u;
    if (g_vol.info.fat_type == 16) return v >= 0xFFF8u;
    return v >= 0x0FFFFFF8u;
}
static int is_bad_cluster(uint32_t v) {
    if (g_vol.info.fat_type == 12) return v == 0xFF7u;
    if (g_vol.info.fat_type == 16) return v == 0xFFF7u;
    return v == 0x0FFFFFF7u;
}
static uint32_t eoc_marker(void) {
    if (g_vol.info.fat_type == 12) return 0xFFFu;
    if (g_vol.info.fat_type == 16) return 0xFFFFu;
    return 0x0FFFFFFFu;
}

static int cluster_valid(uint32_t c) {
    return c >= 2u && c < g_vol.info.cluster_count + 2u;
}

static uint32_t cluster_lba(uint32_t c) {
    return g_vol.data_lba + (c - 2u) * (uint32_t)g_vol.info.sectors_per_cluster;
}

static int fat_get_entry(uint32_t cluster, uint32_t *val) {
    if (!cluster_valid(cluster)) return FAT_EINVAL;
    uint8_t b[4];
    if (g_vol.info.fat_type == 12) {
        uint32_t off = cluster + (cluster >> 1);
        if (fat_read_bytes(off, b, 2)) return FAT_EIO;
        uint32_t v = (uint32_t)b[0] | ((uint32_t)b[1] << 8);
        if (cluster & 1u) v >>= 4;
        *val = v & 0x0FFFu;
    } else if (g_vol.info.fat_type == 16) {
        uint32_t off = cluster * 2u;
        if (fat_read_bytes(off, b, 2)) return FAT_EIO;
        *val = (uint32_t)b[0] | ((uint32_t)b[1] << 8);
    } else {
        uint32_t off = cluster * 4u;
        if (fat_read_bytes(off, b, 4)) return FAT_EIO;
        *val = rd32(b) & 0x0FFFFFFFu;
    }
    return FAT_OK;
}

static int fat_set_entry(uint32_t cluster, uint32_t value) {
    if (!cluster_valid(cluster)) return FAT_EINVAL;
    uint8_t b[4];
    if (g_vol.info.fat_type == 12) {
        uint32_t off = cluster + (cluster >> 1);
        if (fat_read_bytes(off, b, 2)) return FAT_EIO;
        uint32_t cur = (uint32_t)b[0] | ((uint32_t)b[1] << 8);
        if (cluster & 1u)
            cur = (cur & 0x000Fu) | ((value & 0x0FFFu) << 4);
        else
            cur = (cur & 0xF000u) | (value & 0x0FFFu);
        b[0] = (uint8_t)(cur & 0xFF);
        b[1] = (uint8_t)(cur >> 8);
        if (fat_write_bytes(off, b, 2)) return FAT_EIO;
    } else if (g_vol.info.fat_type == 16) {
        uint32_t off = cluster * 2u;
        b[0] = (uint8_t)(value & 0xFF);
        b[1] = (uint8_t)((value >> 8) & 0xFF);
        if (fat_write_bytes(off, b, 2)) return FAT_EIO;
    } else {
        uint32_t off = cluster * 4u;
        if (fat_read_bytes(off, b, 4)) return FAT_EIO;
        uint32_t old = rd32(b);
        uint32_t nv = (old & 0xF0000000u) | (value & 0x0FFFFFFFu);
        wr32(b, nv);
        if (fat_write_bytes(off, b, 4)) return FAT_EIO;
    }
    return FAT_OK;
}

static int fat_zero_cluster(uint32_t c) {
    uint8_t zero[512];
    memset(zero, 0, sizeof(zero));
    uint32_t lba = cluster_lba(c);
    uint32_t spc = g_vol.info.sectors_per_cluster;
    for (uint32_t s = 0; s < spc; s++) {
        if (vol_write_rel(lba + s, zero) != 0) return FAT_EIO;
    }
    return FAT_OK;
}

static int fat_alloc_cluster(int zero, uint32_t *out) {
    if (!g_vol.info.mounted) return FAT_EIO;
    if (g_vol.info.free_clusters == 0) return FAT_ENOSPC;
    uint32_t total = g_vol.info.cluster_count;
    uint32_t first = g_vol.next_free;
    if (first < 2u || first >= total + 2u) first = 2u;
    uint32_t found = 0;
    for (int pass = 0; pass < 2 && !found; pass++) {
        uint32_t lo = pass == 0 ? first : 2u;
        uint32_t hi = pass == 0 ? total + 2u : first;
        if (hi > total + 2u) hi = total + 2u;
        for (uint32_t c = lo; c < hi; c++) {
            uint32_t v = 0;
            if (fat_get_entry(c, &v)) return FAT_EIO;
            if (v == 0) { found = c; break; }
        }
    }
    if (!found) {
        g_vol.info.free_clusters = 0;
        return FAT_ENOSPC;
    }
    int r = fat_set_entry(found, eoc_marker());
    if (r) return r;
    if (zero) {
        if (fat_zero_cluster(found) != FAT_OK) {
            fat_set_entry(found, 0);
            return FAT_EIO;
        }
    }
    if (g_vol.info.free_clusters > 0) g_vol.info.free_clusters--;
    g_vol.next_free = (found + 1u >= total + 2u) ? 2u : found + 1u;
    g_vol.fsinfo_dirty = 1;
    *out = found;
    return FAT_OK;
}

static int fat_free_chain(uint32_t first) {
    if (!cluster_valid(first)) return FAT_OK;
    uint32_t c = first;
    uint32_t guard = 0;
    while (cluster_valid(c) && guard < g_vol.info.cluster_count + 1u) {
        uint32_t next = 0;
        if (fat_get_entry(c, &next)) return FAT_EIO;
        if (fat_set_entry(c, 0)) return FAT_EIO;
        if (g_vol.info.free_clusters < g_vol.info.cluster_count) g_vol.info.free_clusters++;
        g_vol.next_free = c;
        g_vol.fsinfo_dirty = 1;
        if (next == 0 || is_eoc(next) || is_bad_cluster(next) || !cluster_valid(next)) break;
        c = next;
        guard++;
    }
    return FAT_OK;
}

static int fat_chain_length(uint32_t first, uint32_t *out_len) {
    *out_len = 0;
    if (!cluster_valid(first)) return FAT_OK;
    uint32_t c = first;
    uint32_t count = 0;
    while (cluster_valid(c) && count <= g_vol.info.cluster_count) {
        count++;
        uint32_t next = 0;
        if (fat_get_entry(c, &next)) return FAT_EIO;
        if (next == 0 || is_eoc(next)) break;
        if (is_bad_cluster(next) || !cluster_valid(next)) return FAT_EIO;
        c = next;
        if (count > g_vol.info.cluster_count) return FAT_EIO;
    }
    *out_len = count;
    return FAT_OK;
}

static int fat_write_fsinfo(void) {
    if (!g_vol.fsinfo_valid) { g_vol.fsinfo_dirty = 0; return FAT_OK; }
    uint8_t b[512];
    if (vol_read_rel(g_vol.fsinfo_sector, b) != 0) return FAT_EIO;
    if (rd32(b) != 0x41615252u || rd32(b + 484) != 0x61417272u || rd32(b + 508) != 0xAA550000u)
        return FAT_OK;
    wr32(b + 488, g_vol.info.free_clusters);
    wr32(b + 492, g_vol.next_free ? g_vol.next_free : 0xFFFFFFFFu);
    if (vol_write_rel(g_vol.fsinfo_sector, b) != 0) return FAT_EIO;
    g_vol.fsinfo_dirty = 0;
    return FAT_OK;
}

static int fat_finish_update(void) {
    if (g_vol.fsinfo_dirty) fat_write_fsinfo();
    return FAT_OK;
}

int fat_sync(void) {
    if (!g_vol.info.mounted) return FAT_EIO;
    int r = fat_write_fsinfo();
    if (block_flush(g_vol.info.drive) != 0) return FAT_EIO;
    return r;
}

int fat_mounted(void) { return g_vol.info.mounted; }
const fat_info_t *fat_get_info(void) { return g_vol.info.mounted ? &g_vol.info : 0; }

/* ---------------- directory model ---------------- */
typedef struct {
    int is_fixed;       /* FAT12/16 fixed root directory */
    uint32_t cluster;   /* first cluster for normal directories */
} fat_dir_t;

typedef struct {
    fat_dirent_t ent;
    fat_dir_t parent;
    uint32_t short_slot;
    uint32_t lfn_slots[20];
    int lfn_count;
} fat_located_t;

typedef int (*fat_scan_cb_t)(const fat_dirent_t *ent, uint32_t short_slot,
                             const uint32_t *lfn_slots, int lfn_count, void *ctx);

static fat_dir_t root_dir(void) {
    fat_dir_t d;
    if (g_vol.info.fat_type == 32) {
        d.is_fixed = 0;
        d.cluster = g_vol.root_cluster;
    } else {
        d.is_fixed = 1;
        d.cluster = 0;
    }
    return d;
}

typedef struct {
    int fixed;
    uint32_t cluster;
    uint32_t sector;
    uint32_t base_slot;
    uint32_t root_sectors_done;
} dir_reader_t;

static void dir_reader_init(dir_reader_t *r, const fat_dir_t *dir) {
    memset(r, 0, sizeof(*r));
    r->fixed = dir->is_fixed;
    r->cluster = dir->cluster;
    r->sector = 0;
    r->base_slot = 0;
    r->root_sectors_done = 0;
}

/* Returns 1 with a sector, 0 at end of directory, -1 on error. */
static int dir_reader_next(dir_reader_t *r, uint32_t *lba, uint32_t *base_slot, int *count) {
    if (r->fixed) {
        if (r->root_sectors_done >= g_vol.root_dir_sectors) return 0;
        *lba = g_vol.root_dir_lba + r->root_sectors_done;
        *base_slot = r->base_slot;
        if (r->base_slot >= g_vol.root_entries) return 0;
        uint32_t remaining = g_vol.root_entries - r->base_slot;
        *count = remaining > 16u ? 16 : (int)remaining;
        r->root_sectors_done++;
        r->base_slot += (uint32_t)*count;
        return 1;
    }
    if (!cluster_valid(r->cluster)) return -1;
    uint32_t spc = g_vol.info.sectors_per_cluster;
    if (r->sector >= spc) {
        uint32_t next = 0;
        if (fat_get_entry(r->cluster, &next) != FAT_OK) return -1;
        if (next == 0 || is_eoc(next) || is_bad_cluster(next)) return 0;
        if (!cluster_valid(next)) return -1;
        r->cluster = next;
        r->sector = 0;
    }
    *lba = cluster_lba(r->cluster) + r->sector;
    *base_slot = r->base_slot;
    *count = 16;
    r->sector++;
    r->base_slot += 16u;
    return 1;
}

static int dir_chain_nth(uint32_t first, uint32_t n, uint32_t *out) {
    uint32_t c = first;
    if (!cluster_valid(c)) return FAT_EIO;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t next = 0;
        if (fat_get_entry(c, &next) != FAT_OK) return FAT_EIO;
        if (next == 0 || is_eoc(next) || is_bad_cluster(next)) return FAT_ENOENT;
        if (!cluster_valid(next)) return FAT_EIO;
        c = next;
    }
    *out = c;
    return FAT_OK;
}

static int dir_slot_pos(const fat_dir_t *dir, uint32_t slot, uint32_t *lba, uint16_t *off) {
    if (dir->is_fixed) {
        if (slot >= g_vol.root_entries) return FAT_EINVAL;
        *lba = g_vol.root_dir_lba + slot / 16u;
        *off = (uint16_t)((slot % 16u) * 32u);
        return FAT_OK;
    }
    uint32_t entries_per_cluster = (uint32_t)g_vol.info.sectors_per_cluster * 16u;
    uint32_t cluster_idx = slot / entries_per_cluster;
    uint32_t within = slot % entries_per_cluster;
    uint32_t c = 0;
    int r = dir_chain_nth(dir->cluster, cluster_idx, &c);
    if (r) return r;
    *lba = cluster_lba(c) + within / 16u;
    *off = (uint16_t)((within % 16u) * 32u);
    return FAT_OK;
}

static int dir_read_raw(const fat_dir_t *dir, uint32_t slot, uint8_t e[32]) {
    uint32_t lba;
    uint16_t off;
    int r = dir_slot_pos(dir, slot, &lba, &off);
    if (r) return r;
    uint8_t sec[512];
    if (vol_read_rel(lba, sec) != 0) return FAT_EIO;
    memcpy(e, sec + off, 32);
    return FAT_OK;
}

static int dir_write_raw(const fat_dir_t *dir, uint32_t slot, const uint8_t e[32]) {
    uint32_t lba;
    uint16_t off;
    int r = dir_slot_pos(dir, slot, &lba, &off);
    if (r) return r;
    uint8_t sec[512];
    if (vol_read_rel(lba, sec) != 0) return FAT_EIO;
    memcpy(sec + off, e, 32);
    if (vol_write_rel(lba, sec) != 0) return FAT_EIO;
    return FAT_OK;
}

static int dir_mark_deleted(const fat_dir_t *dir, uint32_t slot) {
    uint32_t lba;
    uint16_t off;
    int r = dir_slot_pos(dir, slot, &lba, &off);
    if (r) return r;
    uint8_t sec[512];
    if (vol_read_rel(lba, sec) != 0) return FAT_EIO;
    sec[off] = 0xE5;
    if (vol_write_rel(lba, sec) != 0) return FAT_EIO;
    return FAT_OK;
}

/* ---------------- VFAT long file names ---------------- */
typedef struct {
    int active;
    int checksum_set;
    uint8_t checksum;
    uint32_t max_ord;
    uint32_t present;
    uint16_t chunks[20][13];
    uint32_t slots[20];
} lfn_state_t;

static void lfn_reset(lfn_state_t *s) {
    memset(s, 0, sizeof(*s));
}

static uint8_t short_checksum(const uint8_t name11[11]) {
    uint8_t sum = 0;
    for (int i = 0; i < 11; i++) {
        sum = (uint8_t)(((sum & 1u) ? 0x80u : 0u) + (sum >> 1) + name11[i]);
    }
    return sum;
}

static int utf16_to_utf8(uint16_t u, char *out, int cap, int pos) {
    if (u < 0x80) {
        if (pos + 1 < cap) out[pos] = (char)u;
        return pos + 1;
    }
    if (u >= 0xD800 && u <= 0xDFFF) u = '?';
    if (u < 0x800) {
        if (pos + 2 < cap) {
            out[pos] = (char)(0xC0 | (u >> 6));
            out[pos + 1] = (char)(0x80 | (u & 0x3F));
        }
        return pos + 2;
    }
    if (pos + 3 < cap) {
        out[pos] = (char)(0xE0 | (u >> 12));
        out[pos + 1] = (char)(0x80 | ((u >> 6) & 0x3F));
        out[pos + 2] = (char)(0x80 | (u & 0x3F));
    }
    return pos + 3;
}

static void build_short_name(const uint8_t e[32], char out[13]) {
    int b = 8;
    while (b > 0 && e[b - 1] == ' ') b--;
    int x = 3;
    while (x > 0 && e[8 + x - 1] == ' ') x--;
    int pos = 0;
    uint8_t ntr = e[12];
    for (int i = 0; i < b; i++) {
        char c = (char)e[i];
        if (i == 0 && e[0] == 0x05) c = (char)0xE5;
        if (ntr & 0x08) c = lower_ascii(c);
        out[pos++] = c;
    }
    if (x > 0) {
        out[pos++] = '.';
        for (int i = 0; i < x; i++) {
            char c = (char)e[8 + i];
            if (ntr & 0x10) c = lower_ascii(c);
            out[pos++] = c;
        }
    }
    out[pos] = 0;
}

static int is_dot_entry(const uint8_t e[32]) {
    static const char dot11[]  = ".          ";
    static const char dot211[] = "..         ";
    if (memcmp(e, dot11, 11) == 0 || memcmp(e, dot211, 11) == 0) return 1;
    /* Some tools store ".          " with 0x00 fill; be lenient. */
    if (e[0] == '.' && (e[1] == ' ' || e[1] == 0) && e[2] == ' ') return 1;
    return 0;
}

static const uint8_t g_lfn_pos[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };

static int scan_sector(uint32_t lba, uint32_t base_slot, int count, lfn_state_t *lfs,
                       fat_scan_cb_t cb, void *ctx, int *done) {
    uint8_t sec[512];
    if (vol_read_rel(lba, sec) != 0) return FAT_EIO;
    for (int i = 0; i < count; i++) {
        uint32_t slot = base_slot + (uint32_t)i;
        const uint8_t *e = sec + i * 32;
        if (e[0] == 0x00) {
            *done = 1;
            return FAT_OK;
        }
        if (e[0] == 0xE5) {
            lfn_reset(lfs);
            continue;
        }
        uint8_t attr = e[11];
        if ((attr & 0x3F) == 0x0F) {
            if (e[0] & 0x40) lfn_reset(lfs);
            if (!lfs->active) {
                if (e[0] & 0x40) {
                    lfn_reset(lfs);
                    lfs->active = 1;
                } else {
                    continue;
                }
            }
            int ord = e[0] & 0x1F;
            if (ord < 1 || ord > 20) {
                lfn_reset(lfs);
                continue;
            }
            if (lfs->checksum_set && lfs->checksum != e[13]) {
                lfn_reset(lfs);
                continue;
            }
            lfs->checksum = e[13];
            lfs->checksum_set = 1;
            for (int j = 0; j < 13; j++) {
                lfs->chunks[ord - 1][j] = rd16(e + g_lfn_pos[j]);
            }
            lfs->present |= (1u << (ord - 1));
            lfs->slots[ord - 1] = slot;
            if ((uint32_t)ord > lfs->max_ord) lfs->max_ord = (uint32_t)ord;
            continue;
        }
        if (attr & FAT_ATTR_VOLUME_ID) {
            lfn_reset(lfs);
            continue;
        }
        if (is_dot_entry(e)) {
            lfn_reset(lfs);
            continue;
        }

        fat_dirent_t ent;
        memset(&ent, 0, sizeof(ent));
        build_short_name(e, ent.short_name);
        ent.attr = attr;
        ent.is_dir = (attr & FAT_ATTR_DIRECTORY) ? 1 : 0;
        uint32_t hi = (g_vol.info.fat_type == 32) ? (uint32_t)rd16(e + 20) : 0;
        ent.first_cluster = (hi << 16) | (uint32_t)rd16(e + 26);
        ent.size = ent.is_dir ? 0 : rd32(e + 28);

        int used_lfn = 0;
        uint32_t lfn_slots_copy[20];
        int lfn_count_copy = 0;
        if (lfs->active && lfs->max_ord >= 1 && lfs->max_ord <= 20) {
            uint32_t need_mask = (1u << lfs->max_ord) - 1u;
            if (lfs->present == need_mask && lfs->checksum == short_checksum(e)) {
                int pos = 0;
                int stopped = 0;
                for (uint32_t ord = 0; ord < lfs->max_ord && !stopped; ord++) {
                    for (int j = 0; j < 13; j++) {
                        uint16_t u = lfs->chunks[ord][j];
                        if (u == 0x0000 || u == 0xFFFF) { stopped = 1; break; }
                        pos = utf16_to_utf8(u, ent.name, (int)sizeof(ent.name), pos);
                    }
                }
                if (pos >= (int)sizeof(ent.name)) pos = (int)sizeof(ent.name) - 1;
                ent.name[pos] = 0;
                if (pos > 0) {
                    used_lfn = 1;
                    lfn_count_copy = (int)lfs->max_ord;
                    for (int ord = 0; ord < lfn_count_copy; ord++)
                        lfn_slots_copy[ord] = lfs->slots[ord];
                }
            }
        }
        lfn_reset(lfs);
        if (!used_lfn) {
            strncpy(ent.name, ent.short_name, sizeof(ent.name) - 1);
            ent.name[sizeof(ent.name) - 1] = 0;
        }
        int r = cb(&ent, slot, lfn_slots_copy, lfn_count_copy, ctx);
        if (r) {
            *done = 1;
            return r;
        }
    }
    return FAT_OK;
}

static int fat_dir_scan(const fat_dir_t *dir, fat_scan_cb_t cb, void *ctx) {
    dir_reader_t r;
    dir_reader_init(&r, dir);
    lfn_state_t lfs;
    lfn_reset(&lfs);
    int done = 0;
    for (;;) {
        uint32_t lba = 0, base_slot = 0;
        int count = 0;
        int rr = dir_reader_next(&r, &lba, &base_slot, &count);
        if (rr < 0) return FAT_EIO;
        if (rr == 0) break;
        int s = scan_sector(lba, base_slot, count, &lfs, cb, ctx, &done);
        if (s != FAT_OK) return s; /* negative I/O error or positive stop result */
        if (done) break;
    }
    return FAT_OK;
}

/* ---------------- path lookup ---------------- */
typedef struct {
    const char *leaf;
    fat_located_t *out;
    int found;
} find_ctx_t;

static int find_cb(const fat_dirent_t *ent, uint32_t short_slot,
                   const uint32_t *lfn_slots, int lfn_count, void *ctx) {
    find_ctx_t *fc = (find_ctx_t *)ctx;
    if (!str_eq_ci(ent->name, fc->leaf) && !str_eq_ci(ent->short_name, fc->leaf)) return 0;
    memset(fc->out, 0, sizeof(*fc->out));
    fc->out->ent = *ent;
    fc->out->short_slot = short_slot;
    fc->out->lfn_count = lfn_count;
    for (int i = 0; i < lfn_count && i < 20; i++) fc->out->lfn_slots[i] = lfn_slots[i];
    fc->found = 1;
    return 1;
}

static int find_in_dir(const fat_dir_t *dir, const char *leaf, fat_located_t *out) {
    find_ctx_t fc;
    memset(&fc, 0, sizeof(fc));
    fc.leaf = leaf;
    fc.out = out;
    out->parent = *dir;
    int r = fat_dir_scan(dir, find_cb, &fc);
    if (r < 0) return r;
    if (!fc.found) return FAT_ENOENT;
    out->parent = *dir;
    return FAT_OK;
}

static int resolve_dir_path(const char *norm, fat_dir_t *out) {
    fat_dir_t cur = root_dir();
    if (norm[0] == '/' && norm[1] == 0) {
        *out = cur;
        return FAT_OK;
    }
    char tmp[FAT_PATH_MAX];
    strncpy(tmp, norm, sizeof(tmp) - 1);
    tmp[sizeof(tmp) - 1] = 0;
    char *p = tmp;
    if (*p == '/') p++;
    while (*p) {
        char *slash = strchr(p, '/');
        if (slash) *slash = 0;
        if (*p) {
            fat_located_t loc;
            int r = find_in_dir(&cur, p, &loc);
            if (r) return r;
            if (!loc.ent.is_dir) return FAT_ENOTDIR;
            if (!cluster_valid(loc.ent.first_cluster)) return FAT_EIO;
            cur.is_fixed = 0;
            cur.cluster = loc.ent.first_cluster;
        }
        if (!slash) break;
        p = slash + 1;
    }
    *out = cur;
    return FAT_OK;
}

static int split_parent(const char *norm, char *parent, size_t psize,
                        char *leaf, size_t lsize) {
    if (!norm || norm[0] != '/' || norm[1] == 0) return FAT_EINVAL;
    const char *slash = strrchr(norm, '/');
    if (!slash) return FAT_EINVAL;
    const char *name = slash + 1;
    if (!*name) return FAT_EINVAL;
    size_t nlen = strlen(name);
    if (nlen + 1 > lsize) return FAT_ENAMETOOLONG;
    memcpy(leaf, name, nlen + 1);
    size_t plen = (size_t)(slash - norm);
    if (plen == 0) {
        if (psize < 2) return FAT_ENAMETOOLONG;
        parent[0] = '/';
        parent[1] = 0;
    } else {
        if (plen + 1 > psize) return FAT_ENAMETOOLONG;
        memcpy(parent, norm, plen);
        parent[plen] = 0;
    }
    return FAT_OK;
}

static int locate_path(const char *path, fat_located_t *loc, int *is_root,
                       char *norm_out, size_t norm_size) {
    char norm[FAT_PATH_MAX];
    int r = fat_normalize_path(path, "/", norm, sizeof(norm));
    if (r) return r;
    if (norm_out && norm_size) {
        strncpy(norm_out, norm, norm_size - 1);
        norm_out[norm_size - 1] = 0;
    }
    if (norm[0] == '/' && norm[1] == 0) {
        if (is_root) *is_root = 1;
        return FAT_OK;
    }
    if (is_root) *is_root = 0;
    char parent[FAT_PATH_MAX];
    char leaf[FAT_NAME_MAX];
    r = split_parent(norm, parent, sizeof(parent), leaf, sizeof(leaf));
    if (r) return r;
    fat_dir_t pd;
    r = resolve_dir_path(parent, &pd);
    if (r) return r;
    return find_in_dir(&pd, leaf, loc);
}

static int validate_leaf_name(const char *name) {
    if (!name || !name[0]) return FAT_EINVAL;
    size_t len = strlen(name);
    if (len > 255) return FAT_ENAMETOOLONG;
    if (!strcmp(name, ".") || !strcmp(name, "..")) return FAT_EINVAL;
    if (name[len - 1] == ' ' || name[len - 1] == '.') return FAT_EINVAL;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20 || c > 0x7E) return FAT_EINVAL;
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|') return FAT_EINVAL;
    }
    return FAT_OK;
}

/* ---------------- entry creation / update / deletion ---------------- */
static void fat_now(uint16_t *time_out, uint16_t *date_out) {
    rtc_time_t t;
    rtc_read(&t);
    int year = t.year;
    if (year < 1980) year = 1980;
    if (year > 2107) year = 2107;
    int month = t.month; if (month < 1 || month > 12) month = 1;
    int day = t.day; if (day < 1 || day > 31) day = 1;
    int hour = t.hour; if (hour < 0 || hour > 23) hour = 0;
    int min = t.minute; if (min < 0 || min > 59) min = 0;
    int sec = t.second; if (sec < 0 || sec > 59) sec = 0;
    *time_out = (uint16_t)((hour << 11) | (min << 5) | (sec / 2));
    *date_out = (uint16_t)(((year - 1980) << 9) | (month << 5) | day);
}

static void fill_short_entry(uint8_t e[32], const uint8_t name11[11], uint8_t attr,
                             uint32_t cluster, uint32_t size, uint16_t time, uint16_t date) {
    memset(e, 0, 32);
    memcpy(e, name11, 11);
    e[11] = attr;
    e[12] = 0;
    wr16(e + 14, time);   /* creation time */
    wr16(e + 16, date);   /* creation date */
    wr16(e + 18, date);   /* last access date */
    wr16(e + 20, (g_vol.info.fat_type == 32) ? (uint16_t)((cluster >> 16) & 0xFFFF) : 0);
    wr16(e + 22, time);   /* write time */
    wr16(e + 24, date);   /* write date */
    wr16(e + 26, (uint16_t)(cluster & 0xFFFF));
    wr32(e + 28, size);
}

static int short11_from_display(const char *short_name, uint8_t out[11]) {
    memset(out, ' ', 11);
    const char *dot = strchr(short_name, '.');
    size_t blen = dot ? (size_t)(dot - short_name) : strlen(short_name);
    if (blen > 8) blen = 8;
    for (size_t i = 0; i < blen; i++) {
        char c = short_name[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        out[i] = (uint8_t)c;
    }
    if (dot) {
        const char *ext = dot + 1;
        size_t elen = strlen(ext);
        if (elen > 3) elen = 3;
        for (size_t i = 0; i < elen; i++) {
            char c = ext[i];
            if (c >= 'a' && c <= 'z') c = (char)(c - 32);
            out[8 + i] = (uint8_t)c;
        }
    }
    return FAT_OK;
}

typedef struct {
    uint8_t name11[11];
    int exists;
} short_exists_ctx_t;

static int short_exists_cb(const fat_dirent_t *ent, uint32_t slot,
                           const uint32_t *lfn_slots, int lfn_count, void *ctx) {
    (void)slot; (void)lfn_slots; (void)lfn_count;
    short_exists_ctx_t *sc = (short_exists_ctx_t *)ctx;
    uint8_t n11[11];
    short11_from_display(ent->short_name, n11);
    if (memcmp(n11, sc->name11, 11) == 0) {
        sc->exists = 1;
        return 1;
    }
    return 0;
}

static int dir_short_exists(const fat_dir_t *dir, const uint8_t name11[11]) {
    short_exists_ctx_t sc;
    memcpy(sc.name11, name11, 11);
    sc.exists = 0;
    int r = fat_dir_scan(dir, short_exists_cb, &sc);
    if (r < 0) return -1;
    return sc.exists;
}

static int is_valid_short_char(char c) {
    if (c >= 'A' && c <= 'Z') return 1;
    if (c >= '0' && c <= '9') return 1;
    return strchr("$%'-_@~`!(){}^#&", c) != 0;
}

static int sanitize_short_char(char c) {
    if (c >= 'a' && c <= 'z') return c - 32;
    if (c >= 'A' && c <= 'Z') return c;
    if (c >= '0' && c <= '9') return c;
    if (is_valid_short_char(c)) return c;
    return '_';
}

static void make_base_ext(const char *name, char base[9], char ext[4], int *was_clean) {
    const char *dot = strrchr(name, '.');
    const char *base_end = dot ? dot : name + strlen(name);
    int base_len = (int)(base_end - name);
    int ext_len = dot ? (int)strlen(dot + 1) : 0;
    /* Count dots in base; multiple dots are not a clean 8.3 name. */
    int dots_in_base = 0;
    for (int i = 0; i < base_len; i++) if (name[i] == '.') dots_in_base++;
    if (dot && strchr(name, '.') != dot) dots_in_base++;
    int clean = (base_len >= 1 && base_len <= 8 && ext_len <= 3 && dots_in_base == 0);
    for (int i = 0; i < base_len; i++) {
        char c = name[i];
        if (c == ' ' || c == '.') clean = 0;
        if (!is_valid_short_char(c) && !(c >= 'a' && c <= 'z')) clean = 0;
    }
    for (int i = 0; dot && dot[1 + i]; i++) {
        char c = dot[1 + i];
        if (c == ' ' || c == '.') clean = 0;
        if (!is_valid_short_char(c) && !(c >= 'a' && c <= 'z')) clean = 0;
    }
    if (base_len < 1) clean = 0;
    if (was_clean) *was_clean = clean;

    int bl = base_len < 8 ? base_len : 8;
    if (bl < 1) {
        base[0] = 'F'; base[1] = 'I'; base[2] = 'L'; base[3] = 'E'; bl = 4;
    }
    for (int i = 0; i < bl; i++) base[i] = (char)sanitize_short_char(name[i]);
    base[bl] = 0;
    int el = ext_len < 3 ? ext_len : 3;
    for (int i = 0; i < el; i++) ext[i] = (char)sanitize_short_char(dot[1 + i]);
    ext[el] = 0;
}

static void build_short11(const char *base, const char *ext, uint8_t out[11]) {
    memset(out, ' ', 11);
    size_t bl = strlen(base); if (bl > 8) bl = 8;
    size_t el = strlen(ext); if (el > 3) el = 3;
    memcpy(out, base, bl);
    memcpy(out + 8, ext, el);
}

static int generate_short_name(const fat_dir_t *dir, const char *name,
                               uint8_t short11[11]) {
    char base[9], ext[4];
    int clean = 0;
    make_base_ext(name, base, ext, &clean);
    uint8_t c11[11];
    build_short11(base, ext, c11);

    if (clean) {
        /* Try the natural 8.3 alias first. */
        int ex = dir_short_exists(dir, c11);
        if (ex < 0) return FAT_EIO;
        if (!ex) {
            memcpy(short11, c11, 11);
            return FAT_OK;
        }
    }

    int ex = 0;

    /* Need a numeric tail ~N. */
    for (uint32_t n = 1; n <= 999999u; n++) {
        char num[12];
        itoa((int)n, num, 10);
        size_t nlen = strlen(num);
        if (nlen + 1 > 7) break;
        size_t keep = 8 - nlen - 1;
        char b2[9];
        size_t bl = strlen(base);
        if (bl > keep) bl = keep;
        if (bl == 0) {
            b2[0] = 'F'; b2[1] = 'I'; b2[2] = 'L'; b2[3] = 'E';
            bl = 4;
            if (bl > keep) bl = keep;
        }
        memcpy(b2, base, bl);
        b2[bl] = '~';
        memcpy(b2 + bl + 1, num, nlen);
        b2[bl + 1 + nlen] = 0;
        build_short11(b2, ext, c11);
        ex = dir_short_exists(dir, c11);
        if (ex < 0) return FAT_EIO;
        if (!ex) {
            memcpy(short11, c11, 11);
            return FAT_OK;
        }
    }
    return FAT_EEXIST;
}

static int dir_extend_cluster(const fat_dir_t *dir) {
    if (dir->is_fixed) return FAT_ENOSPC;
    if (!cluster_valid(dir->cluster)) return FAT_EIO;
    uint32_t last = dir->cluster;
    uint32_t guard = 0;
    for (;;) {
        uint32_t next = 0;
        if (fat_get_entry(last, &next) != FAT_OK) return FAT_EIO;
        if (next == 0 || is_eoc(next)) break;
        if (is_bad_cluster(next) || !cluster_valid(next)) return FAT_EIO;
        last = next;
        if (++guard > g_vol.info.cluster_count) return FAT_EIO;
    }
    uint32_t nc = 0;
    int r = fat_alloc_cluster(1, &nc);
    if (r) return r;
    if (fat_set_entry(last, nc) != FAT_OK) {
        fat_free_chain(nc);
        return FAT_EIO;
    }
    return FAT_OK;
}

/* Find n contiguous free directory slots; extends cluster directories. */
static int dir_find_free_run(const fat_dir_t *dir, uint32_t n,
                             uint32_t *first_slot, int *crossed_old_end) {
    *crossed_old_end = 0;
    uint32_t old_end = 0xFFFFFFFFu;
    uint32_t run_start = 0xFFFFFFFFu;
    uint32_t run_len = 0;

    if (dir->is_fixed) {
        dir_reader_t r;
        dir_reader_init(&r, dir);
        for (;;) {
            uint32_t lba = 0, base = 0;
            int count = 0;
            int rr = dir_reader_next(&r, &lba, &base, &count);
            if (rr < 0) return FAT_EIO;
            if (rr == 0) break;
            uint8_t sec[512];
            if (vol_read_rel(lba, sec) != 0) return FAT_EIO;
            for (int i = 0; i < count; i++) {
                uint32_t slot = base + (uint32_t)i;
                uint8_t b0 = sec[i * 32];
                int free_slot;
                if (old_end != 0xFFFFFFFFu) free_slot = 1;
                else if (b0 == 0xE5) free_slot = 1;
                else if (b0 == 0x00) { old_end = slot; free_slot = 1; }
                else free_slot = 0;
                if (free_slot) {
                    if (run_len == 0) run_start = slot;
                    run_len++;
                    if (run_len >= n) {
                        *first_slot = run_start;
                        *crossed_old_end = (old_end != 0xFFFFFFFFu && (run_start + n) > old_end) ? 1 : 0;
                        return FAT_OK;
                    }
                } else {
                    run_len = 0;
                }
            }
        }
        return FAT_ENOSPC;
    }

    if (!cluster_valid(dir->cluster)) return FAT_EIO;
    dir_reader_t r;
    dir_reader_init(&r, dir);
    uint32_t slot_cursor = 0;
    for (;;) {
        uint32_t lba = 0, base = 0;
        int count = 0;
        int rr = dir_reader_next(&r, &lba, &base, &count);
        if (rr < 0) return FAT_EIO;
        if (rr == 0) {
            /* End of cluster chain: append another zeroed cluster if needed. */
            int er = dir_extend_cluster(dir);
            if (er) return er;
            continue;
        }
        uint8_t sec[512];
        if (vol_read_rel(lba, sec) != 0) return FAT_EIO;
        for (int i = 0; i < count; i++) {
            uint32_t slot = base + (uint32_t)i;
            slot_cursor = slot + 1;
            (void)slot_cursor;
            uint8_t b0 = sec[i * 32];
            int free_slot;
            if (old_end != 0xFFFFFFFFu) free_slot = 1;
            else if (b0 == 0xE5) free_slot = 1;
            else if (b0 == 0x00) { old_end = slot; free_slot = 1; }
            else free_slot = 0;
            if (free_slot) {
                if (run_len == 0) run_start = slot;
                run_len++;
                if (run_len >= n) {
                    *first_slot = run_start;
                    *crossed_old_end = (old_end != 0xFFFFFFFFu && (run_start + n) > old_end) ? 1 : 0;
                    return FAT_OK;
                }
            } else {
                run_len = 0;
            }
        }
    }
}

static int fat_create_entry(const fat_dir_t *dir, const char *name, uint8_t attr,
                            uint32_t cluster, uint32_t size, uint32_t *short_slot_out) {
    int vr = validate_leaf_name(name);
    if (vr) return vr;
    size_t len = strlen(name);
    if (len > 255) return FAT_ENAMETOOLONG;

    uint8_t short11[11];
    int r = generate_short_name(dir, name, short11);
    if (r) return r;

    /* Decide if an LFN entry is required: compare with canonical 8.3 display. */
    char short_display[13];
    int b = 8; while (b > 0 && short11[b - 1] == ' ') b--;
    int x = 3; while (x > 0 && short11[8 + x - 1] == ' ') x--;
    int sp = 0;
    for (int i = 0; i < b; i++) short_display[sp++] = (char)short11[i];
    if (x > 0) {
        short_display[sp++] = '.';
        for (int i = 0; i < x; i++) short_display[sp++] = (char)short11[8 + i];
    }
    short_display[sp] = 0;
    int need_lfn = strcmp(name, short_display) != 0;

    uint32_t lfns = need_lfn ? (uint32_t)((len + 12) / 13) : 0;
    if (lfns > 20) return FAT_ENAMETOOLONG;
    uint32_t nslots = lfns + 1;
    uint32_t first_slot = 0;
    int crossed = 0;
    r = dir_find_free_run(dir, nslots, &first_slot, &crossed);
    if (r) return r;

    uint16_t time, date;
    fat_now(&time, &date);
    uint8_t chk = short_checksum(short11);

    for (uint32_t p = 0; p < lfns; p++) {
        uint32_t ord = lfns - p;
        uint8_t e[32];
        memset(e, 0, 32);
        e[0] = (uint8_t)(ord | (ord == lfns ? 0x40u : 0u));
        e[11] = FAT_ATTR_LFN;
        e[12] = 0;
        e[13] = chk;
        wr16(e + 26, 0);
        for (int j = 0; j < 13; j++) {
            uint32_t idx = (ord - 1u) * 13u + (uint32_t)j;
            uint16_t u;
            if (idx < len) u = (uint8_t)name[idx];
            else if (idx == len) u = 0x0000;
            else u = 0xFFFF;
            wr16(e + g_lfn_pos[j], u);
        }
        r = dir_write_raw(dir, first_slot + p, e);
        if (r) return r;
    }

    uint8_t se[32];
    fill_short_entry(se, short11, attr, cluster, attr & FAT_ATTR_DIRECTORY ? 0 : size, time, date);
    r = dir_write_raw(dir, first_slot + lfns, se);
    if (r) return r;

    if (crossed) {
        uint32_t next_slot = first_slot + nslots;
        uint32_t lba;
        uint16_t off;
        if (dir_slot_pos(dir, next_slot, &lba, &off) == FAT_OK) {
            uint8_t zero[32];
            memset(zero, 0, sizeof(zero));
            dir_write_raw(dir, next_slot, zero);
        }
    }
    if (short_slot_out) *short_slot_out = first_slot + lfns;
    return FAT_OK;
}

static int delete_located(const fat_located_t *loc) {
    for (int i = 0; i < loc->lfn_count && i < 20; i++) {
        int r = dir_mark_deleted(&loc->parent, loc->lfn_slots[i]);
        if (r) return r;
    }
    return dir_mark_deleted(&loc->parent, loc->short_slot);
}

static int update_located_cluster_size(const fat_located_t *loc, uint32_t cluster,
                                       uint32_t size) {
    uint8_t e[32];
    int r = dir_read_raw(&loc->parent, loc->short_slot, e);
    if (r) return r;
    uint16_t time, date;
    fat_now(&time, &date);
    e[11] |= FAT_ATTR_ARCHIVE;
    wr16(e + 20, (g_vol.info.fat_type == 32) ? (uint16_t)((cluster >> 16) & 0xFFFF) : 0);
    wr16(e + 22, time);
    wr16(e + 24, date);
    wr16(e + 26, (uint16_t)(cluster & 0xFFFF));
    wr32(e + 28, size);
    return dir_write_raw(&loc->parent, loc->short_slot, e);
}

/* ---------------- file and directory API ---------------- */
int fat_stat(const char *path, fat_dirent_t *out) {
    if (!g_vol.info.mounted) return FAT_EIO;
    char norm[FAT_PATH_MAX];
    int r = fat_normalize_path(path, "/", norm, sizeof(norm));
    if (r) return r;
    if (norm[0] == '/' && norm[1] == 0) {
        if (out) {
            memset(out, 0, sizeof(*out));
            strcpy(out->name, "/");
            strcpy(out->short_name, "/");
            out->attr = FAT_ATTR_DIRECTORY;
            out->is_dir = 1;
        }
        return FAT_OK;
    }
    fat_located_t loc;
    int is_root = 0;
    r = locate_path(path, &loc, &is_root, 0, 0);
    if (r) return r;
    if (is_root) return FAT_ENOENT;
    if (out) *out = loc.ent;
    return FAT_OK;
}

typedef struct {
    fat_dir_cb_t user;
    void *ctx;
} list_adapter_t;

static int list_adapter_cb(const fat_dirent_t *ent, uint32_t slot,
                           const uint32_t *lfn_slots, int lfn_count, void *ctx) {
    (void)slot; (void)lfn_slots; (void)lfn_count;
    list_adapter_t *a = (list_adapter_t *)ctx;
    return a->user(ent, a->ctx) ? 1 : 0;
}

int fat_list(const char *path, fat_dir_cb_t cb, void *ctx) {
    if (!g_vol.info.mounted) return FAT_EIO;
    if (!cb) return FAT_EINVAL;
    char norm[FAT_PATH_MAX];
    int r = fat_normalize_path(path, "/", norm, sizeof(norm));
    if (r) return r;
    fat_dir_t dir;
    if (norm[0] == '/' && norm[1] == 0) {
        dir = root_dir();
    } else {
        fat_located_t loc;
        int is_root = 0;
        r = locate_path(path, &loc, &is_root, 0, 0);
        if (r) return r;
        if (is_root) return FAT_EINVAL;
        if (!loc.ent.is_dir) return FAT_ENOTDIR;
        if (!cluster_valid(loc.ent.first_cluster)) return FAT_EIO;
        dir.is_fixed = 0;
        dir.cluster = loc.ent.first_cluster;
    }
    list_adapter_t a;
    a.user = cb;
    a.ctx = ctx;
    int sr = fat_dir_scan(&dir, list_adapter_cb, &a);
    if (sr < 0) return sr;
    return FAT_OK;
}

int fat_read_at(const char *path, uint32_t offset, void *buf, uint32_t len) {
    if (!g_vol.info.mounted) return FAT_EIO;
    if (!buf && len) return FAT_EINVAL;
    char norm[FAT_PATH_MAX];
    fat_located_t loc;
    int is_root = 0;
    int r = locate_path(path, &loc, &is_root, norm, sizeof(norm));
    if (r) return r;
    if (is_root || loc.ent.is_dir) return FAT_EISDIR;
    uint32_t size = loc.ent.size;
    if (offset >= size) return 0;
    if (len > size - offset) len = size - offset;
    if (len == 0) return 0;
    if (len > 0x7FFFFFFFu) len = 0x7FFFFFFFu;
    if (!cluster_valid(loc.ent.first_cluster)) return FAT_EIO;

    uint32_t cluster_bytes = g_vol.info.cluster_bytes;
    uint32_t skip = offset / cluster_bytes;
    uint32_t pos = offset % cluster_bytes;
    uint32_t c = loc.ent.first_cluster;
    for (uint32_t i = 0; i < skip; i++) {
        uint32_t next = 0;
        if (fat_get_entry(c, &next)) return FAT_EIO;
        if (next == 0 || is_eoc(next) || is_bad_cluster(next)) return FAT_EIO;
        if (!cluster_valid(next)) return FAT_EIO;
        c = next;
    }

    uint8_t sec[512];
    uint32_t total = 0;
    uint8_t *dst = (uint8_t *)buf;
    while (len > 0) {
        if (!cluster_valid(c)) return FAT_EIO;
        uint32_t lba = cluster_lba(c) + pos / 512u;
        uint32_t in_sec = pos % 512u;
        if (vol_read_rel(lba, sec) != 0) return FAT_EIO;
        uint32_t chunk = 512u - in_sec;
        if (chunk > len) chunk = len;
        uint32_t rem_cluster = cluster_bytes - pos;
        if (chunk > rem_cluster) chunk = rem_cluster;
        memcpy(dst, sec + in_sec, chunk);
        dst += chunk;
        len -= chunk;
        total += chunk;
        pos += chunk;
        if (pos >= cluster_bytes && len > 0) {
            uint32_t next = 0;
            if (fat_get_entry(c, &next)) return FAT_EIO;
            if (next == 0 || is_eoc(next)) return FAT_EIO;
            if (is_bad_cluster(next) || !cluster_valid(next)) return FAT_EIO;
            c = next;
            pos = 0;
        }
    }
    return (int)total;
}

int fat_read_file(const char *path, void *buf, uint32_t cap, uint32_t *out_size) {
    if (out_size) *out_size = 0;
    fat_dirent_t de;
    int r = fat_stat(path, &de);
    if (r) return r;
    if (de.is_dir) return FAT_EISDIR;
    uint32_t len = de.size;
    if (len > cap) len = cap;
    int n = 0;
    if (len > 0) {
        n = fat_read_at(path, 0, buf, len);
        if (n < 0) return n;
    }
    if (out_size) *out_size = (uint32_t)n;
    return FAT_OK;
}

static int fat_write_cluster_data(uint32_t c, const uint8_t *data, uint32_t chunk) {
    uint32_t lba = cluster_lba(c);
    uint32_t spc = g_vol.info.sectors_per_cluster;
    uint32_t cluster_bytes = g_vol.info.cluster_bytes;
    uint8_t sec[512];
    uint32_t written = 0;
    for (uint32_t s = 0; s < spc; s++) {
        uint32_t take = 0;
        if (written < chunk) {
            take = chunk - written;
            if (take > 512u) take = 512u;
            memcpy(sec, data + written, take);
        }
        if (take < 512u) memset(sec + take, 0, 512u - take);
        if (vol_write_rel(lba + s, sec) != 0) return FAT_EIO;
        written += take;
        if (written >= cluster_bytes && take == 0) break;
    }
    return FAT_OK;
}

static int fat_write_data(uint32_t old_first, const void *data, uint32_t size,
                          uint32_t *out_first) {
    if (size == 0) {
        if (cluster_valid(old_first)) {
            int r = fat_free_chain(old_first);
            if (r) return r;
        }
        *out_first = 0;
        return FAT_OK;
    }
    uint32_t cluster_bytes = g_vol.info.cluster_bytes;
    uint32_t first = 0, prev = 0;
    uint32_t cur_old = cluster_valid(old_first) ? old_first : 0;
    const uint8_t *src = (const uint8_t *)data;
    uint32_t off = 0;
    while (off < size) {
        uint32_t c = 0;
        uint32_t old_next = 0;
        if (cur_old) {
            c = cur_old;
            uint32_t v = 0;
            if (fat_get_entry(c, &v)) return FAT_EIO;
            if (cluster_valid(v) && !is_bad_cluster(v)) old_next = v;
        } else {
            int r = fat_alloc_cluster(0, &c);
            if (r) return r;
        }
        uint32_t chunk = size - off;
        if (chunk > cluster_bytes) chunk = cluster_bytes;
        int r = fat_write_cluster_data(c, src + off, chunk);
        if (r) return r;
        if (!first) first = c;
        if (prev) {
            if (fat_set_entry(prev, c)) return FAT_EIO;
        }
        prev = c;
        off += chunk;
        if (off >= size) {
            if (fat_set_entry(prev, eoc_marker())) return FAT_EIO;
            if (old_next) {
                if (fat_free_chain(old_next)) return FAT_EIO;
            }
            break;
        }
        cur_old = old_next;
    }
    *out_first = first;
    return FAT_OK;
}

int fat_write_file(const char *path, const void *data, uint32_t size) {
    if (!g_vol.info.mounted) return FAT_EIO;
    if (size && !data) return FAT_EINVAL;
    char norm[FAT_PATH_MAX];
    int r = fat_normalize_path(path, "/", norm, sizeof(norm));
    if (r) return r;
    if (norm[0] == '/' && norm[1] == 0) return FAT_EISDIR;
    char parent[FAT_PATH_MAX];
    char leaf[FAT_NAME_MAX];
    r = split_parent(norm, parent, sizeof(parent), leaf, sizeof(leaf));
    if (r) return r;
    r = validate_leaf_name(leaf);
    if (r) return r;
    fat_dir_t pd;
    r = resolve_dir_path(parent, &pd);
    if (r) return r;

    fat_located_t loc;
    int findr = find_in_dir(&pd, leaf, &loc);
    int existed = 0;
    if (findr == FAT_OK) {
        existed = 1;
        if (loc.ent.is_dir) return FAT_EISDIR;
        if (loc.ent.attr & FAT_ATTR_READ_ONLY) return FAT_EROFS;
    } else if (findr != FAT_ENOENT) {
        return findr;
    }

    uint32_t new_first = 0;
    uint32_t needed = size ? (size + g_vol.info.cluster_bytes - 1u) / g_vol.info.cluster_bytes : 0;

    if (existed) {
        uint32_t old_len = 0;
        if (loc.ent.size > 0) {
            r = fat_chain_length(loc.ent.first_cluster, &old_len);
            if (r) return r;
        }
        if (needed > old_len && (needed - old_len) > g_vol.info.free_clusters)
            return FAT_ENOSPC;
        r = fat_write_data(loc.ent.first_cluster, data, size, &new_first);
        if (r) return r;
        r = update_located_cluster_size(&loc, new_first, size);
        fat_finish_update();
        return r;
    }

    if (needed > g_vol.info.free_clusters) return FAT_ENOSPC;
    r = fat_write_data(0, data, size, &new_first);
    if (r) return r;
    r = fat_create_entry(&pd, leaf, FAT_ATTR_ARCHIVE, new_first, size, 0);
    if (r) {
        if (cluster_valid(new_first)) fat_free_chain(new_first);
        return r;
    }
    fat_finish_update();
    return FAT_OK;
}

static uint32_t dir_parent_cluster(const fat_dir_t *dir) {
    if (dir->is_fixed) return 0;
    /* In FAT32 the root directory's cluster number is stored as 0 in a
     * child directory's ".." slot (FatFs/MS spec); fsck.fat rejects the
     * actual root cluster here. */
    if (g_vol.info.fat_type == 32 && dir->cluster == g_vol.root_cluster)
        return 0;
    return dir->cluster;
}

int fat_mkdir(const char *path) {
    if (!g_vol.info.mounted) return FAT_EIO;
    char norm[FAT_PATH_MAX];
    int r = fat_normalize_path(path, "/", norm, sizeof(norm));
    if (r) return r;
    if (norm[0] == '/' && norm[1] == 0) return FAT_EEXIST;
    char parent[FAT_PATH_MAX];
    char leaf[FAT_NAME_MAX];
    r = split_parent(norm, parent, sizeof(parent), leaf, sizeof(leaf));
    if (r) return r;
    r = validate_leaf_name(leaf);
    if (r) return r;
    fat_dir_t pd;
    r = resolve_dir_path(parent, &pd);
    if (r) return r;
    fat_located_t loc;
    int fr = find_in_dir(&pd, leaf, &loc);
    if (fr == FAT_OK) return FAT_EEXIST;
    if (fr != FAT_ENOENT) return fr;

    uint32_t dc = 0;
    r = fat_alloc_cluster(1, &dc);
    if (r) return r;

    uint16_t time, date;
    fat_now(&time, &date);
    uint8_t sec[512];
    memset(sec, 0, sizeof(sec));
    uint8_t dot11[11], dot211[11];
    memset(dot11, ' ', 11); dot11[0] = '.';
    memset(dot211, ' ', 11); dot211[0] = '.'; dot211[1] = '.';
    uint32_t parent_cluster = dir_parent_cluster(&pd);
    fill_short_entry(sec, dot11, FAT_ATTR_DIRECTORY, dc, 0, time, date);
    fill_short_entry(sec + 32, dot211, FAT_ATTR_DIRECTORY, parent_cluster, 0, time, date);
    if (vol_write_rel(cluster_lba(dc), sec) != 0) {
        fat_free_chain(dc);
        return FAT_EIO;
    }
    r = fat_create_entry(&pd, leaf, FAT_ATTR_DIRECTORY, dc, 0, 0);
    if (r) {
        fat_free_chain(dc);
        return r;
    }
    fat_finish_update();
    return FAT_OK;
}

int fat_delete(const char *path) {
    if (!g_vol.info.mounted) return FAT_EIO;
    fat_located_t loc;
    int is_root = 0;
    int r = locate_path(path, &loc, &is_root, 0, 0);
    if (r) return r;
    if (is_root) return FAT_EISDIR;
    if (loc.ent.is_dir) return FAT_EISDIR;
    if (loc.ent.attr & FAT_ATTR_READ_ONLY) return FAT_EROFS;
    if (cluster_valid(loc.ent.first_cluster)) {
        r = fat_free_chain(loc.ent.first_cluster);
        if (r) return r;
    }
    r = delete_located(&loc);
    fat_finish_update();
    return r;
}

typedef struct {
    int found;
} nonempty_ctx_t;

static int nonempty_cb(const fat_dirent_t *ent, uint32_t slot,
                       const uint32_t *lfn_slots, int lfn_count, void *ctx) {
    (void)ent; (void)slot; (void)lfn_slots; (void)lfn_count;
    nonempty_ctx_t *nc = (nonempty_ctx_t *)ctx;
    nc->found = 1;
    return 1;
}

int fat_rmdir(const char *path) {
    if (!g_vol.info.mounted) return FAT_EIO;
    fat_located_t loc;
    int is_root = 0;
    int r = locate_path(path, &loc, &is_root, 0, 0);
    if (r) return r;
    if (is_root) return FAT_EINVAL;
    if (!loc.ent.is_dir) return FAT_ENOTDIR;
    if (loc.ent.attr & FAT_ATTR_READ_ONLY) return FAT_EROFS;
    if (!cluster_valid(loc.ent.first_cluster)) return FAT_EIO;
    fat_dir_t d;
    d.is_fixed = 0;
    d.cluster = loc.ent.first_cluster;
    nonempty_ctx_t nc;
    memset(&nc, 0, sizeof(nc));
    r = fat_dir_scan(&d, nonempty_cb, &nc);
    if (r < 0) return r;
    if (nc.found) return FAT_ENOTEMPTY;
    uint32_t cl = loc.ent.first_cluster;
    r = delete_located(&loc);
    if (r) return r;
    r = fat_free_chain(cl);
    fat_finish_update();
    return r;
}

static int update_dotdot(uint32_t dir_cluster, uint32_t parent_cluster) {
    if (!cluster_valid(dir_cluster)) return FAT_EIO;
    uint32_t lba = cluster_lba(dir_cluster);
    uint8_t sec[512];
    if (vol_read_rel(lba, sec) != 0) return FAT_EIO;
    /* Second directory slot is "..". */
    uint8_t *e = sec + 32;
    wr16(e + 20, (g_vol.info.fat_type == 32) ? (uint16_t)((parent_cluster >> 16) & 0xFFFF) : 0);
    wr16(e + 26, (uint16_t)(parent_cluster & 0xFFFF));
    if (vol_write_rel(lba, sec) != 0) return FAT_EIO;
    return FAT_OK;
}

static int path_is_prefix_ci(const char *prefix, const char *path) {
    while (*prefix) {
        if (lower_ascii(*prefix) != lower_ascii(*path)) return 0;
        prefix++; path++;
    }
    return *path == 0 || *path == '/';
}

int fat_rename(const char *old_path, const char *new_path) {
    if (!g_vol.info.mounted) return FAT_EIO;
    char old_norm[FAT_PATH_MAX], new_norm[FAT_PATH_MAX];
    int r = fat_normalize_path(old_path, "/", old_norm, sizeof(old_norm));
    if (r) return r;
    r = fat_normalize_path(new_path, "/", new_norm, sizeof(new_norm));
    if (r) return r;
    if (old_norm[0] == '/' && old_norm[1] == 0) return FAT_EINVAL;
    if (new_norm[0] == '/' && new_norm[1] == 0) return FAT_EINVAL;
    if (!strcmp(old_norm, new_norm) || str_eq_ci(old_norm, new_norm)) return FAT_OK;

    fat_located_t old_loc;
    int is_root = 0;
    r = locate_path(old_norm, &old_loc, &is_root, 0, 0);
    if (r) return r;
    if (is_root) return FAT_EINVAL;

    char new_parent[FAT_PATH_MAX], new_leaf[FAT_NAME_MAX];
    r = split_parent(new_norm, new_parent, sizeof(new_parent), new_leaf, sizeof(new_leaf));
    if (r) return r;
    r = validate_leaf_name(new_leaf);
    if (r) return r;

    if (old_loc.ent.is_dir && path_is_prefix_ci(old_norm, new_norm)) return FAT_EINVAL;

    fat_dir_t npd;
    r = resolve_dir_path(new_parent, &npd);
    if (r) return r;
    fat_located_t existing;
    int fr = find_in_dir(&npd, new_leaf, &existing);
    if (fr == FAT_OK) return FAT_EEXIST;
    if (fr != FAT_ENOENT) return fr;

    r = fat_create_entry(&npd, new_leaf, old_loc.ent.attr, old_loc.ent.first_cluster,
                         old_loc.ent.size, 0);
    if (r) return r;

    if (old_loc.ent.is_dir) {
        uint32_t parent_cluster = dir_parent_cluster(&npd);
        r = update_dotdot(old_loc.ent.first_cluster, parent_cluster);
        if (r) return r;
    }
    r = delete_located(&old_loc);
    fat_finish_update();
    return r;
}

/* ---------------- mount / volume detection ---------------- */
static int scan_free_clusters(void) {
    uint32_t free_count = 0;
    uint32_t next_free = 2;
    int have_next = 0;
    uint32_t total = g_vol.info.cluster_count;
    for (uint32_t c = 2; c < total + 2u; c++) {
        uint32_t v = 0;
        if (fat_get_entry(c, &v)) return FAT_EIO;
        if (v == 0) {
            free_count++;
            if (!have_next) { next_free = c; have_next = 1; }
        }
    }
    g_vol.info.free_clusters = free_count;
    g_vol.next_free = next_free;
    return FAT_OK;
}

static void scan_volume_label(void) {
    fat_dir_t root = root_dir();
    dir_reader_t r;
    dir_reader_init(&r, &root);
    for (;;) {
        uint32_t lba = 0, base = 0;
        int count = 0;
        int rr = dir_reader_next(&r, &lba, &base, &count);
        if (rr <= 0) break;
        uint8_t sec[512];
        if (vol_read_rel(lba, sec) != 0) break;
        for (int i = 0; i < count; i++) {
            const uint8_t *e = sec + i * 32;
            if (e[0] == 0x00) return;
            if (e[0] == 0xE5) continue;
            if (e[11] == FAT_ATTR_LFN) continue;
            if ((e[11] & FAT_ATTR_VOLUME_ID) && !(e[11] & FAT_ATTR_DIRECTORY)) {
                char lbl[12];
                memcpy(lbl, e, 11);
                lbl[11] = 0;
                int n = 11;
                while (n > 0 && (lbl[n - 1] == ' ' || lbl[n - 1] == 0)) n--;
                lbl[n] = 0;
                if (lbl[0]) {
                    strncpy(g_vol.info.label, lbl, 11);
                    g_vol.info.label[11] = 0;
                }
                return;
            }
        }
    }
}

static int try_mount_volume(int drv, uint32_t part_lba, int has_partition) {
    const block_drive_t *ad = block_get_drive(drv);
    if (!ad || !ad->present) return 0;
    uint8_t b[512];
    if (block_read_sectors(drv, part_lba, 1, b) != 0) return 0;
    if (b[510] != 0x55 || b[511] != 0xAA) return 0;
    if (memcmp(b + 3, "EXFAT   ", 8) == 0) return 0;
    if (memcmp(b + 3, "NTFS    ", 8) == 0) return 0;

    uint16_t bps = rd16(b + 11);
    if (bps != 512) return 0;
    uint8_t spc = b[13];
    if (spc == 0 || (spc & (spc - 1u)) != 0 || spc > 128) return 0;
    uint16_t reserved = rd16(b + 14);
    if (reserved == 0) return 0;
    uint8_t nfats = b[16];
    if (nfats < 1 || nfats > 4) return 0;
    uint16_t root_entries = rd16(b + 17);
    uint16_t tot16 = rd16(b + 19);
    uint16_t fatsz16 = rd16(b + 22);
    uint32_t tot32 = rd32(b + 32);
    uint32_t fatsz32 = rd32(b + 36);
    uint32_t fat_sectors = fatsz16 ? (uint32_t)fatsz16 : fatsz32;
    uint32_t total = tot16 ? (uint32_t)tot16 : tot32;
    uint8_t media = b[21];
    if (media != 0xF0 && media < 0xF8) return 0;
    if (total == 0 || fat_sectors == 0) return 0;

    uint32_t root_dir_sectors = ((uint32_t)root_entries * 32u + 511u) / 512u;
    uint64_t overhead = (uint64_t)reserved + (uint64_t)nfats * fat_sectors + root_dir_sectors;
    if (overhead >= total) return 0;
    uint32_t data_sectors = total - (uint32_t)overhead;
    uint32_t cluster_count = data_sectors / spc;
    if (cluster_count == 0) return 0;
    int type;
    if (cluster_count < 4085u) type = 12;
    else if (cluster_count < 65525u) type = 16;
    else type = 32;

    uint32_t root_cluster = 0;
    if (type == 32) {
        if (root_entries != 0 || fatsz16 != 0) return 0;
        if (rd16(b + 42) != 0) return 0; /* FAT32 version must be 0 */
        root_cluster = rd32(b + 44);
        if (root_cluster < 2 || root_cluster >= cluster_count + 2u) return 0;
    } else {
        if (root_entries == 0) return 0;
    }
    if ((uint64_t)part_lba + total > (uint64_t)ad->sectors) return 0;
    if ((uint64_t)part_lba + total > 0x10000000ull) return 0;

    memset(&g_vol, 0, sizeof(g_vol));
    g_vol.info.mounted = 1;
    g_vol.info.fat_type = type;
    g_vol.info.drive = drv;
    g_vol.info.part_lba = part_lba;
    g_vol.info.total_sectors = total;
    g_vol.info.bytes_per_sector = 512;
    g_vol.info.sectors_per_cluster = spc;
    g_vol.info.cluster_count = cluster_count;
    g_vol.info.cluster_bytes = (uint32_t)spc * 512u;
    g_vol.info.serial = rd32(b + 39);
    g_vol.info.has_partition = has_partition;
    g_vol.reserved_sectors = reserved;
    g_vol.num_fats = nfats;
    g_vol.fat_sectors = fat_sectors;
    g_vol.fat_start_lba = reserved;
    g_vol.root_entries = root_entries;
    g_vol.root_dir_sectors = root_dir_sectors;
    g_vol.root_dir_lba = reserved + (uint32_t)nfats * fat_sectors;
    g_vol.root_cluster = root_cluster;
    g_vol.data_lba = g_vol.root_dir_lba + root_dir_sectors;

    /* Volume label from the boot sector. */
    char raw_lbl[12];
    memcpy(raw_lbl, type == 32 ? b + 71 : b + 43, 11);
    raw_lbl[11] = 0;
    int ln = 11;
    while (ln > 0 && (raw_lbl[ln - 1] == ' ' || raw_lbl[ln - 1] == 0)) ln--;
    raw_lbl[ln] = 0;
    if (raw_lbl[0] && strncmp(raw_lbl, "NO NAME", 7) != 0) {
        strncpy(g_vol.info.label, raw_lbl, 11);
        g_vol.info.label[11] = 0;
    }

    if (scan_free_clusters() != FAT_OK) {
        memset(&g_vol, 0, sizeof(g_vol));
        return 0;
    }
    if (g_vol.info.label[0] == 0) scan_volume_label();

    if (type == 32) {
        uint16_t fsi = rd16(b + 48);
        if (fsi != 0 && fsi != 0xFFFF && fsi < reserved) {
            uint8_t fb[512];
            if (vol_read_rel(fsi, fb) == 0 &&
                rd32(fb) == 0x41615252u && rd32(fb + 484) == 0x61417272u &&
                rd32(fb + 508) == 0xAA550000u) {
                g_vol.fsinfo_valid = 1;
                g_vol.fsinfo_sector = fsi;
                uint32_t fsi_free = rd32(fb + 488);
                uint32_t fsi_next = rd32(fb + 492);
                if (fsi_free != g_vol.info.free_clusters ||
                    (fsi_next >= 2 && fsi_next < cluster_count + 2 && fsi_next != g_vol.next_free))
                    g_vol.fsinfo_dirty = 1;
            }
        }
    }
    return 1;
}

static int try_extended_partitions(int drv, uint32_t ext_base) {
    uint32_t ebr = ext_base;
    for (int step = 0; step < 16; step++) {
        uint8_t b[512];
        if (block_read_sectors(drv, ebr, 1, b) != 0) return 0;
        if (b[510] != 0x55 || b[511] != 0xAA) return 0;
        uint8_t type0 = b[446 + 4];
        uint32_t start0 = rd32(b + 446 + 8);
        if (type0 && start0 && try_mount_volume(drv, ebr + start0, 1)) return 1;
        uint8_t type1 = b[462 + 4];
        uint32_t start1 = rd32(b + 462 + 8);
        if (!type1 || !start1) break;
        if (type1 != 0x05 && type1 != 0x0F && type1 != 0x85) break;
        uint32_t next = ext_base + start1;
        if (next == ebr || next <= ebr) break;
        ebr = next;
    }
    return 0;
}

static int try_gpt(int drv) {
    const block_drive_t *ad = block_get_drive(drv);
    if (!ad || ad->present == 0) return 0;
    uint8_t b[512];
    if (block_read_sectors(drv, 1, 1, b) != 0) return 0;
    if (memcmp(b, "EFI PART", 8) != 0) return 0;
    uint32_t hdr_size = rd32(b + 12);
    if (hdr_size < 92 || hdr_size > 512) return 0;
    uint64_t entry_lba64 = rd64(b + 72);
    uint32_t num = rd32(b + 80);
    uint32_t esz = rd32(b + 84);
    if (entry_lba64 >> 32) return 0;
    if (num > 256) num = 256;
    if (esz < 128 || esz > 1024) return 0;
    uint32_t entry_lba = (uint32_t)entry_lba64;
    for (uint32_t i = 0; i < num; i++) {
        uint64_t off = (uint64_t)entry_lba * 512ull + (uint64_t)i * esz;
        uint32_t lba = (uint32_t)(off / 512ull);
        uint32_t so = (uint32_t)(off % 512ull);
        uint8_t e[128];
        uint8_t s1[512], s2[512];
        if (block_read_sectors(drv, lba, 1, s1) != 0) continue;
        if (so + 128 <= 512) {
            memcpy(e, s1 + so, 128);
        } else {
            uint32_t take = 512 - so;
            memcpy(e, s1 + so, take);
            if (block_read_sectors(drv, lba + 1, 1, s2) != 0) continue;
            memcpy(e + take, s2, 128 - take);
        }
        int nonzero = 0;
        for (int k = 0; k < 16; k++) if (e[k]) { nonzero = 1; break; }
        if (!nonzero) continue;
        uint64_t first64 = rd64(e + 32);
        uint64_t last64 = rd64(e + 40);
        if (first64 >> 32 || last64 >> 32) continue;
        if (rd64(e + 32) > rd64(e + 40)) continue;
        uint32_t first = (uint32_t)first64;
        if (first == 0 || first >= ad->sectors) continue;
        if (try_mount_volume(drv, first, 1)) return 1;
    }
    return 0;
}

static int mount_disk(int drv) {
    /* 1) Raw FAT volume without a partition table. */
    if (try_mount_volume(drv, 0, 0)) return 1;

    uint8_t b[512];
    if (block_read_sectors(drv, 0, 1, b) != 0) return 0;
    if (b[510] != 0x55 || b[511] != 0xAA) return 0;

    int is_gpt = 0;
    /* 2) MBR primary and extended partitions. */
    for (int i = 0; i < 4; i++) {
        const uint8_t *e = b + 446 + i * 16;
        uint8_t type = e[4];
        uint32_t start = rd32(e + 8);
        uint32_t count = rd32(e + 12);
        if (type == 0 || start == 0 || count == 0) continue;
        if (type == 0xEE) { is_gpt = 1; continue; }
        if (type == 0x05 || type == 0x0F || type == 0x85) {
            if (try_extended_partitions(drv, start)) return 1;
            continue;
        }
        if (try_mount_volume(drv, start, 1)) return 1;
    }
    /* 3) GPT (also check it even if protective MBR is unusual). */
    if (try_gpt(drv)) return 1;
    (void)is_gpt;
    return 0;
}

int fat_init(void) {
    memset(&g_vol, 0, sizeof(g_vol));
    block_init();
    int mounted = 0;
    for (int drv = 0; drv < BLOCK_MAX_DRIVES && !mounted; drv++) {
        const block_drive_t *d = block_get_drive(drv);
        if (!d || !d->present) continue;
        if (mount_disk(drv)) mounted = 1;
    }
    if (!mounted) {
        kprintf("fat: no FAT volume found\n");
        return FAT_ENOENT;
    }
    const fat_info_t *fi = &g_vol.info;
    kprintf("fat: mounted FAT%d \"%s\" on drive%d%s%u (%u clusters, %u free, %u B/cluster)\n",
            fi->fat_type, fi->label[0] ? fi->label : "NO NAME", fi->drive,
            fi->has_partition ? " part " : " lba ",
            fi->part_lba, fi->cluster_count, fi->free_clusters, fi->cluster_bytes);
    return FAT_OK;
}
