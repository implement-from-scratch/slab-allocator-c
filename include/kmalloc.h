#ifndef KMALLOC_H
#define KMALLOC_H

#include <stddef.h>

/*
 * General-purpose allocation on top of the slab caches, like the kernel's
 * kmalloc. Sizes up to KMALLOC_MAX are rounded up to a power of two and
 * served by one cache per size (kmalloc-8, kmalloc-16, ... kmalloc-2048).
 * Larger sizes get their own pages. Memory is aligned to 16 bytes (8 for
 * requests of 8 bytes or less). Thread-safe.
 */

#define KMALLOC_MIN 8
#define KMALLOC_MAX 2048

void *kmalloc(size_t size);

/* Frees memory from kmalloc. NULL is ignored. */
void kfree(void *ptr);

/* How many bytes the block can really hold (at least what was asked). */
size_t ksize(const void *ptr);

/* Releases the empty slabs of every size class. Returns how many. */
size_t kmalloc_shrink(void);

#endif /* KMALLOC_H */
