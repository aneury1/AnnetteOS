#pragma once
#include <stddef.h>
#include <stdint.h>

#define INITRD_MAX_FILES 64
#define RAMFS_MAX_FILES  32
#define FILE_NAME_LEN    32

typedef struct {
    char name[FILE_NAME_LEN];
    const uint8_t *data;
    uint32_t size;
} file_entry_t;

/* Read-only initrd embedded into the kernel image. */
void initrd_init(void);
int initrd_count(void);
const file_entry_t *initrd_get(int idx);

/* Tiny writable in-memory filesystem (editor, sysfs-like notes). */
int ramfs_count(void);
const file_entry_t *ramfs_get(int idx);
int ramfs_write(const char *name, const void *data, uint32_t size);
int ramfs_remove(const char *name);

/* Search ramfs first, then initrd.  fs_find_virtual() only looks at the
 * embedded/ramfs files; fs_find()/fs_stat()/fs_read() also fall back to a
 * mounted FAT volume. */
const file_entry_t *fs_find_virtual(const char *name);
const file_entry_t *fs_find(const char *name);
int fs_is_initrd(const file_entry_t *f);
int fs_stat(const char *name, uint32_t *size);
int fs_read(const char *name, void *buf, uint32_t cap, uint32_t *out_size);
int fs_list(char *buf, int bufsize); /* newline separated list */

/* Load and execute an initrd program (flat i386 binary at 8 MiB). */
#define PROGRAM_LOAD_ADDR 0x00800000u
#define PROGRAM_MAX_SIZE  (2u * 1024u * 1024u)
typedef void (*prog_out_fn)(void *ctx, char c);
int program_run(const char *name, const char *args, prog_out_fn out, void *ctx, int *exit_code);

/* Hooks implemented by GUI (weak defaults in syscall.c) so userland
 * programs can read keys while a GUI is running. */
int program_input_pump(int *key);   /* returns 1 if key produced */
void program_gui_tick(void);
