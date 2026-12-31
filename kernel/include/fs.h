#pragma once
#include <stddef.h>
#include <stdint.h>

#define INITRD_MAX_FILES 64
#define RAMFS_MAX_FILES  64
#define FILE_NAME_LEN    32
#define FS_PATH_MAX      160

typedef struct {
    char name[FILE_NAME_LEN];
    const uint8_t *data;
    uint32_t size;
} file_entry_t;

typedef struct {
    uint32_t size;
    int exists;
    int is_dir;
    int is_fat;
} fs_info_t;

typedef struct {
    char name[FILE_NAME_LEN];
    uint32_t size;
    uint32_t is_dir;
} fs_dirent_t;

/* Directory entry source tags passed to fs_list_dir callbacks. */
#define FS_SRC_RAMFS  1
#define FS_SRC_INITRD 2
#define FS_SRC_FAT    3

typedef int (*fs_dir_cb_t)(const char *name, uint32_t size, int is_dir,
                           int source, void *ctx);

/* Read-only initrd embedded into the kernel image. */
void initrd_init(void);
int initrd_count(void);
const file_entry_t *initrd_get(int idx);

/* Writable in-memory filesystem with hierarchical directories. */
int ramfs_count(void);
const file_entry_t *ramfs_get(int idx);
int ramfs_write(const char *name, const void *data, uint32_t size);
int ramfs_remove(const char *name);

/* Unified path / VFS helpers.  Paths are normalized like POSIX paths with
 * '/', '.' and '..'; relative paths use cwd (or "/" when cwd is NULL). */
int fs_normalize_path(const char *path, const char *cwd, char *out, size_t out_size);
int fs_set_cwd(const char *path);
const char *fs_get_cwd(void);
int fs_get_info(const char *path, fs_info_t *info);
int fs_is_dir(const char *path);
int fs_list_dir(const char *path, fs_dir_cb_t cb, void *ctx);
int fs_readdir(const char *path, fs_dirent_t *out, int max_entries);

int fs_write_file(const char *path, const void *data, uint32_t size);
int fs_mkdir(const char *path);
int fs_rmdir(const char *path);
int fs_remove(const char *path);
int fs_rename(const char *old_path, const char *new_path);

/* Search ramfs first, then initrd.  fs_find_virtual() only looks at the
 * embedded/ramfs files; fs_find()/fs_stat()/fs_read() also fall back to a
 * mounted FAT volume. */
const file_entry_t *fs_find_virtual(const char *name);
const file_entry_t *fs_find(const char *name);
int fs_is_initrd(const file_entry_t *f);
int fs_stat(const char *name, uint32_t *size);
int fs_read(const char *name, void *buf, uint32_t cap, uint32_t *out_size);
int fs_list(char *buf, int bufsize); /* newline separated list */

/* Load and execute an initrd/ramfs/FAT program.  Supports both flat i386
 * binaries and ELF32 executables loaded at PROGRAM_LOAD_ADDR. */
#define PROGRAM_LOAD_ADDR 0x00800000u
#define PROGRAM_MAX_SIZE  (4u * 1024u * 1024u)
typedef void (*prog_out_fn)(void *ctx, char c);
int program_run(const char *name, const char *args, prog_out_fn out, void *ctx, int *exit_code);

/* Hooks implemented by GUI (weak defaults in syscall.c) so userland
 * programs can read keys while a GUI is running. */
int program_input_pump(int *key);   /* returns 1 if key produced */
void program_gui_tick(void);
