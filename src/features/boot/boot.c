// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// Experimental (option C): make sceNpGetAccountIdA(userId, &id) succeed with a fake id. Overwrites the first 10 bytes of the
// import stub with `mov qword [rsi], imm32 ; xor eax, eax ; ret`.
void patch_np_account_id(void) {
    uint8_t patch[10] = {0x48, 0xc7, 0x06, 0, 0, 0, 0, 0x31, 0xc0, 0xc3};
    uint32_t id = RS_FAKE_NP_ACCOUNT_ID;
    memcpy(&patch[3], &id, sizeof(id)); // imm32, sign-extended to 64 bits (id < 0x80000000)
    uintptr_t stub = g_base + ADDR_NP_GET_ACCOUNT_ID_A_STUB;
    apply_patch("patch_np", "patch_np", stub, ADDR_NP_GET_ACCOUNT_ID_A_STUB_BYTES,
                sizeof(ADDR_NP_GET_ACCOUNT_ID_A_STUB_BYTES), stub, patch, sizeof(patch));
}

// Experimental (option B): `je` -> `jmp` after the allocation of the login manager in rs_backend_services_ctor, as if the
// allocation had failed (no constructor, null service registered).
void patch_login_manager(void) {
    uintptr_t ctx = g_base + ADDR_LOGIN_ALLOC_CONTEXT;
    const uint8_t patch[1] = {0xeb};
    apply_patch("patch_login", "patch_login", ctx + ADDR_LOGIN_ALLOC_JE_INDEX,
                ADDR_LOGIN_ALLOC_CONTEXT_BYTES, sizeof(ADDR_LOGIN_ALLOC_CONTEXT_BYTES), ctx, patch, sizeof(patch));
}

// Experimental: force the Flow callable getIsOnlineEnabled to false. The four adapters store the constant `true`:
//   adapters A/B   (+0x68): c6 07 01 c3            mov byte [rdi],1 ; ret      -> imm8 at offset 2
//   adapters args  (+0x50): 48 8b 06 c6 00 01 c3   mov rax,[rsi]; mov byte [rax],1 ; ret -> imm8 at offset 5
// Each is patched only if its 32 bytes (ADDR_SITES) match. notes/re/global_offline_online_enabled.md section 2.
void patch_flow(void) {
    static const struct {
        const char *site;
        unsigned imm_offset;
    } targets[] = {
        // The 32-byte windows of the args adapters overlap the +0x68 adapters 16 bytes further: patch the args first.
        {"flow_adapter_args_a", 5},
        {"flow_adapter_args_b", 5},
        {"flow_adapter_a", 2},
        {"flow_adapter_b", 2},
    };
    if (!cfg_enabled("patch_flow")) {
        rs_log("OrbiSkate: patch_flow disabled (patch_flow=0)");
        return;
    }
    const uint8_t zero[1] = {0x00};
    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); i++) {
        const AddrSite *site = find_site(targets[i].site);
        if (!site)
            continue;
        uintptr_t at = g_base + site->offset;
        apply_patch(targets[i].site, "patch_flow", at + targets[i].imm_offset, site->bytes, site->length, at,
                    zero, sizeof(zero));
    }
}

// patch_readiness=1: ReSkate's character readiness, `if (p && p[0x99]) return 1; return !OnlineEnabled();`, is always
// true offline. On PS4 the `!OnlineEnabled()` part is folded to 0 (notes/re/global_offline_online_enabled.md, site
// "character readiness"), so make the 3 copies answer 1: the native returns it, the two Flow adapters store it.
void patch_readiness(void) {
    static const uint8_t ret1[] = {0xb0, 0x01, 0xc3};                              // mov al,1; ret
    static const uint8_t args1[] = {0x48, 0x8b, 0x06, 0xc6, 0x00, 0x01, 0xc3};    // mov rax,[rsi]; mov byte [rax],1; ret
    static const uint8_t out1[] = {0xc6, 0x07, 0x01, 0xc3};                        // mov byte [rdi],1; ret
    static const struct {
        const char *site;
        const uint8_t *patch;
        size_t len;
    } targets[] = {
        {"character_readiness_native", ret1, sizeof(ret1)},
        {"character_readiness_args", args1, sizeof(args1)},
        {"character_readiness_out", out1, sizeof(out1)},
    };
    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); i++) {
        const AddrSite *site = find_site(targets[i].site);
        if (!site)
            continue;
        uintptr_t at = g_base + site->offset;
        apply_patch(targets[i].site, "patch_readiness", at, site->bytes, site->length, at, targets[i].patch, targets[i].len);
    }
}

// async_prepare=1: ReSkate's async prepare character, "Missing DingoAmpCharacterLoadout" -> success when OnlineEnabled is false.
// On PC offline the AMP services are not registered, so the loadout is missing; on PS4 they are, so the loadout object exists
// but is never ready (+0x98) and the native waits for AMP. Send the three branches to the game's own success path 0x02ef04d4
// (notes/re/global_offline_online_enabled.md, site "async prepare character").
void patch_async_prepare(void) {
    static const uint8_t je_backend[6] = {0x0f, 0x84, 0x1e, 0x00, 0x00, 0x00}; // 0x02ef04b0: je 0x02ef04d4
    static const uint8_t je_loadout[6] = {0x0f, 0x84, 0x0d, 0x00, 0x00, 0x00}; // 0x02ef04c1: je 0x02ef04d4
    static const uint8_t nop6[6] = {0x66, 0x0f, 0x1f, 0x44, 0x00, 0x00};        // 0x02ef04ce: fall through to 0x02ef04d4
    static const struct {
        const char *site;
        const uint8_t *patch;
    } targets[] = {
        {"async_prepare_je_backend", je_backend},
        {"async_prepare_je_loadout", je_loadout},
        {"async_prepare_je_pending", nop6},
    };
    const AddrSite *fn = find_site("async_prepare_character");
    if (cfg_enabled("async_prepare") &&
        (!fn || memcmp((const void *)(g_base + fn->offset), fn->bytes, fn->length) != 0)) {
        rs_log("OrbiSkate: async_prepare: function bytes MISMATCH, nothing patched");
        return;
    }
    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); i++) {
        const AddrSite *site = find_site(targets[i].site);
        if (!site)
            continue;
        uintptr_t at = g_base + site->offset;
        apply_patch(targets[i].site, "async_prepare", at, site->bytes, site->length, at, targets[i].patch, 6);
    }
}

typedef void (*async_prepare_fn)(uint64_t, uint64_t);
static Detour g_async_detour;
static volatile int g_async_hook_installed;
static void async_prepare_hook(uint64_t a1, uint64_t a2) {
    static volatile uint32_t calls;
    uint32_t n = __sync_add_and_fetch(&calls, 1);
    if (n <= 10)
        rs_log("OrbiSkate: [+%lu ms] async_prepare: rs_flow_async_prepare_character call #%u from Ghidra 0x%lx", elapsed_ms(), n,
               (unsigned long)ghidra((uint64_t)__builtin_return_address(0)));
    ((async_prepare_fn)g_async_detour.StubPtr)(a1, a2);
}

void hook_async_prepare(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; sub rsp,0xa8  (20 bytes, no RIP use)
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xa8, 0x00, 0x00, 0x00};
    install_logging_hook("log_async_prepare", "async_prepare_character", &g_async_detour, (void *)async_prepare_hook, displaced,
                         sizeof(displaced), &g_async_hook_installed);
}

// Observe-only hook on RimeLoadScreen exit (load-in / travel / quit), probe_load_screen_exit. Logs the first exit only.
static Detour g_load_exit_detour;
static volatile int g_load_exit_hook_installed;
static void load_screen_exit_hook(void) {
    static volatile int logged;
    if (__sync_bool_compare_and_swap(&logged, 0, 1))
        rs_log("OrbiSkate: [+%lu ms] RimeLoadScreen exited (load-in / travel / quit)", elapsed_ms());
}

void hook_load_screen_exit(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; sub rsp,0x68 (17 bytes, no RIP use)
    static const uint8_t displaced[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x68};
    install_logging_hook("probe_load_screen_exit", "load_screen_exit", &g_load_exit_detour, (void *)load_screen_exit_hook, displaced,
                         sizeof(displaced), &g_load_exit_hook_installed);
}
