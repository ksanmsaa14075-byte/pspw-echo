// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// --- Onboarding replay: ReSkate register_onboarding_hook (Extension/Profile/local_profile_runtime.cpp). After the native
// registration of an onboarding set, replays its saved play events "<id>:start" and "<id>:complete" (save_db), so a new
// profile plays the tutorial and a saved one keeps its progress. PS4 apply_onboarding takes (mgr, 0, id, count): no
// error object, no timestamp. Called from the hook, on the game's thread (CLAUDE.md exception).
// notes/re/profile_onboarding_starter.md
typedef void (*register_onboarding_fn)(uint64_t, const char *const *, uint64_t);
typedef void (*apply_onboarding_fn)(uint64_t, uint32_t, const char *, uint32_t);
static Detour g_onboarding_detour;
static volatile int g_onboarding_hook_installed;

static void register_onboarding_hook(uint64_t mgr, const char *const *wrapper, uint64_t handle) {
    static SaveDbEvent events[SAVE_DB_MAX_EVENTS];
    ((register_onboarding_fn)g_onboarding_detour.StubPtr)(mgr, wrapper, handle);
    char id[96];
    read_cstr(wrapper ? stall_u64((uint64_t)wrapper) : 0, id, sizeof(id));
    if (!mgr || !id[0] || (handle >> 32) == 0)
        return;
    // Console 2026-10-28: replaying every saved onboarding made the game open its pause menu at spawn; only the two intro sets give
    // a spawn in free roam without it. QuestSelectionOnboardingSet starts the intro quest ("On se jette sur les jetons", spawn at
    // Hedgemont Upper Cut) and is left out too; the other sets are untested one by one. skip_onb_<i> leaves set i of this list out.
    static const char *const sets[] = {"Ent_Intro_Q01_Set", "StoreOnboardingSet", "CRASOnboardingSet", "Ent_Intro_Q02_Set",
                                       "QuestSelectionOnboardingSet", "SecondQuestCompletedOnboardingSet", "RankUp_1_OnboardingSet",
                                       "RankUpOnboardingSet", "TattooOnboardingSet", "Speedline_Modal_OnboardingSet"};
    for (unsigned k = 0; k < sizeof(sets) / sizeof(sets[0]); k++) {
        char key[16];
        snprintf(key, sizeof(key), "skip_onb_%u", k);
        if (strcmp(id, sets[k]) == 0 && cfg_enabled(key))
            return;
    }
    uint32_t revision = 0;
    int n = save_db_play_events(events, SAVE_DB_MAX_EVENTS, &revision);
    uint64_t apply = checked_function("apply_onboarding");
    int applied = 0;
    char done[128];
    snprintf(done, sizeof(done), "%s:complete", id);
    int completed = 0;
    for (int i = 0; i < n; i++)
        completed |= strcmp(events[i].id, done) == 0 && events[i].count > 0;
    for (int s = 0; apply && s < 2; s++) {
        char event[128];
        snprintf(event, sizeof(event), "%s%s", id, s ? ":complete" : ":start");
        if (!s && completed && strcmp(id, "QuestSelectionOnboardingSet") != 0) // a finished set is replayed as complete only: ":start" presents it (test 2026-10-28: the pause menu opened by itself)
            continue;
        for (int i = 0; i < n; i++)
            if (strcmp(events[i].id, event) == 0 && events[i].count > 0) {
                ((apply_onboarding_fn)apply)(mgr, 0, event, (uint32_t)events[i].count);
                applied++;
            }
    }
    rs_log("OrbiSkate: [+%lu ms] onboarding '%s' registered (mgr 0x%lx): %d saved event(s) replayed%s", elapsed_ms(), id,
           (unsigned long)mgr, applied, n < 0 ? " (save db still loading)" : "");
}

void hook_register_onboarding(void) {
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x18, 0x01, 0x00, 0x00};
    install_logging_hook("replay_onboarding", "register_onboarding", &g_onboarding_detour,
                         (void *)register_onboarding_hook, displaced, sizeof(displaced),
                         &g_onboarding_hook_installed);
}
