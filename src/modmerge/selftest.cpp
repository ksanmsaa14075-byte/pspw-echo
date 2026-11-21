// SPDX-License-Identifier: GPL-3.0-or-later
// Toolchain check for the mod merge (notes/re/mods_toolchain_cpp.md): the ported ReSkate merge code needs C++
// exceptions, std::filesystem and global constructors inside the plugin. Runs once from plugin_load, file I/O only.
#include "modmerge/modmerge.h"
#include "modmerge/resource/cas_codec.h"
#include "modmerge/resource/toc.h"
#include <cstdio>
#include <fstream>
#include <filesystem>
#include <stdexcept>
#include <string>

extern "C" void rs_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
extern "C" int rs_thread_start(void *(*fn)(void *), void *arg, unsigned long stack, const char *name);

namespace {
bool g_ctor_ran;
struct CtorProbe {
    std::string text;
    CtorProbe() : text("ctor") { g_ctor_ran = true; }
} g_ctor_probe;
} // namespace

// The linker fills these in from the .init_array output section (link.x names none itself).
extern "C" void (*__init_array_start[])(void) __attribute__((weak));
extern "C" void (*__init_array_end[])(void) __attribute__((weak));

extern "C" void modmerge_init(void) {
    // A PRX loaded by GoldHEN goes through crtprx's _init, which only calls module_start: nothing is known to walk
    // .init_array. If the probe above was not constructed, nobody did, so do it once here.
    const bool loader_ran = g_ctor_ran;
    int n = 0;
    if (!loader_ran && __init_array_start && __init_array_end)
        for (void (**f)(void) = __init_array_start; f < __init_array_end; f++, n++)
            (*f)();
    rs_log("OrbiSkate: modmerge: global constructors %s (%d run here), probe '%s'",
           loader_ran ? "run by the loader" : "not run by the loader", n, g_ctor_probe.text.c_str());
}

extern "C" void modmerge_selftest(void) {
    try {
        try {
            throw std::runtime_error("thrown");
        } catch (const std::runtime_error &e) {
            rs_log("OrbiSkate: modmerge: exception caught ('%s')", e.what());
        }
        namespace fs = std::filesystem;
        std::error_code ec;
        int n = 0;
        for (const auto &e : fs::directory_iterator("/data/OrbiSkate/mods", ec)) {
            if (n++ < 8)
                rs_log("OrbiSkate: modmerge: mods/%s%s", e.path().filename().c_str(), e.is_directory() ? "/" : "");
        }
        rs_log("OrbiSkate: modmerge: filesystem %s, %d entries", ec ? ec.message().c_str() : "ok", n);
        (void)fs::file_size("/data/OrbiSkate/no-such-file"); // throws filesystem_error
    } catch (const std::exception &e) {
        rs_log("OrbiSkate: modmerge: filesystem_error caught ('%.160s')", e.what());
    } catch (...) {
        rs_log("OrbiSkate: modmerge: unknown exception caught");
    }
}

namespace {
namespace fb = dingosdk::frostbite;
constexpr const char *kData = "/app0/Data/Gen4b/";

std::vector<std::byte> read_file(const std::string &path, std::uint64_t offset = 0, std::uint64_t size = 0) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + path);
    if (!size) {
        in.seekg(0, std::ios::end);
        size = static_cast<std::uint64_t>(in.tellg());
    }
    std::vector<std::byte> data(size);
    in.seekg(static_cast<std::streamoff>(offset));
    if (!in.read(reinterpret_cast<char *>(data.data()), static_cast<std::streamsize>(size)))
        throw std::runtime_error("short read in " + path);
    return data;
}

// The ported TOC reader and CAS decoder on the game's own data: globals.toc must read and resolve, and its first
// chunks must decode (most are Oodle). A decoded chunk written as raw blocks must decode back to the same bytes.
void *cas_selftest(void *) {
    try {
        const auto toc = fb::read_toc(read_file(std::string(kData) + "globals.toc"));
        fb::verify_toc(toc);
        rs_log("OrbiSkate: modmerge: globals.toc read, %zu bundles, %zu chunks, hashes resolve", toc.bundles.size(),
               toc.chunks.size());
        std::size_t tried = 0, decoded = 0, bytes = 0;
        for (const auto &c : toc.chunks) {
            if (c.removed || c.location.patch) continue;
            if (++tried > 32) break;
            char path[160];
            std::snprintf(path, sizeof path, "%sconfigurations/layout/initialinstallpackage/cas_%02u.cas", kData,
                          static_cast<unsigned>(c.location.archive));
            try {
                const auto data = fb::decode_cas(read_file(path, c.offset, c.size));
                if (decoded++ == 0) {
                    const auto again = fb::decode_cas(fb::encode_cas(data));
                    rs_log("OrbiSkate: modmerge: chunk %s: %u encoded -> %zu bytes, raw re-encode %s",
                           c.guid.string().c_str(), c.size, data.size(), again == data ? "decodes the same" : "DIFFERS");
                }
                bytes += data.size();
            } catch (const std::exception &e) {
                rs_log("OrbiSkate: modmerge: chunk %s (cas_%02u at %u, %u bytes): %.120s", c.guid.string().c_str(),
                       static_cast<unsigned>(c.location.archive), c.offset, c.size, e.what());
            }
        }
        rs_log("OrbiSkate: modmerge: CAS decode %zu of %zu chunks, %zu bytes", decoded, tried > 32 ? 32 : tried, bytes);
    } catch (const std::exception &e) {
        rs_log("OrbiSkate: modmerge: CAS selftest failed: %.160s", e.what());
    } catch (...) {
        rs_log("OrbiSkate: modmerge: CAS selftest: unknown exception");
    }
    return nullptr;
}
} // namespace

extern "C" void modmerge_cas_selftest_start(void *oodle) {
    fb::set_oodle_decompress(reinterpret_cast<fb::OodleDecompress>(oodle));
    if (!rs_thread_start(cas_selftest, nullptr, 512 * 1024, "modmerge_cas"))
        rs_log("OrbiSkate: modmerge: CAS selftest thread not started");
}
