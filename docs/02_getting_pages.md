# Chapter 02: Getting Pages

Every allocator gets its memory from the operating system somehow. Here that is the job of `src/page.c`, and it is the only file that does it. A kernel's slab allocator gets pages from the kernel's page allocator; a user-space program asks with `mmap`.

```c
void *page_alloc(size_t size, size_t align);
...
void page_free(void *ptr, size_t size);
...
size_t page_mapped_bytes(void);
```

## mmap

```c
char *raw = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
```

An anonymous, private mapping is fresh memory not backed by any file. The kernel hands out whole pages (usually 4096 bytes), filled with zeros. It does not even back them with physical memory until they are first touched.

`mmap` and `munmap` are system calls, which cost far more than an ordinary function call. That is fine here, because the slab layer calls them once per slab, not once per object: a 16 KiB slab of 64-byte objects is one `mmap` for about 250 allocations.

## Alignment beyond a page

Chapter 3 relies on every slab starting at a multiple of `SLAB_SIZE` (16 KiB). `mmap` only promises page alignment, so `page_alloc` maps more than it needs and trims:

```text
raw                start              start + size        raw + len
|-- head (unmap) --|====== kept ======|---- tail (unmap) ----|
```

```c
size_t len = size + align - page_size();
char *raw = mmap(NULL, len, ...);
uintptr_t start = ((uintptr_t)raw + align - 1) & ~(uintptr_t)(align - 1);
size_t head = start - (uintptr_t)raw;
size_t tail = len - head - size;
if (head > 0) {
    munmap(raw, head);
}
if (tail > 0) {
    munmap((char *)start + size, tail);
}
```

Why `align - page_size()` extra and not `align`? `raw` is already page-aligned, so the distance to the next multiple of `align` is at most `align - page_size()`. Mapping that much extra always leaves room for `size` bytes after the aligned start.

`munmap` may unmap part of a mapping, so the head and tail go back to the system at once, and only the aligned region stays mapped.

Rounding up to a multiple of a power of two is the expression `(x + align - 1) & ~(align - 1)`. Adding `align - 1` pushes any value that is not already a multiple past the next one, and the mask clears the low bits to land on it. The same expression appears throughout the allocator.

## Counting

`page_mapped_bytes` returns the total currently mapped. It uses a C11 atomic counter, because several threads may map slabs at once. The tests use it to prove that destroying a cache gives back every byte, and the demo prints it at the end.

## Page size

`page_size` asks `sysconf(_SC_PAGESIZE)`. It is 4096 on most x86-64 and ARM Linux systems, but 16 KiB and 64 KiB pages exist, so nothing in the allocator assumes 4096.
