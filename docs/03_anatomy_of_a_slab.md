# Chapter 03: Anatomy of a Slab

A slab is one region of `SLAB_SIZE` bytes (16 KiB), aligned to 16 KiB, holding a header and then objects of one size. This chapter takes it apart: the header, how an object finds its header, the layout of one object slot, and the free list.

## The header lives in the slab

```c
typedef struct slab {
    uint32_t magic; /* first, at offset 0: kfree reads it to recognize slabs */
    uint32_t inuse; /* objects handed out */
    slab_cache_t *cache;
    struct slab *prev; /* neighbors in the cache's full, partial, or empty list */
    struct slab *next;
    void *free;    /* first free object; each free object links to the next */
    char *objects; /* first object */
    uint64_t used[BITMAP_WORDS]; /* bit i set: object i is allocated */
} slab_t;
```

```text
slab start = an address ending in 14 zero bits (16 KiB = 2^14)
+------------------+-------+-------+-------+-----+---------+--------+
| slab_t (304 B)   | color | obj 0 | obj 1 | ... | obj n-1 | unused |
+------------------+-------+-------+-------+-----+---------+--------+
^                          ^
slab_of(any object)        s->objects
```

Bonwick calls this an **on-slab** header: the bookkeeping shares the slab's memory, so a slab needs no separate allocation for its own metadata.

## From an object to its slab

```c
static slab_t *slab_of(const void *obj)
{
    return (slab_t *)((uintptr_t)obj & ~(uintptr_t)(SLAB_SIZE - 1));
}
```

Because the slab starts at a multiple of 16 KiB, and every object lies inside its first 16 KiB, clearing the low 14 bits of an object's address gives the slab's start, which is where the header is. One AND instruction replaces the per-object header a general allocator needs.

This is the reason chapter 2 goes to the trouble of aligned mappings, and the reason every slab has the same size. Real kernels solve the same problem differently. Linux keeps a `struct page` for every physical page, and its slab allocators record in it which slab a page belongs to. That allows slabs of different sizes, at the cost of a table covering all of memory. A fixed, aligned slab size is the simplest version of the idea.

`SLAB_SIZE` limits object size. A slab should hold enough objects that the header and the leftover bytes are a small share of it, so `SLAB_MAX_OBJECT` is 2048 bytes: at least seven objects per slab. Bigger allocations go around the slab layer entirely (chapter 8).

## One object slot

The distance from one object to the next is the **stride**. It holds the object and, depending on the cache, some metadata:

```text
| object (size, rounded to 8) | red zone (8) | free link (8) | pad to align |
                               SLAB_REDZONE   ctor or POISON
```

`cache_init` computes it:

```c
size_t off = round_up(size, sizeof(void *));
if (flags & SLAB_REDZONE) {
    c->redzone_offset = off;
    off += REDZONE_SIZE;
}
if (ctor || (flags & SLAB_POISON)) {
    c->freeptr_offset = off;
    off += sizeof(void *);
}
c->stride = round_up(off, align);
c->header_size = round_up(sizeof(slab_t), align);
c->per_slab = (SLAB_SIZE - c->header_size) / c->stride;
```

A plain cache of 100-byte objects has a stride of 104: the object, rounded to a multiple of 8 so that the next one is aligned, and nothing else. Compare that with a general allocator's 8 or 16 bytes of header per block.

## The free list lives in the free objects

A free object holds no data, so its own memory can store the bookkeeping. Each free object holds a pointer to the next free object, and the slab header points to the first:

```text
s->free --> [obj 2] --> [obj 5] --> [obj 6] --> NULL
             link        link        link
```

Allocating takes the first object off the list; freeing pushes an object onto the front. Both are a couple of pointer moves.

```c
static void **free_link(const slab_cache_t *c, void *obj)
{
    return (void **)((char *)obj + c->freeptr_offset);
}
```

For a plain cache, `freeptr_offset` is 0: the link overwrites the first eight bytes of a free object, which is harmless because nobody owns it. Chapter 5 shows why caches with constructors move the link out of the object.

When a slab is created, `grow` threads every object onto the list, back to front, so that the list starts at object 0 and allocations walk forward through memory:

```c
void *next = NULL;
for (size_t i = c->per_slab; i-- > 0;) {
    char *obj = s->objects + i * c->stride;
    ...
    *free_link(c, obj) = next;
    next = obj;
}
s->free = next;
```

## The allocation bitmap

The free list says which objects are free, but answering "is this object free?" from it means walking it. The `used` bitmap answers that in one step: bit `i` is set while object `i` is allocated. `slab_free` checks it to catch a double free before it corrupts the free list (chapter 9). It costs 256 bytes per slab, enough for the largest possible object count (2048 objects of 8 bytes).
