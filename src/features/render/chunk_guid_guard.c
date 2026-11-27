// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/render/chunk_guid_guard.h"

// chunk_guid_guard: rs_chunk_guid_lookup (IDA 0x7cd4c70) hash-looks-up a 16-byte chunk GUID (a2[0..3]) in the stream
// manager. Its while(1) has no not-found exit: it open-addresses a WORD index table (v5+4600), resolving each slot via the
// resolver vfunc at +0xC8 of *(v5+2248) and comparing the 4 dwords. On PS4 a dropped chunk's GUID is not registered, so the
// loop either spins (the crash8 hang) or the resolver returns a garbage index and the compare faults (segfault at
// e+0x7cd4d59, both via rs_stream_texture_node). One bug, two symptoms.
//
// The guard replays the same probe, bounded to the table size and with every dereference checked. A present GUID is found
// (and the original runs unchanged); an absent GUID logs its value and returns 0 — the same empty sentinel the function
// itself returns when v5 == 0, which its callers already handle. notes/re/render_chunk_guid_lookup.md
// ponytail: the found path probes once here and again in the original; break-on-match keeps the common case to 1-2 slots.
// If this hot path costs too much, replicate the original's packed return instead of calling it.

typedef uint64_t (*lookup_fn)(uint64_t a1, uint32_t *a2, uint32_t a3, uint64_t a4, uint32_t a5);
typedef uint32_t *(*resolve_fn)(uint64_t obj, uint64_t word);
static Detour g_detour;
static volatile int g_installed;
static volatile uint32_t g_misses;

static uint64_t lookup_hook(uint64_t a1, uint32_t *a2, uint32_t a3, uint64_t a4, uint32_t a5) {
    uint64_t v5 = 0;
    uintptr_t slot = a1 + 32ull * ((a3 >> 16) & 0xffff) + 984;
    if (readable(slot, 8, NULL, NULL))
        v5 = *(uint64_t *)slot & ~3ull;

    // Replay the probe only when every field is readable; otherwise forward and let the game handle it.
    if (v5 && a2 && readable((uintptr_t)a2, 16, NULL, NULL) && readable(v5 + 2348, 4, NULL, NULL) &&
        readable(v5 + 2248, 8, NULL, NULL) && readable(v5 + 4600, 8, NULL, NULL)) {
        uint32_t tmp = *(uint32_t *)(v5 + 2348);
        uint32_t cap = tmp + (tmp >> 1);
        if (cap < 0x11)
            cap = 16;
        uint32_t mask = 1;
        while (mask < cap)
            mask <<= 1;
        mask -= 1;
        uint64_t obj = *(uint64_t *)(v5 + 2248);
        uint64_t idxtab = *(uint64_t *)(v5 + 4600);
        if (obj && idxtab && readable(obj, 8, NULL, NULL)) {
            uint64_t vtbl = *(uint64_t *)obj;
            if (readable(vtbl + 200, 8, NULL, NULL)) {
                resolve_fn resolve = (resolve_fn)*(uint64_t *)(vtbl + 200);
                uint32_t v6 = a2[0];
                uint32_t step = (a2[0] & 0x3E) | 1;
                int found = 0;
                for (uint32_t i = 0; i <= mask; i++) {
                    uint32_t v10 = mask & v6;
                    uintptr_t wp = idxtab + 2ull * v10;
                    if (!readable(wp, 2, NULL, NULL))
                        break;
                    uint32_t *v12 = resolve(obj, *(uint16_t *)wp);
                    if (v12 && readable((uintptr_t)v12, 16, NULL, NULL) && v12[0] == a2[0] && v12[1] == a2[1] &&
                        v12[2] == a2[2] && v12[3] == a2[3]) {
                        found = 1;
                        break;
                    }
                    v6 = step + v10;
                }
                if (!found) {
                    uint32_t k = __atomic_fetch_add(&g_misses, 1, __ATOMIC_RELAXED);
                    if (k < 64) {
                        const uint8_t *b = (const uint8_t *)a2;
                        rs_log("OrbiSkate: chunk_guid_guard: miss #%u GUID %08x %08x %08x %08x (bytes "
                               "%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x), returned not-found",
                               k + 1, a2[0], a2[1], a2[2], a2[3], b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8],
                               b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
                    }
                    return 0;
                }
            }
        }
    }
    return ((lookup_fn)g_detour.StubPtr)(a1, a2, a3, a4, a5);
}

void hook_chunk_guid_guard(void) {
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x18  (17 bytes, no RIP use; the c1 ea 10 that follows is shr edx,0x10)
    static const uint8_t displaced[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                          0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x18};
    install_logging_hook("chunk_guid_guard", "chunk_guid_lookup", &g_detour, (void *)lookup_hook, displaced,
                         sizeof(displaced), &g_installed);
}
