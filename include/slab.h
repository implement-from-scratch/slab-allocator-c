#ifndef SLAB_H
#define SLAB_H

#include <stdbool.h>
#include <stddef.h>

/*
 * A slab allocator: object caches in the style of Bonwick's 1994 design,
 * the one Solaris and Linux use for kernel objects.
 *
 * A cache hands out objects of one size. It gets memory in slabs, fixed
 * regions of SLAB_SIZE bytes aligned to SLAB_SIZE, and cuts each slab into
 * objects. Because slabs are aligned to their size, the slab that holds any
 * object is found by clearing the low bits of the object's address.
 */

#define SLAB_SIZE (16 * 1024)
#define SLAB_MAX_OBJECT 2048 /* larger objects would leave too few per slab */
#define SLAB_CACHE_LINE 64

/* Cache flags. */
#define SLAB_HWCACHE_ALIGN 0x1u /* align objects to cache lines */
#define SLAB_POISON 0x2u        /* fill free objects with 0x6b; check on alloc */
#define SLAB_REDZONE 0x4u       /* guard word after each object; check on free */

#define SLAB_POISON_BYTE 0x6b

typedef struct slab_cache slab_cache_t;

/*
 * A constructor runs once on each object when its slab is created, not on
 * every allocation. Objects come out of slab_alloc already constructed, and
 * must be returned to slab_free in their constructed state. The destructor
 * runs when a slab's memory is released.
 */
typedef void (*slab_ctor_fn)(void *obj, void *arg);
typedef void (*slab_dtor_fn)(void *obj, void *arg);

/*
 * Creates a cache of objects of size bytes (1 to SLAB_MAX_OBJECT), aligned
 * to align (a power of two; 0 means pointer alignment). ctor, dtor, and arg
 * may be NULL. A cache with a constructor ignores SLAB_POISON, since
 * poisoning would destroy the constructed state. Returns NULL on bad
 * arguments or when out of memory.
 */
slab_cache_t *slab_cache_create(const char *name,
                                size_t size,
                                size_t align,
                                unsigned flags,
                                slab_ctor_fn ctor,
                                slab_dtor_fn dtor,
                                void *arg);

/* Releases every slab of the cache and the cache itself. Objects still
 * allocated are reported as an error first. */
void slab_cache_destroy(slab_cache_t *cache);

/* Returns a constructed object, or NULL when out of memory. Thread-safe. */
void *slab_alloc(slab_cache_t *cache);

/* Returns an object to its cache. Thread-safe. Detects double frees,
 * pointers that are not the start of an object, objects freed to the wrong
 * cache, and (with SLAB_REDZONE) writes past the end of the object. */
void slab_free(slab_cache_t *cache, void *obj);

/* Releases every empty slab back to the system. Returns how many. Freeing
 * objects never releases slabs by itself: empty slabs stay in the cache,
 * with their objects constructed, until this is called. */
size_t slab_cache_shrink(slab_cache_t *cache);

/* The cache that owns obj, or NULL if obj's slab header is not a slab's.
 * obj must point into memory this allocator mapped. */
slab_cache_t *slab_cache_of(const void *obj);

/* The object size the cache was created with. */
size_t slab_cache_object_size(const slab_cache_t *cache);

typedef struct {
    const char *name;
    size_t object_size; /* as requested */
    size_t stride;      /* bytes between objects, with padding and metadata */
    size_t objects_per_slab;
    size_t colors; /* distinct starting offsets used by slabs */
    size_t slabs_full;
    size_t slabs_partial;
    size_t slabs_empty;
    size_t objects_in_use;
    size_t allocs;
    size_t frees;
    size_t slabs_created;
    size_t slabs_released;
} slab_stats_t;

void slab_cache_stats(slab_cache_t *cache, slab_stats_t *out);

/*
 * Called when the allocator detects misuse: what is a short description
 * ("double free", "write after free", ...). The default handler prints a
 * message to stderr and aborts. A handler that returns makes the faulty
 * call do nothing (for frees) or carry on (for allocations).
 */
typedef void (*slab_error_fn)(const char *cache_name, const char *what, const void *obj);
void slab_set_error_handler(slab_error_fn fn);

#endif /* SLAB_H */
