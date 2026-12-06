# Slab Allocator in C

A slab allocator built from scratch: object caches in the style of Bonwick's design, the allocator Solaris and Linux use for kernel objects. It has slabs found by address masking, full, partial, and empty slab lists, constructors that run once per object, slab coloring, a cache of caches, `kmalloc` size classes, and debug checks for double frees, use after free, and overflows. It follows [memory-allocator-c](https://github.com/implement-from-scratch/memory-allocator-c). It is an educational implementation, not meant for production use.

## Architecture Overview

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

- **`src/page.c`**: the only code that asks the system for memory: `mmap` regions aligned to any power of two, by mapping extra and trimming.
- **`src/slab.c`**: caches and slabs. A slab is 16 KiB aligned to 16 KiB, so an object's slab header is found by clearing the low bits of its address. Free objects form a list through their own memory. Slabs move between full, partial, and empty lists; empty slabs are kept until the cache is shrunk.
- **`src/kmalloc.c`**: `kmalloc`/`kfree` on nine power-of-two caches (8 to 2048 bytes), with larger blocks mapped directly.
- **`src/main.c`**: `slab_demo`, a workload on `malloc` and on a cache, statistics, and demonstrations of the debug checks.

## Memory Layout

A cache owns slabs on three lists. Each slab holds its own header, then a color offset, then equal object slots:

```text
slab_cache_t "conn"                 one slab: 16 KiB, aligned to 16 KiB
+-----------+                       +-------------------------------+ 0x...0000
| full    --+--> [slab] <-> [slab]  | slab_t (304 B)                |
| partial --+--> [slab]             |   magic, inuse, cache         |
| empty   --+--> [slab]             |   prev, next   (list links)   |
| stride    |                       |   free -------------------+   |
| per_slab  |                       |   objects ---------+      |   |
| colors    |                       |   used[32] bitmap  |      |   |
| ctor/dtor |                       +--------------------|------|---+
| lock      |                       | color (0..n x 64 B)|      |   |
+-----------+                       +--------------------v------|---+
                                    | obj 0 (allocated)         |   |
                                    +---------------------------v---+
                                    | obj 1 (free) link -----+      |
                                    +------------------------|------+
                                    | obj 2 (allocated)      |      |
                                    +------------------------v------+
                                    | obj 3 (free) link --> NULL    |
                                    | ...                           |
                                    | unused leftover               |
                                    +-------------------------------+ 0x...4000
```

One object slot, depending on the cache's options:

```text
| object (size, rounded to 8) | red zone (8, SLAB_REDZONE) | free link (8, ctor or SLAB_POISON) | pad |
```

A plain cache stores the free link in the first bytes of each free object and needs no space beyond the object itself. A large `kmalloc` block is pages aligned to 16 KiB with a 64-byte header holding its own magic number, so `kfree` can tell the two apart by masking the pointer.

## How it Works

1. **Create**: `slab_cache_create` computes the slot layout, objects per slab, and colors, and allocates the cache struct from the cache of caches.
2. **Allocate**: take the first free object of a partial slab, else an empty one, else map a new slab, construct all its objects, and thread them onto its free list.
3. **Free**: mask the pointer to find the slab header, validate it (magic, cache, object boundary, bitmap), check the red zone, poison if asked, push the object onto the free list, and move the slab between lists.
4. **Shrink**: release every empty slab, running destructors.
5. **kmalloc**: round the size up to a power of two and allocate from that class's cache; map large blocks directly.

## Building and Testing

Linux (also builds on other POSIX systems with `mmap` and pthreads). Requires a C11 compiler and `make`.

```bash
make build                     # ./slab_demo
./slab_demo                    # workload, statistics
./slab_demo -b u               # use after free, caught by poisoning (also -b o, -b d)
make test                      # unit tests (pages, caches, kmalloc)
make test-one T=slab           # one unit test
make integration-test          # slab_demo end to end
make check                     # format-check, cppcheck, unit and integration tests
make sanitize                  # everything under ASan and UBSan
make valgrind                  # everything under valgrind
make docker-check              # check and sanitize inside the Dockerfile's image
```

Formatting uses clang-format 18.1.8 (`pipx install clang-format==18.1.8`), the version CI pins.

## Documentation

The guide in [docs/](docs/README.md) explains the code chapter by chapter:

1. [Why Object Caches](docs/01_why_object_caches.md)
2. [Getting Pages](docs/02_getting_pages.md)
3. [Anatomy of a Slab](docs/03_anatomy_of_a_slab.md)
4. [Allocating and Freeing](docs/04_allocating_and_freeing.md)
5. [Constructed Objects](docs/05_constructed_objects.md)
6. [Slab Coloring](docs/06_slab_coloring.md)
7. [The Cache of Caches](docs/07_the_cache_of_caches.md)
8. [kmalloc](docs/08_kmalloc.md)
9. [Catching Bugs](docs/09_catching_bugs.md)
10. [Testing and Next Steps](docs/10_testing_and_next_steps.md)

## Limitations

Objects up to 2 KiB per cache. One mutex per cache, no per-CPU caches. Empty slabs are released only by `slab_cache_shrink`. It sits beside the system `malloc` rather than replacing it.

## License

MIT. See [LICENSE](LICENSE).
