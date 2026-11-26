// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// A level's shader state database (<level>_<platform>_shaderstate_db, type
// 0xE2E6955B) and its streamable texture set lookup table (..._shaderstate_
// streamabletexturesetlookuptable, 0x2D254A89), as notes/re/mods_custom_map_render.md
// reads them. A custom map's PC copies add a state for each of its own shader
// block depot keys; the PS4 game has none of them. The PS4 items differ from the
// PC ones, but on the states both platforms have, each PC item list always
// stands for one PS4 item list and each PC lookup value for one PS4 value, so a
// map's own states are carried across through what the shared states teach.
//
// Database: [payload][relocations][tail]; resource meta {u32 payload size,
//   u32 relocation size, u32 tail size, 0}; tail {u32 count, records sorted by
//   key: {u64 key, u32 n, u32 item[n]}}.
// Lookup table: records sorted by key, {u64 key, u64 value}; resource meta zero.

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <span>
#include <string_view>
#include <vector>

namespace dingosdk::frostbite::shader_state {

[[nodiscard]] bool is_db(std::string_view assetName);
[[nodiscard]] bool is_lookup(std::string_view assetName);

using Items = std::vector<std::uint32_t>;

struct Db {
    std::vector<std::byte> head; // payload and relocations, as shipped
    std::uint32_t payload{}, relocations{};
    std::map<std::uint64_t, Items> states;
};

// Throws when the copy is not a database of this kind.
[[nodiscard]] Db read_db(std::span<const std::byte> resource, std::span<const std::byte> resourceMeta);
void write_db(const Db &db, std::vector<std::byte> &resource, std::vector<std::byte> &resourceMeta);
[[nodiscard]] std::map<std::uint64_t, std::uint64_t> read_lookup(std::span<const std::byte> resource);
[[nodiscard]] std::vector<std::byte> write_lookup(const std::map<std::uint64_t, std::uint64_t> &lookup);

struct Copy {
    std::span<const std::byte> db, dbMeta, lookup;
};

struct Added {
    std::size_t own{};       // states the copy has and the base has not
    std::size_t added{};     // of them, carried across
    std::size_t already{};   // of them, an earlier copy carried across
    std::size_t conflicts{}; // of those, carried across differently (the first won)
    std::map<Items, std::size_t> untranslated; // the PC item lists left out, and how many states have each
    std::size_t no_lookup{}; // left out: no lookup value, or one the shared states do not translate
};

// The base, then the states each copy adds, one copy at a time (a PC copy is a few MB).
class Merger {
public:
    explicit Merger(const Copy &base); // throws when the base is not of this kind
    Added add(const Copy &copy);       // throws when the copy is not of this kind; the merge is then unchanged
    [[nodiscard]] std::size_t added() const { return added_.size(); }
    void write(std::vector<std::byte> &db, std::vector<std::byte> &dbMeta, std::vector<std::byte> &lookup) const;

private:
    Db db_;
    std::map<std::uint64_t, std::uint64_t> lookup_;
    std::set<std::uint64_t> added_; // keys carried across, not the base's
};

} // namespace dingosdk::frostbite::shader_state
