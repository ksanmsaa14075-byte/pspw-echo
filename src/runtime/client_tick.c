// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/assets/game_textures.h"
#include "features/console/console.h"
#include "features/mods/live.h"
#include "features/multiplayer/nametags.h"
#include "features/multiplayer/spectate.h"
#include "features/multiplayer/voice.h"
#include "features/overlay/overlay.h"
#include "features/multiplayer/remote_collision.h"
#include "features/skater/first_person.h"
#include "features/skater/freecam.h"
#include "features/skater/low_camera.h"
#include "features/skater/skater_api.h"
#include "features/world/time_of_day.h"

volatile uint64_t g_client; // set by the client_tick hook (game thread), read by the watcher
volatile uint64_t g_last_tick_us; // process time of the last client tick; the hang probe watches it for a stuck sim
volatile int g_world_ready;

// --- Client tick (notes/re/runtime_client_tick.md). Everything below runs on the game thread, inside rs_client_update. ---
// Game functions are called only from here (CLAUDE.md).

typedef void (*client_update_fn)(uint64_t, uint64_t);
static Detour g_update_detour;
static volatile int g_update_hook_installed;

// Logs ticks slower than RS_TICK_GAP_US (at most one line a second), to timestamp stutters against the rest of the log.
#define RS_TICK_GAP_US 50000u
static void log_tick_gap(uint64_t client) {
    static uint64_t last_us, last_log_us;
    uint64_t now = sceKernelGetProcessTime();
    g_last_tick_us = now; // the hang probe reads this to tell a stuck sim thread from a live one
    uint64_t gap = last_us ? now - last_us : 0;
    last_us = now;
    if (gap >= RS_TICK_GAP_US && now - last_log_us >= 1000000u) {
        last_log_us = now;
        rs_log("OrbiSkate: [+%lu ms] slow tick: %lu ms since the previous one (client state %u)", elapsed_ms(),
               (unsigned long)(gap / 1000), *(const volatile uint32_t *)(client + ADDR_CLIENT_STATE));
    }
}

// Every readable()/stall_*() is a syscall (sceKernelQueryMemoryProtection): the per-tick upkeep below made about 17 per
// frame. It runs once every RS_TICK_MAINTENANCE_PERIOD ticks (about 0.5 s at 60 fps) instead.
#define RS_TICK_MAINTENANCE_PERIOD 32u

static void on_client_tick(uint64_t client) {
    static int logged_client, requested, on_splash;
    static uint32_t last_state = ~0u, last_type = ~0u;
    static uint64_t last_asset = ~0ull, checked_client;
    static unsigned ticks;
    if (client != checked_client) { // the client object stays mapped: check it once
        if (!readable(client, ADDR_CLIENT_DESCRIPTION + 0x30, NULL, NULL))
            return;
        checked_client = client;
    }
    uint64_t vtable = *(const volatile uint64_t *)client;
    int ours = vtable == g_base + ADDR_ENGINE_CLIENT_VTABLE;
    if (ours)
        g_client = client;
    if (!logged_client) {
        logged_client = 1;
        rs_log("OrbiSkate: [+%lu ms] client 0x%lx vtable 0x%lx (Ghidra 0x%lx), expected 0x%lx: %s", elapsed_ms(),
               (unsigned long)client, (unsigned long)vtable, (unsigned long)(vtable - g_base + 0x1000000),
               (unsigned long)(g_base + ADDR_ENGINE_CLIENT_VTABLE), ours ? "MATCH" : "MISMATCH");
    }
    if (!ours)
        return;
    log_tick_gap(client);
    init_starter_loadout();
    update_challenge_requests();
    deliver_news();
    pose_sync_tick();
    chat_tick(); // after pose_sync_tick: the chat lines of the datagrams it has just taken, and the session's own
    voice_tick();
    if (overlay_pad_bind_pressed(OVERLAY_BIND_NAMETAGS)) // binds (SETTINGS > CONTROLS); the voice mute is read in voice_tick
        cfg_set("nametags", !cfg_enabled("nametags"));
    if (overlay_pad_bind_pressed(OVERLAY_BIND_NAMETAG_DOTS))
        cfg_set("nametag_dots", !cfg_enabled("nametag_dots"));
    if (overlay_pad_bind_pressed(OVERLAY_BIND_FREECAM)) // same requests as the menu tiles
        rs_freecam_request(!rs_freecam_requested());
    if (overlay_pad_bind_pressed(OVERLAY_BIND_NOCLIP) && (rs_skater_noclip() || rs_skater_noclip_ready())) // as the tile: not armed without its hook
        rs_skater_set_noclip(!rs_skater_noclip());
    // Same setters as the HOME tiles; each is skipped when its tile would be greyed.
    if (overlay_pad_bind_pressed(OVERLAY_BIND_HIDE_HUD))
        rs_skater_set_hud_hidden(!rs_skater_hud_hidden());
    if (overlay_pad_bind_pressed(OVERLAY_BIND_CHALLENGES))
        cfg_set("hide_challenges", !cfg_enabled("hide_challenges"));
    if (overlay_pad_bind_pressed(OVERLAY_BIND_TIME_OF_DAY) && rs_time_of_day_available())
        rs_time_of_day_set((rs_time_of_day() + 1) % 8);
    if (overlay_pad_bind_pressed(OVERLAY_BIND_FIRST_PERSON) && cfg_enabled("first_person"))
        rs_first_person_set(!rs_first_person());
    if (overlay_pad_bind_pressed(OVERLAY_BIND_NO_BAIL) && rs_skater_no_bail_ready())
        rs_skater_set_no_bail(!rs_skater_no_bail());
    if (overlay_pad_bind_pressed(OVERLAY_BIND_BOOST_FORWARD)) // amounts of SKATER > CHEATS > BOOSTS
        rs_skater_boost_now(cfg_value("boost_forward", 15.0f), 0.0f);
    if (overlay_pad_bind_pressed(OVERLAY_BIND_BOOST_UP))
        rs_skater_boost_now(0.0f, cfg_value("boost_up", 8.0f));
    remote_collision_tick(); // after pose_sync_tick: the remote skaters of this tick exist
    rs_score_hud_tick();
    spectate_observe(client); // before the Freecam: the view still is the game's camera of the previous tick
    freecam_tick(client);
    rs_first_person_tick(client); // every tick: the camera pose is set after each client update
    low_camera_tick(client); // after first person: it gives the camera back as soon as first person, Freecam or spectate want it
    noclip_tick(client);
    console_tick(); // before rs_skater_teleport_tick: a tp command is sent this tick
    rs_skater_teleport_tick();
    rs_speed_hud_tick(); // after rs_skater_teleport_tick: the position of this tick
    nametags_tick(client); // after the camera code: the view it projects with is final
    time_of_day_tick();
    music_ui_tick();
    plugins_tick();
    park_rotation_tick();
    update_hub_page();
    fog_tick(); // every tick: a fog value the game rewrites is set again at once
    post_process_tick(); // every tick, as fog: a level load rewrites the settings
    if (ticks++ % RS_TICK_MAINTENANCE_PERIOD == 0) {
        local_profile_ready(client);
        apply_engine_settings();
        rs_skater_tick();
        fps60_tick();
        maintain_skater_slots();
        update_cosmetics();
        worn_items_tick(); // after update_cosmetics: item titles and categories
        deliver_object_categories();
        unlock_active_neighborhoods();
        unlock_bus_stops();
        if (cfg_enabled("log_challenges"))
            probe_challenge_owner(client);
        if (cfg_enabled("local_challenges")) {
            hydrate_challenges(client);
            resolve_challenge_texts();
        }
        hydrate_user_values();
        gameplay_settings_tick();
        sync_quests(client);
        publish_rip_score();
        update_player_card();
        update_hub();
        update_travel(client);
        if (g_world_ready && mods_take_reload()) { // MODS page, APPLY + RELOAD: the same level again, over the new TOCs
            char lm[160], start[96];
            read_cstr(*(const volatile uint64_t *)(client + ADDR_CLIENT_DESCRIPTION + 0x20), lm, sizeof(lm));
            read_cstr(*(const volatile uint64_t *)(client + ADDR_CLIENT_DESCRIPTION + 0x18), start, sizeof(start));
            rs_log("OrbiSkate: mods: reloading '%s' after the live merge", lm);
            if (lm[0])
                request_level(client, lm, start[0] ? start : NULL);
        }
        session_mods_tick(); // before session_map_tick: its worker holds the guest's travel
        session_map_tick(client);
        discord_tick(); // after session_map_tick: the map it found
        update_placements(client);
        park_editor_tick(client);
        update_population();
        crash_watch();
        update_replay_drafts(*(const volatile uint32_t *)(client + ADDR_CLIENT_STATE));
        update_export_trace();
    }
    uint32_t state = *(const volatile uint32_t *)(client + ADDR_CLIENT_STATE);
    uint32_t type = *(const volatile uint32_t *)(client + ADDR_CLIENT_GAME_TYPE);
#if defined(ADDR_RENDER_OBJECT)
    render_object_watch(state);
#endif
    uint64_t asset = *(const volatile uint64_t *)(client + ADDR_CLIENT_DESCRIPTION + 0x10);
    if (state != last_state || type != last_type || asset != last_asset) {
        char level[160], lm[160];
        last_state = state, last_type = type, last_asset = asset;
        read_cstr(asset, level, sizeof(level));
        read_cstr(*(const volatile uint64_t *)(client + ADDR_CLIENT_DESCRIPTION + 0x20), lm, sizeof(lm));
        load_screen_set_destination(lm);
        on_splash = ieq(level, RS_SPLASH_LEVEL);
        g_on_splash = on_splash && !requested;
        g_world_ready = state == 13 && !on_splash; // in a level (not the splash, not loading): the overlay menu may open
        rs_log("OrbiSkate: [+%lu ms] client state %u, game type %u, level '%s', lm '%s'", elapsed_ms(), state, type, level, lm);
        if (on_splash && state == 13 && !requested) { // the game's own splash description, to compare with our request
            rs_log("OrbiSkate: splash description at client+0x%x:", ADDR_CLIENT_DESCRIPTION);
            log_description(client + ADDR_CLIENT_DESCRIPTION);
        }
    }
    if (g_world_ready) { // not during boot: the thread reading the game's files at the splash screen coincided with boot hangs
        static int textures_started;
        if (!textures_started++) {
            game_textures_start();
        }
    }
    if (state == 13 && !on_splash && !g_trace_on && cfg_enabled("expr_trace")) {
        g_trace_on = 1; // the expression hooks are installed with starter_loadout=1
        rs_log("OrbiSkate: [+%lu ms] expr_trace: armed", elapsed_ms());
    }
    if (state == 9 && requested && !on_splash) // only the state 9 after our level change (run 427 fired on the splash)
        request_baseline(client);
    // FTUE_Island leaves state 9 before the watcher starts (run 431): probe the ghosts here, once a second, read only.
    static unsigned long last_ghost_probe;
    if (state == 9 && requested && !on_splash && !g_watcher_started && elapsed_ms() - last_ghost_probe >= 1000) {
        uint64_t cg = g_base + ADDR_CLIENT_GHOST_MANAGER;
        last_ghost_probe = elapsed_ms();
        rs_log("OrbiSkate: [+%lu ms] tick state 9: client ghost +0x7c80 = 0x%lx, flags 0x0d2fc074..77 = 0x%lx", last_ghost_probe,
               (unsigned long)stall_u32(cg + 0x7c80), (unsigned long)stall_u32(g_base + ADDR_SPAWN_BASELINE_FLAGS));
        probe_pending_ghosts(cg);
    }
    // Game type 0 = single player, 1 = hosted (the PS4 splash runs hosted, test A log). ReSkate accepts 1 only with this
    // process's own local server; the server/connection checks are not mapped on PS4, offline there is no remote one.
    if (requested || !on_splash || (state != 13 && state != 21) || type > 1 ||
        !(cfg_enabled("level_request") || g_session_fail_seen))
        return;
    // On the splash PlayGo's own enable pass is long done; leave the manager 1 s before the request uses the chunks.
    static unsigned long chunks_enabled_ms;
    if (cfg_enabled("enable_chunks") && !chunks_enabled_ms) {
        chunks_enabled_ms = elapsed_ms() | 1;
        enable_install_chunks();
    }
    if (chunks_enabled_ms && elapsed_ms() - chunks_enabled_ms < 1000)
        return;
    uint64_t context = 0;
    if (!read_u64(client + ADDR_CLIENT_CONTEXT, &context) || !readable(g_base + ADDR_CONTEXT_BUS_OFFSET, 4, NULL, NULL))
        return;
    uint64_t active = context + *(const volatile uint32_t *)(g_base + ADDR_CONTEXT_BUS_OFFSET) + ADDR_BUS_ACTIVE;
    if (!readable(active, 1, NULL, NULL) || !*(const volatile uint8_t *)active)
        return; // rs_local_level_request would post to address 0x20
    requested = 1; // once per process, as ReSkate's startup load
    g_on_splash = 0;
    request_menu_bam(client);
}

// Performance HUD (perf_hud, SETTINGS > PERFORMANCE): ReSkate Runtime/frame_timing.cpp and Extension/UI/Overlay/perf_overlay.cpp,
// timed here around the game's client update and this plugin's tick (no frame job hook). Published once a second.
static volatile RsPerf g_perf;
static void perf_record(uint64_t t0, uint64_t t1, uint64_t t2) {
    static uint64_t window_t0, last_t0, game_sum, own_sum, game_max, own_max, gap_max;
    static unsigned n;
    if (last_t0 && t0 - last_t0 > gap_max)
        gap_max = t0 - last_t0;
    last_t0 = t0;
    game_sum += t1 - t0, own_sum += t2 - t1;
    game_max = t1 - t0 > game_max ? t1 - t0 : game_max;
    own_max = t2 - t1 > own_max ? t2 - t1 : own_max;
    n++;
    if (!window_t0)
        window_t0 = t0;
    if (t2 - window_t0 < 1000000u)
        return;
    g_perf.updates = (float)n * 1e6f / (float)(t2 - window_t0);
    g_perf.game_ms = (float)game_sum / (float)n / 1000.0f, g_perf.game_max_ms = (float)game_max / 1000.0f;
    g_perf.own_ms = (float)own_sum / (float)n / 1000.0f, g_perf.own_max_ms = (float)own_max / 1000.0f;
    g_perf.gap_max_ms = (float)gap_max / 1000.0f;
    g_perf.valid = 1;
    window_t0 = t2, n = 0, game_sum = own_sum = game_max = own_max = gap_max = 0;
}

int rs_perf(RsPerf *out) {
    if (!cfg_enabled("perf_hud") || !g_perf.valid)
        return 0;
    memcpy(out, (const void *)&g_perf, sizeof(*out));
    return 1;
}

static void client_update_hook(uint64_t client, uint64_t update) {
    if (!cfg_enabled("perf_hud")) {
        g_perf.valid = 0;
        ((client_update_fn)g_update_detour.StubPtr)(client, update);
        on_client_tick(client);
        return;
    }
    const uint64_t t0 = sceKernelGetProcessTime();
    ((client_update_fn)g_update_detour.StubPtr)(client, update);
    const uint64_t t1 = sceKernelGetProcessTime();
    on_client_tick(client);
    perf_record(t0, t1, sceKernelGetProcessTime());
}

void hook_client_update(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; sub rsp,0x4a8 (1.25) / 0x1c8 (1.29, 1.30)
#if defined(PS4_VERSION_125)
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xa8, 0x04, 0x00, 0x00};
#else
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xc8, 0x01, 0x00, 0x00};
#endif
    static const char *const callees[] = {"local_level_request", "string_assign", "level_description_destroy"};
    if (cfg_enabled("level_request") || cfg_enabled("session_fail_bam"))
        for (size_t i = 0; i < sizeof(callees) / sizeof(callees[0]); i++) {
            const AddrSite *site = find_site(callees[i]);
            uintptr_t at = g_base + site->offset;
            if (!readable(at, site->length, NULL, NULL) || memcmp((const void *)at, site->bytes, site->length) != 0) {
                rs_log("OrbiSkate: level_request: %s bytes MISMATCH, client_tick not hooked", callees[i]);
                return;
            }
        }
    const char *key = (cfg_enabled("session_fail_bam") || cfg_enabled("level_request")) ?
                      (cfg_enabled("client_tick") ? "client_tick" : "session_fail_bam") : "client_tick";
    install_logging_hook(key, "client_update", &g_update_detour, (void *)client_update_hook, displaced,
                         sizeof(displaced), &g_update_hook_installed);
}
