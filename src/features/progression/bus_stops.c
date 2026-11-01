// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// local_bus_stops=1: ReSkate fixed_stop_entitlement_provider.cpp / fixed_stop_native_result.cpp. A CheckUsersEntitlements
// request made only of owned bus-stop entitlements (unlock_busstop_NNN[_collect], owned in the save database) is answered
// locally: every group member owns them. Anything else goes to the game (the server, absent offline).
// unlock_bus_stops=1: with no overlay menu, every stop is saved unlocked (ReSkate's progression busstop N 2 for each).
// notes/re/progression_check_entitlements.md

// The authored stops (ReSkate fast_travel_unlock.cpp): 1-39 and 48-50 in BAM, 40-47 on Isle of Grom, 63-68 in MPR.
int bus_stop_world(int number) {
    return number >= 40 && number <= 47 ? 1 : number >= 63 && number <= 68 ? 2 : number >= 1 && number <= 50 ? 0 : -1;
}
static int authored_stop(int number) { return bus_stop_world(number) >= 0; }

static void stop_ids(int number, char visible[32], char collected[40], char event[32]) {
    snprintf(visible, 32, "unlock_busstop_%03d", number);
    snprintf(collected, 40, "%s_collect", visible);
    snprintf(event, 32, "Collect_BusStop_%03d", number);
}

int bus_stop_state(int number) {
    char visible[32], collected[40], event[32];
    stop_ids(number, visible, collected, event);
    return save_db_entitlement(visible) != 1 ? 0 : save_db_entitlement(collected) == 1 ? 2 : 1;
}

// ReSkate Store::set_bus_stop_state: the visibility entitlement unless hidden, the collected one and the
// Collect_BusStop_NNN play event (count >= 1) only when unlocked. Saved stops show after the next level load.
void set_bus_stop_state(int number, int state) {
    if (!authored_stop(number) || state < 0 || state > 2)
        return;
    char visible[32], collected[40], event[32];
    stop_ids(number, visible, collected, event);
    save_db_set_entitlement(visible, state != 0);
    save_db_set_entitlement(collected, state == 2);
    save_db_set_play_event_count(event, state == 2, state == 2);
}

int unlock_all_bus_stops(void) {
    int granted = 0;
    for (int number = 1; number <= 68; number++)
        if (authored_stop(number) && bus_stop_state(number) != 2) {
            set_bus_stop_state(number, 2);
            granted++;
        }
    return granted;
}

// Client tick, until done: with unlock_bus_stops=1, every stop is saved unlocked once the save is loaded.
void unlock_bus_stops(void) {
    static int done;
    if (done || !save_db_ready())
        return;
    done = 1;
    if (cfg_enabled("unlock_bus_stops"))
        rs_log("OrbiSkate: [+%lu ms] unlock_bus_stops: %d stop(s) newly unlocked", elapsed_ms(), unlock_all_bus_stops());
}

#if defined(ADDR_CLIENT_GAME_MANAGER) && defined(ADDR_GAME_ALLOC_DEFAULT)
#define RS_MAX_MEMBERS 64
#define RS_MAX_IDS 64

typedef uint64_t *(*check_fn)(uint64_t *out, uint64_t *const *ids, uint64_t **callback);
typedef const char *(*member_eid_fn)(uint64_t member, const char *key);
typedef void (*element_destroy_fn)(void *element);
typedef void (*error_construct_fn)(uint64_t *, uint32_t, const char *);
typedef void (*cstring_assign_fn)(uint64_t *, const char *, uint32_t);
typedef uint64_t *(*game_alloc_fn)(uint64_t *heap_ref, uint64_t size, uint64_t flags);
typedef void (*game_free_fn)(uint64_t *heap_ref, void *p, uint64_t size);
typedef void (*fast_fn)(uint64_t *error, void *result);
typedef void (*slow_fn)(uint64_t **data, uint64_t *zero, void **args);

static Detour g_check_detour;
static volatile int g_check_installed;
static member_eid_fn g_member_eid;
static element_destroy_fn g_element_destroy;
static error_construct_fn g_error;
static cstring_assign_fn g_assign;

// Native result (PS4 sub_23B8950 error path, PC NativeResultVector / NativeResultElement).
typedef struct {
    void *data; // elements, after an 8-byte {capacity, count} header
    uint32_t owned_rows;
    uint8_t all_owned;
    uint8_t padding[3];
} Result;
typedef struct {
    uint64_t successful_ids; // CString array
    uint64_t eid;            // CString
    uint64_t failed_ids;     // CString array
    uint8_t owned;
    uint8_t padding[7];
} Element;

// unlock_busstop_NNN or unlock_busstop_NNN_collect, NNN one of the authored stops (1-50, 63-68), owned when saved so.
static int owned_bus_stop(const char *id) {
    char text[64];
    read_cstr((uint64_t)id, text, sizeof(text));
    if (strncmp(text, "unlock_busstop_", 15) != 0)
        return 0;
    const char *n = text + 15;
    if (n[0] < '0' || n[0] > '9' || n[1] < '0' || n[1] > '9' || n[2] < '0' || n[2] > '9' ||
        (n[3] && strcmp(n + 3, "_collect") != 0))
        return 0;
    return authored_stop((n[0] - '0') * 100 + (n[1] - '0') * 10 + (n[2] - '0')) && save_db_entitlement(text) == 1;
}

static uint64_t *alloc_array(game_alloc_fn alloc, uint32_t count, uint32_t size) {
    uint64_t heap = 0; // the default heap, as the native code's own allocations (off_C5FA460(&zero, size, 0))
    uint32_t *block = (uint32_t *)alloc(&heap, 8 + (uint64_t)count * size, 0);
    if (!block)
        return NULL;
    block[0] = block[1] = count;
    memset(block + 2, 0, (size_t)count * size);
    return (uint64_t *)(block + 2);
}

// Why a request went to the game, logged for the first RS_MAX_FORWARD_LOGS requests (no "answered" line in the run of
// 2026-10-22: the stops never showed on the map).
#define RS_MAX_FORWARD_LOGS 12
static int forwarded(uint64_t data, uint32_t count, const char *why) {
    static volatile uint32_t logged;
    if (__sync_fetch_and_add(&logged, 1) >= RS_MAX_FORWARD_LOGS)
        return 0;
    char first[64] = "";
    if (data && count)
        read_cstr(stall_u64(data), first, sizeof(first));
    rs_log("OrbiSkate: [+%lu ms] bus stops: request of %u id(s) (first '%s') forwarded: %s", elapsed_ms(), count, first, why);
    return 0;
}

// Completes the request as the server would, then releases our copy (the callback copies what it keeps, as the
// native error path shows). Returns 0 if the request must go to the game.
static int complete(uint64_t *out, uint64_t *const *ids, uint64_t **callback) {
    uint64_t data = ids ? (uint64_t)*ids : 0;
    uint32_t count = data ? stall_u32(data - 4) & 0x7fffffff : 0;
    if (!count || count > RS_MAX_IDS || !callback || !*callback)
        return forwarded(data, count, "no ids, too many or no callback");
    for (uint32_t i = 0; i < count; i++)
        if (!owned_bus_stop((const char *)stall_u64(data + i * 8ull)))
            return forwarded(data, count, "an id is not an owned bus stop");
    uint64_t cgm = stall_u64(g_base + ADDR_CLIENT_GAME_MANAGER), group = cgm ? stall_u64(cgm + 0x68) : 0;
    uint64_t begin = group ? stall_u64(group + 0x88) : 0, end = group ? stall_u64(group + 0x90) : 0;
    if (!begin || end < begin || (end - begin) % 16 || (end - begin) / 16 > RS_MAX_MEMBERS)
        return forwarded(data, count, group ? "group member list empty or invalid" : "no client game manager group");
    const char *eids[RS_MAX_MEMBERS];
    uint32_t eid_count = 0;
    for (uint64_t it = begin; it < end; it += 16) {
        uint64_t member = stall_u64(it + 8);
        const char *eid = member ? g_member_eid(member, "eid") : NULL;
        int duplicate = !eid || !eid[0];
        for (uint32_t k = 0; !duplicate && k < eid_count; k++)
            duplicate = strcmp(eids[k], eid) == 0;
        if (!duplicate)
            eids[eid_count++] = eid;
    }
    if (!eid_count)
        return forwarded(data, count, "no group member has an eid");
    for (uint32_t i = 1; i < eid_count; i++) // sorted, as ReSkate gather_group_eids
        for (uint32_t k = i; k > 0 && strcmp(eids[k - 1], eids[k]) > 0; k--) {
            const char *t = eids[k];
            eids[k] = eids[k - 1], eids[k - 1] = t;
        }
    game_alloc_fn alloc = *(game_alloc_fn *)(g_base + ADDR_GAME_ALLOC_DEFAULT);
    game_free_fn release = *(game_free_fn *)(g_base + ADDR_GAME_FREE);
    Element *elements = (Element *)alloc_array(alloc, eid_count, sizeof(Element));
    if (!elements)
        return forwarded(data, count, "allocation failed");
    uint64_t empty_string = g_base + ADDR_EMPTY_STRING, empty_array = g_base + ADDR_EMPTY_ARRAY;
    for (uint32_t i = 0; i < eid_count; i++) {
        Element *e = &elements[i];
        e->eid = empty_string;
        e->failed_ids = e->successful_ids = empty_array;
        uint64_t *owned = alloc_array(alloc, count, 8);
        if (owned) {
            for (uint32_t k = 0; k < count; k++) {
                const char *id = (const char *)stall_u64(data + k * 8ull);
                owned[k] = empty_string;
                g_assign(&owned[k], id, (uint32_t)strlen(id));
            }
            e->successful_ids = (uint64_t)owned;
        }
        g_assign(&e->eid, eids[i], (uint32_t)strlen(eids[i]));
        e->owned = owned != NULL;
    }
    // The reducer stores the number of true rows and the AND of every row.
    Result result = {elements, eid_count, 1, {0}};
    uint64_t error[5] = {0};
    g_error(error, 0, "");
    uint64_t descriptor = stall_u64((uint64_t)*callback);
    fast_fn fast = (fast_fn)stall_u64(descriptor + 64);
    if (fast && !stall_u8(descriptor + 104)) {
        fast(error, &result);
    } else {
        uint64_t data_word = stall_u64(descriptor + 56), *data_ref = &data_word, zero = 0;
        void *args[2] = {error, &result};
        ((slow_fn)stall_u64(descriptor + 48))(&data_ref, &zero, args);
    }
    for (uint32_t i = 0; i < eid_count; i++)
        g_element_destroy(&elements[i]);
    uint64_t heap = 0;
    release(&heap, (uint8_t *)elements - 8, 8 + (uint64_t)eid_count * sizeof(Element));
    *out = 0; // no future: the callback already ran
    rs_log("OrbiSkate: [+%lu ms] bus stops: %u entitlement(s) answered owned for %u group member(s)", elapsed_ms(), count,
           eid_count);
    return 1;
}

static uint64_t *check_hook(uint64_t *out, uint64_t *const *ids, uint64_t **callback) {
    if (complete(out, ids, callback))
        return out;
    return ((check_fn)g_check_detour.StubPtr)(out, ids, callback);
}

void hook_bus_stops(void) {
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x108  (20 bytes, no RIP use)
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x08, 0x01, 0x00, 0x00};
    if (!cfg_enabled("local_bus_stops")) {
        rs_log("OrbiSkate: local_bus_stops disabled (local_bus_stops=0)");
        return;
    }
    g_member_eid = (member_eid_fn)checked_function("group_member_value");
    g_element_destroy = (element_destroy_fn)checked_function("entitlement_result_destroy");
    g_error = (error_construct_fn)checked_function("error_construct");
    g_assign = (cstring_assign_fn)checked_function("cstring_assign");
    if (!g_member_eid || !g_element_destroy || !g_error || !g_assign || !*(uint64_t *)(g_base + ADDR_GAME_ALLOC_DEFAULT) ||
        !*(uint64_t *)(g_base + ADDR_GAME_FREE)) {
        rs_log("OrbiSkate: local_bus_stops: a function MISMATCH, nothing hooked");
        return;
    }
    install_logging_hook("local_bus_stops", "check_users_entitlements", &g_check_detour, (void *)check_hook, displaced,
                         sizeof(displaced), &g_check_installed);
}
#else
void hook_bus_stops(void) { rs_log("OrbiSkate: local_bus_stops: no address for this game version"); }
#endif
