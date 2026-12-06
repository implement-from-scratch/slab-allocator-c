# slab-allocator-c Documentation

This guide builds a slab allocator: object caches in the style of the allocator Solaris and Linux use for kernel objects. It follows [memory-allocator-c](https://github.com/implement-from-scratch/memory-allocator-c), which builds a general-purpose `malloc`. Read the chapters in order; each one explains one part of the code and names the file it lives in.

## Part 1: The Idea

1. [Why Object Caches](./01_why_object_caches.md): what a general allocator costs, and the design that avoids it.
2. [Getting Pages](./02_getting_pages.md): `mmap`, and regions aligned beyond a page (`src/page.c`).

## Part 2: Slabs and Caches

3. [Anatomy of a Slab](./03_anatomy_of_a_slab.md): the header, finding it by masking an address, object slots, the free list (`src/slab.c`).
4. [Allocating and Freeing](./04_allocating_and_freeing.md): full, partial, and empty slabs, and when to give memory back (`src/slab.c`).
5. [Constructed Objects](./05_constructed_objects.md): constructors that run once per object, not once per use (`src/slab.c`).
6. [Slab Coloring](./06_slab_coloring.md): spreading objects across CPU cache sets with leftover bytes (`src/slab.c`).
7. [The Cache of Caches](./07_the_cache_of_caches.md): bootstrapping, `pthread_once`, and destroying caches (`src/slab.c`).

## Part 3: Building on Caches

8. [kmalloc](./08_kmalloc.md): power-of-two size classes, large blocks, and telling them apart on free (`src/kmalloc.c`).
9. [Catching Bugs](./09_catching_bugs.md): double frees, poisoning, and red zones (`src/slab.c`).

## Part 4: Proving It Works

10. [Testing and Next Steps](./10_testing_and_next_steps.md): the tests, and what production allocators add (`tests/`).
