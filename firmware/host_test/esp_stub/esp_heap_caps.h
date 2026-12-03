#pragma once
#include <stdlib.h>
#define MALLOC_CAP_INTERNAL 1
#define MALLOC_CAP_8BIT 2
static inline void *heap_caps_malloc(size_t n, int cap) { (void)cap; return malloc(n); }
#define MALLOC_CAP_SPIRAM 0x0008
void *heap_caps_calloc(size_t n, size_t d, unsigned caps);
unsigned long heap_caps_get_free_size(unsigned caps);
unsigned long heap_caps_get_total_size(unsigned caps);
