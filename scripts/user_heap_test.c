/* Exercise the actual user library with a small, failure-injectable brk. */
#include "syscall.h"
#include <assert.h>
#include <sanitizer/asan_interface.h>
#include <stdio.h>
#include <string.h>

void *alloc(uint32_t size);
void dealloc(void *ptr);

_Alignas(16) static unsigned char arena[4096];
static uint32_t base;
static uint32_t limit;
static uint32_t requests;
static int refuse_shrink;

int syscall3(uint32_t number, uint32_t target, uint32_t b, uint32_t c) {
    assert(number == SYS_BRK && b == 0 && c == 0);
    requests++;
    if (!target || target < base || target - base > sizeof(arena)) {
        return (int)limit;
    }
    if (target < limit) {
        if (refuse_shrink) {
            return (int)limit;
        }
        __asan_poison_memory_region((void *)(uintptr_t)target, limit - target);
    } else {
        __asan_unpoison_memory_region((void *)(uintptr_t)limit, target - limit);
    }
    limit = target;
    return (int)limit;
}

static void check_boundaries(void) {
    dealloc(NULL);
    assert(!alloc(0) && !alloc(UINT32_MAX) && !alloc(UINT32_MAX - 15));
    assert(!alloc(UINT32_MAX - 31) && limit == base);
    void *all = alloc(sizeof(arena) - 16);
    assert(all == arena + 16 && limit == base + sizeof(arena));
    assert(!alloc(1));
    memset(all, 0xa5, sizeof(arena) - 16);

    refuse_shrink = 1;
    dealloc(all);
    refuse_shrink = 0;
    uint32_t before = requests;
    assert(alloc(sizeof(arena) - 16) == all && requests == before);
    dealloc(all);
    assert(limit == base);
}

static void check_coalescing(void) {
    void *a = alloc(1);
    void *b = alloc(17);
    void *c = alloc(31);
    unsigned char *pin = alloc(128);
    assert(a && b && c && pin);
    pin[127] = 55;
    uint32_t before = requests;
    dealloc(a);
    dealloc(c);
    dealloc(b);  /* Join both neighbors into a 128-byte hole. */
    assert(alloc(112) == a);
    dealloc(a);
    assert(alloc(16) == a);
    assert(alloc(1) == b);
    void *rest = alloc(48);
    assert(rest && pin[127] == 55 && requests == before);
    dealloc(rest);
    dealloc(a);
    dealloc(b);
    dealloc(pin);
    assert(limit == base);
}

static void check_mixed_sizes(void) {
    struct {
        unsigned char *ptr;
        uint32_t bytes;
    } slots[32] = {0};
    uint32_t state = 73;
    unsigned success = 0;
    unsigned full = 0;

    for (unsigned i = 0; i < 20000; i++) {
        state = state * 1664525u + 1013904223u;
        unsigned n = state >> 27;
        if (slots[n].ptr) {
            dealloc(slots[n].ptr);
            slots[n].ptr = NULL;
        } else {
            uint32_t size = state % 640 + 1;
            unsigned char *ptr = alloc(size);
            if (ptr) {
                assert(((uintptr_t)ptr & 15u) == 0);
                assert((uintptr_t)ptr >= base && (uintptr_t)ptr + size <= limit);
                slots[n].ptr = ptr;
                slots[n].bytes = size;
                memset(ptr, n + 1, size);
                success++;
            } else {
                full++;
            }
        }
        for (unsigned j = 0; j < 32; j++) {
            if (slots[j].ptr) {
                for (uint32_t k = 0; k < slots[j].bytes; k++) {
                    assert(slots[j].ptr[k] == j + 1);
                }
            }
        }
    }
    for (unsigned j = 0; j < 32; j++) {
        dealloc(slots[j].ptr);
    }
    assert(success > 5000 && full > 1000 && limit == base);
    printf("[PASS] 20000 mixed heap operations, %u allocations and %u refusals\n",
           success, full);
}

int main(void) {
    assert((uintptr_t)arena + sizeof(arena) <= UINT32_MAX);
    base = limit = (uint32_t)(uintptr_t)arena;
    __asan_poison_memory_region(arena, sizeof(arena));
    check_boundaries();
    check_coalescing();
    check_mixed_sizes();
    __asan_unpoison_memory_region(arena, sizeof(arena));
    puts("USER_HEAP_TEST_OK");
    return 0;
}
