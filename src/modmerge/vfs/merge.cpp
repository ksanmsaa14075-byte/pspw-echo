// SPDX-License-Identifier: GPL-3.0-or-later
// Reduced port of ReSkate Engine/Vfs/mod_merge*.cpp for PS4 (see merge.h). What is kept from the PC merge: the mod
// list (mods.json, highest priority first), the EBX merge of one asset's edits (ebx::merge_documents, last edit wins),
// and the patch archives declared in layout.toc inside their install chunk group (mod_merge_layout.cpp). What differs,
// from the payload rules found on the console (notes/re/mods_patch_payloads.md):
// - the patch TOC is the base TOC with the changed bundles' regions appended at its end, as pc/pkg/texture_override.py
//   wrote it (validé console); the ported write_patch_toc is not yet tested on the game;
// - bundle manifests are stored unframed, and every manifest entry carries the sha1 of the bytes stored in cas;
// - payloads go to one new archive per install chunk, at the lowest index the package folder neither holds nor
//   declares, in raw CAS blocks (the eboot has no compressor the plugin calls).
#include "modmerge/vfs/merge.h"
#include "modmerge/resource/binary_bundle.h"
#include "modmerge/resource/bundle_ref_table.h"
#include "modmerge/resource/shader_state.h"
#include "modmerge/resource/cas_codec.h"
#include "modmerge/resource/ebx_document.h"
#include "modmerge/resource/ebx_fixup_repair.h"
#include "modmerge/resource/ebx_merge.h"
#include "modmerge/resource/ebx_writer.h"
#include "modmerge/resource/texture_ps4.h"
#include "modmerge/resource/toc.h"
#include "modmerge/vfs/io.h"
#include "modmerge/vfs/levels.h"
#include "modmerge/vfs/native_db.h"
#include "modmerge/vfs/variants.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>

namespace mm::vfs {
namespace {
namespace fs = std::filesystem;
namespace ndb = dingosdk::native_db;
namespace tex = dingosdk::frostbite::texture;
using Bytes = std::vector<std::byte>;

std::string lower(std::string s) {
    for (auto &c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

std::uint32_t be32(const Bytes &b, std::size_t at) {
    if (at + 4 > b.size()) throw std::runtime_error("TOC too short");
    std::uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v = (v << 8) | static_cast<std::uint8_t>(b[at + i]);
    return v;
}

void put_be(Bytes &b, std::size_t at, std::uint64_t v, int n) {
    for (int i = n - 1; i >= 0; --i, v >>= 8) b[at + i] = static_cast<std::byte>(v & 0xFF);
}

bool has_envelope(const Bytes &b) {
    return b.size() > ndb::envelope_size && std::memcmp(b.data(), ndb::magic, sizeof ndb::magic) == 0;
}

// --- mods.json ---------------------------------------------------------------------------------------------------
// {"schema": 1, "mods": [{"name": "<folder>", "enabled": true}, ...]}, written by the launcher. Only folder names that
// stay inside the mods folder are taken.
std::vector<std::string> enabled_mods(const std::string &json) {
    std::vector<std::string> mods;
    auto p = json.find("\"mods\"");
    if (p == std::string::npos || (p = json.find('[', p)) == std::string::npos) throw std::runtime_error("mods.json has no mods list");
    const auto end = json.find(']', p);
    if (end == std::string::npos) throw std::runtime_error("mods.json: unterminated mods list");
    while ((p = json.find('{', p)) != std::string::npos && p < end) {
        const auto close = json.find('}', p);
        if (close == std::string::npos) break;
        const std::string entry = json.substr(p, close - p);
        p = close;
        auto n = entry.find("\"name\"");
        if (n == std::string::npos || (n = entry.find('"', entry.find(':', n))) == std::string::npos) continue;
        const auto q = entry.find('"', n + 1);
        if (q == std::string::npos) continue;
        const std::string name = entry.substr(n + 1, q - n - 1);
        auto e = entry.find("\"enabled\"");
        bool on = true;
        if (e != std::string::npos) {
            e = entry.find_first_not_of(" \t\r\n:", e + 9);
            on = e != std::string::npos && entry.compare(e, 4, "true") == 0;
        }
        const bool safe = !name.empty() && name[0] != '.' && name.find_first_of("/\\") == std::string::npos;
        if (!safe) mm::log("OrbiSkate: modmerge: mods.json: mod name '%.80s' refused", name.c_str());
        else if (on) mods.push_back(name);
    }
    return mods;
}

std::string read_text(const std::string &path) {
    const auto b = read_file(path);
    return {reinterpret_cast<const char *>(b.data()), b.size()};
}

// The folder holding the mod's layout.toc: the mod folder or one of its folders (a package zipped with its own top
// folder, Genetics-SmokeyBundle/SmokeyBundle/).
std::string package_dir(const std::string &mod) {
    if (fs::exists(mod + "/layout.toc")) return mod;
    std::error_code ec;
    for (const auto &e : fs::directory_iterator(mod, ec))
        if (e.is_directory(ec) && fs::exists(e.path() / "layout.toc")) return e.path().string();
    return {};
}

// --- layout.toc --------------------------------------------------------------------------------------------------
struct Layout {
    Bytes buffer;
    ndb::Node root;
    std::map<std::uint32_t, std::string> dirs;                       // install chunk -> package folder
    std::map<std::uint32_t, std::set<std::uint16_t>> declared;        // install chunk -> archives it declares
};

Layout read_layout(const std::string &path) {
    Layout layout;
    layout.buffer = read_file(path);
    if (!has_envelope(layout.buffer)) throw std::runtime_error("unrecognized envelope in " + path);
    const std::span<const unsigned char> body(reinterpret_cast<const unsigned char *>(layout.buffer.data()) + ndb::envelope_size,
                                              layout.buffer.size() - ndb::envelope_size);
    layout.root = ndb::read(body, "layout.toc", nullptr, {.unique_fields = false});
    const auto *manifest = layout.root.field("installManifest");
    const auto *chunks = manifest ? manifest->field("installChunks") : nullptr;
    if (chunks)
        for (const auto &entry : chunks->children) {
            const auto *name = entry.field("name");
            const auto *index = entry.field("persistentIndex");
            if (!name || name->type != 7 || name->text.empty() || !index || index->type != 8) continue;
            const auto v = index->payload();
            if (v.size() != 4) continue;
            layout.dirs.emplace(v[0] | (v[1] << 8) | (v[2] << 16) | (static_cast<std::uint32_t>(v[3]) << 24), name->text);
        }
    for (const char *field : {"layeredInstallChunkFiles", "unlayeredInstallChunkFiles"}) {
        const auto *node = layout.root.field(field);
        if (!node || node->type != 19) continue;
        const auto t = node->payload();
        for (std::size_t at = 0; at + 8 <= t.size(); at += 8)
            layout.declared[t[at + 2] | (t[at + 3] << 8) | (t[at + 4] << 16) | (static_cast<std::uint32_t>(t[at + 5]) << 24)]
                .insert(static_cast<std::uint16_t>(t[at] | (t[at + 1] << 8)));
    }
    return layout;
}

// mod_merge_layout.cpp declare(): a record [archive u16][install chunk u32][0 u16] inside its install chunk's group,
// in archive order. Only layeredInstallChunkFiles holds the groups of the two packages the patch writes to.
Bytes declare_archives(Layout &layout, const std::set<std::pair<std::uint32_t, std::uint16_t>> &used) {
    auto *node = layout.root.field("layeredInstallChunkFiles");
    if (!node || node->type != 19) throw std::runtime_error("layout.toc has no layeredInstallChunkFiles");
    const auto source = node->payload();
    std::vector<unsigned char> table(source.begin(), source.end());
    for (const auto &[chunk, archive] : used) {
        const unsigned char id[4]{static_cast<unsigned char>(chunk), static_cast<unsigned char>(chunk >> 8),
                                  static_cast<unsigned char>(chunk >> 16), static_cast<unsigned char>(chunk >> 24)};
        std::size_t insert_at = 0;
        bool owns = false, placed = false;
        for (std::size_t at = 0; at + 8 <= table.size(); at += 8) {
            if (std::memcmp(table.data() + at + 2, id, 4)) continue;
            owns = true;
            const auto current = static_cast<std::uint16_t>(table[at] | (table[at + 1] << 8));
            if (current == archive) throw std::runtime_error("patch archive already declared");
            if (!placed && current > archive) { insert_at = at; placed = true; }
            if (!placed) insert_at = at + 8;
        }
        if (!owns) throw std::runtime_error("install chunk " + std::to_string(chunk) + " has no layered archives");
        const unsigned char record[8]{static_cast<unsigned char>(archive), static_cast<unsigned char>(archive >> 8),
                                      id[0], id[1], id[2], id[3], 0, 0};
        table.insert(table.begin() + static_cast<std::ptrdiff_t>(insert_at), record, record + 8);
    }
    node->owned = std::move(table);
    node->bytes = {};
    const auto body = ndb::write(layout.root);
    Bytes out(layout.buffer.begin(), layout.buffer.begin() + ndb::envelope_size);
    for (auto c : body) out.push_back(static_cast<std::byte>(c));
    return out;
}

// --- cas ---------------------------------------------------------------------------------------------------------
std::string cas_path(const std::string &root, const std::string &dir, std::uint16_t archive) {
    char name[16];
    std::snprintf(name, sizeof name, "/cas_%02u.cas", static_cast<unsigned>(archive));
    return root + "/" + dir + name;
}

fb::BinaryBundle read_manifest(const Bytes &raw) {
    try {
        return fb::read_binary_bundle(raw);
    } catch (const std::exception &) {
        return fb::read_binary_bundle(fb::decode_cas(raw));
    }
}

// A package folder's cas files: the base game's (`root` = Data/Gen4b) or a mod's (`root` = <package>/Win32).
struct Store {
    std::string root;
    const Layout *layout;
    const Layout *fallback; // a mod whose layout does not name an install chunk reads the game's names
    std::string path(const fb::BundleFileInfo &f) const {
        const std::string *dir = nullptr;
        for (const Layout *l : {layout, fallback})
            if (!dir && l && l->dirs.contains(f.location.installChunk)) dir = &l->dirs.at(f.location.installChunk);
        if (!dir) throw std::runtime_error("install chunk " + std::to_string(f.location.installChunk) + " has no folder");
        return cas_path(root, *dir, f.location.archive);
    }
    Bytes read(const fb::BundleFileInfo &f) const { return read_file(path(f), f.offset, f.size); }
};

// The patch's own archive in one install chunk, written as it fills: the textures do not fit in the merge's heap.
struct Archive {
    fb::CasIdentifier id;
    std::string dir, path;
    std::uint64_t size{};
    std::string owner; // the custom map (its TOC under Gen4b) that alone uses it, so that it can be reused; empty: shared
    fb::BundleFileInfo put(std::span<const std::byte> stored) {
        if (size + stored.size() > 0xFFFFFFFFu) throw std::runtime_error("patch archive over 4 GiB");
        append_file(path, stored);
        const fb::BundleFileInfo at{id, static_cast<std::uint32_t>(size), static_cast<std::uint32_t>(stored.size())};
        size += stored.size();
        return at;
    }
    // `decoded` as raw CAS blocks, encoded 1 MiB at a time: a whole encoded copy of a big texture does not fit in the
    // heap beside it (two SmokeyBundle textures of 13 and 27 MB hit std::bad_alloc, 2026-11-22).
    static std::uint64_t cas_size(std::size_t decoded) { return decoded + (decoded / 0x10000 + 1) * 8; }
    fb::BundleFileInfo put_cas(std::span<const std::byte> decoded) {
        constexpr std::size_t piece = 16 * 0x10000;
        if (decoded.size() <= piece) return put(fb::encode_cas(decoded));
        const auto start = size;
        for (std::size_t at = 0; at < decoded.size(); at += piece) put(fb::encode_cas(decoded.subspan(at, std::min(piece, decoded.size() - at))));
        return {id, static_cast<std::uint32_t>(start), static_cast<std::uint32_t>(size - start)};
    }
    void pad() {
        const Bytes zeros(((size + 0xFFF) & ~std::uint64_t{0xFFF}) - size);
        if (!zeros.empty()) append_file(path, zeros);
        size += zeros.size();
    }
};

// --- what the mods change ----------------------------------------------------------------------------------------
struct Edit {
    std::size_t mod;          // index in priority order, 0 highest
    const Store *store;
    fb::BundleFileInfo file;
};

struct Counts {
    std::size_t bundles{}, added_bundles{}, added_ebx{}, ebx{}, resources{}, chunks{}, toc_chunks{};
};

// A resource or chunk a mod stores itself.
struct Pick {
    std::size_t mod;
    fb::BundleAsset asset;
    fb::BundleFileInfo file;
    std::size_t index;                        // in the mod's manifest
    std::shared_ptr<const Bytes> chunk_meta;  // the mod bundle's chunkMetadata, for a chunk
};

// A mod's chunk as the patch takes it, made on a worker thread (mm::parallel): read, decoded, tiled for the PS4 GPU,
// and, for a bundle's chunk, encoded with its sha1. The archive writes stay on the merge thread, in the same order.
struct Made {
    Bytes data;         // raw CAS blocks for a bundle's chunk, the decoded bytes for a TOC chunk
    fb::Sha1 sha1{};
    std::size_t size{}; // decoded
    fb::BundleAsset asset;
    bool whole{};       // read from the texture's whole TOC chunk: its chunkMetadata's firstMip becomes 0
    std::size_t repaired{};          // an EBX's type references removed (repaired(), logged by the merge thread)
    std::optional<fb::Guid> guid;    // an EBX's file guid, when only that is wanted
    bool texture{}, left{};          // a resource: a texture header, or a type the PS4 game cannot read
    // Taken as the mod stores it: the PS4 game decodes its blocks too (notes/re/mods_cas_codecs.md). `data` holds them
    // only in a live merge; a boot merge gives the patch the mod's file itself (link_of).
    bool as_is{};
    std::size_t mod{};
    fb::BundleFileInfo from{};
    std::string error;
};

// make(k, made) for k in [0, n) on several threads, a window at a time, then use(k, made) in order on this thread. A
// window holds at most 16 MiB of cost(k) (a bigger item alone), 64 items of a non-zero cost: all of it is in memory at
// once, and each item takes about three times its size while it is made (read, decoded, tiled).
// ponytail: a window waits for its slowest item; a queue of results if the cores idle on big textures.
std::uint64_t g_make_us = 0, g_use_us = 0; // in_order's time making (the window's wall time) and using, merge thread
template <class Cost, class Make, class Use> void in_order(std::size_t n, Cost cost, Make make, Use use) {
    constexpr std::uint64_t budget = 16u << 20;
    constexpr std::size_t most = 64;
    for (std::size_t k0 = 0; k0 < n;) {
        std::size_t k1 = k0, busy = 0;
        for (std::uint64_t sum = 0; k1 < n && busy < most;) {
            const std::uint64_t c = cost(k1);
            if (k1 > k0 && sum + c > budget) break;
            sum += c, busy += c != 0, ++k1;
        }
        std::vector<Made> made(k1 - k0);
        const auto t0 = mm::micros();
        if (busy) mm::parallel(made.size(), [&](std::size_t i) { make(k0 + i, made[i]); });
        const auto t1 = mm::micros();
        for (std::size_t i = 0; i < made.size(); ++i) use(k0 + i, made[i]);
        g_make_us += t1 - t0, g_use_us += mm::micros() - t1;
        k0 = k1;
    }
}
// What a window counts for a file: its stored size twice, about what Oodle gives back of a texture.
std::uint64_t chunk_cost(const fb::BundleFileInfo &f) { return 2ull * f.size + 1; }

// MeshSet: its vertex and index streams read alike on PC and PS4 (notes/re/mods_pc_ps4_compat.md), taken as it is.
constexpr std::uint32_t meshSetType = 0x49B156D4;
constexpr std::uint32_t atlasTextureType = 0x957C32B1; // see the texture pass in take()
// Emote mods (notes/emotes_plan.md): animation clips (EClipse, 0x4088BF7E) and music snapshots (0xAA8C66B5). Left out,
// the clip EBX keep a raw resource id, as Mirage's image sets did. The PS4 game's 319 vanilla clips and its snapshot
// are byte-identical to the PC game's (host compare, 2026-12-10). Taken as they are (confidence: probable).
constexpr std::uint32_t eclipseType = 0x4088BF7E, musicSnapshotType = 0xAA8C66B5;
// Lua script (ReSkate luaScriptResourceType): Lua source text, the same on PC and PS4. Cosmetic mods ship the
// game's SkaterLoader.lua with ReSkate's material targets, which their costume parts need to draw.
constexpr std::uint32_t luaScriptType = 0xEC383B87;
// Sound wave ("SBle" sound bank header, the songs of a music mod): its streams are EA multistream Opus (codec 0xE),
// which the PS4 eboot decodes too (NarDecoder_MultiStreamOpus string). Left out, the game crashed in BAM on the
// music mod's missing resources (2026-11-23). Taken as it is (notes/re/mods_music.md, confidence: to check).
constexpr std::uint32_t soundWaveType = 0xB2C465F6;
// A map's own resources: left out, the EBX that names one keeps its raw resource id where the game expects a pointer,
// and the game faults on it (Mirage, 2026-11-24: the loading screen's image set, notes/re/mods_custom_map_load.md).
// - image set (0x93AFACC3): 4 zero bytes, byte-identical between PC and the PS4 game's 55 shared ones;
// - physics (0x41759364): the PS4 eboot reads the PC header and 72-byte part table (notes/re/mods_custom_map_load.md);
// - Enlighten (0x70C5CB3E) and shader block depot (0x73312045): PS4 form not compared yet, taken as they are
//   (confidence: to check).
// Shader bytecode (shaders/bytecode/<guid>): PC and PS4 bytecode differ and so do their guids. A map's PC bundles list
// the PC bytecode of the game's VFX emitter graphs, which the PS4 game has not, while the emitter graphs come from the
// PS4 game and name PS4 bytecode the map's bundles did not list: the game found no bytecode for an emitter shader and
// faulted (bedroom and Mirage, 2026-11-24, notes/re/mods_custom_map_shaders.md).
constexpr std::uint32_t shaderBytecodeType = 0x0E2B02F7, emitterGraphType = 0x78791C75;
// ANT definition partition (EBX "_af/<its guid's first 18 characters>/_def"): its guid changes with each cook, so the
// PC game's (0.32.2) and the PS4 game's (1.29) share no name, while the other "_af/" partitions keep theirs. A map's
// PC level-root bundle lists 1928 PC ones, none on PS4; the PS4 "_af/" partitions it takes by name then point to PS4
// definitions it did not list, and the skater's animation graph read a NULL at spawn (IDA 0xB43522, bedroom,
// 2026-11-25, notes/re/mods_custom_map_ant.md). The PS4 game has 1967, in its level root's bundles.
bool ant_definition(const std::string &name) {
    const auto n = lower(name);
    return n.starts_with("_af/") && n.ends_with("/_def");
}
constexpr std::uint32_t imageSetType = 0x93AFACC3, physicsType = 0x41759364, enlightenType = 0x70C5CB3E,
                        shaderBlockDepotType = 0x73312045;
// A shader block depot's name ends with "shaderblockdepot_<n>", <n> different on PC and PS4 for the same depot
// (bam_levelroot_win32_shaderstate/shaderblockdepot_6748045137296043854 on PC, ..._gen4b_.../_2935358401590985547 on
// PS4): what comes before <n>, lower case. A map's PC bundles list the game's PC depots, none on PS4, while the PS4
// shader state asset ids they take by name point to the PS4 depots: in the bedroom the skater drew untextured
// (2026-11-25, notes/re/mods_custom_map_render.md).
std::string depot_prefix(const std::string &name) {
    auto n = lower(name);
    if (const auto d = n.rfind("shaderblockdepot_"); d != std::string::npos) n.resize(d + 17);
    return n;
}
// A resource the game index records with its name.
bool named_resource(std::uint32_t type) { return type == shaderBytecodeType || type == shaderBlockDepotType; }
bool taken_as_is(std::uint32_t type) {
    switch (type) {
    case meshSetType: case luaScriptType: case soundWaveType: case imageSetType: case physicsType: case enlightenType:
    case shaderBlockDepotType: case eclipseType: case musicSnapshotType: return true;
    default: return false;
    }
}

// Asset k of kind `kind` in a region: the manifest comes first unless it is inline, then ebx, resources, chunks.
std::size_t first_file(const fb::BundleRegion &r) { return r.inlineManifest.empty() ? 1 : 0; }

fb::BinaryBundle region_manifest(const fb::BundleRegion &region, const Store &store) {
    if (!region.inlineManifest.empty()) return fb::read_binary_bundle(region.inlineManifest);
    if (region.files.empty()) throw std::runtime_error("bundle region has no files");
    return read_manifest(store.read(region.files[0]));
}

void check_files(const fb::BundleRegion &r, const fb::BinaryBundle &m) {
    if (r.files.size() != first_file(r) + m.ebx.size() + m.resources.size() + m.chunks.size())
        throw std::runtime_error("bundle region does not match its manifest");
}

// A mod's EBX without the type references it lists on a slot another fixup writes: the game reads that slot as a type
// index after its import is resolved and crashes (a SmokeyBundle costume preset, 2026-11-22, in the EBX load at
// IDA 0x77e22c3). ReSkate repairs every mod EBX the same way (Engine/Vfs/mod_merge_files.cpp, repair_ebx_payload).
Bytes repaired(Bytes ebx, const std::string &name) {
    auto r = fb::ebx::repair_type_fixups(ebx);
    if (!r) return ebx;
    mm::log("OrbiSkate: modmerge: %s: %zu type references on another fixup's slot removed", name.c_str(), r->removed);
    return std::move(r->bytes);
}

extern "C" bool mm_heap_stats(unsigned long long out[4]);

struct Last {
    std::uint64_t t, make, use;
    mm::IoTimes io;
} g_last{}; // at the previous log_heap, or the merge's start
// The merge heap in use at a phase, and its peak so far: where a merge that runs out of memory spends it.
void log_heap(const char *phase, const std::map<std::string, Bytes> &tocs) {
    unsigned long long h[4] = {};
    std::size_t toc = 0;
    for (const auto &[rel, b] : tocs) toc += b.size();
    if (mm_heap_stats(h)) mm::log("OrbiSkate: modmerge: heap %s: %llu KiB in use (peak %llu), %zu TOCs of %zu KiB", phase, h[3] >> 10,
            h[2] >> 10, tocs.size(), toc >> 10);
    // Where the time since the last phase went: which of the reads, the making, the writes is slow.
    const auto t = mm::micros();
    const auto io = mm::io_times();
    const auto s = [](std::uint64_t us) { return static_cast<double>(us) / 1e6; };
    mm::log("OrbiSkate: modmerge: times %s: %.1f s; made %.1f s, used %.1f s; read %llu MiB in %.1f s, wrote %llu MiB in "
            "%.1f s (summed over threads)", phase, s(t - g_last.t), s(g_make_us - g_last.make), s(g_use_us - g_last.use),
            (unsigned long long)((io.read_bytes - g_last.io.read_bytes) >> 20), s(io.read_us - g_last.io.read_us),
            (unsigned long long)((io.write_bytes - g_last.io.write_bytes) >> 20), s(io.write_us - g_last.io.write_us));
    g_last = {t, g_make_us, g_use_us, io};
}

std::string ps4_bundle(const std::string &name) {
    auto n = lower(name);
    if (n.rfind("win32/", 0) == 0) n.replace(0, 5, "gen4b");
    return n;
}

// The PS4 name of a PC platform-named file (terrain.streamingtree_win32, meshvariationdb_win32, ..._win32_metricsasset):
// the same name with `gen4b` (notes/re/mods_custom_map_terrain.md). A name without `win32` stays as it is.
std::string gen4b_name(std::string name) {
    if (const auto w = lower(name).rfind("win32"); w != std::string::npos) name.replace(w, 5, "gen4b");
    return name;
}

// Appends `region` to the TOC and points bundle `index` at it (pc/pkg/texture_override.py, validé console).
void set_region(Bytes &toc, std::size_t index, const Bytes &region) {
    const std::size_t env = ndb::envelope_size;
    const std::size_t entry = env + be32(toc, env + 4) + 16 * index;
    if (index >= be32(toc, env + 8) || entry + 16 > toc.size()) throw std::runtime_error("bundle entry out of the TOC");
    if (region.size() > 0x3FFFFFFF) throw std::runtime_error("bundle region too large");
    while ((toc.size() - env) % 4) toc.push_back(std::byte{0});
    const std::uint64_t at = toc.size() - env;
    toc.insert(toc.end(), region.begin(), region.end());
    put_be(toc, entry + 4, (be32(toc, entry + 4) & 0xC0000000u) | region.size(), 4);
    put_be(toc, entry + 8, at, 8);
}

// Values of `doc` that name what the PS4 game lacks: a file a mod adds (by its guid) or a superbundle left out (by
// name). An entry or instance a mod adds that holds one would point the game at nothing.
// ponytail: the files inside a left-out superbundle are not read, so their guids are not looked for (a new level can
// hold thousands); the superbundle's name is.
std::size_t missing_refs(const fb::ebx::Document &doc, const std::set<fb::Guid> &files, const std::set<std::string> &superbundles) {
    std::size_t n = 0;
    std::function<void(const fb::ebx::Value &)> visit = [&](const fb::ebx::Value &v) {
        if (const auto *g = std::get_if<fb::Guid>(&v.data)) n += files.contains(*g);
        else if (const auto *s = std::get_if<std::string>(&v.data)) n += superbundles.contains(lower(*s));
        else if (const auto *o = std::get_if<std::shared_ptr<fb::ebx::Object>>(&v.data)) {
            if (*o)
                for (const auto &f : (*o)->fields) visit(f.value);
        } else if (const auto *a = std::get_if<fb::ebx::Value::Array>(&v.data))
            for (const auto &e : *a) visit(e);
    };
    for (const auto &i : doc.instances)
        if (i.object)
            for (const auto &f : i.object->fields) visit(f.value);
    return n;
}

void make_dirs(const std::string &path) {
    std::error_code ec;
    fs::create_directories(path, ec);
    if (ec) throw std::runtime_error("cannot create " + path + ": " + ec.message());
}

// A node read from a buffer, made to hold its own bytes: it outlives the buffer.
void own(ndb::Node &n) {
    if (n.owned.empty() && !n.bytes.empty()) n.owned.assign(n.bytes.begin(), n.bytes.end());
    n.bytes = {};
    for (auto &c : n.children) own(c);
}

const ndb::Node *superbundle_row(const ndb::Node &layout, const std::string &name) {
    const auto *list = layout.field("superBundles");
    if (list)
        for (const auto &row : list->children)
            if (const auto *n = row.field("name"); n && n->type == 7 && lower(n->text) == lower(name)) return &row;
    return nullptr;
}

// mod_merge_layout.cpp merge_layout: `name` in superBundles, in name order (the engine searches it that way), and in
// the superbundles of install chunk `chunk`, which tell the engine where its bundles' data lives.
void add_superbundle(ndb::Node &layout, const std::string &name, const std::string &chunk) {
    auto *list = layout.field("superBundles");
    if (!list || list->type != 1) throw std::runtime_error("layout.toc has no superBundles list");
    const auto key = lower(name);
    if (!superbundle_row(layout, name)) {
        auto at = list->children.begin();
        for (; at != list->children.end(); ++at)
            if (const auto *n = at->field("name"); n && n->type == 7 && lower(n->text) > key) break;
        list->children.insert(at, ndb::make_named_record("name", name));
    }
    auto *manifest = layout.field("installManifest");
    auto *chunks = manifest ? manifest->field("installChunks") : nullptr;
    ndb::Node *held = nullptr, *fallback = nullptr; // an install chunk the PS4 game has not: its own levels' one
    if (chunks)
        for (auto &c : chunks->children)
            if (const auto *n = c.field("name")) {
                if (n->text == chunk) held = c.field("superbundles");
                if (n->text == "configurations/layout/defaultinstallpackage") fallback = c.field("superbundles");
            }
    if (!held) held = fallback;
    if (!held) throw std::runtime_error("layout.toc has no install chunk " + chunk + " with superbundles");
    auto at = held->children.begin();
    for (; at != held->children.end(); ++at) {
        if (at->type != 7) continue;
        if (lower(at->text) == key) return;
        if (lower(at->text) > key) break;
    }
    ndb::Node entry;
    entry.type = 7;
    entry.text = name;
    entry.owned.assign(name.begin(), name.end()); // a string node is written from its payload, terminator included
    entry.owned.push_back(0);
    held->children.insert(at, std::move(entry));
}

// The install chunk a mod's layout.toc puts its superbundle `rel` (no .toc) in, by name.
std::string install_chunk_of(const ndb::Node &layout, const std::string &rel) {
    const auto *manifest = layout.field("installManifest");
    const auto *chunks = manifest ? manifest->field("installChunks") : nullptr;
    const auto key = "/" + lower(rel);
    if (chunks)
        for (const auto &c : chunks->children) {
            const auto *n = c.field("name");
            const auto *held = c.field("superbundles");
            if (!n || !held) continue;
            for (const auto &e : held->children) {
                const auto t = lower(e.text);
                if (e.type == 7 && t.size() > key.size() && t.compare(t.size() - key.size(), key.size(), key) == 0 &&
                    t.find('/') == t.size() - key.size())
                    return n->text;
            }
        }
    return "configurations/layout/defaultinstallpackage"; // where the PS4 game keeps its own levels
}


// The PS4 game's copy of an asset a custom map lists without storing it.
struct BaseFile {
    fb::BundleAsset asset; // without its name: the mod's manifest has it
    fb::BundleFileInfo file;
    fb::Guid chunk;        // a texture's PS4 chunk
    bool texture{};
};
struct BaseChunk {
    fb::BundleAsset asset;
    fb::BundleFileInfo file;
    ndb::Node entry;       // its chunkMetadata entry
};
// What a custom map takes of the PS4 game.
struct GameAssets {
    std::map<std::size_t, BaseFile> ebx, res; // by the hash of the lower-case name
    std::map<fb::Guid, BaseChunk> chunks;
    std::map<fb::Guid, fb::TocChunk> toc;
    std::set<fb::Guid> tex_chunks; // the chunks of the PS4 textures taken
    std::set<fb::Guid> mesh_chunks; // the geometry chunks of the PS4 meshes a map places (see mesh_lod_chunks)
    std::map<std::size_t, std::vector<fb::Guid>> res_mesh_chunks; // a placed mesh's geometry chunks, by its name key
    std::vector<BaseFile> bytecode; // every shader bytecode of the PS4 game, with its name
    std::vector<BaseFile> ant_defs; // every ANT definition partition of the PS4 game, with its name
    std::map<std::string, BaseFile> depots; // every shader block depot of the PS4 game, by depot_prefix of its name
    ndb::Node meta_root;           // a PS4 chunkMetadata with no entries, for a bundle the mod gave none
    std::size_t unread{};          // PS4 TOCs or bundles the index could not read
};

const ndb::Options big_meta{.unique_fields = false, .max_entries = 1u << 20};

// The game index: every asset of every superbundle the PS4 game lists, read once into <mods>/gameindex.bin and read
// back for each custom map. Reading the game's TOCs and bundle manifests again for each map took minutes per map (775 s
// for 4 maps), and holding what 4 maps take of the game at once ran the merge heap out (2026-11-22). Records in the
// order of the game's superbundles, as the scan met them: the first copy of an asset is the one taken. The game's files
// do not change, so the index stays until layout.toc, the name hash or the record format does. A texture's PS4 chunk is
// in its header: read only for the textures a map takes, then kept in <mods>/gameindex.tex.
namespace gix {
constexpr std::uint32_t magic = 0x5849474F; // "OGIX"
constexpr std::uint32_t format = 4; // bump when a record changes (2: bytecode names, 3: ANT definitions, 4: depot names)
enum Tag : std::uint8_t { ebx = 1, res, chunk, toc, meta, end, ant_def }; // ant_def: an EBX record, its name after it
constexpr std::size_t headerSize = 4 + 4 + 8 + 20, endSize = 1 + 4 + 4, texRecord = 8 + 1 + 16;

struct Writer {
    std::string path;
    Bytes buf;
    std::uint64_t written = 0;
    std::uint64_t at() const { return written + buf.size(); }
    template <class T> void put(T v) {
        static_assert(std::is_unsigned_v<T>);
        for (std::size_t i = 0; i < sizeof v; ++i) buf.push_back(static_cast<std::byte>(static_cast<std::uint64_t>(v) >> (8 * i)));
    }
    void raw(const void *p, std::size_t n) {
        const auto *b = static_cast<const std::byte *>(p);
        buf.insert(buf.end(), b, b + n);
    }
    void flush(bool force = false) {
        if (buf.empty() || (!force && buf.size() < (1u << 20))) return;
        append_file(path, buf);
        written += buf.size();
        buf.clear();
    }
    void file(const fb::BundleFileInfo &f) {
        put<std::uint8_t>(f.location.patch), put(f.location.installChunk), put(f.location.archive), put(f.offset), put(f.size);
    }
    void asset(const fb::BundleAsset &a) {
        put(static_cast<std::uint8_t>(a.kind));
        raw(a.sha1.bytes.data(), a.sha1.bytes.size()), raw(a.guid.bytes.data(), a.guid.bytes.size());
        put(a.resourceId), put(a.resourceType), put(a.originalSize), put(a.logicalOffset), put(a.logicalSize);
        put(static_cast<std::uint32_t>(a.resourceMeta.size())), raw(a.resourceMeta.data(), a.resourceMeta.size());
    }
};

struct Reader {
    std::string path;
    std::uint64_t size{}, pos{}; // the file's size; the file offset of buf[0]
    Bytes buf;
    std::size_t at{};
    void need(std::size_t n) {
        if (at + n <= buf.size()) return;
        if (pos + at + n > size) throw std::runtime_error("the game index is truncated");
        pos += at;
        buf.erase(buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(at));
        at = 0;
        const auto more = std::min<std::uint64_t>(size - pos - buf.size(), std::max<std::size_t>(n, 1u << 20));
        const auto b = read_file(path, pos + buf.size(), more);
        buf.insert(buf.end(), b.begin(), b.end());
        if (buf.size() < n) throw std::runtime_error("the game index is truncated");
    }
    template <class T> T get() {
        need(sizeof(T));
        std::uint64_t v = 0;
        for (std::size_t i = 0; i < sizeof(T); ++i) v |= std::to_integer<std::uint64_t>(buf[at + i]) << (8 * i);
        at += sizeof(T);
        return static_cast<T>(v);
    }
    void raw(void *p, std::size_t n) {
        need(n);
        std::memcpy(p, buf.data() + at, n);
        at += n;
    }
    void skip(std::size_t n) {
        if (at + n <= buf.size()) return void(at += n);
        pos += at + n, buf.clear(), at = 0;
        if (pos > size) throw std::runtime_error("the game index is truncated");
    }
    std::uint64_t offset() const { return pos + at; }
    fb::BundleFileInfo file() {
        fb::BundleFileInfo f;
        f.location.patch = get<std::uint8_t>() != 0;
        f.location.installChunk = get<std::uint32_t>(), f.location.archive = get<std::uint16_t>();
        f.offset = get<std::uint32_t>(), f.size = get<std::uint32_t>();
        return f;
    }
    fb::BundleAsset asset() {
        fb::BundleAsset a;
        a.kind = static_cast<fb::AssetKind>(get<std::uint8_t>());
        raw(a.sha1.bytes.data(), a.sha1.bytes.size()), raw(a.guid.bytes.data(), a.guid.bytes.size());
        a.resourceId = get<std::uint64_t>(), a.resourceType = get<std::uint32_t>(), a.originalSize = get<std::uint64_t>();
        a.logicalOffset = get<std::uint32_t>(), a.logicalSize = get<std::uint32_t>();
        a.resourceMeta.resize(get<std::uint32_t>());
        raw(a.resourceMeta.data(), a.resourceMeta.size());
        return a;
    }
};

std::size_t name_key(const std::string &name) { return std::hash<std::string>{}(lower(name)); }

// What an index must say to be this game's: its layout.toc, and a name hash that reads the same.
Bytes header(const Bytes &layout) {
    Writer w;
    w.put(magic), w.put(format), w.put(static_cast<std::uint64_t>(name_key("OrbiSkate game index")));
    const auto d = sha1(layout);
    w.raw(d.bytes.data(), d.bytes.size());
    return w.buf;
}

std::uint64_t file_size(const std::string &path) {
    std::error_code ec;
    const auto n = fs::file_size(path, ec);
    return ec ? 0 : n;
}

bool usable(const std::string &path, const Bytes &head) {
    const auto n = file_size(path);
    if (n < head.size() + endSize) return false;
    try {
        if (read_file(path, 0, head.size()) != head) return false;
        Reader r{path, n, {}};
        r.pos = n - endSize;
        return r.get<std::uint8_t>() == end && (r.get<std::uint32_t>(), r.get<std::uint32_t>() == magic);
    } catch (const std::exception &) {
        return false;
    }
}

// Every superbundle the game lists, its bundles' assets and its TOC's chunks.
void build(const std::string &path, const Bytes &head, const ndb::Node &layout, const std::string &data, const Store &base) {
    write_file(path, head);
    Writer w{path};
    w.written = head.size();
    std::uint32_t unread = 0;
    std::size_t tocs = 0, assets = 0;
    if (const auto *rows = layout.field("superBundles"))
        for (const auto &row : rows->children) {
            const auto *n = row.field("name");
            if (!n || n->type != 7) continue;
            fb::TocDocument doc;
            try {
                doc = fb::read_toc(read_file(data + "/" + n->text + ".toc"));
            } catch (const std::exception &) {
                ++unread;
                continue;
            }
            ++tocs;
            for (const auto &b : doc.bundles) {
                fb::BundleRegion region;
                fb::BinaryBundle manifest;
                try {
                    region = fb::read_bundle_region(b.region);
                    manifest = region_manifest(region, base);
                    check_files(region, manifest);
                } catch (const std::exception &) {
                    ++unread;
                    continue;
                }
                const auto at = first_file(region);
                const auto ne = manifest.ebx.size(), nr = manifest.resources.size(), nc = manifest.chunks.size();
                for (std::size_t k = 0; k < ne; ++k) {
                    const auto &n = manifest.ebx[k].name;
                    const bool def = ant_definition(n);
                    w.put<std::uint8_t>(def ? ant_def : ebx), w.put(static_cast<std::uint64_t>(name_key(n)));
                    w.asset(manifest.ebx[k]), w.file(region.files[at + k]);
                    if (def) w.put(static_cast<std::uint32_t>(n.size())), w.raw(n.data(), n.size());
                }
                for (std::size_t k = 0; k < nr; ++k) {
                    w.put<std::uint8_t>(res), w.put(static_cast<std::uint64_t>(name_key(manifest.resources[k].name)));
                    w.asset(manifest.resources[k]), w.file(region.files[at + ne + k]);
                    if (const auto &n = manifest.resources[k].name; named_resource(manifest.resources[k].resourceType))
                        w.put(static_cast<std::uint32_t>(n.size())), w.raw(n.data(), n.size());
                }
                if (nc) {
                    const auto &raw = manifest.chunkMetadata;
                    w.put<std::uint8_t>(meta), w.put(static_cast<std::uint32_t>(raw.size()));
                    const auto meta_at = w.at();
                    w.raw(raw.data(), raw.size());
                    for (std::size_t k = 0; k < nc; ++k) {
                        w.put<std::uint8_t>(chunk), w.asset(manifest.chunks[k]), w.file(region.files[at + ne + nr + k]);
                        w.put(static_cast<std::uint64_t>(meta_at)), w.put(static_cast<std::uint32_t>(raw.size()));
                        w.put(static_cast<std::uint32_t>(k)), w.put(static_cast<std::uint32_t>(nc));
                    }
                }
                assets += ne + nr + nc;
                w.flush();
            }
            for (const auto &c : doc.chunks) {
                if (c.removed) continue;
                w.put<std::uint8_t>(toc), w.raw(c.guid.bytes.data(), c.guid.bytes.size());
                w.file({c.location, c.offset, c.size});
            }
            w.flush();
        }
    w.put<std::uint8_t>(end), w.put(unread), w.put(magic);
    w.flush(true);
    mm::log("OrbiSkate: modmerge: game index: %zu superbundles, %zu bundle assets, %u TOCs or bundles unreadable, %llu KiB",
            tocs, assets, unread, static_cast<unsigned long long>(w.written / 1024));
}

// The index of this game at <mods>/gameindex.bin, built when missing or another game's.
std::string ready(const std::string &mods, const std::string &data, const ndb::Node &layout, const Store &base) {
    const auto path = mods + "/gameindex.bin";
    const auto head = header(read_file(data + "/layout.toc"));
    if (usable(path, head)) return path;
    mm::progress("the game index");
    const auto t0 = std::chrono::steady_clock::now();
    remove_tree(mods + "/gameindex.tex"); // its textures' places were the old game's
    build(path, head, layout, data, base);
    if (!usable(path, head)) throw std::runtime_error("the game index just written does not read back");
    mm::log("OrbiSkate: modmerge: game index built in %.1f s",
            std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    return path;
}

// What a map lists of the game's: its EBX and resources by name, its chunks by guid.
// A MeshSet resource names its geometry chunk once per level of detail (ReSkate Engine/Resource/mesh_set.h: a LOD
// pointer table at offset 48 whose pointers count from byte 16, each LOD's geometry chunk GUID at +116). PC and PS4
// read alike (meshSetType above). Reads only the GUIDs; the geometry stays in the chunk. Any layout it does not know
// is caught by the caller, and the GUIDs it returns matter only where they match a real PS4 chunk, so a stray read is
// harmless.
std::vector<fb::Guid> mesh_lod_chunks(std::span<const std::byte> r) {
    std::vector<fb::Guid> out;
    if (r.size() < 182) return out;
    std::uint16_t lods = 0;
    std::memcpy(&lods, r.data() + 180, 2);
    for (std::uint16_t i = 0; i < lods && i < 64; ++i) {
        const std::size_t ptr_at = 48 + static_cast<std::size_t>(i) * 8;
        if (ptr_at + 8 > r.size()) break;
        std::uint64_t ptr = 0;
        std::memcpy(&ptr, r.data() + ptr_at, 8);
        const std::size_t at = static_cast<std::size_t>(ptr) + 16 + 116;
        if (!ptr || at + 16 > r.size()) continue;
        fb::Guid g;
        std::memcpy(g.bytes.data(), r.data() + at, 16);
        if (g != fb::Guid{}) out.push_back(g);
    }
    return out;
}

GameAssets take(const std::string &path, const std::string &mods, const Store &base, const std::set<std::size_t> &want_ebx,
                const std::set<std::size_t> &want_res, const std::set<fb::Guid> &want_chunks) {
    GameAssets g;
    const auto size = file_size(path);
    // EBX and resources.
    {
        std::set<std::size_t> bytecode_names, ant_def_keys;
        Reader r{path, size, {}};
        r.skip(headerSize);
        for (bool done = false; !done;) {
            const auto tag = r.get<std::uint8_t>();
            switch (tag) {
            case ebx:
            case ant_def:
            case res: {
                const bool is_ebx = tag != res;
                const auto key = static_cast<std::size_t>(r.get<std::uint64_t>());
                auto asset = r.asset();
                const auto file = r.file();
                if (tag == ant_def) { // its name follows
                    std::string name(r.get<std::uint32_t>(), '\0');
                    r.raw(name.data(), name.size());
                    if (ant_def_keys.insert(key).second) {
                        auto copy = asset;
                        copy.name = std::move(name);
                        g.ant_defs.push_back({std::move(copy), file, {}, false});
                    }
                }
                if (!is_ebx && named_resource(asset.resourceType)) { // its name follows
                    std::string name(r.get<std::uint32_t>(), '\0');
                    r.raw(name.data(), name.size());
                    asset.name = name; // keep it on the base resource (lookups and the lighting-mesh diagnostic need it)
                    if (asset.resourceType == shaderBlockDepotType) {
                        auto copy = asset;
                        const auto prefix = depot_prefix(name);
                        copy.name = std::move(name);
                        g.depots.try_emplace(prefix, BaseFile{std::move(copy), file, {}, false});
                    } else if (!bytecode_names.contains(key)) {
                        bytecode_names.emplace(key);
                        auto copy = asset;
                        copy.name = std::move(name);
                        g.bytecode.push_back({std::move(copy), file, {}, false});
                    }
                }
                auto &to = is_ebx ? g.ebx : g.res;
                if ((is_ebx ? want_ebx : want_res).contains(key) && !to.contains(key)) to.emplace(key, BaseFile{std::move(asset), file, {}, false});
                break;
            }
            case chunk: (void)r.asset(), (void)r.file(), r.skip(8 + 4 + 4 + 4); break;
            case toc: r.skip(16), (void)r.file(); break;
            case meta: r.skip(r.get<std::uint32_t>()); break;
            case end: g.unread = r.get<std::uint32_t>(), done = true; break;
            default: throw std::runtime_error("the game index has an unknown record");
            }
        }
    }
    // The textures' chunks, from gameindex.tex or their headers.
    const auto tex_path = mods + "/gameindex.tex";
    std::map<std::size_t, std::pair<bool, fb::Guid>> known;
    if (const auto n = file_size(tex_path) / texRecord * texRecord) {
        Reader r{tex_path, n, {}};
        while (r.offset() < n) {
            const auto key = static_cast<std::size_t>(r.get<std::uint64_t>());
            const bool ok = r.get<std::uint8_t>() != 0;
            fb::Guid c;
            r.raw(c.bytes.data(), c.bytes.size());
            known.emplace(key, std::pair{ok, c});
        }
    }
    Writer fresh{tex_path};
    for (auto it = g.res.begin(); it != g.res.end();) {
        auto &f = it->second;
        if (f.asset.resourceType != tex::resourceType) {
            ++it;
            continue;
        }
        auto k = known.find(it->first);
        if (k == known.end()) {
            std::pair<bool, fb::Guid> v{false, {}};
            try {
                const auto h = fb::decode_cas(base.read(f.file));
                if (h.size() >= 0x38) v.first = true, std::memcpy(v.second.bytes.data(), h.data() + 0x28, 16);
            } catch (const std::exception &) {
            }
            fresh.put(static_cast<std::uint64_t>(it->first)), fresh.put<std::uint8_t>(v.first);
            fresh.raw(v.second.bytes.data(), v.second.bytes.size());
            k = known.emplace(it->first, v).first;
        }
        if (!k->second.first) { // without its chunk the texture would draw nothing
            it = g.res.erase(it);
            continue;
        }
        f.chunk = k->second.second, f.texture = true;
        g.tex_chunks.insert(f.chunk);
        ++it;
    }
    fresh.flush(true);
    // Atlas texture (0x957C32B1, one in Skate3Improved's g.res, nameless): its PS4 chunk GUID at +0x10, which the
    // chunk pass dropped, so chunk_guid_guard missed 614dd771 (the skater's yellow block). Found by the dropped-chunk
    // owner scan (orbiskate.log 2026-12-10: 'miss #1 res '' type 957C32B1 size 92 guid at +0x10'). Kept as a texture's.
    for (const auto &[key, f] : g.res) {
        if (f.asset.resourceType != atlasTextureType) continue;
        try {
            const auto h = fb::decode_cas(base.read(f.file));
            fb::Guid c;
            if (h.size() < 0x20) continue;
            std::memcpy(c.bytes.data(), h.data() + 0x10, 16);
            g.tex_chunks.insert(c);
        } catch (const std::exception &) {
        }
    }
    // The base meshes' geometry chunks. A placed base MeshSet names its own PS4 geometry chunk, but a map lists only
    // the PC chunk GUIDs, so the PS4 one is never in want_chunks and would be dropped, leaving the mesh unregistered
    // and its render lookup NULL (the Skate3Improved crash, notes/re/render_resource_lookup.md). Read each mesh's chunk
    // GUIDs once into gameindex.mesh, keyed by the resource; the chunk pass below then keeps those chunks too.
    const auto mesh_path = mods + "/gameindex.mesh";
    std::map<std::size_t, std::vector<fb::Guid>> mesh_known;
    try {
        if (const auto n = file_size(mesh_path)) {
            Reader r{mesh_path, n, {}};
            while (r.offset() < n) {
                const auto key = static_cast<std::size_t>(r.get<std::uint64_t>());
                std::vector<fb::Guid> gs(r.get<std::uint8_t>());
                for (auto &c : gs) r.raw(c.bytes.data(), c.bytes.size());
                mesh_known.emplace(key, std::move(gs));
            }
        }
    } catch (const std::exception &) { // a truncated tail: keep what was read, decode the rest afresh
    }
    Writer fresh_mesh{mesh_path};
    for (auto &[key, f] : g.res) {
        if (f.asset.resourceType != meshSetType) continue;
        auto k = mesh_known.find(key);
        if (k == mesh_known.end()) {
            std::vector<fb::Guid> gs;
            try {
                gs = mesh_lod_chunks(fb::decode_cas(base.read(f.file)));
            } catch (const std::exception &) {
            }
            if (gs.size() > 255) gs.resize(255);
            fresh_mesh.put(static_cast<std::uint64_t>(key)), fresh_mesh.put<std::uint8_t>(static_cast<std::uint8_t>(gs.size()));
            for (const auto &c : gs) fresh_mesh.raw(c.bytes.data(), c.bytes.size());
            k = mesh_known.emplace(key, std::move(gs)).first;
        }
        if (k->second.empty()) continue;
        for (const auto &c : k->second) g.mesh_chunks.insert(c);
        g.res_mesh_chunks.emplace(key, k->second);
    }
    fresh_mesh.flush(true);
    // Diagnostic (Skate3Improved: a 'world/lighting/.../_bplit_mesh' lookup faults; it is carried but its chunk is not).
    // ponytail: remove once the lighting-mesh type is known. Two logs:
    //   (a) a resourceType histogram of g.res — tells what types are carried even when a type has no name in the index;
    //   (b) up to 8 'world/lighting/.../_mesh' resources with their type and what the MeshSet reader makes of them —
    //       to tell a MeshSet out of scope from a non-MeshSet type whose chunk needs its own extraction.
    {
        std::map<std::uint32_t, std::size_t> hist;
        for (const auto &[key, f] : g.res) ++hist[f.asset.resourceType];
        for (const auto &[type, n] : hist) mm::log("OrbiSkate: modmerge: g.res type %08X: %zu", type, n);
    }
    // Probe the render-lookup misses (Skate3Improved, crash4.log): are these base meshes carried in g.res at all, and does
    // mesh_lod_chunks find their geometry chunk? MeshSet resources carry no name in g.res, so the old 'world/lighting/' name
    // filter never matched; g.res keys are std::hash<std::string>(lower(name)) (want_res, build()), so match by key instead.
    // A 'not carried' line means the mesh comes from an untouched base bundle (CitySystems), not the merge; a non-empty
    // mesh_lod_chunks with a chunk that a later 'not on PS4: chunk' line names means the geometry itself is gone.
    // ponytail: remove once the misses are explained.
    static const char *const miss_probe[] = {
        "world/vehicles/veh_sedan_2020_us_00/veh_sedan_2020_us_00_mesh",
        "world/vehicles/veh_sedan_2020_us_00/veh_sedan_2020_us_00_wheel_f_mesh",
        "world/props/common/parkade/cmn_prp_parkade_bollard_01/cmn_prp_parkade_bollard_01_a_mesh",
        "world/props/common/rooftop/cmn_prp_rooftopvent_02/cmn_prp_rooftopvent_02_medium_zigzagupdown_100cm_mesh",
        // crash6.log: the sole runtime render miss with tod default; its stand-in correlates with a render-job (Job2)
        // deadlock in sub_7961470. Carried + chunk present means the merge already keeps it (deadlock is elsewhere);
        // 'not carried' means a base bundle ships it and its chunk is among the dropped ones (geometry gone -> must skip).
        "world/props/common/trash/cmn_prp_trashscatter_01/cmn_prp_trashscatter_01_takeoutbox_d_mesh",
    };
    for (const char *name : miss_probe) {
        const auto it = g.res.find(std::hash<std::string>{}(lower(name)));
        if (it == g.res.end()) {
            mm::log("OrbiSkate: modmerge: miss probe '%s': not carried in g.res", name);
            continue;
        }
        std::size_t lods = 0, sz = 0;
        fb::Guid first{};
        try {
            const auto r = fb::decode_cas(base.read(it->second.file));
            sz = r.size();
            const auto gs = mesh_lod_chunks(r);
            lods = gs.size();
            if (!gs.empty()) first = gs.front();
        } catch (const std::exception &) {
        }
        mm::log("OrbiSkate: modmerge: miss probe '%s': g.res type %08X size %zu mesh_lod_chunks %zu first %s", name,
                it->second.asset.resourceType, sz, lods, first.string().c_str());
    }
    // Chunks: the TOC's, and the bundles' with their chunkMetadata entries.
    struct Found {
        fb::BundleAsset asset;
        fb::BundleFileInfo file;
        std::uint32_t k, count;
    };
    std::map<std::uint64_t, std::pair<std::uint32_t, std::vector<Found>>> by_meta; // by the chunkMetadata's place
    {
        std::set<fb::Guid> found;
        Reader r{path, size, {}};
        r.skip(headerSize);
        for (bool done = false; !done;) {
            switch (const auto tag = r.get<std::uint8_t>()) {
            case ebx:
            case ant_def:
            case res: {
                r.skip(8);
                const auto type = r.asset().resourceType;
                (void)r.file();
                if ((tag == res && named_resource(type)) || tag == ant_def) r.skip(r.get<std::uint32_t>());
                break;
            }
            case chunk: {
                auto asset = r.asset();
                const auto file = r.file();
                const auto meta_at = r.get<std::uint64_t>();
                const auto meta_size = r.get<std::uint32_t>(), k = r.get<std::uint32_t>(), count = r.get<std::uint32_t>();
                const auto guid = asset.guid;
                if ((want_chunks.contains(guid) || g.tex_chunks.contains(guid) || g.mesh_chunks.contains(guid)) &&
                    found.insert(guid).second) {
                    auto &m = by_meta[meta_at];
                    m.first = meta_size;
                    m.second.push_back({std::move(asset), file, k, count});
                }
                break;
            }
            case toc: {
                fb::Guid guid;
                r.raw(guid.bytes.data(), guid.bytes.size());
                const auto f = r.file();
                if (want_chunks.contains(guid) || g.tex_chunks.contains(guid) || g.mesh_chunks.contains(guid))
                    g.toc.emplace(guid, fb::TocChunk{guid, f.location, f.offset, f.size, false});
                break;
            }
            case meta: r.skip(r.get<std::uint32_t>()); break;
            case end: done = true; break;
            default: throw std::runtime_error("the game index has an unknown record");
            }
        }
    }
    for (auto &[at, m] : by_meta) {
        const auto raw = read_file(path, at, m.first);
        auto meta = ndb::read({reinterpret_cast<const unsigned char *>(raw.data()), raw.size()}, "chunkMetadata", nullptr, big_meta);
        if (meta.children.size() != m.second.front().count) continue;
        if (g.meta_root.name.empty() && !g.meta_root.type) {
            g.meta_root = meta;
            g.meta_root.children.clear();
            own(g.meta_root);
        }
        for (auto &f : m.second) {
            auto entry = meta.children[f.k];
            own(entry);
            const auto guid = f.asset.guid;
            g.chunks.emplace(guid, BaseChunk{std::move(f.asset), f.file, std::move(entry)});
        }
    }
    if (!g.mesh_chunks.empty()) {
        std::size_t present = 0;
        for (const auto &c : g.mesh_chunks) present += g.chunks.contains(c) || g.toc.contains(c);
        mm::log("OrbiSkate: modmerge: base meshes name %zu geometry chunks, %zu present on PS4", g.mesh_chunks.size(), present);
    }
    return g;
}
} // namespace gix
} // namespace

// --- SHA-1 (FIPS 180-4) ------------------------------------------------------------------------------------------
// Every stored asset of the patch goes through it: full blocks are read in place, only the tail is copied and padded.
namespace {
inline std::uint32_t rol(std::uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }
void sha1_block(std::uint32_t h[5], const std::uint8_t *p) {
    std::uint32_t w[80];
    for (int i = 0; i < 16; ++i)
        w[i] = (std::uint32_t{p[4 * i]} << 24) | (std::uint32_t{p[4 * i + 1]} << 16) | (std::uint32_t{p[4 * i + 2]} << 8) | p[4 * i + 3];
    for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
#define MM_SHA1_ROUND(F, K)                                                                                                 \
    {                                                                                                                       \
        const std::uint32_t t = rol(a, 5) + (F) + e + (K) + w[i];                                                           \
        e = d, d = c, c = rol(b, 30), b = a, a = t;                                                                         \
    }
    for (int i = 0; i < 20; ++i) MM_SHA1_ROUND(d ^ (b & (c ^ d)), 0x5A827999u)
    for (int i = 20; i < 40; ++i) MM_SHA1_ROUND(b ^ c ^ d, 0x6ED9EBA1u)
    for (int i = 40; i < 60; ++i) MM_SHA1_ROUND((b & c) | (d & (b | c)), 0x8F1BBCDCu)
    for (int i = 60; i < 80; ++i) MM_SHA1_ROUND(b ^ c ^ d, 0xCA62C1D6u)
#undef MM_SHA1_ROUND
    h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e;
}
} // namespace

fb::Sha1 sha1(std::span<const std::byte> bytes) {
    std::uint32_t h[5]{0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    const auto *p = reinterpret_cast<const std::uint8_t *>(bytes.data());
    const std::size_t n = bytes.size(), whole = n / 64 * 64;
    for (std::size_t off = 0; off < whole; off += 64) sha1_block(h, p + off);
    std::uint8_t tail[128]{};
    const std::size_t rest = n - whole, last = rest + 9 > 64 ? 128 : 64;
    std::copy_n(p + whole, rest, tail);
    tail[rest] = 0x80;
    const std::uint64_t bits = static_cast<std::uint64_t>(n) * 8;
    for (int i = 0; i < 8; ++i) tail[last - 1 - i] = static_cast<std::uint8_t>(bits >> (8 * i));
    for (std::size_t off = 0; off < last; off += 64) sha1_block(h, tail + off);
    fb::Sha1 out;
    for (int i = 0; i < 20; ++i) out.bytes[i] = static_cast<std::byte>(h[i / 4] >> (24 - 8 * (i % 4)));
    return out;
}

// A folder's files, a line each (path, size, time), sorted.
static std::string file_lines(const std::string &dir) {
    std::error_code ec;
    std::vector<std::string> lines;
    for (fs::recursive_directory_iterator it(dir, ec), end; it != end && !ec; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const auto size = it->file_size(ec);
        const auto time = it->last_write_time(ec).time_since_epoch().count();
        lines.push_back(it->path().string() + " " + std::to_string(size) + " " + std::to_string(static_cast<long long>(time)));
    }
    std::sort(lines.begin(), lines.end());
    std::string s;
    for (const auto &l : lines) s += l + "\n";
    return s;
}

// The sha1 of `bytes`, in hex.
static std::string sha1_hex(std::span<const std::byte> bytes) {
    std::string hex;
    for (auto b : sha1(bytes).bytes) {
        char x[3];
        std::snprintf(x, sizeof x, "%02x", static_cast<unsigned>(b));
        hex += x;
    }
    return hex;
}
static std::string sha1_hex(const std::string &text) { return sha1_hex({reinterpret_cast<const std::byte *>(text.data()), text.size()}); }

std::string stamp(const std::string &mods, const char *version) {
    std::string s = std::string(version) + "\n" + read_text(mods + "/mods.json") + "\n";
    for (const auto &name : with_variants(mods, enabled_mods(read_text(mods + "/mods.json")))) s += file_lines(mods + "/" + name);
    return sha1_hex(s);
}

bool merge(const std::string &data, const std::string &mods, const std::string &out, const std::string &live,
           const std::string &reuse, const std::string &version) {
    struct Close {
        ~Close() { mm::close_files(); }
    } close; // the merge's files, open since its reads and writes
    g_last = {mm::micros(), g_make_us, g_use_us, mm::io_times()};
    Layout game = read_layout(data + "/layout.toc");
    const Layout mounted = live.empty() ? Layout{} : read_layout(live + "/layout.toc");
    const Store base{data + "/Gen4b", &game, nullptr};

    // Every enabled mod's package, in priority order (highest first).
    struct Mod {
        std::string name;
        std::string win32;
        Layout layout;
        Store store;
    };
    std::vector<std::unique_ptr<Mod>> list;
    for (const auto &name : with_variants(mods, enabled_mods(read_text(mods + "/mods.json")))) {
        const auto pkg = package_dir(mods + "/" + name);
        std::string win32;
        std::error_code ec;
        for (const auto &e : fs::directory_iterator(pkg.empty() ? mods + "/" + name : pkg, ec))
            if (e.is_directory(ec) && lower(e.path().filename().string()) == "win32") win32 = e.path().string();
        if (pkg.empty() || win32.empty()) {
            mm::log("OrbiSkate: modmerge: mod %s: no layout.toc with a Win32 folder, left out", name.c_str());
            continue;
        }
        auto mod = std::make_unique<Mod>(Mod{name, win32, read_layout(pkg + "/layout.toc"), {}});
        mod->store = Store{win32, &mod->layout, &game};
        list.push_back(std::move(mod));
    }
    // A mod's files as the stamp reads them, hashed: what a custom map is reused by (reuse).
    std::vector<std::string> mod_keys(list.size());
    const auto mod_key = [&](std::size_t m) -> const std::string & {
        if (mod_keys[m].empty()) mod_keys[m] = sha1_hex(file_lines(mods + "/" + list[m]->name));
        return mod_keys[m];
    };
    const auto game_key = sha1_hex(game.buffer);
    // The maps the mods add to the level selection (reskate-levels.json, beside the mod's package).
    std::vector<Level> levels;
    // The mods that add maps. As in ReSkate (mod_merge_overrides.cpp, "A map's edits to the game's assets serve its own
    // levels"), their changes to the game's EBX and scripts are not carried to the other maps.
    std::set<std::size_t> map_mods;
    for (std::size_t m = 0; m < list.size(); ++m) {
        const auto &mod = list[m];
        const auto path = mods + "/" + mod->name + "/reskate-levels.json";
        if (!file_exists(path)) continue;
        map_mods.insert(m);
        std::string issue;
        auto more = parse_levels(read_text(path), issue);
        for (auto &l : more) l.mod = mod->name;
        if (!issue.empty())
            mm::log("OrbiSkate: modmerge: mod %s: reskate-levels.json refused: %.160s", mod->name.c_str(), issue.c_str());
        for (const auto &l : more) mm::log("OrbiSkate: modmerge: mod %s: map '%s' (%s)", mod->name.c_str(), l.name.c_str(), l.asset.c_str());
        add_levels(levels, more);
    }

    // superbundle (path under Gen4b) -> PS4 bundle name -> the mods' copies of it, in priority order.
    // Only what a mod stores itself (in its patch archives): a whole manifest names thousands of files per level, and
    // 64 MiB of heap ran out holding them (2026-11-22).
    struct Copy {
        std::size_t mod;
        std::vector<std::pair<std::string, fb::BundleFileInfo>> ebx; // name, where the mod stores it
        std::vector<Pick> resources, chunks;
        std::vector<std::size_t> base_ebx; // hashes of the lower-case names the mod lists without storing them
    };
    std::map<std::string, std::map<std::string, std::vector<Copy>>> changed;
    std::map<std::string, std::vector<std::pair<std::size_t, fb::TocChunk>>> toc_chunks; // sb -> the mods' TOC chunks
    // The game's Lua scripts a mod changes in a game superbundle, by lower-case name, the highest-priority mod's. A custom
    // map's level lists the game's stock SkaterLoader too: it gets the mod's, as ReSkate does (mod_merge_overrides.cpp,
    // "Maps carry stock SkaterLoader too"), else a costume part loses its material targets on the map.
    std::map<std::string, Pick> scripts;
    // The game's EBX the asset mods change, by lower-case PS4 name: each mod's first copy, in priority order. A custom
    // map's bundle that lists one gets it as the mods change it (carry_ebx), as ReSkate carries `overrides.changed` to
    // the maps' copies: else a HUD or tuning mod does nothing on a custom map.
    std::map<std::string, std::vector<Edit>> game_edits;
    std::map<std::pair<std::size_t, fb::Guid>, Bytes> pc_textures; // (mod, chunk guid) -> the mod's PC texture header
    std::set<fb::Guid> dropped; // EBX the mods add to bundles the PS4 game has not: nothing may refer to them
    std::set<std::string> missing_superbundles; // the mods' superbundles the PS4 game has not, lower case, no .toc
    std::vector<std::pair<std::size_t, std::string>> fresh; // mod, path of such a superbundle's TOC under Win32
    for (std::size_t m = 0; m < list.size(); ++m) {
        const auto &mod = *list[m];
        mm::progress(mod.name, m + 1, list.size());
        std::error_code ec;
        for (fs::recursive_directory_iterator it(mod.win32, ec), end; it != end && !ec; it.increment(ec)) {
            if (!it->is_regular_file(ec) || lower(it->path().extension().string()) != ".toc") continue;
            // lexically: fs::relative gives "." on the console (2026-11-22, its canonical paths fail there)
            const auto rel = it->path().lexically_relative(mod.win32).generic_string();
            if (rel == "layout.toc") continue;
            if (!file_exists(data + "/Gen4b/" + rel)) {
                if (missing_superbundles.insert(lower(rel.substr(0, rel.size() - 4))).second) fresh.emplace_back(m, rel);
                else mm::log("OrbiSkate: modmerge: mod %s: %s is a mod of higher priority's, left out", mod.name.c_str(), rel.c_str());
                continue;
            }
            Counts n;
            std::vector<std::pair<std::string, Copy>> copies;
            std::vector<std::pair<std::size_t, fb::TocChunk>> chunks;
            try {
                const auto toc = fb::read_toc(read_file(it->path().string()));
                for (const auto &c : toc.chunks)
                    if (c.location.patch && !c.removed) chunks.emplace_back(m, c);
                n.toc_chunks = chunks.size();
                for (const auto &b : toc.bundles) {
                    const auto region = fb::read_bundle_region(b.region);
                    const auto manifest = region_manifest(region, mod.store);
                    check_files(region, manifest);
                    const auto at = first_file(region);
                    const auto ne = manifest.ebx.size(), nr = manifest.resources.size();
                    Copy c{m, {}, {}, {}, {}};
                    for (std::size_t k = 0; k < ne; ++k)
                        if (region.files[at + k].location.patch) c.ebx.emplace_back(manifest.ebx[k].name, region.files[at + k]);
                        // A `_win32` name (meshvariationdb_win32, ..._win32_metricsasset) is PC-only: no PS4 bundle
                        // lists it, and looking for it would read every manifest of the superbundle.
                        else if (const auto n = lower(manifest.ebx[k].name); n.find("win32") == std::string::npos)
                            c.base_ebx.push_back(std::hash<std::string>{}(n));
                    for (std::size_t k = 0; k < nr; ++k) {
                        const auto &file = region.files[at + ne + k];
                        if (!file.location.patch) continue;
                        const auto &asset = manifest.resources[k];
                        c.resources.push_back({m, asset, file, k, {}});
                        if (asset.resourceType == luaScriptType && !map_mods.contains(m))
                            scripts.try_emplace(lower(asset.name), c.resources.back());
                        if (asset.resourceType != tex::resourceType) continue;
                        try {
                            auto header = fb::decode_cas(mod.store.read(file));
                            if (header.size() < tex::headerSize) throw std::runtime_error("texture header is truncated");
                            fb::Guid chunk;
                            std::memcpy(chunk.bytes.data(), header.data() + 0x28, 16);
                            pc_textures[{m, chunk}] = std::move(header);
                        } catch (const std::exception &e) {
                            mm::log("OrbiSkate: modmerge: %s: texture %s unreadable: %.120s", mod.name.c_str(),
                                    asset.name.c_str(), e.what());
                        }
                    }
                    std::shared_ptr<const Bytes> meta;
                    for (std::size_t k = 0; k < manifest.chunks.size(); ++k) {
                        const auto &file = region.files[at + ne + nr + k];
                        if (!file.location.patch) continue;
                        if (!meta) meta = std::make_shared<const Bytes>(manifest.chunkMetadata);
                        c.chunks.push_back({m, manifest.chunks[k], file, k, meta});
                    }
                    n.ebx += c.ebx.size();
                    n.resources += c.resources.size();
                    n.chunks += c.chunks.size();
                    ++n.bundles;
                    if (!c.ebx.empty() || !c.resources.empty() || !c.chunks.empty())
                        copies.emplace_back(ps4_bundle(b.name), std::move(c));
                }
            } catch (const std::exception &e) {
                mm::log("OrbiSkate: modmerge: mod %s: %s: %.160s, left out", mod.name.c_str(), rel.c_str(), e.what());
                continue;
            }
            for (auto &[name, c] : copies) changed[rel][name].push_back(std::move(c));
            auto &all = toc_chunks[rel];
            all.insert(all.end(), chunks.begin(), chunks.end());
            mm::log("OrbiSkate: modmerge: mod %s: %s: %zu bundles; %zu EBX, %zu resources, %zu chunks and %zu TOC chunks "
                    "of its own", mod.name.c_str(), rel.c_str(), n.bundles, n.ebx, n.resources, n.chunks, n.toc_chunks);
        }
    }

    // A mod texture that streams (its bundle chunk holds the mips from its first mip on, its TOC chunk all of them) is
    // taken whole into its bundle, first mip 0: the PS4 game streamed none of the mods' mips and showed the bundle's
    // small tail only (a cosmetic's shirt text blurred, 2026-11-22). Its TOC chunk is still written.
    // ponytail: every streaming mod texture stays resident, stream them again once the game takes their records.
    std::map<std::pair<std::size_t, fb::Guid>, fb::TocChunk> whole;
    for (const auto &[rel, c] : toc_chunks)
        for (const auto &[m, chunk] : c) {
            const auto h = pc_textures.find({m, chunk.guid});
            if (h != pc_textures.end() && h->second[0x1f] != std::byte{0}) whole.emplace(std::pair{m, chunk.guid}, chunk);
        }

    // Base bundles, and what each mod changes or adds in them. The first copy of an asset (highest priority) wins,
    // except EBX edits, which merge, and the bundle-reference table, whose presets merge.
    struct Target {
        std::size_t index;
        fb::BundleRegion region;
        fb::BinaryBundle manifest;
        std::map<std::size_t, std::vector<Edit>> edits;                    // ebx index -> edits
        std::vector<std::pair<std::string, Pick>> added_ebx;              // lower-case name, the mod's copy
        std::map<std::size_t, Pick> resources, chunks;                    // base index -> the mod's copy
        std::vector<Pick> added_resources, added_chunks;
        std::map<std::size_t, std::vector<Pick>> tables;                  // base index -> the mods' tables
        std::vector<Pick> shader_states; // the mods' PC shader state databases and lookup tables (shader_state.h)
        std::vector<std::size_t> borrow; // name hashes of game EBX the mods list in this bundle and the PS4 bundle has not
    };
    std::map<std::string, std::vector<std::string>> bundle_names; // the base TOCs' bundle order, to check the writes
    std::map<std::string, Bytes> toc_bytes;
    std::map<std::string, std::map<std::string, Target>> targets;
    std::set<fb::Guid> added; // EBX the mods add to bundles the PS4 game has
    Counts total;
    std::set<std::string> rels;
    for (const auto &[rel, b] : changed) rels.insert(rel);
    for (const auto &[rel, c] : toc_chunks)
        if (!c.empty()) rels.insert(rel);
    for (const auto &rel : rels) {
        toc_bytes[rel] = read_file(data + "/Gen4b/" + rel);
        if (!has_envelope(toc_bytes[rel])) throw std::runtime_error("unrecognized envelope in Gen4b/" + rel);
        const auto doc = fb::read_toc(toc_bytes[rel]);
        for (const auto &b : doc.bundles) bundle_names[rel].push_back(b.name);
        std::map<std::string, std::size_t> by_name;
        for (std::size_t i = 0; i < doc.bundles.size(); ++i) by_name.emplace(lower(doc.bundles[i].name), i);
        for (auto &[name, copies] : changed[rel]) {
            const auto found = by_name.find(name);
            if (found == by_name.end()) {
                total.added_bundles += copies.size();
                for (const auto &c : copies)
                    for (const auto &[ebx_name, file] : c.ebx) {
                        ++total.added_ebx;
                        try {
                            dropped.insert(fb::ebx::read_file_guid(fb::decode_cas(list[c.mod]->store.read(file))));
                        } catch (const std::exception &) {
                        }
                    }
                continue;
            }
            Target t{found->second, fb::read_bundle_region(doc.bundles[found->second].region), {}, {}, {}, {}, {}, {}, {}, {}, {}};
            std::map<std::string, std::size_t> ebx, resources;
            std::map<fb::Guid, std::size_t> chunks;
            try {
                if (fb::write_bundle_region(t.region.files, t.region.inlineManifest) != doc.bundles[t.index].region)
                    throw std::runtime_error("the region writer does not give back its bytes");
                t.manifest = region_manifest(t.region, base);
                check_files(t.region, t.manifest);
                for (std::size_t k = 0; k < t.manifest.ebx.size(); ++k) ebx.emplace(lower(t.manifest.ebx[k].name), k);
                for (std::size_t k = 0; k < t.manifest.resources.size(); ++k)
                    resources.emplace(lower(t.manifest.resources[k].name), k);
                for (std::size_t k = 0; k < t.manifest.chunks.size(); ++k) chunks.emplace(t.manifest.chunks[k].guid, k);
            } catch (const std::exception &e) {
                mm::log("OrbiSkate: modmerge: %s: bundle %s: %.160s, left as the game has it", rel.c_str(), name.c_str(),
                        e.what());
                continue;
            }
            std::set<std::string> new_ebx, new_resources;
            std::set<fb::Guid> new_chunks;
            for (const auto &c : copies) {
                const auto &store = list[c.mod]->store;
                for (const auto &[ebx_name, file] : c.ebx) {
                    auto key = lower(ebx_name);
                    // A PC-only name (meshvariationdb_win32, ..._win32_metricsasset, ..._networkregistry_win32) is the
                    // PS4 bundle's `gen4b` one (notes/re/mods_pc_ps4_compat.md): an edit of it, never a second copy.
                    // The edit only comes across when both are one file (same file guid), else the game's stays.
                    if (const auto w = key.rfind("win32"); w != std::string::npos && !ebx.contains(key)) {
                        auto ps4 = key;
                        ps4.replace(w, 5, "gen4b");
                        if (ebx.contains(ps4)) key = std::move(ps4);
                    }
                    if (const auto known = ebx.find(key); known != ebx.end()) {
                        t.edits[known->second].push_back({c.mod, &store, file});
                        if (!map_mods.contains(c.mod))
                            if (auto &e = game_edits[key];
                                std::none_of(e.begin(), e.end(), [&](const Edit &x) { return x.mod == c.mod; }))
                                e.push_back({c.mod, &store, file});
                        continue;
                    }
                    if (!new_ebx.insert(key).second) continue;
                    ++total.added_ebx;
                    try {
                        added.insert(fb::ebx::read_file_guid(fb::decode_cas(store.read(file))));
                        t.added_ebx.emplace_back(ebx_name, Pick{c.mod, {fb::AssetKind::ebx, ebx_name}, file, 0, {}});
                    } catch (const std::exception &e) {
                        mm::log("OrbiSkate: modmerge: %s: added EBX %s unreadable: %.120s", list[c.mod]->name.c_str(),
                                ebx_name.c_str(), e.what());
                    }
                }
                for (const auto &p : c.resources) {
                    const auto key = lower(p.asset.name);
                    const auto known = resources.find(key);
                    if (fb::shader_state::is_db(key) || fb::shader_state::is_lookup(key))
                        t.shader_states.push_back(p);
                    else if (known == resources.end()) {
                        if (new_resources.insert(key).second) t.added_resources.push_back(p);
                    } else if (fb::bundle_ref::is_table(p.asset.name))
                        t.tables[known->second].push_back(p);
                    else
                        t.resources.emplace(known->second, p);
                }
                for (const auto &p : c.chunks) {
                    const auto known = chunks.find(p.asset.guid);
                    if (known != chunks.end()) t.chunks.emplace(known->second, p);
                    else if (new_chunks.insert(p.asset.guid).second) t.added_chunks.push_back(p);
                }
            }
            if (t.edits.empty() && t.added_ebx.empty() && t.resources.empty() && t.chunks.empty() &&
                t.added_resources.empty() && t.added_chunks.empty() && t.tables.empty() &&
                t.shader_states.empty())
                continue;
            // A mod bundle also lists game files it does not store, such as the shader parameters its presets import
            // (param_base_c, param_graphic_c...): the PC merge keeps the mod's whole manifest, so they load with the
            // bundle. Kept only from the mods' own files, the PS4 bundle had none and a costume's head shaded grey
            // (déduit, 2026-11-22). They are taken from another PS4 bundle of the superbundle below.
            std::set<std::size_t> have;
            for (const auto &[n, k] : ebx) have.insert(std::hash<std::string>{}(n));
            for (const auto &n : new_ebx) have.insert(std::hash<std::string>{}(n));
            for (const auto &c : copies)
                for (const auto h : c.base_ebx)
                    if (have.insert(h).second) t.borrow.push_back(h);
            // Read again when the bundle is written: every base manifest kept until then did not fit in the heap
            // (seven bam_levelroot bundles of a map mod, std::bad_alloc, 2026-11-22).
            t.region = {};
            t.manifest = {};
            targets[rel].emplace(name, std::move(t));
        }
    }
    changed.clear();
    log_heap("after the bundle scan", toc_bytes);
    mm::log("OrbiSkate: modmerge: left out: %zu bundles the PS4 game does not have; %zu EBX added to the PS4 bundles",
            total.added_bundles, added.size());

    // The game's own copy of each EBX a target borrows: the first PS4 bundle of the superbundle that lists it. Which
    // bundle that is comes from <mods>/gameebx/<sha1 of the TOC>.bin, every EBX name of the superbundle with its first
    // bundle, read once: most names the mods list are PC-only, and missing them read every manifest of the superbundle
    // at each merge (bam_levelroot 18 s, items 18 s, 2026-12-13).
    std::map<std::string, std::map<std::size_t, std::pair<fb::BundleAsset, fb::BundleFileInfo>>> donors;
    for (const auto &[rel, bundles] : targets) {
        std::set<std::size_t> wanted;
        for (const auto &[name, t] : bundles) wanted.insert(t.borrow.begin(), t.borrow.end());
        if (wanted.empty()) continue;
        auto &found = donors[rel];
        const auto doc = fb::read_toc(toc_bytes[rel]);
        // Bundle i's EBX, with their files; throws when it does not read.
        const auto each_ebx = [&](std::size_t i, const auto &fn) {
            const auto region = fb::read_bundle_region(doc.bundles[i].region);
            const auto manifest = region_manifest(region, base);
            check_files(region, manifest);
            for (std::size_t k = 0; k < manifest.ebx.size(); ++k) fn(manifest.ebx[k], region.files[first_file(region) + k]);
        };
        struct Rec {
            std::uint64_t key, bundle;
        };
        const std::uint64_t tag = gix::name_key("OrbiSkate game EBX 1"); // the name hash, and this record
        const auto path = mods + "/gameebx/" + sha1_hex(toc_bytes[rel]) + ".bin";
        std::vector<Rec> index;
        if (file_exists(path)) {
            const auto raw = read_file(path);
            if (raw.size() >= sizeof(Rec) && raw.size() % sizeof(Rec) == 0) {
                index.resize(raw.size() / sizeof(Rec));
                std::memcpy(index.data(), raw.data(), raw.size());
            }
            if (index.empty() || index[0].key != tag || index[0].bundle != index.size() - 1) index.clear();
            else index.erase(index.begin());
        }
        if (index.empty()) {
            for (std::size_t i = 0; i < doc.bundles.size(); ++i) try {
                    each_ebx(i, [&](const fb::BundleAsset &a, const fb::BundleFileInfo &) { index.push_back({gix::name_key(a.name), i}); });
                } catch (const std::exception &) {
                }
            std::stable_sort(index.begin(), index.end(), [](const Rec &a, const Rec &b) { return a.key < b.key; });
            index.erase(std::unique(index.begin(), index.end(), [](const Rec &a, const Rec &b) { return a.key == b.key; }), index.end());
            index.insert(index.begin(), Rec{tag, index.size()});
            make_dirs(mods + "/gameebx");
            write_file(path + ".tmp", std::span{reinterpret_cast<const std::byte *>(index.data()), index.size() * sizeof(Rec)});
            if (!mm::rename_file(path + ".tmp", path)) mm::log("OrbiSkate: modmerge: %s: its EBX index not kept", rel.c_str());
            index.erase(index.begin());
            mm::log("OrbiSkate: modmerge: %s: EBX index of its %zu bundles written (%zu names)", rel.c_str(), doc.bundles.size(),
                    index.size());
        }
        std::set<std::uint64_t> from;
        for (const auto h : wanted) {
            const auto r = std::lower_bound(index.begin(), index.end(), h, [](const Rec &a, std::uint64_t k) { return a.key < k; });
            if (r != index.end() && r->key == h) from.insert(r->bundle);
        }
        for (const auto i : from) try {
                each_ebx(i, [&](const fb::BundleAsset &a, const fb::BundleFileInfo &f) {
                    const auto h = gix::name_key(a.name);
                    if (wanted.contains(h) && !found.contains(h)) found.emplace(h, std::pair{a, f});
                });
            } catch (const std::exception &) {
            }
        mm::log("OrbiSkate: modmerge: %s: %zu of the %zu game EBX the mods list in bundles that lack them found in other "
                "PS4 bundles", rel.c_str(), found.size(), wanted.size());
    }

    // Merge, and lay out the patch.
    // A full archive gives way to the next one: the game's own cas files stop at 1 GiB, and the uncompressed blocks of
    // a big map went past the 4 GiB a file offset holds (Skate3Improved, 6205 files left out, 2026-11-23).
    constexpr std::uint64_t archiveCap = 1ull << 30;
    std::map<std::pair<std::string, std::uint32_t>, Archive> archives; // the one each (owner, install chunk) fills
    std::vector<Archive> full;
    // The custom map being written, in a boot merge: its own archives (Archive::owner), the mods' files it links
    // (link_of) and the name keys of the game EBX and scripts it looks up in the other mods' (carry_ebx, carry_script).
    std::string owner;
    std::set<std::string> map_links;
    std::vector<std::uint64_t> looked;
    // A mod's cas file the patch holds under a second name (link_of): the mod's path -> the patch archive, none when the
    // link was refused.
    struct Linked {
        fb::CasIdentifier id;
        std::string dir;
    };
    std::map<std::string, std::optional<Linked>> linked;
    // Whether Data or the patch uses archive `index` of package folder `dir` (every install chunk the folder holds
    // shares its cas numbers).
    const auto taken = [&](const std::string &dir, std::uint16_t index) {
        for (const auto &[c, archives_of] : game.declared)
            if (game.dirs.contains(c) && game.dirs.at(c) == dir && archives_of.contains(index)) return true;
        for (const auto &[c, a] : archives)
            if (a.dir == dir && a.id.archive == index) return true;
        for (const auto &a : full)
            if (a.dir == dir && a.id.archive == index) return true;
        for (const auto &[from, l] : linked)
            if (l && l->dir == dir && l->id.archive == index) return true;
        if (file_exists(cas_path(data + "/Gen4b", dir, index))) return true;
        // A live merge appends to the mounted patch's archives, never to a mod's file the boot merge linked there.
        std::error_code ec;
        return !live.empty() && fs::hard_link_count(cas_path(live + "/Gen4b", dir, index), ec) > 1 && !ec;
    };
    // The lowest archive number of package folder `dir` that neither Data nor the patch uses.
    const auto free_index = [&](const std::string &dir) {
        std::uint16_t index = 1;
        while (taken(dir, index))
            if (++index == 0) throw std::runtime_error("no free archive in " + dir);
        return index;
    };
    // The archive that takes `need` more bytes for install chunk `chunk`.
    const auto archive_for = [&](std::uint32_t chunk, std::uint64_t need) -> Archive & {
        auto found = archives.find({owner, chunk});
        if (found != archives.end()) {
            if (!found->second.size || found->second.size + need <= archiveCap) return found->second;
            full.push_back(std::move(found->second));
            archives.erase(found);
        }
        const auto dir = game.dirs.find(chunk);
        if (dir == game.dirs.end()) throw std::runtime_error("install chunk " + std::to_string(chunk) + " has no folder");
        const auto index = free_index(dir->second);
        const auto &root = live.empty() ? out : live;
        std::uint64_t size = 0;
        if (!live.empty()) {
            if (!mounted.declared.contains(chunk) || !mounted.declared.at(chunk).contains(index))
                throw NeedsRestart("install chunk " + std::to_string(chunk) + " needs cas_" + std::to_string(index) +
                                   ", which the mounted layout.toc does not declare");
            std::error_code ec;
            const auto have = fs::file_size(cas_path(root + "/Gen4b", dir->second, index), ec);
            size = ec ? 0 : have; // the boot merge padded it to whole 4 KiB pages
        }
        make_dirs(root + "/Gen4b/" + dir->second);
        const auto path = cas_path(root + "/Gen4b", dir->second, index);
        return archives.emplace(std::pair{owner, chunk}, Archive{{true, chunk, index}, dir->second, path, size, owner}).first->second;
    };
    // A mod's file as it stores it, a boot merge's patch archive being the mod's cas file under a second name (one
    // file on disk for both); none when the link is refused or in a live merge, which must not lift the sandbox while
    // the game runs (mm::hard_link). The game opens it like the patch's own (notes/re/mods_patch_hard_link.md).
    // ponytail: not padded to 4 KiB pages as the patch's own archives are (never proven needed).
    const auto link_of = [&](const Made &made) -> std::optional<fb::BundleFileInfo> {
        if (!live.empty()) return std::nullopt;
        const auto from = list[made.mod]->store.path(made.from);
        if (!owner.empty()) map_links.insert(from);
        auto [l, fresh] = linked.try_emplace(from);
        if (fresh) {
            const auto chunk = made.from.location.installChunk;
            const auto dir = game.dirs.find(chunk);
            if (dir == game.dirs.end()) throw std::runtime_error("install chunk " + std::to_string(chunk) + " has no folder");
            const auto index = free_index(dir->second);
            make_dirs(out + "/Gen4b/" + dir->second);
            if (mm::hard_link(from, cas_path(out + "/Gen4b", dir->second, index)))
                l->second = Linked{{true, chunk, index}, dir->second};
            else
                mm::log("OrbiSkate: modmerge: %s: %s could not be linked into the patch, its files are copied",
                        list[made.mod]->name.c_str(), from.c_str());
        }
        if (!l->second) return std::nullopt;
        return fb::BundleFileInfo{l->second->id, made.from.offset, made.from.size};
    };
    // A morph chunk goes in one DingoMorph render heap: a 27 MB SmokeyBundle chunk crashed the game's 16 MiB heap at its
    // base + 16 MiB (lu dans le log, 2026-11-22). morph_pool (src/features/assets/morph_pool.c) raises the heaps to
    // 64 MiB; a bigger chunk would still overflow, so it is left out. ponytail: same cap for every chunk kind.
    constexpr std::size_t game_chunk_max = 64u << 20;
    // A file of the mod's, as the PS4 game reads it: texture headers and their chunks are tiled for the GPU.
    const auto ps4_chunk = [&](const Pick &p, Bytes bytes, std::uint64_t pc_offset, fb::BundleAsset *asset) {
        if (bytes.size() > game_chunk_max)
            throw std::runtime_error(std::to_string(bytes.size()) + " bytes, more than the 64 MiB morph heap");
        const auto header = pc_textures.find({p.mod, p.asset.guid});
        if (header == pc_textures.end()) return bytes; // ponytail: a mesh chunk is taken as the PC has it (MeshSet as-is)
        auto t = tex::to_ps4(header->second, bytes, pc_offset);
        if (asset) {
            asset->logicalOffset = static_cast<std::uint32_t>(t.offset);
            asset->logicalSize = static_cast<std::uint32_t>(t.data.size());
        }
        return std::move(t.data);
    };
    std::size_t merged_ebx = 0, new_ebx = 0, borrowed_ebx = 0, new_resources = 0, new_chunks = 0, textures = 0;
    std::map<std::uint32_t, std::size_t> left_types; // resource types the PS4 game cannot take from a PC mod
    std::set<std::string> touched;
    // The file a mod stores, as the patch stores it.
    const auto store_copy = [&](const Pick &p, const Bytes &bytes, fb::BundleAsset &asset) {
        const auto stored = fb::encode_cas(bytes);
        const auto file = archive_for(p.file.location.installChunk, stored.size()).put(stored);
        asset.sha1 = sha1(stored);
        asset.originalSize = bytes.size();
        return file;
    };
    // A game EBX as the mods change it: the PS4 copy `file` with the mods' copies `edits` (priority order) merged in,
    // the last wins, then repaired. None when nothing comes across or the result names files the PS4 game has not. Its
    // imports may be the base's or, with `extra`, those files (the EBX the mods add to the PS4 bundles).
    const auto merge_edits = [&](const std::string &name, const fb::BundleFileInfo &file, const std::vector<Edit> &edits,
                                 const std::set<fb::Guid> *extra) -> std::optional<Bytes> {
        if (file.location.patch) throw std::runtime_error("base copy is in a patch archive");
        const auto doc = fb::ebx::read_document(fb::decode_cas(base.read(file)));
        std::vector<fb::ebx::Document> docs;
        docs.reserve(edits.size());
        for (auto e = edits.rbegin(); e != edits.rend(); ++e) { // lowest priority first: the last wins
            docs.push_back(fb::ebx::read_document(fb::decode_cas(e->store->read(e->file))));
            if (docs.back().fileGuid != doc.fileGuid) throw std::runtime_error("a mod's copy is another file");
        }
        std::vector<const fb::ebx::Document *> ptrs;
        for (const auto &d : docs) ptrs.push_back(&d);
        // ponytail: an entry a mod appends comes across only when it refers to a file the base already imports or one a
        // mod adds to a PS4 bundle. The mods' new levels (never read) are not on PS4 and would load as null; a PS4 file
        // the base does not import is turned down too. An index of the game's EBX file guids would let those through.
        std::set<fb::Guid> imported;
        for (const auto &i : doc.imports) imported.insert(i.fileGuid);
        const auto known = [&](const fb::Guid &g) {
            return (imported.contains(g) || (extra && extra->contains(g))) && !dropped.contains(g);
        };
        const fb::ebx::CarryImport carry = [&](const fb::ebx::ImportReference &r) { return known(r.fileGuid); };
        fb::ebx::MergeSummary sum;
        const auto result = fb::ebx::merge_documents(doc, ptrs, &sum, carry);
        if (!sum.instances && !sum.arrayEntries && !sum.values) {
            mm::log("OrbiSkate: modmerge: %s: nothing the PS4 game can take (%zu entries dropped), left as the game has it",
                    name.c_str(), sum.dropped.size());
            return std::nullopt;
        }
        // Instances a mod adds may import files of their own, which the PS4 game may not have either.
        std::size_t foreign = 0;
        for (const auto &i : result.imports) foreign += !known(i.fileGuid);
        const auto missing = missing_refs(result, dropped, missing_superbundles);
        if (foreign || missing) {
            mm::log("OrbiSkate: modmerge: %s: the mods' copy imports %zu new files and names %zu files or superbundles the "
                    "PS4 game does not have, left as the game has it", name.c_str(), foreign, missing);
            return std::nullopt;
        }
        mm::log("OrbiSkate: modmerge: %s (%zu mods): %zu instances, %zu entries, %zu values (%zu contested), %zu dropped, %s",
                name.c_str(), docs.size(), sum.instances, sum.arrayEntries, sum.values, sum.contested, sum.dropped.size(),
                sum.exact() ? "exact" : "some changes did not come across");
        return repaired(fb::ebx::write_document(result), name);
    };
    // A custom map's copy of a game EBX the asset mods change (game_edits), made once for every map: where it is stored
    // and its manifest entry; none keeps the PS4 game's. Its imports must be the base's: what the mods add to the game's
    // bundles is not loaded with a map.
    // ponytail: an edit that imports a mod's added EBX stays out of the maps; carry the additions (ReSkate's
    // AssetAddition into map copies) if a mod needs them there.
    std::map<std::string, std::optional<std::pair<fb::BundleAsset, fb::BundleFileInfo>>> carried_ebx;
    std::size_t carried_count = 0;
    const auto carry_ebx = [&](fb::BundleAsset &asset, const fb::BundleFileInfo &file) -> const fb::BundleFileInfo * {
        const auto key = lower(asset.name);
        looked.push_back(gix::name_key(key));
        const auto e = game_edits.find(key);
        if (e == game_edits.end()) return nullptr;
        auto [c, fresh_copy] = carried_ebx.try_emplace(owner + "\n" + key); // in each map's own archives
        if (fresh_copy) try {
            if (const auto merged = merge_edits(asset.name, file, e->second, nullptr)) {
                const auto stored = fb::encode_cas(*merged);
                auto copy = asset;
                copy.sha1 = sha1(stored);
                copy.originalSize = merged->size();
                c->second.emplace(std::move(copy), archive_for(file.location.installChunk, stored.size()).put(stored));
                mm::log("OrbiSkate: modmerge: %s: the mods' copy goes to the custom maps", asset.name.c_str());
            }
        } catch (const std::exception &x) {
            mm::log("OrbiSkate: modmerge: %s: %.160s, the custom maps keep the game's", asset.name.c_str(), x.what());
        }
        if (!c->second) return nullptr;
        asset.sha1 = c->second->first.sha1;
        asset.originalSize = c->second->first.originalSize;
        ++carried_count;
        return &c->second->second;
    };
    // A mod's file taken as it stores it (Made::as_is), off the merge thread: read only in a live merge (link_of).
    const auto take_as_is = [&](const Pick &p, Made &out) {
        out.as_is = true, out.mod = p.mod, out.from = p.file;
        out.asset = p.asset, out.sha1 = p.asset.sha1, out.size = p.asset.originalSize;
        if (!live.empty()) out.data = list[p.mod]->store.read(p.file);
    };
    // A mod's chunk, made off the merge thread (in_order): a bundle's (`toc` false) as store_copy stores it, or a TOC
    // chunk decoded, which put_cas encodes piece by piece.
    const auto make_chunk = [&](const Pick &p, bool toc, Made &out) noexcept {
        try {
            out.asset = p.asset;
            Bytes bytes;
            const auto w = toc ? whole.end() : whole.find({p.mod, p.asset.guid});
            // ponytail: a TOC chunk's decoded size is not known unread; its stored size stands in for the morph heap cap.
            if (w == whole.end() && !pc_textures.contains({p.mod, p.asset.guid}) &&
                (toc ? p.file.size : p.asset.originalSize) <= game_chunk_max)
                return take_as_is(p, out);
            if (w != whole.end()) {
                bytes = fb::decode_cas(list[p.mod]->store.read({w->second.location, w->second.offset, w->second.size}));
                bytes = ps4_chunk(p, std::move(bytes), 0, &out.asset); // the read freed before the conversion
                out.whole = true;
            } else {
                bytes = fb::decode_cas(list[p.mod]->store.read(p.file));
                bytes = toc ? ps4_chunk(p, std::move(bytes), 0, nullptr) : ps4_chunk(p, std::move(bytes), p.asset.logicalOffset, &out.asset);
            }
            out.size = bytes.size();
            if (toc) out.data = std::move(bytes);
            else out.data = fb::encode_cas(bytes), out.sha1 = sha1(out.data);
        } catch (const std::exception &e) {
            out.error = e.what();
        }
    };
    // What a window counts for a bundle chunk make_chunk makes: a whole texture is decoded from its TOC chunk, all its
    // mips (logicalOffset + logicalSize), not its bundle file's tail. Counted from that file, a window held dozens of whole
    // textures at once and ran the merge heap out (bedroom: 3 chunks left out, std::bad_alloc, 2026-11-24).
    const auto bundle_chunk_cost = [&](std::size_t mod, const fb::BundleAsset &a, const fb::BundleFileInfo &f) -> std::uint64_t {
        return whole.contains({mod, a.guid}) ? std::uint64_t{a.logicalOffset} + a.logicalSize + 1 : chunk_cost(f);
    };
    // A mod's EBX as store_copy stores it, repaired (repaired()), made off the merge thread.
    const auto make_ebx = [&](const Store &store, const fb::BundleFileInfo &file, Made &out) noexcept {
        try {
            auto bytes = fb::decode_cas(store.read(file));
            try {
                out.guid = fb::ebx::read_file_guid(bytes);
            } catch (const std::exception &) {
            }
            if (auto r = fb::ebx::repair_type_fixups(bytes)) out.repaired = r->removed, bytes = std::move(r->bytes);
            out.size = bytes.size();
            out.data = fb::encode_cas(bytes), out.sha1 = sha1(out.data);
        } catch (const std::exception &e) {
            out.error = e.what();
        }
    };
    // A mod's resource as take_resource stores it, made off the merge thread; `left` for a type the PS4 cannot read.
    const auto make_resource = [&](const Pick &p, Made &out) noexcept {
        const auto type = p.asset.resourceType;
        if (type != tex::resourceType && !taken_as_is(type)) {
            out.left = true;
            return;
        }
        try {
            if (type != tex::resourceType) return take_as_is(p, out);
            auto bytes = fb::decode_cas(list[p.mod]->store.read(p.file));
            out.asset = p.asset;
            if (type == tex::resourceType) {
                bytes = tex::ps4_header(bytes);
                fb::Guid chunk;
                std::memcpy(chunk.bytes.data(), bytes.data() + 0x28, 16);
                if (whole.contains({p.mod, chunk})) bytes[0x1f] = bytes[0x20] = std::byte{0};
                tex::set_meta_flags(out.asset.resourceMeta, bytes);
                out.texture = true;
            }
            out.size = bytes.size();
            out.data = fb::encode_cas(bytes), out.sha1 = sha1(out.data);
        } catch (const std::exception &e) {
            out.error = e.what();
        }
    };
    // A made bundle chunk into its archive, as store_copy puts it. Throws what making it threw.
    const auto put_as_is = [&](Made &made) {
        if (const auto file = link_of(made)) return *file;
        if (made.data.empty()) made.data = list[made.mod]->store.read(made.from); // the link was refused
        const auto file = archive_for(made.from.location.installChunk, made.data.size()).put(made.data);
        made.data = {};
        return file;
    };
    const auto put_made = [&](const Pick &p, Made &made, fb::BundleAsset &asset) {
        if (!made.error.empty()) throw std::runtime_error(made.error);
        const auto file = made.as_is ? put_as_is(made) : archive_for(p.file.location.installChunk, made.data.size()).put(made.data);
        asset.sha1 = made.sha1;
        asset.originalSize = made.size;
        made.data = {};
        return file;
    };
    // A made TOC chunk into its archive. Throws what making it threw.
    const auto put_made_toc = [&](const fb::TocChunk &c, Made &made) {
        if (!made.error.empty()) throw std::runtime_error(made.error);
        if (made.as_is) return put_as_is(made);
        const auto file = archive_for(c.location.installChunk, Archive::cas_size(made.data.size())).put_cas(made.data);
        made.data = {};
        return file;
    };
    // A made resource into its archive; false for a type the PS4 game cannot read. Throws what making it threw.
    const auto put_resource = [&](const Pick &p, Made &made, fb::BundleAsset &asset, fb::BundleFileInfo &file) {
        if (made.left) {
            ++left_types[p.asset.resourceType];
            mm::log("OrbiSkate: modmerge: %s: left out: resource %s (type %08X)", list[p.mod]->name.c_str(), p.asset.name.c_str(),
                    static_cast<unsigned>(p.asset.resourceType));
            return false;
        }
        auto copy = std::move(made.asset);
        file = put_made(p, made, copy);
        if (made.texture) ++textures;
        asset = std::move(copy);
        return true;
    };
    const auto take_resource = [&](const Pick &p, fb::BundleAsset &asset, fb::BundleFileInfo &file) {
        Made made;
        make_resource(p, made);
        return put_resource(p, made, asset, file);
    };

    // A mod's own superbundle (a map's level): written whole as a new TOC of the patch, which the PC merge keeps as the
    // mod has it, and registered in layout.toc (mod_merge_layout.cpp). The game finds it by name in the patch layout's
    // superBundles and opens <layer>/<name>.toc (notes/re/mods_new_superbundle.md). Its PC bundles list the game's files
    // in the PC cas by name (EBX, resources) or guid (chunks): each is taken as the PS4 game has it, looked for in every
    // PS4 superbundle; what the PS4 game has not is left out and counted. The mod's own files go through the same
    // conversions as above; the PC resources the PS4 game cannot read (physics, shader block depots) are left out.
    // ponytail: every PS4 manifest is read once per new superbundle (6003 manifests, 125 MiB on 1.29), and a PS4 texture's
    // chunk is found only in its own bundle or TOC or a later one. Index the game's files once if maps get slow or many.
    const auto read_meta = [&](const Bytes &raw) {
        return ndb::read({reinterpret_cast<const unsigned char *>(raw.data()), raw.size()}, "chunkMetadata", nullptr, big_meta);
    };
    std::string index, index_error; // the game index, built at the first custom map
    std::vector<std::pair<std::string, std::string>> registered; // PS4 superbundle name, install chunk name

    // A boot merge keeps a record of each custom map it writes under maps/, by which the next one reuses it (merge.h):
    // <name>.txt: "key <hex>" (the merge, the game, the mod's files, the TOC), "deps <hex>" (map_deps), then its own
    // archives ("archive <install chunk> <index> <folder>") and the mods' files it links ("link <install chunk> <index>
    // <folder> <mod's file>"); <name>.keys: the name keys it looked up (looked), sorted; <name>.guids: its own EBX.
    // ponytail: a reused map adds nothing to pc_textures and whole, which only a map mod's edit to a game superbundle
    // that names the map's own texture would miss; and what carry_ebx's merge_edits reads of dropped is not in deps.
    const auto record_name = [](std::string stem) {
        std::replace(stem.begin(), stem.end(), '/', '_');
        return lower(stem);
    };
    const auto map_key = [&](std::size_t m, const std::string &rel) {
        return sha1_hex(version + "\n" + game_key + "\n" + list[m]->name + "\n" + mod_key(m) + "\n" + rel);
    };
    // What a map takes of the other mods as they are now: the edits of each game EBX it looks up, each script it would take.
    const auto map_deps = [&](const std::vector<std::uint64_t> &keys) {
        const auto looked_up = [&](const std::string &name) {
            return std::binary_search(keys.begin(), keys.end(), static_cast<std::uint64_t>(gix::name_key(name)));
        };
        std::string text;
        for (const auto &[name, edits] : game_edits)
            if (looked_up(name)) {
                text += "ebx " + name + "\n";
                for (const auto &e : edits) text += list[e.mod]->name + " " + mod_key(e.mod) + "\n";
            }
        for (const auto &[name, p] : scripts)
            if (looked_up(name)) text += "script " + name + " " + list[p.mod]->name + " " + mod_key(p.mod) + "\n";
        return sha1_hex(text);
    };
    const auto as_bytes = [](const void *p, std::size_t n) { return std::span{static_cast<const std::byte *>(p), n}; };
    const auto write_record = [&](std::size_t m, const std::string &rel, const std::set<fb::Guid> &guids) {
        std::sort(looked.begin(), looked.end());
        looked.erase(std::unique(looked.begin(), looked.end()), looked.end());
        std::string text = "key " + map_key(m, rel) + "\ndeps " + map_deps(looked) + "\n";
        const auto line = [&](const char *what, const fb::CasIdentifier &id, const std::string &dir) {
            return std::string(what) + " " + std::to_string(id.installChunk) + " " + std::to_string(id.archive) + " " + dir;
        };
        for (const auto &[k, a] : archives)
            if (k.first == owner) text += line("archive", a.id, a.dir) + "\n";
        for (const auto &a : full)
            if (a.owner == owner) text += line("archive", a.id, a.dir) + "\n";
        for (const auto &from : map_links)
            if (const auto &l = linked.at(from)) text += line("link", l->id, l->dir) + " " + from + "\n";
        Bytes g;
        for (const auto &guid : guids) g.insert(g.end(), guid.bytes.begin(), guid.bytes.end());
        const auto at = out + "/maps/" + owner;
        make_dirs(out + "/maps");
        write_file(at + ".keys", as_bytes(looked.data(), looked.size() * sizeof looked[0]));
        write_file(at + ".guids", g);
        write_file(at + ".txt", as_bytes(text.data(), text.size())); // last: no .txt, no record
    };
    // Each map whose record reads as now: its archives and links moved from the last patch at their numbers, its TOC read.
    std::set<std::size_t> reused;
    for (std::size_t i = 0; live.empty() && !reuse.empty() && i < fresh.size(); ++i) {
        const auto &[m, rel] = fresh[i];
        const auto &mod = *list[m];
        const auto stem = rel.substr(0, rel.size() - 4);
        const auto name = record_name(stem), from = reuse + "/maps/" + name;
        if (!file_exists(from + ".txt")) continue;
        bool moving = false;
        try {
            const auto text = read_text(from + ".txt");
            std::vector<std::string> lines;
            for (std::size_t at = 0, end; at < text.size(); at = end + 1) {
                end = text.find('\n', at);
                if (end == std::string::npos) end = text.size();
                lines.push_back(text.substr(at, end - at));
            }
            if (lines.size() < 2 || lines[0] != "key " + map_key(m, rel)) {
                mm::log("OrbiSkate: modmerge: mod %s: new superbundle %s: changed since the last merge", mod.name.c_str(), rel.c_str());
                continue;
            }
            const auto raw_keys = read_file(from + ".keys");
            std::vector<std::uint64_t> keys(raw_keys.size() / sizeof(std::uint64_t));
            std::memcpy(keys.data(), raw_keys.data(), keys.size() * sizeof keys[0]);
            if (lines[1] != "deps " + map_deps(keys)) {
                mm::log("OrbiSkate: modmerge: mod %s: new superbundle %s: the other mods' EBX or scripts it takes changed",
                        mod.name.c_str(), rel.c_str());
                continue;
            }
            struct File {
                bool link;
                fb::CasIdentifier id;
                std::string dir, from;
            };
            std::vector<File> files;
            for (std::size_t k = 2; k < lines.size(); ++k) {
                const auto &l = lines[k];
                if (l.empty()) continue;
                File f{l.starts_with("link "), {true, 0, 0}, {}, {}};
                unsigned long chunk = 0, archive = 0;
                int used = 0;
                if (!(l.starts_with("archive ") || f.link) ||
                    std::sscanf(l.c_str() + (f.link ? 5 : 8), "%lu %lu %n", &chunk, &archive, &used) != 2 || archive == 0 || archive > 0xFFFF)
                    throw std::runtime_error("unreadable record line: " + l);
                f.id = {true, static_cast<std::uint32_t>(chunk), static_cast<std::uint16_t>(archive)};
                const auto rest = l.substr((f.link ? 5 : 8) + static_cast<std::size_t>(used));
                const auto sep = f.link ? rest.find(' ') : std::string::npos;
                f.dir = rest.substr(0, sep);
                if (f.link) f.from = rest.substr(sep + 1);
                if (sep == std::string::npos && f.link) throw std::runtime_error("unreadable record line: " + l);
                if (!game.dirs.contains(f.id.installChunk) || game.dirs.at(f.id.installChunk) != f.dir)
                    throw std::runtime_error("install chunk " + std::to_string(chunk) + " is not in " + f.dir);
                const auto had = f.link && linked.contains(f.from); // another reused map's link too
                if (had && (!linked.at(f.from) || linked.at(f.from)->dir != f.dir || linked.at(f.from)->id.archive != f.id.archive))
                    throw std::runtime_error(f.from + " is linked elsewhere");
                if (had) continue;
                if (!file_exists(cas_path(reuse + "/Gen4b", f.dir, f.id.archive))) throw std::runtime_error("cas file gone");
                if (taken(f.dir, f.id.archive)) throw std::runtime_error("its cas_" + std::to_string(archive) + " is taken");
                files.push_back(std::move(f));
            }
            auto toc = read_file(reuse + "/Gen4b/" + rel);
            const auto doc = fb::read_toc(toc);
            fb::verify_toc(doc);
            const auto raw_guids = read_file(from + ".guids");

            moving = true; // from here on a failure fails the merge: the last patch lost files
            make_dirs(out + "/maps");
            const auto move = [&](const std::string &a, const std::string &b) {
                if (!mm::rename_file(a, b)) throw std::runtime_error("cannot move " + a + " to " + b);
            };
            for (const auto &f : files) {
                make_dirs(out + "/Gen4b/" + f.dir);
                const auto path = cas_path(out + "/Gen4b", f.dir, f.id.archive);
                move(cas_path(reuse + "/Gen4b", f.dir, f.id.archive), path);
                if (f.link) linked[f.from] = Linked{f.id, f.dir};
                else full.push_back(Archive{f.id, f.dir, path, gix::file_size(path), name});
            }
            for (const char *ext : {".keys", ".guids", ".txt"}) move(from + ext, out + "/maps/" + name + ext);
            const auto missing = "/not_on_ps4/" + stem.substr(stem.rfind('/') + 1) + ".txt";
            if (file_exists(reuse + missing)) make_dirs(out + "/not_on_ps4"), mm::rename_file(reuse + missing, out + missing);
            bundle_names[rel].clear();
            for (const auto &b : doc.bundles) bundle_names[rel].push_back(b.name);
            toc_bytes[rel] = std::move(toc);
            touched.insert(rel);
            missing_superbundles.erase(lower(stem));
            for (std::size_t at = 0; at + 16 <= raw_guids.size(); at += 16) {
                fb::Guid g;
                std::memcpy(g.bytes.data(), raw_guids.data() + at, 16);
                added.insert(g);
            }
            registered.emplace_back("Gen4b/" + stem, install_chunk_of(mod.layout.root, stem));
            reused.insert(i);
            mm::log("OrbiSkate: modmerge: mod %s: new superbundle %s taken from the last merge (%zu files)", mod.name.c_str(),
                    rel.c_str(), files.size());
        } catch (const std::exception &e) {
            if (moving) throw;
            mm::log("OrbiSkate: modmerge: mod %s: new superbundle %s: its last merge not reused: %.160s", mod.name.c_str(),
                    rel.c_str(), e.what());
        }
    }
    if (!reused.empty()) mm::progress("maps kept", reused.size(), fresh.size());
    for (std::size_t i = 0; i < fresh.size(); ++i) {
        if (reused.contains(i)) continue;
        // One scan of the game's superbundles per map: a single scan for all of them held what every map takes of
        // the game at once, 76 MiB with 4 maps, and every map then ran out of the merge heap (2026-11-22).
        const auto &[m, rel] = fresh[i];
        const auto &mod = *list[m];
        const auto stem = rel.substr(0, rel.size() - 4);
        const auto sb = "Gen4b/" + stem;
        mm::progress("map:" + mod.name, i + 1, fresh.size());
        // A boot merge writes each map to archives of its own, which the next one can reuse (write_record).
        owner = live.empty() ? record_name(stem) : std::string{};
        looked.clear(), map_links.clear();
        struct Unown {
            std::string &o;
            ~Unown() { o.clear(); }
        } unown{owner};
        // Seconds since the map's start, in its log lines: which of the game scan and the build takes the minutes.
        const auto t0 = std::chrono::steady_clock::now();
        const auto secs = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
        try {
            if (!live.empty() && !superbundle_row(mounted.root, sb))
                throw NeedsRestart(sb + " is a new superbundle the mounted layout.toc does not list");
            const auto toc = fb::read_toc(read_file(mod.win32 + "/" + rel));

            // What its bundles list of the game's, and the file guids of the EBX the mod stores.
            std::set<std::size_t> want_ebx, want_res;
            std::set<fb::Guid> want_chunks, own_guids;
            // Their names, for the log of what the PS4 game has not (the map load crash reads a texture with no data).
            std::map<std::size_t, std::string> ebx_names;
            std::map<std::size_t, std::pair<std::string, std::uint32_t>> res_names;
            for (const auto &b : toc.bundles) {
                const auto region = fb::read_bundle_region(b.region);
                const auto manifest = region_manifest(region, mod.store);
                check_files(region, manifest);
                const auto at = first_file(region);
                const auto ne = manifest.ebx.size(), nr = manifest.resources.size();
                for (std::size_t k = 0; k < ne; ++k) // the mod's own EBX: their file guids come with the copies below
                    if (!region.files[at + k].location.patch) {
                        const auto key = std::hash<std::string>{}(lower(manifest.ebx[k].name));
                        want_ebx.insert(key), ebx_names.emplace(key, manifest.ebx[k].name);
                        want_ebx.insert(std::hash<std::string>{}(lower(gen4b_name(manifest.ebx[k].name))));
                    }
                const auto header_of = [&](std::size_t k) {
                    return region.files[at + ne + k].location.patch && manifest.resources[k].resourceType == tex::resourceType;
                };
                in_order(
                    nr, [&](std::size_t k) { return header_of(k) ? chunk_cost(region.files[at + ne + k]) : 0; },
                    [&](std::size_t k, Made &out) {
                        if (header_of(k)) try {
                            out.data = fb::decode_cas(mod.store.read(region.files[at + ne + k]));
                            if (out.data.size() < tex::headerSize) throw std::runtime_error("texture header is truncated");
                        } catch (const std::exception &e) {
                            out.error = e.what();
                        }
                    },
                    [&](std::size_t k, Made &made) {
                        const auto &asset = manifest.resources[k];
                        if (!region.files[at + ne + k].location.patch) {
                            const auto key = std::hash<std::string>{}(lower(asset.name));
                            want_res.insert(key), res_names.emplace(key, std::pair{asset.name, asset.resourceType});
                            want_res.insert(std::hash<std::string>{}(lower(gen4b_name(asset.name))));
                        } else if (!header_of(k)) return;
                        else if (!made.error.empty())
                            mm::log("OrbiSkate: modmerge: %s: texture %s unreadable: %.120s", mod.name.c_str(), asset.name.c_str(),
                                    made.error.c_str());
                        else {
                            fb::Guid chunk;
                            std::memcpy(chunk.bytes.data(), made.data.data() + 0x28, 16);
                            pc_textures[{m, chunk}] = std::move(made.data);
                        }
                    });
                for (std::size_t k = 0; k < manifest.chunks.size(); ++k)
                    if (!region.files[at + ne + nr + k].location.patch) want_chunks.insert(manifest.chunks[k].guid);
            }
            for (const auto &c : toc.chunks) {
                if (c.removed) continue;
                if (!c.location.patch) want_chunks.insert(c.guid);
                else if (const auto h = pc_textures.find({m, c.guid}); h != pc_textures.end() && h->second[0x1f] != std::byte{0})
                    whole.emplace(std::pair{m, c.guid}, c);
            }

            // The PS4 game's copies, from the game index.
            if (index.empty() && index_error.empty()) try {
                index = gix::ready(mods, data, game.root, base);
            } catch (const std::exception &e) {
                index_error = e.what();
                mm::log("OrbiSkate: modmerge: game index: %.200s", e.what());
            }
            if (index.empty()) throw std::runtime_error("no game index: " + index_error);
            auto taken = gix::take(index, mods, base, want_ebx, want_res, want_chunks);
            auto &base_ebx = taken.ebx, &base_res = taken.res;
            auto &base_chunks = taken.chunks;
            const auto &base_toc = taken.toc;
            const auto &meta_root = taken.meta_root;
            // The PS4 shader bytecode by the guid its name ends with (shaders/bytecode/<guid>).
            std::map<std::string, const BaseFile *> bytecode_by_guid;
            for (const auto &f : taken.bytecode)
                if (const auto s = f.asset.name.rfind('/'); s != std::string::npos) bytecode_by_guid.emplace(lower(f.asset.name.substr(s + 1)), &f);
            // The PS4 copy of a game file a bundle lists: under its own name, else under its PS4 platform name, which then
            // names it in the bundle. Without it the map's terrain had no streaming tree (terrain.streamingtree_win32) and
            // the game crashed creating its terrain entity (bedroom, 2026-11-24, notes/re/mods_custom_map_terrain.md).
            const auto base_of = [](auto &base, std::string &name) {
                auto f = base.find(std::hash<std::string>{}(lower(name)));
                if (f == base.end()) {
                    auto ps4 = gen4b_name(name);
                    if ((f = base.find(std::hash<std::string>{}(lower(ps4)))) != base.end()) name = std::move(ps4);
                }
                return f;
            };
            mm::log("OrbiSkate: modmerge: mod %s: %s: the PS4 game has %zu of the %zu EBX, %zu of the %zu resources and %zu "
                    "of the %zu chunks it lists of the game's (%zu PS4 TOCs or bundles unreadable), read in %.1f s", mod.name.c_str(),
                    rel.c_str(), base_ebx.size(), ebx_names.size(), base_res.size(), res_names.size(),
                    base_chunks.size() + base_toc.size(), want_chunks.size(), taken.unread, secs());
            // What the PS4 game has not goes to <out>/not_on_ps4/<map>.txt in one write: a log line each (about 2150
            // per map, 1932 of them the same ANT definitions) cost about 19 s per map (orbiskate.log 2026-12-13).
            std::string missing;
            std::size_t missing_ebx = 0, missing_res = 0, missing_chunks = 0;
            for (auto [key, name] : ebx_names)
                if (base_of(base_ebx, name) == base_ebx.end()) missing += "EBX " + name + "\n", ++missing_ebx;
            for (auto [key, r] : res_names) // a PC depot the map phase swaps for its PS4 one (depot_prefix) is not lost
                if (base_of(base_res, r.first) == base_res.end() &&
                    !(r.second == shaderBlockDepotType && taken.depots.contains(depot_prefix(gen4b_name(r.first))))) {
                    char type[24];
                    std::snprintf(type, sizeof type, " (type %08X)\n", static_cast<unsigned>(r.second));
                    missing += "resource " + r.first + type, ++missing_res;
                }
            for (const auto &g : want_chunks)
                if (!base_chunks.contains(g) && !base_toc.contains(g)) missing += "chunk " + g.string() + "\n", ++missing_chunks;
            const auto missing_file = out + "/not_on_ps4/" + stem.substr(stem.rfind('/') + 1) + ".txt";
            try {
                make_dirs(out + "/not_on_ps4");
                write_file(missing_file, {reinterpret_cast<const std::byte *>(missing.data()), missing.size()});
            } catch (const std::exception &e) {
                mm::log("OrbiSkate: modmerge: %s: %.160s", mod.name.c_str(), e.what());
            }
            mm::log("OrbiSkate: modmerge: %s: not on PS4: %zu EBX, %zu resources, %zu chunks, listed in %s", mod.name.c_str(),
                    missing_ebx, missing_res, missing_chunks, missing_file.c_str());
            want_ebx.clear(), want_res.clear(), want_chunks.clear();
            ebx_names.clear(), res_names.clear();
            log_heap("after the game's files of the map", toc_bytes);

            // Its bundles, as the PS4 game reads them.
            Counts mine, theirs, lost;
            std::vector<fb::TocBundle> bundles;
            // A bundle chunk made whole from its source (a streaming texture's TOC chunk, or a chunk from offset 0): the
            // source and where it went. Its TOC chunk, the same bytes, points there instead of being made and written again
            // (Skate3Improved: 39817 TOC chunks, 593 s on the console after its bundles, 2026-11-23).
            std::map<fb::Guid, std::pair<fb::BundleFileInfo, fb::BundleFileInfo>> shared;
            std::size_t reused = 0;
            // A bundle chunk another of its bundles already wrote, by what it is made from (a whole texture: its guid; else
            // its source and logicalOffset): that copy, its manifest entry, and whether it is whole. Each is made and
            // written once (Republique: 7.0 of its 8.0 GiB were the same whole textures again, one per bundle, 2026-12-13).
            using CopyKey = std::tuple<fb::Guid, fb::CasIdentifier, std::uint32_t, std::uint32_t, std::uint32_t>;
            struct Copy { fb::BundleFileInfo file; fb::BundleAsset asset; bool whole; };
            std::map<CopyKey, Copy> copies;
            std::size_t again = 0;
            std::set<std::size_t> defs_out; // the ANT definitions its bundles list, by name key
            for (const auto &b : toc.bundles) {
                std::size_t pc_defs = 0; // the PC ANT definitions this bundle lists that the PS4 game has not
                auto region = fb::read_bundle_region(b.region);
                auto manifest = region_manifest(region, mod.store);
                check_files(region, manifest);
                const auto at = first_file(region);
                const auto ne = manifest.ebx.size(), nr = manifest.resources.size();
                fb::BinaryBundle out_manifest;
                std::vector<fb::BundleFileInfo> E, R, C;
                // Skate3 hang fix: a present emitter graph this bundle carries (clone source) and the lost emitter graphs
                // the map imports by guid. Collected in the commit callback, injected after it. notes/re/hang_watchdog.md
                std::optional<fb::BundleFileInfo> eg_clone_source;
                struct LostEg { std::string name; fb::Guid guid; fb::BundleFileInfo file; };
                std::vector<LostEg> lost_egs;
                const auto patch = [&](std::size_t k) { return region.files[at + k].location.patch; };
                in_order(
                    ne, [&](std::size_t k) { return patch(k) ? chunk_cost(region.files[at + k]) : 0; },
                    [&](std::size_t k, Made &out) {
                        if (patch(k)) make_ebx(mod.store, region.files[at + k], out);
                    },
                    [&](std::size_t k, Made &made) {
                        const auto &file = region.files[at + k];
                        auto &asset = manifest.ebx[k];
                        if (made.guid) own_guids.insert(*made.guid);
                        if (file.location.patch) {
                            try {
                                if (!made.error.empty()) throw std::runtime_error(made.error);
                                if (made.repaired)
                                    mm::log("OrbiSkate: modmerge: %s: %zu type references on another fixup's slot removed",
                                            asset.name.c_str(), made.repaired);
                                fb::BundleAsset copy{fb::AssetKind::ebx, asset.name};
                                E.push_back(put_made({m, {}, file, k, {}}, made, copy));
                                out_manifest.ebx.push_back(std::move(copy));
                                ++mine.ebx;
                            } catch (const std::exception &e) {
                                mm::log("OrbiSkate: modmerge: %s: EBX %s: %.160s, left out", mod.name.c_str(), asset.name.c_str(),
                                        e.what());
                            }
                        } else if (const auto f = base_of(base_ebx, asset.name); f != base_ebx.end()) {
                            if (ant_definition(asset.name)) defs_out.insert(gix::name_key(asset.name));
                            // A present emitter graph the map carries is the only reachable clone source (the game index
                            // is hash-keyed, so an arbitrary present one cannot be found by name). notes/re/hang_watchdog.md
                            if (!eg_clone_source && lower(asset.name).find("emittergraph") != std::string::npos)
                                eg_clone_source = f->second.file;
                            auto copy = f->second.asset;
                            copy.name = std::move(asset.name);
                            const auto *carried = carry_ebx(copy, f->second.file);
                            E.push_back(carried ? *carried : f->second.file);
                            out_manifest.ebx.push_back(std::move(copy));
                            ++theirs.ebx;
                        } else {
                            ++lost.ebx, pc_defs += ant_definition(asset.name);
                            // The dangling import the Skate3 sim loop blocks on (hang_watchdog.md): a substitute is injected
                            // after the commit callback so the import resolves to a valid partition.
                            if (lower(asset.name).find("emittergraph") != std::string::npos)
                                lost_egs.push_back({asset.name, asset.guid, file});
                        }
                    });
                // Skate3 hang fix: make each lost emitter graph import resolve. Clone the present emitter graph this bundle
                // carries, rewrite its fileGuid to the one the map imports, and inject it under the lost name. The game
                // loads a valid (wrong) effect instead of blocking the sim loop. Only runs on a bundle with a lost emitter
                // graph (Skate3 alone); any failure leaves it dangling, as before. notes/re/hang_watchdog.md
                for (const auto &lost : lost_egs) {
                    if (!eg_clone_source) {
                        mm::log("OrbiSkate: modmerge: %s: no clone source for lost emitter graph %s, left dangling",
                                mod.name.c_str(), lost.name.c_str());
                        continue;
                    }
                    try {
                        auto doc = fb::ebx::read_document(fb::decode_cas(base.read(*eg_clone_source)));
                        doc.fileGuid = lost.guid;
                        fb::BundleAsset asset{fb::AssetKind::ebx, lost.name};
                        asset.guid = lost.guid;
                        E.push_back(store_copy({m, {fb::AssetKind::ebx, lost.name}, lost.file, 0, {}},
                                               fb::ebx::write_document(doc), asset));
                        out_manifest.ebx.push_back(std::move(asset));
                        ++theirs.ebx;
                        mm::log("OrbiSkate: modmerge: %s: injected a substitute emitter graph for %s (hang fix)",
                                mod.name.c_str(), lost.name.c_str());
                    } catch (const std::exception &e) {
                        mm::log("OrbiSkate: modmerge: %s: substitute for %s failed: %.160s, left dangling", mod.name.c_str(),
                                lost.name.c_str(), e.what());
                    }
                }
                // In place of its PC ANT definitions, every PS4 one its map does not list yet (see ant_definition).
                if (pc_defs) {
                    std::size_t added = 0;
                    for (const auto &d : taken.ant_defs)
                        if (defs_out.insert(gix::name_key(d.asset.name)).second) {
                            E.push_back(d.file);
                            out_manifest.ebx.push_back(d.asset);
                            ++theirs.ebx, ++added;
                        }
                    mm::log("OrbiSkate: modmerge: %s: bundle %s: %zu PS4 ANT definitions added in place of %zu PC ones (the PS4 "
                            "game has %zu)", mod.name.c_str(), b.name.c_str(), added, pc_defs, taken.ant_defs.size());
                }
                std::vector<fb::Guid> ps4_res_chunks; // the geometry chunks of the PS4 textures and meshes this bundle takes
                std::vector<fb::BundleFileInfo> graphs; // the PS4 emitter graphs it takes
                std::set<std::string> bytecode;         // the PS4 shader bytecode it takes, lower-case names
                std::size_t pc_depots = 0, ps4_depots = 0; // the game's PC depots it lists that the PS4 game has not; their PS4 ones
                const auto res_file = [&](std::size_t k) -> const fb::BundleFileInfo & { return region.files[at + ne + k]; };
                // The game's script a mod changes, listed by this bundle: the mod's version (see scripts); false keeps the game's.
                const auto carry_script = [&](fb::BundleAsset &asset) {
                    if (asset.resourceType == luaScriptType) looked.push_back(gix::name_key(asset.name));
                    const auto s = asset.resourceType == luaScriptType ? scripts.find(lower(asset.name)) : scripts.end();
                    if (s == scripts.end() || s->second.asset.resourceId != asset.resourceId) return false;
                    try {
                        fb::BundleAsset copy;
                        fb::BundleFileInfo stored;
                        if (!take_resource(s->second, copy, stored)) return false;
                        copy.name = std::move(asset.name);
                        R.push_back(stored);
                        out_manifest.resources.push_back(std::move(copy));
                        ++theirs.resources;
                        mm::log("OrbiSkate: modmerge: %s: bundle %s: script %s from %s", mod.name.c_str(), b.name.c_str(),
                                s->first.c_str(), list[s->second.mod]->name.c_str());
                        return true;
                    } catch (const std::exception &e) {
                        mm::log("OrbiSkate: modmerge: %s: script %s from %s: %.160s, the game's kept", mod.name.c_str(),
                                s->first.c_str(), list[s->second.mod]->name.c_str(), e.what());
                        return false;
                    }
                };
                in_order(
                    nr, [&](std::size_t k) { return res_file(k).location.patch ? chunk_cost(res_file(k)) : 0; },
                    [&](std::size_t k, Made &out) {
                        if (res_file(k).location.patch) make_resource({m, manifest.resources[k], res_file(k), k, {}}, out);
                    },
                    [&](std::size_t k, Made &made) {
                        const auto &file = res_file(k);
                        auto &asset = manifest.resources[k];
                        if (file.location.patch) {
                            try {
                                fb::BundleAsset copy;
                                fb::BundleFileInfo stored;
                                if (!put_resource({m, asset, file, k, {}}, made, copy, stored)) return;
                                R.push_back(stored);
                                out_manifest.resources.push_back(std::move(copy));
                                ++mine.resources;
                            } catch (const std::exception &e) {
                                mm::log("OrbiSkate: modmerge: %s: resource %s: %.160s, left out", mod.name.c_str(),
                                        asset.name.c_str(), e.what());
                            }
                        } else if (carry_script(asset)) {
                        } else if (const auto f = base_of(base_res, asset.name); f != base_res.end()) {
                            auto copy = f->second.asset;
                            copy.name = std::move(asset.name);
                            if (copy.resourceType == shaderBytecodeType) bytecode.insert(lower(copy.name));
                            if (copy.resourceType == emitterGraphType) graphs.push_back(f->second.file);
                            R.push_back(f->second.file);
                            out_manifest.resources.push_back(std::move(copy));
                            if (f->second.texture) ps4_res_chunks.push_back(f->second.chunk);
                            if (const auto mc = taken.res_mesh_chunks.find(f->first); mc != taken.res_mesh_chunks.end())
                                ps4_res_chunks.insert(ps4_res_chunks.end(), mc->second.begin(), mc->second.end());
                            ++theirs.resources;
                        } else if (const auto d = asset.resourceType == shaderBlockDepotType
                                                      ? taken.depots.find(depot_prefix(gen4b_name(asset.name)))
                                                      : taken.depots.end();
                                   d != taken.depots.end()) {
                            // The PS4 depot of the same shader states, under its PS4 name (see depot_prefix).
                            R.push_back(d->second.file);
                            out_manifest.resources.push_back(d->second.asset);
                            ++theirs.resources, ++pc_depots, ++ps4_depots;
                        } else
                            ++lost.resources, pc_depots += asset.resourceType == shaderBlockDepotType;
                    });
                if (pc_depots)
                    mm::log("OrbiSkate: modmerge: %s: bundle %s: %zu PS4 shader block depots added in place of %zu PC ones",
                            mod.name.c_str(), b.name.c_str(), ps4_depots, pc_depots);
                // The PS4 bytecode of the PS4 emitter graphs it takes, which its PC bundle names under PC guids. An emitter
                // graph's payload holds its bytecode guids ({guid16, u32} entries, notes/re/mods_custom_map_shaders.md): it is
                // scanned for any PS4 bytecode guid, in both byte orders. Every PS4 bytecode (15662) in each such bundle ran
                // the merge heap out (bedroom, 2026-11-24).
                std::size_t added = 0, blind = 0;
                for (const auto &g : graphs) {
                    std::size_t named = 0;
                    try {
                        const auto bytes = fb::decode_cas(base.read(g));
                        for (std::size_t at = 0; at + 16 <= bytes.size(); ++at) {
                            fb::Guid id;
                            std::memcpy(id.bytes.data(), bytes.data() + at, 16);
                            auto swapped = id; // the other order: string() swaps the first three fields
                            std::reverse(swapped.bytes.begin(), swapped.bytes.begin() + 4);
                            std::swap(swapped.bytes[4], swapped.bytes[5]), std::swap(swapped.bytes[6], swapped.bytes[7]);
                            for (const auto *guid : {&id, &swapped}) {
                                const auto f = bytecode_by_guid.find(guid->string());
                                if (f == bytecode_by_guid.end()) continue;
                                ++named;
                                if (bytecode.insert(lower(f->second->asset.name)).second) {
                                    R.push_back(f->second->file);
                                    out_manifest.resources.push_back(f->second->asset);
                                    ++added, ++theirs.resources;
                                }
                            }
                        }
                    } catch (const std::exception &e) {
                        mm::log("OrbiSkate: modmerge: %s: bundle %s: a PS4 emitter graph: %.160s", mod.name.c_str(), b.name.c_str(), e.what());
                    }
                    blind += named == 0;
                }
                if (added || blind)
                    mm::log("OrbiSkate: modmerge: %s: bundle %s: %zu PS4 emitter graphs, %zu PS4 bytecode added, %zu graphs naming none",
                            mod.name.c_str(), b.name.c_str(), graphs.size(), added, blind);
                // Chunks, and their chunkMetadata entries (one per chunk, in the same order).
                ndb::Node meta, out_meta = meta_root;
                if (!manifest.chunkMetadata.empty()) {
                    meta = read_meta(manifest.chunkMetadata);
                    if (meta.children.size() != manifest.chunks.size())
                        throw std::runtime_error("bundle " + b.name + ": chunkMetadata does not hold one entry per chunk");
                    auto entries = std::move(meta.children); // out_meta copies the root, not its entries
                    out_meta = meta;
                    meta.children = std::move(entries);
                } else if (!manifest.chunks.empty())
                    throw std::runtime_error("bundle " + b.name + " has chunks and no chunkMetadata");
                std::set<fb::Guid> have;
                const auto chunk_file = [&](std::size_t k) -> const fb::BundleFileInfo & { return region.files[at + ne + nr + k]; };
                const auto copy_key = [&](std::size_t k) {
                    const auto &a = manifest.chunks[k];
                    if (whole.contains({m, a.guid})) return CopyKey{a.guid, {}, 0, 0, 0};
                    const auto &f = chunk_file(k);
                    return CopyKey{a.guid, f.location, f.offset, f.size, a.logicalOffset};
                };
                // The chunks not made here: an earlier bundle, or an earlier entry of this one, makes the same.
                std::vector<char> copied(manifest.chunks.size());
                {
                    std::set<CopyKey> here;
                    for (std::size_t k = 0; k < copied.size(); ++k)
                        if (chunk_file(k).location.patch) {
                            const auto key = copy_key(k);
                            copied[k] = copies.contains(key) || !here.insert(key).second;
                        }
                }
                const auto first_mip_zero = [](ndb::Node &entry) {
                    auto *e = entry.field("meta");
                    if (auto *mip = e ? e->field("firstMip") : nullptr) mip->owned.assign(4, 0);
                };
                in_order(
                    manifest.chunks.size(),
                    [&](std::size_t k) {
                        return chunk_file(k).location.patch && !copied[k] ? bundle_chunk_cost(m, manifest.chunks[k], chunk_file(k)) : 0;
                    },
                    [&](std::size_t k, Made &out) {
                        if (chunk_file(k).location.patch && !copied[k])
                            make_chunk({m, manifest.chunks[k], chunk_file(k), k, {}}, false, out);
                    },
                    [&](std::size_t k, Made &made) {
                        const auto &file = chunk_file(k);
                        const auto &g = manifest.chunks[k].guid;
                        if (file.location.patch && copied[k]) {
                            const auto c = copies.find(copy_key(k));
                            if (c == copies.end()) return; // its first copy was left out, logged there
                            auto entry = std::move(meta.children[k]);
                            if (c->second.whole) first_mip_zero(entry);
                            C.push_back(c->second.file);
                            out_manifest.chunks.push_back(c->second.asset);
                            out_meta.children.push_back(std::move(entry));
                            have.insert(g);
                            ++mine.chunks, ++again;
                            return;
                        }
                        if (file.location.patch) {
                            try {
                                const Pick p{m, manifest.chunks[k], file, k, {}};
                                auto entry = std::move(meta.children[k]); // each entry is used once
                                auto asset = std::move(made.asset);
                                C.push_back(put_made(p, made, asset));
                                if (made.whole) {
                                    const auto &w = whole.at({m, g});
                                    shared.emplace(g, std::pair{fb::BundleFileInfo{w.location, w.offset, w.size}, C.back()});
                                } else if (p.asset.logicalOffset == 0)
                                    shared.emplace(g, std::pair{file, C.back()});
                                if (made.whole) first_mip_zero(entry);
                                copies.emplace(copy_key(k), Copy{C.back(), asset, made.whole});
                                out_manifest.chunks.push_back(std::move(asset));
                                out_meta.children.push_back(std::move(entry));
                                have.insert(g);
                                ++mine.chunks;
                            } catch (const std::exception &e) {
                                // the sizes tell a texture too big for the flexible memory left from a window too full
                                mm::log("OrbiSkate: modmerge: %s: chunk %s (stored %u, logical %u+%u%s): %.160s, left out",
                                        mod.name.c_str(), g.string().c_str(), static_cast<unsigned>(file.size),
                                        static_cast<unsigned>(manifest.chunks[k].logicalOffset),
                                        static_cast<unsigned>(manifest.chunks[k].logicalSize),
                                        whole.contains({m, g}) ? ", whole" : "", e.what());
                            }
                            return;
                        }
                        if (const auto f = base_chunks.find(g); f != base_chunks.end()) {
                            if (!have.insert(g).second) return;
                            C.push_back(f->second.file);
                            out_manifest.chunks.push_back(f->second.asset);
                            out_meta.children.push_back(f->second.entry);
                            ++theirs.chunks;
                        } else if (!base_toc.contains(g)) // a TOC chunk on PS4 only: the TOC gets it below
                            ++lost.chunks;
                    });
                for (const auto &g : ps4_res_chunks)
                    if (const auto f = base_chunks.find(g); f != base_chunks.end() && have.insert(g).second) {
                        C.push_back(f->second.file);
                        out_manifest.chunks.push_back(f->second.asset);
                        out_meta.children.push_back(f->second.entry);
                        ++theirs.chunks;
                    }
                if (!out_manifest.chunks.empty()) {
                    if (!out_meta.type) throw std::runtime_error("bundle " + b.name + ": no chunkMetadata to give its chunks");
                    const auto written = ndb::write(out_meta);
                    out_meta = {};
                    out_manifest.chunkMetadata.assign(reinterpret_cast<const std::byte *>(written.data()),
                                                      reinterpret_cast<const std::byte *>(written.data()) + written.size());
                }
                // Freed before the new manifest is written: the level's main bundle held them all at once, 25 MiB of the
                // merge heap's 91 MiB peak (Skate3Improved, 2026-11-23).
                meta = {}, manifest = {};
                const auto bytes = fb::write_binary_bundle(out_manifest);
                std::vector<fb::BundleFileInfo> files;
                Bytes inline_manifest;
                if (region.inlineManifest.empty()) files.push_back(archive_for(region.files[0].location.installChunk, bytes.size()).put(bytes));
                else inline_manifest = bytes;
                for (const auto *kind : {&E, &R, &C}) files.insert(files.end(), kind->begin(), kind->end());
                check_files({files, inline_manifest}, out_manifest);
                bundles.push_back({ps4_bundle(b.name), fb::write_bundle_region(files, inline_manifest)});
                ++mine.bundles;
            }
            log_heap("after the map's bundles", toc_bytes);
            base_ebx.clear(), base_res.clear(), base_chunks.clear();

            // Its own chunks (a texture's whole data), and the game's it lists as the PS4 game has them.
            std::vector<fb::TocChunk> chunks;
            std::set<fb::Guid> seen;
            const auto toc_pick = [&](const fb::TocChunk &c) {
                return Pick{m, {fb::AssetKind::chunk, {}, {}, c.guid}, {c.location, c.offset, c.size}, 0, {}};
            };
            const auto shared_of = [&](const fb::TocChunk &c) -> const fb::BundleFileInfo * {
                const auto s = shared.find(c.guid);
                if (s == shared.end()) return nullptr;
                const auto &[from, to] = s->second;
                return from.location == c.location && from.offset == c.offset && from.size == c.size ? &to : nullptr;
            };
            const auto to_make = [&](const fb::TocChunk &c) { return !c.removed && c.location.patch && !shared_of(c); };
            in_order(
                toc.chunks.size(),
                [&](std::size_t k) { return to_make(toc.chunks[k]) ? chunk_cost(toc_pick(toc.chunks[k]).file) : 0; },
                [&](std::size_t k, Made &out) {
                    if (to_make(toc.chunks[k])) make_chunk(toc_pick(toc.chunks[k]), true, out);
                },
                [&](std::size_t k, Made &made) {
                    const auto &c = toc.chunks[k];
                    if (c.removed || !seen.insert(c.guid).second) return;
                    if (!c.location.patch) {
                        if (const auto f = base_toc.find(c.guid); f != base_toc.end()) chunks.push_back(f->second), ++theirs.toc_chunks;
                        else ++lost.toc_chunks;
                        return;
                    }
                    if (const auto *to = shared_of(c)) {
                        chunks.push_back({c.guid, to->location, to->offset, to->size, false});
                        ++mine.toc_chunks, ++reused;
                        return;
                    }
                    try {
                        const auto file = put_made_toc(c, made);
                        chunks.push_back({c.guid, file.location, file.offset, file.size, false});
                        ++mine.toc_chunks;
                    } catch (const std::exception &e) {
                        mm::log("OrbiSkate: modmerge: %s: TOC chunk %s: %.160s, left out", mod.name.c_str(), c.guid.string().c_str(),
                                e.what());
                    }
                });
            for (const auto &[g, c] : base_toc) // the chunks of the PS4 textures taken
                if (seen.insert(g).second) chunks.push_back(c), ++theirs.toc_chunks;

            // flags 0: the whole superbundle, the engine looks in no lower layer for it (0x7CB8A60, (flags & 3) == 0).
            log_heap("after the map's TOC chunks", toc_bytes);
            auto bytes = fb::write_patch_toc(bundles, chunks, 0);
            const auto doc = fb::read_toc(bytes);
            fb::verify_toc(doc);
            bundle_names[rel].clear();
            for (const auto &b : doc.bundles) bundle_names[rel].push_back(b.name);
            toc_bytes[rel] = std::move(bytes);
            touched.insert(rel);
            missing_superbundles.erase(lower(stem));
            added.insert(own_guids.begin(), own_guids.end());
            registered.emplace_back(sb, install_chunk_of(mod.layout.root, stem));
            if (!owner.empty()) try {
                write_record(m, rel, own_guids);
            } catch (const std::exception &e) {
                mm::log("OrbiSkate: modmerge: %s: no record for the next merge: %.160s", sb.c_str(), e.what());
            }
            mm::log("OrbiSkate: modmerge: mod %s: new superbundle %s: %zu bundles; its own %zu EBX, %zu resources, %zu chunks "
                    "(%zu of them another bundle's copy) and %zu TOC chunks (%zu of them its bundle chunks'); the game's %zu EBX, %zu resources, %zu chunks and %zu TOC chunks; left out (not on "
                    "PS4): %zu EBX, %zu resources, %zu chunks and %zu TOC chunks; done at %.1f s", mod.name.c_str(), sb.c_str(),
                    mine.bundles, mine.ebx, mine.resources, mine.chunks, again, mine.toc_chunks, reused, theirs.ebx, theirs.resources,
                    theirs.chunks, theirs.toc_chunks, lost.ebx, lost.resources, lost.chunks, lost.toc_chunks, secs());
        } catch (const NeedsRestart &) {
            throw;
        } catch (const std::exception &e) {
            mm::log("OrbiSkate: modmerge: mod %s: new superbundle %s: %.160s, left out", mod.name.c_str(), rel.c_str(), e.what());
        }
    }
    if (!game_edits.empty())
        mm::log("OrbiSkate: modmerge: custom maps: %zu of their bundles' game EBX are the mods' copies (%zu EBX the mods change)",
                carried_count, game_edits.size());
    fresh.clear();

    for (auto &[rel, bundles] : targets) {
        auto &toc = toc_bytes[rel];
        const auto base_toc = fb::read_toc(toc); // the regions as the game has them, before set_region appends
        for (auto &[name, t] : bundles) {
            struct Release {
                Target &t;
                ~Release() { t.region = {}, t.manifest = {}; }
            } release{t};
            try {
                t.region = fb::read_bundle_region(base_toc.bundles[t.index].region);
                t.manifest = region_manifest(t.region, base);
            } catch (const std::exception &e) {
                mm::log("OrbiSkate: modmerge: %s: bundle %s: %.160s, left as the game has it", rel.c_str(), name.c_str(),
                        e.what());
                continue;
            }
            const auto at = first_file(t.region);
            std::size_t done = 0;
            for (auto &[k, list_of] : t.edits) {
                auto &asset = t.manifest.ebx[k];
                try {
                    auto &file = t.region.files[at + k];
                    const auto merged = merge_edits(asset.name, file, list_of, &added);
                    if (!merged) continue;
                    const auto stored = fb::encode_cas(*merged);
                    file = archive_for(file.location.installChunk, stored.size()).put(stored);
                    asset.sha1 = sha1(stored);
                    asset.originalSize = merged->size();
                    ++done;
                    ++merged_ebx;
                } catch (const std::exception &e) {
                    mm::log("OrbiSkate: modmerge: %s: %.160s, left as the game has it", asset.name.c_str(), e.what());
                }
            }

            // The region's files, split by kind: the mods' assets go at the end of their kind.
            const auto ne = t.manifest.ebx.size(), nr = t.manifest.resources.size();
            const auto from = t.region.files.begin();
            std::vector<fb::BundleFileInfo> E(from + at, from + at + ne), R(from + at + ne, from + at + ne + nr),
                C(from + at + ne + nr, t.region.files.end());

            for (const auto &[ebx_name, p] : t.added_ebx) {
                try {
                    const auto bytes = repaired(fb::decode_cas(list[p.mod]->store.read(p.file)), ebx_name);
                    const auto doc = fb::ebx::read_document(bytes);
                    std::size_t foreign = 0;
                    for (const auto &i : doc.imports) foreign += dropped.contains(i.fileGuid);
                    const auto missing = missing_refs(doc, dropped, missing_superbundles);
                    if (foreign || missing) {
                        mm::log("OrbiSkate: modmerge: %s: added EBX %s names %zu files or superbundles the PS4 game does not "
                                "have, left out", list[p.mod]->name.c_str(), ebx_name.c_str(), foreign + missing);
                        continue;
                    }
                    fb::BundleAsset asset{fb::AssetKind::ebx, ebx_name};
                    E.push_back(store_copy(p, bytes, asset));
                    t.manifest.ebx.push_back(std::move(asset));
                    ++done;
                    ++new_ebx;
                } catch (const std::exception &e) {
                    mm::log("OrbiSkate: modmerge: %s: added EBX %s: %.160s, left out", list[p.mod]->name.c_str(),
                            ebx_name.c_str(), e.what());
                }
            }
            if (const auto d = donors.find(rel); d != donors.end())
                for (const auto h : t.borrow)
                    if (const auto f = d->second.find(h); f != d->second.end()) {
                        t.manifest.ebx.push_back(f->second.first);
                        E.push_back(f->second.second);
                        ++done;
                        ++borrowed_ebx;
                    }

            for (const auto &[k, p] : t.resources) {
                try {
                    if (take_resource(p, t.manifest.resources[k], R[k])) ++done;
                } catch (const std::exception &e) {
                    mm::log("OrbiSkate: modmerge: %s: resource %s: %.160s, left as the game has it",
                            list[p.mod]->name.c_str(), p.asset.name.c_str(), e.what());
                }
            }
            for (const auto &p : t.added_resources) {
                try {
                    fb::BundleAsset asset;
                    fb::BundleFileInfo file;
                    if (!take_resource(p, asset, file)) continue;
                    R.push_back(file);
                    t.manifest.resources.push_back(std::move(asset));
                    ++done;
                    ++new_resources;
                } catch (const std::exception &e) {
                    mm::log("OrbiSkate: modmerge: %s: added resource %s: %.160s, left out", list[p.mod]->name.c_str(),
                            p.asset.name.c_str(), e.what());
                }
            }
            // The character bundle-reference table: each cosmetic mod registers its presets in it.
            for (const auto &[k, picks] : t.tables) {
                auto &asset = t.manifest.resources[k];
                try {
                    const auto stock = fb::decode_cas(base.read(R[k]));
                    std::vector<Bytes> bytes;
                    std::vector<fb::bundle_ref::Table> tables;
                    for (auto p = picks.rbegin(); p != picks.rend(); ++p) bytes.push_back(fb::decode_cas(list[p->mod]->store.read(p->file)));
                    for (std::size_t i = 0; i < bytes.size(); ++i) tables.push_back({bytes[i], picks[picks.size() - 1 - i].asset.resourceMeta});
                    const auto table = fb::bundle_ref::merge({stock, asset.resourceMeta}, tables);
                    mm::log("OrbiSkate: modmerge: %s (%zu mods): %zu presets added, %zu disagreed, %zu under their full path "
                            "only", asset.name.c_str(), picks.size(), table.added, table.conflicts, table.shadowed.size());
                    if (!table.added) continue;
                    auto copy = asset;
                    copy.resourceMeta = table.resourceMeta;
                    R[k] = store_copy(picks.front(), table.resource, copy);
                    asset = std::move(copy);
                    ++done;
                } catch (const std::exception &e) {
                    mm::log("OrbiSkate: modmerge: %s: %.160s, left as the game has it", asset.name.c_str(), e.what());
                }
            }
            // The level's shader states: a custom map adds one per shader of its own, which the PS4 game lacks.
            if (!t.shader_states.empty()) {
                try {
                    std::size_t db = R.size(), lookup = R.size();
                    for (std::size_t k = 0; k < t.manifest.resources.size(); ++k) {
                        const auto &n = t.manifest.resources[k].name;
                        if (fb::shader_state::is_db(n)) db = k;
                        else if (fb::shader_state::is_lookup(n)) lookup = k;
                    }
                    if (db == R.size() || lookup == R.size())
                        throw std::runtime_error("the PS4 bundle has no shader state database and lookup table");
                    std::map<std::size_t, std::pair<const Pick *, const Pick *>> by_mod;
                    for (const auto &p : t.shader_states)
                        (fb::shader_state::is_db(lower(p.asset.name)) ? by_mod[p.mod].first : by_mod[p.mod].second) = &p;
                    auto &db_asset = t.manifest.resources[db];
                    fb::shader_state::Merger merger({fb::decode_cas(base.read(R[db])), db_asset.resourceMeta,
                                                     fb::decode_cas(base.read(R[lookup]))});
                    const Pick *first = nullptr;
                    for (const auto &[mod, pair] : by_mod) {
                        const auto &who = list[mod]->name;
                        if (!pair.first || !pair.second) {
                            mm::log("OrbiSkate: modmerge: %s: shader state database or lookup table without the other, "
                                    "left out", who.c_str());
                            continue;
                        }
                        fb::shader_state::Added e;
                        try {
                            e = merger.add({fb::decode_cas(list[mod]->store.read(pair.first->file)),
                                            pair.first->asset.resourceMeta,
                                            fb::decode_cas(list[mod]->store.read(pair.second->file))});
                        } catch (const std::exception &x) {
                            mm::log("OrbiSkate: modmerge: %s: shader states: %.160s, left out", who.c_str(), x.what());
                            continue;
                        }
                        if (e.added && !first) first = pair.first;
                        std::size_t untranslated = 0;
                        std::string lists;
                        for (const auto &[items, n] : e.untranslated) {
                            untranslated += n;
                            if (lists.size() > 300) continue;
                            lists += " " + std::to_string(n) + "x[";
                            for (std::size_t j = 0; j < items.size(); ++j) lists += (j ? " " : "") + std::to_string(items[j]);
                            lists += "]";
                        }
                        mm::log("OrbiSkate: modmerge: %s: shader states: %zu the PS4 game lacks, %zu added, %zu already "
                                "added (%zu disagreed), left out %zu (item lists) + %zu (lookup values)",
                                who.c_str(), e.own, e.added, e.already, e.conflicts, untranslated, e.no_lookup);
                        if (!lists.empty())
                            mm::log("OrbiSkate: modmerge: %s: shader states left out, by PC item list:%.320s", who.c_str(),
                                    lists.c_str());
                    }
                    if (first) {
                        Bytes db_bytes, db_meta, lookup_bytes;
                        merger.write(db_bytes, db_meta, lookup_bytes);
                        auto copy = db_asset;
                        copy.resourceMeta = db_meta;
                        R[db] = store_copy(*first, db_bytes, copy);
                        db_asset = std::move(copy);
                        auto &lookup_asset = t.manifest.resources[lookup];
                        auto lookup_copy = lookup_asset;
                        R[lookup] = store_copy(*first, lookup_bytes, lookup_copy);
                        lookup_asset = std::move(lookup_copy);
                        mm::log("OrbiSkate: modmerge: %s: %zu shader states added", db_asset.name.c_str(), merger.added());
                        done += 2;
                    }
                } catch (const std::exception &e) {
                    mm::log("OrbiSkate: modmerge: %s: shader states: %.160s, left as the game has them", name.c_str(),
                            e.what());
                }
            }

            // Chunks, and their chunkMetadata entries (one per chunk, in the same order).
            if (!t.chunks.empty() || !t.added_chunks.empty()) {
                try {
                    const ndb::Options big{.unique_fields = false, .max_entries = 1u << 20};
                    ndb::Node meta;
                    const auto &raw = t.manifest.chunkMetadata;
                    if (!raw.empty()) {
                        const std::span<const unsigned char> in(reinterpret_cast<const unsigned char *>(raw.data()), raw.size());
                        meta = ndb::read(in, "chunkMetadata", nullptr, big);
                        const auto back = ndb::write(meta);
                        if (back.size() != raw.size() || std::memcmp(back.data(), raw.data(), raw.size()))
                            throw std::runtime_error("chunkMetadata does not read back");
                    }
                    if (meta.children.size() != t.manifest.chunks.size())
                        throw std::runtime_error("chunkMetadata does not hold one entry per chunk");
                    std::vector<std::pair<std::shared_ptr<const Bytes>, ndb::Node>> mod_meta; // kept alive: nodes view them
                    const auto entry_of = [&](const Pick &p) -> const ndb::Node & {
                        if (!p.chunk_meta || p.chunk_meta->empty()) throw std::runtime_error("the mod's chunk has no chunkMetadata");
                        auto found = std::find_if(mod_meta.begin(), mod_meta.end(), [&](const auto &m) { return m.first == p.chunk_meta; });
                        if (found == mod_meta.end()) {
                            const std::span<const unsigned char> in(reinterpret_cast<const unsigned char *>(p.chunk_meta->data()),
                                                                    p.chunk_meta->size());
                            mod_meta.emplace_back(p.chunk_meta, ndb::read(in, "chunkMetadata", nullptr, big));
                            found = mod_meta.end() - 1;
                        }
                        if (p.index >= found->second.children.size()) throw std::runtime_error("the mod's chunkMetadata is short");
                        if (meta.children.empty() && meta.name.empty()) { // the bundle had no chunks: the mod's root
                            meta = found->second;
                            meta.children.clear();
                        }
                        return found->second.children[p.index];
                    };
                    std::size_t chunk_done = 0;
                    const auto take_chunk = [&](const Pick &p, std::size_t k, Made &made) {
                        auto entry = entry_of(p);
                        auto asset = std::move(made.asset);
                        const auto file = put_made(p, made, asset);
                        if (made.whole) {
                            auto *m = entry.field("meta");
                            if (auto *mip = m ? m->field("firstMip") : nullptr) mip->owned.assign(4, 0);
                        }
                        if (k < C.size()) {
                            C[k] = file;
                            t.manifest.chunks[k] = std::move(asset);
                            meta.children[k] = std::move(entry);
                        } else {
                            C.push_back(file);
                            t.manifest.chunks.push_back(std::move(asset));
                            meta.children.push_back(std::move(entry));
                            ++new_chunks;
                        }
                        ++chunk_done;
                    };
                    // The mods' chunks in place of the game's (base index), then the ones they add (no index).
                    constexpr auto added = std::numeric_limits<std::size_t>::max();
                    std::vector<std::pair<std::size_t, const Pick *>> jobs;
                    for (const auto &[k, p] : t.chunks) jobs.emplace_back(k, &p);
                    for (const auto &p : t.added_chunks) jobs.emplace_back(added, &p);
                    in_order(
                        jobs.size(), [&](std::size_t i) { const auto &p = *jobs[i].second; return bundle_chunk_cost(p.mod, p.asset, p.file); },
                        [&](std::size_t i, Made &out) { make_chunk(*jobs[i].second, false, out); },
                        [&](std::size_t i, Made &made) {
                            const auto &[k, p] = jobs[i];
                            try {
                                take_chunk(*p, k == added ? C.size() : k, made);
                            } catch (const std::exception &e) {
                                mm::log(k == added ? "OrbiSkate: modmerge: %s: added chunk %s: %.160s, left out"
                                                   : "OrbiSkate: modmerge: %s: chunk %s: %.160s, left as the game has it",
                                        list[p->mod]->name.c_str(), p->asset.guid.string().c_str(), e.what());
                            }
                        });
                    if (chunk_done) {
                        const auto written = ndb::write(meta);
                        t.manifest.chunkMetadata.assign(reinterpret_cast<const std::byte *>(written.data()),
                                                        reinterpret_cast<const std::byte *>(written.data()) + written.size());
                        done += chunk_done;
                    }
                } catch (const std::exception &e) {
                    mm::log("OrbiSkate: modmerge: %s: bundle %s: chunks: %.160s, left as the game has them", rel.c_str(),
                            name.c_str(), e.what());
                }
            }
            if (!done) continue;
            t.region.files.resize(at);
            for (const auto *kind : {&E, &R, &C}) t.region.files.insert(t.region.files.end(), kind->begin(), kind->end());
            const auto manifest = fb::write_binary_bundle(t.manifest);
            check_files(t.region, fb::read_binary_bundle(manifest));
            if (t.region.inlineManifest.empty())
                t.region.files[0] = archive_for(t.region.files[0].location.installChunk, manifest.size()).put(manifest);
            else
                t.region.inlineManifest = manifest;
            set_region(toc, t.index, fb::write_bundle_region(t.region.files, t.region.inlineManifest));
            touched.insert(rel);
        }
    }
    targets.clear();

    // The superbundles' own chunks (a texture's whole data): added to the TOC, or in place of the game's.
    log_heap("after the bundles", toc_bytes);
    std::size_t toc_added = 0;
    for (auto &[rel, chunks] : toc_chunks) {
        std::vector<fb::TocChunk> put;
        std::set<fb::Guid> seen;
        const auto pick = [&](std::size_t k) {
            const auto &[m, c] = chunks[k];
            return Pick{m, {fb::AssetKind::chunk, {}, {}, c.guid}, {c.location, c.offset, c.size}, 0, {}};
        };
        in_order(
            chunks.size(), [&](std::size_t k) { return chunk_cost(pick(k).file); }, [&](std::size_t k, Made &out) { make_chunk(pick(k), true, out); },
            [&](std::size_t k, Made &made) {
                const auto &[m, c] = chunks[k];
                if (!seen.insert(c.guid).second) return;
                try {
                    const auto file = put_made_toc(c, made);
                    put.push_back({c.guid, file.location, file.offset, file.size, false});
                } catch (const std::exception &e) {
                    mm::log("OrbiSkate: modmerge: %s: TOC chunk %s: %.160s, left out", list[m]->name.c_str(),
                            c.guid.string().c_str(), e.what());
                }
            });
        if (put.empty()) continue;
        fb::set_toc_chunks(toc_bytes[rel], put);
        toc_added += put.size();
        touched.insert(rel);
    }
    toc_chunks.clear();
    for (const auto &[type, n] : left_types)
        mm::log("OrbiSkate: modmerge: %zu resources of type %08X left out (PC data the PS4 game cannot read)", n,
                static_cast<unsigned>(type));
    log_heap("after the TOC chunks", toc_bytes);
    mm::log("OrbiSkate: modmerge: %zu EBX merged, %zu EBX (and %zu game EBX), %zu resources and %zu chunks added, "
            "%zu textures converted, %zu TOC chunks, in %zu superbundles", merged_ebx, new_ebx, borrowed_ebx, new_resources,
            new_chunks, textures, toc_added, touched.size());
    if (touched.empty()) return false;
    mm::progress("the patch");

    // Read back what is written: every changed TOC must read and check, its bundles in the same order.
    for (const auto &rel : touched) {
        const auto &bytes = toc_bytes[rel];
        const auto doc = fb::read_toc(bytes);
        fb::verify_toc(doc);
        const auto &names = bundle_names[rel];
        if (doc.bundles.size() != names.size()) throw std::runtime_error("Gen4b/" + rel + " lost bundles");
        for (std::size_t i = 0; i < doc.bundles.size(); ++i)
            if (doc.bundles[i].name != names[i]) throw std::runtime_error("Gen4b/" + rel + " reordered");
        const auto path = out + "/Gen4b/" + rel;
        make_dirs(fs::path(path).parent_path().string());
        write_file(path, bytes);
    }
    std::set<std::pair<std::uint32_t, std::uint16_t>> used;
    for (auto &[chunk, a] : archives) full.push_back(std::move(a));
    for (auto &a : full) {
        const auto chunk = a.id.installChunk;
        a.pad(); // the game's cas files are whole 4 KiB pages
        used.emplace(chunk, a.id.archive);
        mm::log("OrbiSkate: modmerge: patch archive Gen4b/%s/cas_%02u.cas, %llu KiB", a.dir.c_str(),
                static_cast<unsigned>(a.id.archive), static_cast<unsigned long long>(a.size >> 10));
    }
    for (const auto &[from, l] : linked)
        if (l) {
            used.emplace(l->id.installChunk, l->id.archive);
            mm::log("OrbiSkate: modmerge: patch archive Gen4b/%s/cas_%02u.cas, linked to %s", l->dir.c_str(),
                    static_cast<unsigned>(l->id.archive), from.c_str());
        }
    if (!live.empty()) return true; // the mounted layout.toc already declares them (archive_for) and lists the new ones
    for (const auto &[sb, chunk] : registered) add_superbundle(game.root, sb, chunk);
    write_file(out + "/layout.toc", declare_archives(game, used));
    const auto again = read_layout(out + "/layout.toc");
    for (const auto &[chunk, archive] : used)
        if (!again.declared.contains(chunk) || !again.declared.at(chunk).contains(archive) || again.dirs != game.dirs)
            throw std::runtime_error("layout.toc does not read back with its patch archives");
    for (const auto &[sb, chunk] : registered)
        if (!superbundle_row(again.root, sb)) throw std::runtime_error("layout.toc does not read back with " + sb);
    mm::log("OrbiSkate: modmerge: layout.toc declares %zu patch archives and %zu new superbundles", used.size(),
            registered.size());
    // A map whose level lives in a superbundle the merge left out would only be refused by request_level.
    // The shader lookups of dingolevel_root (0xE2E6955B, 0x2D254A89) are the PS4 game's plus each map's own states,
    // translated (resource/shader_state.h, notes/re/mods_custom_map_render.md).
    std::erase_if(levels, [&](const Level &l) {
        if (!missing_superbundles.contains(lower(l.asset))) return false;
        mm::log("OrbiSkate: modmerge: map '%s' left out: its superbundle %s could not be written", l.name.c_str(),
                l.asset.c_str());
        return true;
    });
    if (!levels.empty()) {
        const auto text = levels_text(levels);
        write_file(out + "/levels.txt", {reinterpret_cast<const std::byte *>(text.data()), text.size()});
    }
    return true;
}

// ponytail: only bundles named *loadscreen* of globals.toc are read (where ReSkate Studio puts the picture in the five
// map mods at hand, 2026-11-24); look in the level's own TOCs too if a mod ships its picture there.
MapPicture map_picture(const std::string &mod, const std::string &level) {
    MapPicture out;
    const auto pkg = package_dir(mod);
    std::string win32;
    std::error_code ec;
    if (!pkg.empty())
        for (const auto &e : fs::directory_iterator(pkg, ec))
            if (e.is_directory(ec) && lower(e.path().filename().string()) == "win32") win32 = e.path().string();
    if (win32.empty() || !mm::file_exists(win32 + "/globals.toc")) return out;
    const Layout layout = read_layout(pkg + "/layout.toc");
    const Store store{win32, &layout, nullptr};
    const auto toc = fb::read_toc(read_file(win32 + "/globals.toc"));
    const std::string suffix = "/loadscreen/img_loadscreen_1280_720", own = "ui/reskate/" + lower(level) + suffix;
    for (const auto &b : toc.bundles) {
        if (lower(b.name).find("loadscreen") == std::string::npos) continue;
        const auto region = fb::read_bundle_region(b.region);
        const auto m = region_manifest(region, store);
        check_files(region, m);
        const std::size_t first = first_file(region), chunks = first + m.ebx.size() + m.resources.size();
        for (std::size_t k = 0; k < m.resources.size(); ++k) {
            const auto name = lower(m.resources[k].name);
            if (m.resources[k].resourceType != tex::resourceType || !name.starts_with("ui/reskate/") || !name.ends_with(suffix))
                continue;
            auto header = fb::decode_cas(store.read(region.files[first + m.ebx.size() + k]));
            if (header.size() < tex::headerSize) throw std::runtime_error("texture header is truncated");
            fb::Guid guid;
            std::memcpy(guid.bytes.data(), header.data() + 0x28, 16);
            std::uint32_t mip0;
            std::memcpy(&mip0, header.data() + 0x38, 4);
            Bytes pixels;
            for (std::size_t c = 0; c < m.chunks.size() && pixels.empty(); ++c)
                if (m.chunks[c].guid == guid && m.chunks[c].logicalOffset == 0) pixels = fb::decode_cas(store.read(region.files[chunks + c]));
            for (const auto &c : toc.chunks)
                if (pixels.empty() && !c.removed && c.guid == guid) pixels = fb::decode_cas(store.read({c.location, c.offset, c.size}));
            if (pixels.size() < mip0) continue;
            pixels.resize(mip0);
            out = {std::move(header), std::move(pixels)};
            if (name == own) return out;
        }
    }
    return out;
}

void game_textures(const std::string &data, std::span<const GameTextureWanted> wanted,
                   const std::function<void(std::size_t, const GameTexture *, const char *)> &use) {
    const Layout layout = read_layout(data + "/layout.toc");
    const Store store{data + "/Gen4b", &layout, nullptr};
    std::map<std::string, fb::TocDocument> tocs;
    for (std::size_t i = 0; i < wanted.size(); ++i) {
        const auto &w = wanted[i];
        try {
            auto t = tocs.find(w.toc);
            if (t == tocs.end()) t = tocs.emplace(w.toc, fb::read_toc(read_file(data + "/Gen4b/" + w.toc))).first;
            const auto &toc = t->second;
            const auto b = std::find_if(toc.bundles.begin(), toc.bundles.end(), [&](const fb::TocBundle &x) { return lower(x.name) == w.bundle; });
            if (b == toc.bundles.end()) throw std::runtime_error("no bundle " + w.bundle);
            const auto region = fb::read_bundle_region(b->region);
            const auto m = region_manifest(region, store);
            check_files(region, m);
            std::size_t k = 0;
            while (k < m.resources.size() && lower(m.resources[k].name) != w.name) ++k;
            if (k == m.resources.size() || m.resources[k].resourceType != tex::resourceType) throw std::runtime_error("no texture there");
            const std::size_t first = first_file(region), chunks = first + m.ebx.size() + m.resources.size();
            GameTexture g;
            g.header = fb::decode_cas(store.read(region.files[first + m.ebx.size() + k]));
            if (g.header.size() < tex::headerSize) throw std::runtime_error("texture header is truncated");
            fb::Guid guid;
            std::memcpy(guid.bytes.data(), g.header.data() + 0x28, 16);
            for (const auto &c : toc.chunks)
                if (g.pixels.empty() && !c.removed && c.guid == guid) g.pixels = fb::decode_cas(store.read({c.location, c.offset, c.size}));
            for (std::size_t c = 0; c < m.chunks.size() && g.pixels.empty(); ++c)
                if (m.chunks[c].guid == guid) g.pixels = fb::decode_cas(store.read(region.files[chunks + c])), g.offset = m.chunks[c].logicalOffset;
            if (g.pixels.empty()) throw std::runtime_error("no pixel chunk");
            use(i, &g, nullptr);
        } catch (const std::exception &e) {
            use(i, nullptr, e.what());
        }
    }
}

} // namespace mm::vfs
