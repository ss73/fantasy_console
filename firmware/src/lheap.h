// The Lua heap: an allocator over memory regions handed to it, here the 65C02's RAM and ROM copies,
// which a Lua cart doesn't use
#pragma once

#include <stddef.h>
#include <stdint.h>

void lheap_reset(void);                                // forget every region and block
void lheap_add(void *start, size_t len);               // a region to allocate from
void *lheap_realloc(void *p, size_t n);                // as realloc
void lheap_free(void *p);
size_t lheap_used(void);                               // bytes in blocks handed out, headers included
