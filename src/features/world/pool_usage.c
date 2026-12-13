// SPDX-License-Identifier: GPL-3.0-or-later
//
// World pool usage: ReSkate Extension/World/world_pool_usage.cpp, entity slots only. The page allocator hook records each
// EntityBus snapshot; the client tick reads one snapshot per tick for its highest entity slot in use (the top non-zero
// entry, pages read top down) and, once all are read, logs each new high by a sixteenth of the game's 131,072 slots and
// when it reaches them: past that, a slot lands in the snapshot's bookkeeping block (notes/re/world_entity_pages.md).
// Read-only. The high starts again with each level, so a level's own peak is logged even below an earlier one.

#include "core/common.h"
#include "features/world/pool_usage.h"
#include "runtime/client_tick.h"

#define POOL_PAGES 128
#define POOL_PAGE_ENTRIES 1024
#define POOL_SLOTS (POOL_PAGES * POOL_PAGE_ENTRIES)
#define POOL_SNAPSHOTS 64
#define POOL_OWNER_SNAPSHOTS 0x60 // owner: snapshot pointers, by the allocator's index byte

typedef void (*alloc_fn)(uint64_t owner, const uint8_t *index);
static Detour g_detour;
static volatile int g_installed;
static volatile uint64_t g_snapshots[POOL_SNAPSHOTS];
static volatile uint32_t g_next;

static void alloc_hook(uint64_t owner, const uint8_t *index) {
    uint8_t i = *index;
    ((alloc_fn)g_detour.StubPtr)(owner, index);
    uint64_t snap = *(volatile uint64_t *)(owner + POOL_OWNER_SNAPSHOTS + 8ull * i);
    if (!snap)
        return;
    for (int k = 0; k < POOL_SNAPSHOTS; k++)
        if (g_snapshots[k] == snap)
            return;
    g_snapshots[__sync_fetch_and_add(&g_next, 1) % POOL_SNAPSHOTS] = snap; // the oldest goes when all are taken
}

void hook_pool_usage(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; push rax  (14 bytes, no RIP use)
    static const uint8_t displaced[14] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x50};
    install_logging_hook("pool_usage", "entity_page_alloc", &g_detour, (void *)alloc_hook, displaced, sizeof(displaced),
                         &g_installed);
}

// Highest slot in use in one snapshot, 0 if unreadable. One region query covers the pages that share the last one's region.
static uint32_t snapshot_peak(uint64_t snap) {
    void *s = NULL, *e = NULL;
    if (!readable(snap, POOL_PAGES * 8, NULL, NULL))
        return 0;
    for (int p = POOL_PAGES - 1; p >= 0; p--) {
        uint64_t page = ((const volatile uint64_t *)snap)[p];
        if (!page)
            continue;
        if ((page < (uint64_t)s || page + POOL_PAGE_ENTRIES * 8 > (uint64_t)e) && !readable(page, POOL_PAGE_ENTRIES * 8, &s, &e))
            continue;
        for (int k = POOL_PAGE_ENTRIES - 1; k >= 0; k--)
            if (((const volatile uint64_t *)page)[k])
                return (uint32_t)(p * POOL_PAGE_ENTRIES + k + 1);
    }
    return 0;
}

void pool_usage_tick(void) {
    static int cursor, ready;
    static uint32_t most, said;
    if (!g_installed)
        return;
    if (g_world_ready != ready) { // a new level: its own peak
        ready = g_world_ready;
        said = 0;
    }
    uint64_t snap = g_snapshots[cursor];
    if (snap) {
        uint32_t v = snapshot_peak(snap);
        if (v > most)
            most = v;
    }
    if (++cursor < POOL_SNAPSHOTS)
        return;
    cursor = 0;
    uint32_t v = most;
    most = 0;
    if (v <= said || (v < said + POOL_SLOTS / 16 && (v >= POOL_SLOTS) == (said >= POOL_SLOTS)))
        return;
    said = v;
    rs_log("OrbiSkate: [+%lu ms] pool_usage: entity slots %u of the game's %u (%u%%)%s", elapsed_ms(), v, POOL_SLOTS,
           v * 100u / POOL_SLOTS, v >= POOL_SLOTS ? ": FULL, the next slot overwrites a snapshot's bookkeeping" : "");
}
