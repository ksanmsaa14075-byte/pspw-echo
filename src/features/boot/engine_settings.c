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
//   challenges have no marker in the world nor on the map (user report of 2026-10-23);
// - client_tick.cpp apply_throwdown_modes (throwdown_modes): S.K.A.T.E., Spot Battle and the host's parameter panel
//   on the throwdown picker, which retail gets from live config, and a 1 s join countdown (nobody to wait for offline);
// - client_tick.cpp apply_local_connection_timeouts (local_timeouts): the game's connection is a loopback to the world
//   it hosts itself, so its in-game timeouts and the inactivity kick can only drop an idle player to the splash screen.
// Each field offset comes from the game's own field record (an ADDR_SITES entry, bytes checked); the value is written
// again whenever the game puts it back (notes/re/boot_engine_settings.md, notes/re/settings_throwdowns_timeouts.md).
// Bool, float and int32 fields, the type read from the record. Turning a key off (debug menu) puts the game's value back.
static const struct {
    const char *key;
    const char *site;
    uint64_t type;
    uint32_t size;
    float value; // bool fields: 0 or 1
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
#if defined(ADDR_THROWDOWN_SETTINGS_TYPE)
    {"throwdown_modes", "setting_throwdown_enable_spot_battle", ADDR_THROWDOWN_SETTINGS_TYPE, 0x40, 1},
    {"throwdown_modes", "setting_throwdown_enable_skate", ADDR_THROWDOWN_SETTINGS_TYPE, 0x40, 1},
    {"throwdown_modes", "setting_throwdown_enable_advanced_parameters", ADDR_THROWDOWN_SETTINGS_TYPE, 0x40, 1},
    {"throwdown_modes", "setting_throwdown_queue_start_timer", ADDR_THROWDOWN_SETTINGS_TYPE, 0x40, 1.0f},
    {"local_timeouts", "setting_online_inactivity_timeout_enabled", ADDR_ONLINE_SETTINGS_TYPE, 0x300, 0},
    {"local_timeouts", "setting_client_ingame_timeout", ADDR_CLIENT_SETTINGS_TYPE, 0x188, -1.0f},
    {"local_timeouts", "setting_server_ingame_timeout", ADDR_SERVER_SETTINGS_TYPE, 0x170, -1.0f},
#endif
#if defined(ADDR_GAME_RENDER_SETTINGS_TYPE)
    // fps60 (features/render/fps60.c flips at 60 Hz): what the game's own 60 fps tiers (target_60_present, target_60_sim)
    // change: dynamic resolution with a 16 ms GPU target (the PS4 data has 33, the regulator's own default is 16.6 ms)
    // down to 50 % of the render scale (resolution_scale_0_5_to_1), and, under fps60_sim, MaxSimFps 60 (the rate itself:
    // features/render/fps60.c, through the game loop's setter). notes/re/render_fps60.md
    {"fps60", "setting_drs_enable", ADDR_GAME_RENDER_SETTINGS_TYPE, 0x200, 1},
    {"fps60", "setting_drs_target_time", ADDR_GAME_RENDER_SETTINGS_TYPE, 0x200, 16.0f},
    {"fps60", "setting_drs_min", ADDR_GAME_RENDER_SETTINGS_TYPE, 0x200, 0.5f},
    {"fps60_sim", "setting_sim_max_fps", ADDR_SIMULATION_TIME_SETTINGS_TYPE, 0x40, 60.0f},
    // perf_overlay: the engine's own frame counter (PerfOverlaySettings; fps, simulation and GPU times), off by default.
    // Probe: whether the PS4 build still draws it (it would also show whether the CPU or the GPU holds the frame rate).
    {"perf_overlay", "setting_perf_draw_fps", ADDR_PERF_OVERLAY_SETTINGS_TYPE, 0x118, 1},
    {"perf_overlay", "setting_perf_draw_sim", ADDR_PERF_OVERLAY_SETTINGS_TYPE, 0x118, 1},
    {"perf_overlay", "setting_perf_draw_gpu", ADDR_PERF_OVERLAY_SETTINGS_TYPE, 0x118, 1},
#endif
};
#define RS_ENGINE_SETTING_COUNT (sizeof(RS_ENGINE_SETTINGS) / sizeof(RS_ENGINE_SETTINGS[0]))
_Static_assert(RS_ENGINE_SETTING_COUNT <= 64, "logged is a 64-bit mask");

// The field TypeInfo pointer in a record may or may not be relocated: accept both.
static int field_is(uint64_t type, uint64_t want) { return type == want || type == g_base + want; }

void apply_engine_settings(void) {
    static int state; // 0 unchecked, 1 ready
    static uint32_t offsets[RS_ENGINE_SETTING_COUNT]; // 0: entry refused
    static uint8_t is_float[RS_ENGINE_SETTING_COUNT]; // 0 bool (1 byte), 1 float, 2 int32
    static uint32_t found[RS_ENGINE_SETTING_COUNT]; // the game's own value (raw bits) while ours is held
    static uint64_t caches[RS_ENGINE_SETTING_COUNT];
    static uint64_t logged, held; // bit i: setting i written once / ours in place
    if (!state) {
        for (size_t i = 0; i < RS_ENGINE_SETTING_COUNT; i++) {
            uint64_t record = checked_function(RS_ENGINE_SETTINGS[i].site);
            uint32_t offset = record ? stall_u32(record + 8) : 0;
            uint64_t type = record ? stall_u64(record + 0x10) : 0;
            int fl = field_is(type, ADDR_FLOAT_TYPE) ? 1 : field_is(type, ADDR_INT32_TYPE) || field_is(type, ADDR_UINT32_TYPE) ? 2 : 0;
            if (!offset || offset + (fl ? 4u : 1u) > RS_ENGINE_SETTINGS[i].size || !(fl || field_is(type, ADDR_BOOL_TYPE))) {
                rs_log("OrbiSkate: engine settings: field record %s MISMATCH (type 0x%lx), setting off", RS_ENGINE_SETTINGS[i].site,
                       (unsigned long)type);
                continue;
            }
            offsets[i] = offset;
            is_float[i] = (uint8_t)fl;
        }
        state = 1;
    }
    for (size_t i = 0; i < RS_ENGINE_SETTING_COUNT; i++) {
        const char *key = RS_ENGINE_SETTINGS[i].key;
        int on = cfg_enabled(key) && (strcmp(key, "fps60_sim") != 0 || cfg_enabled("fps60")); // fps60_sim only with fps60
        if (!offsets[i] || (!on && !(held & (1ull << i))))
            continue;
        // Settings of one class share the cache of its first entry.
        size_t c = i;
        while (c > 0 && RS_ENGINE_SETTINGS[c - 1].type == RS_ENGINE_SETTINGS[i].type)
            c--;
        uint64_t object = settings_object(g_base + RS_ENGINE_SETTINGS[i].type, &caches[c]);
        if (!object || !readable(object, RS_ENGINE_SETTINGS[i].size, NULL, NULL))
            continue;
        volatile uint8_t *byte = (volatile uint8_t *)(object + offsets[i]);
        volatile uint32_t *word = (volatile uint32_t *)byte;
        union {
            float f;
            uint32_t u;
        } ours, now;
        ours.f = RS_ENGINE_SETTINGS[i].value;
        if (!is_float[i])
            ours.u = RS_ENGINE_SETTINGS[i].value != 0;
        else if (is_float[i] == 2)
            ours.u = (uint32_t)(int32_t)RS_ENGINE_SETTINGS[i].value;
        now.u = is_float[i] ? *word : *byte;
        if (!on) { // turned off from the menu: the game's own value back, unless the game changed it since
            if (now.u == ours.u) {
                if (is_float[i])
                    *word = found[i];
                else
                    *byte = (uint8_t)found[i];
            }
            held &= ~(1ull << i);
            rs_log("OrbiSkate: [+%lu ms] engine settings (%s): %s back to the game's own", elapsed_ms(), RS_ENGINE_SETTINGS[i].key,
                   RS_ENGINE_SETTINGS[i].site);
            continue;
        }
        if (now.u == ours.u)
            continue;
        found[i] = now.u; // the game's: first write, or the game put its own back
        held |= 1ull << i;
        if (is_float[i])
            *word = ours.u;
        else
            *byte = (uint8_t)ours.u;
        if (!(logged & (1ull << i))) {
            logged |= 1ull << i;
            if (is_float[i] == 1)
                rs_log("OrbiSkate: [+%lu ms] engine settings (%s): %s %.3f -> %.3f (object 0x%lx +0x%x)", elapsed_ms(),
                       RS_ENGINE_SETTINGS[i].key, RS_ENGINE_SETTINGS[i].site, (double)now.f, (double)ours.f,
                       (unsigned long)object, (unsigned)offsets[i]);
            else
                rs_log("OrbiSkate: [+%lu ms] engine settings (%s): %s %d -> %d (object 0x%lx +0x%x)", elapsed_ms(),
                       RS_ENGINE_SETTINGS[i].key, RS_ENGINE_SETTINGS[i].site, (int)now.u, (int)ours.u,
                       (unsigned long)object, (unsigned)offsets[i]);
        }
    }
}
#else
void apply_engine_settings(void) {}
#endif
