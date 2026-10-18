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
#define attr_module_hidden __attribute__((weak)) __attribute__((visibility("hidden")))

#include "core/common.h"

// Metadata read by the GoldHEN plugin loader.
attr_public const char *g_pluginName = "orbiskate";
attr_public const char *g_pluginDesc = "OrbiSkate";
attr_public const char *g_pluginAuth = "OrbiSkate contributors";
attr_public uint32_t g_pluginVersion = 0x00000001;

#include "plugin/logo_png.h"
#define RS_LOGO_FILE RS_LOG_DIR "/orbiskate.png"

static void rs_notify(const char *text) {
    static OrbisNotificationRequest req; // zeroed, 3 KiB: not on the stack
    memset(&req, 0, sizeof(req));
    req.type = NotificationRequest;
    req.targetId = -1;
    req.useIconImageUri = 1;
    strncpy(req.message, text, sizeof(req.message) - 1);
    strncpy(req.iconUri, RS_LOGO_FILE, sizeof(req.iconUri) - 1);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

// Two notifications 2 s apart, off the loader thread. The system decides how long each one stays on screen.
static void *notify_thread(void *arg) {
    rs_notify("OrbiSkate Loaded");
    sceKernelUsleep(2000000);
    rs_notify("Made by interverti and Ex");
    return NULL;
}

static void notify_loaded(void) {
    sceKernelMkdir(RS_LOG_DIR, 0777);
    int32_t fd = sceKernelOpen(RS_LOGO_FILE, RS_O_WRONLY | RS_O_CREAT | RS_O_TRUNC, 0666);
    if (fd >= 0) {
        sceKernelWrite(fd, RS_LOGO_PNG, sizeof(RS_LOGO_PNG));
        sceKernelClose(fd);
    }
    OrbisPthread th;
    if (scePthreadCreate(&th, NULL, notify_thread, NULL, "rs_notify") == 0)
        scePthreadDetach(th);
    else
        rs_notify("OrbiSkate Loaded");
}

static volatile int g_plugin_inited = 0;

static int32_t do_plugin_init(void) {
    if (__sync_lock_test_and_set(&g_plugin_inited, 1))
        return 0;

    g_t0_us = sceKernelGetProcessTime();
    rs_log("OrbiSkate loaded (init called)");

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
    load_config();
    // File I/O only, on its own thread: never touches the game.
    if (cfg_enabled("save_db") && !save_db_start(cfg_enabled("local_challenges")))
        rs_log("OrbiSkate: save db: scePthreadCreate failed");
    verify_sites();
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
    hook_play_event_send();
    hook_user_value_save();
    hook_loadouts();
    hook_news();
    hook_player_card();
    hook_challenge_requests();
    hook_register_onboarding();
    hook_local_level_request(); // after hook_client_update, which checks the original bytes of local_level_request

    uint64_t backend_services = 0;
    if (!read_u64(g_base + ADDR_ENGINE_BACKEND_SERVICES, &backend_services)) {
        rs_log("OrbiSkate: backend_services slot unreadable");
        return 0;
    }
    rs_log("OrbiSkate: backend_services = 0x%lx", (unsigned long)backend_services);

    // Reached only if the module was found, the signature matched and the read worked.
    notify_loaded();
    rs_log("OrbiSkate: OrbiSkate Loaded (notification sent)");

    return 0;
}

int32_t attr_public plugin_load(int32_t argc, const char *argv[]) {
    return do_plugin_init();
}

int32_t attr_public plugin_start(int32_t argc, const char *argv[]) {
    return do_plugin_init();
}

int32_t attr_public module_start(int64_t argc, const void *args) {
    return do_plugin_init();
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
