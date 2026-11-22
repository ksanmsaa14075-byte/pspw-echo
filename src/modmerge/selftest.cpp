// SPDX-License-Identifier: GPL-3.0-or-later
// Toolchain check for the mod merge (notes/re/mods_toolchain_cpp.md): the ported ReSkate merge code needs C++
// exceptions, std::filesystem and global constructors inside the plugin. Runs once from plugin_load, file I/O only.
#include "modmerge/compat.h"
#include "modmerge/modmerge.h"
#include "modmerge/resource/binary_bundle.h"
#include "modmerge/resource/cas_codec.h"
#include "modmerge/resource/ebx_document.h"
#include "modmerge/resource/ebx_writer.h"
#include "modmerge/resource/toc.h"
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <stdexcept>
#include <string>

extern "C" void rs_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
extern "C" int sceKernelOpen(const char *path, int flags, int mode);
extern "C" long sceKernelLseek(int fd, long offset, int whence);
extern "C" unsigned long sceKernelPread(int fd, void *buf, unsigned long size, long offset);
extern "C" int sceKernelClose(int fd);
extern "C" long sceKernelWrite(int fd, const void *buf, unsigned long size);
extern "C" int sceKernelMkdir(const char *path, int mode);
extern "C" int malloc_stats_fast(void *stats);
extern "C" int sceKernelAvailableFlexibleMemorySize(unsigned long *size);
extern "C" bool mm_heap_init(void);
extern "C" bool mm_heap_stats(unsigned long long out[4]);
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

// The game's libc heap and the flexible memory left. game_textures.c met a full heap at 4K; the EBX check crashed the
// game twice, the second time in game_textures, so what the check takes from the heap is logged as it goes.
// SceLibcMallocManagedSize (SDK): u16 size, u16 version 1, u32 reserved, then max/current system, max/current in use.
void log_memory(const char *when) {
    alignas(8) unsigned char raw[256] = {};
    raw[0] = 40;
    raw[2] = 1;
    unsigned long flexible = 0;
    const int heap = malloc_stats_fast(raw);
    const int flex = sceKernelAvailableFlexibleMemorySize(&flexible);
    std::uint64_t m[4];
    std::memcpy(m, raw + 8, sizeof m);
    rs_log("OrbiSkate: modmerge: memory %s: libc heap rc %d system %llu KiB (max %llu), in use %llu KiB (max %llu); "
           "flexible left rc %d %lu KiB", when, heap, (unsigned long long)(m[1] >> 10), (unsigned long long)(m[0] >> 10),
           (unsigned long long)(m[3] >> 10), (unsigned long long)(m[2] >> 10), flex, flexible >> 10);
    unsigned long long h[4];
    if (mm_heap_stats(h))
        rs_log("OrbiSkate: modmerge: memory %s: merge heap system %llu KiB, in use %llu KiB (max %llu)", when, h[1] >> 10,
               h[3] >> 10, h[2] >> 10);
}

// Kernel calls, not std::ifstream: the ifstream build crashed the game in Sony's fclose under it after a few thousand
// reads (2026-11-21, signal 10 in libc from ~basic_filebuf). Telling that apart from a corrupted heap is this check.
std::vector<std::byte> read_file(const std::string &path, std::uint64_t offset = 0, std::uint64_t size = 0) {
    const int fd = sceKernelOpen(path.c_str(), 0, 0);
    if (fd < 0) throw std::runtime_error("cannot open " + path);
    if (!size) size = static_cast<std::uint64_t>(sceKernelLseek(fd, 0, 2 /* SEEK_END */));
    std::vector<std::byte> data(size);
    std::uint64_t done = 0;
    while (done < size) {
        const auto n = static_cast<std::int64_t>(sceKernelPread(fd, data.data() + done, size - done, offset + done));
        if (n <= 0) break;
        done += static_cast<std::uint64_t>(n);
    }
    sceKernelClose(fd);
    if (done != size) throw std::runtime_error("short read in " + path);
    return data;
}

std::vector<std::byte> read_cas(const fb::BundleFileInfo &f) {
    char path[160];
    std::snprintf(path, sizeof path, "%sconfigurations/layout/initialinstallpackage/cas_%02u.cas", kData,
                  static_cast<unsigned>(f.location.archive));
    return read_file(path, f.offset, f.size);
}

void write_file(const char *path, const std::vector<std::byte> &data) {
    const int fd = sceKernelOpen(path, 0x1 | 0x200 | 0x400 /* O_WRONLY | O_CREAT | O_TRUNC */, 0777);
    if (fd < 0) return;
    sceKernelWrite(fd, data.data(), data.size());
    sceKernelClose(fd);
}

constexpr const char *kDumpDir = "/data/OrbiSkate/probe/ebx";

// The game's own EBX through the ported reader and writer (PS4 1.29 data, PC 0.32.2 code): every bundle of
// globals.toc, its manifest read from cas, its EBX decoded, read as a document and written back. A writer that
// reproduces the bytes the game shipped reads the PS4 layout as the PC one.
void *cas_selftest(void *) {
    const mm::ExactFloats exact;
    rs_log("OrbiSkate: modmerge: thread MXCSR 0x%04X, 0x%04X for the check", exact.saved(), _mm_getcsr());
    try {
        log_memory("start");
        const auto toc = fb::read_toc(read_file(std::string(kData) + "globals.toc"));
        fb::verify_toc(toc);
        std::size_t bundles = 0, ebx = 0, read = 0, same = 0, failed = 0;
        std::map<std::string, std::size_t> by_type; // rewrites that differ, per root type
        sceKernelMkdir("/data/OrbiSkate/probe", 0777);
        sceKernelMkdir(kDumpDir, 0777);
        for (const auto &b : toc.bundles) {
            try {
                const auto region = fb::read_bundle_region(b.region);
                if (!region.inlineManifest.empty() || region.files.empty() || region.files[0].location.patch)
                    continue;
                const auto raw = read_cas(region.files[0]);
                fb::BinaryBundle manifest;
                try {
                    manifest = fb::read_binary_bundle(raw);
                } catch (const std::exception &) {
                    manifest = fb::read_binary_bundle(fb::decode_cas(raw));
                }
                ++bundles;
                rs_log("OrbiSkate: modmerge: bundle %s, %zu ebx", b.name.c_str(), manifest.ebx.size());
                log_memory("bundle start");
                for (std::size_t k = 0; k < manifest.ebx.size() && k + 1 < region.files.size(); ++k) {
                    const auto &file = region.files[k + 1];
                    if (file.location.patch) continue;
                    ++ebx;
                    if (ebx % 250 == 0) log_memory("ebx");
                    try {
                        const auto bytes = fb::decode_cas(read_cas(file));
                        const auto doc = fb::ebx::read_document(bytes);
                        ++read;
                        const auto written = fb::ebx::write_document(doc);
                        if (written == bytes) {
                            ++same;
                        } else if (++failed, by_type[doc.rootType]++ == 0 && by_type.size() <= 12) {
                            // First file of each of the first 12 types: shipped and rewritten bytes, for a host diff.
                            rs_log("OrbiSkate: modmerge: ebx %s (%s): rewrite %zu bytes, shipped %zu, dumped as %zu",
                                   manifest.ebx[k].name.c_str(), doc.rootType.c_str(), written.size(), bytes.size(),
                                   by_type.size());
                            char dump[96];
                            std::snprintf(dump, sizeof dump, "%s/%02zu_shipped.ebx", kDumpDir, by_type.size());
                            write_file(dump, bytes);
                            std::snprintf(dump, sizeof dump, "%s/%02zu_rewritten.ebx", kDumpDir, by_type.size());
                            write_file(dump, written);
                        }
                    } catch (const std::exception &e) {
                        if (failed++ < 4)
                            rs_log("OrbiSkate: modmerge: ebx %s: %.120s", manifest.ebx[k].name.c_str(), e.what());
                    }
                }
            } catch (const std::exception &e) {
                rs_log("OrbiSkate: modmerge: bundle %s: %.120s", b.name.c_str(), e.what());
            }
        }
        for (const auto &[type, n] : by_type)
            rs_log("OrbiSkate: modmerge: ebx type %s: %zu rewrites differ", type.c_str(), n);
        rs_log("OrbiSkate: modmerge: globals.toc %zu bundles, %zu ebx: %zu read, %zu rewritten identical, %zu failed",
               bundles, ebx, read, same, failed);
    } catch (const std::exception &e) {
        rs_log("OrbiSkate: modmerge: EBX selftest failed: %.160s", e.what());
    } catch (...) {
        rs_log("OrbiSkate: modmerge: EBX selftest: unknown exception");
    }
    return nullptr;
}
} // namespace

// 4 MiB: EBX reading recurses up to 128 nested types, and a stack overflow kills the game without a log line (the
// crash handler has no alternate stack). 512 KiB crashed the game in the EBX pass (2026-11-21, no crash line).
extern "C" void modmerge_cas_selftest_start(void *oodle) {
    fb::set_oodle_decompress(reinterpret_cast<fb::OodleDecompress>(oodle));
    if (!mm_heap_init()) {
        rs_log("OrbiSkate: modmerge: no heap of its own, CAS selftest skipped (the game's libc heap is too small)");
        return;
    }
    if (!rs_thread_start(cas_selftest, nullptr, 4 * 1024 * 1024, "modmerge_cas"))
        rs_log("OrbiSkate: modmerge: CAS selftest thread not started");
}
