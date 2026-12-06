# Chapter 08: kmalloc

Object caches suit code that knows its object types. Plenty of code just needs "some bytes": a string, a buffer whose size is known only at run time. Kernels answer that with `kmalloc`, built from slab caches, and `src/kmalloc.c` does the same.

```c
void *kmalloc(size_t size);
...
void kfree(void *ptr);
...
size_t ksize(const void *ptr);
...
size_t kmalloc_shrink(void);
```

## Size classes

`kmalloc` keeps nine caches, one per power of two from 8 to 2048 bytes, created on first use:

```c
for (int i = 0; i < NCLASSES; i++) {
    size_t size = (size_t)KMALLOC_MIN << i;
    char name[32];
    snprintf(name, sizeof(name), "kmalloc-%zu", size);
    /* Power-of-two strides keep every object aligned to 16 bytes, the
     * alignment malloc promises, once the slab layout starts at 16. */
    g_classes[i] = slab_cache_create(name, size, size < 16 ? size : 16, 0, NULL, NULL, NULL);
}
```

A request is rounded up to the next class: 1 to 8 bytes come from `kmalloc-8`, 9 to 16 from `kmalloc-16`, 100 from `kmalloc-128`. `ksize` reports what the caller really got, and the caller may use all of it.

| Request | Class | Wasted |
| :--- | :--- | :--- |
| 1 B | 8 B | 7 B |
| 98 B | 128 B | 30 B |
| 513 B | 1024 B | 511 B |
| 2048 B | 2048 B | 0 B |

Rounding up wastes up to just under half of each block. This is **internal fragmentation**: wasted space inside allocated blocks, as opposed to the unusable gaps between blocks that chapter 4's partial-first rule fights. Powers of two keep the class count small and the class lookup trivial. Linux adds 96- and 192-byte classes because those sizes are common, which cuts the worst-case waste for them. Adding more classes is a matter of filling a table.

## Alignment

`malloc` promises memory aligned for any type: 16 bytes on x86-64. `kmalloc` makes the same promise for requests over 8 bytes by asking for 16-byte alignment. That is enough because the class sizes are powers of two: with a 16-byte aligned start, a stride of 16, 32, 64, and so on keeps every object aligned. Objects of 8 bytes or less cannot hold anything that needs more than 8-byte alignment, so `kmalloc-8` uses 8.

## Large blocks

A request over 2048 bytes skips the caches. It gets its own pages, with a small header in front:

```text
base (aligned to SLAB_SIZE)
| large_t ... (64 bytes) | caller's memory ...                    |
                         ^ kmalloc returns this
```

```c
size_t total = size + LARGE_HEADER;
char *base = page_alloc(total, SLAB_SIZE);
...
large_t *h = (large_t *)base;
h->magic = LARGE_MAGIC;
h->mapped = total;
return base + LARGE_HEADER;
```

The 64-byte header keeps the caller's memory aligned to 64, and the mapping is aligned to `SLAB_SIZE` for the next step.

## kfree: telling slabs from large blocks

`kfree` is given only a pointer. It has to find out where the pointer came from:

```c
large_t *h = large_of(ptr);
if (h) {
    h->magic = 0;
    page_free(h, h->mapped);
    return;
}
slab_cache_t *c = slab_cache_of(ptr);
...
slab_free(c, ptr);
```

Both kinds of memory start at a `SLAB_SIZE` boundary with a 32-bit magic number at offset 0: `SLAB_MAGIC` in a slab header, `LARGE_MAGIC` in a large block header. Masking the pointer and reading that word tells them apart. `large_of` also checks that the pointer is exactly the start of the caller's memory, so a pointer into the middle of a large block is not mistaken for one.

This works for pointers that came from `kmalloc`. Given a pointer from anywhere else (the stack, `malloc`), the masked address may not be mapped at all, and reading it crashes. That is the same contract as `free`: passing it a pointer it did not hand out is undefined behavior.

## Returning memory

Large blocks are unmapped as soon as they are freed. Slabs follow chapter 4's rule (keep one empty slab per cache), and `kmalloc_shrink` releases the remaining empty slabs of every class. The unit test checks that freeing a 100,000-byte block returns `page_mapped_bytes` to exactly its earlier value.
