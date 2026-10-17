// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

#if defined(ADDR_QUEST_MANAGER_OFFSET) // 1.29 only
// local_quests=1: saves and restores the main missions (more than ReSkate's mission_progression_override, which only
// applies states already saved). Client tick: each quest of ReSkate's list is found in the quest manager's map, its
// status component read with the game's ECS query (as rs_quest_status_consumer); Complete (4) or Claimed (5) is saved as
// 5 (the claim needs the server), and a quest saved as 5 is set to Claimed once per entity, when it is first seen.
// notes/re/progression_quests.md
static const char *const RS_QUESTS[] = {
    "Base_CH01_M01", "Base_CH01_M02", "Base_CH01_M02_B", "Base_CH01_M03", "Base_CH01_M03_B", "Base_CH01_M04",
    "Base_CH01_M05", "Base_CH02_M01", "Base_CH02_M01_B", "Base_CH02_M01_C", "Base_CH02_M02", "Base_CH02_M03",
    "Base_CH02_M03_B", "Base_CH02_M04", "Base_CH03_M01", "Base_CH03_M02", "Base_CH03_M03A", "Base_CH03_M03B",
    "Base_CH03_M04", "Base_CH03_M05", "Neighborhood_Unlock_Quest_Historica", "Neighborhood_Unlock_Quest_Financiala",
    "Ent_Intro_Q03_A", "Ent_Intro_Q03_B"};
#define RS_QUEST_COUNT (sizeof(RS_QUESTS) / sizeof(RS_QUESTS[0]))
#define RS_QUEST_CLAIMED 5

// The game's map lookup (inlined in rs_flow_quest_lookup): lower bound by strcmp, 0 if absent.
static uint64_t quest_handle(uint64_t manager, const char *id) {
    uint64_t header = manager + ADDR_QUEST_MAP, node = stall_u64(manager + ADDR_QUEST_MAP + 0x10), best = header;
    for (int depth = 0; node && node != ~0ull && depth < 64; depth++) {
        char key[64];
        read_cstr(stall_u64(node + 0x20), key, sizeof(key));
        if (strcmp(key, id) < 0) {
            node = stall_u64(node);
        } else {
            best = node;
            node = stall_u64(node + 8);
        }
    }
    char key[64];
    if (best == header)
        return 0;
    read_cstr(stall_u64(best + 0x20), key, sizeof(key));
    return strcmp(id, key) == 0 ? stall_u64(best + 0x28) : 0;
}

void sync_quests(uint64_t client) {
    typedef void (*construct_fn)(uint64_t *, uint64_t);
    typedef void (*query_fn)(uint64_t *, uint64_t, uint64_t *, uint32_t);
    static int state; // 0 unchecked, 1 ready, -1 refused
    static uint64_t construct, query, seen[RS_QUEST_COUNT][2];
    if (!cfg_enabled("local_quests") || state < 0)
        return;
    if (!state) {
        construct = checked_function("query_context_construct");
        query = checked_function("component_query");
        state = construct && query ? 1 : -1;
        if (state < 0)
            return;
    }
    uint64_t ctx = stall_u64(client + ADDR_CLIENT_CONTEXT);
    uint32_t off = stall_u32(g_base + ADDR_QUEST_MANAGER_OFFSET);
    if (!ctx || ctx == ~0ull || !off || off > 0x1000000 || !save_db_ready())
        return;
    uint64_t manager = ctx + off;
    if (stall_u8(manager + ADDR_QUEST_READY) != 1)
        return;
    for (size_t i = 0; i < RS_QUEST_COUNT; i++) {
        uint64_t handle = quest_handle(manager, RS_QUESTS[i]);
        if (!(handle >> 32))
            continue;
        uint64_t qctx[3] = {0}, result[5] = {g_base + ADDR_QUERY_RESULT_VTABLE, 0, 0, 0, g_base + ADDR_QUEST_STATUS_TYPE};
        ((construct_fn)construct)(qctx, handle);
        result[3] = qctx[0];
        ((query_fn)query)(qctx, g_base + ADDR_QUEST_STATUS_DESCRIPTOR, result, 0);
        uint64_t component = result[2];
        if (!result[1] || !component || !readable(component + ADDR_QUEST_STATE, 4, NULL, NULL))
            continue;
        volatile int32_t *quest_state = (volatile int32_t *)(component + ADDR_QUEST_STATE);
        int32_t now = *quest_state, saved = save_db_quest(RS_QUESTS[i]);
        if (now < 0 || now > 6)
            continue;
        if (seen[i][0] != handle || seen[i][1] != component) { // new entity: restore once
            seen[i][0] = handle;
            seen[i][1] = component;
            if (saved == RS_QUEST_CLAIMED && now != RS_QUEST_CLAIMED) {
                *quest_state = RS_QUEST_CLAIMED;
                rs_log("OrbiSkate: [+%lu ms] quests: '%s' restored as claimed (was %d)", elapsed_ms(), RS_QUESTS[i], now);
                continue;
            }
        }
        if (now >= 4 && saved != RS_QUEST_CLAIMED && save_db_set_quest(RS_QUESTS[i], RS_QUEST_CLAIMED))
            rs_log("OrbiSkate: [+%lu ms] quests: '%s' state %d saved as claimed", elapsed_ms(), RS_QUESTS[i], now);
    }
}
#else
void sync_quests(uint64_t client) {}
#endif
