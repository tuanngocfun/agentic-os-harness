/* Single-threaded process heap. Only free blocks are linked, in address order. */
#include "ulib.h"

struct block {
    _Alignas(16) uint32_t bytes;  /* Total size including this header. */
    struct block *next;
};

_Static_assert(sizeof(struct block) == 16, "heap headers require 16 bytes");
static struct block *holes;
static uint32_t top;

static uintptr_t end_of(const struct block *block) {
    return (uintptr_t)block + block->bytes;
}

void *alloc(uint32_t size) {
    if (!size || size > UINT32_MAX - sizeof(struct block) - 15) {
        return NULL;
    }
    uint32_t need = ((size + 15u) & ~15u) + sizeof(struct block);

    /* First fit. Split only if the remainder has room for a payload. */
    for (struct block **slot = &holes; *slot; slot = &(*slot)->next) {
        struct block *block = *slot;
        if (block->bytes < need) {
            continue;
        }
        if (block->bytes - need >= sizeof(struct block) + 16) {
            struct block *rest = (struct block *)((uintptr_t)block + need);
            rest->bytes = block->bytes - need;
            rest->next = block->next;
            block->bytes = need;
            *slot = rest;
        } else {
            *slot = block->next;
        }
        return block + 1;
    }

    if (!top) {
        top = (uint32_t)syscall3(SYS_BRK, 0, 0, 0);
    }
    if (!top || (top & 15u) || need > UINT32_MAX - top ||
        (uint32_t)syscall3(SYS_BRK, top + need, 0, 0) != top + need) {
        return NULL;
    }
    struct block *block = (struct block *)(uintptr_t)top;
    top += need;
    block->bytes = need;
    return block + 1;
}

void dealloc(void *ptr) {
    if (!ptr) {
        return;
    }

    struct block *block = (struct block *)ptr - 1;
    struct block **slot = &holes;
    while (*slot && end_of(*slot) < (uintptr_t)block) {
        slot = &(*slot)->next;
    }
    /* Merge with the left neighbor, or insert before the next hole. */
    if (*slot && end_of(*slot) == (uintptr_t)block) {
        (*slot)->bytes += block->bytes;
        block = *slot;
    } else {
        block->next = *slot;
        *slot = block;
    }
    if (block->next && end_of(block) == (uintptr_t)block->next) {
        block->bytes += block->next->bytes;
        block->next = block->next->next;
    }

    /* No access to the header after a successful shrink. If refused, the
     * tail stays available for reuse on the free list. */
    if (end_of(block) == top) {
        uint32_t target = (uint32_t)(uintptr_t)block;
        if ((uint32_t)syscall3(SYS_BRK, target, 0, 0) == target) {
            *slot = NULL;
            top = target;
        }
    }
}
