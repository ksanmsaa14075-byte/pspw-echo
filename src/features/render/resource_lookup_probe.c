// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/render/resource_lookup_probe.h"

// resource_lookup_probe: read-only diagnostic for the Skate3Improved render crash. sub_7974E20 calls the named render-resource
// lookup (IDA sub_780E0B0: djb2 of the name string in the a1+0x224 table, returns 0 when the name is absent) and dereferences the
// result with no NULL check, faulting at e+0x7575261 (vmovss xmm0, [rax+0C0h] with rax == 0) when the name is missing. The probe
// hooks the lookup, forwards it unchanged, and when it returns 0 to a caller inside sub_7974E20 logs the missing name. That names
// the resource Skate3Improved lacks, so we can tell an EBX we could substitute (like the emitter-graph hang fix) from raw GPU
// shader bytecode that cannot be. Hooks nothing else, patches nothing. notes/re/render_resource_lookup.md
// ponytail: diagnostic only; delete once the missing names are known and the fix (or dead-end) is decided.

#if defined(ADDR_RESLOOKUP_CALLER_LO)

#include <xmmintrin.h>

typedef uint64_t (*lookup_fn)(uint64_t a1, const uint8_t *name, __m128 a3);
static Detour g_detour;
static volatile int g_installed;
static volatile uint32_t g_hits;

static uint64_t resource_lookup_hook(uint64_t a1, const uint8_t *name, __m128 a3) {
    uint64_t r = ((lookup_fn)g_detour.StubPtr)(a1, name, a3);
    if (!r) {
        uintptr_t caller = (uintptr_t)__builtin_return_address(0) - g_base;
        if (caller >= ADDR_RESLOOKUP_CALLER_LO && caller < ADDR_RESLOOKUP_CALLER_HI) {
            uint32_t k = __atomic_fetch_add(&g_hits, 1, __ATOMIC_RELAXED);
            if (k < 32) {
                char buf[128];
                read_cstr((uint64_t)(uintptr_t)name, buf, sizeof(buf));
                rs_log("OrbiSkate: resource_lookup_probe: miss #%u '%s' caller e+0x%lx", k + 1, buf, (unsigned long)caller);
            }
        }
    }
    return r;
}

void hook_resource_lookup_probe(void) {
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x28  (17 bytes, no RIP use)
    static const uint8_t displaced[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                          0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x28};
    install_logging_hook("resource_lookup_probe", "render_resource_lookup", &g_detour, (void *)resource_lookup_hook, displaced,
                         sizeof(displaced), &g_installed);
}

#else
void hook_resource_lookup_probe(void) { rs_log("OrbiSkate: resource_lookup_probe: no address for this game version"); }
#endif
