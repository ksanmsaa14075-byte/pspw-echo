// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// local_entitlements=1: ReSkate has_entitlement_hook (Extension/Profile/local_profile_runtime.cpp). A saved entitlement
// answers from the save database; any other one is the game's (an empty list offline). notes/re/profile_entitlements.md
// Versions without a has_entitlement site: install_logging_hook logs it and hooks nothing.
typedef uint8_t (*has_entitlement_fn)(uint64_t manager, const char *const *id);
static Detour g_has_detour;
static volatile int g_has_installed;

static uint8_t has_entitlement_hook(uint64_t manager, const char *const *id) {
    char text[64];
    read_cstr(id ? (uint64_t)*id : 0, text, sizeof(text));
    int saved = text[0] ? save_db_entitlement(text) : -1;
    if (saved >= 0) {
        static volatile uint32_t logged;
        if (__sync_add_and_fetch(&logged, 1) <= 40)
            rs_log("OrbiSkate: [+%lu ms] entitlement '%s': saved, owned %d", elapsed_ms(), text, saved);
        return (uint8_t)saved;
    }
    // ReSkate: the native lookup dereferences the manager without a null guard.
    return manager ? ((has_entitlement_fn)g_has_detour.StubPtr)(manager, id) : 0;
}

void hook_has_entitlement(void) {
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x28  (17 bytes, no RIP use)
    static const uint8_t displaced[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                          0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x28};
    install_logging_hook("local_entitlements", "has_entitlement", &g_has_detour, (void *)has_entitlement_hook,
                         displaced, sizeof(displaced), &g_has_installed);
}
