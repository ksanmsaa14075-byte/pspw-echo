// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/render/resource_lookup_probe.h"

// resource_lookup_probe: diagnostic and guard for the Skate3Improved render crash. sub_7974E20 (rs_render_build_effect) calls the
// named render-resource lookup (IDA sub_780E0B0: djb2 of the name string in the a1+0x224 table, returns 0 when the name is absent)
// and dereferences the result with no NULL check, faulting at e+0x7575261 (vmovss xmm0, [rax+0C0h] with rax == 0) when the name is
// missing. The hook forwards the real lookup unchanged; when it returns 0 to a caller inside sub_7974E20 it logs the missing name
// (that names the resource Skate3Improved lacks, e.g. the traffic mesh veh_sedan_2020_us_00_mesh) and, with render_null_sub on,
// returns a stand-in resource entry instead of 0. The caller reads it as (entry[0] & ~6), optionally indirected on bit 2: a two-word
// entry pointing at a zeroed object makes that resolve to the zeroed object, so rs_render_build_effect reads a zero scale (object
// +0xB0/+0xC0) and a zero effect template (+0x40) and finishes on its no-effect path — the vehicle/effect renders degenerate
// instead of faulting. The stand-in is read-only and shared (constant after init). notes/re/render_resource_lookup.md

#if defined(ADDR_RESLOOKUP_CALLER_LO)

#include <xmmintrin.h>

typedef uint64_t (*lookup_fn)(uint64_t a1, const uint8_t *name, __m128 a3);
static Detour g_detour;
static volatile int g_installed;
static volatile uint32_t g_hits;

// Stand-in for a missing resource. fake_object is zeroed and 16-aligned (low bits clear, so the caller's `& ~6` and bit-2
// indirection test both see a plain pointer). It needs at least 0xC4 bytes for the +0xC0 read; 256 covers that and +0x40.
static _Alignas(16) uint64_t fake_object[32];
static uint64_t fake_entry[2]; // [0] = &fake_object, set at install time (address casts are not constant initializers)

static uint64_t resource_lookup_hook(uint64_t a1, const uint8_t *name, __m128 a3) {
    uint64_t r = ((lookup_fn)g_detour.StubPtr)(a1, name, a3);
    if (!r) {
        uintptr_t caller = (uintptr_t)__builtin_return_address(0) - g_base;
        if (caller >= ADDR_RESLOOKUP_CALLER_LO && caller < ADDR_RESLOOKUP_CALLER_HI) {
            uint32_t k = __atomic_fetch_add(&g_hits, 1, __ATOMIC_RELAXED);
            int sub = cfg_enabled("render_null_sub");
            if (k < 32) {
                char buf[128];
                read_cstr((uint64_t)(uintptr_t)name, buf, sizeof(buf));
                rs_log("OrbiSkate: resource_lookup_probe: miss #%u '%s' caller e+0x%lx%s", k + 1, buf,
                       (unsigned long)caller, sub ? " -> stand-in" : "");
            }
            if (sub)
                return (uint64_t)(uintptr_t)fake_entry;
        }
    }
    return r;
}

void hook_resource_lookup_probe(void) {
    fake_entry[0] = (uint64_t)(uintptr_t)fake_object;
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x28  (17 bytes, no RIP use)
    static const uint8_t displaced[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                          0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x28};
    install_logging_hook("resource_lookup_probe", "render_resource_lookup", &g_detour, (void *)resource_lookup_hook, displaced,
                         sizeof(displaced), &g_installed);
}

#else
void hook_resource_lookup_probe(void) { rs_log("OrbiSkate: resource_lookup_probe: no address for this game version"); }
#endif
