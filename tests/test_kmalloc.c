/* Unit tests for src/kmalloc.c. */
#include "check.h"
#include "kmalloc.h"
#include "page.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void test_size_classes(void)
{
    struct {
        size_t request;
        size_t expected;
    } cases[] = {{0, 8},
                 {1, 8},
                 {8, 8},
                 {9, 16},
                 {17, 32},
                 {100, 128},
                 {512, 512},
                 {513, 1024},
                 {2048, 2048}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        void *p = kmalloc(cases[i].request);
        CHECK(p != NULL);
        CHECK(ksize(p) == cases[i].expected);
        memset(p, 0x5a, ksize(p)); /* the whole usable size is ours */
        kfree(p);
    }
}

static void test_alignment(void)
{
    for (size_t size = 1; size <= 4096; size = size * 2 + 1) {
        void *p = kmalloc(size);
        CHECK(p != NULL);
        size_t want = size <= 8 ? 8 : 16;
        CHECK(((uintptr_t)p & (want - 1)) == 0);
        kfree(p);
    }
}

static void test_large(void)
{
    size_t before = page_mapped_bytes();
    char *p = kmalloc(100000);
    CHECK(p != NULL);
    CHECK(ksize(p) >= 100000);
    memset(p, 1, 100000);
    CHECK(page_mapped_bytes() > before);
    kfree(p);
    CHECK(page_mapped_bytes() == before); /* large blocks go straight back */
    kfree(NULL);
}

/* Many live blocks of mixed sizes, each filled with its own pattern: if any
 * two overlapped, a pattern would be damaged. */
static void test_no_overlap(void)
{
    enum { N = 5000 };
    static unsigned char *blocks[N];
    static size_t sizes[N];
    unsigned seed = 12345;
    for (int round = 0; round < 3; round++) {
        for (int i = 0; i < N; i++) {
            seed = seed * 1103515245u + 12345u;
            sizes[i] = (seed >> 8) % 3000 + 1;
            blocks[i] = kmalloc(sizes[i]);
            CHECK(blocks[i] != NULL);
            memset(blocks[i], i & 0xff, sizes[i]);
        }
        for (int i = 0; i < N; i += 2) { /* free half, then check the rest */
            kfree(blocks[i]);
        }
        for (int i = 1; i < N; i += 2) {
            for (size_t j = 0; j < sizes[i]; j++) {
                CHECK(blocks[i][j] == (unsigned char)(i & 0xff));
            }
            kfree(blocks[i]);
        }
    }
    kmalloc_shrink();
}

int main(void)
{
    test_size_classes();
    test_alignment();
    test_large();
    test_no_overlap();
    printf("kmalloc tests passed\n");
    return 0;
}
