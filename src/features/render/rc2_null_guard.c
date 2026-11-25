// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/render/rc2_null_guard.h"

// rc2_null_guard: at the end of each frame, rs_rc2_copy_blocks(frame, cmdlist, out) copies the 32-byte resource descriptors
// (T#/V#) and 16-byte sampler descriptors (S#) a command list collected for its bindless draws into the frame's GPU tables.
// Each entry is resource->vfunc[+0x30](), stored when the resource was bound (IDA rs_rc2_bind_descriptor, 0x68fcf60). A bound
// resource with no descriptor leaves a NULL entry and the copy reads address 0 (bedroom custom map, rip e+0x9d224). The hook
// points such entries at a zeroed descriptor first (on GCN an all-zero T#/S# reads as zero) and logs where they were.
// notes/re/mods_custom_map_shaders.md
// ponytail: hides the resource that has no descriptor, it does not find it; the log names the command list only.

typedef struct Rc2PtrNode {
    const void **ptrs;
    uint32_t count;
    uint32_t unused; // high half of the qword the copy reads as the count
    struct Rc2PtrNode *next;
} Rc2PtrNode;

typedef uint64_t (*copy_blocks_fn)(void *frame, void *cmdlist, void *out);
static Detour g_copy_detour;
static volatile int g_copy_installed;
static _Alignas(64) const uint8_t g_null_descriptor[32]; // vmovntdqa needs 16-byte alignment
static volatile uint32_t g_fixed, g_skipped;

// Offsets read in rs_rc2_copy_blocks (IDA 0x49cff0): resource list at cmdlist+0x210, sampler list at +0x218, their totals at
// +0x170/+0x178; frame+0x210 is the device, whose byte +0xb9 picks the GPU (AsyncCopy) path instead of the CPU loop.
static void patch_list(void *frame, void *cmdlist, unsigned off, const char *kind, uintptr_t caller) {
    unsigned node_index = 0;
    for (Rc2PtrNode *n = *(Rc2PtrNode **)((uint8_t *)cmdlist + off); n; n = n->next, node_index++) {
        for (uint32_t i = 0; i < n->count; i++) {
            if (n->ptrs[i])
                continue;
            const uint8_t *device = *(const uint8_t **)((uint8_t *)frame + 0x210);
            if (device && device[0xb9]) {
                // The GPU copies from these pointers: our descriptor is not GPU memory, leave the entry to the game.
                if (__atomic_fetch_add(&g_skipped, 1, __ATOMIC_RELAXED) < 4)
                    rs_log("OrbiSkate: rc2_null_guard: NULL %s descriptor on the AsyncCopy path, left (cmdlist %p)", kind, cmdlist);
                continue;
            }
            n->ptrs[i] = g_null_descriptor;
            uint32_t k = __atomic_fetch_add(&g_fixed, 1, __ATOMIC_RELAXED);
            if (k < 16 || (k & 0x3ff) == 0)
                rs_log("OrbiSkate: rc2_null_guard: NULL %s descriptor #%u: cmdlist %p node %u entry %u of %u (list total %u),"
                       " neighbours %p %p, caller e+0x%lx",
                       kind, k + 1, cmdlist, node_index, i, n->count,
                       *(uint32_t *)((uint8_t *)cmdlist + (off == 0x210 ? 0x170 : 0x178)), i ? n->ptrs[i - 1] : NULL,
                       i + 1 < n->count ? n->ptrs[i + 1] : NULL,
                       (unsigned long)(caller - g_base));
        }
    }
}

static uint64_t copy_blocks_hook(void *frame, void *cmdlist, void *out) {
    if (frame && cmdlist) {
        const uintptr_t caller = (uintptr_t)__builtin_return_address(0);
        patch_list(frame, cmdlist, 0x210, "resource", caller);
        patch_list(frame, cmdlist, 0x218, "sampler", caller);
    }
    return ((copy_blocks_fn)g_copy_detour.StubPtr)(frame, cmdlist, out);
}

void hook_rc2_null_guard(void) {
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x68  (17 bytes, no RIP use)
    static const uint8_t displaced[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                          0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x68};
    install_logging_hook("rc2_null_guard", "rc2_copy_blocks", &g_copy_detour, (void *)copy_blocks_hook, displaced,
                         sizeof(displaced), &g_copy_installed);
}
