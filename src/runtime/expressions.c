// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/throwdowns/probe.h"

typedef void (*execute_expression_fn)(uint64_t, uint32_t);
typedef void (*execute_profiled_expression_fn)(uint64_t, uint32_t, uint64_t);
static Detour g_expr_detour, g_expr_profiled_detour;
volatile int g_expr_hook_installed, g_expr_profiled_hook_installed;
// local_triggers=1: ReSkate local_entitlement_trigger_runtime. The two EntitlementTrigger graphs (bus stops) need
// "connected" and "profile_save ready" (hash 0x65e228bd); offline both are false and the graphs stay idle. While one of
// these two exact graphs runs, the two Flow natives answer true; everything else gets the native answer. On PS4 the
// natives' adapters inline the test, so their pointers in the native records are replaced (data, checked first).
// The running expression is found per thread: execute_expression records its VM under the thread pointer (fs:0).
// notes/re/progression_entitlement_triggers.md
#define RS_EXPR_SLOTS 128
static struct {
    volatile uint64_t thread, vm;
} g_running_expression[RS_EXPR_SLOTS];
volatile int g_track_expressions;

static uint64_t thread_pointer(void) {
    uint64_t t;
    __asm__ volatile("mov %%fs:0, %0" : "=r"(t));
    return t;
}

// Slot of the calling thread (claimed on first use), NULL if the table is full.
volatile uint64_t *expression_slot(void) {
    uint64_t t = thread_pointer();
    for (uint32_t i = 0, h = (uint32_t)(t >> 6); i < RS_EXPR_SLOTS; i++) {
        uint32_t s = (h + i) % RS_EXPR_SLOTS;
        if (g_running_expression[s].thread == t ||
            (!g_running_expression[s].thread && __sync_bool_compare_and_swap(&g_running_expression[s].thread, 0, t)))
            return &g_running_expression[s].vm;
    }
    return NULL;
}

static void execute_expression_hook(uint64_t vm, uint32_t pc) {
    starter_from_expression(vm, pc);
    unlock_neighborhood_boundary(vm, pc);
    trace_expression(vm, pc);
    throwdown_probe_expression(vm);
    gameplay_note_expression(vm, 0);
    volatile uint64_t *slot = g_track_expressions ? expression_slot() : NULL;
    uint64_t previous = slot ? *slot : 0;
    if (slot)
        *slot = vm;
    travel_from_expression(vm, 0);
    ((execute_expression_fn)g_expr_detour.StubPtr)(vm, pc);
    deliver_challenge_completion(vm, pc);
    travel_from_expression(vm, 1);
    gameplay_note_expression(vm, 1);
    if (slot)
        *slot = previous;
}

static void execute_profiled_expression_hook(uint64_t vm, uint32_t pc, uint64_t profiler) {
    starter_from_expression(vm, pc);
    unlock_neighborhood_boundary(vm, pc);
    trace_expression(vm, pc);
    throwdown_probe_expression(vm);
    gameplay_note_expression(vm, 0);
    volatile uint64_t *slot = g_track_expressions ? expression_slot() : NULL;
    uint64_t previous = slot ? *slot : 0;
    if (slot)
        *slot = vm;
    travel_from_expression(vm, 0);
    ((execute_profiled_expression_fn)g_expr_profiled_detour.StubPtr)(vm, pc, profiler);
    deliver_challenge_completion(vm, pc);
    travel_from_expression(vm, 1);
    gameplay_note_expression(vm, 1);
    if (slot)
        *slot = previous;
}

void hook_expressions(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; push rax  (14 bytes, no RIP use)
    static const uint8_t plain[14] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x50};
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; sub rsp,0x18  (17 bytes, no RIP use)
    static const uint8_t profiled[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                         0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x18};
    const AddrSite *site = find_site("init_starter_loadout");
    if (cfg_enabled("starter_loadout") &&
        (!readable(g_base + site->offset, site->length, NULL, NULL) ||
         memcmp((const void *)(g_base + site->offset), site->bytes, site->length) != 0 ||
         stall_u32(g_base + ADDR_EMPTY_ARRAY - 4) != 0)) {
        rs_log("OrbiSkate: starter_loadout: rs_init_starter_loadout bytes or empty array MISMATCH, nothing hooked");
        return;
    }
    install_logging_hook("starter_loadout", "execute_expression", &g_expr_detour, (void *)execute_expression_hook, plain,
                         sizeof(plain), &g_expr_hook_installed);
    install_logging_hook("starter_loadout", "execute_profiled_expression", &g_expr_profiled_detour,
                         (void *)execute_profiled_expression_hook, profiled, sizeof(profiled), &g_expr_profiled_hook_installed);
}
