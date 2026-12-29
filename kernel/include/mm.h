#pragma once
#include <stddef.h>
#include <stdint.h>

void heap_init(uint32_t max_end);
void *kmalloc(size_t size);
void *kzalloc(size_t size);
void *krealloc(void *ptr, size_t size);
void kfree(void *ptr);
void heap_stats(uint32_t *total, uint32_t *used, uint32_t *free_bytes);
