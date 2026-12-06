/* Unit tests for src/page.c. */
#include "check.h"
#include "page.h"

#include <stdint.h>
#include <string.h>

int main(void)
{
    size_t before = page_mapped_bytes();
    CHECK(page_size() >= 4096 && (page_size() & (page_size() - 1)) == 0);

    /* Any power-of-two alignment, the whole region writable. */
    size_t aligns[] = {4096, 16384, 65536, 1 << 20};
    for (size_t i = 0; i < sizeof(aligns) / sizeof(aligns[0]); i++) {
        char *p = page_alloc(3 * 4096, aligns[i]);
        CHECK(p != NULL);
        CHECK(((uintptr_t)p & (aligns[i] - 1)) == 0);
        memset(p, 0xab, 3 * 4096);
        CHECK(page_mapped_bytes() == before + 3 * 4096);
        page_free(p, 3 * 4096);
        CHECK(page_mapped_bytes() == before);
    }

    /* Sizes are rounded up to whole pages. */
    char *p = page_alloc(1, 4096);
    CHECK(p != NULL && page_mapped_bytes() == before + page_size());
    p[page_size() - 1] = 1;
    page_free(p, 1);
    CHECK(page_mapped_bytes() == before);

    printf("page tests passed\n");
    return 0;
}
