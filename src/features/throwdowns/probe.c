// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/throwdowns/probe.h"

// throwdown_probe=1: stage 0 of notes/throwdowns_solo_plan.md, log only. The generic and fast slots of four throwdown
// native records (catalogue, parameters, UI player lookup, others allowed) are replaced by wrappers that call the original
// with the same arguments, return its result unchanged and log what it was asked and answered, with the graph (key and
// ten-u32 layout) that called it. The expression hooks log the PC throwdown graph keys once each when they run; the
// connection / save natives of triggers.c log the graphs they do not whitelist; the send_networked_event hook
// (net_probe.c) logs each distinct event hash / route / realm. Every log is deduplicated and capped.
//
// throwdown_offline=1: steps 1-2 of the solo plan (ReSkate native_throwdowns.cpp mode_available_hook / others_allowed_hook),
// through the same slot wrappers. A1: the catalogue map behind mode_available is filled from the backend's throwdowns_v1
// records, empty offline, so every throwdown became a Jam; when the original says false for JamSession / SpotBattle /
// ThrowdownSkate the wrapper answers true. A4: the others-allowed answer never comes offline; the wrapper answers true.
// A3: the UI player lookup (native ac72da4d) finds no model for the local player offline, so the placed throwdown's client
// registration retries QueryValidHostPlayer forever; when the original answers 0 in the client realm the wrapper answers the
// local UIPlayerInfo handle (ReSkate player_info_hook; needs local_player_card). Untested on console.

// Returns 1 the first time `key` enters `seen` (n slots, 0 = free); 0 when already there or the table is full.
int throwdown_probe_first(volatile uint32_t *seen, uint32_t n, uint32_t key) {
    if (!key)
        key = 1;
    for (uint32_t i = 0; i < n; i++) {
        if (seen[i] == key)
            return 0;
        if (!seen[i] && __sync_bool_compare_and_swap(&seen[i], 0, key))
            return 1;
        if (seen[i] == key)
            return 0;
    }
    return 0;
}

// Realm hash of the calling thread's game context (client 0xbf0f9789, server 0x98bdf455), 0 if none. Same TLS context as
// challenges.c probe_challenge_owner ([fs:0 - 1168], valid when byte [fs:0 - 1160] is 1). Log path only (syscalls).
uint32_t throwdown_probe_realm(void) {
#if defined(ADDR_CONTEXT_REALM_OFFSET)
    uint64_t fs0;
    __asm__ volatile("movq %%fs:0, %0" : "=r"(fs0));
    uint64_t ctx = stall_u8(fs0 - 1160) == 1 ? stall_u64(fs0 - 1168) : 0;
    uint64_t off = ctx && ctx != ~0ull ? stall_u32(g_base + ADDR_CONTEXT_REALM_OFFSET) : ~0ull;
    return off != ~0ull ? (uint32_t)stall_u32(ctx + off) : 0;
#else
    return 0;
#endif
}

#if defined(ADDR_TD_MODE_AVAILABLE_GENERIC)
static volatile int g_probe_on, g_offline;

// A1: the three stock mode ids of ReSkate (PC 0.32.2 game data; the probe's mode_available lines give the 1.29 ids).
static int stock_mode(const char *mode) {
    if (!mode)
        return 0;
    static const char *const ids[] = {"JamSession", "SpotBattle", "ThrowdownSkate"};
    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++)
        if (!strcmp(mode, ids[i]))
            return 1;
    return 0;
}

// Once per kind (A1 per mode id, A4 once): what was overridden.
static void log_override(const char *what) {
    static volatile uint32_t seen[8];
    uint32_t h = 5381;
    for (const char *c = what; *c; c++)
        h = (uint8_t)*c ^ (h * 33);
    if (throwdown_probe_first(seen, 8, h))
        rs_log("OrbiSkate: [+%lu ms] throwdown_offline: %s: no backend answer, reported true offline", elapsed_ms(), what);
}

#define LAYOUT_FMT "%u,%u,%u,%u,%u,%u,%u,%u,%u,%u"
#define LAYOUT_ARGS(l) l[0], l[1], l[2], l[3], l[4], l[5], l[6], l[7], l[8], l[9]

// Hot paths read the game's pointers directly (the original native has just used them, and triggers.c in_trigger_graph
// reads the VM the same way); readable() is a syscall, kept to the log path.
static void read_layout(uint64_t res, uint32_t layout[10]) {
    memset(layout, 0, 10 * sizeof(uint32_t));
    if (res && readable(res + ADDR_EXPRESSION_LAYOUT, 10 * sizeof(uint32_t), NULL, NULL))
        memcpy(layout, (const void *)(res + ADDR_EXPRESSION_LAYOUT), 10 * sizeof(uint32_t));
}

// Resource of the graph running on this thread (recorded by the expression hooks while g_track_expressions is set), 0 if none.
static uint64_t caller_resource(void) {
    volatile uint64_t *slot = expression_slot();
    uint64_t vm = slot ? *slot : 0;
    return vm ? *(const volatile uint64_t *)(vm + ADDR_VM_RESOURCE) : 0;
}

static uint32_t graph_key(uint64_t res) { return res ? *(const volatile uint32_t *)(res + ADDR_EXPRESSION_KEY) : 0; }

// PC 0.32.2 graph keys ReSkate's throwdown code matches (native_throwdowns.cpp): whether 1.29 runs the same keys, and
// with which layouts, is what this list answers.
static const struct {
    uint32_t key;
    const char *name;
} RS_TD_GRAPHS[] = {
    {0xb0c0ef5c, "InitWrapper (readiness)"},
    {0x95080714, "ClientVars.OnGameGroupIdUpdated (readiness)"},
    {0x170bc8dd, "OnIsLocalPlayerInActivityChanged (readiness)"},
    {0xe7a43930, "OnNetworkedEntityComponentDataUnmarshaled (readiness)"},
    {0x9c20247e, "OnEntitlementsChanged (readiness)"},
    {0x74d32688, "ActivityDataService.OnCheckLogin (readiness)"},
    {0x091ea871, "ActivityDataService.OnPopulateTDParams"},
    {0x1a0c8c31, "solo start predicate"},
    {0xc3999b06, "toolbox disabled predicate"},
    {0x224de9ab, "Client*Throwdown.EnterEnd a"},
    {0xd373badf, "Client*Throwdown.EnterEnd b"},
    {0x2ea80cac, "Client*Throwdown.EnterEnd c"},
    {0x1d82a056, "Client*Throwdown.EnterEnd d"},
    {0x3a5e5108, "activity pause / marker routing"},
    {0x6998ec4b, "QuitChallenge"},
};
#define RS_TD_GRAPH_COUNT (sizeof(RS_TD_GRAPHS) / sizeof(RS_TD_GRAPHS[0]))

// From both expression hooks, before the original runs: one key compare per graph, a log the first time each runs.
void throwdown_probe_expression(uint64_t vm) {
    static volatile uint32_t logged;
    if (!g_probe_on)
        return;
    uint64_t res = *(const volatile uint64_t *)(vm + ADDR_VM_RESOURCE);
    uint32_t key = graph_key(res);
    for (uint32_t i = 0; i < RS_TD_GRAPH_COUNT; i++) {
        uint32_t bit = 1u << i;
        if (key != RS_TD_GRAPHS[i].key || (logged & bit) || (__sync_fetch_and_or(&logged, bit) & bit))
            continue;
        uint32_t l[10];
        read_layout(res, l);
        rs_log("OrbiSkate: [+%lu ms] throwdown probe: graph 0x%08x (%s) runs, realm 0x%08x, layout " LAYOUT_FMT, elapsed_ms(), key,
               RS_TD_GRAPHS[i].name, throwdown_probe_realm(), LAYOUT_ARGS(l));
    }
}

// From the readiness natives of triggers.c when the calling graph is not in their whitelist: each new (graph, native) once,
// 48 max.
void throwdown_probe_graph(const char *native) {
    static volatile uint32_t seen[48];
    if (!g_probe_on)
        return;
    uint64_t res = caller_resource();
    uint32_t l[10], key = graph_key(res);
    if (!key || !throwdown_probe_first(seen, 48, key ^ (uint32_t)(uint8_t)native[0]))
        return;
    read_layout(res, l);
    rs_log("OrbiSkate: [+%lu ms] throwdown probe: %s asked by graph 0x%08x, realm 0x%08x, layout " LAYOUT_FMT, elapsed_ms(), native,
           key, throwdown_probe_realm(), LAYOUT_ARGS(l));
}

typedef uint64_t (*native3_fn)(uint64_t, uint64_t, uint64_t);
typedef uint64_t (*native2_fn)(uint64_t, uint64_t);
typedef uint64_t (*native1_fn)(uint64_t);
#define ORIGINAL(name) (g_base + ADDR_TD_##name##_FN)

// A1 catalogue: each (mode string, answer) once, 32 max. The original has just hashed the whole string and written *out.
static void log_mode(const char *entry, const char *mode, uint8_t answer) {
    static volatile uint32_t seen[32];
    if (!g_probe_on)
        return;
    char s[48];
    size_t n = 0;
    for (; mode && mode[n] && n < sizeof(s) - 1; n++)
        s[n] = mode[n];
    s[n] = 0;
    uint32_t h = 5381;
    for (const char *c = s; *c; c++)
        h = (uint8_t)*c ^ (h * 33);
    if (!throwdown_probe_first(seen, 32, h ^ answer))
        return;
    uint64_t res = caller_resource();
    uint32_t l[10], key = graph_key(res);
    read_layout(res, l);
    rs_log("OrbiSkate: [+%lu ms] throwdown probe: mode_available(%s) '%s' -> %u, graph 0x%08x, realm 0x%08x, layout " LAYOUT_FMT,
           elapsed_ms(), entry, s, answer, key, throwdown_probe_realm(), LAYOUT_ARGS(l));
}

// A1 offline answer: true for a stock mode the original refused. `answer` is the native's output byte.
static void offline_mode(const char *mode, volatile uint8_t *answer) {
    if (!g_offline || *answer || !stock_mode(mode))
        return;
    *answer = 1;
    log_override(mode);
}

static uint64_t mode_available_generic(uint64_t ctx, uint64_t out, uint64_t args) {
    uint64_t r = ((native3_fn)ORIGINAL(MODE_AVAILABLE_GENERIC))(ctx, out, args);
    const char *mode = **(const char *const *const *)args; // args[0] -> const char *
    log_mode("generic", mode, **(const uint8_t *const *)out);
    offline_mode(mode, *(volatile uint8_t **)out);
    return r;
}

static uint64_t mode_available_fast(uint64_t mode, uint64_t out) {
    uint64_t r = ((native2_fn)ORIGINAL(MODE_AVAILABLE_FAST))(mode, out);
    log_mode("fast", *(const char *const *)mode, *(const uint8_t *)out);
    offline_mode(*(const char *const *)mode, (volatile uint8_t *)out);
    return r;
}

// A2 parameters: callback delegate word and returned request (0 = no throwdowns_v1 container: never calls back). Each
// (graph, request null or not) once, 16 max.
static void log_parameters(const char *entry, uint64_t callback, uint64_t request) {
    static volatile uint32_t seen[16];
    if (!g_probe_on)
        return;
    uint64_t res = caller_resource();
    uint32_t l[10], key = graph_key(res);
    if (!throwdown_probe_first(seen, 16, key ^ (request ? 0x80000000u : 0)))
        return;
    read_layout(res, l);
    rs_log("OrbiSkate: [+%lu ms] throwdown probe: parameters(%s) callback %p word 0x%lx -> request 0x%lx, graph 0x%08x, realm "
           "0x%08x, layout " LAYOUT_FMT,
           elapsed_ms(), entry, (void *)callback, (unsigned long)stall_u64(callback), (unsigned long)request, key,
           throwdown_probe_realm(), LAYOUT_ARGS(l));
}

static uint64_t parameters_generic(uint64_t ctx, uint64_t out, uint64_t args) {
    uint64_t r = ((native3_fn)ORIGINAL(PARAMETERS_GENERIC))(ctx, out, args);
    log_parameters("generic", *(const uint64_t *)args, **(const uint64_t *const *)out);
    return r;
}

static uint64_t parameters_fast(uint64_t callback, uint64_t out) {
    uint64_t r = ((native2_fn)ORIGINAL(PARAMETERS_FAST))(callback, out);
    log_parameters("fast", callback, *(const uint64_t *)out);
    return r;
}

// A3 UI player lookup: each (id, found or not) once, 32 max.
static void log_player_info(const char *entry, uint32_t id, uint64_t model) {
    static volatile uint32_t seen[32];
    if (!g_probe_on || !throwdown_probe_first(seen, 32, id ^ (model ? 0x80000000u : 0)))
        return;
    uint64_t res = caller_resource();
    uint32_t l[10], key = graph_key(res);
    read_layout(res, l);
    rs_log("OrbiSkate: [+%lu ms] throwdown probe: player_info(%s) id 0x%x -> model 0x%lx, graph 0x%08x, realm 0x%08x, layout "
           LAYOUT_FMT,
           elapsed_ms(), entry, id, (unsigned long)model, key, throwdown_probe_realm(), LAYOUT_ARGS(l));
}

// True when the calling thread's game context is the client realm. Same TLS read as throwdown_probe_realm but with plain
// loads (script hot path, and the native has just used the same TLS context).
static int on_client_realm(void) {
    uint64_t fs0;
    __asm__ volatile("movq %%fs:0, %0" : "=r"(fs0));
    if (*(const volatile uint8_t *)(fs0 - 1160) != 1)
        return 0;
    uint64_t ctx = *(const volatile uint64_t *)(fs0 - 1168);
    return ctx && *(const volatile uint32_t *)(ctx + *(const volatile uint32_t *)(g_base + ADDR_CONTEXT_REALM_OFFSET)) == 0xbf0f9789u;
}

// A3 offline answer: the original found no UI model for `id`; hand out the local player's. Offline the client realm knows
// one native player and no relayed ones, so any id the registry misses is the local player's.
// ponytail: no sole-player id check (PC compares with the server participant id, whose PS4 offset is not located); add it
// when throwdown_relay gives other ids a model.
extern uint64_t local_player_info(void); // features/profile/player_card.c, 0 when the card is off or has no model yet
static void offline_player_info(uint32_t id, volatile uint64_t *out) {
    if (!g_offline || *out || !id || !on_client_realm())
        return;
    uint64_t info = local_player_info();
    if (!info)
        return;
    *out = info;
    static volatile uint32_t seen[4];
    if (throwdown_probe_first(seen, 4, id))
        rs_log("OrbiSkate: [+%lu ms] throwdown_offline: player_info id 0x%x: no UI model, answered the local player %#lx",
               elapsed_ms(), id, (unsigned long)info);
}

static uint64_t player_info_generic(uint64_t ctx, uint64_t out, uint64_t args) {
    uint64_t r = ((native3_fn)ORIGINAL(PLAYER_INFO_GENERIC))(ctx, out, args);
    uint32_t id = **(const uint32_t *const *)args;
    offline_player_info(id, *(volatile uint64_t **)out);
    log_player_info("generic", id, **(const uint64_t *const *)out);
    return r;
}

static uint64_t player_info_fast(uint64_t id, uint64_t out) {
    uint64_t r = ((native2_fn)ORIGINAL(PLAYER_INFO_FAST))(id, out);
    offline_player_info(*(const uint32_t *)id, (volatile uint64_t *)out);
    log_player_info("fast", *(const uint32_t *)id, *(const uint64_t *)out);
    return r;
}

// A4 others allowed: each (graph, answer) once, 16 max.
static void log_others(const char *entry, uint8_t answer) {
    static volatile uint32_t seen[16];
    if (!g_probe_on)
        return;
    uint64_t res = caller_resource();
    uint32_t l[10], key = graph_key(res);
    if (!throwdown_probe_first(seen, 16, key ^ answer))
        return;
    read_layout(res, l);
    rs_log("OrbiSkate: [+%lu ms] throwdown probe: others_allowed(%s) -> %u, graph 0x%08x, realm 0x%08x, layout " LAYOUT_FMT,
           elapsed_ms(), entry, answer, key, throwdown_probe_realm(), LAYOUT_ARGS(l));
}

// A4 offline answer: nobody to restrict offline.
static void offline_others(volatile uint8_t *answer) {
    if (!g_offline || *answer)
        return;
    *answer = 1;
    log_override("others_allowed");
}

static uint64_t others_allowed_generic(uint64_t ctx, uint64_t out) {
    uint64_t r = ((native2_fn)ORIGINAL(OTHERS_ALLOWED_GENERIC))(ctx, out);
    log_others("generic", **(const uint8_t *const *)out);
    offline_others(*(volatile uint8_t **)out);
    return r;
}

static uint64_t others_allowed_fast(uint64_t out) {
    uint64_t r = ((native1_fn)ORIGINAL(OTHERS_ALLOWED_FAST))(out);
    log_others("fast", *(const uint8_t *)out);
    offline_others((volatile uint8_t *)out);
    return r;
}

// After hook_expressions (the caller graph comes from the running-expression record).
void hook_throwdown_probe(void) {
    static const struct {
        uint64_t slot, expected;
        const char *site;
        void *hook;
    } slots[] = {
        {ADDR_TD_MODE_AVAILABLE_GENERIC, ADDR_TD_MODE_AVAILABLE_GENERIC_FN, "td_mode_available_generic", (void *)mode_available_generic},
        {ADDR_TD_MODE_AVAILABLE_FAST, ADDR_TD_MODE_AVAILABLE_FAST_FN, "td_mode_available_fast", (void *)mode_available_fast},
        {ADDR_TD_PARAMETERS_GENERIC, ADDR_TD_PARAMETERS_GENERIC_FN, "td_parameters_generic", (void *)parameters_generic},
        {ADDR_TD_PARAMETERS_FAST, ADDR_TD_PARAMETERS_FAST_FN, "td_parameters_fast", (void *)parameters_fast},
        {ADDR_TD_PLAYER_INFO_GENERIC, ADDR_TD_PLAYER_INFO_GENERIC_FN, "td_player_info_generic", (void *)player_info_generic},
        {ADDR_TD_PLAYER_INFO_FAST, ADDR_TD_PLAYER_INFO_FAST_FN, "td_player_info_fast", (void *)player_info_fast},
        {ADDR_TD_OTHERS_ALLOWED_GENERIC, ADDR_TD_OTHERS_ALLOWED_GENERIC_FN, "td_others_allowed_generic", (void *)others_allowed_generic},
        {ADDR_TD_OTHERS_ALLOWED_FAST, ADDR_TD_OTHERS_ALLOWED_FAST_FN, "td_others_allowed_fast", (void *)others_allowed_fast},
    };
    const size_t count = sizeof(slots) / sizeof(slots[0]);
    int probe = cfg_enabled("throwdown_probe"), offline = cfg_enabled("throwdown_offline");
    if (!probe && !offline) {
        rs_log("OrbiSkate: throwdown_probe and throwdown_offline disabled");
        return;
    }
    for (size_t i = 0; i < count; i++) {
        uint64_t at = g_base + slots[i].slot;
        if (!readable(at, 8, NULL, NULL) || stall_u64(at) != g_base + slots[i].expected ||
            checked_function(slots[i].site) != g_base + slots[i].expected) {
            rs_log("OrbiSkate: throwdown_probe: slot 0x%lx (%s) holds 0x%lx, expected 0x%lx with its bytes: nothing patched",
                   (unsigned long)slots[i].slot, slots[i].site, (unsigned long)(stall_u64(at) - g_base),
                   (unsigned long)slots[i].expected);
            return;
        }
    }
    if (probe && g_expr_hook_installed && g_expr_profiled_hook_installed)
        g_track_expressions = 1;
    else if (probe)
        rs_log("OrbiSkate: throwdown_probe: expression hooks not installed, graph keys will read 0");
    g_probe_on = probe;
    g_offline = offline;
    __sync_synchronize();
    for (size_t i = 0; i < count; i++)
        *(volatile uint64_t *)(g_base + slots[i].slot) = (uint64_t)slots[i].hook;
    rs_log("OrbiSkate: throwdown_probe: %zu native slots wrapped (log %s, offline catalogue + others allowed %s)", count,
           probe ? "on" : "off", offline ? "on" : "off");
}
#else
void throwdown_probe_expression(uint64_t vm) { (void)vm; }
void throwdown_probe_graph(const char *native) { (void)native; }
void hook_throwdown_probe(void) { rs_log("OrbiSkate: throwdown_probe: no address for this game version"); }
#endif
