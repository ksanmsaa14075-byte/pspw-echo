// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

typedef uint64_t (*get_context_fn)(uint32_t);
typedef uint64_t (*rip_score_context_fn)(const char **id);
typedef uint64_t (*model_value_fn)(uint64_t model, uint64_t handle, uint8_t, uint8_t);
typedef uint8_t (*model_publish_fn)(uint64_t model, uint64_t handle, uint64_t type, const void *data);

// Generic progression record (TypeInfo ADDR_RIP_SCORE_TYPE, 0x70 bytes, notes/re/progression_rip_score.md): the server
// creates one per progression id (rs_models_response_unknown, key djb2(id)); rs_rip_score_context(&id) finds or creates
// it for any id. Returns the published total, or -1. ponytail: no model write lock, as neighborhoods.c.
static int64_t publish_progression(const char *id, int64_t score, int64_t cap, int32_t level) {
#if defined(ADDR_RIP_SCORE_TYPE)
    static int s_state; // 0 unchecked, 1 ready, -1 off
    static uint64_t s_context_fn, s_value_fn;
    static model_publish_fn s_publish;
    if (s_state < 0)
        return -1;
    uint64_t type = g_base + ADDR_RIP_SCORE_TYPE;
    if (!s_state) {
        uint64_t data = stall_u64(type);
        if (!data || data == ~0ull)
            return -1; // TypeInfo not initialised yet
        s_context_fn = checked_function("rip_score_context");
        s_value_fn = checked_function("model_value");
        s_publish = (model_publish_fn)checked_site(&ADDR_CHALLENGE_SITES[1], "model_publish_value");
        int ok = stall_u32(data) == 0x3b7ce311u && (stall_u32(data + 4) >> 16) == 0x70 && s_context_fn && s_value_fn &&
                 s_publish;
        rs_log("OrbiSkate: progression: type record 0x%lx and functions %s", (unsigned long)data,
               ok ? "OK" : "MISMATCH, feature off");
        s_state = ok ? 1 : -1;
        if (!ok)
            return -1;
    }
    uint64_t ctx = ((get_context_fn)(g_base + ADDR_MODEL_GET))(HASH_MODEL_DATABASE);
    uint32_t model_offset = stall_u32(g_base + ADDR_CONTEXT_MODEL_OFFSET);
    uint64_t model = ctx && ctx != ~0ull && model_offset != ~0u ? stall_u64(ctx + model_offset) : 0;
    uint64_t handle = model && model != ~0ull ? ((rip_score_context_fn)s_context_fn)(&id) : 0;
    uint64_t value = handle ? ((model_value_fn)s_value_fn)(model, handle, 0, 0) : 0;
    uint8_t record[0x70];
    if (!value || !readable(value, sizeof(record), NULL, NULL))
        return -1;
    memcpy(record, (const void *)value, sizeof(record));
    // Current and previous totals / within-level XP, thresholds, levels, progress fractions, level-up flag.
    static const uint8_t totals[] = {0x10, 0x38, 0x40, 0x28}, caps[] = {0x30, 0x00, 0x48, 0x08};
    for (size_t i = 0; i < sizeof(totals); i++) {
        memcpy(record + totals[i], &score, 8);
        memcpy(record + caps[i], &cap, 8);
    }
    float fraction = (float)((double)score / (double)cap);
    memcpy(record + 0x64, &level, 4);
    memcpy(record + 0x5c, &level, 4);
    memcpy(record + 0x60, &fraction, 4);
    memcpy(record + 0x58, &fraction, 4);
    record[0x68] = 0;              // no level-up notification on hydration
    memcpy(record + 0x18, &id, 8); // borrowed literal: the publish copies strings synchronously
    s_publish(model, handle, type, record);
    int64_t actual = -1;
    value = ((model_value_fn)s_value_fn)(model, handle, 0, 0);
    if (!value || !read_u64(value + 0x10, (uint64_t *)&actual))
        return -1;
    return actual;
#else
    (void)id, (void)score, (void)cap, (void)level;
    return -1;
#endif
}

// Client tick: ReSkate update_rip_score (Extension/Progression/local_rip_score_runtime.cpp). Offline the collection
// score model stays empty; the saved score is published into it. Republished on every maintenance tick, as ReSkate
// does every second.
// The district ranks are the same kind of record (ids at district record +0x30, hash +0x38): offline they never exist,
// and the map showed rank 0 although the district records said level 10 (run of 2026-10-23). Published at level 10.
void publish_rip_score(void) {
    static int s_published, s_ranks_logged;
    if (cfg_enabled("unlock_neighborhoods")) {
        static const char *const ids[4] = {"neighbourhood_rank_entertainment", "neighbourhood_rank_financial",
                                           "neighbourhood_rank_historic", "neighbourhood_rank_stadium"};
        int ok = 0;
        for (int i = 0; i < 4; i++)
            ok += publish_progression(ids[i], 1, 1, 10) == 1;
        if (!s_ranks_logged && ok) {
            s_ranks_logged = 1;
            rs_log("OrbiSkate: [+%lu ms] neighborhood ranks published at level 10: %d/4", elapsed_ms(), ok);
        }
    }
    SaveDbRipScore saved;
    if (!cfg_enabled("local_rip_score") || save_db_rip_score(&saved) != 1)
        return;
    if (publish_progression("collectionscore", saved.score, saved.cap, saved.level) == saved.score && !s_published) {
        s_published = 1;
        rs_log("OrbiSkate: [+%lu ms] rip score published: %lld/%lld level %d", elapsed_ms(), (long long)saved.score,
               (long long)saved.cap, saved.level);
    }
}
