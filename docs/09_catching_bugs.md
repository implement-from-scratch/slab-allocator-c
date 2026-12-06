# Chapter 09: Catching Bugs

Memory bugs are hard to find because the damage shows up far from the cause. A double free corrupts a free list, and the crash comes later in an unrelated allocation. A write through a stale pointer damages whatever object reused the memory. Allocators are in a good position to catch these at the moment they happen, and kernel slab allocators have debug modes that do. This one has three checks.

```bash
./slab_demo -b u   # detected: write after free in cache 'poisoned' at 0x...
./slab_demo -b o   # detected: buffer overflow (red zone overwritten) in cache 'guarded' at 0x...
./slab_demo -b d   # detected: double free in cache 'plain' at 0x...
```

## Reporting

```c
typedef void (*slab_error_fn)(const char *cache_name, const char *what, const void *obj);
void slab_set_error_handler(slab_error_fn fn);
```

The default handler prints the problem and calls `abort`, which stops the program at the point of detection, with a core dump or debugger stop right there. The tests install a handler that records the error instead, so they can check that each bug is caught and that the allocator carries on safely.

## Bad frees, from the bitmap and the header

`slab_free` checks a pointer before it touches anything:

```c
if (s->magic != SLAB_MAGIC) {
    error = "invalid free (not a slab object)";
} else if (s->cache != c) {
    error = "free to the wrong cache";
} else if (p < s->objects || (size_t)(p - s->objects) % c->stride != 0 ||
           index_of(c, s, p) >= c->per_slab) {
    error = "invalid free (not the start of an object)";
} else if (!is_used(s, index_of(c, s, p))) {
    error = "double free";
}
```

- **Wrong cache:** the slab header records its cache, so freeing a `conn_t` to the `widget` cache is caught.
- **Not an object start:** a pointer into the middle of an object, or into the slab header, is not a multiple of the stride past `objects`.
- **Double free:** the object's bit in the allocation bitmap is already clear.

Without these checks, a double free would push the same object onto the free list twice, and two later allocations would return the same memory to two owners. These checks are always on: they cost a few comparisons per free and no memory beyond the bitmap.

## Poisoning: use after free

With `SLAB_POISON`, every free object is filled with the byte `0x6b`: when its slab is created, and again each time it is freed. When the object is allocated again, `check_poison` verifies that every byte is still `0x6b`:

```c
for (size_t i = 0; i < c->size; i++) {
    if (obj[i] != SLAB_POISON_BYTE) {
        report(c, "write after free", obj);
        return;
    }
}
```

Any changed byte means someone wrote to the object while it was free, through a pointer they should have stopped using. The poison has a second effect: a program that reads a freed object gets `0x6b6b6b6b...`, which is obviously wrong in a debugger and, as a pointer, points nowhere valid, so a stale pointer dereference crashes quickly instead of silently reading old data. Linux uses the same byte value, so a kernel developer knows it on sight.

Poisoning is detection after the fact: the write is found at the next allocation of that object, not when it happens. And it costs a full pass over the object on every allocation and every free, which is why it is a debug option.

## Red zones: overflows

With `SLAB_REDZONE`, eight guard bytes of `0xbb` follow each object:

```text
| object (24 B) | bb bb bb bb bb bb bb bb | ...
                ^ red zone
```

`slab_free` checks them. A write past the end of the object, an off-by-one in a loop or a `strcpy` of a string one byte too long, changes the guard bytes, and the free reports it:

```c
if (zone[i] != REDZONE_BYTE) {
    report(c, "buffer overflow (red zone overwritten)", obj);
    memset(p + c->redzone_offset, REDZONE_BYTE, REDZONE_SIZE);
    break;
}
```

The zone is repaired after the report, so a handler that returns (as the tests' does) does not see the same overflow reported again. A red zone catches overflows of up to eight bytes and only at free time. A large overflow skips over it into the next object; catching those needs a guard page or a tool such as AddressSanitizer.

## Why AddressSanitizer does not replace this

AddressSanitizer tracks memory from `malloc` and the stack. It sees this allocator's slabs as one large region from `mmap`, all of it valid, so it cannot see the boundaries between objects. That is why the tests run under ASan and valgrind (to check the allocator's own code) and also test the allocator's checks directly (to check the programs that use it). Real kernels have the same split: KASAN understands the slab allocator only because the allocator tells it where objects begin and end.
