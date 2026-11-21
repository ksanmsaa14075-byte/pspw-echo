// SPDX-License-Identifier: GPL-3.0-or-later
// SETTINGS page, in the ReSkate launcher's look (reference Launcher/gui_settings.cpp settings_window): a LAUNCHER and a
// PLUGIN tile along the top, the open side's pages as tabs, rows in boxes. The plugin reads
// /data/OrbiSkate/config.ini (RS_CONFIG_FILE: `key=0|1`) then menu.ini (switches changed in its in-game menu, read
// last). The launcher writes config.ini and drops the key from menu.ini so its choice wins at next boot.
#pragma once
#include <string>

namespace settings {
void load();
// `plugin_ok`: the plugin is installed (for the foot line).
void draw(bool verify_tls, bool plugin_ok);
enum Action { NONE, UPDATE_PLUGIN };
// A pad press (ORBIS_PAD_BUTTON_* mask) other than CIRCLE. `verify_tls` is main.cpp's option, flipped here.
Action on_button(unsigned pad, bool &verify_tls);
std::string hint();
} // namespace settings
