// SPDX-License-Identifier: GPL-3.0-or-later
// SETTINGS tab: launcher options (launcher.cfg) and the plugin switches the launcher may set. The plugin reads
// /data/OrbiSkate/config.ini (RS_CONFIG_FILE: `key=0|1`, plus `lm_level=`) then menu.ini (switches changed in its in-game
// menu, read last). The launcher writes config.ini and drops the key from menu.ini so its choice wins at next boot.
#pragma once
#include <string>

namespace settings {
void load();
int count();
void draw(int &sel, int x, int y, int w, bool verify_tls);
// CROSS on a row. `tls_toggle` flips the launcher's own TLS verify option (kept in main.cpp's state).
void activate(int sel, bool &verify_tls);
std::string hint();
} // namespace settings
