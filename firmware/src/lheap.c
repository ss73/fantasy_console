// The Lua heap (lheap.h): segregated free lists with boundary tags.
//
// A block starts with a 4-byte header at an address 4 mod 8, so the payload after it is 8-aligned:
// its size (a multiple of 8, header included) with USED and PREV_USED in the low bits. A free block
// also holds its list links after the header and its size again in its last word, so a block freed
// next to it can merge with it. Free blocks never touch: they merge when freed.
//
// Sizes below 512 have a list each (exact fit); larger ones share a list per quarter of a power of
// two, searched first fit. A bitmap of the lists that have blocks finds the next one up at once.

#include "lheap.h"

#include <string.h>

#define USED 1u
#define PREV_USED 2u
#define SIZE_MASK (~7u)
#define SMALL 512u                                     // sizes below: a list each, 8 bytes apart
#define NBINS (SMALL / 8 + 4 * 10)                     // ...then 4 per power of two up to 512 KB

typedef struct fblock {
    uint32_t head;
    struct fblock *next, *prev;
} fblock;

#define MIN_BLOCK ((uint32_t)(sizeof(fblock) + 4 + 7) & ~7u)   // header, links, footer: 16 on the Pico

static fblock *bins[NBINS];
static uint32_t nonempty[(NBINS + 31) / 32];
static size_t used;

static inline uint32_t *hdr(void *b) { return (uint32_t *)b; }
static inline uint32_t bsize(void *b) { return *hdr(b) & SIZE_MASK; }

static int bin_of(uint32_t s) {
    if (s < SMALL)
        return (int)(s >> 3);
    int l = 31 - __builtin_clz(s);                     // 9 and up
    int b = (int)(SMALL / 8) + (l - 9) * 4 + (int)((s >> (l - 2)) & 3);
    return b < (int)NBINS ? b : (int)NBINS - 1;
}

static void unlink(fblock *f) {
    int b = bin_of(bsize(f));
    if (f->prev)
        f->prev->next = f->next;
    else if (!(bins[b] = f->next))
        nonempty[b >> 5] &= ~(1u << (b & 31));
    if (f->next)
        f->next->prev = f->prev;
}

static void link(fblock *f) {                          // header already set; writes the footer
    uint32_t s = bsize(f);
    ((uint32_t *)((uint8_t *)f + s))[-1] = s;
    int b = bin_of(s);
    f->prev = NULL;
    f->next = bins[b];
    if (f->next)
        f->next->prev = f;
    bins[b] = f;
    nonempty[b >> 5] |= 1u << (b & 31);
}

// Frees block b of size s whose header may be stale, merging with free neighbours
static void release(uint8_t *b, uint32_t s, uint32_t prev_used) {
    uint8_t *n = b + s;
    if (!(*hdr(n) & USED)) {                           // the next block is free: take it in
        unlink((fblock *)n);
        s += bsize(n);
    }
    if (!prev_used) {                                  // so is the one before: join it
        uint32_t ps = ((uint32_t *)b)[-1];
        b -= ps;
        unlink((fblock *)b);
        s += ps;
    }
    *hdr(b) = s | PREV_USED;                           // free blocks never touch
    *hdr(b + s) &= ~PREV_USED;
    link((fblock *)b);
}

void lheap_reset(void) {
    memset(bins, 0, sizeof bins);
    memset(nonempty, 0, sizeof nonempty);
    used = 0;
}

void lheap_add(void *start, size_t len) {
    uintptr_t a = (uintptr_t)start, end = a + len;
    a += (4 - a) & 7;                                  // the first header: 4 mod 8
    uintptr_t e = ((end - 8) & ~(uintptr_t)7) + 4;     // the end marker: 4 mod 8, its word inside
    if (e <= a || e - a < MIN_BLOCK)
        return;
    *hdr((void *)e) = USED;                            // size 0, never free
    *hdr((void *)a) = (uint32_t)(e - a) | PREV_USED;
    link((fblock *)a);
}

static uint32_t need(size_t n) {
    uint32_t s = (uint32_t)((n + 4 + 7) & ~(size_t)7);
    return s < MIN_BLOCK ? MIN_BLOCK : s;
}

// Marks free block b used at size s, giving the rest back if it is big enough for a block
static void take(uint8_t *b, uint32_t s) {
    unlink((fblock *)b);
    uint32_t have = bsize(b), flags = *hdr(b) & PREV_USED;
    if (have - s >= MIN_BLOCK) {
        *hdr(b) = s | USED | flags;
        uint8_t *r = b + s;
        *hdr(r) = (have - s) | PREV_USED;
        link((fblock *)r);                             // the block after it is used: no merge
    } else {
        *hdr(b) = have | USED | flags;
        *hdr(b + have) |= PREV_USED;
    }
    used += bsize(b);
}

static void *alloc(size_t n) {
    if (n > (1u << 19))
        return NULL;
    uint32_t s = need(n);
    int b = bin_of(s);
    if (s >= SMALL)                                    // its own list: the first that fits
        for (fblock *f = bins[b]; f; f = f->next)
            if (bsize(f) >= s) {
                take((uint8_t *)f, s);
                return (uint8_t *)f + 4;
            }
    if (s < SMALL && bins[b]) {
        fblock *f = bins[b];
        take((uint8_t *)f, s);
        return (uint8_t *)f + 4;
    }
    for (int w = (b + 1) >> 5; w < (int)(sizeof nonempty / 4); w++) {   // a larger list: any fits
        uint32_t bits = nonempty[w];
        if (w == (b + 1) >> 5)
            bits &= ~0u << ((b + 1) & 31);
        if (bits) {
            fblock *f = bins[w * 32 + __builtin_ctz(bits)];
            take((uint8_t *)f, s);
            return (uint8_t *)f + 4;
        }
    }
    return NULL;
}

void lheap_free(void *p) {
    if (!p)
        return;
    uint8_t *b = (uint8_t *)p - 4;
    uint32_t s = bsize(b);
    used -= s;
    release(b, s, *hdr(b) & PREV_USED);
}

void *lheap_realloc(void *p, size_t n) {
    if (!p)
        return alloc(n);
    if (!n) {
        lheap_free(p);
        return NULL;
    }
    if (n > (1u << 19))
        return NULL;
    uint8_t *b = (uint8_t *)p - 4;
    uint32_t have = bsize(b), s = need(n), flags = *hdr(b) & PREV_USED;
    if (s <= have) {                                   // shrinking: give back the end
        if (have - s >= MIN_BLOCK) {
            *hdr(b) = s | USED | flags;
            used -= have - s;
            release(b + s, have - s, PREV_USED);
        }
        return p;
    }
    uint8_t *nx = b + have;
    if (!(*hdr(nx) & USED) && have + bsize(nx) >= s) { // growing into the free block after it
        uint32_t total = have + bsize(nx);
        unlink((fblock *)nx);
        if (total - s >= MIN_BLOCK) {
            *hdr(b) = s | USED | flags;
            uint8_t *r = b + s;
            *hdr(r) = (total - s) | PREV_USED;
            link((fblock *)r);
            used += s - have;
        } else {
            *hdr(b) = total | USED | flags;
            *hdr(b + total) |= PREV_USED;
            used += total - have;
        }
        return p;
    }
    void *q = alloc(n);
    if (!q)
        return NULL;
    memcpy(q, p, have - 4);
    lheap_free(p);
    return q;
}

size_t lheap_used(void) {
    return used;
}
