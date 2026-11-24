// SPDX-License-Identifier: GPL-3.0-or-later
// Host check of the reskate-levels.json reader (src/modmerge/vfs/levels.cpp): make modmerge-levels-test
#include "modmerge/vfs/levels.h"
#include <cassert>
#include <cstdio>

int main() {
    using mm::vfs::parse_levels;
    std::string issue;
    // the Skate 3 Improved mod's manifest, as it ships
    auto l = parse_levels(R"({"schema":1,"levels":[{"asset":"levels/game/dingolevel_reskate_skate3improved/dingolevel_reskate_skate3improved","displayName":"Skate3Improved","startPoints":["DefaultStartPoint"]}]})", issue);
    assert(issue.empty() && l.size() == 1 && l[0].name == "Skate3Improved" && l[0].start == "DefaultStartPoint");
    l = parse_levels("\xEF\xBB\xBF{ \"schema\": 1, \"levels\": [ {\"asset\": \"Levels/Game/A/B\", \"displayName\": \"Caf\\u00e9\", "
                     "\"startPoints\": [\"a\", \"b\"], \"worldLayers\": {\"winter\": \"on\"}} ] }", issue);
    assert(issue.empty() && l.size() == 1 && l[0].name == "Caf\xC3\xA9" && l[0].start.empty());
    // every one fails closed
    for (const char *bad : {
             R"({"schema":2,"levels":[]})",
             R"({"schema":1,"levels":[],"x":1})",
             R"({"schema":1,"levels":[{"asset":"levels/game/dingolevel_root/dingolevel_root","displayName":"R","startPoints":[]}]})",
             R"({"schema":1,"levels":[{"asset":"levels/game/a/../b","displayName":"R","startPoints":[]}]})",
             R"({"schema":1,"levels":[{"asset":"levels/game/a","displayName":"R","startPoints":[]}]})",
             R"({"schema":1,"levels":[{"asset":"levels/game/a/b/","displayName":"R","startPoints":[]}]})",
             R"({"schema":1,"levels":[{"asset":"levels/game/a/b","displayName":"","startPoints":[]}]})",
             R"({"schema":1,"levels":[{"asset":"levels/game/a/b","displayName":"R","startPoints":["x","X"]}]})",
             R"({"schema":1,"levels":[{"asset":"levels/game/a/b","displayName":"R","startPoints":[]},{"asset":"LEVELS/game/a/b","displayName":"S","startPoints":[]}]})",
             R"({"schema":1,"levels":[{"asset":"levels/game/a/b","displayName":"R","startPoints":[],"worldLayers":{"x":"maybe"}}]})",
             R"({"schema":1,"schema":1,"levels":[]})",
             R"({"schema":1,"levels":[]} x)",
             R"([[[[[[[[[[1]]]]]]]]]])",
         }) {
        l = parse_levels(bad, issue);
        assert(!issue.empty() && l.empty());
    }
    std::vector<mm::vfs::Level> all;
    mm::vfs::add_levels(all, {{"levels/game/a/b", "First", ""}});
    mm::vfs::add_levels(all, {{"Levels/Game/A/B", "Second", ""}, {"levels/game/c/d", "Third", "S", "m"}});
    assert(all.size() == 2 && all[0].name == "First" &&
           mm::vfs::levels_text(all) == "levels/game/a/b\tFirst\t\t\nlevels/game/c/d\tThird\tS\tm\n");
    std::puts("levels_test: ok");
}
