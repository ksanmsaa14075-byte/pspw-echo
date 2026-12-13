// SPDX-License-Identifier: GPL-3.0-or-later
//
// Time of day: ReSkate Extension/World/local_world_layers.cpp (seasonal_construct_hook, seasonal_destroy_hook,
// ensure_seasonal_state, the "old time of day first" rule of update_world_layers), the seven "<map>_tod_<n>_<name>"
// layers of Extension/UI/NativeMenu/native_tools_view.h and the tod command of Extension/World/console_commands.cpp.
// notes/re/world_time_of_day.md
//
// Each level carries one SubWorldReference entity per time of day, whose data names the bundle (TOD_1_Morning ...
// TOD_7_WeatherNight). The constructor and destructor hooks keep those entities (pass-through: record, then forward).
// From the client tick, the chosen one is loaded and the others unloaded by calling the entity's own event handler with
// the load (0xd27bc17e) or unload (0x21f3f677) event, the others going first so two never load together. Default hands
// every entity this module changed back to the state it had before the first change.
// PS4 simplifications: no world-layer catalog (the time layers are told by their bundle leaf), no parent layers, and the
// choice is kept for this boot only (ReSkate saves it per map in the profile).
//
// World layers (MAP > LAYERS AND CROWDS, cfg world_layers, off by default, untested on console): ReSkate's
// update_world_layers for the level's other SubWorldReference entities, with the same load / unload events. ReSkate reads
// its catalog from the installed level data; here a row is any reference the level has built (so its parent is loaded),
// named by its bundle. Default, On or Off per bundle, kept for this boot; Default hands the layer back as it was.

#include "core/common.h"
#include "features/world/time_of_day.h"
#include "core/crash.h"

#if defined(ADDR_SUBWORLD_REFERENCE_VTABLE)

#define TOD_NODES RS_WORLD_LAYER_ROWS // the seven time layers and, with world_layers on, the level's other references
#define TOD_POLL_MS 250ul
#define TOD_STREAM_TIMEOUT_MS 30000ul
#define TOD_EVENT_LOAD 0xd27bc17eu
#define TOD_EVENT_UNLOAD 0x21f3f677u
#define TOD_BUNDLE_LOGS 1024u // every reference of a few dozen level loads: the Skate3Improved crash follows a late one
#define TOD_EVENT_LOAD_ASYNC 0xce6d3f44u // the handler's other load event (it sets flag 4)
#define TOD_EVENT_LOGS 256u

typedef struct {
    uint64_t entity, data;
    int slot;     // 1..7, 0 another world layer
    int choice;   // world layer: -1 default, 0 off, 1 on (kept across levels with its bundle)
    char bundle[64];
    int original; // -1 untouched, else requested||loaded before the first change
    int pending;  // -1 none, else the state asked for
    unsigned long pending_ms;
} TodNode;

typedef struct {
    uint64_t vtable;
    uint32_t id, padding;
} TodEvent; // ReSkate SeasonalEvent: the handler clones it (vtable slot +0x18) and never keeps the pointer

typedef uint64_t (*ctor_fn)(uint64_t entity, uint64_t info, uint64_t data);
typedef void (*dtor_fn)(uint64_t entity);
typedef void (*event_fn)(uint64_t entity, const TodEvent *event);

static Detour g_ctor_detour, g_dtor_detour, g_event_detour;
static volatile int g_ctor_hooked, g_dtor_hooked, g_event_hooked, g_ready;
static TodNode g_nodes[TOD_NODES];
static volatile int g_lock;
static OrbisPthread volatile g_owner;
static volatile int g_choice;
static const char *volatile g_status = "Hooks not installed.";
static event_fn g_event;

// Re-entrant on the thread that holds it: an event dispatch may destroy references synchronously.
static int lock_enter(void) {
    OrbisPthread self = scePthreadSelf();
    if (g_owner == self)
        return 0;
    while (!__sync_bool_compare_and_swap(&g_lock, 0, 1))
        ;
    g_owner = self;
    return 1;
}
static void lock_leave(int took) {
    if (!took)
        return;
    g_owner = 0;
    __sync_lock_release(&g_lock);
}

static uint64_t q64(uint64_t a) { return *(const volatile uint64_t *)a; }

// "tod_<1..7>_" at the start of the bundle's leaf, any case (world_layer_time_of_day without the lighting tiers, which
// are not part of the seven-layer choice). 0 otherwise.
static int tod_slot(const char *bundle) {
    const char *leaf = strrchr(bundle, '/');
    leaf = leaf ? leaf + 1 : bundle;
    if ((leaf[0] | 0x20) != 't' || (leaf[1] | 0x20) != 'o' || (leaf[2] | 0x20) != 'd' || leaf[3] != '_')
        return 0;
    return leaf[4] >= '1' && leaf[4] <= '7' && leaf[5] == '_' ? leaf[4] - '0' : 0;
}

// A reference the player may switch (ReSkate world_layer_scan.cpp add_map / essential_layer): not a whole level
// (".../X/X": the map itself or another level, unloading it removed the world and crashed the game, console 2026-11-01),
// not one the game drives (activity presentations, commercial lots), not the core game assets.
static int switchable_layer(const char *bundle) {
    char low[128];
    unsigned long n = 0;
    for (; bundle[n] && n < sizeof(low) - 1; n++)
        low[n] = bundle[n] >= 'A' && bundle[n] <= 'Z' ? bundle[n] + 32 : bundle[n];
    low[n] = 0;
    if (strstr(low, "activitypresentation") || strstr(low, "commlot") || strstr(low, "coregameassets"))
        return 0;
    char *leaf = strrchr(low, '/');
    if (!leaf)
        return 0;
    *leaf++ = 0;
    const char *dir = strrchr(low, '/');
    return strcmp(dir ? dir + 1 : low, leaf) != 0;
}

static uint64_t ctor_hook(uint64_t entity, uint64_t info, uint64_t data) {
    static volatile unsigned logs;
    uint64_t r = ((ctor_fn)g_ctor_detour.StubPtr)(entity, info, data);
    uint64_t name = readable(data + ADDR_SUBWORLD_DATA_BUNDLE, 8, NULL, NULL) ? q64(data + ADDR_SUBWORLD_DATA_BUNDLE) : 0;
    char bundle[128] = "";
    if (name && readable(name, 1, NULL, NULL))
        read_cstr(name, bundle, sizeof(bundle));
    int slot = tod_slot(bundle);
    if (__sync_fetch_and_add(&logs, 1) < TOD_BUNDLE_LOGS || slot)
        rs_log("OrbiSkate: time_of_day: subworld reference 0x%lx bundle '%s'%s", (unsigned long)entity, bundle,
               slot ? " (time of day)" : "");
    if (!slot && (!bundle[0] || !cfg_enabled("world_layers") || !switchable_layer(bundle)))
        return r;
    int took = lock_enter(), at = -1;
    // A world layer's own row first (its choice), else the first dead row that holds no choice.
    for (int i = 0; i < TOD_NODES; i++) {
        const TodNode *n = &g_nodes[i];
        if (n->entity)
            continue;
        if (!slot && !n->slot && !strcmp(n->bundle, bundle)) {
            at = i;
            break;
        }
        if (at < 0 && (n->slot || n->choice < 0 || !n->bundle[0]))
            at = i;
    }
    if (at >= 0) {
        TodNode *n = &g_nodes[at];
        int choice = !slot && !n->slot && !strcmp(n->bundle, bundle) ? n->choice : -1;
        *n = (TodNode){.entity = entity, .data = data, .slot = slot, .choice = choice, .original = -1, .pending = -1};
        snprintf(n->bundle, sizeof(n->bundle), "%s", bundle);
    }
    lock_leave(took);
    return r;
}

static void dtor_hook(uint64_t entity) {
    int took = lock_enter();
    for (int i = 0; i < TOD_NODES; i++)
        if (g_nodes[i].entity == entity)
            g_nodes[i].entity = 0;
    lock_leave(took);
    ((dtor_fn)g_dtor_detour.StubPtr)(entity);
}

// Pass-through: logs who sends a load or unload event to a reference (the frame chain), for a level that loads another's
// layers late (Skate3Improved gets San Van's time-of-day references 50 s in, then crashes). Our own events go to the stub.
static void event_hook(uint64_t entity, const TodEvent *event) {
    static volatile unsigned logs;
    uint32_t id = event ? event->id : 0;
    if ((id == TOD_EVENT_LOAD || id == TOD_EVENT_LOAD_ASYNC || id == TOD_EVENT_UNLOAD) &&
        __sync_fetch_and_add(&logs, 1) < TOD_EVENT_LOGS) {
        uint64_t data = readable(entity + ADDR_SUBWORLD_DATA, 8, NULL, NULL) ? q64(entity + ADDR_SUBWORLD_DATA) : 0;
        uint64_t name = data && readable(data + ADDR_SUBWORLD_DATA_BUNDLE, 8, NULL, NULL) ? q64(data + ADDR_SUBWORLD_DATA_BUNDLE) : 0;
        char bundle[128] = "", line[512];
        read_cstr(name, bundle, sizeof(bundle));
        int n = snprintf(line, sizeof(line), "OrbiSkate: [+%lu ms] time_of_day: event 0x%08x to '%s' (0x%lx) | calls",
                         elapsed_ms(), id, bundle, (unsigned long)entity);
        walk_frames(line, sizeof(line), n, (uint64_t)__builtin_frame_address(0));
        rs_log("%s", line);
    }
    ((event_fn)g_event_detour.StubPtr)(entity, event);
}

void hook_time_of_day(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; push rax  (14 bytes, no RIP use)
    static const uint8_t dtor_displaced[14] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x50};
    // push rbp; mov rbp,rsp; push r15; push r14; push r12; push rbx; sub rsp,0x10  (15 bytes, no RIP use)
    static const uint8_t ctor_displaced[15] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56,
                                               0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x10};
    if (g_ready || !cfg_enabled("time_of_day_hooks")) {
        if (!g_ready)
            g_status = "time_of_day_hooks is off.";
        return;
    }
    // The handler and the event clone the tick relies on, read through the two vtables (ReSkate start_world_layers).
    uint64_t handler = checked_function("subworld_event"), clone = checked_function("entity_event_clone");
    uint64_t vt = g_base + ADDR_SUBWORLD_REFERENCE_VTABLE, ev = g_base + ADDR_ENTITY_EVENT_VTABLE;
    if (!handler || !clone || !checked_function("subworld_ctor") || !checked_function("subworld_dtor") ||
        !readable(vt + ADDR_SUBWORLD_VTABLE_EVENT, 8, NULL, NULL) || q64(vt + ADDR_SUBWORLD_VTABLE_EVENT) != handler ||
        !readable(ev + ADDR_EVENT_VTABLE_CLONE, 8, NULL, NULL) || q64(ev + ADDR_EVENT_VTABLE_CLONE) != clone) {
        g_status = "Game layout mismatch: time of day is off.";
        rs_log("OrbiSkate: time_of_day: subworld layout MISMATCH, nothing hooked");
        return;
    }
    install_logging_hook("time_of_day_hooks", "subworld_dtor", &g_dtor_detour, (void *)dtor_hook, dtor_displaced,
                         sizeof(dtor_displaced), &g_dtor_hooked);
    if (!g_dtor_hooked) {
        g_status = "Hook install failed.";
        return;
    }
    install_logging_hook("time_of_day_hooks", "subworld_ctor", &g_ctor_detour, (void *)ctor_hook, ctor_displaced,
                         sizeof(ctor_displaced), &g_ctor_hooked);
    if (!g_ctor_hooked) {
        g_status = "Hook install failed.";
        return; // the destructor hook alone only forwards
    }
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; sub rsp,0x28  (17 bytes, no RIP use)
    static const uint8_t event_displaced[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                                0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x28};
    install_logging_hook("time_of_day_hooks", "subworld_event", &g_event_detour, (void *)event_hook, event_displaced,
                         sizeof(event_displaced), &g_event_hooked);
    g_event = g_event_hooked ? (event_fn)g_event_detour.StubPtr : (event_fn)handler;
    g_ready = 1;
    g_status = "Load a level to change its time of day.";
}

// ReSkate seasonal_state: the entity still the one recorded, its request handle (+0x80) and loaded flag (+0x148 bit 0).
static int node_state(const TodNode *n, int *requested, int *loaded) {
    if (!n->entity || q64(n->entity) != g_base + ADDR_SUBWORLD_REFERENCE_VTABLE || q64(n->entity + ADDR_SUBWORLD_DATA) != n->data)
        return 0;
    *requested = q64(n->entity + ADDR_SUBWORLD_HANDLE) != 0;
    *loaded = (*(const volatile uint8_t *)(n->entity + ADDR_SUBWORLD_FLAGS) & 1) != 0;
    return 1;
}

// ReSkate ensure_seasonal_state: 1 once the entity is in the wanted state; otherwise at most one event, *sent set.
static int ensure(TodNode *n, int want, int requested, int loaded, int *sent, const char **status) {
    unsigned long now = elapsed_ms();
    int reached = want ? requested && loaded : !requested && !loaded;
    if (n->pending >= 0 && (reached || n->pending != want || now - n->pending_ms > TOD_STREAM_TIMEOUT_MS))
        n->pending = -1;
    if (reached)
        return 1;
    if (n->pending >= 0) {
        *status = "Streaming...";
        return 0;
    }
    if (requested && !loaded) { // the game's own load in flight: wait, an unload now would be ignored
        *status = "Loading...";
        return 0;
    }
    if (n->original < 0)
        n->original = requested || loaded;
    n->pending = want, n->pending_ms = now;
    TodEvent event = {g_base + ADDR_ENTITY_EVENT_VTABLE, want ? TOD_EVENT_LOAD : TOD_EVENT_UNLOAD, 0};
    rs_log("OrbiSkate: [+%lu ms] time_of_day: %s layer %d (entity 0x%lx, requested %d loaded %d)", now, want ? "load" : "unload",
           n->slot, (unsigned long)n->entity, requested, loaded);
    g_event(n->entity, &event);
    *sent = 1;
    *status = want ? "Loading..." : "Unloading...";
    return 0;
}

void time_of_day_tick(void) {
    static int s_loaded;
    if (!s_loaded) { // the time picked before the last restart
        int saved = (int)cfg_value("time_of_day", 0.0f);
        s_loaded = 1, g_choice = saved < 0 || saved > 7 ? 0 : saved;
    }
    static unsigned long next_ms;
    if (!g_ready)
        return;
    if (!g_world_ready) {
        g_status = "Load a level to change its time of day.";
        return;
    }
    unsigned long now = elapsed_ms();
    if (now < next_ms)
        return;
    next_ms = now + TOD_POLL_MS;
    int choice = g_choice, took = lock_enter(), seen = 0, sent = 0, done = 1;
    int state[TOD_NODES][2], valid[TOD_NODES];
    const char *status = choice ? "Loaded" : "Default";
    for (int i = 0; i < TOD_NODES; i++) {
        valid[i] = node_state(&g_nodes[i], &state[i][0], &state[i][1]);
        if (valid[i])
            seen |= 1 << g_nodes[i].slot;
    }
    // Wanted state of each node: the chosen slot on, the others off; Default, the state before the first change.
    // Pass 0 turns off; pass 1 turns on only once every node to be off is fully off (two times of day loaded at once can
    // overflow the engine's light tables, local_world_layers.cpp). One event per tick: dispatch can destroy references.
    for (int pass = 0; pass < 2 && done; pass++)
        for (int i = 0; i < TOD_NODES && !sent; i++) {
            TodNode *n = &g_nodes[i];
            int want = choice ? n->slot == choice : n->original;
            if (!valid[i] || !n->slot || want != pass)
                continue;
            if (ensure(n, want, state[i][0], state[i][1], &sent, &status)) {
                if (!choice)
                    n->original = -1; // back to the level's own: untouched again
            } else {
                done = 0;
            }
        }
    // World layers, once the time of day is settled: the choice, or back to the state before the first change.
    for (int i = 0; i < TOD_NODES && done && !sent; i++) {
        TodNode *n = &g_nodes[i];
        int want = n->choice >= 0 ? n->choice : n->original;
        if (!valid[i] || n->slot || want < 0)
            continue;
        const char *layer_status; // not the time of day's
        if (ensure(n, want, state[i][0], state[i][1], &sent, &layer_status) && n->choice < 0)
            n->original = -1;
    }
    lock_leave(took);
    g_status = (seen & 0xfe) != 0xfe ? "This level has no time-of-day layers (or they are not loaded yet)." : status;
    static int logged_seen = -1;
    if (seen != logged_seen) {
        logged_seen = seen;
        rs_log("OrbiSkate: [+%lu ms] time_of_day: layers seen 0x%x, choice %d", now, seen, choice);
    }
}

int rs_time_of_day(void) { return g_choice; }
void rs_time_of_day_set(int choice) {
    g_choice = choice < 0 || choice > 7 ? 0 : choice;
    cfg_value_set("time_of_day", (float)g_choice); // kept in menu.ini: the same time comes back after a restart
}
int rs_time_of_day_available(void) {
    int seen = 0, took = lock_enter();
    for (int i = 0; i < TOD_NODES; i++)
        if (g_nodes[i].entity)
            seen |= 1 << g_nodes[i].slot;
    lock_leave(took);
    return g_ready && g_world_ready && (seen & 0xfe) == 0xfe;
}
const char *rs_time_of_day_status(void) { return g_status; }

int rs_world_layer_get(int index, char *name, unsigned long size, int *mode, int *loaded) {
    if (index < 0 || index >= TOD_NODES || !g_ready)
        return 0;
    int took = lock_enter(), requested = 0, ok = 0;
    TodNode *n = &g_nodes[index];
    if (!n->slot && node_state(n, &requested, loaded)) {
        const char *leaf = strrchr(n->bundle, '/');
        snprintf(name, size, "%s", leaf ? leaf + 1 : n->bundle);
        *mode = n->choice < 0 ? 0 : n->choice ? 1 : 2;
        ok = 1;
    }
    lock_leave(took);
    return ok;
}
void rs_world_layer_set(int index, int mode) {
    if (index < 0 || index >= TOD_NODES)
        return;
    int took = lock_enter();
    if (!g_nodes[index].slot)
        g_nodes[index].choice = mode == 1 ? 1 : mode == 2 ? 0 : -1;
    lock_leave(took);
}

#else
void hook_time_of_day(void) {}
void time_of_day_tick(void) {}
int rs_time_of_day(void) { return 0; }
void rs_time_of_day_set(int choice) { (void)choice; }
int rs_time_of_day_available(void) { return 0; }
const char *rs_time_of_day_status(void) { return "Not on this game version."; }
int rs_world_layer_get(int index, char *name, unsigned long size, int *mode, int *loaded) { return 0; }
void rs_world_layer_set(int index, int mode) {}
#endif
