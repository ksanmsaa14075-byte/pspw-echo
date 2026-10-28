// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// log_event_send=1: read-only log of the play events the game sends (ReSkate's send_event_hook records them locally
// instead; on PS4 offline they go to the progression service). Logs each id at its 1st, 2nd, 10th, 100th, 1000th send,
// then calls the original unchanged. notes/re/progression_service_guard.md
typedef void (*play_event_send_fn)(uint64_t, const char *const *, const char *const *); // (sys, id, context) since 1.30
static Detour g_send_detour;
static volatile int g_send_hook_installed;
static struct {
    char id[96];
    uint32_t count;
} g_sent[64];
static volatile int g_sent_lock;

static void play_event_send_hook(uint64_t sys, const char *const *wrapper, const char *const *context) {
    char id[96], ctx[64];
    read_cstr(wrapper ? (uint64_t)*wrapper : 0, id, sizeof(id));
#if defined(PS4_VERSION_130)
    read_cstr(context ? (uint64_t)*context : 0, ctx, sizeof(ctx));
#else
    ctx[0] = 0; // 1.25/1.29 take (sys, id): rdx is not an argument, forwarded untouched
#endif
    uint32_t count = 0;
    while (__sync_lock_test_and_set(&g_sent_lock, 1))
        ;
    for (int i = 0; i < 64; i++)
        if (!g_sent[i].id[0] || strcmp(g_sent[i].id, id) == 0) {
            if (!g_sent[i].id[0])
                strcpy(g_sent[i].id, id);
            count = ++g_sent[i].count;
            break;
        }
    __sync_lock_release(&g_sent_lock);
    if (count == 1 || count == 2 || count == 10 || count == 100 || count == 1000)
        rs_log("OrbiSkate: [+%lu ms] play event send #%u '%s' context '%s' (system 0x%lx, present %lu) from Ghidra 0x%lx",
               elapsed_ms(), count, id, ctx, (unsigned long)sys, (unsigned long)stall_u8(sys + ADDR_PLAY_EVENTS_PRESENT),
               (unsigned long)ghidra((uint64_t)__builtin_return_address(0)));
    if (cfg_enabled("save_db"))
        save_db_record_play_event(id);
    // The end of the intro: the game answers it by opening its pause menu at spawn, on every launch (ReSkate has DisableFTUE for this).
    // The intro itself is skipped by replay_onboarding, so the event is kept in the save but not sent on.
    if (cfg_enabled("skip_ftue_event") && strcmp(id, "CompleteFTUE:singular") == 0)
        return;
    ((play_event_send_fn)g_send_detour.StubPtr)(sys, wrapper, context);
}

void hook_play_event_send(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; sub rsp,0x118 (1.25) / 0x138 (1.29) /
    // 0x128 (1.30)  (20 bytes, no RIP use)
#if defined(PS4_VERSION_125)
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x18, 0x01, 0x00, 0x00};
#elif defined(PS4_VERSION_130)
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x28, 0x01, 0x00, 0x00};
#else
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x38, 0x01, 0x00, 0x00};
#endif
    install_logging_hook("log_event_send", "play_event_send", &g_send_detour, (void *)play_event_send_hook, displaced,
                         sizeof(displaced), &g_send_hook_installed);
}

// Saved play events, as ReSkate's load_events_hook / send_event_hook (hydrate, cache_event, refresh_graphs): hand them to
// rs_play_event_on_load (the getPlayEvents response handler) as a successful response. It inserts each event into the
// manager's map, refreshes the graph and sets the ready byte (+0xc8) = 1. Called again with the full list whenever the saved table changes
// (a send) or the manager is rebuilt. The handler only reads the list and copies the strings; the nodes are ours.
// notes/re/profile_play_events.md, 1.30 offsets in notes/re/00_port_130.md. Game thread only.
typedef struct {
    uint64_t w[2];
    uint64_t allocator;
} NativeString; // Engine/Game/Abi/native_string.h
typedef struct EventNode {
    struct EventNode *next, *prev;
    NativeString id, context;
    uint64_t timestamp;
    int32_t count, pad;
} EventNode;
_Static_assert(sizeof(EventNode) == 0x50 && __builtin_offsetof(EventNode, id) == 0x10 &&
                   __builtin_offsetof(EventNode, context) == 0x28 && __builtin_offsetof(EventNode, count) == 0x48,
               "ReSkate NativeEvent at node +0x10");
typedef void (*play_event_on_load_fn)(void *error, uint64_t *list, uint64_t *manager);

static void native_string(NativeString *s, const char *text) {
    size_t n = strlen(text);
    memset(s, 0, sizeof(*s));
    if (n < 16) {
        memcpy(s, text, n);
        ((uint8_t *)s)[15] = (uint8_t)(15 - n);
    } else {
        s->w[0] = (uint64_t)text;
        s->w[1] = (uint64_t)n | ((uint64_t)(n | 0x80000000u) << 32);
    }
}

void hydrate_play_events(uint64_t mgr) {
    static SaveDbEvent events[SAVE_DB_MAX_EVENTS];
    static EventNode nodes[SAVE_DB_MAX_EVENTS];
    static uint64_t done_mgr;
    static uint32_t done_rev;
    static int refused;
    if (stall_u8(mgr + ADDR_PLAY_EVENTS_PRESENT) != 1)
        return;
    uint8_t ready = stall_u8(mgr + ADDR_PLAY_EVENTS_READY);
    uint32_t rev = 0;
    int n = cfg_enabled("save_db") ? save_db_play_events(events, SAVE_DB_MAX_EVENTS, &rev) : 0;
    if (n < 0 || (ready && mgr == done_mgr && rev == done_rev))
        return; // save thread still loading (ready stays 0 until then), or nothing new
    const AddrSite *site = find_site("play_event_on_load");
    uint64_t fn = site ? g_base + site->offset : 0;
    if (!refused && (!site || memcmp((const void *)fn, site->bytes, site->length) != 0)) {
        refused = 1;
        rs_log("OrbiSkate: play_events: rs_play_event_on_load bytes MISMATCH, saved events not loaded");
    }
    if (refused) {
        set_ready_byte("play_events", mgr, ADDR_PLAY_EVENTS_PRESENT, ADDR_PLAY_EVENTS_READY);
        done_mgr = mgr;
        done_rev = rev;
        return;
    }
    EventNode head = {.next = &head, .prev = &head};
    for (int i = 0; i < n; i++) {
        EventNode *e = &nodes[i];
        native_string(&e->id, events[i].id);
        native_string(&e->context, events[i].context);
        e->timestamp = events[i].timestamp;
        e->count = events[i].count;
        e->pad = 0;
        e->prev = head.prev;
        e->next = &head;
        head.prev->next = e;
        head.prev = e;
    }
    struct {
        uint64_t message; // null: nothing to free
        uint64_t unused[3];
        int32_t code; // +0x20, 0 = success
        int32_t pad;
    } error = {0};
    uint64_t list[2] = {(uint64_t)&head, 0}; // no control block: the handler frees nothing
    uint64_t manager = mgr;
    ((play_event_on_load_fn)fn)(&error, list, &manager);
    rs_log("OrbiSkate: [+%lu ms] play_events: manager 0x%lx, %d saved event(s) loaded (revision %u), ready %lu (was %u)",
           elapsed_ms(), (unsigned long)mgr, n, rev, (unsigned long)stall_u8(mgr + ADDR_PLAY_EVENTS_READY), ready);
    done_mgr = mgr;
    done_rev = rev;
}
