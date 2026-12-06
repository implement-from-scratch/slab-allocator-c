#ifndef PAGE_H
#define PAGE_H

#include <stddef.h>

/*
 * The page source: the only code that asks the operating system for memory.
 * Everything above it (slabs, kmalloc) carves these regions into objects.
 */

/* The system page size (usually 4096). */
size_t page_size(void);

/* Maps size bytes (rounded up to whole pages) whose address is a multiple of
 * align, a power of two. Returns NULL if the system refuses. */
void *page_alloc(size_t size, size_t align);

/* Unmaps a region returned by page_alloc, given the same size. */
void page_free(void *ptr, size_t size);

/* Bytes currently mapped through page_alloc. */
size_t page_mapped_bytes(void);

#endif /* PAGE_H */
