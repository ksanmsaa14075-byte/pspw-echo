// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

#if defined(ADDR_SETTINGS_REGISTRY)
typedef uint64_t (*settings_lookup_fn)(uint64_t registry, uint64_t type, uint64_t *cache);

// The settings object of `type` through the game's registry lookup, checked as ReSkate does: its TypeInfo at +8.
// `cache` works like the game's own lookup caches (the lookup keeps the pointer). Game thread only.
uint64_t settings_object(uint64_t type, uint64_t *cache) {
    static int state; // 0 unchecked, 1 ready, -1 refused
    static settings_lookup_fn lookup;
    if (!state) {
        lookup = (settings_lookup_fn)checked_function("settings_lookup");
        state = lookup ? 1 : -1;
    }
    uint64_t registry = state > 0 ? stall_u64(g_base + ADDR_SETTINGS_REGISTRY) : 0;
    if (!registry || registry == ~0ull)
        return 0;
    uint64_t object = *cache ? *cache : lookup(registry, type, cache);
    return object && readable(object, 0x80, NULL, NULL) && stall_u64(object + 8) == type ? object : 0;
}
#else
uint64_t settings_object(uint64_t type, uint64_t *cache) {
    (void)type, (void)cache;
    return 0;
}
#endif

#if defined(ADDR_TELEMETRY_SETTINGS_TYPE)
// Engine settings ReSkate sets offline, each under its config key:
// - offline_settings: Runtime/client_tick.cpp apply_performance_settings, the switches that matter offline: telemetry
//   and EA's error reports only feed EA's servers, and the in-game advertising has nothing to show but costs frame time;
// - the client_tick.cpp enable_saved_feature switches of the local features: FastTravelPointsEnabled (bus stops),
//   EnableNeighborhoodRank (neighborhoods), BoardWearEnabled (board wear, notes/re/progression_board_wear.md);
// - the groups of Extension/Settings/gameplay_settings_override.cpp, off by default as there: gameplay_progression,
//   gameplay_dev_menus and party_collision (ReSkate's player_collision). gameplay_activities is on: without it the
//   challenges have no marker in the world nor on the map (user report of 2026-10-23).
// Each field offset comes from the game's own field record (an ADDR_SITES entry, bytes checked); the value is written
// again whenever the game puts it back (notes/re/boot_engine_settings.md).
static const struct {
    const char *key;
    const char *site;
    uint64_t type;
    uint32_t size;
    uint8_t value;
} RS_ENGINE_SETTINGS[] = {
    {"offline_settings", "setting_telemetry_enable", ADDR_TELEMETRY_SETTINGS_TYPE, 0x40, 0},
    {"offline_settings", "setting_telemetry_cpu_benchmark", ADDR_TELEMETRY_SETTINGS_TYPE, 0x40, 0},
    {"offline_settings", "setting_telemetry_performance_events", ADDR_TELEMETRY_SETTINGS_TYPE, 0x40, 0},
    {"offline_settings", "setting_telemetry_player_tick_events", ADDR_TELEMETRY_SETTINGS_TYPE, 0x40, 0},
    {"offline_settings", "setting_eadp_report_crashes", ADDR_EADP_ERRORS_SETTINGS_TYPE, 0xf0, 0},
    {"offline_settings", "setting_eadp_disable_all_events", ADDR_EADP_ERRORS_SETTINGS_TYPE, 0xf0, 1},
    {"offline_settings", "setting_eadp_auto_send_persisted", ADDR_EADP_ERRORS_SETTINGS_TYPE, 0xf0, 0},
    {"offline_settings", "setting_adtech_enable", ADDR_ADTECH_SETTINGS_TYPE, 0x50, 0},
    {"offline_settings", "setting_adtech_service_enable", ADDR_ADTECH_SERVICE_SETTINGS_TYPE, 0xd8, 0},
    {"offline_settings", "setting_dingo_adtech_enable", ADDR_DINGO_ADTECH_SETTINGS_TYPE, 0x50, 0},
    {"board_wear", "setting_board_wear_enabled", ADDR_ADVANCE_SETTINGS_TYPE, 0x30, 1},
    {"local_bus_stops", "setting_fast_travel_points_enabled", ADDR_ADVANCE_SETTINGS_TYPE, 0x30, 1},
    {"unlock_neighborhoods", "setting_enable_neighborhood_rank", ADDR_PROGRESSION_SETTINGS_TYPE, 0x28, 1},
    {"gameplay_activities", "setting_force_all_activities_enabled", ADDR_ACTIVITY_SETTINGS_TYPE, 0x98, 1},
    {"gameplay_activities", "setting_use_dev_enabled_activities", ADDR_ACTIVITY_SETTINGS_TYPE, 0x98, 1},
    {"gameplay_activities", "setting_enable_quest_system", ADDR_ACTIVITY_SETTINGS_TYPE, 0x98, 1},
    {"gameplay_activities", "setting_enable_action_system", ADDR_ACTIVITY_SETTINGS_TYPE, 0x98, 1},
    {"gameplay_activities", "setting_enable_narrative", ADDR_ACTIVITY_SETTINGS_TYPE, 0x98, 1},
    {"gameplay_activities", "setting_enable_activity_spawned_waypoints", ADDR_ACTIVITY_SETTINGS_TYPE, 0x98, 1},
    {"gameplay_activities", "setting_enable_quest_system_debug", ADDR_ACTIVITY_SETTINGS_TYPE, 0x98, 1},
    {"gameplay_activities", "setting_force_use_mock_quest", ADDR_ACTIVITY_SETTINGS_TYPE, 0x98, 1},
    {"gameplay_activities", "setting_show_local_quests", ADDR_ACTIVITY_SETTINGS_TYPE, 0x98, 1},
    {"gameplay_activities", "setting_auto_claim_quests", ADDR_ACTIVITY_SETTINGS_TYPE, 0x98, 1},
    {"gameplay_activities", "setting_disable_quest_order_filtering", ADDR_ACTIVITY_SETTINGS_TYPE, 0x98, 1},
    {"gameplay_activities", "setting_dev_workflows_enabled", ADDR_ACTIVITY_SETTINGS_TYPE, 0x98, 1},
    {"gameplay_progression", "setting_enable_player_progression", ADDR_PLAYER_PROGRESSION_SETTINGS_TYPE, 0x30, 1},
    {"gameplay_progression", "setting_enable_graphs", ADDR_PLAYER_PROGRESSION_SETTINGS_TYPE, 0x30, 1},
    {"gameplay_progression", "setting_enable_competitive_rank", ADDR_PROGRESSION_SETTINGS_TYPE, 0x28, 1},
    {"gameplay_dev_menus", "setting_enable_dev_only_menu", ADDR_UI_SETTINGS_TYPE, 0xb8, 1},
    {"gameplay_dev_menus", "setting_enable_content_browser_ui", ADDR_UI_SETTINGS_TYPE, 0xb8, 1},
    {"gameplay_dev_menus", "setting_enable_legacy_progression_menu", ADDR_UI_SETTINGS_TYPE, 0xb8, 1},
    {"gameplay_dev_menus", "setting_enable_new_map", ADDR_UI_SETTINGS_TYPE, 0xb8, 1},
    {"gameplay_dev_menus", "setting_enable_old_buildkit_object_browser", ADDR_UI_SETTINGS_TYPE, 0xb8, 1},
    {"party_collision", "setting_player_vs_player_collision", ADDR_ADVANCE_SETTINGS_TYPE, 0x30, 1},
};
#define RS_ENGINE_SETTING_COUNT (sizeof(RS_ENGINE_SETTINGS) / sizeof(RS_ENGINE_SETTINGS[0]))
_Static_assert(RS_ENGINE_SETTING_COUNT <= 64, "logged is a 64-bit mask");

void apply_engine_settings(void) {
    static int state; // 0 unchecked, 1 ready, -1 off
    static uint32_t offsets[RS_ENGINE_SETTING_COUNT];
    static uint64_t caches[RS_ENGINE_SETTING_COUNT];
    static uint64_t logged; // bit i: setting i written once
    if (state < 0)
        return;
    if (!state) {
        for (size_t i = 0; i < RS_ENGINE_SETTING_COUNT; i++) {
            uint64_t record = checked_function(RS_ENGINE_SETTINGS[i].site);
            offsets[i] = record ? stall_u32(record + 8) : 0;
            if (!offsets[i] || offsets[i] >= RS_ENGINE_SETTINGS[i].size) {
                rs_log("OrbiSkate: engine settings: field record %s MISMATCH, all off", RS_ENGINE_SETTINGS[i].site);
                state = -1;
                return;
            }
        }
        state = 1;
    }
    for (size_t i = 0; i < RS_ENGINE_SETTING_COUNT; i++) {
        if (!cfg_enabled(RS_ENGINE_SETTINGS[i].key))
            continue;
        // Settings of one class share the cache of its first entry.
        size_t c = i;
        while (c > 0 && RS_ENGINE_SETTINGS[c - 1].type == RS_ENGINE_SETTINGS[i].type)
            c--;
        uint64_t object = settings_object(g_base + RS_ENGINE_SETTINGS[i].type, &caches[c]);
        if (!object || !readable(object, RS_ENGINE_SETTINGS[i].size, NULL, NULL))
            continue;
        volatile uint8_t *field = (volatile uint8_t *)(object + offsets[i]);
        if (*field == RS_ENGINE_SETTINGS[i].value)
            continue;
        uint8_t was = *field;
        *field = RS_ENGINE_SETTINGS[i].value;
        if (!(logged & (1ull << i))) {
            logged |= 1ull << i;
            rs_log("OrbiSkate: [+%lu ms] engine settings (%s): %s %u -> %u (object 0x%lx +0x%x)", elapsed_ms(),
                   RS_ENGINE_SETTINGS[i].key, RS_ENGINE_SETTINGS[i].site, (unsigned)was, (unsigned)RS_ENGINE_SETTINGS[i].value,
                   (unsigned long)object, (unsigned)offsets[i]);
        }
    }
}
#else
void apply_engine_settings(void) {}
#endif
