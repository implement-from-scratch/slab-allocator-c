# Source Code

`main.c` holds `main`; every other file here is linked into the unit tests as well.

| File | What it does |
| :--- | :--- |
| `page.c` | `mmap` regions aligned to a power of two; counts mapped bytes |
| `slab.c` | object caches: slabs, free lists, full/partial/empty lists, constructors, coloring, the cache of caches, debug checks |
| `kmalloc.c` | `kmalloc`/`kfree`/`ksize` on power-of-two caches, large blocks mapped directly |
| `main.c` | `slab_demo`: a workload, statistics, and the debug checks in action |
