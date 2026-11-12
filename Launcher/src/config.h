// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/version.h" // RS_VERSION: the launcher tracks the plugin's version (see CLAUDE.md release rule)

#define GAME_TITLE_ID "CUSA37423"
#define DATA_DIR "/data/OrbiSkate"
#define MODS_DIR DATA_DIR "/mods"
#define CACHE_DIR DATA_DIR "/cache"
#define SETTINGS_FILE DATA_DIR "/launcher.cfg"
#define GAME_PKG_URL_FILE DATA_DIR "/game_pkg_url.txt"
#define PLUGIN_DIR "/data/GoldHEN/plugins"
#define PLUGIN_PATH PLUGIN_DIR "/orbiskate.prx"
#define PLUGINS_INI "/data/GoldHEN/plugins.ini"
#define UPDATE_MANIFEST_URL "https://git.lbxmb.fr/interverti/orbiskate/releases/download/update/updates.txt"
#define THUNDERSTORE_LISTING_URL "https://thunderstore.io/c/reskate/api/v1/package/"
#define USER_AGENT "OrbiSkateLauncher/1.0 (PlayStation 4)"
#define LAUNCHER_VERSION RS_VERSION

// Where the game .pkg is downloaded from when it is not installed. Default: the project file host. Override with
// `make GAME_PKG_URL=https://...` or put the URL in GAME_PKG_URL_FILE. BGFT downloads and installs it at once.
#ifndef GAME_PKG_URL
#define GAME_PKG_URL "https://files.lbxmb.fr/public/api/resources/download?hash=cgMdEQ6gYrbmtOO5GDrusQ"
#endif
