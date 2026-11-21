// SPDX-License-Identifier: GPL-3.0-or-later
// The MODS tab: installed mods (enable, load order, updates, conflicts, details, remove) and mod profiles.
// Port of ReSkate Launcher/gui_mods.cpp and gui_mods_profiles.cpp. main.cpp only supplies the Env and forwards
// draw / input; the logic lives in mod_manager.* and profiles.*.
#pragma once
#include "mods.h"
#include "progress.h"
#include "ui.h"
#include <functional>
#include <string>
#include <vector>

namespace mods_panel {

using JobFn = std::function<std::string(const Progress &, const Cancel &)>; // returns a toast ("" = none)

struct Env {
    std::function<void(const std::string &)> toast;
    std::function<void(const char *title, JobFn fn)> start_job; // main's background job (one at a time)
    std::vector<mods::Package> *listing = nullptr;              // Thunderstore list, written only by jobs
    bool *listing_loaded = nullptr;
};

void init(const Env &env);
void refresh(); // rescan the Mods folder; also closes sub-views (call on tab switch)
void rescan_later(); // mods arrived (downloads.cpp): rescan on the next frame, the view stays
// The MOD MANAGER pages: 0 MY MODS, 1 GET MODS (browse.cpp), 2 PROFILES. page() is the one this panel shows.
int page();
void show(int page);
// The page tiles along the top of `p`, `shown_page` lit (main.cpp draws them over GET MODS too).
void tiles(const ui::Page &p, int shown_page);
void draw(const ui::Page &p); // the page's content
bool at_root();               // MY MODS or PROFILES with no dialog: CIRCLE leaves, L1/R1 change page
bool on_button(unsigned b); // pressed buttons while the MODS tab is shown; true = consumed
const char *hint();

} // namespace mods_panel
