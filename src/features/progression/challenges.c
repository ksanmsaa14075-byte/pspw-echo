// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// Challenge begin/end requests (notes/re/progression_challenge_requests.md). log_challenges=1 logs every request.
// local_challenges=1 answers the requests for challenges of the local catalog as ReSkate's challenge_request: the hook
// returns a real request reference (rs_challenge_request_create) and keeps a copy of the VM callback; the client tick
// saves the attempt / receipt (save_db) and runs the callback with success, through the game's own invokers.
// Other ids go to the native request (and its "RealmAmpHub" / backend errors).
typedef uint64_t *(*challenge_request_fn)(uint64_t *, const char *const *, const char *const *, uint64_t, uint64_t);
typedef void (*delegate_manager_fn)(uint64_t *, const uint64_t *, int);
typedef void (*challenge_invoke_fn)(uint64_t *, uint64_t *);
typedef void (*request_create_fn)(uint64_t *, uint64_t);
typedef void (*error_construct_fn)(uint64_t *, uint32_t, const char *);
static Detour g_challenge_detour[10];
static volatile int g_challenge_hook_installed[10];

#define RS_MAX_PENDING_CHALLENGES 8
#define RS_MAX_CHALLENGE_PLAYERS 16
typedef struct {
    int ending;
    char id[64];
    uint64_t storage[2]; // end: {delegate, CString[] players}; begin: {delegate}
    int player_count, local_player, goal_count;
    char players[RS_MAX_CHALLENGE_PLAYERS][64];
    char goals[SAVE_DB_MAX_CHALLENGE_GOALS][64];
    const char *reject; // set when the request is invalid: answered with an error
    int local_delivery; // end of the local player's own result (empty player id, alone): its completion is delivered
} PendingChallenge;
static PendingChallenge g_pending_challenges[RS_MAX_PENDING_CHALLENGES];
static int g_pending_challenge_count;
static uint32_t g_challenge_attempts[64]; // attempt begun this session, by catalog slot (ReSkate r.attempts)
static char g_challenge_attempt_ids[64][64];
// Armed while the end callback of the local player's result runs (game thread): deliver_challenge_completion.
static struct {
    int armed, delivered;
    int32_t code;
    const char *blocked;
} g_delivery;

static int local_challenge(const char *id) {
    const SaveDbChallenge *list = NULL;
    int n = cfg_enabled("local_challenges") ? save_db_challenges(&list) : 0;
    for (int i = 0; i < n; i++)
        if (strcmp(list[i].id, id) == 0)
            return list[i].available;
    return 0;
}

static uint32_t *attempt_slot(const char *id, int create) {
    for (int i = 0; i < 64; i++)
        if (strcmp(g_challenge_attempt_ids[i], id) == 0)
            return &g_challenge_attempts[i];
    for (int i = 0; create && i < 64; i++)
        if (!g_challenge_attempt_ids[i][0]) {
            strcpy(g_challenge_attempt_ids[i], id);
            return &g_challenge_attempts[i];
        }
    return NULL;
}

// Array of CString at p (count at -4): copies up to max strings, -1 if unreadable or too many.
static int read_cstr_array(uint64_t p, char out[][64], int max, uint32_t stride) {
    int64_t n = native_count(p, stride, (uint32_t)max);
    for (int64_t i = 0; i < n; i++)
        read_cstr(stall_u64(p + (uint64_t)i * stride), out[i], 64);
    return (int)n;
}

static uint64_t *local_challenge_request(int ending, uint64_t *out, const char *id, const char *const *player,
                                         uint64_t values, uint64_t callback) {
    uint64_t manager = checked_function("challenge_delegate_manager"), create = checked_function("challenge_request_create");
    uint64_t backend = 0;
    if (!manager || !create || g_pending_challenge_count == RS_MAX_PENDING_CHALLENGES ||
        !read_u64(g_base + ADDR_ENGINE_BACKEND_SERVICES, &backend) || !backend)
        return NULL;
    PendingChallenge *r = &g_pending_challenges[g_pending_challenge_count];
    memset(r, 0, sizeof(*r));
    r->ending = ending;
    strcpy(r->id, id);
    char local[64];
    read_cstr(player ? stall_u64((uint64_t)player) : 0, local, sizeof(local));
    uint64_t list = values ? stall_u64(values) : 0;
    if (!ending) {
        r->player_count = read_cstr_array(list, r->players, RS_MAX_CHALLENGE_PLAYERS, 8);
        if (r->player_count < 0)
            r->reject = "invalid participants";
    } else {
        // Participants: {CString player, CString[] goals} (16 bytes); the local player's goals are its result.
        int64_t n = native_count(list, 16, RS_MAX_CHALLENGE_PLAYERS);
        r->local_player = -1;
        for (int64_t i = 0; i < n; i++) {
            read_cstr(stall_u64(list + (uint64_t)i * 16), r->players[i], 64);
            if (strcmp(r->players[i], local) == 0 && r->local_player < 0) {
                r->local_player = (int)i;
                r->goal_count = read_cstr_array(stall_u64(list + (uint64_t)i * 16 + 8), r->goals,
                                                SAVE_DB_MAX_CHALLENGE_GOALS, 8);
            }
        }
        r->player_count = n < 0 ? 0 : (int)n;
        r->local_delivery = !local[0] && r->player_count == 1 && !r->players[0][0];
        uint32_t *attempt = attempt_slot(id, 0);
        r->reject = n <= 0                ? "invalid participants"
                    : r->local_player < 0 ? "local player not among the participants"
                    : r->goal_count < 0   ? "invalid goals"
                    : !attempt || !*attempt ? "challenge has not begun locally"
                                            : NULL;
    }
    ((delegate_manager_fn)manager)(&r->storage[0], (const uint64_t *)callback, 1); // copy of the VM callback
    *out = 0;
    ((request_create_fn)create)(out, stall_u64(backend + 8)); // its reference goes to the VM, as the native's
    g_pending_challenge_count++;
    return out;
}

static uint64_t *challenge_request(int ending, uint64_t caller, uint64_t *out, const char *const *id,
                                   const char *const *player, uint64_t values, uint64_t callback) {
    char id_text[96], player_text[64];
    read_cstr(id ? (uint64_t)*id : 0, id_text, sizeof(id_text));
    read_cstr(player ? (uint64_t)*player : 0, player_text, sizeof(player_text));
    uint64_t *r = strlen(id_text) < 64 && local_challenge(id_text)
                      ? local_challenge_request(ending, out, id_text, player, values, callback)
                      : NULL;
    int local = r != NULL;
    if (!r)
        r = ((challenge_request_fn)g_challenge_detour[ending].StubPtr)(out, id, player, values, callback);
    if (cfg_enabled("log_challenges") || local)
        rs_log("OrbiSkate: [+%lu ms] challenge %s '%s' player '%s' values 0x%lx callback 0x%lx -> %s request 0x%lx, from "
               "Ghidra 0x%lx",
               elapsed_ms(), ending ? "end" : "begin", id_text, player_text, (unsigned long)values,
               (unsigned long)callback, local ? "local" : "native", (unsigned long)(out ? *out : 0),
               (unsigned long)ghidra(caller));
    return r;
}

// Client tick: save, then answer each local request through the game's callback invoker.
void update_challenge_requests(void) {
    if (!g_pending_challenge_count)
        return;
    uint64_t manager = checked_function("challenge_delegate_manager"), begin = checked_function("challenge_begin_invoke"),
             end = checked_function("challenge_end_invoke"), error_ctor = checked_function("error_construct");
    for (int k = 0; k < g_pending_challenge_count; k++) {
        PendingChallenge *r = &g_pending_challenges[k];
        uint32_t attempt = 0;
        if (!r->reject && !r->ending) {
            attempt = save_db_challenge_begin(r->id);
            uint32_t *slot = attempt_slot(r->id, 1);
            if (!attempt || !slot)
                r->reject = "attempt not saved";
            else
                *slot = attempt;
        } else if (!r->reject) {
            attempt = *attempt_slot(r->id, 0);
            const char *goals[SAVE_DB_MAX_CHALLENGE_GOALS];
            for (int i = 0; i < r->goal_count; i++)
                goals[i] = r->goals[i];
            if (!save_db_challenge_end(r->id, attempt, goals, r->goal_count))
                r->reject = "result not saved";
        }
        uint64_t error[5] = {g_base + ADDR_EMPTY_STRING, 0, 0, 0, 0};
        if (r->reject && error_ctor)
            ((error_construct_fn)error_ctor)(error, 0xc5365a61u, "OrbiSkate could not save challenge progress");
        if (r->ending && end && manager) {
            // Players array as the native: element pointers, count at -4.
            static struct {
                uint32_t capacity, count;
                const char *v[RS_MAX_CHALLENGE_PLAYERS];
            } players;
            players.capacity = players.count = (uint32_t)r->player_count;
            for (int i = 0; i < r->player_count; i++)
                players.v[i] = r->players[i];
            r->storage[1] = (uint64_t)players.v;
            g_delivery.armed = r->local_delivery, g_delivery.delivered = 0, g_delivery.blocked = "callback not observed";
            memcpy(&g_delivery.code, (const uint8_t *)error + 32, 4);
            ((challenge_invoke_fn)end)(error, r->storage);
            g_delivery.armed = 0;
            if (r->local_delivery)
                rs_log("OrbiSkate: [+%lu ms] local challenge end '%s': completion %s%s", elapsed_ms(), r->id,
                       g_delivery.delivered ? "delivered" : "BLOCKED at ", g_delivery.delivered ? "" : g_delivery.blocked);
        } else if (!r->ending && begin && manager) {
            ((challenge_invoke_fn)begin)(error, r->storage);
        }
        if (manager)
            ((delegate_manager_fn)manager)(&r->storage[0], NULL, 0); // release our copy
        rs_log("OrbiSkate: [+%lu ms] local challenge %s '%s' attempt %u, %d goal(s): %s", elapsed_ms(),
               r->ending ? "end" : "begin", r->id, attempt, r->goal_count, r->reject ? r->reject : "saved");
    }
    g_pending_challenge_count = 0;
}

static uint64_t *challenge_begin_hook(uint64_t *out, const char *const *id, const char *const *player, uint64_t values,
                                      uint64_t callback) {
    return challenge_request(0, (uint64_t)__builtin_return_address(0), out, id, player, values, callback);
}

static uint64_t *challenge_end_hook(uint64_t *out, const char *const *id, const char *const *player, uint64_t values,
                                    uint64_t callback) {
    return challenge_request(1, (uint64_t)__builtin_return_address(0), out, id, player, values, callback);
}

// rs_challenge_select(owner, char **id) inlines the catalog lookup (owner +0x38/+0x40). On a miss it builds the activity
// from the authored prefab ("default" model, returns 1); ReSkate's challenge_select_hook forces that path for local
// challenges, whose catalog entries carry no rules. Here the lookup is inlined, so the map is swapped for an empty one
// during the call. ponytail: other threads see an empty map for that call; per-call flag if that ever matters.
// notes/re/progression_challenge_owner.md
#if defined(ADDR_CHALLENGES_BUCKETS)
typedef uint8_t (*challenge_select_fn)(uint64_t, const char *const *);
static uint64_t challenge_map_lookup(uint64_t map, const char *key);
// The prefab path names the activity "default" (title, field 1 at +0x38; description, field 2 at +0x40): the challenge
// screen showed "ERR default". As ReSkate's fill_text (update_selected_challenge_progress), our catalog's keys replace them.
static void name_selected(uint64_t owner, const char *id) {
    typedef uint64_t (*field_fn)(uint64_t, uint64_t, uint32_t, uint32_t, uint8_t);
    typedef uint8_t (*publish_fn)(uint64_t, uint64_t, uint64_t, const void *);
    field_fn field = (field_fn)checked_function("model_field");
    publish_fn publish = (publish_fn)checked_site(&ADDR_CHALLENGE_SITES[1], "model_publish_value");
    uint64_t mgr = stall_u64(owner + ADDR_CHALLENGES_MANAGER), activity = stall_u64(owner + ADDR_CHALLENGES_SELECTED);
    const SaveDbChallenge *list = NULL, *c = NULL;
    for (int i = 0, n = save_db_challenges(&list); i < n && !c; i++)
        if (strcmp(list[i].id, id) == 0)
            c = &list[i];
    if (!field || !publish || !c || !mgr || mgr == ~0ull || !activity || activity == ~0ull)
        return;
    const char *text[2] = {c->title_key[0] ? c->title_key : c->id, c->description_key};
    for (uint32_t k = 0; k < 2; k++) {
        uint64_t f = text[k][0] ? field(mgr, activity, k + 1, ~0u, 0) : 0;
        if (f)
            publish(mgr, f, g_base + ADDR_STRING_TYPE, &text[k]);
    }
    // The prefab path leaves the kind handle (field 13, +0x8) at 0: the label above the title read "ERR". Our catalog's kind.
    uint64_t kind = challenge_map_lookup(owner + ADDR_CHALLENGES_KINDS, c->type), f = kind ? field(mgr, activity, 13, ~0u, 0) : 0;
    if (f)
        publish(mgr, f, g_base + ADDR_UINT64_TYPE, &kind);
}

static uint8_t challenge_select_hook(uint64_t owner, const char *const *id) {
    static uint64_t empty_buckets[2];
    int local = id && *id && local_challenge(*id);
    uint64_t buckets = 0;
    uint32_t count = 0;
    if (local) {
        buckets = *(volatile uint64_t *)(owner + ADDR_CHALLENGES_BUCKETS);
        count = *(volatile uint32_t *)(owner + ADDR_CHALLENGES_BUCKET_COUNT);
        *(volatile uint64_t *)(owner + ADDR_CHALLENGES_BUCKETS) = (uint64_t)empty_buckets;
        *(volatile uint32_t *)(owner + ADDR_CHALLENGES_BUCKET_COUNT) = 1;
    }
    uint8_t authored = ((challenge_select_fn)g_challenge_detour[2].StubPtr)(owner, id);
    if (local) {
        *(volatile uint64_t *)(owner + ADDR_CHALLENGES_BUCKETS) = buckets;
        *(volatile uint32_t *)(owner + ADDR_CHALLENGES_BUCKET_COUNT) = count;
        if (authored)
            name_selected(owner, *id);
    }
    static volatile int logs;
    if (__sync_fetch_and_add(&logs, 1) < 32) {
        char name[64] = {0};
        if (id)
            read_cstr((uint64_t)*id, name, sizeof(name));
        rs_log("OrbiSkate: [+%lu ms] challenge select '%s': %s, returned %u", elapsed_ms(), name,
               local ? "local, authored prefab" : "native", authored);
    }
    return authored;
}
#endif

// rs_challenge_available(char **id) asks EA's challenges_v2_v2 service, absent offline: false, so the activity never sends its
// begin and end requests (console 2026-10-27: two challenges selected, no begin/end, the pause menu stuck after the second).
// ReSkate challenge_available_hook. notes/re/progression_challenge_available.md
typedef uint8_t (*challenge_available_fn)(const char *const *);
// An id outside the local catalog, logged once each (the 32-line caps hid them): the world challenges with no catalog entry
// (Bonski Skatepark's ID_CHALLENGE_PLOT14_QUALPROTO_001, "<n>m" markers in San Van, report of 2026-10-29) are looked for here.
// ponytail: unlocked table, a racing duplicate line is harmless.
static int first_seen(char seen[128][64], const char *name) {
    for (int i = 0; i < 128; i++) {
        if (strcmp(seen[i], name) == 0)
            return 0;
        if (!seen[i][0]) {
            strcpy(seen[i], name);
            return 1;
        }
    }
    return 0;
}
static int first_native(const char *name) {
    static char seen[128][64];
    return first_seen(seen, name);
}

static uint8_t challenge_available_hook(const char *const *id) {
    char name[64] = {0};
    if (id)
        read_cstr((uint64_t)*id, name, sizeof(name));
    const int local = name[0] && strlen(name) < 63 && local_challenge(name);
    const uint8_t available = local ? 1 : ((challenge_available_fn)g_challenge_detour[3].StubPtr)(id);
    static volatile int logs;
    if (__sync_fetch_and_add(&logs, 1) < 32 || (!local && name[0] && first_native(name)))
        rs_log("OrbiSkate: [+%lu ms] challenge available '%s': %s, returned %u", elapsed_ms(), name, local ? "local" : "native",
               available);
    return available;
}

// log_challenges=1: the start path, from the client's request to the server realm's StartChallenge (PC
// challenge_start_request / StartChallenge thunk), logged and passed through. A String is one char pointer.
static const char *str_of(const char *const *s) { return s && readable((uint64_t)s, 8, NULL, NULL) && *s ? *s : "?"; }
typedef uint64_t (*start_request_fn)(uint64_t, const char *const *, const char *const *, uint32_t);
static uint64_t start_request_log(int k, uint64_t unused, const char *const *series, const char *const *id, uint32_t contest) {
    rs_log("OrbiSkate: [+%lu ms] challenge start request %c: '%s' series '%s' contest %u", elapsed_ms(), 'a' + k, str_of(id),
           str_of(series), contest & 0xff);
    return ((start_request_fn)g_challenge_detour[4 + k].StubPtr)(unused, series, id, contest);
}
static uint64_t start_request_a_hook(uint64_t u, const char *const *s, const char *const *i, uint32_t c) { return start_request_log(0, u, s, i, c); }
static uint64_t start_request_b_hook(uint64_t u, const char *const *s, const char *const *i, uint32_t c) { return start_request_log(1, u, s, i, c); }
typedef uint64_t (*start_server_fn)(uint64_t, const char *const *, uint64_t, const char *const *, uint32_t, uint64_t, uint32_t, uint32_t,
                                    uint32_t);
static uint64_t start_server_hook(uint64_t coordinator, const char *const *series, uint64_t participants, const char *const *id,
                                  uint32_t coop, uint64_t group, uint32_t host, uint32_t available, uint32_t contest) {
    rs_log("OrbiSkate: [+%lu ms] challenge StartChallenge (server): '%s' series '%s' coop %u group 0x%lx host %u available %u contest %u",
           elapsed_ms(), str_of(id), str_of(series), coop & 0xff, (unsigned long)group, host, available & 0xff, contest & 0xff);
    return ((start_server_fn)g_challenge_detour[6].StubPtr)(coordinator, series, participants, id, coop, group, host, available, contest);
}
typedef uint64_t (*start_alt_fn)(uint64_t, uint64_t, uint64_t, uint64_t, uint32_t, uint32_t);
static uint64_t start_alt_hook(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint32_t a5, uint32_t a6) {
    rs_log("OrbiSkate: [+%lu ms] challenge start (server, activity settings path): args 0x%lx 0x%lx 0x%lx 0x%lx %u %u", elapsed_ms(),
           (unsigned long)a1, (unsigned long)a2, (unsigned long)a3, (unsigned long)a4, a5 & 0xff, a6 & 0xff);
    return ((start_alt_fn)g_challenge_detour[7].StubPtr)(a1, a2, a3, a4, a5, a6);
}

// rs_challenge_service_has(service, char **id): the challenges service exists offline but knows none of our challenges, so
// the start requests (which call it directly) sent available = 0 to StartChallenge (console 2026-10-27). Local: 1.
typedef uint8_t (*service_has_fn)(uint64_t, const char *const *);
static uint8_t service_has_hook(uint64_t service, const char *const *id) {
    char name[64] = {0};
    if (id)
        read_cstr((uint64_t)*id, name, sizeof(name));
    if (name[0] && strlen(name) < 63 && local_challenge(name))
        return 1;
    const uint8_t has = ((service_has_fn)g_challenge_detour[8].StubPtr)(service, id);
    if (name[0] && first_native(name))
        rs_log("OrbiSkate: [+%lu ms] challenge service has '%s': native, returned %u", elapsed_ms(), name, has);
    return has;
}

// rs_activity_schedule_enabled(sched, idx, ...): an activity off the live set is enabled only by ForceAllActivitiesEnabled,
// which gameplay_activities sets (the challenges' markers need it). It also enabled the dev prototypes: bare "4m"
// markers at Skatepark Rolling Waves (QualifierPrototype_02..05) and ID_CHALLENGE_TYPE_QUAL at Bonski Skatepark
// (Plot-014-Qualifier-01_Prototype), console 2026-10-30. Those names get the answer ForceAll = 0 gives.
// notes/re/progression_activity_schedule_enabled.md
static int has_word(const char *s, const char *w) {
    for (size_t n = strlen(w); *s; s++)
        if (strncasecmp(s, w, n) == 0)
            return 1;
    return 0;
}
typedef uint8_t (*schedule_enabled_fn)(uint64_t, uint32_t, uint32_t, uint32_t, uint64_t, uint64_t, uint32_t);
static uint8_t schedule_enabled_hook(uint64_t sched, uint32_t idx, uint32_t a3, uint32_t a4, uint64_t a5, uint64_t a6, uint32_t a7) {
    // The game's own reads, past its own bound check (called often: no readable() system calls here).
    const uint64_t *s = (const uint64_t *)sched;
    const char *name = idx < (uint32_t)((s[78] - s[77]) >> 5) ? ((const char *const *)s[73])[idx] : NULL;
    // ponytail: name filter, any case (prefab names are lower case); a per-activity list if a real activity ever carries one of these words.
    const int dev = name && (has_word(name, "prototype") || has_word(name, "test"));
    const uint8_t enabled = dev ? 0 : ((schedule_enabled_fn)g_challenge_detour[9].StubPtr)(sched, idx, a3, a4, a5, a6, a7);
    // Console 2026-10-30 (6f42754): no prototype was blocked here; every name seen is logged once to learn what this function gets.
    static char seen[128][64];
    if (name && strlen(name) < 64 && first_seen(seen, name))
        rs_log("OrbiSkate: [+%lu ms] activity schedule '%s': %s, returned %u", elapsed_ms(), name, dev ? "dev prototype, left disabled" : "native",
               enabled);
    return enabled;
}

void hook_challenge_requests(void) {
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0xc8  (20 bytes, no RIP use)
    static const uint8_t begin[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                      0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xc8, 0x00, 0x00, 0x00};
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; and rsp,-0x20  (17 bytes, no RIP use)
    static const uint8_t end[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                    0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xe4, 0xe0};
    const char *key = cfg_enabled("local_challenges") ? "local_challenges" : "log_challenges";
    install_logging_hook(key, "challenge_begin", &g_challenge_detour[0], (void *)challenge_begin_hook, begin,
                         sizeof(begin), &g_challenge_hook_installed[0]);
    install_logging_hook(key, "challenge_end", &g_challenge_detour[1], (void *)challenge_end_hook, end, sizeof(end),
                         &g_challenge_hook_installed[1]);
    // After a challenge ends or is quit the game asks EA's messaging_v1 service for its messages (GetMessages); offline
    // its transport is missing and the request crashes (null deref at IDA 0x7386ae). The builder already returns a null
    // reference when the service is not there, and all five callers take it: give that answer every time.
    static const uint8_t no_messages[] = {0x48, 0xc7, 0x07, 0x00, 0x00, 0x00, 0x00, // mov qword [rdi], 0
                                          0x48, 0x89, 0xf8, 0xc3};                   // mov rax, rdi; ret
    const AddrSite *messages = find_site("challenge_messages_request");
    if (messages) {
        uintptr_t at = g_base + messages->offset;
        apply_patch("challenge_messages_request", "local_challenges", at, messages->bytes, messages->length, at, no_messages,
                    sizeof(no_messages));
    }
#if defined(ADDR_CHALLENGES_BUCKETS)
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x98  (20 bytes, no RIP use)
    static const uint8_t select[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                       0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x98, 0x00, 0x00, 0x00};
    install_logging_hook(key, "challenge_select", &g_challenge_detour[2], (void *)challenge_select_hook, select,
                         sizeof(select), &g_challenge_hook_installed[2]);
#endif
    // push rbp; mov rbp,rsp; push rbx; push rax; mov rbx,rdi; mov rax,fs:0  (21 bytes, no RIP use)
    static const uint8_t available[21] = {0x55, 0x48, 0x89, 0xe5, 0x53, 0x50, 0x48, 0x89, 0xfb, 0x66, 0x66,
                                          0x66, 0x64, 0x48, 0x8b, 0x04, 0x25, 0x00, 0x00, 0x00, 0x00};
    // The client's start requests (solo and the other kind, PC challenge_start_request) inline the same check and send its
    // answer to the server realm, which then never asks to begin: with no service, answer available (mov bl,1).
    static const uint8_t start_available[] = {0xb3, 0x01};
    for (int k = 0; k < 2; k++) {
        const AddrSite *site = find_site(k ? "challenge_start_unavailable_b" : "challenge_start_unavailable_a");
        if (site)
            apply_patch(site->name, "local_challenges", g_base + site->offset + 26, site->bytes, site->length, g_base + site->offset,
                        start_available, sizeof(start_available));
    }
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x38  (17 bytes, no RIP use)
    static const uint8_t request[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                        0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x38};
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0xa8  (20 bytes, no RIP use)
    static const uint8_t server[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                       0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xa8, 0x00, 0x00, 0x00};
    install_logging_hook("log_challenges", "challenge_start_request_a", &g_challenge_detour[4], (void *)start_request_a_hook, request,
                         sizeof(request), &g_challenge_hook_installed[4]);
    install_logging_hook("log_challenges", "challenge_start_request_b", &g_challenge_detour[5], (void *)start_request_b_hook, request,
                         sizeof(request), &g_challenge_hook_installed[5]);
    install_logging_hook("log_challenges", "challenge_start_server", &g_challenge_detour[6], (void *)start_server_hook, server,
                         sizeof(server), &g_challenge_hook_installed[6]);
    install_logging_hook("log_challenges", "challenge_start_server_alt", &g_challenge_detour[7], (void *)start_alt_hook, server,
                         sizeof(server), &g_challenge_hook_installed[7]);
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x28  (17 bytes, no RIP use)
    static const uint8_t has[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                    0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x28};
    if (cfg_enabled("local_challenges"))
        install_logging_hook("local_challenges", "challenge_service_has", &g_challenge_detour[8], (void *)service_has_hook, has,
                             sizeof(has), &g_challenge_hook_installed[8]);
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x1c8  (20 bytes, no RIP use)
    static const uint8_t schedule[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                         0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xc8, 0x01, 0x00, 0x00};
    install_logging_hook("gameplay_activities", "activity_schedule_enabled", &g_challenge_detour[9], (void *)schedule_enabled_hook,
                         schedule, sizeof(schedule), &g_challenge_hook_installed[9]);
    if (cfg_enabled("local_challenges"))
        install_logging_hook("local_challenges", "challenge_available", &g_challenge_detour[3], (void *)challenge_available_hook,
                             available, sizeof(available), &g_challenge_hook_installed[3]);
}

// log_challenges=1: read-only probe of the challenge owner system, from the client tick (game thread). The Flow natives
// rs_flow_challenge_select / rs_flow_challenge_lookup take ctx from TLS [fs:0 - 1168] (initialised when byte [fs:0 - 1160]
// is 0); the probe also logs [client+8] to check it is the same context. Logs when owner, ready byte or map size change.
// notes/re/progression_challenge_owner.md
#if defined(ADDR_CHALLENGES_MANAGER) // no challenge owner addresses in 1.25
void probe_challenge_owner(uint64_t client) {
    static uint64_t last_owner = ~0ull, last_ready = ~0ull, last_count = ~0ull;
    uint64_t fs0;
    __asm__ volatile("movq %%fs:0, %0" : "=r"(fs0));
    uint64_t tls_ctx = stall_u8(fs0 - 1160) == 1 ? stall_u64(fs0 - 1168) : 0;
    uint64_t ctx = stall_u64(client + ADDR_CLIENT_CONTEXT);
    uint64_t owner = ctx + stall_u32(g_base + ADDR_CONTEXT_CHALLENGES_OFFSET);
    uint64_t ready = stall_u8(owner + ADDR_CHALLENGES_READY);
    uint64_t buckets = stall_u64(owner + ADDR_CHALLENGES_BUCKETS);
    uint64_t count = stall_u32(owner + ADDR_CHALLENGES_BUCKET_COUNT);
    if (owner == last_owner && ready == last_ready && count == last_count)
        return;
    last_owner = owner, last_ready = ready, last_count = count;
    rs_log("OrbiSkate: [+%lu ms] challenge owner: tls ctx 0x%lx, client ctx 0x%lx (%s), owner 0x%lx, ready %lu, buckets 0x%lx, "
           "bucket count %lu",
           elapsed_ms(), (unsigned long)tls_ctx, (unsigned long)ctx, tls_ctx == ctx ? "same" : "DIFFERENT",
           (unsigned long)owner, (unsigned long)ready, (unsigned long)buckets, (unsigned long)count);
    if (ready != 1 || buckets == ~0ull || count == ~0ull)
        return;
    // Nodes {char *key, value, next}, chains end at null. ponytail: logs at most 16 keys, enough to see whether it fills.
    unsigned found = 0;
    for (uint64_t b = 0; b < count && b < 4096; b++)
        for (uint64_t n = stall_u64(buckets + 8 * b); n && n != ~0ull && found < 4096; n = stall_u64(n + 16)) {
            if (found++ < 16) {
                char key[96];
                read_cstr(stall_u64(n), key, sizeof(key));
                rs_log("OrbiSkate: challenge owner: key '%s' value 0x%lx", key, (unsigned long)stall_u64(n + 8));
            }
        }
    rs_log("OrbiSkate: challenge owner: %u entr%s", found, found == 1 ? "y" : "ies");
}

// local_challenges=1: ReSkate hydrate_challenge_catalog without the neighborhood index (owner +0x100, inlined on PS4) nor
// the progress refresh. One ActivityData model per catalog challenge (RS_CHALLENGES_PATH), with its kind (map +0x60) and
// criterion group, inserted into the activity map (+0x38), then the ActivityListUpdated event the real catalog handler
// sends. The four structures below are the reflected ones, same field records on PS4 and PC.
// notes/re/progression_challenge_catalog_natives.md. Game thread only.
typedef uint64_t (*model_create_fn)(uint64_t mgr, uint64_t type, uint64_t, uint32_t, uint8_t, uint8_t);
typedef uint8_t (*model_publish_value_fn)(uint64_t mgr, uint64_t handle, uint64_t type, const void *data);
typedef void (*challenge_map_insert_fn)(uint64_t *result, uint64_t map, const char *const *key, const uint64_t *handle);
typedef void (*challenge_dispatch_fn)(uint64_t ctx, uint64_t type, const void *payload, const uint32_t *options, uint64_t);

typedef struct {
    const char *name;
    uint32_t kind, pad;
} ActivityKind;
typedef struct {
    uint64_t rewards; // reference-counted values, 0 = absent
    const char *id;
    uint64_t conditions, targets, additional_rewards;
    const char *description, *title, *feed, *short_description;
    uint32_t category;
    uint8_t completed, optional, pad[2];
} Criterion;
typedef struct {
    const char *title;
    const uint64_t *criteria;
    const char *other_title;
    const uint64_t *other_criteria;
} CriterionGroup;
typedef struct {
    uint64_t array, kind;
    const char *id, *season;
    int64_t expires;
    uint64_t added_array, criteria;
    const char *title, *description, *neighborhood;
    uint32_t priority;
    uint8_t added_flag, is_new, visible, flag, available, extra, another_flag, pad[5];
} ActivityData;
_Static_assert(sizeof(ActivityKind) == 0x10 && sizeof(CriterionGroup) == 0x20, "reflected sizes");
_Static_assert(sizeof(Criterion) == 0x50 && __builtin_offsetof(Criterion, id) == 8 &&
                   __builtin_offsetof(Criterion, category) == 0x48 && __builtin_offsetof(Criterion, completed) == 0x4c,
               "reflected Criterion");
_Static_assert(sizeof(ActivityData) == 0x60 && __builtin_offsetof(ActivityData, id) == 0x10 &&
                   __builtin_offsetof(ActivityData, criteria) == 0x30 && __builtin_offsetof(ActivityData, priority) == 0x50 &&
                   __builtin_offsetof(ActivityData, visible) == 0x56 && __builtin_offsetof(ActivityData, available) == 0x58,
               "reflected ActivityData");
#define RS_MAX_GOALS 32
typedef struct {
    uint32_t capacity, count; // native array header, just before the elements
    uint64_t v[RS_MAX_GOALS];
} HandleArray;

// The game's own lookup (inlined in rs_flow_challenge_lookup): djb2 h = c ^ h * 33, nodes {char *key, value, next}.
static uint64_t challenge_map_lookup(uint64_t map, const char *key) {
    const uint64_t *buckets = *(uint64_t *const *)map;
    uint32_t count = *(const uint32_t *)(map + 8), h = 5381;
    for (const unsigned char *c = (const unsigned char *)key; *c; c++)
        h = *c ^ (h * 33);
    for (const uint64_t *n = (const uint64_t *)buckets[h % count]; n; n = (const uint64_t *)n[2])
        if (strcmp((const char *)n[0], key) == 0)
            return n[1];
    return 0;
}

static int challenge_natives_ok(void) {
    const AddrTypeInfo *types[] = {&ADDR_ACTIVITY_DATA_TYPE, &ADDR_ACTIVITY_KIND_TYPE, &ADDR_CRITERION_GROUP_TYPE,
                                   &ADDR_CRITERION_TYPE, &ADDR_ACTIVITY_LIST_UPDATED_TYPE};
    // Record size (u16 at data +6) must match the structs above, written for the 1.29 layout. 1.30 has ActivityData 0x70
    // and Criterion 0x58, so this refuses until they are reversed again.
    const uint32_t sizes[] = {sizeof(ActivityData), sizeof(ActivityKind), sizeof(CriterionGroup), sizeof(Criterion), 0};
    for (size_t i = 0; i < sizeof(ADDR_CHALLENGE_SITES) / sizeof(ADDR_CHALLENGE_SITES[0]); i++) {
        const AddrSite *s = &ADDR_CHALLENGE_SITES[i];
        if (!readable(g_base + s->offset, s->length, NULL, NULL) || memcmp((const void *)(g_base + s->offset), s->bytes, s->length)) {
            rs_log("OrbiSkate: local_challenges: %s bytes MISMATCH, no local challenges", s->name);
            return 0;
        }
    }
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++)
        if (stall_u64(g_base + types[i]->typeinfo) != g_base + types[i]->data ||
            stall_u32(g_base + types[i]->data) != types[i]->hash) {
            rs_log("OrbiSkate: local_challenges: TypeInfo 0x%lx does not hold hash 0x%x, no local challenges",
                   (unsigned long)types[i]->typeinfo, types[i]->hash);
            return 0;
        } else if (sizes[i] && stall_u32(g_base + types[i]->data + 4) >> 16 != sizes[i]) {
            rs_log("OrbiSkate: local_challenges: type 0x%x has size 0x%x, plugin layout 0x%x, no local challenges",
                   types[i]->hash, (unsigned)(stall_u32(g_base + types[i]->data + 4) >> 16), sizes[i]);
            return 0;
        }
    return 1;
}

#if defined(ADDR_CHALLENGE_INDEX)
// Neighborhood index (owner +0x100, EASTL hash map CString -> vector<u64> of activity handles), read by the map's
// per-neighborhood counts and lists. ReSkate hydrate_challenge_neighborhoods: find-or-insert the neighborhood
// (challenge_index_insert, result {node, ...}; node {char *key, u64 *begin, *end, *capacity, allocator, next}), then
// append the handles not there yet. The push_back is inlined on PS4: done here with the game's allocator pointers.
// notes/re/progression_challenge_catalog_natives.md
typedef void (*index_insert_fn)(uint64_t *result, uint64_t map, const char *const *key, uint64_t hash);
typedef uint64_t *(*game_alloc_fn)(uint64_t allocator, uint64_t size, uint64_t align, uint64_t, const char *);
typedef void (*game_free_fn)(uint64_t allocator, void *p, uint64_t size);
static unsigned index_challenges(uint64_t owner, const SaveDbChallenge *list, int total, uint64_t insert_at) {
    game_alloc_fn alloc = *(game_alloc_fn *)(g_base + ADDR_GAME_ALLOC);
    game_free_fn release = *(game_free_fn *)(g_base + ADDR_GAME_FREE);
    unsigned appended = 0;
    if (!alloc || !release)
        return 0;
    for (int i = 0; i < total; i++) {
        const SaveDbChallenge *c = &list[i];
        uint64_t handle = c->neighborhood[0] ? challenge_map_lookup(owner + ADDR_CHALLENGES_BUCKETS, c->id) : 0;
        if (!handle)
            continue;
        uint32_t h = 5381;
        for (const unsigned char *k = (const unsigned char *)c->neighborhood; *k; k++)
            h = *k ^ (h * 33);
        uint64_t result[4] = {0};
        const char *key = c->neighborhood;
        ((index_insert_fn)insert_at)(result, owner + ADDR_CHALLENGE_INDEX, &key, h);
        uint64_t *vec = result[0] ? (uint64_t *)(result[0] + 8) : NULL; // begin, end, capacity, allocator
        if (!vec)
            continue;
        uint64_t *begin = (uint64_t *)vec[0], *end = (uint64_t *)vec[1], *cap = (uint64_t *)vec[2];
        int present = 0;
        for (uint64_t *p = begin; p < end; p++)
            present |= *p == handle;
        if (present)
            continue;
        if (end >= cap) {
            uint64_t n = (uint64_t)(end - begin), grown = n ? n * 2 : 4;
            uint64_t *fresh = alloc((uint64_t)&vec[3], grown * 8, 8, 0, 0);
            if (!fresh)
                break;
            if (n)
                memcpy(fresh, begin, n * 8);
            if (begin)
                release((uint64_t)&vec[3], begin, (uint64_t)(cap - begin) * 8);
            begin = fresh, end = fresh + n, cap = fresh + grown;
            vec[0] = (uint64_t)begin, vec[2] = (uint64_t)cap;
        }
        *end++ = handle;
        vec[1] = (uint64_t)end;
        appended++;
    }
    return appended;
}
#endif

// ReSkate deliver_local_challenge_completion. The end callback graph (EndChallengeV2Callback) sends
// OnAmpActivityEndRecieved_Global with the participant's backend EID, and the native sender rejects the empty EID of the
// offline player: the game never learns the activity ended. While our end callback for the local player's own result
// runs, once that graph has returned (pc 0), its event (type and payload from the graph's own pages) is dispatched to the
// client context, as the sender would. Graph key, layout and event type are game data, the same as on PC (the trigger
// graphs of triggers.c match); every read is checked. Called from the expression hooks, game thread.
static uint64_t g_challenge_owner;
#define RS_END_CALLBACK_KEY 0x388b3076u
static const uint32_t RS_END_CALLBACK_LAYOUT[10] = {64, 72, 46, 123, 7, 0, 1, 327689, 1441792, 66560};
static const uint8_t RS_AMP_END_EVENT_GUID[16] = {0x24, 0xc2, 0x5b, 0xb4, 0x9f, 0x0d, 0x03, 0x73,
                                                  0x28, 0x6a, 0xeb, 0x83, 0x76, 0xeb, 0xe2, 0xb6};
#define RS_AMP_END_EVENT_HASH 0x24eed77cu
void deliver_challenge_completion(uint64_t vm, uint32_t pc) {
    if (!g_delivery.armed || g_delivery.delivered || pc)
        return;
    uint64_t resource = stall_u64(vm + ADDR_VM_RESOURCE);
    if (!resource || resource == ~0ull || stall_u32(resource + ADDR_EXPRESSION_KEY) != RS_END_CALLBACK_KEY)
        return;
    g_delivery.blocked = "graph layout";
    uint64_t instance = stall_u64(vm + ADDR_VM_INSTANCE);
    if (!readable(resource + ADDR_EXPRESSION_LAYOUT, 40, NULL, NULL) ||
        memcmp((const void *)(resource + ADDR_EXPRESSION_LAYOUT), RS_END_CALLBACK_LAYOUT, 40) || stall_u64(instance) != resource)
        return;
    g_delivery.blocked = "event metadata";
    // The page table follows the graph's frame (layout[0]) aligned to 16: 0x40 for this callback.
    uint64_t pages = instance + ((RS_END_CALLBACK_LAYOUT[0] + 15u) & ~15u);
    uint64_t type = stall_u64(stall_u64(pages) + 16), meta = stall_u64(type), payload = stall_u64(pages + 16);
    if (meta == ~0ull || !readable(meta, 24, NULL, NULL) || stall_u32(meta) != RS_AMP_END_EVENT_HASH ||
        (stall_u32(meta + 4) & 0x3e0) != 0x40 || stall_u32(meta + 4) >> 16 != 16 ||
        memcmp((const void *)(meta + 8), RS_AMP_END_EVENT_GUID, 16))
        return;
    g_delivery.blocked = "event payload";
    if (payload == ~0ull || !readable(payload, 16, NULL, NULL) || (int32_t)stall_u32(payload) != g_delivery.code)
        return;
    g_delivery.blocked = "client context";
    uint64_t ctx = g_challenge_owner ? stall_u64(g_challenge_owner + ADDR_CHALLENGES_CONTEXT) : 0;
    if (!ctx || ctx == ~0ull)
        return;
    const uint32_t options[3] = {0, 1, 0};
    g_delivery.delivered = 1;
    ((challenge_dispatch_fn)(g_base + ADDR_CHALLENGE_SITES[3].offset))(ctx, type, (const void *)payload, options, 0);
}

void hydrate_challenges(uint64_t client) {
    static int state; // 0 unchecked, 1 natives verified, -1 refused
    static uint64_t done_buckets, done_owner;
    static uint32_t done_count;
    const SaveDbChallenge *list;
    int total = save_db_challenges(&list);
    if (state < 0 || total <= 0)
        return;
    uint64_t ctx = stall_u64(client + ADDR_CLIENT_CONTEXT);
    uint64_t owner = ctx + stall_u32(g_base + ADDR_CONTEXT_CHALLENGES_OFFSET);
    uint64_t mgr = stall_u64(owner + ADDR_CHALLENGES_MANAGER);
    uint64_t buckets = stall_u64(owner + ADDR_CHALLENGES_BUCKETS), kinds = stall_u64(owner + ADDR_CHALLENGES_KINDS);
    uint64_t count = stall_u32(owner + ADDR_CHALLENGES_BUCKET_COUNT);
    uint64_t kind_count = stall_u32(owner + ADDR_CHALLENGES_KINDS + 8);
    if (stall_u8(owner + ADDR_CHALLENGES_READY) != 1 || stall_u64(owner + ADDR_CHALLENGES_CONTEXT) != ctx || !mgr ||
        mgr == ~0ull || !buckets || buckets == ~0ull || !kinds || kinds == ~0ull || !count || count > 0x100000 ||
        !kind_count || kind_count > 0x100000)
        return;
    g_challenge_owner = owner;
    // Map unchanged since our last pass. The game may also empty it in place (same buckets): check our first entry.
    if (owner == done_owner && buckets == done_buckets && count == done_count &&
        challenge_map_lookup(owner + ADDR_CHALLENGES_BUCKETS, list[0].id))
        return;
    if (!state && (state = challenge_natives_ok() ? 1 : -1) < 0)
        return;
    model_create_fn create = (model_create_fn)(g_base + ADDR_CHALLENGE_SITES[0].offset);
    model_publish_value_fn publish = (model_publish_value_fn)(g_base + ADDR_CHALLENGE_SITES[1].offset);
    challenge_map_insert_fn insert = (challenge_map_insert_fn)(g_base + ADDR_CHALLENGE_SITES[2].offset);
    challenge_dispatch_fn dispatch = (challenge_dispatch_fn)(g_base + ADDR_CHALLENGE_SITES[3].offset);
    // As ReSkate's create(): anonymous allocation (a named one reuses one model per type), then publish the value.
#define RS_CREATE(handle, type, data)                                                                                    \
    do {                                                                                                                 \
        handle = create(mgr, g_base + (type).typeinfo, 0xffffffffu, 0xffffffffu, 0, 1);                                 \
        if (handle)                                                                                                      \
            publish(mgr, handle, g_base + (type).typeinfo, data);                                                        \
    } while (0)
    uint64_t empty = g_base + ADDR_EMPTY_ARRAY, result[4];
    unsigned added = 0, new_kinds = 0, goals = 0, completed = 0, failed = 0, present = 0;
    uint64_t first = 0;
    int complete = cfg_enabled("complete_challenges");
    for (int i = 0; i < total; i++) {
        const SaveDbChallenge *c = &list[i];
        if (challenge_map_lookup(owner + ADDR_CHALLENGES_BUCKETS, c->id)) {
            present++;
            continue;
        }
        uint64_t kind = challenge_map_lookup(owner + ADDR_CHALLENGES_KINDS, c->type);
        if (!kind) {
            ActivityKind k = {c->type, (uint32_t)c->kind, 0};
            RS_CREATE(kind, ADDR_ACTIVITY_KIND_TYPE, &k);
            if (!kind) {
                failed++;
                break;
            }
            insert(result, owner + ADDR_CHALLENGES_KINDS, &c->type, &kind);
            new_kinds++;
        }
        HandleArray required = {RS_MAX_GOALS, 0, {0}}, optional = {RS_MAX_GOALS, 0, {0}};
        for (int g = 0; g < c->goal_count && g < RS_MAX_GOALS; g++) {
            const SaveDbGoal *s = &c->goals[g];
            // As ReSkate: a goal starts completed when a saved attempt completed it (the neighborhood counters read
            // Criterion.completed). complete_challenges=1: every goal starts completed.
            // ponytail: no refresh of existing criteria after a save (ReSkate republishes field 11); the game updates
            // the ones completed during the session itself.
            uint8_t done = complete || save_db_challenge_goal_done(c->id, s->id);
            Criterion v = {0, s->id, 0, empty, 0, s->description_key, s->title_key, s->feed_key, s->short_description_key,
                           0, done, (uint8_t)(s->optional != 0), {0}};
            uint64_t h;
            RS_CREATE(h, ADDR_CRITERION_TYPE, &v);
            HandleArray *to = s->optional ? &optional : &required;
            if (h)
                to->v[to->count++] = h, goals++, completed += done;
        }
        CriterionGroup group_value = {"", required.v, "", optional.v};
        uint64_t group = 0, activity = 0;
        RS_CREATE(group, ADDR_CRITERION_GROUP_TYPE, &group_value);
        ActivityData data = {empty, kind, c->id, "", 0, empty, group, c->title_key[0] ? c->title_key : c->id,
                             c->description_key, c->neighborhood, 1, 0, 0, 1, 0, (uint8_t)(c->available != 0), 0, 0, {0}};
        if (group)
            RS_CREATE(activity, ADDR_ACTIVITY_DATA_TYPE, &data);
        if (!activity) {
            failed++;
            break;
        }
        insert(result, owner + ADDR_CHALLENGES_BUCKETS, &c->id, &activity);
        if (!added++)
            first = activity;
    }
#undef RS_CREATE
    unsigned indexed = 0;
#if defined(ADDR_CHALLENGE_INDEX)
    uint64_t index_insert = added ? checked_function("challenge_index_insert") : 0;
    if (index_insert)
        indexed = index_challenges(owner, list, total, index_insert);
#endif
    if (added) { // same notification as the real catalog callback
        uint64_t payload = 0;
        const uint32_t options[3] = {0, 1, 0};
        dispatch(ctx, g_base + ADDR_ACTIVITY_LIST_UPDATED_TYPE.typeinfo, &payload, options, 0);
    }
    done_owner = owner;
    done_buckets = stall_u64(owner + ADDR_CHALLENGES_BUCKETS);
    done_count = stall_u32(owner + ADDR_CHALLENGES_BUCKET_COUNT);
    rs_log("OrbiSkate: [+%lu ms] local_challenges: owner 0x%lx, %u added (first 0x%lx), %u already present, %u new kind(s), "
           "%u criteria (%u completed%s), %u failure(s), %u indexed by neighborhood; map now %u bucket(s)%s",
           elapsed_ms(), (unsigned long)owner, added, (unsigned long)first, present, new_kinds, goals, completed,
           complete ? ", complete_challenges=1" : " from the save", failed, indexed, done_count,
           added ? ", ActivityListUpdated sent" : "");
    if (failed)
        state = -1; // a model creation returned 0: stop, the log above says where
}
#else
void deliver_challenge_completion(uint64_t vm, uint32_t pc) {}
void probe_challenge_owner(uint64_t client) {}
void hydrate_challenges(uint64_t client) {}
#endif
