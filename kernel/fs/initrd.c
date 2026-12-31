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
    char path[FS_PATH_MAX];
    uint8_t *data;
    uint32_t size;
    int used;
    int is_dir;
} ramfs_entry_t;

static ramfs_entry_t ramfs[RAMFS_MAX_FILES];
static char fs_cwd[FS_PATH_MAX] = "/";

#define RAMFS_FILE_MAX (2u * 1024u * 1024u)

/* ---------------- path helpers ---------------- */

static int push_component(char *out, int *olen, const char *comp, int clen, int outsz) {
    if (clen == 0) return 0;
    if (clen == 1 && comp[0] == '.') return 0;
    if (clen == 2 && comp[0] == '.' && comp[1] == '.') {
        while (*olen > 0 && out[*olen - 1] != '/') (*olen)--;
        if (*olen > 0) (*olen)--;
        out[*olen] = 0;
        return 0;
    }
    if (clen > 255) return -1;
    if (*olen + 1 + clen >= outsz) return -1;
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
        if (push_component(out, olen, start, (int)(p - start), outsz)) return -1;
    }
    return 0;
}

int fs_normalize_path(const char *path, const char *cwd, char *out, size_t out_size) {
    if (!path || !out || out_size < 2) return -1;
    if (out_size > (size_t)0x7FFFFFFF) out_size = 0x7FFFFFFF;
    int outsz = (int)out_size;
    int olen = 0;
    out[0] = 0;

    const char *p = path;
    if ((p[0] == 'C' || p[0] == 'c') && p[1] == ':') p += 2;
    else if ((p[0] == 'f' || p[0] == 'F') && p[1] == 'a' && p[2] == 't' && p[3] == ':') p += 4;
    int absolute = (*p == '/' || *p == '\\');
    if (!absolute && cwd && cwd[0]) {
        if (push_path_text(out, &olen, cwd, outsz)) return -1;
    }
    if (push_path_text(out, &olen, p, outsz)) return -1;
    if (olen == 0) {
        out[0] = '/';
        out[1] = 0;
    }
    return 0;
}

const char *fs_get_cwd(void) {
    return fs_cwd[0] ? fs_cwd : "/";
}

int fs_set_cwd(const char *path) {
    if (!path) return -1;
    char norm[FS_PATH_MAX];
    if (fs_normalize_path(path, fs_get_cwd(), norm, sizeof(norm)) != 0)
        return -1;
    if (!fs_is_dir(norm)) return -1;
    strncpy(fs_cwd, norm, sizeof(fs_cwd) - 1);
    fs_cwd[sizeof(fs_cwd) - 1] = 0;
    return 0;
}

static void parent_path(const char *norm, char *parent, size_t psize) {
    const char *slash = strrchr(norm, '/');
    if (!slash || slash == norm) {
        if (psize > 1) { parent[0] = '/'; parent[1] = 0; }
        return;
    }
    size_t n = (size_t)(slash - norm);
    if (n >= psize) n = psize - 1;
    memcpy(parent, norm, n);
    parent[n] = 0;
}

static const char *base_name(const char *norm) {
    const char *slash = strrchr(norm, '/');
    return slash ? slash + 1 : norm;
}

static int path_under_dir(const char *path, const char *dir) {
    if (!path || !dir) return 0;
    if (dir[0] == '/' && dir[1] == 0) return path[0] == '/';
    int len = (int)strlen(dir);
    if (strncmp(path, dir, (size_t)len) != 0) return 0;
    return path[len] == '/' && path[len + 1] != 0;
}

/* ---------------- initrd ---------------- */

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
        const uint8_t *e = (const uint8_t *)(meta + i * 10);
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

static int initrd_canon_path(int idx, char *out, size_t osz) {
    if (idx < 0 || idx >= initrd_nfiles) return -1;
    return fs_normalize_path(initrd_files[idx].name, "/", out, osz);
}

static int initrd_file_at(const char *norm) {
    for (int i = 0; i < initrd_nfiles; i++) {
        char cp[FS_PATH_MAX];
        if (initrd_canon_path(i, cp, sizeof(cp)) != 0) continue;
        if (strcmp(cp, norm) == 0) return i;
    }
    return -1;
}

static int initrd_dir_exists(const char *norm) {
    if (norm[0] == '/' && norm[1] == 0) return 1;
    for (int i = 0; i < initrd_nfiles; i++) {
        char cp[FS_PATH_MAX];
        if (initrd_canon_path(i, cp, sizeof(cp)) != 0) continue;
        if (path_under_dir(cp, norm)) return 1;
    }
    return 0;
}

/* ---------------- ramfs ---------------- */

int ramfs_count(void) {
    int n = 0;
    for (int i = 0; i < RAMFS_MAX_FILES; i++) if (ramfs[i].used) n++;
    return n;
}

static const file_entry_t *ramfs_entry_view(int idx, file_entry_t *tmp) {
    if (idx < 0 || idx >= RAMFS_MAX_FILES || !ramfs[idx].used) return 0;
    strncpy(tmp->name, base_name(ramfs[idx].path), FILE_NAME_LEN - 1);
    tmp->name[FILE_NAME_LEN - 1] = 0;
    tmp->data = ramfs[idx].data;
    tmp->size = ramfs[idx].size;
    return tmp;
}

static file_entry_t ramfs_view;
const file_entry_t *ramfs_get(int idx) {
    return ramfs_entry_view(idx, &ramfs_view);
}

static int ramfs_find_path(const char *norm) {
    for (int i = 0; i < RAMFS_MAX_FILES; i++) {
        if (ramfs[i].used && strcmp(ramfs[i].path, norm) == 0) return i;
    }
    return -1;
}

static int ramfs_alloc_slot(void) {
    for (int i = 0; i < RAMFS_MAX_FILES; i++) {
        if (!ramfs[i].used) return i;
    }
    return -1;
}

static int fat_dir_exists(const char *path) {
    if (!fat_mounted()) return 0;
    fat_dirent_t de;
    return fat_stat(path, &de) == FAT_OK && de.is_dir;
}

static int virt_dir_exists(const char *norm, int include_fat) {
    if (norm[0] == '/' && norm[1] == 0) return 1;
    int idx = ramfs_find_path(norm);
    if (idx >= 0 && ramfs[idx].is_dir) return 1;
    if (initrd_dir_exists(norm)) return 1;
    if (include_fat && fat_dir_exists(norm)) return 1;
    return 0;
}

static int path_exists_any(const char *norm) {
    if (ramfs_find_path(norm) >= 0) return 1;
    if (initrd_file_at(norm) >= 0) return 1;
    if (initrd_dir_exists(norm) && !(norm[0] == '/' && norm[1] == 0)) return 1;
    if (fat_mounted()) {
        fat_dirent_t de;
        if (fat_stat(norm, &de) == FAT_OK) return 1;
    }
    return 0;
}

static int ramfs_ensure_dir(const char *norm) {
    if (norm[0] == '/' && norm[1] == 0) return 0;
    int idx = ramfs_find_path(norm);
    if (idx >= 0) return ramfs[idx].is_dir ? 0 : -1;
    if (initrd_dir_exists(norm)) return 0;
    /* create parent first */
    char parent[FS_PATH_MAX];
    parent_path(norm, parent, sizeof(parent));
    if (strcmp(parent, norm) != 0 && strcmp(parent, "/") != 0) {
        if (ramfs_ensure_dir(parent) != 0) return -1;
    }
    int slot = ramfs_alloc_slot();
    if (slot < 0) return -1;
    memset(&ramfs[slot], 0, sizeof(ramfs[slot]));
    strncpy(ramfs[slot].path, norm, FS_PATH_MAX - 1);
    ramfs[slot].used = 1;
    ramfs[slot].is_dir = 1;
    return 0;
}

static int ramfs_write_norm(const char *norm, const void *data, uint32_t size) {
    if (!norm || !norm[0] || size > RAMFS_FILE_MAX) return -1;
    int slot = ramfs_find_path(norm);
    if (slot >= 0 && ramfs[slot].is_dir) return -1;
    if (slot < 0) {
        char parent[FS_PATH_MAX];
        parent_path(norm, parent, sizeof(parent));
        if (!virt_dir_exists(parent, 1)) return -1;
        slot = ramfs_alloc_slot();
        if (slot < 0) return -2;
        memset(&ramfs[slot], 0, sizeof(ramfs[slot]));
        strncpy(ramfs[slot].path, norm, FS_PATH_MAX - 1);
        ramfs[slot].used = 1;
    }
    uint8_t *copy = (uint8_t *)kmalloc(size ? size : 1);
    if (!copy) return -3;
    if (size) memcpy(copy, data, size);
    if (ramfs[slot].data) kfree(ramfs[slot].data);
    ramfs[slot].data = copy;
    ramfs[slot].size = size;
    ramfs[slot].is_dir = 0;
    return 0;
}

int ramfs_write(const char *name, const void *data, uint32_t size) {
    char norm[FS_PATH_MAX];
    if (!name || fs_normalize_path(name, "/", norm, sizeof(norm)) != 0) return -1;
    return ramfs_write_norm(norm, data, size);
}

int ramfs_remove(const char *name) {
    char norm[FS_PATH_MAX];
    if (!name || fs_normalize_path(name, "/", norm, sizeof(norm)) != 0) return -1;
    int idx = ramfs_find_path(norm);
    if (idx < 0 || ramfs[idx].is_dir) return -1;
    kfree(ramfs[idx].data);
    memset(&ramfs[idx], 0, sizeof(ramfs[idx]));
    return 0;
}

/* ---------------- unified lookup ---------------- */

int fs_is_initrd(const file_entry_t *f) {
    return f >= initrd_files && f < initrd_files + initrd_nfiles;
}

const file_entry_t *fs_find_virtual(const char *name) {
    if (!name) return 0;
    char norm[FS_PATH_MAX];
    if (fs_normalize_path(name, "/", norm, sizeof(norm)) != 0) return 0;
    int idx = ramfs_find_path(norm);
    if (idx >= 0 && !ramfs[idx].is_dir) {
        return ramfs_entry_view(idx, &ramfs_view);
    }
    int ii = initrd_file_at(norm);
    if (ii >= 0) return &initrd_files[ii];
    return 0;
}

/* Static view for files loaded from FAT. */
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
    const char *base = base_name(name);
    strncpy(fat_view.name, base, FILE_NAME_LEN - 1);
    fat_view.name[FILE_NAME_LEN - 1] = 0;
    fat_view.data = fat_view_data;
    fat_view.size = size;
    return &fat_view;
}

const file_entry_t *fs_find(const char *name) {
    const file_entry_t *f = fs_find_virtual(name);
    if (f) return f;
    char norm[FS_PATH_MAX];
    if (!name || fs_normalize_path(name, "/", norm, sizeof(norm)) != 0) return 0;
    return fs_find_fat(norm);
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

int fs_get_info(const char *path, fs_info_t *info) {
    if (!path || !info) return -1;
    memset(info, 0, sizeof(*info));
    char norm[FS_PATH_MAX];
    if (fs_normalize_path(path, "/", norm, sizeof(norm)) != 0) return -1;
    if (norm[0] == '/' && norm[1] == 0) {
        info->exists = 1;
        info->is_dir = 1;
        return 0;
    }
    int idx = ramfs_find_path(norm);
    if (idx >= 0) {
        info->exists = 1;
        info->is_dir = ramfs[idx].is_dir;
        info->size = ramfs[idx].is_dir ? 0 : ramfs[idx].size;
        return 0;
    }
    int ii = initrd_file_at(norm);
    if (ii >= 0) {
        info->exists = 1;
        info->is_dir = 0;
        info->size = initrd_files[ii].size;
        return 0;
    }
    if (initrd_dir_exists(norm)) {
        info->exists = 1;
        info->is_dir = 1;
        return 0;
    }
    if (fat_mounted()) {
        fat_dirent_t de;
        if (fat_stat(norm, &de) == FAT_OK) {
            info->exists = 1;
            info->is_dir = de.is_dir;
            info->size = de.is_dir ? 0 : de.size;
            info->is_fat = 1;
            return 0;
        }
    }
    return -1;
}

int fs_is_dir(const char *path) {
    fs_info_t info;
    return fs_get_info(path, &info) == 0 && info.is_dir;
}

/* ---------------- unified directory listing ---------------- */

static int virt_child_exists(const char *parent, const char *name);
static int virt_child_exists_ramfs_only(const char *name, const char *parent);

static int virt_list_children(const char *parent, fs_dir_cb_t cb, void *ctx, int include_initrd) {
    /* ramfs entries first */
    for (int i = 0; i < RAMFS_MAX_FILES; i++) {
        if (!ramfs[i].used) continue;
        char pp[FS_PATH_MAX];
        parent_path(ramfs[i].path, pp, sizeof(pp));
        if (strcmp(pp, parent) != 0) continue;
        const char *nm = base_name(ramfs[i].path);
        int r = cb(nm, ramfs[i].is_dir ? 0 : ramfs[i].size, ramfs[i].is_dir,
                   FS_SRC_RAMFS, ctx);
        if (r) return r;
    }
    if (!include_initrd) return 0;
    /* initrd files (flat names, possibly nested below a directory) */
    for (int i = 0; i < initrd_nfiles; i++) {
        char cp[FS_PATH_MAX];
        if (initrd_canon_path(i, cp, sizeof(cp)) != 0) continue;
        char pp[FS_PATH_MAX];
        parent_path(cp, pp, sizeof(pp));
        if (strcmp(pp, parent) != 0) continue;
        const char *nm = base_name(cp);
        if (virt_child_exists_ramfs_only(nm, parent)) continue;
        int r = cb(nm, initrd_files[i].size, 0, FS_SRC_INITRD, ctx);
        if (r) return r;
    }
    return 0;
}

static int virt_child_exists_ramfs_only(const char *name, const char *parent) {
    for (int i = 0; i < RAMFS_MAX_FILES; i++) {
        if (!ramfs[i].used) continue;
        char pp[FS_PATH_MAX];
        parent_path(ramfs[i].path, pp, sizeof(pp));
        if (strcmp(pp, parent) != 0) continue;
        if (strcasecmp(base_name(ramfs[i].path), name) == 0) return 1;
    }
    return 0;
}

static int virt_child_exists(const char *parent, const char *name) {
    if (virt_child_exists_ramfs_only(name, parent)) return 1;
    for (int i = 0; i < initrd_nfiles; i++) {
        char cp[FS_PATH_MAX];
        if (initrd_canon_path(i, cp, sizeof(cp)) != 0) continue;
        char pp[FS_PATH_MAX];
        parent_path(cp, pp, sizeof(pp));
        if (strcmp(pp, parent) != 0) continue;
        if (strcasecmp(base_name(cp), name) == 0) return 1;
    }
    return 0;
}

typedef struct {
    fs_dir_cb_t cb;
    void *ctx;
    const char *parent;
} fat_list_ctx_t;

static int fat_list_adapter(const fat_dirent_t *ent, void *vctx) {
    fat_list_ctx_t *fc = (fat_list_ctx_t *)vctx;
    if (virt_child_exists(fc->parent, ent->name)) return 0;
    return fc->cb(ent->name, ent->is_dir ? 0 : ent->size, ent->is_dir,
                  FS_SRC_FAT, fc->ctx);
}

int fs_list_dir(const char *path, fs_dir_cb_t cb, void *ctx) {
    if (!path || !cb) return -1;
    char norm[FS_PATH_MAX];
    if (fs_normalize_path(path, "/", norm, sizeof(norm)) != 0) return -1;
    /* A virtual file shadows anything at the same path. */
    int ridx = ramfs_find_path(norm);
    if (ridx >= 0 && !ramfs[ridx].is_dir) return -1;
    if (initrd_file_at(norm) >= 0) return -1;

    int vdir = 0;
    if (norm[0] == '/' && norm[1] == 0) vdir = 1;
    else if (ridx >= 0 && ramfs[ridx].is_dir) vdir = 1;
    else if (initrd_dir_exists(norm)) vdir = 1;
    /* Also consider an implicit virtual dir when ramfs has children below it. */
    for (int i = 0; i < RAMFS_MAX_FILES && !vdir; i++) {
        if (!ramfs[i].used) continue;
        if (path_under_dir(ramfs[i].path, norm)) vdir = 1;
    }

    int fdir = fat_mounted() && fat_dir_exists(norm);
    if (!vdir && !fdir) return -1;

    if (vdir) {
        int r = virt_list_children(norm, cb, ctx, 1);
        if (r) return r;
    } else {
        /* still list virtual children that were created under a FAT dir */
        int r = virt_list_children(norm, cb, ctx, 0);
        if (r) return r;
    }
    if (fdir) {
        fat_list_ctx_t fc = { cb, ctx, norm };
        int r = fat_list(norm, fat_list_adapter, &fc);
        if (r != FAT_OK) return -1;
    }
    return 0;
}

typedef struct {
    fs_dirent_t *out;
    int max;
    int count;
} readdir_ctx_t;

static int readdir_cb(const char *name, uint32_t size, int is_dir, int source, void *ctx) {
    (void)source;
    readdir_ctx_t *rc = (readdir_ctx_t *)ctx;
    if (rc->count >= rc->max) return 1;
    fs_dirent_t *d = &rc->out[rc->count++];
    memset(d, 0, sizeof(*d));
    strncpy(d->name, name, sizeof(d->name) - 1);
    d->size = size;
    d->is_dir = (uint32_t)(is_dir ? 1 : 0);
    return 0;
}

int fs_readdir(const char *path, fs_dirent_t *out, int max_entries) {
    if (!out || max_entries <= 0) return 0;
    readdir_ctx_t rc = { out, max_entries, 0 };
    if (fs_list_dir(path, readdir_cb, &rc) != 0) return -1;
    return rc.count;
}

/* ---------------- unified file operations ---------------- */

int fs_write_file(const char *path, const void *data, uint32_t size) {
    if (!path) return -1;
    char norm[FS_PATH_MAX];
    if (fs_normalize_path(path, "/", norm, sizeof(norm)) != 0) return -1;
    if (norm[0] == '/' && norm[1] == 0) return -1;
    int idx = ramfs_find_path(norm);
    if (idx >= 0 && ramfs[idx].is_dir) return -1;
    if (idx >= 0) return ramfs_write_norm(norm, data, size);

    char parent[FS_PATH_MAX];
    parent_path(norm, parent, sizeof(parent));
    if (fat_mounted() && fat_dir_exists(parent)) {
        int r = fat_write_file(norm, data, size);
        if (r == FAT_OK) return 0;
        if (!virt_dir_exists(parent, 1)) return -1;
    }
    return ramfs_write_norm(norm, data, size);
}

int fs_mkdir(const char *path) {
    if (!path) return -1;
    char norm[FS_PATH_MAX];
    if (fs_normalize_path(path, "/", norm, sizeof(norm)) != 0) return -1;
    if (norm[0] == '/' && norm[1] == 0) return -1;
    if (path_exists_any(norm)) return -1;

    char parent[FS_PATH_MAX];
    parent_path(norm, parent, sizeof(parent));
    int fat_parent = fat_mounted() && fat_dir_exists(parent);
    if (fat_parent) {
        int r = fat_mkdir(norm);
        if (r != FAT_OK && r != FAT_EEXIST) return -1;
    }
    /* Keep a matching virtual directory so virtual-only children below FAT
     * directories remain visible and navigable. */
    if (ramfs_ensure_dir(norm) != 0) {
        if (!fat_parent) return -1;
    }
    return 0;
}

static int ramfs_dir_is_empty(const char *norm) {
    for (int i = 0; i < RAMFS_MAX_FILES; i++) {
        if (!ramfs[i].used) continue;
        if (path_under_dir(ramfs[i].path, norm)) return 0;
    }
    for (int i = 0; i < initrd_nfiles; i++) {
        char cp[FS_PATH_MAX];
        if (initrd_canon_path(i, cp, sizeof(cp)) != 0) continue;
        if (path_under_dir(cp, norm)) return 0;
    }
    return 1;
}

int fs_rmdir(const char *path) {
    if (!path) return -1;
    char norm[FS_PATH_MAX];
    if (fs_normalize_path(path, "/", norm, sizeof(norm)) != 0) return -1;
    if (norm[0] == '/' && norm[1] == 0) return -1;
    int ridx = ramfs_find_path(norm);
    int vdir = (ridx >= 0 && ramfs[ridx].is_dir) || initrd_dir_exists(norm);
    if (ridx >= 0 && !ramfs[ridx].is_dir) return -1;
    if (vdir && !ramfs_dir_is_empty(norm)) return -1;

    int removed = 0;
    if (fat_mounted()) {
        fat_dirent_t de;
        if (fat_stat(norm, &de) == FAT_OK) {
            if (!de.is_dir) return -1;
            int r = fat_rmdir(norm);
            if (r != FAT_OK) return -1;
            removed = 1;
        }
    }
    if (ridx >= 0 && ramfs[ridx].is_dir) {
        memset(&ramfs[ridx], 0, sizeof(ramfs[ridx]));
        removed = 1;
    }
    return removed ? 0 : -1;
}

int fs_remove(const char *path) {
    if (!path) return -1;
    char norm[FS_PATH_MAX];
    if (fs_normalize_path(path, "/", norm, sizeof(norm)) != 0) return -1;
    if (norm[0] == '/' && norm[1] == 0) return -1;
    int ridx = ramfs_find_path(norm);
    if (ridx >= 0 && ramfs[ridx].is_dir) return -1;
    int removed = 0;
    if (ridx >= 0) {
        kfree(ramfs[ridx].data);
        memset(&ramfs[ridx], 0, sizeof(ramfs[ridx]));
        removed = 1;
    }
    if (fat_mounted()) {
        fat_dirent_t de;
        if (fat_stat(norm, &de) == FAT_OK) {
            if (de.is_dir) return removed ? 0 : -1;
            int r = fat_delete(norm);
            if (r == FAT_OK) removed = 1;
            else if (!removed) return -1;
        }
    }
    return removed ? 0 : -1;
}

int fs_rename(const char *old_path, const char *new_path) {
    if (!old_path || !new_path) return -1;
    char oldn[FS_PATH_MAX], newn[FS_PATH_MAX];
    if (fs_normalize_path(old_path, "/", oldn, sizeof(oldn)) != 0) return -1;
    if (fs_normalize_path(new_path, "/", newn, sizeof(newn)) != 0) return -1;
    if (strcmp(oldn, "/") == 0 || strcmp(newn, "/") == 0) return -1;
    if (path_exists_any(newn)) return -1;

    char newparent[FS_PATH_MAX];
    parent_path(newn, newparent, sizeof(newparent));
    if (!virt_dir_exists(newparent, 1)) return -1;

    int moved = 0;
    int ridx = ramfs_find_path(oldn);
    if (ridx >= 0) {
        if (ramfs_ensure_dir(newparent) != 0) return -1;
        /* Rename the entry and any children if it is a directory. */
        size_t oldlen = strlen(oldn);
        for (int i = 0; i < RAMFS_MAX_FILES; i++) {
            if (!ramfs[i].used) continue;
            if (strcmp(ramfs[i].path, oldn) == 0) {
                memset(ramfs[i].path, 0, sizeof(ramfs[i].path));
                strncpy(ramfs[i].path, newn, FS_PATH_MAX - 1);
            } else if (strncmp(ramfs[i].path, oldn, oldlen) == 0 &&
                       ramfs[i].path[oldlen] == '/') {
                char tmp[FS_PATH_MAX];
                ksnprintf(tmp, sizeof(tmp), "%s%s", newn, ramfs[i].path + oldlen);
                memset(ramfs[i].path, 0, sizeof(ramfs[i].path));
                strncpy(ramfs[i].path, tmp, FS_PATH_MAX - 1);
            }
        }
        moved = 1;
    }
    if (fat_mounted()) {
        fat_dirent_t de;
        if (fat_stat(oldn, &de) == FAT_OK) {
            int r = fat_rename(oldn, newn);
            if (r != FAT_OK) {
                if (!moved) return -1;
            } else moved = 1;
        }
    }
    return moved ? 0 : -1;
}

int fs_list(char *buf, int bufsize) {
    if (!buf || bufsize <= 0) return 0;
    int pos = 0;
    buf[0] = 0;
    for (int i = 0; i < RAMFS_MAX_FILES; i++) {
        if (!ramfs[i].used) continue;
        char pp[FS_PATH_MAX];
        parent_path(ramfs[i].path, pp, sizeof(pp));
        if (strcmp(pp, "/") != 0) continue;
        if (ramfs[i].is_dir)
            pos += ksnprintf(buf + pos, (size_t)(bufsize - pos), "%-20s %6s  [ramfs dir]\n",
                             base_name(ramfs[i].path), "<DIR>");
        else
            pos += ksnprintf(buf + pos, (size_t)(bufsize - pos), "%-20s %6u  [ramfs]\n",
                             base_name(ramfs[i].path), ramfs[i].size);
        if (pos >= bufsize - 1) return pos;
    }
    for (int i = 0; i < initrd_nfiles; i++) {
        char cp[FS_PATH_MAX];
        if (initrd_canon_path(i, cp, sizeof(cp)) != 0) continue;
        char pp[FS_PATH_MAX];
        parent_path(cp, pp, sizeof(pp));
        if (strcmp(pp, "/") != 0) continue;
        if (virt_child_exists_ramfs_only(base_name(cp), "/")) continue;
        pos += ksnprintf(buf + pos, (size_t)(bufsize - pos), "%-20s %6u\n",
                         base_name(cp), initrd_files[i].size);
        if (pos >= bufsize - 1) return pos;
    }
    return pos;
}
