# Chapter 04: Allocating and Freeing

A cache owns many slabs. Which slab should the next allocation come from, and what happens to a slab whose objects are all freed? The answers are three lists and two rules.

## Three lists

```c
slab_list_t full;    /* every object allocated */
slab_list_t partial; /* some allocated: allocations come from here first */
slab_list_t empty;   /* none allocated: kept for reuse, or released */
```

A slab's list follows from its `inuse` count alone:

```c
static slab_list_t *list_for(slab_cache_t *c, size_t inuse)
{
    if (inuse == 0) {
        return &c->empty;
    }
    if (inuse == c->per_slab) {
        return &c->full;
    }
    return &c->partial;
}
```

After every allocation or free, `relist` compares the list the slab was on with the one its new count calls for, and moves it if they differ. The lists are doubly linked, so removing a slab from the middle of a list is constant time.

## Allocating

```c
slab_t *s = c->partial.head ? c->partial.head : c->empty.head;
if (s == NULL) {
    s = grow(c);
    ...
}
slab_list_t *from = list_for(c, s->inuse);
char *obj = s->free;
s->free = *free_link(c, obj);
size_t i = index_of(c, s, obj);
s->used[i / 64] |= (uint64_t)1 << (i % 64);
s->inuse++;
relist(c, s, from);
```

**Rule one: partial slabs first.** If allocations were spread across empty slabs, many slabs would end up partly used, and none could be released. Filling the slabs that are already in use concentrates live objects, which leaves empty slabs empty. This is the slab allocator's main defense against fragmentation.

There is no search anywhere in this path. A general allocator may walk a free list looking for a block that fits; here any free object fits, so the first one on the first partial slab is the answer.

## Freeing

```c
*free_link(c, p) = s->free;
s->free = p;
s->used[i / 64] &= ~((uint64_t)1 << (i % 64));
slab_list_t *from = list_for(c, s->inuse);
s->inuse--;
relist(c, s, from);
```

The object goes to the front of its slab's free list. The most recently freed object is therefore the next one handed out, and it is likely still in the CPU cache.

**Rule two: freeing never gives memory back.** A slab whose last object is freed moves to the empty list and stays there, its objects still constructed (chapter 5), until `slab_cache_shrink` releases it.

This rule came from a measurement. An earlier version of this allocator kept at most one empty slab and unmapped any others the moment they emptied. The demo allocates 20,000 objects, frees them all, and repeats. Under that policy, each round unmapped about 320 slabs and mapped them again in the next round, running every constructor again. The cache came out four times slower than plain `malloc`:

```text
workload: 20000 objects, 3 rounds
  malloc + constructor:     5.12 ms
  slab cache:              19.64 ms
cache conn: object 248 B, stride 256 B, 62 per slab, 4 colors
  slabs: 0 full, 0 partial, 1 empty (967 created, 966 released)
```

967 slabs created for a workload that never needs more than 323 at once. The `mmap` and `munmap` calls and the repeated construction cost far more than the allocations they served.

Bonwick's allocator never had this problem, because it keeps empty slabs until the system runs short of memory. Then the kernel's page allocator calls a **reaper**, which takes empty slabs back from every cache. A burst of allocations followed by a burst of frees leaves the memory ready for the next burst. Here `slab_cache_shrink` is the reaper, called when the program chooses; the demo calls it after its workload and gets all 323 slabs back.

The cost of this rule is memory: a cache holds its peak number of slabs until it is shrunk. That is the usual trade in allocators between speed and returning memory. Linux's SLUB takes a middle path: it keeps a minimum number of partly used or empty slabs per memory node (`min_partial`) and frees empty slabs beyond that.

## Releasing a slab

```c
static void release(slab_cache_t *c, slab_t *s)
{
    list_remove(list_for(c, s->inuse), s);
    if (c->dtor) {
        /* destructor on every free object */
    }
    s->magic = 0;
    page_free(s, SLAB_SIZE);
    c->released++;
}
```

Clearing `magic` before unmapping is defensive: if the same address range is mapped again later for something else, a stale pointer into it will not find a valid slab header.

## Statistics

`slab_cache_stats` reports the counts that show how the cache behaves: slabs on each list, objects in use, allocations and frees, slabs created and released. The demo prints them; with the current rule, slabs are created once and reused in every later round.

## Locking

Every cache has one mutex, taken by `slab_alloc`, `slab_free`, `slab_cache_shrink`, and `slab_cache_stats`. That makes caches safe to share between threads, at the cost of every thread taking the same lock for every allocation. Chapter 10 describes how real allocators avoid that contention.
