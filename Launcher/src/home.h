// SPDX-License-Identifier: GPL-3.0-or-later
// Home screen in the ReSkate PC launcher's look (reference Launcher/gui_home.cpp frame()): wordmark top left, account
// plate / MOD MANAGER / PLAY down the right, announcement banner and a status or WHAT'S NEW tile bottom left.
#pragma once
#include "gfx.h"
#include "info.h"
#include <string>

namespace home {
// What the controller can land on. SETTINGS is the plate's cog.
enum Target { SETTINGS, MODS, PLAY, NEWS, LOWER, TARGET_COUNT };
struct Info {
    bool game = false, plugin_ok = false, plugin_declared = false;
    int mods_on = 0, mods_total = 0, updates = 0;
    std::string user, boot_error;
    bool busy = false; // a job runs: PLAY reads CANCEL, the lower tile shows its progress
    std::string job_title, job_msg;
    float job_frac = -1;
};
void init(); // after gfx::init: loads the background photo and icons from /app0/assets
// After sys::init (the jailbreak opens /system_data): the console user's profile picture for the account plate. Without
// one the plate keeps the OrbiSkate icon.
void load_avatar(int32_t user_id);
void draw(int sel, const Info &i);
// The target a D-pad press leads to from `sel` (ORBIS_PAD_BUTTON_* mask); targets not shown are skipped.
int move(int sel, unsigned pad, const Info &i);
// The page CROSS on LOWER / NEWS opens (NONE when that tile only reports).
info::Screen opens(int target, const Info &i);
// Page title in the wordmark's brush face, rotated -4 degrees about its centre like the PC launcher's page_title();
// (x, y) is the top left of the text before the rotation.
void page_title(const std::string &text, int x, int y, gfx::Font &f);
} // namespace home
