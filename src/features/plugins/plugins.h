// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Luau plugins (plugins.cpp): the enabled mods with a reskate-plugin.json, port of the base of ReSkate's
// Extension/Plugins (plugin_vm, plugin_manifest, plugin_api's base set). Config key `plugins`.
#ifdef __cplusplus
extern "C" {
#endif
void plugins_tick(void); // client tick (game thread): loads the plugins on the first call, then their tick handlers
#ifdef __cplusplus
}
#endif
