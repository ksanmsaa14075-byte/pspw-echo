// SPDX-License-Identifier: GPL-3.0-or-later
// GET MODS page (port of ReSkate's gui_mods_browse.cpp + thunderstore.cpp): Thunderstore listing (gzipped index chunks,
// plain listing as fallback), icons, categories, sort, search, version choice, README viewer, details panel.
#pragma once
#include "progress.h"
#include "ui.h"
#include <functional>
#include <string>

namespace browse {
using JobFn = std::function<std::string(const Progress &, const Cancel &)>;
// What the page needs from main.cpp (its background-job runner).
struct Host {
    std::function<void(const char *title, JobFn fn)> start_job; // result text is toasted when non-empty
    std::function<void(const std::string &)> toast;
    std::function<bool()> busy; // a job is running
};
void init(const Host &host);
void enter();                    // the tab was opened: loads the listing once
void draw(const ui::Page &p);    // the page's content, under the MOD MANAGER tiles
void on_button(unsigned buttons); // pressed buttons (ORBIS_PAD_BUTTON_*)
bool can_leave();                // list view with no search active: CIRCLE leaves the page
int count();                     // mods in the Thunderstore listing once loaded, else 0
void installed_changed();        // mods arrived (downloads.cpp): re-read what is installed
bool modal();                    // details / README / category screen open: L1/R1 must not switch tabs
const char *hint();              // footer line
} // namespace browse
