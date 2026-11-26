// SPDX-License-Identifier: GPL-3.0-or-later
#include "shader_state.h"

#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>

namespace dingosdk::frostbite::shader_state {
namespace {
constexpr std::size_t maximum_items = 64; // per state; the game's have at most a few

template <class T> T get(std::span<const std::byte> data, std::size_t at) {
    if (at > data.size() || data.size() - at < sizeof(T)) throw std::runtime_error("truncated shader state resource");
    T value{};
    std::memcpy(&value, data.data() + at, sizeof(T));
    return value;
}
template <class T> void put(std::vector<std::byte> &out, T value) {
    const auto at = out.size();
    out.resize(at + sizeof(T));
    std::memcpy(out.data() + at, &value, sizeof(T));
}
bool ends_with(std::string_view s, std::string_view tail) {
    return s.size() >= tail.size() && s.substr(s.size() - tail.size()) == tail;
}
} // namespace

bool is_db(std::string_view n) { return ends_with(n, "_shaderstate_db"); }
bool is_lookup(std::string_view n) { return ends_with(n, "_shaderstate_streamabletexturesetlookuptable"); }

Db read_db(std::span<const std::byte> resource, std::span<const std::byte> meta) {
    Db db;
    db.payload = get<std::uint32_t>(meta, 0);
    db.relocations = get<std::uint32_t>(meta, 4);
    const std::uint64_t start = std::uint64_t{db.payload} + db.relocations;
    if (start > resource.size() || resource.size() - start != get<std::uint32_t>(meta, 8))
        throw std::runtime_error("shader state database: the meta does not match its size");
    const auto items = get<std::uint32_t>(resource, 0); // item count, the payload's first field
    const auto count = get<std::uint32_t>(resource, start);
    std::size_t at = start + 4;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto key = get<std::uint64_t>(resource, at);
        const auto n = get<std::uint32_t>(resource, at + 8);
        if (n == 0 || n > maximum_items) throw std::runtime_error("shader state database: bad item count");
        if (!db.states.empty() && key <= db.states.rbegin()->first)
            throw std::runtime_error("shader state database: states not sorted");
        Items list(n);
        for (std::uint32_t j = 0; j < n; ++j)
            if ((list[j] = get<std::uint32_t>(resource, at + 12 + 4 * j)) >= items)
                throw std::runtime_error("shader state database: item out of range");
        db.states.emplace_hint(db.states.end(), key, std::move(list));
        at += 12 + 4 * std::size_t{n};
    }
    if (at != resource.size()) throw std::runtime_error("shader state database: bytes after the states");
    db.head.assign(resource.begin(), resource.begin() + start);
    return db;
}

void write_db(const Db &db, std::vector<std::byte> &resource, std::vector<std::byte> &meta) {
    resource = db.head;
    put<std::uint32_t>(resource, static_cast<std::uint32_t>(db.states.size()));
    for (const auto &[key, list] : db.states) {
        put(resource, key);
        put<std::uint32_t>(resource, static_cast<std::uint32_t>(list.size()));
        for (const auto i : list) put(resource, i);
    }
    meta.clear();
    put(meta, db.payload);
    put(meta, db.relocations);
    put<std::uint32_t>(meta, static_cast<std::uint32_t>(resource.size() - db.head.size()));
    put<std::uint32_t>(meta, 0);
}

std::map<std::uint64_t, std::uint64_t> read_lookup(std::span<const std::byte> resource) {
    if (resource.size() % 16) throw std::runtime_error("streamable texture set lookup table: size not a record multiple");
    std::map<std::uint64_t, std::uint64_t> out;
    for (std::size_t at = 0; at < resource.size(); at += 16) {
        const auto key = get<std::uint64_t>(resource, at);
        if (!out.empty() && key <= out.rbegin()->first)
            throw std::runtime_error("streamable texture set lookup table: keys not sorted");
        out.emplace_hint(out.end(), key, get<std::uint64_t>(resource, at + 8));
    }
    return out;
}

std::vector<std::byte> write_lookup(const std::map<std::uint64_t, std::uint64_t> &lookup) {
    std::vector<std::byte> out;
    out.reserve(lookup.size() * 16);
    for (const auto &[key, value] : lookup) {
        put(out, key);
        put(out, value);
    }
    return out;
}

Merger::Merger(const Copy &base) : db_(read_db(base.db, base.dbMeta)), lookup_(read_lookup(base.lookup)) {
    if (lookup_.size() != db_.states.size()) throw std::runtime_error("shader state lookup table: not one value per state");
}

Added Merger::add(const Copy &c) {
    const auto pc = read_db(c.db, c.dbMeta);
    const auto pc_lookup = read_lookup(c.lookup);
    const auto base_has = [&](std::uint64_t key) { return db_.states.contains(key) && !added_.contains(key); };
    // What the states both platforms have teach: a PC item list or lookup value that ever stands for two PS4 ones is
    // not translated.
    std::map<Items, const Items *> items;
    std::map<std::uint64_t, std::optional<std::uint64_t>> values;
    for (const auto &[key, list] : pc.states) {
        if (!base_has(key)) continue;
        const auto &ps4 = db_.states.at(key);
        const auto [it, fresh] = items.emplace(list, &ps4);
        if (!fresh && it->second && *it->second != ps4) it->second = nullptr;
    }
    for (const auto &[key, value] : pc_lookup) {
        if (!base_has(key)) continue;
        const auto ps4 = lookup_.at(key);
        const auto [it, fresh] = values.emplace(value, ps4);
        if (!fresh && it->second && *it->second != ps4) it->second.reset();
    }
    Added e;
    for (const auto &[key, list] : pc.states) {
        if (base_has(key)) continue;
        ++e.own;
        const auto to = items.find(list);
        if (to == items.end() || !to->second) {
            ++e.untranslated[list];
            continue;
        }
        const auto v = pc_lookup.find(key);
        const auto w = v == pc_lookup.end() ? values.end() : values.find(v->second);
        if (w == values.end() || !w->second) {
            ++e.no_lookup;
            continue;
        }
        if (added_.contains(key)) {
            ++e.already;
            e.conflicts += db_.states.at(key) != *to->second || lookup_.at(key) != *w->second;
            continue;
        }
        db_.states.emplace(key, *to->second);
        lookup_.emplace(key, *w->second);
        added_.insert(key);
        ++e.added;
    }
    return e;
}

void Merger::write(std::vector<std::byte> &db, std::vector<std::byte> &dbMeta, std::vector<std::byte> &lookup) const {
    write_db(db_, db, dbMeta);
    lookup = write_lookup(lookup_);
}

} // namespace dingosdk::frostbite::shader_state
