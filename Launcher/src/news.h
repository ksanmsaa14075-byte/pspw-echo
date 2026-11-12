// SPDX-License-Identifier: GPL-3.0-or-later
// Home banner and changelog data. The ReSkate PC launcher reads api.reskate.dev (announcement, legal, GitHub releases);
// that backend serves ReSkate, not OrbiSkate, so here everything comes from the plugin's update channel updates.txt
// (scripts/release/manifest.sh): version, date, notes (commit subjects), plus optional keys the release workflow does
// not write yet: announcement=, announcement_link=, launcher_version=, launcher_pkg=.
#pragma once
#include <string>
#include <vector>

namespace news {
struct Data {
    bool loaded = false, failed = false, busy = false;
    std::string error, version, date, game, announcement, announcement_link, launcher_version, launcher_pkg;
    std::vector<std::string> notes; // one commit subject per entry
};
void refresh();   // starts a fetch on its own thread unless one runs; call at start and on demand
Data get();       // snapshot
bool launcher_outdated(const Data &d);
// Banner for the HOME tab (announcement, latest plugin build, launcher update notice).
void draw_banner(int x, int y, int w);
} // namespace news
