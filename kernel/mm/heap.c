#include "mm.h"
#include "kernel.h"
#include "io.h"
#include "string.h"

typedef struct block {
    uint32_t size;       /* payload bytes */
    struct block *next;
    uint32_t free;
} block_t;

static block_t *heap_head;
static uint32_t heap_begin, heap_limit;

extern char _kernel_end[];

void heap_init(uint32_t max_end) {
    uint32_t start = ALIGN_UP((uint32_t)(uintptr_t)_kernel_end, 16);
    uint32_t end = max_end;
    if (end > 0x007F0000u) end = 0x007F0000u; /* keep room for programs at 8 MiB */
    if (end < start + 512u * 1024u) end = start + 4u * 1024u * 1024u;
    heap_begin = start;
    heap_limit = end;
    heap_head = (block_t *)(uintptr_t)start;
    heap_head->size = end - start - sizeof(block_t);
    heap_head->next = 0;
    heap_head->free = 1;
}

void *kmalloc(size_t size) {
    if (!heap_head) return 0;
    if (size == 0) size = 1;
    size = ALIGN_UP(size, 16);
    for (block_t *b = heap_head; b; b = b->next) {
        if (!b->free || b->size < size) continue;
        if (b->size >= size + sizeof(block_t) + 32) {
            block_t *nb = (block_t *)((uint8_t *)b + sizeof(block_t) + size);
            nb->size = b->size - size - sizeof(block_t);
            nb->free = 1;
            nb->next = b->next;
            b->next = nb;
            b->size = size;
        }
        b->free = 0;
        return (uint8_t *)b + sizeof(block_t);
    }
    return 0;
}

void *kzalloc(size_t size) {
    void *p = kmalloc(size);
    if (p) memset(p, 0, size);
    return p;
}

void kfree(void *ptr) {
    if (!ptr) return;
    block_t *b = (block_t *)((uint8_t *)ptr - sizeof(block_t));
    b->free = 1;
    for (block_t *p = heap_head; p;) {
        if (p->free && p->next && p->next->free) {
            p->size += p->next->size + sizeof(block_t);
            p->next = p->next->next;
        } else {
            p = p->next;
        }
    }
}

void *krealloc(void *ptr, size_t size) {
    if (!ptr) return kmalloc(size);
    if (size == 0) { kfree(ptr); return 0; }
    block_t *b = (block_t *)((uint8_t *)ptr - sizeof(block_t));
    if (b->size >= size) return ptr;
    void *np = kmalloc(size);
    if (!np) return 0;
    memcpy(np, ptr, b->size);
    kfree(ptr);
    return np;
}

void heap_stats(uint32_t *total, uint32_t *used, uint32_t *free_bytes) {
    uint32_t t = 0, u = 0, f = 0;
    for (block_t *b = heap_head; b; b = b->next) {
        t += b->size;
        if (b->free) f += b->size;
        else u += b->size;
    }
    if (total) *total = t;
    if (used) *used = u;
    if (free_bytes) *free_bytes = f;
}
