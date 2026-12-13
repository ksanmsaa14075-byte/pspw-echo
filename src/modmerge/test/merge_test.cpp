// SPDX-License-Identifier: GPL-3.0-or-later
// Host check of the PS4 mod merge (src/modmerge/vfs/merge.cpp) on the console's own files, read over GoldHEN's FTP:
// /app0/Data from the game's sandbox, the mods from /data/OrbiSkate/mods. `mirror` holds a copy of the mods folder
// with at least mods.json and the mods' .toc files (directories are walked locally); a file missing there is read from
// the console. Oodle is ooz's (tools/ooz/libooz.so). The patch written to `out` is then read back: every bundle that
// points into a patch archive must have its manifest there, each entry's sha1 that of its stored bytes, and each
// merged EBX must read.
// REUSE=<an earlier OUT> (environment) moves the custom maps that read the same from there.
// DATA=<dir> reads the game's files from a local copy instead (layout.toc and Gen4b/ TOCs; what it lacks, such as
// the cas files, fails to read).
//   make modmerge-merge-test MIRROR=<dir> OUT=<empty dir> [PS4_IP=...] [DATA=<dir>]
#include "modmerge/resource/binary_bundle.h"
#include "modmerge/resource/cas_codec.h"
#include "modmerge/resource/ebx_document.h"
#include "modmerge/resource/toc.h"
#include "modmerge/vfs/io.h"
#include "modmerge/vfs/native_db.h"
#include "modmerge/vfs/merge.h"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <chrono>
#include <mutex>
#include <thread>
#include <unistd.h>
#include <stdexcept>

namespace fs = std::filesystem;
namespace fb = dingosdk::frostbite;
namespace ndb = dingosdk::native_db;

// The merge's heap (src/modmerge/heap.cpp) is the console's: on the host, operator new counts what is in use and its
// peak, so the merge's heap lines read as on the console (blocks of 4 MiB or more are mapped apart there, not counted).
#include <atomic>
#include <malloc.h>
#include <new>
static std::atomic<unsigned long long> g_in_use{0}, g_peak{0};
void *operator new(std::size_t n) {
    void *p = std::malloc(n ? n : 1);
    if (!p) throw std::bad_alloc();
    const auto size = malloc_usable_size(p);
    if (size < (4u << 20)) {
        const auto now = g_in_use += size;
        for (auto peak = g_peak.load(); now > peak && !g_peak.compare_exchange_weak(peak, now);) {
        }
    }
    return p;
}
void *operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void *p) noexcept {
    if (!p) return;
    if (const auto size = malloc_usable_size(p); size < (4u << 20)) g_in_use -= size;
    std::free(p);
}
void operator delete[](void *p) noexcept { ::operator delete(p); }
void operator delete(void *p, std::size_t) noexcept { ::operator delete(p); }
void operator delete[](void *p, std::size_t) noexcept { ::operator delete(p); }
extern "C" bool mm_heap_stats(unsigned long long out[4]) {
    out[0] = out[1] = 0, out[2] = g_peak, out[3] = g_in_use;
    return true;
}

static std::string g_mirror, g_ftp;

static std::string remote(const std::string &path) {
    if (path.rfind("/app0/", 0) == 0) return g_ftp + "/mnt/sandbox/CUSA37423_000" + path;
    if (path.rfind(g_mirror, 0) == 0) return g_ftp + "/data/OrbiSkate/mods" + path.substr(g_mirror.size());
    return {};
}

void mm::progress(const std::string &, std::size_t, std::size_t) {}

void mm::log(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    std::vprintf(fmt, a);
    va_end(a);
    std::putchar('\n');
}

void mm::parallel(std::size_t n, const std::function<void(std::size_t)> &fn) {
    std::atomic<std::size_t> next{0};
    const auto loop = [&] {
        for (std::size_t i; (i = next.fetch_add(1)) < n;) fn(i);
    };
    std::vector<std::thread> more;
    for (std::size_t t = 0; t < 5 && t + 1 < n; ++t) more.emplace_back(loop);
    loop();
    for (auto &t : more) t.join();
}

std::vector<std::byte> mm::read_file(const std::string &path, std::uint64_t offset, std::uint64_t size) {
    std::vector<char> c;
    if (fs::exists(path)) {
        std::ifstream in(path, std::ios::binary);
        if (size) {
            c.resize(size);
            if (!in.seekg(offset).read(c.data(), size)) throw std::runtime_error("short read in " + path);
        } else
            c.assign(std::istreambuf_iterator<char>(in), {});
    } else {
        const auto url = remote(path);
        if (url.empty()) throw std::runtime_error("cannot open " + path);
        if (const char *helper = std::getenv("FTPREAD")) { // one FTP session for every read: a curl per read took hours
            static FILE *to, *from;
            static std::mutex lock;
            const std::lock_guard hold(lock);
            if (!to) {
                int in[2], out[2];
                if (pipe(in) || pipe(out)) throw std::runtime_error("pipe");
                if (fork() == 0) {
                    dup2(in[0], 0), dup2(out[1], 1), close(in[1]), close(out[0]);
                    const auto host = g_ftp.substr(6, g_ftp.rfind(':') - 6);
                    execlp("python3", "python3", "-I", helper, host.c_str(), nullptr);
                    _exit(127);
                }
                close(in[0]), close(out[1]);
                to = fdopen(in[1], "w"), from = fdopen(out[0], "r");
            }
            std::fprintf(to, "%llu %llu %s\n", (unsigned long long)offset, (unsigned long long)size, url.substr(g_ftp.size()).c_str());
            std::fflush(to);
            long long n = -1;
            if (std::fscanf(from, "%lld", &n) != 1 || std::fgetc(from) != '\n' || n < 0) throw std::runtime_error("cannot read " + url);
            c.resize(static_cast<std::size_t>(n));
            if (n && std::fread(c.data(), 1, c.size(), from) != c.size()) throw std::runtime_error("cannot read " + url);
            return {reinterpret_cast<std::byte *>(c.data()), reinterpret_cast<std::byte *>(c.data()) + c.size()};
        }
        std::string cmd = "curl -sf ";
        if (size) cmd += "-r " + std::to_string(offset) + "-" + std::to_string(offset + size - 1) + " ";
        FILE *p = popen((cmd + "'" + url + "'").c_str(), "r");
        char buf[65536];
        for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, p)) > 0;) c.insert(c.end(), buf, buf + n);
        if (pclose(p) != 0 || (size && c.size() != size)) throw std::runtime_error("cannot read " + url);
    }
    return {reinterpret_cast<std::byte *>(c.data()), reinterpret_cast<std::byte *>(c.data()) + c.size()};
}

void mm::close_files() {}
std::uint64_t mm::micros() {
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
mm::IoTimes mm::io_times() { return {}; }
bool mm::file_exists(const std::string &path) {
    if (fs::exists(path)) return true;
    const auto url = remote(path);
    return !url.empty() && std::system(("curl -sfI '" + url + "' >/dev/null").c_str()) == 0;
}

bool mm::hard_link(const std::string &from, const std::string &to) { // a mod read over FTP has no local file: refused, copied
    std::error_code ec;
    fs::create_hard_link(from, to, ec);
    return !ec;
}

bool mm::rename_file(const std::string &from, const std::string &to) {
    std::error_code ec;
    fs::rename(from, to, ec);
    return !ec;
}

void mm::write_file(const std::string &path, std::span<const std::byte> data) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
    if (!out) throw std::runtime_error("cannot write " + path);
}

void mm::remove_tree(const std::string &path) {
    std::error_code ec;
    fs::remove_all(path, ec);
}

void mm::append_file(const std::string &path, std::span<const std::byte> data) {
    std::ofstream out(path, std::ios::binary | std::ios::app);
    out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
    if (!out) throw std::runtime_error("cannot write " + path);
}

using Ooz = int (*)(const void *, int, void *, std::size_t, int, int, int, void *, std::size_t, void *, void *, void *,
                    std::size_t, int);
static Ooz g_ooz;
static std::int64_t ooz(const void *a, std::int64_t b, void *c, std::int64_t d, int e, int f, int g, void *h,
                        std::int64_t i, void *j, void *k, void *l, std::int64_t m, int n) {
    return g_ooz(a, static_cast<int>(b), c, static_cast<std::size_t>(d), e, f, g, h, static_cast<std::size_t>(i), j, k, l,
                 static_cast<std::size_t>(m), n);
}

// Every bundle of the written TOCs that points into the patch.
static int check(const std::string &out) {
    int failed = 0, bundles = 0, ebx = 0, resources = 0, chunks = 0, toc_chunks = 0;
    // install chunk -> its package folder, from the written layout.toc (persistentIndex and name)
    std::map<std::uint32_t, std::string> dirs;
    const auto raw = mm::read_file(out + "/layout.toc");
    const auto layout = ndb::read({reinterpret_cast<const unsigned char *>(raw.data()) + ndb::envelope_size,
                                   raw.size() - ndb::envelope_size}, "layout.toc", nullptr, {.unique_fields = false});
    if (const auto *m = layout.field("installManifest"); m && m->field("installChunks"))
        for (const auto &c : m->field("installChunks")->children) {
            const auto *name = c.field("name");
            const auto *index = c.field("persistentIndex");
            if (!name || !index || index->payload().size() != 4) continue;
            const auto v = index->payload();
            dirs.emplace(v[0] | (v[1] << 8) | (v[2] << 16) | (static_cast<std::uint32_t>(v[3]) << 24), name->text);
        }
    for (const auto &e : fs::recursive_directory_iterator(out + "/Gen4b")) {
        if (e.path().extension() != ".toc") continue;
        const auto toc = fb::read_toc(mm::read_file(e.path().string()));
        const auto rel = fs::relative(e.path(), out + "/Gen4b").generic_string();
        // The patch archive of the file's install chunk, in that chunk's folder under `out`.
        const auto archive_of = [&](const fb::BundleFileInfo &f) {
            const auto dir = dirs.find(f.location.installChunk);
            if (dir == dirs.end())
                throw std::runtime_error("install chunk " + std::to_string(f.location.installChunk) + " has no folder");
            return mm::read_file(out + "/Gen4b/" + dir->second + "/cas_" + (f.location.archive < 10 ? "0" : "") +
                                     std::to_string(f.location.archive) + ".cas",
                                 f.offset, f.size);
        };
        const auto archive_of_toc = [&](const fb::TocChunk &c) {
            return archive_of(fb::BundleFileInfo{c.location, c.offset, c.size});
        };
        for (const auto &b : toc.bundles) {
            const auto region = fb::read_bundle_region(b.region);
            if (region.files.empty() || !region.files[0].location.patch) continue;
            ++bundles;
            const bool inl = !region.inlineManifest.empty();
            const auto m = fb::read_binary_bundle(inl ? region.inlineManifest : archive_of(region.files[0]));
            std::vector<const fb::BundleAsset *> assets;
            for (const auto *kind : {&m.ebx, &m.resources, &m.chunks})
                for (const auto &a : *kind) assets.push_back(&a);
            const std::size_t at = inl ? 0 : 1;
            if (region.files.size() != at + assets.size()) {
                ++failed;
                std::printf("%s %s: %zu files for %zu assets\n", rel.c_str(), b.name.c_str(), region.files.size(), assets.size());
                continue;
            }
            if (!m.chunks.empty()) {
                const auto &raw = m.chunkMetadata;
                const auto meta = ndb::read({reinterpret_cast<const unsigned char *>(raw.data()), raw.size()}, "chunkMetadata",
                                            nullptr, {.unique_fields = false, .max_entries = 1u << 20});
                if (meta.children.size() != m.chunks.size()) {
                    ++failed;
                    std::printf("%s %s: %zu chunkMetadata entries for %zu chunks\n", rel.c_str(), b.name.c_str(),
                                meta.children.size(), m.chunks.size());
                }
            }
            for (std::size_t k = 0; k < assets.size(); ++k) {
                const auto &f = region.files[at + k];
                if (!f.location.patch) continue;
                const auto &a = *assets[k];
                const auto stored = archive_of(f);
                const auto bytes = fb::decode_cas(stored);
                bool ok = mm::vfs::sha1(stored) == a.sha1 && bytes.size() == a.originalSize;
                if (a.kind == fb::AssetKind::ebx) (void)fb::ebx::read_document(bytes), ++ebx;
                else if (a.kind == fb::AssetKind::resource) ++resources;
                else ++chunks, ok = ok && a.logicalSize == bytes.size();
                if (!ok) {
                    ++failed;
                    std::printf("%s %s: sha1 or size does not match the manifest\n", rel.c_str(), a.name.c_str());
                }
            }
        }
        for (const auto &c : toc.chunks) {
            if (!c.location.patch || c.removed) continue;
            ++toc_chunks;
            (void)fb::decode_cas(archive_of_toc(c));
        }
    }
    std::printf("check: %d bundles in the patch, %d EBX, %d resources, %d chunks and %d TOC chunks read back, %d failed\n",
                bundles, ebx, resources, chunks, toc_chunks, failed);
    return failed;
}

int main(int argc, char **argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: %s <mods mirror> <out> <ps4 ip> [game Data folder]\n", argv[0]);
        return 2;
    }
    const std::string abc = "abc";
    const auto d = mm::vfs::sha1({reinterpret_cast<const std::byte *>(abc.data()), abc.size()});
    const unsigned char want[20]{0xa9, 0x99, 0x3e, 0x36, 0x47, 0x06, 0x81, 0x6a, 0xba, 0x3e,
                                 0x25, 0x71, 0x78, 0x50, 0xc2, 0x6c, 0x9c, 0xd0, 0xd8, 0x9d};
    if (std::memcmp(d.bytes.data(), want, 20)) return std::puts("sha1 wrong"), 1;
    // Padding edges (one or two tail blocks): first 4 bytes of hashlib.sha1(bytes(i % 251 for i in range(n))).
    const std::pair<std::size_t, std::uint32_t> edges[]{{55, 0x8ae2d467}, {56, 0x636e2ec6}, {63, 0x6d942da0}, {64, 0xc6138d51},
                                                        {119, 0x41c89d06}, {120, 0xd3dbd653}, {1000, 0xc9c960a0}};
    for (const auto &[n, top] : edges) {
        std::vector<std::byte> v(n);
        for (std::size_t i = 0; i < n; ++i) v[i] = static_cast<std::byte>(i % 251);
        const auto h = mm::vfs::sha1(v);
        std::uint32_t got = 0;
        for (int i = 0; i < 4; ++i) got = got << 8 | std::to_integer<std::uint32_t>(h.bytes[i]);
        if (got != top) return std::printf("sha1 wrong at %zu bytes\n", n), 1;
    }
    g_mirror = fs::absolute(argv[1]).lexically_normal().string();
    if (!g_mirror.empty() && g_mirror.back() == '/') g_mirror.pop_back();
    g_ftp = std::string("ftp://") + argv[3] + ":2121";
    void *lib = dlopen("tools/ooz/libooz.so", RTLD_NOW);
    if (!lib || !(g_ooz = reinterpret_cast<Ooz>(dlsym(lib, "Ooz_Decompress")))) return std::puts("no libooz"), 1;
    fb::set_oodle_decompress(ooz);
    if (const char *dir = std::getenv("UI_IMAGES")) { // the overlay's game pictures (vfs/ui_images.cpp), as PGM files to look at
        mm::vfs::ui_images(argc > 4 ? argv[4] : "/app0/Data", [&](std::size_t i, std::span<const std::uint8_t> a, std::uint32_t w, std::uint32_t h) {
            std::ofstream out(std::string(dir) + "/" + std::to_string(i) + ".pgm", std::ios::binary);
            out << "P5\n" << w << " " << h << "\n255\n";
            out.write(reinterpret_cast<const char *>(a.data()), static_cast<std::streamsize>(a.size()));
        });
        return 0;
    }
    try {
        std::printf("stamp %s\n", mm::vfs::stamp(g_mirror, "host").c_str());
        const auto t0 = std::chrono::steady_clock::now();
        // REUSE=<an earlier OUT>: its custom maps are moved from there when they read the same (merge.h `reuse`).
        const char *reuse = std::getenv("REUSE");
        if (!mm::vfs::merge(argc > 4 ? argv[4] : "/app0/Data", g_mirror, argv[2], {}, reuse ? reuse : "", "host"))
            return std::puts("nothing merged"), 0;
        std::printf("merge in %.1f s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        return check(argv[2]) != 0;
    } catch (const std::exception &e) {
        std::printf("merge failed: %s\n", e.what());
        return 1;
    }
}
