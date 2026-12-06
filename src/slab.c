#include "slab.h"

#include "page.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SLAB_MAGIC 0x51ab51abu
#define REDZONE_SIZE 8
#define REDZONE_BYTE 0xbb
/* The smallest stride is one pointer, so a slab never holds more objects
 * than this; the allocation bitmap is sized for it. */
#define MAX_OBJECTS (SLAB_SIZE / sizeof(void *))
#define BITMAP_WORDS (MAX_OBJECTS / 64)

/*
 * The slab header sits at the start of the slab's own memory, followed by
 * the objects:
 *
 *   slab start (aligned to SLAB_SIZE)
 *   | slab_t | color | obj 0 | obj 1 | ... | obj n-1 | unused |
 */
typedef struct slab {
    uint32_t magic; /* first, at offset 0: kfree reads it to recognize slabs */
    uint32_t inuse; /* objects handed out */
    slab_cache_t *cache;
    struct slab *prev; /* neighbors in the cache's full, partial, or empty list */
    struct slab *next;
    void *free;                  /* first free object; each free object links to the next */
    char *objects;               /* first object */
    uint64_t used[BITMAP_WORDS]; /* bit i set: object i is allocated */
} slab_t;

typedef struct {
    slab_t *head;
    size_t count;
} slab_list_t;

struct slab_cache {
    char name[32];
    size_t size;           /* object size as requested */
    size_t align;          /* object alignment */
    size_t stride;         /* distance between objects */
    size_t redzone_offset; /* where the guard bytes start (SLAB_REDZONE) */
    size_t freeptr_offset; /* where a free object keeps its free-list link */
    size_t header_size;    /* sizeof(slab_t), rounded up to align */
    size_t per_slab;       /* objects per slab */
    size_t colors;         /* how many different first-object offsets fit */
    size_t color_step;     /* bytes between two colors */
    size_t color_next;     /* the color the next new slab gets */
    unsigned flags;
    slab_ctor_fn ctor;
    slab_dtor_fn dtor;
    void *arg;
    pthread_mutex_t lock;
    slab_list_t full;    /* every object allocated */
    slab_list_t partial; /* some allocated: allocations come from here first */
    slab_list_t empty;   /* none allocated: kept for reuse, or released */
    size_t in_use;
    size_t allocs;
    size_t frees;
    size_t created;
    size_t released;
};

/* ---- errors ---------------------------------------------------------- */

static void default_error(const char *cache_name, const char *what, const void *obj)
{
    fprintf(stderr, "slab: %s in cache '%s' at %p\n", what, cache_name, obj);
    abort();
}

static slab_error_fn g_error = default_error;

void slab_set_error_handler(slab_error_fn fn)
{
    g_error = fn ? fn : default_error;
}

static void report(const slab_cache_t *c, const char *what, const void *obj)
{
    g_error(c->name, what, obj);
}

/* ---- small helpers ---------------------------------------------------- */

static size_t round_up(size_t n, size_t align)
{
    return (n + align - 1) & ~(align - 1);
}

/* Slabs are aligned to SLAB_SIZE, so clearing the low bits of any address
 * inside a slab gives the slab's start, where its header is. */
static slab_t *slab_of(const void *obj)
{
    return (slab_t *)((uintptr_t)obj & ~(uintptr_t)(SLAB_SIZE - 1));
}

static void **free_link(const slab_cache_t *c, void *obj)
{
    return (void **)((char *)obj + c->freeptr_offset);
}

static size_t index_of(const slab_cache_t *c, const slab_t *s, const void *obj)
{
    return (size_t)((const char *)obj - s->objects) / c->stride;
}

static bool is_used(const slab_t *s, size_t i)
{
    return (s->used[i / 64] >> (i % 64)) & 1u;
}

static void list_push(slab_list_t *list, slab_t *s)
{
    s->prev = NULL;
    s->next = list->head;
    if (list->head) {
        list->head->prev = s;
    }
    list->head = s;
    list->count++;
}

static void list_remove(slab_list_t *list, slab_t *s)
{
    if (s->prev) {
        s->prev->next = s->next;
    } else {
        list->head = s->next;
    }
    if (s->next) {
        s->next->prev = s->prev;
    }
    list->count--;
}

/* Which list a slab with this many objects in use belongs on. */
static slab_list_t *list_for(slab_cache_t *c, size_t inuse)
{
    if (inuse == 0) {
        return &c->empty;
    }
    if (inuse == c->per_slab) {
        return &c->full;
    }
    return &c->partial;
}

/* Moves s to the list that matches its current inuse count. */
static void relist(slab_cache_t *c, slab_t *s, slab_list_t *from)
{
    slab_list_t *to = list_for(c, s->inuse);
    if (to != from) {
        list_remove(from, s);
        list_push(to, s);
    }
}

/* ---- slabs ------------------------------------------------------------ */

/* Gets a new slab from the page source and builds its free list. Called
 * with the cache locked. */
static slab_t *grow(slab_cache_t *c)
{
    char *mem = page_alloc(SLAB_SIZE, SLAB_SIZE);
    if (mem == NULL) {
        return NULL;
    }
    slab_t *s = (slab_t *)mem;
    memset(s, 0, sizeof(*s));
    s->magic = SLAB_MAGIC;
    s->cache = c;

    /* Coloring: each new slab starts its objects at a different offset, so
     * that object i of different slabs falls on different cache lines. */
    s->objects = mem + c->header_size + c->color_next * c->color_step;
    c->color_next = (c->color_next + 1) % c->colors;

    /* Build the free list back to front, so it starts at object 0. */
    void *next = NULL;
    for (size_t i = c->per_slab; i-- > 0;) {
        char *obj = s->objects + i * c->stride;
        if (c->flags & SLAB_REDZONE) {
            memset(obj + c->redzone_offset, REDZONE_BYTE, REDZONE_SIZE);
        }
        if (c->flags & SLAB_POISON) {
            memset(obj, SLAB_POISON_BYTE, c->size);
        }
        if (c->ctor) {
            c->ctor(obj, c->arg);
        }
        *free_link(c, obj) = next;
        next = obj;
    }
    s->free = next;
    list_push(&c->empty, s);
    c->created++;
    return s;
}

/* Returns a slab's memory to the system. The destructor runs on every free
 * object; objects still in use (a leak, already reported) are not touched.
 * Called with the cache locked. */
static void release(slab_cache_t *c, slab_t *s)
{
    list_remove(list_for(c, s->inuse), s);
    if (c->dtor) {
        for (size_t i = 0; i < c->per_slab; i++) {
            if (!is_used(s, i)) {
                c->dtor(s->objects + i * c->stride, c->arg);
            }
        }
    }
    s->magic = 0;
    page_free(s, SLAB_SIZE);
    c->released++;
}

/* ---- caches ----------------------------------------------------------- */

static bool cache_init(slab_cache_t *c,
                       const char *name,
                       size_t size,
                       size_t align,
                       unsigned flags,
                       slab_ctor_fn ctor,
                       slab_dtor_fn dtor,
                       void *arg)
{
    if (size == 0 || size > SLAB_MAX_OBJECT) {
        return false;
    }
    if (align == 0) {
        align = sizeof(void *);
    }
    if ((align & (align - 1)) != 0 || align > SLAB_MAX_OBJECT) {
        return false;
    }
    if (align < sizeof(void *)) {
        align = sizeof(void *); /* the free-list link must be aligned */
    }
    if ((flags & SLAB_HWCACHE_ALIGN) && align < SLAB_CACHE_LINE) {
        align = SLAB_CACHE_LINE;
    }
    if (ctor) {
        flags &= ~SLAB_POISON; /* poison would overwrite the constructed state */
    }

    memset(c, 0, sizeof(*c));
    snprintf(c->name, sizeof(c->name), "%s", name ? name : "unnamed");
    c->size = size;
    c->align = align;
    c->flags = flags;
    c->ctor = ctor;
    c->dtor = dtor;
    c->arg = arg;

    /*
     * Lay out one object slot:
     *
     *   | object (size, rounded to 8) | red zone (8) | free link (8) | pad |
     *
     * The red zone exists only with SLAB_REDZONE. The free link lives
     * outside the object only when the object's contents must survive while
     * it is free: a constructed object, or a poisoned one. Otherwise a free
     * object stores the link in its own first bytes, at no cost.
     */
    size_t off = round_up(size, sizeof(void *));
    if (flags & SLAB_REDZONE) {
        c->redzone_offset = off;
        off += REDZONE_SIZE;
    }
    if (ctor || (flags & SLAB_POISON)) {
        c->freeptr_offset = off;
        off += sizeof(void *);
    }
    c->stride = round_up(off, align);
    c->header_size = round_up(sizeof(slab_t), align);
    c->per_slab = (SLAB_SIZE - c->header_size) / c->stride;

    /* The bytes left over at the end of a slab decide how many colors fit.
     * Every color is a multiple of the alignment, so objects stay aligned. */
    size_t leftover = SLAB_SIZE - c->header_size - c->per_slab * c->stride;
    c->color_step = align > SLAB_CACHE_LINE ? align : SLAB_CACHE_LINE;
    c->colors = leftover / c->color_step + 1;

    return pthread_mutex_init(&c->lock, NULL) == 0;
}

/*
 * The caches themselves are objects of one size, so they come from a
 * cache too: the cache of caches. It cannot be created with
 * slab_cache_create (that would need itself), so it is a static struct set
 * up once, the first time any cache is created.
 */
static slab_cache_t g_cache_cache;
static pthread_once_t g_boot_once = PTHREAD_ONCE_INIT;
static bool g_boot_ok;

static void boot(void)
{
    g_boot_ok =
        cache_init(&g_cache_cache, "slab_cache", sizeof(slab_cache_t), 0, 0, NULL, NULL, NULL);
}

slab_cache_t *slab_cache_create(const char *name,
                                size_t size,
                                size_t align,
                                unsigned flags,
                                slab_ctor_fn ctor,
                                slab_dtor_fn dtor,
                                void *arg)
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

void slab_cache_destroy(slab_cache_t *c)
{
    if (c == NULL) {
        return;
    }
    pthread_mutex_lock(&c->lock);
    if (c->in_use > 0) {
        report(c, "cache destroyed with objects in use", NULL);
    }
    slab_list_t *lists[3] = {&c->full, &c->partial, &c->empty};
    for (int i = 0; i < 3; i++) {
        while (lists[i]->head) {
            release(c, lists[i]->head);
        }
    }
    pthread_mutex_unlock(&c->lock);
    pthread_mutex_destroy(&c->lock);
    slab_free(&g_cache_cache, c);
}

/* ---- allocation ------------------------------------------------------- */

static void check_poison(const slab_cache_t *c, const unsigned char *obj)
{
    for (size_t i = 0; i < c->size; i++) {
        if (obj[i] != SLAB_POISON_BYTE) {
            report(c, "write after free", obj);
            return;
        }
    }
}

void *slab_alloc(slab_cache_t *c)
{
    pthread_mutex_lock(&c->lock);
    /* Prefer a partial slab: filling slabs that are already in use leaves
     * empty slabs empty, so they can be released. */
    slab_t *s = c->partial.head ? c->partial.head : c->empty.head;
    if (s == NULL) {
        s = grow(c);
        if (s == NULL) {
            pthread_mutex_unlock(&c->lock);
            return NULL;
        }
    }
    slab_list_t *from = list_for(c, s->inuse);
    char *obj = s->free;
    s->free = *free_link(c, obj);
    size_t i = index_of(c, s, obj);
    s->used[i / 64] |= (uint64_t)1 << (i % 64);
    s->inuse++;
    relist(c, s, from);
    c->in_use++;
    c->allocs++;
    if (c->flags & SLAB_POISON) {
        check_poison(c, (unsigned char *)obj);
    }
    pthread_mutex_unlock(&c->lock);
    return obj;
}

void slab_free(slab_cache_t *c, void *obj)
{
    if (obj == NULL) {
        return;
    }
    slab_t *s = slab_of(obj);
    char *p = obj;
    pthread_mutex_lock(&c->lock);

    /* Validate before touching anything: a bad free that went unnoticed
     * would corrupt the free list and fail much later, somewhere else. */
    const char *error = NULL;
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
    if (error) {
        report(c, error, obj);
        pthread_mutex_unlock(&c->lock);
        return;
    }

    if (c->flags & SLAB_REDZONE) {
        const unsigned char *zone = (const unsigned char *)p + c->redzone_offset;
        for (size_t i = 0; i < REDZONE_SIZE; i++) {
            if (zone[i] != REDZONE_BYTE) {
                report(c, "buffer overflow (red zone overwritten)", obj);
                memset(p + c->redzone_offset, REDZONE_BYTE, REDZONE_SIZE);
                break;
            }
        }
    }
    if (c->flags & SLAB_POISON) {
        memset(p, SLAB_POISON_BYTE, c->size);
    }

    size_t i = index_of(c, s, p);
    *free_link(c, p) = s->free;
    s->free = p;
    s->used[i / 64] &= ~((uint64_t)1 << (i % 64));
    slab_list_t *from = list_for(c, s->inuse);
    s->inuse--;
    relist(c, s, from);
    c->in_use--;
    c->frees++;

    /* Keep one empty slab, so a program that allocates and frees one object
     * over and over does not map and unmap a slab each time. Release any
     * beyond that. */
    if (s->inuse == 0 && c->empty.count > 1) {
        release(c, s);
    }
    pthread_mutex_unlock(&c->lock);
}

size_t slab_cache_shrink(slab_cache_t *c)
{
    size_t n = 0;
    pthread_mutex_lock(&c->lock);
    while (c->empty.head) {
        release(c, c->empty.head);
        n++;
    }
    pthread_mutex_unlock(&c->lock);
    return n;
}

slab_cache_t *slab_cache_of(const void *obj)
{
    const slab_t *s = slab_of(obj);
    return s->magic == SLAB_MAGIC ? s->cache : NULL;
}

size_t slab_cache_object_size(const slab_cache_t *c)
{
    return c->size;
}

void slab_cache_stats(slab_cache_t *c, slab_stats_t *out)
{
    pthread_mutex_lock(&c->lock);
    out->name = c->name;
    out->object_size = c->size;
    out->stride = c->stride;
    out->objects_per_slab = c->per_slab;
    out->colors = c->colors;
    out->slabs_full = c->full.count;
    out->slabs_partial = c->partial.count;
    out->slabs_empty = c->empty.count;
    out->objects_in_use = c->in_use;
    out->allocs = c->allocs;
    out->frees = c->frees;
    out->slabs_created = c->created;
    out->slabs_released = c->released;
    pthread_mutex_unlock(&c->lock);
}
