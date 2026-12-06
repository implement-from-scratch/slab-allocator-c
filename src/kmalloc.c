#include "kmalloc.h"

#include "page.h"
#include "slab.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define NCLASSES 9 /* 8, 16, 32, ..., 2048 */

/*
 * A large block is a run of pages aligned to SLAB_SIZE, with a header in
 * front of the caller's memory. Masking the caller's pointer finds the
 * header exactly as it finds a slab header, and the magic number at offset
 * 0 tells the two apart.
 *
 *   base (aligned to SLAB_SIZE)
 *   | large_t ... (LARGE_HEADER bytes) | caller's memory ...        |
 */
#define LARGE_MAGIC 0x1a26e000u
#define LARGE_HEADER 64

typedef struct {
    uint32_t magic;
    size_t mapped; /* bytes passed to page_alloc */
} large_t;

static slab_cache_t *g_classes[NCLASSES];
static pthread_once_t g_once = PTHREAD_ONCE_INIT;

static void init_classes(void)
{
    for (int i = 0; i < NCLASSES; i++) {
        size_t size = (size_t)KMALLOC_MIN << i;
        char name[32];
        snprintf(name, sizeof(name), "kmalloc-%zu", size);
        /* Power-of-two strides keep every object aligned to 16 bytes, the
         * alignment malloc promises, once the slab layout starts at 16. */
        g_classes[i] = slab_cache_create(name, size, size < 16 ? size : 16, 0, NULL, NULL, NULL);
    }
}

/* The smallest class that fits size: 0 for 1..8, 1 for 9..16, ... */
static int class_of(size_t size)
{
    int i = 0;
    size_t class_size = KMALLOC_MIN;
    while (class_size < size) {
        class_size <<= 1;
        i++;
    }
    return i;
}

void *kmalloc(size_t size)
{
    pthread_once(&g_once, init_classes);
    if (size <= KMALLOC_MAX) {
        slab_cache_t *c = g_classes[class_of(size)];
        return c ? slab_alloc(c) : NULL;
    }
    if (size > SIZE_MAX - LARGE_HEADER - SLAB_SIZE) {
        return NULL;
    }
    size_t total = size + LARGE_HEADER;
    char *base = page_alloc(total, SLAB_SIZE);
    if (base == NULL) {
        return NULL;
    }
    large_t *h = (large_t *)base;
    h->magic = LARGE_MAGIC;
    h->mapped = total;
    return base + LARGE_HEADER;
}

static large_t *large_of(const void *ptr)
{
    large_t *h = (large_t *)((uintptr_t)ptr & ~(uintptr_t)(SLAB_SIZE - 1));
    if (h->magic == LARGE_MAGIC && (const char *)ptr == (const char *)h + LARGE_HEADER) {
        return h;
    }
    return NULL;
}

void kfree(void *ptr)
{
    if (ptr == NULL) {
        return;
    }
    large_t *h = large_of(ptr);
    if (h) {
        h->magic = 0;
        page_free(h, h->mapped);
        return;
    }
    slab_cache_t *c = slab_cache_of(ptr);
    if (c == NULL) {
        fprintf(stderr, "kfree: %p was not returned by kmalloc\n", ptr);
        abort();
    }
    slab_free(c, ptr);
}

size_t ksize(const void *ptr)
{
    const large_t *h = large_of(ptr);
    if (h) {
        size_t page = page_size();
        return ((h->mapped + page - 1) & ~(page - 1)) - LARGE_HEADER;
    }
    const slab_cache_t *c = slab_cache_of(ptr);
    return c ? slab_cache_object_size(c) : 0;
}

size_t kmalloc_shrink(void)
{
    pthread_once(&g_once, init_classes);
    size_t n = 0;
    for (int i = 0; i < NCLASSES; i++) {
        if (g_classes[i]) {
            n += slab_cache_shrink(g_classes[i]);
        }
    }
    return n;
}
