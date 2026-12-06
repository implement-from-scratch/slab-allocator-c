# Chapter 10: Testing and Next Steps

```bash
make test                 # every tests/test_*.c
make test-one T=slab      # one of them
make integration-test     # slab_demo, end to end
make sanitize             # all of it under AddressSanitizer and UBSan
make valgrind             # all of it under valgrind
```

## Unit tests

Each `tests/test_*.c` is a standalone program linked against everything in `src/` except `main.c`. They use `CHECK` from `tests/check.h`, which, unlike `assert`, still runs its expression when `NDEBUG` is defined.

| Test | What it pins down |
| :--- | :--- |
| `test_page.c` | regions aligned to 4 KiB up to 1 MiB, fully writable, sizes rounded to pages, the mapped-bytes counter |
| `test_slab.c` | bad `create` arguments; slabs moving between full, partial, and empty; a freed object reused before a new slab is made; empty slabs kept until `shrink`; cache-line alignment; each new slab one color further on, wrapping; constructors once per object and destructors on release; constructed state surviving a free; poisoning, red zones, double frees, interior pointers, wrong-cache frees, and leaks reported; every byte returned on destroy; eight threads sharing one cache |
| `test_kmalloc.c` | the size class for each request size, 16-byte alignment, large blocks returned at once, and 5,000 live blocks of random sizes each filled with its own pattern, checked after half are freed |

The last test catches any bug that hands the same memory to two owners: if two blocks overlapped, writing one pattern would damage the other.

The tests replace the default error handler with one that records the error, so a test can check that, say, a double free is reported and that the cache's counts did not change.

## The integration test

`tests/integration.sh` runs `slab_demo` and checks its output: every object returned, slabs created once and reused across rounds, all 323 given back by `shrink`, the `kmalloc` classes, and only the cache of caches (16 KiB) still mapped at the end. Then it runs each bug demo and checks that the right check fired. It also prints the workload's output, timings included, into the CI log.

The timings are not checked, because they depend on the machine. On the CI runner, one run gave:

```text
workload: 20000 objects, 3 rounds
  malloc + constructor:     4.19 ms
  slab cache:               5.58 ms
cache conn: object 248 B, stride 256 B, 62 per slab, 4 colors
  slabs: 0 full, 0 partial, 323 empty (323 created, 0 released)
```

The cache is close to `malloc` but does not beat it, and the reasons are instructive. glibc's `malloc` keeps a small per-thread cache of free blocks (the tcache), so its common case takes no lock at all, while every `slab_alloc` and `slab_free` here locks and unlocks a mutex. And this demo's constructor is cheap (one mutex initialization and a 200-byte `memset`), so skipping it saves little. Objects with expensive setup, and allocators without a lock on the fast path, are where object caching pays off, which is what the next section is about. Compare on your own machine with `./slab_demo -n 100000 -r 20`.

## What real allocators add

This allocator is the core of Bonwick's design. Production allocators build on the same core.

**Per-CPU caches.** Every allocation here takes the cache's mutex. On a machine with many CPUs allocating from one cache, they queue on that lock. Bonwick's 2001 follow-up paper (with Jonathan Adams) added **magazines**: each CPU keeps a small stack of free objects and allocates from it without any lock, going to the shared cache only when its stack is empty or full. Linux's SLUB keeps a per-CPU slab instead. Either way, the common case touches no shared state.

**Slabs of other sizes.** One fixed slab size limits objects to 2 KiB. Linux finds an object's slab through `struct page`, so slabs can be several pages and objects much larger.

**Freeing to the right memory node.** On machines where some memory is closer to some CPUs (NUMA), allocators keep separate lists per node, so a CPU gets memory near it.

**A reaper driven by memory pressure.** `slab_cache_shrink` is called by hand here. In a kernel, the page allocator calls the equivalent when it runs low, across every cache.

**Hardened free lists.** An attacker who can overwrite a free object's link can make the allocator return memory of their choice. Linux can store links XORed with a secret and the link's address (`CONFIG_SLAB_FREELIST_HARDENED`), so a forged link decodes to garbage.

Each of these is a self-contained change to `slab.c`, and the tests here are a good harness for trying them.

## Reading

- Jeff Bonwick, *The Slab Allocator: An Object-Caching Kernel Memory Allocator*, USENIX Summer 1994.
- Jeff Bonwick and Jonathan Adams, *Magazines and Vmem: Extending the Slab Allocator to Many CPUs and Arbitrary Resources*, USENIX 2001.
- The Linux kernel's `mm/slub.c`.
