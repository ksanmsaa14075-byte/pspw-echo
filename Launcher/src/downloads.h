// SPDX-License-Identifier: GPL-3.0-or-later
// The MOD MANAGER's downloads (reference Launcher/gui_mods_downloads.cpp): every mod asked for waits in a queue that a
// thread installs in turn (mod_manager::install: download, unpack, what it needs). Nothing covers the page while they
// run: a bar along its bottom says how far they are, and L3 opens the queue, where one or all can be cancelled.
#pragma once
#include "mods.h"
#include "ui.h"
#include <string>
#include <vector>

namespace downloads {
// UI thread. Queues `pkgs` (what is already waiting or on its way is not asked for twice); `listing` resolves what they
// need. Returns an error to show, or "".
std::string add(const std::vector<mods::Package> &pkgs, const std::vector<mods::Package> &listing);
bool busy();                                     // a mod waits or installs
std::string label(const std::string &full_name); // "QUEUED" / "INSTALLING" while it is in the queue, else ""
// UI thread, each frame: true once mods arrived since the last call (the pages read the mods folder again).
bool collect();
// The bar takes this much off the bottom of a MOD MANAGER page (0: no bar). The page sets foot_y -= bar_height().
int bar_height();
void draw(const ui::Page &p); // the bar under the page's foot line (p as adjusted), the queue over it when open
bool open();                  // the queue is shown: it takes the pad
void on_button(unsigned b);   // L3 opens / closes; the rest while open
std::string hint();           // footer line while open
} // namespace downloads
