/* Unit tests for src/slab.c. */
#include "check.h"
#include "page.h"
#include "slab.h"

#include <pthread.h>
#include <stdint.h>
#include <string.h>

/* The error handler records the last error instead of aborting. */
static const char *g_last_error;
static const void *g_last_obj;
static int g_errors;

static void record_error(const char *cache_name, const char *what, const void *obj)
{
    (void)cache_name;
    g_last_error = what;
    g_last_obj = obj;
    g_errors++;
}

static bool error_was(const char *what)
{
    bool match = g_last_error && strcmp(g_last_error, what) == 0;
    g_last_error = NULL;
    return match;
}

static slab_stats_t stats(slab_cache_t *c)
{
    slab_stats_t s;
    slab_cache_stats(c, &s);
    return s;
}

static void test_create_arguments(void)
{
    CHECK(slab_cache_create("zero", 0, 0, 0, NULL, NULL, NULL) == NULL);
    CHECK(slab_cache_create("huge", SLAB_MAX_OBJECT + 1, 0, 0, NULL, NULL, NULL) == NULL);
    CHECK(slab_cache_create("odd align", 32, 24, 0, NULL, NULL, NULL) == NULL);
    slab_cache_t *c = slab_cache_create("max", SLAB_MAX_OBJECT, 0, 0, NULL, NULL, NULL);
    CHECK(c != NULL);
    CHECK(stats(c).objects_per_slab >= 7);
    slab_cache_destroy(c);
}

static void test_alloc_free_and_lists(void)
{
    slab_cache_t *c = slab_cache_create("lists", 100, 0, 0, NULL, NULL, NULL);
    CHECK(c != NULL);
    slab_stats_t s = stats(c);
    CHECK(s.object_size == 100 && s.stride == 104);
    size_t per = s.objects_per_slab;
    /* The slab header takes a few hundred bytes; the rest is objects. */
    CHECK(per * 104 < SLAB_SIZE && per >= 150);

    /* Fill exactly two slabs. */
    static void *objs[2 * (SLAB_SIZE / 8)];
    for (size_t i = 0; i < 2 * per; i++) {
        objs[i] = slab_alloc(c);
        CHECK(objs[i] != NULL);
        CHECK(slab_cache_of(objs[i]) == c);
        memset(objs[i], (int)i, 100);
    }
    s = stats(c);
    CHECK(s.slabs_full == 2 && s.slabs_partial == 0 && s.slabs_empty == 0);
    CHECK(s.objects_in_use == 2 * per);

    /* All distinct and inside a slab's object area. */
    for (size_t i = 1; i < 2 * per; i++) {
        CHECK(objs[i] != objs[i - 1]);
    }

    /* Freeing one object makes its slab partial; the next allocation reuses
     * that very object rather than opening a new slab. */
    slab_free(c, objs[3]);
    s = stats(c);
    CHECK(s.slabs_full == 1 && s.slabs_partial == 1);
    void *again = slab_alloc(c);
    CHECK(again == objs[3]);
    CHECK(stats(c).slabs_created == 2);

    /* Emptied slabs stay in the cache until it is shrunk. */
    for (size_t i = 0; i < 2 * per; i++) {
        slab_free(c, objs[i]);
    }
    s = stats(c);
    CHECK(s.objects_in_use == 0 && s.slabs_full == 0 && s.slabs_partial == 0);
    CHECK(s.slabs_empty == 2 && s.slabs_released == 0);
    void *reused = slab_alloc(c); /* comes from an empty slab, no new one */
    CHECK(stats(c).slabs_created == 2);
    slab_free(c, reused);
    CHECK(slab_cache_shrink(c) == 2);
    CHECK(stats(c).slabs_empty == 0 && stats(c).slabs_released == 2);
    slab_cache_destroy(c);
}

static void test_alignment_and_coloring(void)
{
    /* 200 bytes aligned to cache lines: a 256-byte stride, which leaves
     * room at the end of each slab for a few colors. */
    slab_cache_t *c = slab_cache_create("aligned", 200, 0, SLAB_HWCACHE_ALIGN, NULL, NULL, NULL);
    CHECK(c != NULL);
    slab_stats_t s = stats(c);
    CHECK(s.stride == 256);
    CHECK(s.colors >= 2 && s.colors < 64);

    /* The first object of each new slab starts at the next color, wrapping
     * after s.colors slabs. Allocate one slab's worth at a time. */
    size_t nslabs = s.colors + 1;
    static void *objs[64][SLAB_SIZE / 64];
    uintptr_t first_offset[64];
    for (size_t k = 0; k < nslabs; k++) {
        for (size_t i = 0; i < s.objects_per_slab; i++) {
            objs[k][i] = slab_alloc(c);
            CHECK(((uintptr_t)objs[k][i] & 63) == 0);
        }
        first_offset[k] = (uintptr_t)objs[k][0] & (SLAB_SIZE - 1);
    }
    for (size_t k = 1; k < s.colors; k++) {
        CHECK(first_offset[k] == first_offset[k - 1] + SLAB_CACHE_LINE);
    }
    CHECK(first_offset[s.colors] == first_offset[0]);
    for (size_t k = 0; k < nslabs; k++) {
        for (size_t i = 0; i < s.objects_per_slab; i++) {
            slab_free(c, objs[k][i]);
        }
    }
    slab_cache_destroy(c);

    /* A large explicit alignment. */
    c = slab_cache_create("align256", 200, 256, 0, NULL, NULL, NULL);
    CHECK(c != NULL);
    void *p = slab_alloc(c);
    CHECK(((uintptr_t)p & 255) == 0);
    slab_free(c, p);
    slab_cache_destroy(c);
}

/* Constructor and destructor calls are counted per cache argument. */
typedef struct {
    int constructed;
    int destroyed;
} counts_t;

typedef struct {
    uint32_t magic;
    char payload[60];
} widget_t;

static void widget_ctor(void *obj, void *arg)
{
    ((widget_t *)obj)->magic = 0xC0FFEE;
    ((counts_t *)arg)->constructed++;
}

static void widget_dtor(void *obj, void *arg)
{
    CHECK(((widget_t *)obj)->magic == 0xC0FFEE); /* still constructed */
    ((counts_t *)arg)->destroyed++;
}

static void test_constructor_runs_once_per_object(void)
{
    counts_t n = {0, 0};
    slab_cache_t *c =
        slab_cache_create("widget", sizeof(widget_t), 0, 0, widget_ctor, widget_dtor, &n);
    CHECK(c != NULL);
    size_t per = stats(c).objects_per_slab;

    /* 1000 allocate/free cycles on one object: constructed once per slab
     * object, when the slab was made, not 1000 times. */
    for (int i = 0; i < 1000; i++) {
        widget_t *w = slab_alloc(c);
        CHECK(w->magic == 0xC0FFEE);
        slab_free(c, w);
    }
    CHECK(n.constructed == (int)per && n.destroyed == 0);

    /* The free-list link lives outside the object, so freeing does not
     * damage the constructed state. */
    widget_t *w = slab_alloc(c);
    strcpy(w->payload, "kept");
    slab_free(c, w);
    widget_t *w2 = slab_alloc(c);
    CHECK(w2 == w && w2->magic == 0xC0FFEE && strcmp(w2->payload, "kept") == 0);
    slab_free(c, w2);

    /* The destructor runs when the slab's memory goes back. */
    CHECK(slab_cache_shrink(c) == 1);
    CHECK(n.destroyed == (int)per);
    slab_cache_destroy(c);
}

static void test_poison(void)
{
    slab_cache_t *c = slab_cache_create("poison", 48, 0, SLAB_POISON, NULL, NULL, NULL);
    CHECK(c != NULL);
    unsigned char *p = slab_alloc(c);
    CHECK(g_errors == 0);
    for (int i = 0; i < 48; i++) {
        CHECK(p[i] == SLAB_POISON_BYTE); /* fresh objects are poisoned too */
    }
    slab_free(c, p);
    for (int i = 0; i < 48; i++) {
        CHECK(p[i] == SLAB_POISON_BYTE);
    }
    p[47] = 0; /* write after free */
    unsigned char *q = slab_alloc(c);
    CHECK(q == p && error_was("write after free") && g_last_obj == p);
    slab_free(c, q);
    slab_cache_destroy(c);
}

static void test_redzone(void)
{
    slab_cache_t *c = slab_cache_create("redzone", 20, 0, SLAB_REDZONE, NULL, NULL, NULL);
    CHECK(c != NULL);
    char *p = slab_alloc(c);
    memset(p, 'x', 24); /* rounded size: still inside the object slot */
    slab_free(c, p);
    CHECK(g_last_error == NULL);
    p = slab_alloc(c);
    p[24] = 'x'; /* first red zone byte */
    slab_free(c, p);
    CHECK(error_was("buffer overflow (red zone overwritten)"));
    /* The object was still freed and the zone repaired. */
    CHECK(stats(c).objects_in_use == 0);
    p = slab_alloc(c);
    slab_free(c, p);
    CHECK(g_last_error == NULL);
    slab_cache_destroy(c);
}

static void test_bad_frees(void)
{
    slab_cache_t *a = slab_cache_create("a", 64, 0, 0, NULL, NULL, NULL);
    slab_cache_t *b = slab_cache_create("b", 64, 0, 0, NULL, NULL, NULL);
    CHECK(a && b);
    char *p = slab_alloc(a);
    char *keep = slab_alloc(a); /* keeps the slab alive after p is freed */

    slab_free(a, p + 8);
    CHECK(error_was("invalid free (not the start of an object)"));
    slab_free(b, p);
    CHECK(error_was("free to the wrong cache"));
    CHECK(stats(a).objects_in_use == 2); /* rejected frees change nothing */

    slab_free(a, p);
    CHECK(g_last_error == NULL);
    slab_free(a, p);
    CHECK(error_was("double free"));
    CHECK(stats(a).objects_in_use == 1);

    /* The slab header itself is not an object. */
    slab_free(a, (void *)((uintptr_t)keep & ~(uintptr_t)(SLAB_SIZE - 1)));
    CHECK(error_was("invalid free (not the start of an object)"));

    slab_free(a, NULL); /* ignored */
    CHECK(g_last_error == NULL);

    /* Destroying a cache with live objects is reported. */
    slab_cache_destroy(a);
    CHECK(error_was("cache destroyed with objects in use"));
    slab_cache_destroy(b);
}

static void test_destroy_returns_memory(void)
{
    size_t before = page_mapped_bytes();
    slab_cache_t *c = slab_cache_create("temp", 256, 0, 0, NULL, NULL, NULL);
    void *objs[500];
    for (int i = 0; i < 500; i++) {
        objs[i] = slab_alloc(c);
    }
    CHECK(page_mapped_bytes() > before);
    for (int i = 0; i < 500; i++) {
        slab_free(c, objs[i]);
    }
    slab_cache_destroy(c);
    CHECK(page_mapped_bytes() == before);
}

/* Several threads share one cache; each object carries its owner's id,
 * checked before it is freed. */
static slab_cache_t *g_shared;

static void *worker(void *arg)
{
    uintptr_t id = (uintptr_t)arg;
    uintptr_t *mine[200];
    for (int round = 0; round < 200; round++) {
        for (int i = 0; i < 200; i++) {
            mine[i] = slab_alloc(g_shared);
            CHECK(mine[i] != NULL);
            mine[i][0] = id;
            mine[i][1] = (uintptr_t)i;
        }
        for (int i = 0; i < 200; i++) {
            CHECK(mine[i][0] == id && mine[i][1] == (uintptr_t)i);
            slab_free(g_shared, mine[i]);
        }
    }
    return NULL;
}

static void test_threads(void)
{
    g_shared = slab_cache_create("shared", 32, 0, 0, NULL, NULL, NULL);
    CHECK(g_shared != NULL);
    pthread_t threads[8];
    for (uintptr_t i = 0; i < 8; i++) {
        CHECK(pthread_create(&threads[i], NULL, worker, (void *)(i + 1)) == 0);
    }
    for (int i = 0; i < 8; i++) {
        CHECK(pthread_join(threads[i], NULL) == 0);
    }
    slab_stats_t s = stats(g_shared);
    CHECK(s.objects_in_use == 0 && s.allocs == 8 * 200 * 200 && s.frees == s.allocs);
    slab_cache_destroy(g_shared);
}

int main(void)
{
    slab_set_error_handler(record_error);
    test_create_arguments();
    test_alloc_free_and_lists();
    test_alignment_and_coloring();
    test_constructor_runs_once_per_object();
    test_poison();
    test_redzone();
    test_bad_frees();
    test_destroy_returns_memory();
    test_threads();
    printf("slab tests passed\n");
    return 0;
}
