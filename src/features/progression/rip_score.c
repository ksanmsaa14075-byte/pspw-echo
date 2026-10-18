// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

typedef uint64_t (*get_context_fn)(uint32_t);
typedef uint64_t (*rip_score_context_fn)(const char **id);
typedef uint64_t (*model_value_fn)(uint64_t model, uint64_t handle, uint8_t, uint8_t);
typedef uint8_t (*model_publish_fn)(uint64_t model, uint64_t handle, uint64_t type, const void *data);

// Client tick: ReSkate update_rip_score (Extension/Progression/local_rip_score_runtime.cpp). Offline the collection
// score model stays empty; the saved score is published into it (record layout in notes/re/progression_rip_score.md).
// Republished on every maintenance tick, as ReSkate does every second. ponytail: no model write lock, as neighborhoods.c.
void publish_rip_score(void) {
#if defined(ADDR_RIP_SCORE_TYPE)
    static int s_state, s_published; // 0 unchecked, 1 ready, -1 off
    static uint64_t s_context_fn, s_value_fn;
    static model_publish_fn s_publish;
    if (s_state < 0 || !cfg_enabled("local_rip_score"))
        return;
    SaveDbRipScore saved;
    if (save_db_rip_score(&saved) != 1)
        return;
    uint64_t type = g_base + ADDR_RIP_SCORE_TYPE;
    if (!s_state) {
        uint64_t data = stall_u64(type);
        if (!data || data == ~0ull)
            return; // TypeInfo not initialised yet
        const AddrSite *pub = &ADDR_CHALLENGE_SITES[1]; // model_publish_value
        uint64_t pub_at = g_base + pub->offset;
        s_context_fn = checked_function("rip_score_context");
        s_value_fn = checked_function("model_value");
        s_publish = readable(pub_at, pub->length, NULL, NULL) && memcmp((const void *)pub_at, pub->bytes, pub->length) == 0
                        ? (model_publish_fn)pub_at
                        : NULL;
        int ok = stall_u32(data) == 0x3b7ce311u && (stall_u32(data + 4) >> 16) == 0x70 && s_context_fn && s_value_fn &&
                 s_publish;
        rs_log("OrbiSkate: rip score: type record 0x%lx and functions %s", (unsigned long)data,
               ok ? "OK" : "MISMATCH, feature off");
        s_state = ok ? 1 : -1;
        if (!ok)
            return;
    }
    uint64_t ctx = ((get_context_fn)(g_base + ADDR_MODEL_GET))(HASH_MODEL_DATABASE);
    uint32_t model_offset = stall_u32(g_base + ADDR_CONTEXT_MODEL_OFFSET);
    uint64_t model = ctx && ctx != ~0ull && model_offset != ~0u ? stall_u64(ctx + model_offset) : 0;
    const char *id = "collectionscore"; // authored CollectionScoreManager id
    uint64_t handle = model && model != ~0ull ? ((rip_score_context_fn)s_context_fn)(&id) : 0;
    uint64_t value = handle ? ((model_value_fn)s_value_fn)(model, handle, 0, 0) : 0;
    uint8_t record[0x70];
    if (!value || !readable(value, sizeof(record), NULL, NULL))
        return;
    memcpy(record, (const void *)value, sizeof(record));
    // Current and previous totals / within-level XP, thresholds, levels, progress fractions, level-up flag.
    static const uint8_t totals[] = {0x10, 0x38, 0x40, 0x28}, caps[] = {0x30, 0x00, 0x48, 0x08};
    for (size_t i = 0; i < sizeof(totals); i++) {
        memcpy(record + totals[i], &saved.score, 8);
        memcpy(record + caps[i], &saved.cap, 8);
    }
    float fraction = (float)((double)saved.score / (double)saved.cap);
    memcpy(record + 0x64, &saved.level, 4);
    memcpy(record + 0x5c, &saved.level, 4);
    memcpy(record + 0x60, &fraction, 4);
    memcpy(record + 0x58, &fraction, 4);
    record[0x68] = 0;                  // no level-up notification on hydration
    memcpy(record + 0x18, &id, 8);     // borrowed literal: the publish copies strings synchronously
    s_publish(model, handle, type, record);
    int64_t actual = 0;
    value = ((model_value_fn)s_value_fn)(model, handle, 0, 0);
    if (!s_published && value && read_u64(value + 0x10, (uint64_t *)&actual) && actual == saved.score) {
        s_published = 1;
        rs_log("OrbiSkate: [+%lu ms] rip score published: %lld/%lld level %d", elapsed_ms(), (long long)saved.score,
               (long long)saved.cap, saved.level);
    }
#endif
}
