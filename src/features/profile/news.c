// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

#if defined(ADDR_NATIVE_CONNECTED_A) // 1.29 only
// local_news=1: ReSkate local_news_runtime (news_first_hook / news_list_hook) with its offline post (config/defaults/
// news.json). The motd_v1 service never answers offline; the two getters return the local post instead. Post: 12 CString
// slots and a priority at +0x60, slots filled in the same order as the game's MotdMessage conversion (rs_news_from_motd).
// The two subscriptions (Post and Array<Post>) are answered from the client tick with the same post, as ReSkate's
// news_subscribe_hook / update_news_subscriptions. notes/re/profile_news.md
typedef void (*cstring_assign_fn)(uint64_t *, const char *, uint32_t);
typedef void (*news_reserve_fn)(uint64_t *, uint64_t, int);
typedef uint64_t *(*news_push_fn)(uint64_t *);
static Detour g_news_detour[4];
static volatile int g_news_installed[4];
static uint64_t g_cstring_assign, g_news_reserve, g_news_push;

static void fill_news_post(uint64_t *post) {
    static const struct {
        int slot;
        const char *text;
    } fields[] = {
        {6, "orbiskate-offline"},
        {8, "OrbiSkate by interverti and Ex"},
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

// Subscriptions: the game copies the VM delegate word (bit 0 = heap copy of 16 bytes) and later invokes it inline
// (rs_news_list callback 0x2493d5d): descriptor = *delegate; fast path desc[+0x40](&value) when non-null and byte
// desc[+0x68] == 0, else desc[+0x30](&&desc[+0x38], &0, &&value). We keep a 16-byte copy of the delegate object.
// ponytail: fixed 8-slot queue, a subscription beyond that is dropped (logged).
#define RS_NEWS_PENDING 8
typedef void (*news_fast_fn)(void *);
typedef void (*news_slow_fn)(void *, void *, void *);
static struct {
    uint64_t object[2];
    int list;
} g_news_pending[RS_NEWS_PENDING];
static volatile int g_news_count, g_news_lock;

static uint64_t *news_subscribe(uint64_t *dest, const uint64_t *delegate, int list) {
    uint64_t object = delegate ? *delegate & ~1ull : 0;
    int queued = 0;
    if (object && readable(object, 16, NULL, NULL)) {
        while (__sync_lock_test_and_set(&g_news_lock, 1))
            ;
        if (g_news_count < RS_NEWS_PENDING) {
            memcpy(g_news_pending[g_news_count].object, (const void *)object, 16);
            g_news_pending[g_news_count++].list = list;
            queued = 1;
        }
        __sync_lock_release(&g_news_lock);
    }
    rs_log("OrbiSkate: [+%lu ms] news: %s subscription %s", elapsed_ms(), list ? "list" : "first",
           queued ? "queued" : "dropped (no delegate or queue full)");
    *dest = 0; // the game's own result when the motd_v1 service is missing
    return dest;
}

static uint64_t *news_subscribe_first_hook(uint64_t *dest, const char *const *group, const uint64_t *delegate) {
    return news_subscribe(dest, delegate, 0);
}

static uint64_t *news_subscribe_list_hook(uint64_t *dest, const char *const *group, const uint64_t *delegate) {
    return news_subscribe(dest, delegate, 1);
}

// Client tick: one post per queued subscription. The game destroys its value after the invoke, so the callee copies it.
// ponytail: our post and array are never freed (about 0x100 bytes per subscription); add rs_news destroy if it matters.
void deliver_news(void) {
    if (!g_news_count)
        return;
    while (__sync_lock_test_and_set(&g_news_lock, 1))
        ;
    int n = g_news_count;
    uint64_t objects[RS_NEWS_PENDING][2];
    int lists[RS_NEWS_PENDING];
    for (int i = 0; i < n; i++) {
        memcpy(objects[i], g_news_pending[i].object, 16);
        lists[i] = g_news_pending[i].list;
    }
    g_news_count = 0;
    __sync_lock_release(&g_news_lock);
    for (int i = 0; i < n; i++) {
        uint64_t desc = objects[i][0];
        if (!desc || !readable(desc, 0x70, NULL, NULL)) {
            rs_log("OrbiSkate: [+%lu ms] news: delegate descriptor 0x%lx unreadable, skipped", elapsed_ms(),
                   (unsigned long)desc);
            continue;
        }
        static uint64_t post[13], array;
        void *value;
        if (lists[i]) {
            news_list_hook(&array, NULL);
            value = &array;
        } else {
            fill_news_post(post);
            value = post;
        }
        uint64_t fast = *(const uint64_t *)(desc + 0x40);
        if (fast && !*(const uint8_t *)(desc + 0x68)) {
            ((news_fast_fn)fast)(value);
        } else {
            uint64_t data = *(const uint64_t *)(desc + 0x38), zero = 0;
            void *data_ref = &data, *value_ref = value;
            ((news_slow_fn) * (const uint64_t *)(desc + 0x30))(&data_ref, &zero, &value_ref);
        }
        rs_log("OrbiSkate: [+%lu ms] news: %s subscription answered (%s path)", elapsed_ms(), lists[i] ? "list" : "first",
               fast && !*(const uint8_t *)(desc + 0x68) ? "fast" : "slow");
    }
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
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0xe8  (20 bytes, no RIP use), both subscriptions
    static const uint8_t subscribe[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xe8, 0x00, 0x00, 0x00};
    install_logging_hook("local_news", "news_subscribe_first", &g_news_detour[2], (void *)news_subscribe_first_hook,
                         subscribe, sizeof(subscribe), &g_news_installed[2]);
    install_logging_hook("local_news", "news_subscribe_list", &g_news_detour[3], (void *)news_subscribe_list_hook,
                         subscribe, sizeof(subscribe), &g_news_installed[3]);
}
#else
void hook_news(void) { rs_log("OrbiSkate: local_news: no address for this game version"); }
void deliver_news(void) {}
#endif
