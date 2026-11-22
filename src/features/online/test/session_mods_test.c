// SPDX-License-Identifier: GPL-3.0-or-later
// Host self-test of the session mod list (parse, write back, what a guest lacks):
//   gcc -std=c11 -Wall -Isrc src/features/online/test/session_mods_test.c -o build/session_mods_test && build/session_mods_test
#define SESSION_MODS_PURE
#include "../session_mods.c"
#include <assert.h>
#include <stdio.h>

int main(void) {
    ModRef host[RS_MODS_MAX], local[RS_MODS_MAX], need[RS_MODS_MAX];
    // Spaces around colons, an id with a quote-breaking character and one without an id are left out.
    int nh = parse_mods("[{\"id\": \"Dingo-Map\", \"version\": \"1.2.0\"},{\"id\":\"Bad id\"},{\"version\":\"1\"},"
                        "{\"id\":\"A-Boards\",\"version\":\"\"},{\"id\":\"C-Wheels\",\"version\":\"2.0.0\"}]",
                        host, RS_MODS_MAX);
    assert(nh == 3 && !strcmp(host[0].id, "Dingo-Map") && !strcmp(host[0].version, "1.2.0") && !host[1].version[0]);
    char out[RS_MODS_JSON];
    write_mods(host, nh, out, sizeof(out));
    assert(!strcmp(out, "[{\"id\":\"Dingo-Map\",\"version\":\"1.2.0\"},{\"id\":\"A-Boards\",\"version\":\"\"},"
                        "{\"id\":\"C-Wheels\",\"version\":\"2.0.0\"}]"));
    ModRef again[RS_MODS_MAX];
    assert(parse_mods(out, again, RS_MODS_MAX) == nh);
    write_mods(host, 0, out, sizeof(out));
    assert(!strcmp(out, "[]") && parse_mods("", again, RS_MODS_MAX) == 0);
    // Too small a buffer keeps whole entries only.
    write_mods(host, nh, out, 50);
    assert(!strcmp(out, "[{\"id\":\"Dingo-Map\",\"version\":\"1.2.0\"}]"));
    // The guest has Dingo-Map (other case, same version), A-Boards at some version, C-Wheels at another: only C-Wheels.
    int nl = parse_mods("[{\"id\":\"dingo-map\",\"version\":\"1.2.0\"},{\"id\":\"A-Boards\",\"version\":\"9\"},"
                        "{\"id\":\"C-Wheels\",\"version\":\"1.0.0\"},{\"id\":\"Extra-Mod\",\"version\":\"1\"}]",
                        local, RS_MODS_MAX);
    assert(nl == 4);
    int nn = missing_mods(host, nh, local, nl, need);
    assert(nn == 1 && !strcmp(need[0].id, "C-Wheels"));
    assert(missing_mods(host, nh, local, 0, need) == 3);
    puts("session_mods_test: ok");
    return 0;
}
