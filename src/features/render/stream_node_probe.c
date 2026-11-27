// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/render/stream_node_probe.h"

// stream_probe: the render-stream hang parks every job thread except one, which spins in rs_stream_texture_node
// (IDA 0x78b5410, Job2 sampled there at the crash8 watchdog trap). That function processes one texture streaming node per
// call and returns 0 when its resource is not resident, so the node is reprocessed; a resource that never becomes resident
// (a missing geometry/mip chunk) is reprocessed without end and the game's frame watchdog trips.
//
// The probe forwards the function unchanged and counts calls per resource pointer. In a healthy frame each node is touched
// about once; in the hung frame one node is reprocessed millions of times while the rest stop, so the highest count at the
// hang names the livelocking resource. crash.c calls stream_probe_dump() from the hang watchdog path.
// notes/re/render_stream_texture_node.md
// ponytail: approximate counts under concurrency (two job threads may both call it); the livelocker's count dwarfs the noise.

// Node geometry, read in rs_stream_texture_node: node = mgr + 88*idx + 164968 (0x28468); resource ptr at node+16 (0x28478);
// flag byte at node+15 (0x28477, its sign bit selects the other processor class, rs_stream_mesh_node / sub_78B58F0).
#define NODE_STRIDE 88u
#define NODE_BASE 164968u
#define NODE_RES 16u
#define NODE_FLAG 15u

typedef uint64_t (*stream_node_fn)(void *mgr, uint32_t idx, uint32_t a3, uint8_t a4, void *a5);
static Detour g_detour;
static volatile int g_installed;

// Open-addressed count table. A full table just stops counting new resources: the livelocker is already in once it spins.
#define SLOTS 4096u
static struct {
    void *res;
    uint64_t count;
    uint32_t idx;
    uint8_t flag;
} g_tab[SLOTS];

static uint64_t stream_node_hook(void *mgr, uint32_t idx, uint32_t a3, uint8_t a4, void *a5) {
    uintptr_t node = (uintptr_t)mgr + (uintptr_t)NODE_STRIDE * idx + NODE_BASE;
    void *res = NULL;
    uint8_t flag = 0;
    if (readable(node + NODE_RES, 8, NULL, NULL))
        res = *(void **)(node + NODE_RES);
    if (readable(node + NODE_FLAG, 1, NULL, NULL))
        flag = *(uint8_t *)(node + NODE_FLAG);
    if (res) {
        uint32_t h = (uint32_t)(((uintptr_t)res >> 4) & (SLOTS - 1));
        for (uint32_t i = 0; i < SLOTS; i++, h = (h + 1) & (SLOTS - 1)) {
            void *cur = __atomic_load_n(&g_tab[h].res, __ATOMIC_RELAXED);
            if (cur == res) {
                __atomic_fetch_add(&g_tab[h].count, 1, __ATOMIC_RELAXED);
                break;
            }
            if (!cur) {
                void *expect = NULL;
                if (__atomic_compare_exchange_n(&g_tab[h].res, &expect, res, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
                    g_tab[h].idx = idx;
                    g_tab[h].flag = flag;
                    __atomic_fetch_add(&g_tab[h].count, 1, __ATOMIC_RELAXED);
                    break;
                }
                if (expect == res) { // lost the race to another thread inserting the same resource
                    __atomic_fetch_add(&g_tab[h].count, 1, __ATOMIC_RELAXED);
                    break;
                }
                // a different resource took this slot: keep probing
            }
        }
    }
    return ((stream_node_fn)g_detour.StubPtr)(mgr, idx, a3, a4, a5);
}

// Called from the hang watchdog path (crash.c). Logs the highest-count resources: the one reprocessed without end is the
// livelock. The vtable offset names its class in IDA; the first qwords expose an embedded chunk GUID to cross-check against
// the merge drop list. Destructive (zeroes each entry it prints) — the hang path runs once.
void stream_probe_dump(void) {
    if (!g_installed)
        return;
    rs_log("OrbiSkate: stream_probe: top reprocessed texture nodes at the hang (count / resource / vtable / node idx / flag):");
    for (int top = 0; top < 8; top++) {
        uint32_t best = SLOTS;
        uint64_t bestc = 0;
        for (uint32_t i = 0; i < SLOTS; i++)
            if (g_tab[i].res && g_tab[i].count > bestc) {
                bestc = g_tab[i].count;
                best = i;
            }
        if (best == SLOTS)
            break;
        void *res = g_tab[best].res;
        uint64_t vt = 0;
        if (readable((uintptr_t)res, 8, NULL, NULL))
            vt = *(uint64_t *)res;
        rs_log("OrbiSkate: stream_probe:  #%d count %lu res %p vtable e+0x%lx idx %u flag 0x%02x", top + 1,
               (unsigned long)bestc, res, (unsigned long)(vt > g_base ? vt - g_base : vt), g_tab[best].idx,
               g_tab[best].flag);
        if (top == 0 && readable((uintptr_t)res, 64, NULL, NULL)) {
            const uint64_t *q = (const uint64_t *)res;
            rs_log("OrbiSkate: stream_probe:  #1 bytes %016lx %016lx %016lx %016lx %016lx %016lx %016lx %016lx",
                   (unsigned long)q[0], (unsigned long)q[1], (unsigned long)q[2], (unsigned long)q[3],
                   (unsigned long)q[4], (unsigned long)q[5], (unsigned long)q[6], (unsigned long)q[7]);
        }
        g_tab[best].res = NULL; // don't pick it again
    }
}

void hook_stream_node_probe(void) {
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x88  (20 bytes, no RIP use; the 48 8b 05 that follows is RIP-relative)
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x88, 0x00, 0x00, 0x00};
    install_logging_hook("stream_probe", "stream_texture_node", &g_detour, (void *)stream_node_hook, displaced,
                         sizeof(displaced), &g_installed);
}
