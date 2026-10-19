// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// local_travel=1: ReSkate Extension/Travel/local_location_travel.cpp. Offline the location owner's catalogs (ferries,
// stadium door) stay empty and a travel goes to matchmaking. The client tick publishes the game's own destinations and
// access points; the three travel natives turn a request for one of them into a local Root + level load
// (notes/re/travel_location_travel.md).

#if defined(ADDR_TRAVEL_LOCATION_TYPE)
// pc/catalog/travel.py output for the ReSkateCache build 25414733 (destinations the game can load locally).
// Artwork: the live service's cdn:/ links (ps4-default renditions) copied into the orbiskate-assets repository, so the
// game's own image loader fetches them from there instead of EA's CDN (ReSkate travel_artwork_url).
#define RS_TRAVEL_ART(file) RS_ASSETS_URL "/travel/" file
static const char *const RS_MEDIUM_ICONS[3][2] = {
    // {white, black} per medium
    {"", ""},
    {RS_TRAVEL_ART("icon_water_white.png"), RS_TRAVEL_ART("icon_water_black.png")},
    {RS_TRAVEL_ART("icon_door_white.png"), RS_TRAVEL_ART("icon_door_black.png")},
};
static const struct {
    const char *id, *asset, *name, *description, *image;
    uint32_t medium; // 0 road, 1 water, 2 door
} RS_DESTINATIONS[] = {
    {"location_bam", RS_BAM_LEVEL, "San Van Downtown",
     "The city of skate. Head back to complete Challenges, Missions, and more.", RS_TRAVEL_ART("location_bam.png"), 1},
    {"location_isleofgrom", "Levels/Game/DingoLevel_Isle_of_Grom/DingoLevel_Isle_of_Grom", "Isle of Grom",
     "Head back to the Isle of Grom and see what\xe2\x80\x99s new! Complete Challenges, Missions, and more.",
     RS_TRAVEL_ART("location_isleofgrom.png"), 1},
    {"location_mpr", "Levels/Game/DingoLevel_MPR/DingoLevel_MPR", "SUMR Camp",
     "Get away from the city and set sail to the SUMR Camp, where the only thing to worry about is big airs and even "
     "bigger slams.",
     RS_TRAVEL_ART("location_mpr.png"), 1},
    {"location_stadium", "Levels/Game/DingoLevel_SDM/DingoLevel_SDM_Int_001/DingoLevel_SDM_Int_001", "San Van Open",
     "Welcome to the San Van Open! Head inside and check out the San Van inspired park and endless flow of the "
     "skatercross track.",
     RS_TRAVEL_ART("location_stadium.png"), 2},
};
#define RS_DESTINATION_COUNT (sizeof(RS_DESTINATIONS) / sizeof(RS_DESTINATIONS[0]))
static const struct {
    const char *id;
    uint8_t destinations[RS_DESTINATION_COUNT]; // indexes + 1 into RS_DESTINATIONS, 0 ends
} RS_ACCESS_POINTS[] = {
    {"accesspoint_bam_ferry", {3, 2}},        {"accesspoint_bam_stadium", {4}}, {"accesspoint_isleofgrom_ferry", {3, 1}},
    {"accesspoint_mpr_ferry", {1, 2}},        {"accesspoint_stadium_door", {1}},
};
#define RS_ACCESS_COUNT (sizeof(RS_ACCESS_POINTS) / sizeof(RS_ACCESS_POINTS[0]))

typedef uint64_t (*get_context_fn)(uint32_t);
typedef uint64_t (*model_find_fn)(uint64_t model, uint64_t type, uint64_t hash, uint32_t, uint8_t);
typedef uint64_t (*model_create_fn)(uint64_t model, uint64_t type, uint64_t hash, uint32_t, uint8_t, uint8_t);
typedef uint64_t (*model_value_fn)(uint64_t model, uint64_t handle, uint8_t, uint8_t);
typedef uint8_t (*model_publish_fn)(uint64_t model, uint64_t handle, uint64_t type, const void *data);
typedef void (*dispatch_fn)(uint64_t ctx, uint64_t type, const void *payload, const uint32_t *options, uint64_t);
typedef void (*cstring_assign_fn)(uint64_t *, const char *, uint32_t);
typedef uint64_t *(*prepare_fn)(uint64_t *out, const char *const *id);
typedef void (*matchmaking_request_fn)(uint64_t mgr, const char *first, const char *second);
typedef void (*attribute_request_fn)(const char *const *attributes, uint64_t options);

static uint64_t g_find, g_value;
static model_create_fn g_create;
static model_publish_fn g_publish;
static cstring_assign_fn g_assign;
static prepare_fn g_prepare;
static Detour g_request_detour, g_attribute_detour;
static volatile int g_request_installed, g_attribute_installed;
static volatile int g_travel_pending; // index + 1 into RS_DESTINATIONS, taken by the client tick

static uint32_t name_hash(const char *s) {
    uint32_t h = 5381;
    while (*s)
        h = h * 33 ^ (uint8_t)*s++;
    return h;
}

static int destination(const char *id) {
    char text[64];
    read_cstr((uint64_t)id, text, sizeof(text));
    for (size_t i = 0; text[0] && i < RS_DESTINATION_COUNT; i++)
        if (strcmp(text, RS_DESTINATIONS[i].id) == 0)
            return (int)i;
    return -1;
}

// ReSkate local_travel_request_map: the two graphs that pass the destination in their own page, not as an argument.
static int destination_in_vm(uint64_t vm) {
    static const struct {
        uint32_t key, id_offset, layout[10];
    } graphs[] = {
        {0xbbd6f228, 0x10, {48, 304, 101, 174, 3, 0, 1, 15, 1507328, 0}},                  // Matchmaker/OnInitiateLocationTravel
        {0x7812457a, 0x68, {64, 912, 341, 689, 7, 0, 9, 655414, 3211287, 264448}},         // NeighborhoodRank/OnEnterLocationSolo
    };
    uint64_t instance = vm ? stall_u64(vm + ADDR_VM_INSTANCE) : 0;
    uint64_t resource = instance ? stall_u64(instance) : 0;
    if (!resource || stall_u64(vm + ADDR_VM_RESOURCE) != resource || !readable(resource + ADDR_EXPRESSION_LAYOUT, 40, NULL, NULL))
        return -1;
    uint32_t key = stall_u32(resource + ADDR_EXPRESSION_KEY);
    for (size_t i = 0; i < sizeof(graphs) / sizeof(graphs[0]); i++) {
        if (key != graphs[i].key || memcmp((const void *)(resource + ADDR_EXPRESSION_LAYOUT), graphs[i].layout, 40) != 0)
            continue;
        uint64_t pages = instance + ((graphs[i].layout[0] + 15ull) & ~15ull), page = stall_u64(pages + 16);
        return page && page != ~0ull ? destination((const char *)stall_u64(page + graphs[i].id_offset)) : -1;
    }
    return -1;
}

static int g_current_destination; // index into RS_DESTINATIONS of the level we are on (the city at start)

// Graphs whose destination offset is not known: after the run, look through the first pages of the instance for a
// pointer to a destination id, other than the level we are on (its own id can sit in the page too).
static int destination_scan(uint64_t vm) {
    uint64_t instance = vm ? stall_u64(vm + ADDR_VM_INSTANCE) : 0;
    uint64_t resource = instance ? stall_u64(instance) : 0;
    if (!resource || resource == ~0ull || !readable(resource + ADDR_EXPRESSION_LAYOUT, 4, NULL, NULL))
        return -1;
    uint64_t pages = instance + ((stall_u32(resource + ADDR_EXPRESSION_LAYOUT) + 15ull) & ~15ull);
    for (int p = 0; p < 4; p++) {
        uint64_t page = stall_u64(pages + 8ull * p);
        if (!page || page == ~0ull || !readable(page, 0x200, NULL, NULL))
            continue;
        for (uint64_t o = 0; o < 0x200; o += 8) {
            uint64_t str = *(const volatile uint64_t *)(page + o);
            if (str < 0x10000 || !readable(str, 16, NULL, NULL) ||
                memcmp((const void *)str, "location_", 9) != 0)
                continue;
            int d = destination((const char *)str);
            if (d >= 0 && d != g_current_destination)
                return d;
        }
    }
    // Some ferry graphs hold their destination as a constant in the resource (0x47b964e9, the SUMR Camp ferry back,
    // has "location_bam" at +0x297 in the console dump).
    void *start, *end;
    if (!readable(resource, 16, &start, &end))
        return -1;
    uint64_t n = (uintptr_t)end - resource < 0x1000 ? (uintptr_t)end - resource : 0x1000;
    for (uint64_t o = 0; o + 16 <= n; o++) {
        const char *at = (const char *)(resource + o);
        if (at[0] != 'l' || memcmp(at, "location_", 9) != 0)
            continue;
        int d = destination(at);
        if (d >= 0 && d != g_current_destination)
            return d;
    }
    return -1;
}

static int destination_from_expression(void) {
    volatile uint64_t *slot = expression_slot();
    return destination_in_vm(slot ? *slot : 0);
}

// Every travel native call, local or not: what the ferry menu passes is not known on the console yet.
static void log_travel_call(const char *what, const char *a, const char *b, int d) {
    char ta[96] = "", tb[96] = "";
    if (a)
        read_cstr((uint64_t)a, ta, sizeof(ta));
    if (b)
        read_cstr((uint64_t)b, tb, sizeof(tb));
    volatile uint64_t *slot = expression_slot();
    uint64_t vm = slot ? *slot : 0, resource = vm ? stall_u64(vm + ADDR_VM_RESOURCE) : 0;
    rs_log("OrbiSkate: [+%lu ms] travel: %s '%s' '%s' -> %s (expression key 0x%x)", elapsed_ms(), what, ta, tb,
           d >= 0 ? RS_DESTINATIONS[d].id : "not local", resource && resource != ~0ull ? (unsigned)stall_u32(resource + ADDR_EXPRESSION_KEY) : 0u);
}

static int queue_travel(int d, const char *route) {
    if (d < 0)
        return 0;
    g_travel_pending = d + 1;
    g_current_destination = d;
    rs_log("OrbiSkate: [+%lu ms] travel: %s to '%s' queued (%s)", elapsed_ms(), RS_DESTINATIONS[d].name,
           RS_DESTINATIONS[d].asset, route);
    return 1;
}

// Matchmaker busy byte held by a local travel: set when a travel is queued from a graph, so the menu polls "in progress"
// instead of reporting the idle matchmaker as "Session was cancelled"; released once the destination level is up.
static volatile int g_busy_held; // 1 set, 2 level request sent, 3 left state 13
static int g_travel_finder; // probe_travel_graphs armed (first travel-loaded level up)

static void hold_busy(int on) {
    uint64_t mm = stall_u64(g_base + ADDR_MATCHMAKER);
    if (!mm || mm == ~0ull)
        return;
    if (on && !g_busy_held && !*(volatile uint8_t *)(mm + ADDR_MATCHMAKER_BUSY)) {
        *(volatile uint8_t *)(mm + ADDR_MATCHMAKER_BUSY) = 1;
        g_busy_held = 1;
    } else if (!on && g_busy_held) {
        *(volatile uint8_t *)(mm + ADDR_MATCHMAKER_BUSY) = 0;
        g_busy_held = 0;
    }
}

// expressions.c, before and after every expression run. On 1.29 the ferry graphs (NeighborhoodRank/OnEnterLocationSolo
// for Hedgemont, Matchmaker/OnInitiateLocationTravel expected for the way back) do not reach travel_request offline (a
// branch before it, pc 964 in OnEnterLocationSolo, condition not decoded): take the destination from the graph's page
// once it has run (notes/re/travel_matchmaker_probe.md).
void travel_from_expression(uint64_t vm, int after) {
    // Runs for every expression on every thread: no syscall before the key test.
    if (!g_find || !vm)
        return;
    uint64_t current = *(const volatile uint64_t *)(vm + ADDR_VM_RESOURCE);
    uint32_t key = current ? *(const volatile uint32_t *)(current + ADDR_EXPRESSION_KEY) : 0;
    // The graphs ReSkate reads at a known offset, then 0x47b964e9: it holds travel_request and the constant
    // "location_bam", and started when the SUMR Camp ferry was used (probe_travel_graphs, 2026-10-19); read by scanning.
    int known = key == 0x7812457a || key == 0xbbd6f228;
    if (!known && key != 0x47b964e9)
        return;
    if (!after)
        return;
    // A scan costs up to ~260 memory queries: at most one every 500 ms in case the graph runs every frame.
    static uint64_t s_scanned;
    uint64_t now = sceKernelGetProcessTime();
    if (!known) {
        if (now - s_scanned < 500000)
            return;
        s_scanned = now;
    }
    int d = known ? destination_in_vm(vm) : destination_scan(vm);
    static volatile int s_logged;
    if (__sync_fetch_and_add(&s_logged, 1) < 24)
        rs_log("OrbiSkate: [+%lu ms] travel: graph 0x%08x ran -> %s", elapsed_ms(), key,
               d >= 0 ? RS_DESTINATIONS[d].id : "no local destination");
    // Only after the run: set before, the busy byte could change the graph's branch and leave its page empty.
    if (d >= 0 && !g_travel_pending) {
        char route[24];
        snprintf(route, sizeof(route), "graph 0x%08x", key);
        hold_busy(1);
        queue_travel(d, route);
    }
}

// The native lookup returns two empty CStrings without the matchmaking catalog: keep the local destination in both, so
// either submission branch (scenario + attributes, or attributes alone) carries it.
static uint64_t *prepare_hook(uint64_t *out, const char *const *id) {
    uint64_t *result = g_prepare(out, id);
    int d = id ? destination(*id) : -1;
    log_travel_call("prepare", id ? *id : NULL, NULL, d);
    if (d >= 0 && out) {
        g_assign(&out[0], RS_DESTINATIONS[d].id, (uint32_t)strlen(RS_DESTINATIONS[d].id));
        g_assign(&out[1], RS_DESTINATIONS[d].id, (uint32_t)strlen(RS_DESTINATIONS[d].id));
    }
    return result;
}

static void matchmaking_request_hook(uint64_t mgr, const char *first, const char *second) {
    int d = destination(first);
    if (d < 0)
        d = destination_from_expression();
    log_travel_call("matchmaking request", first, second, d);
    if (!queue_travel(d, "scenario"))
        ((matchmaking_request_fn)g_request_detour.StubPtr)(mgr, first, second);
}

static void attribute_request_hook(const char *const *attributes, uint64_t options) {
    int d = attributes ? destination(*attributes) : -1;
    log_travel_call("attribute request", attributes ? *attributes : NULL, NULL, d);
    if (!queue_travel(d, "attributes"))
        ((attribute_request_fn)g_attribute_detour.StubPtr)(attributes, options);
}

// Matchmaker probe: the ferry menu reaches "matchmaking cancelled" without any of the three travel natives above. Log
// who starts and resets the matchmaker, with the caller chain (IDA addresses) and the running expression.
typedef uint64_t (*mm3_fn)(uint64_t, uint64_t, uint64_t);
static Detour g_mm_start_detour, g_mm_party_detour, g_mm_reset_detour;
static volatile int g_mm_start_installed, g_mm_party_installed, g_mm_reset_installed;

static void log_mm_call(const char *what, uint64_t a, uint64_t b, uint64_t c, const uint64_t *fp) {
    char chain[256];
    size_t n = 0;
    chain[0] = 0;
    for (int i = 0; i < 12 && fp && readable((uintptr_t)fp, 16, NULL, NULL) && n < sizeof(chain) - 20; i++) {
        uint64_t ret = fp[1];
        n += (size_t)snprintf(chain + n, sizeof(chain) - n, " %lx",
                              (unsigned long)(ret >= g_base && ret < g_seg_end ? ret - g_base + 0x400000 : ret));
        const uint64_t *next = (const uint64_t *)fp[0];
        if (next <= fp)
            break;
        fp = next;
    }
    volatile uint64_t *slot = expression_slot();
    uint64_t vm = slot ? *slot : 0, resource = vm ? stall_u64(vm + ADDR_VM_RESOURCE) : 0;
    rs_log("OrbiSkate: [+%lu ms] travel probe: %s(0x%lx, 0x%lx, 0x%lx) expression key 0x%x, callers%s", elapsed_ms(), what,
           (unsigned long)a, (unsigned long)b, (unsigned long)c,
           resource && resource != ~0ull ? (unsigned)stall_u32(resource + ADDR_EXPRESSION_KEY) : 0u, chain);
}

static uint64_t mm_start_hook(uint64_t a, uint64_t b, uint64_t c) {
    log_mm_call("matchmaking_start", a, b, c, __builtin_frame_address(0));
    return ((mm3_fn)g_mm_start_detour.StubPtr)(a, b, c);
}

static uint64_t mm_party_hook(uint64_t a, uint64_t b, uint64_t c) {
    log_mm_call("matchmaking_party_start", a, b, c, __builtin_frame_address(0));
    return ((mm3_fn)g_mm_party_detour.StubPtr)(a, b, c);
}

static uint64_t mm_reset_hook(uint64_t a, uint64_t b, uint64_t c) {
    log_mm_call("matchmaking_reset", a, b, c, __builtin_frame_address(0));
    return ((mm3_fn)g_mm_reset_detour.StubPtr)(a, b, c);
}

// Client tick: every matchmaker state change. State 4 is the constructor's value (sub_1FF8C60), not a failure left by
// the boot login; states 0-2 read as "in progress" (sub_256AC90), so the state is left alone.
static void watch_matchmaker(void) {
    static uint64_t s_last = ~0ull;
    uint64_t mm = stall_u64(g_base + ADDR_MATCHMAKER);
    uint64_t now = mm && mm != ~0ull ? stall_u32(mm + ADDR_MATCHMAKER_STATE) | stall_u8(mm + ADDR_MATCHMAKER_BUSY) << 32 : 0;
    if (now == s_last)
        return;
    s_last = now;
    rs_log("OrbiSkate: [+%lu ms] travel probe: matchmaker 0x%lx state %u busy %u", elapsed_ms(), (unsigned long)mm,
           (unsigned)(uint32_t)now, (unsigned)(now >> 32));
}

void hook_travel(void) {
    if (!cfg_enabled("local_travel")) {
        rs_log("OrbiSkate: local_travel disabled (local_travel=0)");
        return;
    }
    g_find = checked_function("model_find");
    g_value = checked_function("model_value");
    g_create = (model_create_fn)checked_site(&ADDR_CHALLENGE_SITES[0], "model_create");
    g_publish = (model_publish_fn)checked_site(&ADDR_CHALLENGE_SITES[1], "model_publish_value");
    g_assign = (cstring_assign_fn)checked_function("cstring_assign");
    g_prepare = (prepare_fn)checked_function("travel_prepare");
    if (!g_find || !g_value || !g_create || !g_publish || !g_assign || !g_prepare ||
        !checked_site(&ADDR_CHALLENGE_SITES[3], "challenge_dispatch")) {
        rs_log("OrbiSkate: local_travel: a function MISMATCH, nothing hooked");
        g_find = 0;
        return;
    }
    // Native table slot of travel_prepare: its 13-byte prologue reads a RIP-relative global, too short for the Detour.
    uint64_t original = (uint64_t)g_prepare, hook = (uint64_t)prepare_hook;
    apply_patch("local_travel prepare slot", "local_travel", g_base + ADDR_TRAVEL_PREPARE_SLOT, (const uint8_t *)&original,
                8, g_base + ADDR_TRAVEL_PREPARE_SLOT, (const uint8_t *)&hook, 8);
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0xc8 / 0xe8  (20 bytes, no RIP use)
    static const uint8_t request[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                        0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xc8, 0x00, 0x00, 0x00};
    static const uint8_t attribute[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xe8, 0x00, 0x00, 0x00};
    install_logging_hook("local_travel", "travel_matchmaking_request", &g_request_detour, (void *)matchmaking_request_hook,
                         request, sizeof(request), &g_request_installed);
    install_logging_hook("local_travel", "travel_attribute_request", &g_attribute_detour, (void *)attribute_request_hook,
                         attribute, sizeof(attribute), &g_attribute_installed);
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x2b8 / 0x1c8 / 0x18  (20, 20, 17 bytes, no RIP use)
    static const uint8_t start[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                      0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xb8, 0x02, 0x00, 0x00};
    static const uint8_t party[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                      0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xc8, 0x01, 0x00, 0x00};
    static const uint8_t reset[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                      0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x18};
    install_logging_hook("local_travel", "matchmaking_start", &g_mm_start_detour, (void *)mm_start_hook, start,
                         sizeof(start), &g_mm_start_installed);
    install_logging_hook("local_travel", "matchmaking_party_start", &g_mm_party_detour, (void *)mm_party_hook, party,
                         sizeof(party), &g_mm_party_installed);
    install_logging_hook("local_travel", "matchmaking_reset", &g_mm_reset_detour, (void *)mm_reset_hook, reset,
                         sizeof(reset), &g_mm_reset_installed);
    g_track_expressions = 1; // destination_from_expression reads the running expression
}

// A record's TypeInfo is initialised once its data pointer is set: {u32 hash, u16 flags, u16 size}.
static int type_ok(uint64_t type, uint32_t hash, uint32_t size) {
    uint64_t data = stall_u64(type);
    return data && data != ~0ull && stall_u32(data) == hash && (stall_u32(data + 4) >> 16) == size;
}

static uint32_t list_count(uint64_t model, uint64_t list) {
    uint64_t value = ((model_value_fn)g_value)(model, list, 0, 0), elements = 0;
    if (!value || !read_u64(value, &elements) || !elements)
        return 0;
    return stall_u32(elements - 4) & 0x7fffffff;
}

static uint64_t record(uint64_t model, uint64_t type, const char *id) {
    uint64_t h = ((model_find_fn)g_find)(model, type, name_hash(id), 0, 0);
    return h ? h : g_create(model, type, name_hash(id), 0, 0, 2);
}

// Client tick: ReSkate update_location_travel. Publishes the catalogs once per owner when the game's are empty, then
// runs a queued travel. ponytail: no model write lock, as neighborhoods.c.
void update_travel(uint64_t client) {
    static uint64_t s_done_owner;
    static int s_logged;
    if (!g_find)
        return;
    watch_matchmaker();
    // expr_trace=1: full census of the graphs (lags the game).
    static unsigned long s_last_trace;
    if (g_trace_on && cfg_enabled("expr_trace") && elapsed_ms() - s_last_trace >= 5000) {
        s_last_trace = elapsed_ms();
        probe_expressions();
    }
    // The way back from a travel-loaded level runs neither known travel graph: once such a level is up, count the
    // graphs and log those that hold travel or matchmaker natives (probe_travel_graphs).
    static unsigned long s_last_finder;
    if (g_travel_finder && g_trace_on && elapsed_ms() - s_last_finder >= 5000) {
        s_last_finder = elapsed_ms();
        probe_travel_graphs();
    }
    int pending = g_travel_pending;
    if (pending && __sync_bool_compare_and_swap(&g_travel_pending, pending, 0)) {
        request_level(client, RS_DESTINATIONS[pending - 1].asset);
        if (g_busy_held)
            g_busy_held = 2;
    }
    uint32_t state = *(const volatile uint32_t *)(client + ADDR_CLIENT_STATE);
    if (g_busy_held == 2 && state != 13)
        g_busy_held = 3;
    else if (g_busy_held == 3 && state == 13) {
        hold_busy(0);
        // probe_travel_graphs (g_travel_finder) is armed here by hand when looking for another travel graph.
    }
    uint64_t owner = stall_u64(g_base + ADDR_LOCATION_OWNER);
    if (!owner || owner == ~0ull || owner == s_done_owner)
        return;
    uint64_t locations = stall_u64(owner + ADDR_LOCATION_TRAVEL_LIST), access = stall_u64(owner + ADDR_LOCATION_ACCESS_LIST);
    uint64_t ctx = ((get_context_fn)(g_base + ADDR_MODEL_GET))(HASH_MODEL_DATABASE);
    uint32_t model_offset = stall_u32(g_base + ADDR_CONTEXT_MODEL_OFFSET);
    uint64_t model = ctx && ctx != ~0ull && model_offset != ~0u ? stall_u64(ctx + model_offset) : 0;
    uint64_t descriptor = stall_u64(g_base + ADDR_REFERENCE_TYPE);
    uint64_t array_type = descriptor && descriptor != ~0ull ? stall_u64(descriptor + 0x20) : 0;
    uint64_t location_type = g_base + ADDR_TRAVEL_LOCATION_TYPE, access_type = g_base + ADDR_TRAVEL_ACCESS_TYPE;
    if (!locations || !access || !model || model == ~0ull || !array_type)
        return;
    if (!type_ok(location_type, 0xf2b75989u, 0xc0) || !type_ok(access_type, 0x3d9c0623u, 0x28)) {
        if (!s_logged++)
            rs_log("OrbiSkate: travel: location/access record types not ready or MISMATCH");
        return;
    }
    s_done_owner = owner;
    if (list_count(model, locations) || list_count(model, access)) {
        rs_log("OrbiSkate: [+%lu ms] travel: the game has its own catalogs, left as is", elapsed_ms());
        return;
    }
    uint64_t empty_string = g_base + ADDR_EMPTY_STRING, empty_array = g_base + ADDR_EMPTY_ARRAY;
    struct {
        uint32_t capacity, count;
        uint64_t v[RS_DESTINATION_COUNT > RS_ACCESS_COUNT ? RS_DESTINATION_COUNT : RS_ACCESS_COUNT][2]; // {name, context}
    } refs = {RS_DESTINATION_COUNT, RS_DESTINATION_COUNT, {{0}}};
    for (size_t i = 0; i < RS_DESTINATION_COUNT; i++) {
        uint64_t v[0xc0 / 8] = {0};
        static const uint8_t strings[] = {0x10, 0x18, 0x20, 0x28, 0x30, 0x38, 0x40, 0x58, 0x68,
                                          0x70, 0x78, 0x80, 0x88, 0x90, 0x98, 0xa0};
        for (size_t k = 0; k < sizeof(strings); k++)
            v[strings[k] / 8] = empty_string;
        v[0x48 / 8] = v[0x50 / 8] = v[0x60 / 8] = empty_array;
        // Borrowed literals: the publish copies strings synchronously (ReSkate does the same).
        v[0x18 / 8] = v[0x20 / 8] = (uint64_t)RS_DESTINATIONS[i].id; // id, matchmaking catalog key (resolved locally)
        v[0x28 / 8] = v[0x90 / 8] = (uint64_t)RS_DESTINATIONS[i].name;
        v[0x80 / 8] = (uint64_t)RS_DESTINATIONS[i].description;
        // ReSkate's artwork fields: large image (+ default), black/white medium icons; the small image stays empty.
        v[0x40 / 8] = v[0x88 / 8] = (uint64_t)RS_DESTINATIONS[i].image;
        v[0x30 / 8] = (uint64_t)RS_MEDIUM_ICONS[RS_DESTINATIONS[i].medium][1];
        v[0x98 / 8] = (uint64_t)RS_MEDIUM_ICONS[RS_DESTINATIONS[i].medium][0];
        uint8_t *b = (uint8_t *)v;
        *(uint32_t *)(b + 0xa8) = RS_DESTINATIONS[i].medium;
        *(uint32_t *)(b + 0xb0) = name_hash(RS_DESTINATIONS[i].id);
        b[0xb4] = 1; // unlocked, no required entitlement
        uint64_t h = record(model, location_type, RS_DESTINATIONS[i].id);
        if (!h || !g_publish(model, h, location_type, v)) {
            rs_log("OrbiSkate: [+%lu ms] travel: location '%s' publish failed", elapsed_ms(), RS_DESTINATIONS[i].id);
            return;
        }
        refs.v[i][0] = (uint64_t)RS_DESTINATIONS[i].id;
        refs.v[i][1] = h;
    }
    const void *values = refs.v;
    int listed = g_publish(model, locations, array_type, &values);
    refs.capacity = refs.count = RS_ACCESS_COUNT;
    for (size_t i = 0; i < RS_ACCESS_COUNT; i++) {
        struct {
            uint32_t capacity, count, v[RS_DESTINATION_COUNT];
        } hashes = {RS_DESTINATION_COUNT, 0, {0}};
        for (size_t k = 0; k < RS_DESTINATION_COUNT && RS_ACCESS_POINTS[i].destinations[k]; k++)
            hashes.v[hashes.count++] = name_hash(RS_DESTINATIONS[RS_ACCESS_POINTS[i].destinations[k] - 1].id);
        uint64_t v[0x28 / 8] = {empty_string, empty_string, (uint64_t)RS_ACCESS_POINTS[i].id, (uint64_t)hashes.v,
                                empty_string};
        uint64_t h = record(model, access_type, RS_ACCESS_POINTS[i].id);
        if (!h || !g_publish(model, h, access_type, v)) {
            rs_log("OrbiSkate: [+%lu ms] travel: access point '%s' publish failed", elapsed_ms(), RS_ACCESS_POINTS[i].id);
            return;
        }
        refs.v[i][0] = (uint64_t)RS_ACCESS_POINTS[i].id;
        refs.v[i][1] = h;
    }
    listed += g_publish(model, access, array_type, &values);
    // The catalog-ready bytes the native location/access converters set last.
    *(volatile uint8_t *)(owner + ADDR_LOCATION_TRAVEL_READY) = 1;
    *(volatile uint8_t *)(owner + ADDR_LOCATION_ACCESS_READY) = 1;
    // Same events as the converters (ReSkate notify_location_travel), through the challenge dispatch.
    uint64_t game_ctx = stall_u64(client + ADDR_CLIENT_CONTEXT);
    const uint8_t event = 0;
    const uint32_t options[3] = {0, 1, 0};
    dispatch_fn dispatch = (dispatch_fn)(g_base + ADDR_CHALLENGE_SITES[3].offset);
    if (game_ctx && game_ctx != ~0ull) {
        dispatch(game_ctx, g_base + ADDR_TRAVEL_LOCATION_EVENT, &event, options, 0);
        dispatch(game_ctx, g_base + ADDR_TRAVEL_ACCESS_EVENT, &event, options, 0);
    }
    rs_log("OrbiSkate: [+%lu ms] travel: owner 0x%lx, %u destination(s) and %u access point(s) published (%d/2 list(s))",
           elapsed_ms(), (unsigned long)owner, (unsigned)RS_DESTINATION_COUNT, (unsigned)RS_ACCESS_COUNT, listed);
}
#else
void hook_travel(void) { rs_log("OrbiSkate: local_travel: no address for this game version"); }
void travel_from_expression(uint64_t vm, int after) {}
void update_travel(uint64_t client) {}
#endif
