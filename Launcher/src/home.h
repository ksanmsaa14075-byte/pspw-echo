// SPDX-License-Identifier: GPL-3.0-or-later
// Home screen in the ReSkate PC launcher's look: photo background, name plate, wordmark, STATUS panel, tile column.
#pragma once
#include <string>

namespace home {
enum Tile { SETTINGS, MODS, UPDATE, PLAY, TILE_COUNT };
struct Info {
    bool game = false, plugin_ok = false, plugin_declared = false;
    int mods = 0;
    std::string user, boot_error;
};
void init();   // after gfx::init: loads the background photo, icons and wordmark from /app0/assets
void draw(int sel, const Info &i);
// Page title in the wordmark's brush face, rotated like the PC launcher's page_title(); top-left at (x, y).
void page_title(const std::string &text, int x, int y);
} // namespace home
