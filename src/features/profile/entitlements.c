// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// local_entitlements=1: ReSkate has_entitlement_hook (Extension/Profile/local_profile_runtime.cpp). A saved entitlement
// answers from the save database; any other one is the game's (an empty list offline). notes/re/profile_entitlements.md
// Versions without a has_entitlement site: install_logging_hook logs it and hooks nothing.
typedef uint8_t (*has_entitlement_fn)(uint64_t manager, const char *const *id);
static Detour g_has_detour;
static volatile int g_has_installed;

// The first lookup of each id is logged (saved or not), so a log shows which ids the game asks for (the old 40-call cap
// was spent on one bus stop asked every frame). ponytail: 128 ids, the rest unlogged; racy slots only cost a duplicate.
static int first_lookup(const char *text) {
    static volatile uint32_t seen[128];
    uint32_t h = 2166136261u;
    for (const char *c = text; *c; c++)
        h = (h ^ (uint8_t)*c) * 16777619u;
    h |= 1;
    for (int i = 0; i < 128; i++) {
        if (seen[i] == h)
            return 0;
        if (!seen[i] && __sync_bool_compare_and_swap(&seen[i], 0, h))
            return 1;
    }
    return 0;
}

static uint8_t has_entitlement_hook(uint64_t manager, const char *const *id) {
    char text[64];
    read_cstr(id ? (uint64_t)*id : 0, text, sizeof(text));
    int saved = text[0] ? save_db_entitlement(text) : -1;
    if (saved >= 0) {
        if (first_lookup(text))
            rs_log("OrbiSkate: [+%lu ms] entitlement '%s': saved, owned %d", elapsed_ms(), text, saved);
        return (uint8_t)saved;
    }
    // ReSkate: the native lookup dereferences the manager without a null guard.
    uint8_t owned = manager ? ((has_entitlement_fn)g_has_detour.StubPtr)(manager, id) : 0;
    if (text[0] && first_lookup(text))
        rs_log("OrbiSkate: [+%lu ms] entitlement '%s': not saved, game says %u", elapsed_ms(), text, (unsigned)owned);
    return owned;
}

void hook_has_entitlement(void) {
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x28  (17 bytes, no RIP use)
    static const uint8_t displaced[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                          0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x28};
    install_logging_hook("local_entitlements", "has_entitlement", &g_has_detour, (void *)has_entitlement_hook,
                         displaced, sizeof(displaced), &g_has_installed);
}
