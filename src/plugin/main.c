// SPDX-License-Identifier: GPL-3.0-or-later
//
// OrbiSkate - GoldHEN plugin porting ReSkate (https://github.com/Dingo-Shenanigans/ReSkate) to skate. on PS4.
// Fan project, not affiliated with or endorsed by Electronic Arts or Full Circle.
//
// This program is free software: you can redistribute it and/or modify it under the terms of the
// GNU General Public License as published by the Free Software Foundation, either version 3 of the
// License, or (at your option) any later version. This program is distributed in the hope that it
// will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
// FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
// You should have received a copy of the GNU General Public License along with this program.
// If not, see <https://www.gnu.org/licenses/>.
#define attr_public __attribute__((visibility("default")))
// The loader calls module_start with a stack that is not 16-byte aligned (crash run 2026-10-18: movaps at
// rs_thread_start+0x20, rbp-0x60 = 0x87998): realign it on entry, before any SSE spill or zeroing.
#define attr_entry __attribute__((force_align_arg_pointer))
#define attr_module_hidden __attribute__((weak)) __attribute__((visibility("hidden")))

#include "features/assets/game_textures.h"
#include "features/assets/morph_pool.h"
#include "features/mods/probe.h"
#include "features/mods/layer.h"
#include "modmerge/modmerge.h"
#include "core/common.h"
#include "core/version.h"
#include "features/coop/net_probe.h"
#include "features/throwdowns/probe.h"
#include "features/multiplayer/remote_board.h"
#include "features/update/update.h"
#include "features/music/music.h"
#include "features/render/chunk_guid_guard.h"
#include "features/world/pool_usage.h"
#include "features/mods/io_profile.h"
#include "features/render/rc2_null_guard.h"
#include "features/render/rc2_stream_guard.h"
#include "features/render/resource_lookup_probe.h"
#include "features/render/stretch.h"
#include "plugin/logo.h"
#include "plugin/notify.h"

// Metadata read by the GoldHEN plugin loader.
attr_public const char *g_pluginName = "orbiskate";
attr_public const char *g_pluginDesc = "OrbiSkate";
attr_public const char *g_pluginAuth = "OrbiSkate contributors";
attr_public uint32_t g_pluginVersion = RS_VERSION_HEX;

// The icon server (plugin/logo.c) has to be up before the first toast: ShellUI fetches the icon itself. rs_notify falls
// back to the public icon when the server could not start, so a toast always carries an icon URL.
static void notify_loaded(void) {
    logo_start();
    rs_notify("OrbiSkate " RS_VERSION "\nMade by interverti and Ex");
    char combo[48], text[96];
    overlay_pad_combo_name(combo, sizeof(combo));
    snprintf(text, sizeof(text), "%s to open the OrbiSkate menu", combo);
    rs_notify(text);
}

static volatile int g_plugin_inited = 0;

static int32_t do_plugin_init(void) {
    if (__sync_lock_test_and_set(&g_plugin_inited, 1))
        return 0;

    g_t0_us = sceKernelGetProcessTime();
    rs_log_reset();
    rs_log("OrbiSkate %s loaded (init called), plugin built %s %s", RS_VERSION, __DATE__, __TIME__);

    // Read-only on the game: no hook, no memory write.
    if (!find_main_module()) {
        rs_log("OrbiSkate: main module not found");
        return 0;
    }
    rs_log("OrbiSkate: main module base = 0x%lx, end = 0x%lx", (unsigned long)g_base, (unsigned long)g_seg_end);

    uintptr_t sig = g_base + ADDR_SIGNATURE_OFFSET;
    if (!readable(sig, sizeof(ADDR_SIGNATURE), NULL, NULL)) {
        rs_log("OrbiSkate: signature address 0x%lx not readable", (unsigned long)sig);
        return 0;
    }
    if (memcmp((const void *)sig, ADDR_SIGNATURE, sizeof(ADDR_SIGNATURE)) != 0) {
        const uint8_t *b = (const uint8_t *)sig;
        rs_log("OrbiSkate: build non supportée (signature at 0x%lx: %02x %02x %02x %02x ...)", (unsigned long)sig,
               b[0], b[1], b[2], b[3]);
        return 0;
    }
#if defined(PS4_VERSION_125)
    rs_log("OrbiSkate: build 1.25 détectée (signature OK)");
#elif defined(PS4_VERSION_130)
    rs_log("OrbiSkate: build 1.30 détectée (signature OK)");
#else
    rs_log("OrbiSkate: build 1.29 détectée (signature OK)");
#endif
    modmerge_init(); // C++ global constructors of the merge code, before anything uses it
    modmerge_selftest();
    load_config();
    // File I/O only, on its own thread: never touches the game.
    if (cfg_enabled("save_db") && !save_db_start((cfg_enabled("local_challenges") ? SAVE_DB_LOAD_CHALLENGES : 0) |
                                                    (cfg_enabled("local_cosmetics") ? SAVE_DB_LOAD_COSMETICS : 0)))
        rs_log("OrbiSkate: save db: scePthreadCreate failed");
    // Update of the plugin itself (features/update/): file I/O and HTTP on its own thread, no game call. Returns at once.
    if (!update_start())
        rs_log("OrbiSkate: update: scePthreadCreate failed");
    // Discord status (features/discord/): HTTP on its own thread, idle until the console is linked. No game call.
    if (!discord_start())
        rs_log("OrbiSkate: discord: scePthreadCreate failed");
    mods_probe_start(); // file I/O only, own thread
    // Online (phase 2, backend/) is not started here: the first session request from the menu starts it.
    verify_sites();
    patch_ea_block(); // before any DirtySock name lookup
    patch_np_account_id();
    patch_login_manager();
    patch_flow();
    patch_readiness();
    patch_async_prepare(); // checks the function's first 32 bytes, before the hook below displaces 20 of them (run 451)
    hook_async_prepare();
    hook_menu_expression();
    hook_menu_execute();
    hook_client_update();
    hook_expressions();
    patch_trigger_natives(); // after hook_expressions: needs the running-expression record
    hook_throwdown_probe();  // log only (throwdown_probe), same need
    patch_board_wear();      // same
    hook_objects();          // same (Flow records)
    hook_placements();
    hook_play_event_send();
    hook_user_value_save();
    hook_user_value_get();
    hook_native_settings();
    hook_gameplay_settings();
    hook_loadouts();
    hook_news();
    hook_player_card();
    hook_has_entitlement();
    hook_hub();
    hook_travel();
    load_screen_probe_start(); // log only
    hook_bus_stops();
    hook_challenge_requests();
    crash_watch();
    hang_probe_start(); // cfg hang_probe (off): logs GameSimulationLoop's backtrace when the sim thread stalls
    hook_register_onboarding();
    hook_multiplayer_probe(); // observe-only, notes/re/multiplayer_00_plan.md S0
    hook_remote_board();      // remote boards' bones, notes/re/multiplayer_board_render_pose.md
    hook_local_level_request(); // after hook_client_update, which checks the original bytes of local_level_request
    hook_load_screen_exit();    // observe-only, probe_load_screen_exit
    hook_noclip();              // noclip_hooks
    hook_no_bail();             // no_bail_hooks
    hook_physics_steps();       // physics_steps_hooks: plugins' physics_step
    hook_trick_feed();          // trick_feed_hooks
    hook_time_of_day();         // time_of_day_hooks
    hook_pool_usage();          // observe-only: EntityBus snapshots, for the entity-slot high (pool_usage)
    hook_music_ui();            // music_ui
    hook_overlay();             // overlay_probe, stage 1 of the SDK-free overlay
    hook_replay_drafts();       // observe-only: the catalogue's VFS mkdir (replay_drafts)
    hook_mods_layer_prefix();   // Patch layer in /mods/patch/ (mods_layer)
    hook_io_profile();          // observe-only: what each level load reads, game package vs /data (io_profile)
    hook_morph_pool();          // morph_pool: before the engine init builds the DingoMorph heaps
    hook_mods_layer_trace();    // observe-only: the game's file-exists tests under /LCU (mods_layer)
    hook_export_trace();        // observe-only: the files a replay export opens, writes, unlinks (trace_export)
    hook_key_smooth();          // key_smooth: free camera replay keys smoothed at their rebuild
    hook_stretch();             // stretch_hooks: view aspect for the stretched resolution
    hook_rc2_null_guard();      // rc2_null_guard: a NULL bindless descriptor zeroed at the end-of-frame copy
    hook_rc2_stream_guard();    // rc2_stream_guard: vertex streams a program reads past its packet replayed empty
    hook_resource_lookup_probe(); // observe-only: names the render resource Skate3Improved's crash caller cannot find
    hook_chunk_guid_guard();    // chunk_guid_guard: bound the chunk-GUID lookup so a dropped chunk returns not-found, not crash/hang
    hook_coop_net_probe();      // observe-only: rs_send_networked_event (coop_probe)

    uint64_t backend_services = 0;
    if (!read_u64(g_base + ADDR_ENGINE_BACKEND_SERVICES, &backend_services)) {
        rs_log("OrbiSkate: backend_services slot unreadable");
        return 0;
    }
    rs_log("OrbiSkate: backend_services = 0x%lx", (unsigned long)backend_services);

    // Reached only if the module was found, the signature matched and the read worked.
    notify_loaded(); // starts the icon server first, then queues the two toasts

    return 0;
}

int32_t attr_public attr_entry plugin_load(int32_t argc, const char *argv[]) {
    return do_plugin_init();
}

int32_t attr_public attr_entry plugin_start(int32_t argc, const char *argv[]) {
    return do_plugin_init();
}

// Nothing here: module_start runs while the loader is still loading this module (klog: "OrbiSkate loaded" before
// "[GoldHEN] Loaded Plugin"). Starting the save thread and hooking from there froze the whole process about one start in
// two (2026-10-18). GoldHEN calls plugin_load once the module is loaded.
int32_t attr_public module_start(int64_t argc, const void *args) {
    return 0;
}

int32_t attr_public plugin_unload(int32_t argc, const char *argv[]) {
    return 0;
}

int32_t attr_public plugin_stop(int32_t argc, const char *argv[]) {
    return 0;
}

int32_t attr_public module_stop(int64_t argc, const void *args) {
    return 0;
}
