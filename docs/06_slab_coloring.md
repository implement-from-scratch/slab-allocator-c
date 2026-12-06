# Chapter 06: Slab Coloring

Every slab starts at a multiple of 16 KiB, and every slab of a cache lays out its objects the same way. So object 0 of every slab would be at the same offset from a 16 KiB boundary, and so would object 1, and so on. That regularity is bad for the CPU cache, and **coloring** breaks it.

## Why identical offsets hurt

A CPU cache is divided into **sets**, and the set a memory line can live in is chosen from the low bits of its address. A typical 32 KiB, 8-way L1 data cache with 64-byte lines has 64 sets, picked by address bits 6 to 11. Addresses that differ only above bit 11, which includes any two addresses 16 KiB apart, compete for the same set.

If a program walks object 0 of many slabs (for example, the first connection on each of many slabs), all of those objects map to one set. Only 8 of them can be in that set at once, however empty the rest of the cache is. Bonwick saw exactly this in Solaris: busy fields of objects from different slabs fighting over a few cache lines while most lines sat unused.

## Using the leftover bytes

A slab rarely divides evenly into objects. There are bytes left over at the end:

```c
size_t leftover = SLAB_SIZE - c->header_size - c->per_slab * c->stride;
c->color_step = align > SLAB_CACHE_LINE ? align : SLAB_CACHE_LINE;
c->colors = leftover / c->color_step + 1;
```

Instead of always leaving that space at the end, each new slab moves its objects forward by a different amount, a multiple of the cache line size:

```c
s->objects = mem + c->header_size + c->color_next * c->color_step;
c->color_next = (c->color_next + 1) % c->colors;
```

```text
slab A (color 0)  | header | obj 0 | obj 1 | ... |              unused |
slab B (color 1)  | header |  64 B | obj 0 | obj 1 | ... |       unused |
slab C (color 2)  | header |   128 B | obj 0 | obj 1 | ... |     unused |
slab D (color 3)  | header |     192 B | obj 0 | obj 1 | ... |   unused |
slab E (color 0)  | header | obj 0 | obj 1 | ... |              unused |
```

Object 0 of slab B now starts one cache line later than object 0 of slab A, so it maps to a different set. With `n` colors, the same object index is spread over `n` sets instead of one.

## Free, and limited

Coloring uses only bytes that would otherwise be wasted, so it costs no memory. It also preserves alignment, because the step is a multiple of both the cache line and the object alignment.

The benefit depends on the leftover. The demo's `conn` cache has a 256-byte stride and 62 objects per slab, which leaves 192 bytes: four colors. A cache whose objects happen to fill a slab exactly gets one color, meaning no coloring at all. The unit test builds a cache with several colors and checks that each new slab's first object is one cache line further along, wrapping back after the last color.

## Cache-line alignment

`SLAB_HWCACHE_ALIGN` is related but separate. It aligns each object to a cache line (64 bytes), so that no object straddles two lines and two objects used by different threads never share a line, which would make the threads' CPUs pass the line back and forth (**false sharing**). It costs padding: a 200-byte object takes a 256-byte stride. The demo's `conn` cache uses it because each connection has its own lock, and locks on different CPUs should not share a line.
