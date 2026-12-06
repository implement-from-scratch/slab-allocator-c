/* slab_demo: runs a workload on an object cache and on malloc, prints the
 * cache's statistics, and shows the debugging checks catching bugs. */
#include "kmalloc.h"
#include "page.h"
#include "slab.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* An object that is expensive to set up: a lock and a zeroed buffer. */
typedef struct {
    pthread_mutex_t lock;
    size_t len;
    char buf[200];
} conn_t;

static void conn_ctor(void *obj, void *arg)
{
    (void)arg;
    conn_t *c = obj;
    pthread_mutex_init(&c->lock, NULL);
    c->len = 0;
    memset(c->buf, 0, sizeof(c->buf));
}

static void conn_dtor(void *obj, void *arg)
{
    (void)arg;
    pthread_mutex_destroy(&((conn_t *)obj)->lock);
}

static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static void print_stats(slab_cache_t *cache)
{
    slab_stats_t s;
    slab_cache_stats(cache, &s);
    printf("cache %s: object %zu B, stride %zu B, %zu per slab, %zu colors\n",
           s.name,
           s.object_size,
           s.stride,
           s.objects_per_slab,
           s.colors);
    printf("  slabs: %zu full, %zu partial, %zu empty (%zu created, %zu released)\n",
           s.slabs_full,
           s.slabs_partial,
           s.slabs_empty,
           s.slabs_created,
           s.slabs_released);
    printf("  objects in use: %zu (%zu allocs, %zu frees)\n", s.objects_in_use, s.allocs, s.frees);
}

static int run_workload(size_t n, int rounds)
{
    conn_t **objs = calloc(n, sizeof(*objs));
    if (objs == NULL) {
        return 1;
    }

    /* malloc: every object is set up and torn down on every use. */
    double t0 = now_ms();
    for (int r = 0; r < rounds; r++) {
        for (size_t i = 0; i < n; i++) {
            objs[i] = malloc(sizeof(conn_t));
            if (objs[i] == NULL) {
                return 1;
            }
            conn_ctor(objs[i], NULL);
        }
        for (size_t i = 0; i < n; i++) {
            conn_dtor(objs[i], NULL);
            free(objs[i]);
        }
    }
    double t_malloc = now_ms() - t0;

    /* Object cache: objects come back already constructed. */
    slab_cache_t *cache = slab_cache_create(
        "conn", sizeof(conn_t), 0, SLAB_HWCACHE_ALIGN, conn_ctor, conn_dtor, NULL);
    if (cache == NULL) {
        return 1;
    }
    t0 = now_ms();
    for (int r = 0; r < rounds; r++) {
        for (size_t i = 0; i < n; i++) {
            objs[i] = slab_alloc(cache);
            if (objs[i] == NULL) {
                return 1;
            }
        }
        for (size_t i = 0; i < n; i++) {
            objs[i]->len = 0; /* hand it back in its constructed state */
            slab_free(cache, objs[i]);
        }
    }
    double t_slab = now_ms() - t0;

    printf("workload: %zu objects, %d rounds\n", n, rounds);
    printf("  malloc + constructor: %8.2f ms\n", t_malloc);
    printf("  slab cache:           %8.2f ms\n", t_slab);
    print_stats(cache);
    printf("shrink released %zu slab(s)\n", slab_cache_shrink(cache));
    slab_cache_destroy(cache);
    free(objs);

    /* kmalloc: a spread of sizes, small and large. */
    void *blocks[64];
    for (int i = 0; i < 64; i++) {
        blocks[i] = kmalloc((size_t)(i * 97 + 1));
        if (blocks[i] == NULL) {
            return 1;
        }
        memset(blocks[i], i, (size_t)(i * 97 + 1));
    }
    /* Request i was i * 97 + 1 bytes: 1, 98, ..., and 5045 for i = 52. */
    printf("kmalloc: 1 B gets %zu B, 98 B gets %zu B, 5045 B gets %zu B\n",
           ksize(blocks[0]),
           ksize(blocks[1]),
           ksize(blocks[52]));
    for (int i = 0; i < 64; i++) {
        kfree(blocks[i]);
    }
    kmalloc_shrink();
    printf("mapped after cleanup: %zu KiB\n", page_mapped_bytes() / 1024);
    return 0;
}

/* The demos of the debugging checks print the error and exit, instead of
 * aborting, so the integration test can read the message. */
static void report_and_exit(const char *cache_name, const char *what, const void *obj)
{
    printf("detected: %s in cache '%s' at %p\n", what, cache_name, obj);
    fflush(stdout);
    exit(3);
}

static int run_bug(char which)
{
    slab_set_error_handler(report_and_exit);
    if (which == 'u') {
        slab_cache_t *c = slab_cache_create("poisoned", 64, 0, SLAB_POISON, NULL, NULL, NULL);
        char *p = slab_alloc(c);
        slab_free(c, p);
        p[10] = 'x'; /* use after free */
        slab_alloc(c);
    } else if (which == 'o') {
        slab_cache_t *c = slab_cache_create("guarded", 24, 0, SLAB_REDZONE, NULL, NULL, NULL);
        char *p = slab_alloc(c);
        memset(p, 'x', 25); /* one byte too many */
        slab_free(c, p);
    } else if (which == 'd') {
        slab_cache_t *c = slab_cache_create("plain", 32, 0, 0, NULL, NULL, NULL);
        void *p = slab_alloc(c);
        slab_free(c, p);
        slab_free(c, p);
    }
    printf("no bug detected\n");
    return 1;
}

static void usage(const char *prog)
{
    fprintf(stderr,
            "Usage: %s [-n objects] [-r rounds] [-b u|o|d]\n"
            "  -n  objects per round (default 100000)\n"
            "  -r  rounds (default 10)\n"
            "  -b  run a bug and show the check that catches it:\n"
            "      u = use after free, o = buffer overflow, d = double free\n",
            prog);
}

int main(int argc, char *argv[])
{
    size_t n = 100000;
    int rounds = 10;
    int opt;
    while ((opt = getopt(argc, argv, "n:r:b:h")) != -1) {
        switch (opt) {
            case 'n':
                n = strtoul(optarg, NULL, 10);
                break;
            case 'r':
                rounds = atoi(optarg);
                break;
            case 'b':
                return run_bug(optarg[0]);
            default:
                usage(argv[0]);
                return opt == 'h' ? 0 : 2;
        }
    }
    if (n == 0 || rounds <= 0 || optind != argc) {
        usage(argv[0]);
        return 2;
    }
    return run_workload(n, rounds);
}
