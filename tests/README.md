# Tests

- `test_*.c`: unit tests. Each file is a standalone program linked against
  everything in `src/` except `main.c`. They use `CHECK` from `check.h`, which
  evaluates its condition even when `NDEBUG` is set.
  - `test_page.c`: aligned mappings and the mapped-bytes counter.
  - `test_slab.c`: slab lists, reuse, shrinking, alignment, coloring,
    constructors and destructors, poisoning, red zones, bad frees, leaks, and
    eight threads sharing a cache. A recording error handler replaces the
    default one, which aborts.
  - `test_kmalloc.c`: size classes, alignment, large blocks, and thousands of
    live blocks checked for overlap.
- `integration.sh`: runs `slab_demo`, checks its statistics and that each bug
  demonstration is caught. It takes the program path and, optionally, a
  command to run it under (for example valgrind, which `make valgrind`
  passes).

```bash
make test                 # all unit tests
make test-one T=slab      # only tests/test_slab.c
make integration-test     # tests/integration.sh
```
