// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// music_ui=1: ReSkate Extension/Music/local_music_ui.cpp (music_ui_initialize_hook, update_music_catalog). Offline the
// music screen's initializer waits for two server answers that never come, and its script callback is only invoked from
// the playlists answer: the screen stays empty and Back does nothing. The hook does the initializer's local part (the
// contexts and the Favorites playlist, as the game writes them) without the requests, and the client tick then
// publishes the lists and invokes the callback as the playlists answer would. notes/re/music_ui.md

typedef struct {
    uint64_t liked, discovered;
} ContextPair; // one 16-byte stack argument

typedef uint64_t (*init_fn)(uint64_t manager, uint64_t services, uint32_t a3, uint64_t all, uint64_t hidden,
                            uint64_t featured, ContextPair pair, uint64_t favorites, uint64_t songs,
                            const uint32_t *handle, const uint64_t *callback);
typedef void (*publish_list_fn)(uint64_t manager, const uint64_t *response); // shared_ptr {body, control}
typedef uint64_t (*model_field_fn)(uint64_t model, uint64_t handle, uint32_t index, uint32_t element, uint8_t);
typedef uint8_t (*model_publish_fn)(uint64_t model, uint64_t handle, uint64_t type, const void *data);
typedef void (*map_insert_fn)(uint64_t *result, uint64_t map, const char *const *key, const uint64_t *handle);

static Detour g_init_detour;
static volatile int g_init_hooked;
static volatile uint64_t g_pending_manager, g_pending_delegate;

static uint64_t q64(uint64_t a) { return *(const volatile uint64_t *)a; }

static int manager_ok(uint64_t manager) {
    return manager && readable(g_base + ADDR_MUSIC_MANAGER, 8, NULL, NULL) && q64(g_base + ADDR_MUSIC_MANAGER) == manager &&
           readable(manager, 0x200, NULL, NULL) && q64(manager) == g_base + ADDR_MUSIC_MANAGER_VTABLE && q64(manager + 0x80);
}

static uint64_t init_hook(uint64_t manager, uint64_t services, uint32_t a3, uint64_t all, uint64_t hidden,
                          uint64_t featured, ContextPair pair, uint64_t favorites, uint64_t songs, const uint32_t *handle,
                          const uint64_t *callback) {
    model_field_fn field = (model_field_fn)checked_function("model_field");
    model_publish_fn publish = (model_publish_fn)checked_site(&ADDR_CHALLENGE_SITES[1], "model_publish_value");
    map_insert_fn insert = (map_insert_fn)checked_site(&ADDR_CHALLENGE_SITES[2], "challenge_map_insert");
    // A heap-held callback (low bit) is copied by the game in a way not read here: the game's own path.
    if (!cfg_enabled("music_ui") || !field || !publish || !insert || !manager_ok(manager) || !all || !hidden ||
        !featured || !pair.liked || !pair.discovered || !favorites || !songs || !handle || !callback || !*callback ||
        (*callback & 1)) {
        rs_log("OrbiSkate: music_ui: initialize forwarded to the game");
        return ((init_fn)g_init_detour.StubPtr)(manager, services, a3, all, hidden, featured, pair, favorites, songs,
                                                 handle, callback);
    }
    // As the game's own initializer, up to its requests (rs_music_manager_initialize, IDA 0x220ca10).
    uint64_t contexts[7] = {all, hidden, featured, pair.liked, pair.discovered, favorites, songs}, model = q64(manager + 0x80);
    memcpy((void *)(manager + 0xf8), contexts, sizeof(contexts));
    *(volatile uint32_t *)(manager + 0x1f8) = *handle;
    *(volatile uint64_t *)(manager + 0x130) = field(model, favorites, 2, 0xffffffffu, 0);
    uint64_t result[4];
    insert(result, manager + 0xa8, (const char *const *)(manager + 8), &favorites);
    uint64_t id = field(model, favorites, 0, 0xffffffffu, 0), title = field(model, favorites, 3, 0xffffffffu, 0);
    if (id)
        publish(model, id, g_base + ADDR_STRING_TYPE, (const void *)(manager + 8));
    if (title)
        publish(model, title, g_base + ADDR_STRING_TYPE, (const void *)(manager + 8));
    g_pending_delegate = *callback;
    g_pending_manager = manager;
    rs_log("OrbiSkate: music_ui: initialize taken locally (manager 0x%lx), callback deferred to the client tick",
           (unsigned long)manager);
    return 0;
}

// The playlists answer's tail (rs_music_playlists_response, IDA 0x2263b37): [impl+0x40]() when set and [impl+0x68] is
// 0, else [impl+0x30](&&ctx, &0, &0, ctx) with ctx = [impl+0x38].
static void invoke_delegate(uint64_t value) {
    uint64_t impl = q64(value), direct = q64(impl + 0x40);
    if (direct && !*(const volatile uint8_t *)(impl + 0x68)) {
        ((void (*)(void))direct)();
        return;
    }
    uint64_t ctx = q64(impl + 0x38), a = 0, b = 0, *pctx = &ctx;
    ((void (*)(uint64_t **, uint64_t *, uint64_t *, uint64_t))q64(impl + 0x30))(&pctx, &a, &b, ctx);
}

void music_ui_tick(void) {
    uint64_t manager = g_pending_manager, delegate = g_pending_delegate;
    if (!manager)
        return;
    g_pending_manager = 0;
    if (!manager_ok(manager) || !readable(delegate, 8, NULL, NULL) || !readable(q64(delegate), 0x70, NULL, NULL)) {
        rs_log("OrbiSkate: music_ui: the music screen went away before its callback, nothing invoked");
        return;
    }
    publish_list_fn songs = (publish_list_fn)checked_function("music_publish_songs");
    publish_list_fn playlists = (publish_list_fn)checked_function("music_publish_playlists");
    const uint64_t none[2] = {0, 0}; // no answer body: the game's lists are cleared
    if (songs && playlists) {
        songs(manager, none);
        playlists(manager, none);
    }
    invoke_delegate(delegate);
    rs_log("OrbiSkate: music_ui: callback invoked (empty lists)");
}

void hook_music_ui(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; sub rsp,0x298  (20 bytes, no RIP use)
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x98, 0x02, 0x00, 0x00};
    if (!checked_function("music_publish_songs") || !checked_function("music_publish_playlists")) {
        rs_log("OrbiSkate: music_ui: publish functions MISMATCH, nothing hooked");
        return;
    }
    install_logging_hook("music_ui", "music_manager_initialize", &g_init_detour, (void *)init_hook, displaced,
                         sizeof(displaced), &g_init_hooked);
}
