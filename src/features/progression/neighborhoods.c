// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// djb2 with xor: the game's model key hash (ReSkate native_name_hash).
static __attribute__((unused)) uint32_t name_hash(const char *s) {
    uint32_t h = 5381;
    while (*s)
        h = h * 33 ^ (uint8_t)*s++;
    return h;
}

void unlock_neighborhood_boundary(uint64_t vm, uint32_t pc) {
#if defined(HASH_EXPR_NEIGHBORHOOD_UNLOCK)
    // Runs for every expression on every thread: no syscall before the key test (readable() here stuttered the game).
    // The key read is the same as starter_from_expression's, a field the VM itself reads next.
    static int on = -1;
    if (on < 0)
        on = cfg_enabled("unlock_neighborhoods");
    if (pc || !on)
        return;
    uint64_t current = *(const volatile uint64_t *)(vm + ADDR_VM_RESOURCE);
    if (!current || *(const volatile uint32_t *)(current + ADDR_EXPRESSION_KEY) != HASH_EXPR_NEIGHBORHOOD_UNLOCK)
        return;

    uint32_t r14d = stall_u32(current + 0x20);
    r14d = (r14d + 0xf) & ~0xf;
    uint64_t registers = r14d + stall_u64(vm + 0x30);
    static volatile int s_hits;
    int hit = __sync_fetch_and_add(&s_hits, 1);
    if (readable(registers + 0x20, 16, NULL, NULL)) {
        if (hit < 6)
            rs_log("OrbiSkate: [+%lu ms] neighborhood_expr hit %d: vm 0x%lx regs 0x%lx r20=0x%x r28=0x%x",
                   elapsed_ms(), hit, (unsigned long)vm, (unsigned long)registers,
                   stall_u32(registers + 0x20), stall_u32(registers + 0x28));
        *(volatile uint32_t *)(registers + 0x28) = 1;
    } else if (hit < 6) {
        rs_log("OrbiSkate: neighborhood_expr hit %d: registers 0x%lx unreadable", hit, (unsigned long)registers);
    }
#endif
}

// District record (0xc0, notes/re/progression_neighborhoods_hydrate.md): CString +0x00..+0x10/+0x20/+0x30/+0x80/+0x88
// (id)/+0x98, arrays +0x18/+0x28/+0x48/+0x90 (levels), progression hash u32 +0x38, flags +0x3c/+0xbc/+0xbd (unlocked),
// xp rank +0x68, rank +0x74, at_max +0x78. Same layout as ReSkate's NeighborhoodRecord.
// Rank +0x74 = level, +0x68 = previous level, at_max = level == max (sub_2295A40). The rank number shown on the map comes
// from the level definitions +0x90, empty offline (it showed 0): ten entries {CString, CString, rewards, u32 level}
// (sub_2295D60), copied by the publish like the district list.
#define NEIGHBORHOOD_MAX_RANK 10
static struct {
    uint32_t capacity, count;
    struct {
        uint64_t name, text, rewards;
        uint32_t level, pad;
    } v[NEIGHBORHOOD_MAX_RANK];
} s_levels;

static __attribute__((unused)) void unlock_neighborhood_record(uint8_t *record, const char *id) {
    if (!s_levels.count) {
        for (int i = 0; i < NEIGHBORHOOD_MAX_RANK; i++) {
            s_levels.v[i].name = s_levels.v[i].text = g_base + ADDR_EMPTY_STRING;
            s_levels.v[i].rewards = g_base + ADDR_EMPTY_ARRAY;
            s_levels.v[i].level = i + 1;
        }
        s_levels.capacity = s_levels.count = NEIGHBORHOOD_MAX_RANK;
    }
    *(uint32_t *)(record + 0x38) = name_hash(id);
    record[0x3c] = record[0xbc] = record[0xbd] = 1;           // unlocked
    *(uint32_t *)(record + 0x74) = NEIGHBORHOOD_MAX_RANK;     // level
    *(uint32_t *)(record + 0x68) = NEIGHBORHOOD_MAX_RANK;     // previous level
    record[0x78] = 1;                                         // at_max
    // XP (sub_2295A40: +0x70 current, +0x6c next, +0x58/+0x60 their previous copies), 0 offline. Deduced: the map rank
    // counts the level definitions whose +0x18 the XP reaches, so XP 0 showed rank 0 with level 10 (run of 2026-10-23).
    static const uint8_t xp[] = {0x58, 0x60, 0x6c, 0x70};
    for (size_t i = 0; i < sizeof(xp); i++)
        *(uint32_t *)(record + xp[i]) = NEIGHBORHOOD_MAX_RANK;
    *(uint64_t *)(record + 0x90) = (uint64_t)&s_levels.v[0]; // level definitions
}

static __attribute__((unused)) int neighborhood_record_done(const uint8_t *record) {
    uint64_t levels = *(const uint64_t *)(record + 0x90);
    return record[0xbd] && *(const uint32_t *)(record + 0x74) == NEIGHBORHOOD_MAX_RANK &&
           *(const uint32_t *)(record + 0x70) == NEIGHBORHOOD_MAX_RANK && levels &&
           readable(levels - 4, 4, NULL, NULL) && (stall_u32(levels - 4) & 0x7fffffff) == NEIGHBORHOOD_MAX_RANK;
}

typedef uint64_t (*get_context_fn)(uint32_t);
typedef uint64_t (*model_find_fn)(uint64_t model, uint64_t type, uint64_t hash, uint32_t, uint8_t);
typedef uint64_t (*model_create_fn)(uint64_t model, uint64_t type, uint64_t hash, uint32_t, uint8_t, uint8_t);
typedef uint64_t (*model_value_fn)(uint64_t model, uint64_t handle, uint8_t, uint8_t);
typedef uint8_t (*model_publish_fn)(uint64_t model, uint64_t handle, uint64_t type, const void *data);

// Client tick: ReSkate hydrate_neighborhoods. Offline the district list (location owner +0x28) stays empty, so the four
// records are created unlocked and the list is published; records that exist are unlocked and published again.
// Polled like ReSkate's update_neighborhoods_hook (it re-checks every second): done once, at +5.8 s before the level
// loaded, the districts showed rank 0 in the run of 2026-10-23 (records published again by the game, deduced).
// ponytail: no model write lock (ReSkate holds it); we run on the game thread between value and publish.
void unlock_active_neighborhoods(void) {
#if defined(ADDR_LOCATION_OWNER)
    static const char *const ids[4] = {"neighbourhood_rank_entertainment", "neighbourhood_rank_financial",
                                       "neighbourhood_rank_historic", "neighbourhood_rank_stadium"};
    static const char *const names[4] = {"entertainment", "financial", "historic", "stadium"};
    static uint64_t s_done_owner;
    if (!cfg_enabled("unlock_neighborhoods"))
        return;
    uint64_t owner = stall_u64(g_base + ADDR_LOCATION_OWNER);
    if (!owner || owner == ~0ull || owner == s_done_owner) // s_done_owner: a failure, not retried for this owner
        return;
    uint64_t list = stall_u64(owner + ADDR_LOCATION_LIST);
    uint64_t ctx = ((get_context_fn)(g_base + ADDR_MODEL_GET))(HASH_MODEL_DATABASE);
    uint32_t model_offset = stall_u32(g_base + ADDR_CONTEXT_MODEL_OFFSET);
    uint64_t model = ctx && ctx != ~0ull && model_offset != ~0u ? stall_u64(ctx + model_offset) : 0;
    if (!list || !model || model == ~0ull)
        return;
    uint64_t find = checked_function("model_find"), value_fn = checked_function("model_value");
    if (!find || !value_fn) {
        s_done_owner = owner;
        return;
    }
    model_create_fn create = (model_create_fn)(g_base + ADDR_CHALLENGE_SITES[0].offset);
    model_publish_fn publish = (model_publish_fn)(g_base + ADDR_CHALLENGE_SITES[1].offset);
    uint64_t type = g_base + ADDR_NEIGHBORHOOD_RECORD_TYPE;
    uint64_t list_value = ((model_value_fn)value_fn)(model, list, 0, 0), elements = 0;
    if (!list_value || !read_u64(list_value, &elements) || !elements || !readable(elements - 4, 4, NULL, NULL))
        return;
    uint32_t count = stall_u32(elements - 4) & 0x7fffffff;
    struct {
        uint32_t capacity, count;
        uint64_t v[4][2]; // {CString name, context}
    } refs = {4, 4, {{0}}};
    unsigned created = 0, updated = 0;
    for (int i = 0; i < 4; i++) {
        uint8_t record[0xc0];
        uint64_t context = ((model_find_fn)find)(model, type, name_hash(ids[i]), 0, 0);
        if (!context && count == 0) {
            uint64_t empty_string = g_base + ADDR_EMPTY_STRING, empty_array = g_base + ADDR_EMPTY_ARRAY;
            static const uint8_t strings[] = {0x00, 0x08, 0x10, 0x20, 0x30, 0x80, 0x88, 0x98};
            static const uint8_t arrays[] = {0x18, 0x28, 0x48, 0x90};
            memset(record, 0, sizeof(record));
            for (size_t k = 0; k < sizeof(strings); k++)
                *(uint64_t *)(record + strings[k]) = empty_string;
            for (size_t k = 0; k < sizeof(arrays); k++)
                *(uint64_t *)(record + arrays[k]) = empty_array;
            // Borrowed literals: the publish copies strings synchronously (ReSkate does the same).
            *(const char **)(record + 0x20) = ids[i];
            *(const char **)(record + 0x30) = ids[i];
            *(const char **)(record + 0x80) = names[i];
            *(const char **)(record + 0x88) = ids[i];
            unlock_neighborhood_record(record, ids[i]);
            refs.v[i][0] = empty_string;
            context = create(model, type, name_hash(ids[i]), 0, 0, 2);
            if (!context || !publish(model, context, type, record)) {
                rs_log("OrbiSkate: [+%lu ms] neighborhoods: create '%s' failed (context 0x%lx)", elapsed_ms(), ids[i],
                       (unsigned long)context);
                s_done_owner = owner;
                return;
            }
            created++;
        } else if (context) {
            uint64_t value = ((model_value_fn)value_fn)(model, context, 0, 0);
            if (!value || !readable(value, sizeof(record), NULL, NULL))
                return;
            memcpy(record, (const void *)value, sizeof(record));
            refs.v[i][0] = g_base + ADDR_EMPTY_STRING;
            if (!neighborhood_record_done(record)) {
                unlock_neighborhood_record(record, ids[i]);
                publish(model, context, type, record);
                updated++;
            }
        } else {
            return; // the game filled the list but this district is missing: leave it
        }
        refs.v[i][1] = context;
    }
    uint8_t listed = 0;
    if (count == 0) {
        uint64_t descriptor = stall_u64(g_base + ADDR_REFERENCE_TYPE);
        uint64_t array_type = descriptor && descriptor != ~0ull ? stall_u64(descriptor + 0x20) : 0;
        const void *values = refs.v;
        listed = array_type && publish(model, list, array_type, &values);
    }
    if (!created && !updated && count)
        return; // checked, nothing to change
    rs_log("OrbiSkate: [+%lu ms] neighborhoods: owner 0x%lx list 0x%lx had %u record(s): %u created, %u unlocked%s",
           elapsed_ms(), (unsigned long)owner, (unsigned long)list, count, created, updated,
           count ? "" : listed ? ", list published" : ", list publish FAILED");
#endif
}
