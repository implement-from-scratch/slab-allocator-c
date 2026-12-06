# Chapter 01: Why Object Caches

A general-purpose allocator such as `malloc` must serve any size, in any order. [memory-allocator-c](https://github.com/implement-from-scratch/memory-allocator-c) builds one: a block header in front of every allocation, free lists, splitting, coalescing. That design pays for its generality on every call.

Many programs, and operating system kernels above all, do not need that generality most of the time. A kernel allocates the same few kinds of object again and again: process descriptors, open-file structures, network buffers, directory entries. Each kind has one size, and objects of that kind are created and destroyed at a very high rate.

In 1994, Jeff Bonwick described the allocator Solaris uses for this, the **slab allocator**, in *The Slab Allocator: An Object-Caching Kernel Memory Allocator*. Linux adopted the design (its SLAB, and later SLUB, allocators), and it is still how kernels allocate their objects. This guide builds one in user space.

## Three costs of a general allocator

**Space per object.** A general allocator needs to know each block's size when it is freed, so it keeps a header (often 8 or 16 bytes) in front of each block and rounds sizes up. For a 32-byte object that can be a third extra. A cache that holds only one size needs no per-object size at all: the size is a property of the cache.

**Fragmentation.** Objects of mixed sizes and lifetimes interleave in memory. Freeing them leaves holes of awkward sizes that later requests may not fit. When every object in a region has the same size, any free slot fits any request.

**Initialization.** This is Bonwick's main point. Many objects need setup before use: a lock to initialize, a list head to link to itself, a buffer to zero. With `malloc`, the program sets the object up after every allocation and tears it down before every free. Yet an object that is freed and then allocated again is usually put back into exactly the same state. A cache can keep freed objects **constructed**, so the setup runs once per object, not once per use (chapter 5).

## The design in one picture

```text
slab_cache_t "conn"  (object 248 B, stride 256 B, 62 per slab)
+----------+
| full     | ---> [slab] <-> [slab]          every object allocated
| partial  | ---> [slab]                     some allocated: used first
| empty    | ---> [slab]                     none allocated: kept or released
+----------+

one slab: 16 KiB, aligned to 16 KiB
+--------+-------+-------+-------+-----+--------+--------+
| header | color | obj 0 | obj 1 | ... | obj 61 | unused |
+--------+-------+-------+-------+-----+--------+--------+
```

- A **cache** hands out objects of one size and type.
- It gets memory in **slabs**: fixed regions that it cuts into equal objects.
- Slabs are aligned to their own size, so the slab that holds any object is found by clearing the low bits of the object's address. That is how `slab_free` finds the header without a per-object header.
- Each slab sits on one of three lists, according to how many of its objects are in use.

## The interface

```c example
slab_cache_t *cache = slab_cache_create("conn", sizeof(conn_t), 0, SLAB_HWCACHE_ALIGN,
                                        conn_ctor, conn_dtor, NULL);
conn_t *c = slab_alloc(cache);   /* already constructed */
...
slab_free(cache, c);              /* return it in its constructed state */
slab_cache_destroy(cache);
```

This is the shape of the Solaris and Linux interfaces (`kmem_cache_create`, `kmem_cache_alloc`, `kmem_cache_free`). On top of it, chapter 8 builds `kmalloc`, a `malloc`-style interface made of one cache per power-of-two size.

## How the code is laid out

```text
+----------------+     +-------------------+     +----------------+
| main.c         | --> | kmalloc.c         | --> | slab.c         |
| demo, timings  |     | size classes,     |     | caches, slabs, |
+----------------+     | large blocks      |     | debug checks   |
                       +-------------------+     +----------------+
                                |                        |
                                v                        v
                              +----------------------------+
                              | page.c   mmap, aligned     |
                              +----------------------------+
```

| File | Responsibility | Chapter |
| :--- | :--- | :--- |
| `src/page.c` | aligned regions from `mmap` | 2 |
| `src/slab.c` | slabs, caches, constructors, coloring, debug checks | 3 to 7, 9 |
| `src/kmalloc.c` | size classes and large blocks | 8 |
| `src/main.c` | the `slab_demo` program | 10 |

## Try it

```bash
make build
./slab_demo            # a workload on malloc and on a cache, then statistics
./slab_demo -b u       # a use after free, caught by poisoning
./slab_demo -b o       # a buffer overflow, caught by a red zone
./slab_demo -b d       # a double free, caught by the allocation bitmap
```

The allocator does not replace `malloc`; it sits beside it. Programs call it explicitly, as kernel code calls `kmem_cache_alloc`.
