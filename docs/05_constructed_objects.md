# Chapter 05: Constructed Objects

This chapter is the idea that gives the slab allocator its full name, an *object-caching* allocator: keep freed objects initialized, so that setup runs once per object instead of once per use.

## The cost it removes

The demo's object is a connection with a lock and a buffer:

```c
typedef struct {
    pthread_mutex_t lock;
    size_t len;
    char buf[200];
} conn_t;
```

With `malloc`, every use pays for setup and teardown:

```c
conn_t *c = malloc(sizeof(conn_t));
pthread_mutex_init(&c->lock, NULL);
memset(c->buf, 0, sizeof(c->buf));
... use it ...
pthread_mutex_destroy(&c->lock);
free(c);
```

But a freed connection, at the moment it is freed, is already in nearly the state a new one needs: its lock is initialized and unlocked. Destroying that state on free and rebuilding it on the next allocation is wasted work. In a kernel, where such setup can include initializing several locks, condition variables, and list heads, Bonwick measured it as a large share of allocation cost.

## The contract

A cache can be given a constructor and a destructor:

```c
slab_cache_t *cache =
    slab_cache_create("conn", sizeof(conn_t), 0, SLAB_HWCACHE_ALIGN, conn_ctor, conn_dtor, NULL);
```

- The **constructor** runs on every object when its slab is created, in `grow`.
- `slab_alloc` returns objects that are already constructed.
- The caller must return objects to `slab_free` in their constructed state: lock unlocked, fields reset to whatever the constructor guarantees.
- The **destructor** runs when the slab's memory is released, in `release`, on each free object.

```c
conn_t *c = slab_alloc(cache);  /* lock initialized, buffer zeroed */
... use it ...
c->len = 0;                      /* restore what the constructor set up */
slab_free(cache, c);
```

An object might be allocated and freed thousands of times between one constructor call and one destructor call. The unit test makes 1000 allocate-free cycles and checks that the constructor ran exactly once per object in the slab.

## The free link must move

Chapter 3 put a free object's free-list link in its first eight bytes. For a constructed object that would be a bug: the first bytes of `conn_t` are its mutex, and writing a pointer over them would destroy the very state the cache is preserving.

So when a cache has a constructor, the link moves past the end of the object:

```c
if (ctor || (flags & SLAB_POISON)) {
    c->freeptr_offset = off;   /* after the object (and red zone) */
    off += sizeof(void *);
}
```

```text
plain cache:         | object, link in first 8 bytes while free |
constructor cache:   | object, untouched while free | link (8) |
```

That costs eight bytes per object, and only in caches that need it. Linux's SLUB allocator makes the same decision for the same reason. For `conn_t` (248 bytes on x86-64 Linux) the extra word fits in the padding to the 64-byte alignment anyway: 248 + 8 = 256.

The unit test writes into an object, frees it, allocates it again, and checks that both the constructed field and the written data survived.

## Rules for constructors

- A constructor runs while the cache's lock is held, during `slab_alloc`. It must not allocate from the same cache.
- It must not fail. The interface has no way to report a failed construction. Solaris's `kmem_cache_create` lets constructors fail; Linux's does not.
- A constructor cannot rely on anything about the object's previous contents. Fresh slab memory is zeroed by `mmap`, but a cache must not depend on that.

## Poisoning conflicts with construction

Chapter 9's `SLAB_POISON` fills free objects with a pattern to catch use after free. That would overwrite the constructed state, so `cache_init` turns poisoning off for caches with a constructor:

```c
if (ctor) {
    flags &= ~SLAB_POISON; /* poison would overwrite the constructed state */
}
```

Linux makes the same trade.
