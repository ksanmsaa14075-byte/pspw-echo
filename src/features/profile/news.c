// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

#if defined(ADDR_NATIVE_CONNECTED_A) // 1.29 only
// local_news=1: ReSkate local_news_runtime (news_first_hook / news_list_hook) with its offline post (config/defaults/
// news.json). The motd_v1 service never answers offline; the two getters return the local post instead. Post: 12 CString
// slots and a priority at +0x60, slots filled in the same order as the game's MotdMessage conversion (rs_news_from_motd).
// The news subscription is not ported. notes/re/profile_news.md
typedef void (*cstring_assign_fn)(uint64_t *, const char *, uint32_t);
typedef void (*news_reserve_fn)(uint64_t *, uint64_t, int);
typedef uint64_t *(*news_push_fn)(uint64_t *);
static Detour g_news_detour[2];
static volatile int g_news_installed[2];
static uint64_t g_cstring_assign, g_news_reserve, g_news_push;

static void fill_news_post(uint64_t *post) {
    static const struct {
        int slot;
        const char *text;
    } fields[] = {
        {6, "orbiskate-offline"},
        {8, "YOU'RE OFFLINE"},
        {3, "Live news is not available offline."},
        {5, "OrbiSkate plays skate. without the EA servers, so there is no live news feed.\n\nEverything else still "
            "works: skate San Van, and your skater, outfits and progress are saved on this console."},
        {11, "UI/Textures/Features/News/img_NewsSystem_Fallback_1920"},
        {9, "UI/Textures/Features/News/img_NewsSystem_Fallback_1920"},
    };
    for (int i = 0; i < 12; i++)
        post[i] = g_base + ADDR_EMPTY_STRING; // the game's empty CString: assign replaces it
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++)
        ((cstring_assign_fn)g_cstring_assign)(&post[fields[i].slot], fields[i].text, (uint32_t)strlen(fields[i].text));
    *(int32_t *)(post + 12) = 1; // priority
}

static uint64_t *news_first_hook(uint64_t *dest, const char *const *group) {
    fill_news_post(dest);
    return dest;
}

static uint64_t *news_list_hook(uint64_t *dest, const char *const *group) {
    *dest = g_base + ADDR_EMPTY_ARRAY;
    ((news_reserve_fn)g_news_reserve)(dest, 1, 0);
    fill_news_post(((news_push_fn)g_news_push)(dest));
    static volatile int logged;
    if (!__sync_lock_test_and_set(&logged, 1))
        rs_log("OrbiSkate: [+%lu ms] news: offline post returned", elapsed_ms());
    return dest;
}

void hook_news(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r12; push rbx; sub rsp,0x30  (15 bytes, no RIP use)
    static const uint8_t first[15] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x30};
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x88  (20 bytes, no RIP use)
    static const uint8_t list[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                     0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x88, 0x00, 0x00, 0x00};
    if (!cfg_enabled("local_news"))
        return;
    g_cstring_assign = checked_function("cstring_assign");
    g_news_reserve = checked_function("news_array_reserve");
    g_news_push = checked_function("news_array_push");
    if (!g_cstring_assign || !g_news_reserve || !g_news_push)
        return;
    install_logging_hook("local_news", "news_first", &g_news_detour[0], (void *)news_first_hook, first, sizeof(first),
                         &g_news_installed[0]);
    install_logging_hook("local_news", "news_list", &g_news_detour[1], (void *)news_list_hook, list, sizeof(list),
                         &g_news_installed[1]);
}
#else
void hook_news(void) { rs_log("OrbiSkate: local_news: no address for this game version"); }
#endif
