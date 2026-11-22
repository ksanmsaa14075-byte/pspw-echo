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
#include "modmerge/resource/cas_codec.h"
#include "modmerge/resource/ebx_document.h"
#include "modmerge/resource/ebx_merge.h"
#include "modmerge/resource/ebx_writer.h"
#include "modmerge/resource/toc.h"
#include "modmerge/vfs/io.h"
#include "modmerge/vfs/native_db.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>

namespace mm::vfs {
namespace {
namespace fs = std::filesystem;
namespace ndb = dingosdk::native_db;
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
    Bytes read(const fb::BundleFileInfo &f) const {
        const std::string *dir = nullptr;
        for (const Layout *l : {layout, fallback})
            if (!dir && l && l->dirs.contains(f.location.installChunk)) dir = &l->dirs.at(f.location.installChunk);
        if (!dir) throw std::runtime_error("install chunk " + std::to_string(f.location.installChunk) + " has no folder");
        return read_file(cas_path(root, *dir, f.location.archive), f.offset, f.size);
    }
};

// The patch's own archive in one install chunk.
struct Archive {
    fb::CasIdentifier id;
    std::string dir;
    Bytes blob;
    fb::BundleFileInfo put(const Bytes &stored) {
        const fb::BundleFileInfo at{id, static_cast<std::uint32_t>(blob.size()), static_cast<std::uint32_t>(stored.size())};
        blob.insert(blob.end(), stored.begin(), stored.end());
        return at;
    }
};

// --- what the mods change ----------------------------------------------------------------------------------------
struct Edit {
    std::size_t mod;          // index in priority order, 0 highest
    const Store *store;
    fb::BundleFileInfo file;
};

struct Counts {
    std::size_t bundles{}, added_bundles{}, added_ebx{}, resources{}, chunks{}, toc_chunks{};
};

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

std::string ps4_bundle(const std::string &name) {
    auto n = lower(name);
    if (n.rfind("win32/", 0) == 0) n.replace(0, 5, "gen4b");
    return n;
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

} // namespace

// --- SHA-1 (FIPS 180-4) ------------------------------------------------------------------------------------------
fb::Sha1 sha1(std::span<const std::byte> bytes) {
    std::uint32_t h[5]{0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    const auto rol = [](std::uint32_t v, int n) { return (v << n) | (v >> (32 - n)); };
    const std::uint64_t bits = static_cast<std::uint64_t>(bytes.size()) * 8;
    const std::size_t total = (bytes.size() + 9 + 63) / 64 * 64;
    std::uint8_t block[64];
    for (std::size_t off = 0; off < total; off += 64) {
        for (std::size_t i = 0; i < 64; ++i) {
            const std::size_t at = off + i;
            block[i] = at < bytes.size() ? static_cast<std::uint8_t>(bytes[at]) : at == bytes.size() ? 0x80 : 0;
            if (at >= total - 8) block[i] = static_cast<std::uint8_t>(bits >> (8 * (total - 1 - at)));
        }
        std::uint32_t w[80];
        for (int i = 0; i < 16; ++i)
            w[i] = (std::uint32_t{block[4 * i]} << 24) | (block[4 * i + 1] << 16) | (block[4 * i + 2] << 8) | block[4 * i + 3];
        for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            const std::uint32_t f = i < 20 ? (b & c) | (~b & d) : i < 40 ? b ^ c ^ d : i < 60 ? (b & c) | (b & d) | (c & d) : b ^ c ^ d;
            const std::uint32_t k = i < 20 ? 0x5A827999 : i < 40 ? 0x6ED9EBA1 : i < 60 ? 0x8F1BBCDC : 0xCA62C1D6;
            const std::uint32_t t = rol(a, 5) + f + e + k + w[i];
            e = d, d = c, c = rol(b, 30), b = a, a = t;
        }
        h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e;
    }
    fb::Sha1 out;
    for (int i = 0; i < 20; ++i) out.bytes[i] = static_cast<std::byte>(h[i / 4] >> (24 - 8 * (i % 4)));
    return out;
}

std::string stamp(const std::string &mods, const char *version) {
    std::string s = std::string(version) + "\n" + read_text(mods + "/mods.json") + "\n";
    for (const auto &name : enabled_mods(read_text(mods + "/mods.json"))) {
        std::error_code ec;
        std::vector<std::string> lines;
        for (fs::recursive_directory_iterator it(mods + "/" + name, ec), end; it != end && !ec; it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            const auto size = it->file_size(ec);
            const auto time = it->last_write_time(ec).time_since_epoch().count();
            lines.push_back(it->path().string() + " " + std::to_string(size) + " " + std::to_string(static_cast<long long>(time)));
        }
        std::sort(lines.begin(), lines.end());
        for (const auto &l : lines) s += l + "\n";
    }
    const auto d = sha1({reinterpret_cast<const std::byte *>(s.data()), s.size()});
    std::string hex;
    for (auto b : d.bytes) {
        char x[3];
        std::snprintf(x, sizeof x, "%02x", static_cast<unsigned>(b));
        hex += x;
    }
    return hex;
}

bool merge(const std::string &data, const std::string &mods, const std::string &out) {
    Layout game = read_layout(data + "/layout.toc");
    const Store base{data + "/Gen4b", &game, nullptr};

    // Every enabled mod's package, in priority order (highest first).
    struct Mod {
        std::string name;
        std::string win32;
        Layout layout;
        Store store;
    };
    std::vector<std::unique_ptr<Mod>> list;
    for (const auto &name : enabled_mods(read_text(mods + "/mods.json"))) {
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

    // superbundle (path under Gen4b) -> PS4 bundle name -> the mods' copies of it, in priority order
    // Only the EBX a mod changes or adds: a whole manifest names thousands of files per level, and 64 MiB of heap
    // ran out holding them (2026-11-22).
    struct Copy {
        std::size_t mod;
        std::vector<std::pair<std::string, fb::BundleFileInfo>> ebx; // name, where the mod stores it
    };
    std::map<std::string, std::map<std::string, std::vector<Copy>>> changed;
    std::set<fb::Guid> dropped; // EBX the mods add: the PS4 game has no such asset, so nothing may refer to them
    std::set<std::string> missing_superbundles; // the mods' superbundles the PS4 game has not, lower case, no .toc
    for (std::size_t m = 0; m < list.size(); ++m) {
        const auto &mod = *list[m];
        std::error_code ec;
        for (fs::recursive_directory_iterator it(mod.win32, ec), end; it != end && !ec; it.increment(ec)) {
            if (!it->is_regular_file(ec) || lower(it->path().extension().string()) != ".toc") continue;
            // lexically: fs::relative gives "." on the console (2026-11-22, its canonical paths fail there)
            const auto rel = it->path().lexically_relative(mod.win32).generic_string();
            if (rel == "layout.toc") continue;
            if (!file_exists(data + "/Gen4b/" + rel)) {
                missing_superbundles.insert(lower(rel.substr(0, rel.size() - 4)));
                mm::log("OrbiSkate: modmerge: mod %s: %s is not a PS4 superbundle (a new level?), left out", mod.name.c_str(),
                        rel.c_str());
                continue;
            }
            Counts n;
            std::vector<std::pair<std::string, Copy>> copies;
            try {
                const auto toc = fb::read_toc(read_file(it->path().string()));
                n.toc_chunks = toc.chunks.size();
                for (const auto &b : toc.bundles) {
                    const auto region = fb::read_bundle_region(b.region);
                    const auto manifest = region_manifest(region, mod.store);
                    check_files(region, manifest);
                    const auto at = first_file(region);
                    const auto ne = manifest.ebx.size(), nr = manifest.resources.size();
                    for (std::size_t r = 0; r < nr + manifest.chunks.size(); ++r)
                        if (region.files[at + ne + r].location.patch) ++(r < nr ? n.resources : n.chunks);
                    Copy c{m, {}};
                    for (std::size_t k = 0; k < ne; ++k)
                        if (region.files[at + k].location.patch) c.ebx.emplace_back(manifest.ebx[k].name, region.files[at + k]);
                    ++n.bundles;
                    copies.emplace_back(ps4_bundle(b.name), std::move(c));
                }
            } catch (const std::exception &e) {
                mm::log("OrbiSkate: modmerge: mod %s: %s: %.160s, left out", mod.name.c_str(), rel.c_str(), e.what());
                continue;
            }
            for (auto &[name, c] : copies) changed[rel][name].push_back(std::move(c));
            mm::log("OrbiSkate: modmerge: mod %s: %s: %zu bundles; %zu resources, %zu chunks and %zu TOC chunks are PC "
                    "data, left out", mod.name.c_str(), rel.c_str(), n.bundles, n.resources, n.chunks, n.toc_chunks);
        }
    }

    // Base bundles, and the EBX each mod adds to them (read once for their file guid).
    struct Target {
        std::size_t index;
        fb::BundleRegion region;
        fb::BinaryBundle manifest;
        std::map<std::string, std::size_t> ebx; // lower-case name -> index in manifest.ebx
    };
    std::map<std::string, std::vector<std::string>> bundle_names; // the base TOCs' bundle order, to check the writes
    std::map<std::string, Bytes> toc_bytes;
    std::map<std::string, std::map<std::string, Target>> targets;
    std::map<std::string, std::map<std::string, std::map<std::size_t, std::vector<Edit>>>> edits; // sb -> bundle -> ebx -> edits
    Counts total;
    for (auto &[rel, bundles] : changed) {
        if (bundles.empty()) continue;
        toc_bytes[rel] = read_file(data + "/Gen4b/" + rel);
        if (!has_envelope(toc_bytes[rel])) throw std::runtime_error("unrecognized envelope in Gen4b/" + rel);
        const auto doc = fb::read_toc(toc_bytes[rel]);
        for (const auto &b : doc.bundles) bundle_names[rel].push_back(b.name);
        std::map<std::string, std::size_t> by_name;
        for (std::size_t i = 0; i < doc.bundles.size(); ++i) by_name.emplace(lower(doc.bundles[i].name), i);
        for (auto &[name, copies] : bundles) {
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
            Target t{found->second, fb::read_bundle_region(doc.bundles[found->second].region), {}, {}};
            try {
                if (fb::write_bundle_region(t.region.files, t.region.inlineManifest) != doc.bundles[t.index].region)
                    throw std::runtime_error("the region writer does not give back its bytes");
                t.manifest = region_manifest(t.region, base);
                check_files(t.region, t.manifest);
                for (std::size_t k = 0; k < t.manifest.ebx.size(); ++k) t.ebx.emplace(lower(t.manifest.ebx[k].name), k);
            } catch (const std::exception &e) {
                mm::log("OrbiSkate: modmerge: %s: bundle %s: %.160s, left as the game has it", rel.c_str(), name.c_str(),
                        e.what());
                continue;
            }
            for (const auto &[m, ebx] : copies) {
                const auto &store = list[m]->store;
                for (const auto &[ebx_name, file] : ebx) {
                    const auto known = t.ebx.find(lower(ebx_name));
                    if (known != t.ebx.end()) {
                        edits[rel][name][known->second].push_back({m, &store, file});
                        continue;
                    }
                    ++total.added_ebx;
                    try {
                        dropped.insert(fb::ebx::read_file_guid(fb::decode_cas(store.read(file))));
                    } catch (const std::exception &e) {
                        mm::log("OrbiSkate: modmerge: %s: added EBX %s unreadable: %.120s", list[m]->name.c_str(),
                                ebx_name.c_str(), e.what());
                    }
                }
            }
            if (edits.contains(rel) && edits[rel].contains(name)) {
                t.ebx.clear();
                targets[rel].emplace(name, std::move(t));
            }
        }
        if (!edits.contains(rel)) toc_bytes.erase(rel);
    }
    changed.clear();
    mm::log("OrbiSkate: modmerge: left out: %zu bundles and %zu EBX the PS4 game does not have", total.added_bundles,
            total.added_ebx);

    // Merge, and lay out the patch.
    std::map<std::uint32_t, Archive> archives;
    const auto archive_for = [&](std::uint32_t chunk) -> Archive & {
        auto found = archives.find(chunk);
        if (found != archives.end()) return found->second;
        const auto dir = game.dirs.find(chunk);
        if (dir == game.dirs.end()) throw std::runtime_error("install chunk " + std::to_string(chunk) + " has no folder");
        std::set<std::uint16_t> taken; // every install chunk the folder holds shares its cas numbers
        for (const auto &[c, archives_of] : game.declared)
            if (game.dirs.contains(c) && game.dirs.at(c) == dir->second) taken.insert(archives_of.begin(), archives_of.end());
        std::uint16_t index = 1;
        while (taken.contains(index) || file_exists(cas_path(data + "/Gen4b", dir->second, index)))
            if (++index == 0) throw std::runtime_error("no free archive in " + dir->second);
        return archives.emplace(chunk, Archive{{true, chunk, index}, dir->second, {}}).first->second;
    };
    std::size_t merged_ebx = 0;
    std::set<std::string> touched;
    for (auto &[rel, bundles] : edits) {
        auto &toc = toc_bytes[rel];
        for (auto &[name, by_ebx] : bundles) {
            auto &t = targets[rel].at(name);
            const auto at = first_file(t.region);
            std::size_t done = 0;
            for (auto &[k, list_of] : by_ebx) {
                auto &asset = t.manifest.ebx[k];
                try {
                    auto &file = t.region.files[at + k];
                    if (file.location.patch) throw std::runtime_error("base copy is in a patch archive");
                    const auto doc = fb::ebx::read_document(fb::decode_cas(base.read(file)));
                    std::vector<fb::ebx::Document> docs;
                    docs.reserve(list_of.size());
                    for (auto e = list_of.rbegin(); e != list_of.rend(); ++e) { // lowest priority first: the last wins
                        docs.push_back(fb::ebx::read_document(fb::decode_cas(e->store->read(e->file))));
                        if (docs.back().fileGuid != doc.fileGuid) throw std::runtime_error("a mod's copy is another file");
                    }
                    std::vector<const fb::ebx::Document *> ptrs;
                    for (const auto &d : docs) ptrs.push_back(&d);
                    // ponytail: an entry a mod appends comes across only when it refers to a file the base already
                    // imports. The mods' new files (and new levels, never read) are not on PS4 and would load as null;
                    // a PS4 file the base does not import is turned down too. An index of the game's EBX file guids
                    // would let those through.
                    std::set<fb::Guid> imported;
                    for (const auto &i : doc.imports) imported.insert(i.fileGuid);
                    const fb::ebx::CarryImport carry = [&](const fb::ebx::ImportReference &r) {
                        return imported.contains(r.fileGuid) && !dropped.contains(r.fileGuid);
                    };
                    fb::ebx::MergeSummary sum;
                    const auto result = fb::ebx::merge_documents(doc, ptrs, &sum, carry);
                    if (!sum.instances && !sum.arrayEntries && !sum.values) {
                        mm::log("OrbiSkate: modmerge: %s: nothing the PS4 game can take (%zu entries dropped), left as "
                                "the game has it", asset.name.c_str(), sum.dropped.size());
                        continue;
                    }
                    // Instances a mod adds may import files of their own, which the PS4 game may not have either.
                    std::size_t foreign = 0;
                    for (const auto &i : result.imports) foreign += !imported.contains(i.fileGuid);
                    const auto missing = missing_refs(result, dropped, missing_superbundles);
                    if (foreign || missing) {
                        mm::log("OrbiSkate: modmerge: %s: the mods' copy imports %zu new files and names %zu files or "
                                "superbundles the PS4 game does not have, left as the game has it", asset.name.c_str(),
                                foreign, missing);
                        continue;
                    }
                    const auto merged = fb::ebx::write_document(result);
                    const auto stored = fb::encode_cas(merged);
                    file = archive_for(file.location.installChunk).put(stored);
                    asset.sha1 = sha1(stored);
                    asset.originalSize = merged.size();
                    ++done;
                    mm::log("OrbiSkate: modmerge: %s (%zu mods): %zu instances, %zu entries, %zu values (%zu contested), "
                            "%zu dropped, %s", asset.name.c_str(), docs.size(), sum.instances, sum.arrayEntries, sum.values,
                            sum.contested, sum.dropped.size(), sum.exact() ? "exact" : "some changes did not come across");
                } catch (const std::exception &e) {
                    mm::log("OrbiSkate: modmerge: %s: %.160s, left as the game has it", asset.name.c_str(), e.what());
                }
            }
            if (!done) continue;
            merged_ebx += done;
            const auto manifest = fb::write_binary_bundle(t.manifest);
            if (t.region.inlineManifest.empty())
                t.region.files[0] = archive_for(t.region.files[0].location.installChunk).put(manifest);
            else
                t.region.inlineManifest = manifest;
            set_region(toc, t.index, fb::write_bundle_region(t.region.files, t.region.inlineManifest));
            touched.insert(rel);
        }
    }
    mm::log("OrbiSkate: modmerge: %zu EBX merged in %zu superbundles", merged_ebx, touched.size());
    if (touched.empty()) return false;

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
    for (auto &[chunk, a] : archives) {
        a.blob.resize((a.blob.size() + 0xFFF) & ~std::size_t{0xFFF}); // the game's cas files are whole 4 KiB pages
        make_dirs(out + "/Gen4b/" + a.dir);
        write_file(cas_path(out + "/Gen4b", a.dir, a.id.archive), a.blob);
        used.emplace(chunk, a.id.archive);
        mm::log("OrbiSkate: modmerge: patch archive Gen4b/%s/cas_%02u.cas, %zu KiB", a.dir.c_str(),
                static_cast<unsigned>(a.id.archive), a.blob.size() >> 10);
    }
    write_file(out + "/layout.toc", declare_archives(game, used));
    const auto again = read_layout(out + "/layout.toc");
    for (const auto &[chunk, archive] : used)
        if (!again.declared.contains(chunk) || !again.declared.at(chunk).contains(archive) || again.dirs != game.dirs)
            throw std::runtime_error("layout.toc does not read back with its patch archives");
    mm::log("OrbiSkate: modmerge: layout.toc declares %zu patch archives", used.size());
    return true;
}

} // namespace mm::vfs
