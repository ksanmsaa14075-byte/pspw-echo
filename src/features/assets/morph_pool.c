// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/assets/morph_pool.h"

// morph_pool=1: ReSkate start_morph_memory_pool (Extension/Assets/morph_memory_pool.cpp). The game builds its two DingoMorph
// render heaps with a capacity from DingoMorphMemorySettings; a mod's morph chunk bigger than that overflows the buffer
// (SmokeyBundle, 27 MB in a 16 MiB heap). notes/re/assets_morph_memory_pool.md
// ponytail: 64 MiB, not ReSkate's 256 MiB: a full heap makes a new one this size and the console has less memory.
// Raise it when a mod's morph chunk is bigger (the merge leaves such a chunk out, src/modmerge/vfs/merge.cpp).
#define MORPH_HEAP_BYTES (64ull << 20)

typedef struct {
    uint64_t backing_allocator;
    uint64_t alignment;
    uint64_t capacity;
    uint8_t flags_and_padding[8];
} MorphHeapDescriptor;
_Static_assert(sizeof(MorphHeapDescriptor) == 32, "the constructor copies 32 bytes");

typedef void *(*morph_heap_ctor_fn)(void *self, const MorphHeapDescriptor *descriptor);
static Detour g_ctor_detour;
static volatile int g_ctor_installed;

static void *morph_heap_ctor_hook(void *self, const MorphHeapDescriptor *descriptor) {
    const morph_heap_ctor_fn original = (morph_heap_ctor_fn)g_ctor_detour.StubPtr;
#if defined(ADDR_MORPH_HEAP_RET_A)
    const uintptr_t caller = (uintptr_t)__builtin_return_address(0);
    if ((caller == g_base + ADDR_MORPH_HEAP_RET_A || caller == g_base + ADDR_MORPH_HEAP_RET_B) && descriptor &&
        descriptor->backing_allocator && descriptor->alignment == 0x10000 && descriptor->flags_and_padding[0] == 1 &&
        descriptor->capacity > 0 && descriptor->capacity < MORPH_HEAP_BYTES) {
        MorphHeapDescriptor local = *descriptor;
        local.capacity = MORPH_HEAP_BYTES;
        rs_log("OrbiSkate: morph_pool: heap at +0x%lx: %lu -> %lu bytes", (unsigned long)(caller - g_base),
               (unsigned long)descriptor->capacity, (unsigned long)local.capacity);
        return original(self, &local);
    }
#endif
    // Unknown callers and already larger heaps keep the game's own descriptor.
    rs_log("OrbiSkate: morph_pool: heap at +0x%lx left as is (%lu bytes)",
           (unsigned long)((uintptr_t)__builtin_return_address(0) - g_base),
           (unsigned long)(descriptor ? descriptor->capacity : 0));
    return original(self, descriptor);
}

void hook_morph_pool(void) {
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x98  (20 bytes, no RIP use)
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x98, 0x00, 0x00, 0x00};
    install_logging_hook("morph_pool", "morph_heap_ctor", &g_ctor_detour, (void *)morph_heap_ctor_hook, displaced,
                         sizeof(displaced), &g_ctor_installed);
}
