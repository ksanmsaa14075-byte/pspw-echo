// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Luau plugins (plugins.cpp): the enabled mods with a reskate-plugin.json, port of the base of ReSkate's
// Extension/Plugins (plugin_vm, plugin_manifest, plugin_api's base set). Config key `plugins`.
#ifdef __cplusplus
extern "C" {
#endif
void plugins_tick(void); // client tick (game thread): loads the plugins on the first call, then their tick handlers
// api_camera.cpp, for the camera height write (native_settings.c, any thread): a plugin's camera in the button's cycle,
// 0 none, 1 in it and off, 2 in it and on; and the step the button asks of it.
int rs_plugin_camera_cycle(void);
void rs_plugin_camera_cycle_step(int enter);
int plugins_console(int argc, char **argv); // console_tick (game thread): runs a plugin's command, 0 if none matched
int plugins_score_rows(char rows[][48], int most); // any thread: a plugin's score line as overlay pills (api_hud.cpp)
#ifdef __cplusplus
}
#endif
