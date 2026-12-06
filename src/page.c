#include "page.h"

#include <stdatomic.h>
#include <stdint.h>
#include <sys/mman.h>
#include <unistd.h>

static atomic_size_t g_mapped;

size_t page_size(void)
{
    long n = sysconf(_SC_PAGESIZE);
    return n > 0 ? (size_t)n : 4096;
}

static size_t round_to_pages(size_t size)
{
    size_t page = page_size();
    return (size + page - 1) & ~(page - 1);
}

void *page_alloc(size_t size, size_t align)
{
    size = round_to_pages(size);
    if (align < page_size()) {
        align = page_size();
    }
    /*
     * mmap only promises page alignment. To get a region aligned to a larger
     * power of two, map align bytes more than needed, then unmap the parts
     * before the first aligned address and after the end:
     *
     *   raw                start              start + size        raw + len
     *   |-- head (unmap) --|====== kept ======|---- tail (unmap) ----|
     */
    size_t len = size + align - page_size();
    char *raw = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (raw == MAP_FAILED) {
        return NULL;
    }
    uintptr_t start = ((uintptr_t)raw + align - 1) & ~(uintptr_t)(align - 1);
    size_t head = start - (uintptr_t)raw;
    size_t tail = len - head - size;
    if (head > 0) {
        munmap(raw, head);
    }
    if (tail > 0) {
        munmap((char *)start + size, tail);
    }
    atomic_fetch_add(&g_mapped, size);
    return (void *)start;
}

void page_free(void *ptr, size_t size)
{
    size = round_to_pages(size);
    munmap(ptr, size);
    atomic_fetch_sub(&g_mapped, size);
}

size_t page_mapped_bytes(void)
{
    return atomic_load(&g_mapped);
}
