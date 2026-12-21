// SPDX-License-Identifier: GPL-3.0-or-later
// OrbiSkate - GoldHEN plugin porting ReSkate (https://github.com/Dingo-Shenanigans/ReSkate) to skate. on PS4.
// Fan project, not affiliated with or endorsed by Electronic Arts or Full Circle.

#define attr_public __attribute__((visibility("default")))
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

// ==== ECHO ESP (Memory Read) ====
// Offsets من SDK
#define GOBJECTS_OFFSET 0x4BA7768
#define GWORLD_OFFSET   0x4CA8F40
#define OWNING_GAME_INSTANCE 0x0190
#define LOCAL_PLAYERS 0x0038
#define PLAYER_CONTROLLER 0x0030
#define ACKNOWLEDGED_PAWN 0x0388
#define ROOT_COMPONENT 0x0158
#define RELATIVE_LOCATION 0x015C

static uint64_t read_ptr_echo(uint64_t addr) {
    uint64_t val = 0;
    if (!read_u64(addr, &val)) return 0;
    return val;
}

static float read_float_echo(uint64_t addr) {
    float val = 0.0f;
    uint32_t raw = 0;
    if (!read_u32(addr, &raw)) return 0.0f;
    memcpy(&val, &raw, 4);
    return val;
}

void print_echo_player_pos(void) {
    uint64_t gworld = read_ptr_echo(GWORLD_OFFSET);
    if (!gworld) { rs_log("[Echo] GWorld is null"); return; }

    uint64_t game_instance = read_ptr_echo(gworld + OWNING_GAME_INSTANCE);
    if (!game_instance) return;

    uint64_t local_players = read_ptr_echo(game_instance + LOCAL_PLAYERS);
    if (!local_players) return;

    uint64_t player_controller = read_ptr_echo(local_players + PLAYER_CONTROLLER);
    if (!player_controller) return;

    uint64_t pawn = read_ptr_echo(player_controller + ACKNOWLEDGED_PAWN);
    if (!pawn) return;

    uint64_t root_comp = read_ptr_echo(pawn + ROOT_COMPONENT);
    if (!root_comp) return;

    float x = read_float_echo(root_comp + RELATIVE_LOCATION);
    float y = read_float_echo(root_comp + RELATIVE_LOCATION + 4);
    float z = read_float_echo(root_comp + RELATIVE_LOCATION + 8);

    rs_log("[Echo] Player Pos: X=%.2f Y=%.2f Z=%.2f", x, y, z);
}

static volatile int g_plugin_inited = 0;

static int32_t do_plugin_init(void) {
    if (__sync_lock_test_and_set(&g_plugin_inited, 1))
        return 0;

    g_t0_us = sceKernelGetProcessTime();
    rs_log_reset();
    rs_log("OrbiSkate %s loaded (init called), plugin built %s %s", RS_VERSION, __DATE__, __TIME__);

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
    modmerge_init();
    modmerge_selftest();
    load_config();
    if (cfg_enabled("save_db") && !save_db_start((cfg_enabled("local_challenges") ? SAVE_DB_LOAD_CHALLENGES : 0) |
                                                    (cfg_enabled("local_cosmetics") ? SAVE_DB_LOAD_COSMETICS : 0)))
        rs_log("OrbiSkate: save db: scePthreadCreate failed");
    if (!update_start())
        rs_log("OrbiSkate: update: scePthreadCreate failed");
    if (!discord_start())
        rs_log("OrbiSkate: discord: scePthreadCreate failed");
    mods_probe_start();
    verify_sites();
    patch_ea_block();
    patch_np_account_id();
    patch_login_manager();
    patch_flow();
    patch_readiness();
    patch_async_prepare();
    hook_async_prepare();
    hook_menu_expression();
    hook_menu_execute();
    hook_client_update();
    hook_expressions();
    patch_trigger_natives();
    hook_throwdown_probe();
    patch_board_wear();
    hook_objects();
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
    load_screen_probe_start();
    hook_bus_stops();
    hook_challenge_requests();
    crash_watch();
    hang_probe_start();
    hook_register_onboarding();
    hook_multiplayer_probe();
    hook_remote_board();
    hook_local_level_request();
    hook_load_screen_exit();
    hook_noclip();
    hook_no_bail();
    hook_physics_steps();
    hook_trick_feed();
    hook_time_of_day();
    hook_pool_usage();
    hook_music_ui();
    hook_overlay();
    hook_replay_drafts();
    hook_mods_layer_prefix();
    hook_io_profile();
    hook_morph_pool();
    hook_mods_layer_trace();
    hook_export_trace();
    hook_key_smooth();
    hook_stretch();
    hook_rc2_null_guard();
    hook_rc2_stream_guard();
    hook_resource_lookup_probe();
    hook_chunk_guid_guard();
    hook_coop_net_probe();

    uint64_t backend_services = 0;
    if (!read_u64(g_base + ADDR_ENGINE_BACKEND_SERVICES, &backend_services)) {
        rs_log("OrbiSkate: backend_services slot unreadable");
        return 0;
    }
    rs_log("OrbiSkate: backend_services = 0x%lx", (unsigned long)backend_services);

    // Reached only if the module was found, the signature matched and the read worked.
    notify_loaded();
    print_echo_player_pos(); // نطبع إحداثيات اللاعب

    return 0;
}

int32_t attr_public attr_entry plugin_load(int32_t argc, const char *argv[]) {
    return do_plugin_init();
}

int32_t attr_public attr_entry plugin_start(int32_t argc, const char *argv[]) {
    return do_plugin_init();
}

int32_t attr_public attr_module_hidden module_start(int64_t argc, const void *args) {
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
