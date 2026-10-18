// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// replay_drafts=1: ReSkate Extension/Settings/replay_drafts.cpp. The replay editor lists drafts from the game's media
// catalogue, which the game makes for the user signed in to its backend: with no backend there is none, and a saved
// draft is never listed. Once in a level, the catalogue container's own sign-in answer is called with a local user,
// then the catalogue's first load is marked done if its posted task never ran (notes/re/profile_replay_drafts.md).
// Left out: ReSkate's removal of earlier sessions' thumbnails (the folder on the console is not known yet).

#if defined(ADDR_MEDIA_CATALOG_CONTAINER_VTABLE)
#define RS_CONTAINER_LISTENER 0x60
#define RS_CONTAINER_CATALOGUE 0x68
#define RS_CATALOGUE_ENTRIES 0x38
#define RS_CATALOGUE_ENTRY_SIZE 0x130
#define RS_CATALOGUE_READY 0x5c
#define RS_SIGN_IN_DELAY_MS 10000 // in a level this long: the game had its chance to sign a user in itself
#define RS_READY_WAIT_MS 5000

typedef uint64_t (*lookup_fn)(uint64_t services);
typedef void (*user_added_fn)(uint64_t container, void *user);

// What a signed-in user is to the catalogue: an engine string id at +0x18 (nothing else is read).
typedef struct {
    uint8_t head[0x18];
    char id[16];
    uint8_t tail[0x18];
} LocalUser;

static uint64_t container_of(lookup_fn lookup) {
    uint64_t services = stall_u64(g_base + ADDR_ENGINE_BACKEND_SERVICES);
    if (!services || stall_u64(services) != g_base + ADDR_BACKEND_SERVICES_VTABLE)
        return 0;
    uint64_t c = lookup(services);
    return c && stall_u64(c) == g_base + ADDR_MEDIA_CATALOG_CONTAINER_VTABLE &&
                   stall_u64(c + RS_CONTAINER_LISTENER) == g_base + ADDR_MEDIA_CATALOG_LISTENER_VTABLE
               ? c
               : 0;
}

static uint64_t entry_count(uint64_t catalogue) {
    uint64_t first = stall_u64(catalogue + RS_CATALOGUE_ENTRIES), last = stall_u64(catalogue + RS_CATALOGUE_ENTRIES + 8);
    return last >= first ? (last - first) / RS_CATALOGUE_ENTRY_SIZE : 0;
}

// Client tick (game thread).
void update_replay_drafts(uint32_t state) {
    static int stage; // 0 waiting, 1 loading, 2 done, -1 off
    static lookup_fn lookup;
    static user_added_fn user_added;
    static uint64_t in_level_at, signed_in_at, watched, seen;
    if (stage < 0)
        return;
    if (!lookup) {
        lookup = (lookup_fn)checked_function("media_catalog_lookup");
        user_added = (user_added_fn)checked_function("media_catalog_user_added");
        if (!cfg_enabled("replay_drafts") || !lookup || !user_added) {
            rs_log("OrbiSkate: replay_drafts %s", cfg_enabled("replay_drafts") ? "MISMATCH, off" : "disabled");
            stage = -1;
            return;
        }
    }
    uint64_t container = container_of(lookup);
    uint64_t catalogue = container ? stall_u64(container + RS_CONTAINER_CATALOGUE) : 0;
    if (stage == 2) { // say when a draft is saved or deleted
        uint64_t n = catalogue == watched && catalogue ? entry_count(catalogue) : seen;
        if (n != seen)
            rs_log("OrbiSkate: [+%lu ms] replay_drafts: media catalogue %lu -> %lu entries", elapsed_ms(),
                   (unsigned long)seen, (unsigned long)n);
        seen = n;
        return;
    }
    if (stage == 0) {
        if (state != 13) {
            in_level_at = 0;
            return;
        }
        if (!in_level_at)
            in_level_at = elapsed_ms();
        if (elapsed_ms() - in_level_at < RS_SIGN_IN_DELAY_MS)
            return;
        if (!container) {
            static int logged;
            if (!logged) {
                logged = 1;
                uint64_t services = stall_u64(g_base + ADDR_ENGINE_BACKEND_SERVICES);
                int ours = services && stall_u64(services) == g_base + ADDR_BACKEND_SERVICES_VTABLE;
                uint64_t c = ours ? lookup(services) : 0;
                rs_log("OrbiSkate: [+%lu ms] replay_drafts: no media catalogue container (services 0x%lx %s, lookup 0x%lx, "
                       "vtables 0x%lx/0x%lx, expected 0x%lx/0x%lx)",
                       elapsed_ms(), (unsigned long)services, ours ? "ok" : "not the game's", (unsigned long)c,
                       (unsigned long)(c ? stall_u64(c) - g_base : 0),
                       (unsigned long)(c ? stall_u64(c + RS_CONTAINER_LISTENER) - g_base : 0),
                       (unsigned long)ADDR_MEDIA_CATALOG_CONTAINER_VTABLE, (unsigned long)ADDR_MEDIA_CATALOG_LISTENER_VTABLE);
            }
            return;
        }
        if (catalogue) {
            rs_log("OrbiSkate: [+%lu ms] replay_drafts: the game already has a media catalogue", elapsed_ms());
            stage = 2, watched = catalogue, seen = entry_count(catalogue);
            return;
        }
        static LocalUser user;
        static const char id[] = "orbiskate";
        memcpy(user.id, id, sizeof(id));
        user.id[15] = (char)(15 - (sizeof(id) - 1)); // inline engine string: 15 - length in the last byte
        LocalUser *held = &user;
        user_added(container, &held);
        if (!stall_u64(container + RS_CONTAINER_CATALOGUE)) {
            rs_log("OrbiSkate: replay_drafts: the game did not make its media catalogue, drafts stay unavailable");
            stage = -1;
            return;
        }
        stage = 1, signed_in_at = elapsed_ms();
        return;
    }
    // stage 1: the first load ends in a task posted to the services; offline it may never run.
    if (!catalogue) {
        rs_log("OrbiSkate: replay_drafts: the media catalogue went away");
        stage = -1;
        return;
    }
    int ready = (int)stall_u8(catalogue + RS_CATALOGUE_READY);
    if (!ready && elapsed_ms() - signed_in_at < RS_READY_WAIT_MS)
        return;
    if (!ready)
        *(volatile uint8_t *)(catalogue + RS_CATALOGUE_READY) = 1;
    stage = 2, watched = catalogue, seen = entry_count(catalogue);
    rs_log("OrbiSkate: [+%lu ms] replay_drafts: media catalogue 0x%lx ready, %lu entries%s", elapsed_ms(),
           (unsigned long)catalogue, (unsigned long)seen, ready ? "" : " (its load never reported back: marked ready)");
}
#else
void update_replay_drafts(uint32_t state) { (void)state; }
#endif
