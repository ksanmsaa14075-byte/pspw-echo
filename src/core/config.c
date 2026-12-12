// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// Feature switches, on by default as below. RS_CONFIG_FILE is optional and only overrides: one `key=1` (on) or
// `key=0` (off) per line, `#` starts a comment. RS_MENU_FILE, same format, holds the switches changed in the debug menu
// (written by cfg_set) and is read last.
static struct {
    const char *key;
    int on;
} RS_CONFIG[] = {
    // local_challenges: 1.29 only; the 1.30 catalog layout is not reversed and loading challenges.json is the 1.30 crash suspect.
    {"patch_np", 0},           {"patch_login", 0},          {"patch_flow", 1},
    {"scan_menu", 0},       {"hook_menu", 0},          {"hook_exec", 0},            {"client_tick", 1},
    {"level_request", 0},   {"hook_level_request", 1}, {"request_baseline", 0},     {"enable_chunks", 1},
    {"local_entitlements", 1}, {"local_play_events", 1}, {"starter_loadout", 1},    {"expr_trace", 0},
    {"log_event_send", 1}, {"skip_ftue_event", 0}, {"log_user_get", 1}, {"population_probe", 1}, {"population_off_base", 1}, {"skip_onb_0", 0}, {"skip_onb_1", 0}, {"skip_onb_2", 0}, {"skip_onb_3", 0}, {"skip_onb_4", 0}, {"skip_onb_5", 1}, {"skip_onb_6", 1}, {"skip_onb_7", 1}, {"skip_onb_8", 1}, {"skip_onb_9", 0},  {"log_challenges", 1},  {"patch_readiness", 1},    {"notify_entitlements", 1},  {"session_fail_bam", 1},
    {"async_prepare", 1},   {"log_async_prepare", 0},  {"replay_onboarding", 1},    {"unlock_neighborhoods", 1},
    {"unlock_slots", 1},    {"save_db", 1},          {"local_challenges", RS_LOCAL_CHALLENGES},
    {"local_user_values", 1}, {"local_loadouts", 1}, {"local_quests", 1}, {"local_triggers", 1}, {"local_news", 1},
    {"local_rip_score", 1}, {"local_player_card", 1}, {"local_hub", 1}, {"local_travel", 1}, {"local_bus_stops", 1}, {"unlock_bus_stops", 1},
    {"offline_settings", 1}, {"board_wear", 1}, {"ea_block", 1}, {"local_native_settings", 1}, {"local_gameplay_settings", 1}, {"local_cosmetics", 1}, {"local_objects", 1}, {"complete_challenges", 1},
    {"pause_tabs_probe", 0}, {"texture_probe", 1}, {"game_texture_probe", 1}, {"load_screen_probe", 1}, {"own_pages", 1}, {"native_body", 0}, {"tab_overlay", 0}, {"hub_pages", 1}, {"page_probe", 0}, {"backdrop_probe", 0}, {"hide_shop_tab", 1}, {"mp_probe", 1}, {"mp_probe_create", 1}, {"mp_sync", 1}, {"mp_remote", 1}, {"mp_cosmetics", 1}, {"mp_objects", 1}, {"voice", 1}, {"mp_collision", 1}, {"online", 0}, {"online_selftest", 0}, {"online_pair_on_boot", 1}, {"gameplay_activities", 0}, {"gameplay_progression", 0}, {"gameplay_dev_menus", 0}, {"party_collision", 0}, {"probe_load_screen_exit", 0}, {"overlay_probe", 1}, {"display_dump", 1}, {"coop_probe", 0}, {"gpu_overlay", 0}, {"gpu_submit_probe", 1}, {"noclip_hooks", 1}, {"no_bail_hooks", 1}, {"no_bail", 0}, {"return_after_bail", 0}, {"low_camera", 0}, {"first_person_cycle", 0}, {"low_camera_board", 1}, {"dark_pop", 0}, {"freecam", 1}, {"replay_drafts", 1}, {"trace_export", 1}, {"log_placements", 1}, {"local_placements", 1}, {"park_editor", 0}, {"population", 0}, {"population_all_ghosts", 0}, {"fog", 0}, {"atmosphere", 1}, {"filmic", 1}, {"crash_log", 1},
    // Update of the plugin itself (features/update/): the check and the download run on their own thread. auto_update=0
    // only announces a new build (toast + menu); a downloaded one is installed at the next start either way.
    {"update_check", 1}, {"auto_update", 1},
    // Mods phase 0 (features/mods/probe.c): lists /app0/Data and /download0 in the log, copies the top-level TOCs to
    // /data/OrbiSkate/probe/. File I/O only, own thread, 30 s after boot. Done once (run of 9752859): off.
    {"mods_probe", 0},
    // Mods phase 0 (features/mods/layer.c): copies /data/OrbiSkate/mods/lcu/* into /download0/LCU/, the game's own top
    // layout layer (read at the next boot). Nothing happens without that folder. File I/O only, own thread.
    {"mods_layer", 1},
    // In-game mods (MODS page, src/modmerge/live.cpp): APPLY merges again into the mounted patch at once, as ReSkate does;
    // off, the changes wait for the next start.
    {"mods_live", 1},
    // DingoMorph render heaps raised to 64 MiB for mod morph data (features/assets/morph_pool.c), like ReSkate.
    {"morph_pool", 1},
    // Skater API (src/features/skater/): score HUD reader, trick feed hook (read-only) and its switch; trick_names replaces
    // the trick names the string table lacks in the game's own ticker (at the model write).
    {"score_hud", 1}, {"trick_feed_hooks", 1}, {"trick_feed", 0}, {"trick_names", 1},
    // Revert Boost (SKATER > CHEATS): speed on an auto revert / board bend landing, in the noclip physics hooks. Off by default.
    {"revert_boost", 0},
    // First person camera: no hook or patch of its own, nothing happens until the SKATER > FIRST PERSON toggle (off each boot)
    // is set; then it calls the camera controller. Needs mp_probe=1 (its animation hook gives the skater pose).
    {"first_person", 1},
    {"throwdown_modes", 1}, {"local_timeouts", 1}, {"throwdown_probe", 1}, // throwdown_probe: log only, capped (features/throwdowns/probe.c)
    // Offline throwdown picker (features/throwdowns/probe.c, solo plan steps 1-2): stock modes and others-allowed answered
    // true when no backend answers. Untested on console.
    {"throwdown_offline", 1},
    // Time of day: the SubWorldReference constructor / destructor hooks only record the time layers; nothing changes until
    // a time is picked in MAP > TIME AND WEATHER or on the HOME tile (Default each boot).
    {"time_of_day_hooks", 1},
    // Local music player (ADDONS > MUSIC, features/music/): its own audio port, no hook. Off by default (the game's own music only). Untested on console.
    {"music", 0},
    // Native music screen offline (features/music/music_ui.c): the init sends no request and its callback is invoked from
    // the client tick, so Back works. Untested on console.
    {"music_ui", 1},
    // Route C (features/music/service_probe.c, music_jsex_tick): drive the game's JsEx client from the game thread. On: once,
    // ~10 s after the client is live, it initialises JsEx and sends the Internal ping, logging the result. The earlier worker-
    // thread version froze the splash (488d6e4); this one runs from client_tick (CLAUDE.md), byte-verified and marker-guarded.
    {"music_service_probe", 1},
    // Luau plugins (features/plugins/): the enabled mods with a reskate-plugin.json, under ReSkate's manifest rules. Every
    // ReSkate function exists; one OrbiSkate lacks returns nil and says so once. Nothing runs without such a mod.
    // Untested on console. Off: the first boot with it on crashed in plugins_tick with no plugin installed (2026-11-22,
    // signal 11 at the first client ticks); on again once that crash is read with the CI's ELF.
    {"plugins", 0},
    // Rotating parks (features/world/park_rotation.c): a random layout in each San Vansterdam lot once per boot. Untested on console.
    {"park_randomize", 0},
    // World layers (features/world/time_of_day.c): Default / On / Off per layer of the level, MAP > LAYERS AND CROWDS. Untested on console.
    {"world_layers", 0},
    // Online sessions on the host's map (features/online/session_map.c): the host publishes it, guests follow, a guest's own
    // travel is refused.
    {"mp_host_map", 1},
    // Mods follow the session (features/online/session_mods.c): the host publishes its enabled mods, a guest installs the
    // missing ones from the catalog and merges them live before following the host's map. Untested on console.
    {"mp_host_mods", 1},
    // Nametags: names over the remote skaters (menu ONLINE > CONNECTION). Reads only; drawn by the overlay with the menu closed.
    {"nametags", 1},
    {"hide_challenges", 0}, // ReSkate hidden_challenges: local challenges answer "not available" (features/progression/challenges.c)
    {"nametag_dots", 1}, // far and off-screen players as dots (ReSkate nametag_dots)
    // Replay keyframe smoothing (features/replay/key_smooth.c): the session rebuild hook and two component slot swaps, at boot.
    // Untested on console. Smoothness kept as the menu value key_smooth_amount.
    {"key_smooth", 1},
    // Stretched resolution (features/render/stretch.c): the two view aspect writes go through a stub, at boot. The ratio is the
    // menu value stretch_aspect (0 the game's own). Untested on console.
    {"stretch_hooks", 1},
    // RenderCore2 end-of-frame copy (features/render/rc2_null_guard.c): a NULL bindless descriptor gets a zeroed one instead
    // of a crash at e+0x9d224 (bedroom custom map), logged. Untested on console.
    {"rc2_null_guard", 1},
    // RenderCore2 replay op 30 (features/render/rc2_stream_guard.c): a program reading a vertex stream the packet lacks gets
    // empty streams instead of a crash at e+0xa03b5f2 (Mirage custom map), logged. Untested on console.
    {"rc2_stream_guard", 1},
    // Named render-resource lookup probe (features/render/resource_lookup_probe.c): logs the resource Skate3Improved's render
    // crash caller (rs_render_build_effect) cannot find. Diagnostic.
    {"resource_lookup_probe", 1},
    // render_null_sub (features/render/resource_lookup_probe.c): when that lookup misses for rs_render_build_effect, return a
    // zeroed stand-in resource instead of NULL so the effect renders degenerate rather than faulting at e+0x7575261. Untested on console.
    {"render_null_sub", 1},
    // Hang backtrace probe (src/core/crash.c): at the hang watchdog trap, signals the suspect thread so it logs its own
    // live backtrace (the real wait site). Diagnostic, off by default. Arm with `set hang_probe 1` in the dev console.
    {"hang_probe", 0},
    // Stream-node probe (features/render/stream_node_probe.c): counts how often each texture streaming node is reprocessed
    // (rs_stream_texture_node). At the hang watchdog trap, crash.c dumps the highest counts: a node reprocessed without end
    // (a resource that never becomes resident) is the stream livelock. Diagnostic, off by default. Arm with `set stream_probe 1`.
    {"stream_probe", 0},
    // Chunk-GUID lookup guard (features/render/chunk_guid_guard.c): rs_chunk_guid_lookup's probe has no not-found exit, so a
    // chunk GUID dropped from the PS4 build spins (hang) or faults on a garbage resolver result (segfault e+0x7cd4d59, both
    // via the texture stream path). The guard bounds the probe and returns the empty sentinel (0) for an absent GUID, logging
    // it. On by default: without it Skate3Improved crashes/hangs at state 13. Untested on console.
    {"chunk_guid_guard", 1},
    {"speed_hud_imperial", 0}, // the speed HUD in mph and ft instead of km/h and m
    {"speed_hud", 0}, // speed, air time and height in the top-left corner, menu closed (SANDBOX > MAP & HUD)
    {"perf_hud", 0}, // client update and frame timing in the top-left corner, menu closed (SETTINGS > PERFORMANCE)
    // Chat: the session's log and the players' messages in the bottom-right corner, a touchpad press opens the system keyboard
    // (features/online/chat.c). Outside a session the touchpad opens the developer console (features/console) and its output shows here.
    {"chat", 1},
    // Discord status (features/discord/, link in /data/OrbiSkate/discord/): the map and the session on the player's Discord profile. Contacts discord.com
    // only once the console is linked (menu ONLINE > STATUS > DISCORD).
    {"discord", 1},
};
#define RS_CONFIG_COUNT (sizeof(RS_CONFIG) / sizeof(RS_CONFIG[0]))
static uint8_t g_saved[RS_CONFIG_COUNT]; // changed in the menu: kept in RS_MENU_FILE
// Numbers the menu keeps (time of day, fog settings): `key=value` lines of RS_MENU_FILE whose key is not a switch.
#define RS_VALUE_MAX 128 // was 64, raised for the sky and wind rows (21 more keys); first person alone keeps ~20, fog 6: at 16 the low camera sliders found no slot and fell back to their defaults
static struct {
    char key[32];
    float value;
} g_values[RS_VALUE_MAX];
static int g_value_count;
// lm_level= in config.ini: bam (default, BAM_LevelRoot), none (Root alone) or any asset path of the level registry.
char g_lm_level[160] = "bam";

int cfg_enabled(const char *key) {
    for (size_t i = 0; i < RS_CONFIG_COUNT; i++)
        if (strcmp(RS_CONFIG[i].key, key) == 0)
            return RS_CONFIG[i].on;
    return 0;
}

// Rewrites RS_MENU_FILE with every switch changed in the menu so far (this boot or a previous one).
static void save_menu_file(void) {
    char buf[8192]; // 128 values at ~25 bytes each plus the switches
    size_t len = 0;
    for (size_t i = 0; i < RS_CONFIG_COUNT && len < sizeof(buf) - 64; i++)
        if (g_saved[i])
            len += (size_t)snprintf(buf + len, sizeof(buf) - len, "%s=%d\n", RS_CONFIG[i].key, RS_CONFIG[i].on);
    for (int i = 0; i < g_value_count && len < sizeof(buf) - 64; i++)
        len += (size_t)snprintf(buf + len, sizeof(buf) - len, "%s=%g\n", g_values[i].key, (double)g_values[i].value);
    int32_t fd = sceKernelOpen(RS_MENU_FILE, RS_O_WRONLY | RS_O_CREAT | RS_O_TRUNC, 0666);
    if (fd < 0) {
        rs_log("OrbiSkate: config: cannot write %s (0x%x)", RS_MENU_FILE, fd);
        return;
    }
    sceKernelWrite(fd, buf, len);
    sceKernelClose(fd);
}

static int value_index(const char *key, int add) {
    for (int i = 0; i < g_value_count; i++)
        if (strcmp(g_values[i].key, key) == 0)
            return i;
    if (!add || g_value_count == RS_VALUE_MAX || strlen(key) >= sizeof(g_values[0].key))
        return -1;
    strcpy(g_values[g_value_count].key, key);
    return g_value_count++;
}

float cfg_value(const char *key, float fallback) {
    int i = value_index(key, 0);
    return i < 0 ? fallback : g_values[i].value;
}

void cfg_value_set(const char *key, float value) {
    int i = value_index(key, 0);
    if (i >= 0 && g_values[i].value == value)
        return;
    if (i < 0 && (i = value_index(key, 1)) < 0) {
        rs_log("OrbiSkate: config: no room to keep '%s'", key);
        return;
    }
    g_values[i].value = value;
    save_menu_file();
}

// Switches the menu sets for this boot only: never written to RS_MENU_FILE, a line there is ignored.
static int session_only(const char *key) { return strcmp(key, "online") == 0; }

// Runtime switch (the debug menu), saved to RS_MENU_FILE so it holds after a restart. Unknown key: ignored.
void cfg_set(const char *key, int on) {
    for (size_t i = 0; i < RS_CONFIG_COUNT; i++)
        if (strcmp(RS_CONFIG[i].key, key) == 0 && (RS_CONFIG[i].on != (on != 0) || !g_saved[i])) {
            RS_CONFIG[i].on = on != 0;
            if (session_only(key))
                return;
            g_saved[i] = 1;
            save_menu_file();
        }
}

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t')
        s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r'))
        *--e = 0;
    return s;
}

static void load_file(const char *path, int menu) {
    static char buf[4096];
    int32_t fd = sceKernelOpen(path, 0, 0);
    int64_t n = 0;
    if (fd < 0) {
        if (!menu)
            rs_log("OrbiSkate: no %s, built-in defaults", path);
    } else {
        n = (int64_t)sceKernelRead(fd, buf, sizeof(buf) - 1); // the SDK declares size_t, errors are negative
        sceKernelClose(fd);
    }
    buf[n > 0 ? n : 0] = 0;
    for (char *line = buf, *next; line; line = next) {
        next = strchr(line, '\n');
        if (next)
            *next++ = 0;
        char *hash = strchr(line, '#');
        if (hash)
            *hash = 0;
        char *eq = strchr(line, '=');
        if (!eq) {
            if (*trim(line))
                rs_log("OrbiSkate: config: ignored line '%s'", trim(line));
            continue;
        }
        *eq = 0;
        char *key = trim(line), *value = trim(eq + 1);
        if (!menu && strcmp(key, "lm_level") == 0) {
            if (*value && strlen(value) < sizeof(g_lm_level))
                strcpy(g_lm_level, value);
            else
                rs_log("OrbiSkate: config: lm_level='%s' empty or too long, bam", value);
            continue;
        }
        size_t i = 0;
        while (i < RS_CONFIG_COUNT && strcmp(RS_CONFIG[i].key, key) != 0)
            i++;
        if (i == RS_CONFIG_COUNT && menu && *value) { // a number the menu keeps
            char *end;
            float v = strtof(value, &end);
            int at = *end == 0 ? value_index(key, 1) : -1;
            if (at >= 0)
                g_values[at].value = v;
            else
                rs_log("OrbiSkate: config: %s='%s' ignored", key, value);
        } else if (i == RS_CONFIG_COUNT)
            rs_log("OrbiSkate: config: unknown key '%s'", key);
        else if (menu && session_only(key))
            rs_log("OrbiSkate: config: %s in %s ignored (this boot only)", key, path);
        else if (strcmp(value, "1") != 0 && strcmp(value, "0") != 0)
            rs_log("OrbiSkate: config: %s='%s' is not 0 or 1, default kept", key, value);
        else
            RS_CONFIG[i].on = value[0] == '1', g_saved[i] |= menu;
    }
}

void load_config(void) {
    load_file(RS_CONFIG_FILE, 0);
    load_file(RS_MENU_FILE, 1);
    // One line per ~400 characters: a single line is cut by the log buffer and hid the keys after the first ~25.
    char line[512];
    size_t len = 0;
    for (size_t i = 0; i < RS_CONFIG_COUNT; i++) {
        len += (size_t)snprintf(line + len, sizeof(line) - len, " %s=%d", RS_CONFIG[i].key, RS_CONFIG[i].on);
        if (len > 400 || i + 1 == RS_CONFIG_COUNT) {
            rs_log("OrbiSkate: config:%s", line);
            len = 0;
        }
    }
    rs_log("OrbiSkate: config: lm_level=%s", g_lm_level);
}
