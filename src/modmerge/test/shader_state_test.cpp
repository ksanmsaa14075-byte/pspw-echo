// Host check of the shader state database and lookup table (src/modmerge/resource/shader_state.cpp):
// shader_state_test <ps4 db> <payload> <relocations> <ps4 lookup> [<pc db> <payload> <relocations> <pc lookup>]...
// A stock PS4 pair must come back byte for byte; each PC map copy is then merged in and the numbers printed.
#include "modmerge/resource/shader_state.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

using namespace dingosdk::frostbite;
using Bytes = std::vector<std::byte>;

static Bytes slurp(const char *p) {
    std::ifstream in(p, std::ios::binary);
    std::string s{std::istreambuf_iterator<char>(in), {}};
    if (s.empty()) std::fprintf(stderr, "cannot read %s\n", p), std::exit(1);
    const auto *b = reinterpret_cast<const std::byte *>(s.data());
    return {b, b + s.size()};
}
static Bytes meta(const char *payload, const char *relocations, std::size_t size) {
    const std::uint32_t m[4] = {std::uint32_t(std::stoul(payload, nullptr, 0)), std::uint32_t(std::stoul(relocations, nullptr, 0)), 0, 0};
    Bytes out(16);
    std::memcpy(out.data(), m, 16);
    const std::uint32_t tail = std::uint32_t(size - m[0] - m[1]);
    std::memcpy(out.data() + 8, &tail, 4);
    return out;
}

int main(int argc, char **argv) {
    if (argc < 5 || (argc - 5) % 4) return std::fprintf(stderr, "usage: see the file header\n"), 2;
    const auto db = slurp(argv[1]), lookup = slurp(argv[4]);
    const auto dbMeta = meta(argv[2], argv[3], db.size());
    Bytes back, backMeta, backLookup;
    shader_state::write_db(shader_state::read_db(db, dbMeta), back, backMeta);
    assert(back == db && backMeta == dbMeta);
    assert(shader_state::write_lookup(shader_state::read_lookup(lookup)) == lookup);
    shader_state::Merger merger({db, dbMeta, lookup});
    merger.write(back, backMeta, backLookup);
    assert(back == db && backMeta == dbMeta && backLookup == lookup && merger.added() == 0);
    std::printf("stock round trip: byte-identical (%zu + %zu bytes)\n", db.size(), lookup.size());

    for (int i = 5; i < argc; i += 4) {
        const auto pc = slurp(argv[i]), pcLookup = slurp(argv[i + 3]);
        const auto e = merger.add({pc, meta(argv[i + 1], argv[i + 2], pc.size()), pcLookup});
        std::size_t left = 0;
        for (const auto &[items, n] : e.untranslated) left += n;
        std::printf("%s: own %zu, added %zu, already added %zu (disagreed %zu), item lists untranslated %zu (%zu lists), "
                    "lookup untranslated %zu\n", argv[i], e.own, e.added, e.already, e.conflicts, left,
                    e.untranslated.size(), e.no_lookup);
        assert(e.own == e.added + e.already + left + e.no_lookup);
        for (const auto &[items, n] : e.untranslated) {
            std::printf("  %zu x [", n);
            for (const auto x : items) std::printf(" %u", x);
            std::printf(" ]\n");
        }
    }
    if (argc == 5) return 0;
    // The merge read back: every added state there, sorted, with its lookup value.
    merger.write(back, backMeta, backLookup);
    const auto again = shader_state::read_db(back, backMeta);
    assert(again.states.size() == shader_state::read_db(db, dbMeta).states.size() + merger.added());
    assert(shader_state::read_lookup(backLookup).size() == again.states.size());
    assert(std::equal(again.head.begin(), again.head.end(), db.begin())); // payload and relocations as the game has them
    std::printf("merged: %zu states added, reads back\n", merger.added());
}
