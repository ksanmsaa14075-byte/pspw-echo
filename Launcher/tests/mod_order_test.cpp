// SPDX-License-Identifier: GPL-3.0-or-later
// Host check for mod_order: c++ -std=c++17 -Isrc tests/mod_order_test.cpp src/mod_order.cpp src/util.cpp && ./a.out
#include "mod_order.h"
#include "util.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

int main() {
    char tpl[] = "/tmp/mod_order_XXXXXX";
    std::string root = mkdtemp(tpl);
    for (auto d : {"B-two", "a-one", "C-three", "patch", ".reskate"})
        util::mkdirs(root + "/" + d);
    util::write_file(root + "/load_order.txt", "C-three\r\nmissing\nC-three\n");
    util::write_file(root + "/B-two/.disabled", "");

    auto r = mod_order::read(root); // migration
    assert(r.size() == 3 && r[0].name == "C-three" && r[1].name == "a-one" && r[2].name == "B-two");
    assert(r[0].enabled && r[1].enabled && !r[2].enabled);
    assert(!util::exists(root + "/load_order.txt") && !util::exists(root + "/B-two/.disabled"));
    std::string t;
    assert(util::read_file(root + "/mods.json", t) && t.find("\"B-two\", \"enabled\": false") != std::string::npos);

    assert(mod_order::set_enabled(root, "b-two", true) && mod_order::read(root)[2].enabled);
    util::mkdirs(root + "/D-four");
    r = mod_order::read(root);
    assert(r.size() == 4 && r[3].name == "D-four"); // unlisted goes last

    util::write_file(root + "/mods.json", "{\"schema\":1,\"mods\":[{\"name\":\"a-one\",\"enabled\":true,\"x\":1}]}");
    r = mod_order::read(root); // malformed: rebuilt from disk, by name
    assert(r.size() == 4 && r[0].name == "a-one" && r[3].name == "D-four");

    assert(!mod_order::valid_name("..") && !mod_order::valid_name("Patch") && !mod_order::valid_name("a/b") &&
           !mod_order::valid_name("a\"b") && mod_order::valid_name("Owner-Mod 1.0"));
    util::rm_rf(root);
    puts("mod_order ok");
}
