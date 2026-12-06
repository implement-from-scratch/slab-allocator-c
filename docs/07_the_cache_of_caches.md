# Chapter 07: The Cache of Caches

`slab_cache_create` returns a pointer to a `slab_cache_t`. Where does that struct live? It is an object of one fixed size, created and destroyed like any other object, so the natural answer is a slab cache. But a cache cannot come from a cache that does not exist yet.

## Bootstrapping

Bonwick's allocator solves this with one cache created by hand: the cache whose objects are caches. Here it is a static struct, initialized the first time any cache is created:

```c
static slab_cache_t g_cache_cache;
static pthread_once_t g_boot_once = PTHREAD_ONCE_INIT;
static bool g_boot_ok;

static void boot(void)
{
    g_boot_ok =
        cache_init(&g_cache_cache, "slab_cache", sizeof(slab_cache_t), 0, 0, NULL, NULL, NULL);
}
```

`cache_init` only computes the layout and initializes the lock; it allocates nothing. So the static struct becomes a working cache without needing any allocator. Every other cache is then an object in it:

```c
slab_cache_t *slab_cache_create(...)
{
    pthread_once(&g_boot_once, boot);
    if (!g_boot_ok) {
        return NULL;
    }
    slab_cache_t *c = slab_alloc(&g_cache_cache);
    if (c == NULL) {
        return NULL;
    }
    if (!cache_init(c, name, size, align, flags, ctor, dtor, arg)) {
        slab_free(&g_cache_cache, c);
        return NULL;
    }
    return c;
}
```

And `slab_cache_destroy` ends with `slab_free(&g_cache_cache, c)`.

```text
g_cache_cache (static)
   |
   +-- slab --> [ cache "conn" | cache "kmalloc-8" | cache "kmalloc-16" | ... ]
                      |                |
                      +-- slabs of conn_t
                                       +-- slabs of 8-byte blocks
```

The integration test can see this. After the demo destroys its cache and shrinks every `kmalloc` cache, 16 KiB stays mapped: the one slab of the cache of caches, still holding the nine `kmalloc` caches.

## Initializing once, safely

`pthread_once` guarantees that `boot` runs exactly once, even if several threads create their first caches at the same moment, and that every caller sees its effects afterwards. A plain `if (!booted)` check would let two threads both run `boot`, or let one thread use the cache while another is still setting it up.

`kmalloc` uses the same pattern to create its size-class caches on first use (chapter 8).

## Destroying a cache

```c
pthread_mutex_lock(&c->lock);
if (c->in_use > 0) {
    report(c, "cache destroyed with objects in use", NULL);
}
...release every slab on every list...
pthread_mutex_unlock(&c->lock);
pthread_mutex_destroy(&c->lock);
slab_free(&g_cache_cache, c);
```

Destroying a cache that still has objects allocated is a leak, or worse, the program still uses them. It is reported (chapter 9), and then every slab is released anyway, since the cache is going away. The destructor runs only on free objects; objects still allocated might be in any state.

The caller must make sure no other thread is using a cache while it is destroyed. No lock can protect a cache from use after its own destruction.
