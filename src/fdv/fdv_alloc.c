/* SPDX-License-Identifier: LGPL-2.1-or-later
 * codec2's heap: one fixed arena, so that what FreeDV needs is known and
 * fdv_open() can start again without freeing anything. codec2 allocates
 * with codec2_malloc() (its __EMBEDDED__ build) and in places with plain
 * malloc(), which the Makefile renames to fdv_malloc(). Its LDPC decoder
 * allocates and frees every frame, so free really frees.
 *
 * First fit over blocks in the order of their addresses, free neighbours
 * joined when passed; 8-byte aligned, an 8-byte header each. Only the
 * vocoders' task uses it: no lock. */
#include <stdint.h>
#include <string.h>
#include "fdv_alloc.h"
#include "fdv_core.h"

struct blk { uint32_t size, used; };    /* size: with the header */

static uint8_t arena[FDV_ARENA] __attribute__((aligned(8)));
#define END (arena + sizeof arena)
static size_t in_use, peak;
static int failed;

void fdv_arena_reset(void)
{
    struct blk *b = (struct blk *)arena;

    b->size = sizeof arena;
    b->used = 0;
    in_use = peak = 0;
    failed = 0;
}

int fdv_arena_failed(void)
{
    return failed;
}

size_t fdv_arena_peak(void)
{
    return peak;
}

void *codec2_malloc(size_t n)
{
    uint32_t need;

    if (n < sizeof arena) {
        need = (uint32_t)((n + sizeof(struct blk) + 7u) & ~(size_t)7u);
        for (uint8_t *p = arena; p < END; p += ((struct blk *)p)->size) {
            struct blk *b = (struct blk *)p;

            if (b->used)
                continue;
            while (p + b->size < END && !((struct blk *)(p + b->size))->used)
                b->size += ((struct blk *)(p + b->size))->size;
            if (b->size < need)
                continue;
            if (b->size - need >= 2 * sizeof(struct blk)) {     /* the rest: a free block */
                struct blk *r = (struct blk *)(p + need);

                r->size = b->size - need;
                r->used = 0;
                b->size = need;
            }
            b->used = 1;
            in_use += b->size;
            if (in_use > peak)
                peak = in_use;
            return b + 1;
        }
    }
    failed = 1;
    return 0;
}

void codec2_free(void *p)
{
    struct blk *b = (struct blk *)p - 1;

    if (!p || !b->used)
        return;
    b->used = 0;
    in_use -= b->size;
}

void *codec2_calloc(size_t n, size_t size)
{
    void *p;

    if (size && n > (size_t)-1 / size) {
        failed = 1;
        return 0;
    }
    p = codec2_malloc(n * size);
    if (p)
        memset(p, 0, n * size);
    return p;
}

void *fdv_malloc(size_t n)
{
    return codec2_malloc(n);
}

void *fdv_calloc(size_t n, size_t size)
{
    return codec2_calloc(n, size);
}

void fdv_free(void *p)
{
    codec2_free(p);
}
