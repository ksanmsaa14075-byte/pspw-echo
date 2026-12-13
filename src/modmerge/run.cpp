// SPDX-License-Identifier: GPL-3.0-or-later
// The mod merge at boot (src/modmerge/vfs/merge.cpp) and the plugin's file access for it (vfs/io.h). The result is
// /data/OrbiSkate/mods/patch/, which the mods layer (src/features/mods/layer.c) mounts as the game's Patch layer.
// patch.stamp says what it was made from: "patch\n<stamp>" (patch/ holds it) or "none\n<stamp>" (no mod changes
// anything). A merge runs only when the stamp differs. A live merge (modmerge_live, ReSkate live_mods.cpp) writes
// "live\n<stamp>": the boot after it merges again, so the archives lose what the live merges left behind.
#include "features/mods/enabled.h"
#include "modmerge/compat.h"
#include "modmerge/modmerge.h"
#include "modmerge/resource/cas_codec.h"
#include "modmerge/vfs/io.h"
#include "modmerge/vfs/merge.h"
#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>

extern "C" void rs_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
extern "C" void rs_notify(const char *message);
extern "C" int sceKernelOpen(const char *path, int flags, int mode);
extern "C" long sceKernelLseek(int fd, long offset, int whence);
extern "C" unsigned long sceKernelPread(int fd, void *buf, unsigned long size, long offset);
extern "C" long sceKernelWrite(int fd, const void *buf, unsigned long size);
extern "C" int sceKernelClose(int fd);
extern "C" int sceKernelUnlink(const char *path);
extern "C" int sceKernelRmdir(const char *path);
extern "C" int sceKernelRename(const char *from, const char *to);
extern "C" unsigned long sceKernelGetProcessTime(void); // microseconds
extern "C" int malloc_stats_fast(void *stats);
extern "C" int sceKernelAvailableFlexibleMemorySize(unsigned long *size);
extern "C" bool mm_heap_init(void);
extern "C" bool mm_heap_stats(unsigned long long out[4]);
extern "C" void mm_heap_trim(void);
extern "C" int scePthreadAttrInit(void **attr);
extern "C" int scePthreadAttrSetstacksize(void **attr, unsigned long size);
extern "C" int scePthreadAttrDestroy(void **attr);
extern "C" int scePthreadCreate(void **thread, void **attr, void *(*fn)(void *), void *arg, const char *name);
extern "C" int scePthreadJoin(void *thread, void **ret);
extern "C" int scePthreadAttrSetaffinity(void **attr, unsigned long mask);
extern "C" int sceKernelUsleep(unsigned int us);
extern "C" void scePthreadYield(void); // a waiting thread lets the lock's holder run: it may be on the same core
extern "C" int orbis_syscall(int num, ...); // GoldHEN SDK Syscall.c: syscall 0, the number first
extern "C" int sys_sdk_jailbreak(void *backup);
extern "C" int sys_sdk_unjailbreak(void *backup);

namespace fs = std::filesystem;
namespace fb = dingosdk::frostbite;

void mm::log(const char *fmt, ...) {
    char line[768];
    va_list a;
    va_start(a, fmt);
    std::vsnprintf(line, sizeof line, fmt, a);
    va_end(a);
    rs_log("[%lu s] %s", sceKernelGetProcessTime() / 1000000, line); // the time since the game started: which step is slow
}

// Open files, kept between calls: a map reads and writes each archive a hundred thousand times, an open and a close
// each. A file is closed when the last user lets it go after it left the list (forget(), close_files()).
namespace {
struct Open {
    int fd;
    ~Open() { sceKernelClose(fd); }
};
struct Kept {
    std::string path;
    int flags;
    std::shared_ptr<Open> file;
};
std::vector<Kept> g_kept; // the latest last
std::atomic_flag g_kept_lock = ATOMIC_FLAG_INIT;
struct KeptLock {
    KeptLock() { while (g_kept_lock.test_and_set(std::memory_order_acquire)) scePthreadYield(); }
    ~KeptLock() { g_kept_lock.clear(std::memory_order_release); }
};
constexpr std::size_t kKept = 32; // ponytail: oldest out when full; fine for the few archives a merge works on at once

// nullptr when it cannot be opened.
std::shared_ptr<Open> open_kept(const std::string &path, int flags) {
    KeptLock lock;
    for (auto i = g_kept.begin(); i != g_kept.end(); ++i)
        if (i->flags == flags && i->path == path) {
            auto k = std::move(*i);
            g_kept.erase(i);
            g_kept.push_back(std::move(k));
            return g_kept.back().file;
        }
    const int fd = sceKernelOpen(path.c_str(), flags, 0644);
    if (fd < 0) return nullptr;
    if (g_kept.size() == kKept) g_kept.erase(g_kept.begin());
    g_kept.push_back({path, flags, std::make_shared<Open>(fd)});
    return g_kept.back().file;
}
void forget(const std::string &path) {
    KeptLock lock;
    std::erase_if(g_kept, [&](const Kept &k) { return k.path == path || k.path.starts_with(path + "/"); });
}
} // namespace

namespace {
std::atomic<std::uint64_t> g_read_bytes{0}, g_read_us{0}, g_write_bytes{0}, g_write_us{0};
struct Timed {
    std::atomic<std::uint64_t> &bytes, &us;
    std::uint64_t n, t0 = sceKernelGetProcessTime();
    ~Timed() {
        bytes += n;
        us += sceKernelGetProcessTime() - t0;
    }
};
} // namespace

std::uint64_t mm::micros() { return sceKernelGetProcessTime(); }
mm::IoTimes mm::io_times() { return {g_read_bytes, g_read_us, g_write_bytes, g_write_us}; }

void mm::close_files() {
    KeptLock lock;
    g_kept.clear();
}

// Kernel calls, not std::ifstream: the ifstream build crashed the game in Sony's fclose under it after a few thousand
// reads (2026-11-21, signal 10 in libc from ~basic_filebuf).
// A part of a file (an archive's) keeps it open; a whole file (a TOC, the stamp) is closed after.
std::vector<std::byte> mm::read_file(const std::string &path, std::uint64_t offset, std::uint64_t size) {
    std::shared_ptr<Open> file;
    if (size) file = open_kept(path, 0);
    else if (const int fd = sceKernelOpen(path.c_str(), 0, 0); fd >= 0) file = std::make_shared<Open>(fd);
    if (!file) throw std::runtime_error("cannot open " + path);
    const int fd = file->fd;
    if (!size) {
        const long end = sceKernelLseek(fd, 0, 2 /* SEEK_END */);
        size = end > static_cast<long>(offset) ? static_cast<std::uint64_t>(end) - offset : 0;
    }
    std::vector<std::byte> data(size);
    Timed timed{g_read_bytes, g_read_us, size};
    std::uint64_t done = 0;
    while (done < size) {
        const auto n = static_cast<std::int64_t>(sceKernelPread(fd, data.data() + done, size - done, offset + done));
        if (n <= 0) break;
        done += static_cast<std::uint64_t>(n);
    }
    if (done != size) throw std::runtime_error("short read in " + path);
    return data;
}

// link(2) is FreeBSD syscall 9, which the game's libkernel does not export (OpenOrbis stubs: only libkernel_sys has it).
// The game's process may not make one (EPERM); under GoldHEN's jailbreak it does, and both names are one file (console
// probe, orbiskate.log 2026-12-13). The jailbreak lifts the whole process's sandbox for the call: the game waits for
// the boot merge, and the merge links only then (vfs/merge.cpp).
bool mm::hard_link(const std::string &from, const std::string &to) {
    alignas(8) unsigned char backup[128] = {}; // struct jailbreak_backup (GoldHEN.h), 72 bytes
    if (sys_sdk_jailbreak(backup) != 0) return false;
    const int rc = orbis_syscall(9, from.c_str(), to.c_str());
    sys_sdk_unjailbreak(backup);
    return rc == 0;
}

bool mm::rename_file(const std::string &from, const std::string &to) {
    forget(from), forget(to);
    return sceKernelRename(from.c_str(), to.c_str()) == 0;
}

bool mm::file_exists(const std::string &path) {
    std::error_code ec;
    return fs::is_regular_file(path, ec);
}

static void write_all(int fd, const std::string &path, std::span<const std::byte> data) {
    Timed timed{g_write_bytes, g_write_us, data.size()};
    std::size_t done = 0;
    while (done < data.size()) {
        const long n = sceKernelWrite(fd, data.data() + done, data.size() - done);
        if (n <= 0) break;
        done += static_cast<std::size_t>(n);
    }
    if (done != data.size()) throw std::runtime_error("short write in " + path);
}

void mm::write_file(const std::string &path, std::span<const std::byte> data) {
    forget(path); // a kept copy would read the old file
    const int fd = sceKernelOpen(path.c_str(), 0x1 | 0x200 | 0x400, 0644); // O_WRONLY | O_CREAT | O_TRUNC
    if (fd < 0) throw std::runtime_error("cannot create " + path);
    Open close{fd};
    write_all(fd, path, data);
}

// Only the merge thread appends (Archive::put).
void mm::append_file(const std::string &path, std::span<const std::byte> data) {
    const auto file = open_kept(path, 0x1 | 0x8 | 0x200); // O_WRONLY | O_APPEND | O_CREAT
    if (!file) throw std::runtime_error("cannot create " + path);
    write_all(file->fd, path, data);
}

namespace {
constexpr const char *kMods = "/data/OrbiSkate/mods";
// In the stamp: bump it when a change to the merge changes what it writes, so the patch is merged again. Neither the build time
// (every build merged again, 775 s with 4 maps, 2026-11-22) nor RS_VERSION (every plugin update merged again).
constexpr const char *kStampVersion = "merge 2026-12-13.3";

// SceLibcMallocManagedSize (SDK): u16 size, u16 version 1, u32 reserved, then max/current system, max/current in use.
void log_memory() {
    alignas(8) unsigned char raw[256] = {};
    raw[0] = 40;
    raw[2] = 1;
    unsigned long flexible = 0;
    const int heap = malloc_stats_fast(raw);
    const int flex = sceKernelAvailableFlexibleMemorySize(&flexible);
    std::uint64_t m[4];
    std::memcpy(m, raw + 8, sizeof m);
    unsigned long long h[4] = {};
    mm_heap_stats(h);
    rs_log("OrbiSkate: modmerge: memory: libc heap rc %d in use %llu KiB (max %llu); flexible left rc %d %lu KiB; "
           "merge heap in use %llu KiB (max %llu)", heap, (unsigned long long)(m[3] >> 10),
           (unsigned long long)(m[2] >> 10), flex, flexible >> 10, h[3] >> 10, h[2] >> 10);
}

std::string read_text(const std::string &path) {
    try {
        const auto b = mm::read_file(path);
        return {reinterpret_cast<const char *>(b.data()), b.size()};
    } catch (const std::exception &) {
        return {};
    }
}

void write_text(const std::string &path, const std::string &text) {
    mm::write_file(path, {reinterpret_cast<const std::byte *>(text.data()), text.size()});
}

// The step shown by the toast. A spin lock: the ui thread only copies a few bytes under it.
std::atomic_flag g_status_lock = ATOMIC_FLAG_INIT;
std::atomic<int> g_merging{0}; // a merge runs (boot or live)
char g_status[96];
std::set<std::string> g_notified; // the mods a boot merge has shown a notification for (merge thread only)
bool g_notify;                    // a boot merge: a live one has the in-game toast
char g_shown[96];                 // the boot merge's last notification, repeated while it runs (under g_status_lock)
std::atomic_flag g_notify_lock = ATOMIC_FLAG_INIT; // rs_notify fills one static request

void notify(const char *text) {
    while (g_notify_lock.test_and_set(std::memory_order_acquire)) {
    }
    rs_notify(text);
    g_notify_lock.clear(std::memory_order_release);
}

void set_status(const char *text) {
    while (g_status_lock.test_and_set(std::memory_order_acquire)) {
    }
    std::snprintf(g_status, sizeof g_status, "%s", text);
    g_status_lock.clear(std::memory_order_release);
}
} // namespace

// Kernel calls: fs::remove_all leaves directories behind on the console (an empty patch.new stayed, 2026-11-22).
void mm::remove_tree(const std::string &path) {
    forget(path);
    if (sceKernelUnlink(path.c_str()) == 0 || sceKernelRmdir(path.c_str()) == 0) return;
    std::error_code ec;
    std::vector<std::string> children;
    for (const auto &e : fs::directory_iterator(path, ec)) children.push_back(e.path().string());
    if (ec) return; // not there (or not a folder)
    for (const auto &c : children) mm::remove_tree(c);
    const int rc = sceKernelRmdir(path.c_str());
    if (rc != 0) rs_log("OrbiSkate: modmerge: %s not removed (0x%x)", path.c_str(), rc);
}

// "owner-Package_Name", the launcher's folder: "Package Name (owner)".
static std::string display_name(const std::string &folder) {
    const auto dash = folder.find('-');
    auto name = dash == std::string::npos ? folder : folder.substr(dash + 1);
    std::replace(name.begin(), name.end(), '_', ' ');
    return dash == std::string::npos ? name : name + " (" + folder.substr(0, dash) + ")";
}

// The merge's workers: the game waits for the merge at boot, its six cores are free. One thread per core but the
// calling one, made for each call (a few hundred per map, each a fraction of a millisecond beside the work it does).
void mm::parallel(std::size_t n, const std::function<void(std::size_t)> &fn) {
    struct Run {
        const std::function<void(std::size_t)> *fn;
        std::size_t n;
        std::atomic<std::size_t> next{0};
    } run{&fn, n};
    const auto loop = +[](void *arg) -> void * {
        auto &r = *static_cast<Run *>(arg);
        for (std::size_t i; (i = r.next.fetch_add(1, std::memory_order_relaxed)) < r.n;) (*r.fn)(i);
        return nullptr;
    };
    constexpr int kMore = 5;
    static std::atomic<bool> told{false};
    void *threads[kMore];
    int started = 0;
    while (started < kMore && static_cast<std::size_t>(started) + 1 < n) {
        void *attr = nullptr;
        scePthreadAttrInit(&attr);
        scePthreadAttrSetstacksize(&attr, 1ul << 20);
        const int aff = scePthreadAttrSetaffinity(&attr, 0x3F); // cores 0-5, the game's
        const int rc = scePthreadCreate(&threads[started], &attr, loop, &run, "modmerge worker");
        scePthreadAttrDestroy(&attr);
        if (!told.exchange(true)) rs_log("OrbiSkate: modmerge: workers: affinity rc 0x%x, first create rc 0x%x", aff, rc);
        if (rc != 0) break;
        ++started;
    }
    loop(&run);
    for (int i = 0; i < started; ++i) scePthreadJoin(threads[i], nullptr);
}

void mm::progress(const std::string &what, std::size_t index, std::size_t total) {
    char text[96];
    const auto colon = what.find(':'); // "map:<mod>": the toast shows the rest
    std::snprintf(text, sizeof text, "Merging %.70s...", what.c_str() + (colon == std::string::npos ? 0 : colon + 1));
    set_status(text);
    // Before the game draws (boot merge), the system notifications are all there is to see: one per mod, the first time
    // the merge reaches it, then the custom maps' steps (their new superbundles, the longest part) and the patch.
    if (!g_notify || !g_notified.insert(what).second) return;
    if (what == "the patch") std::snprintf(text, sizeof text, "Writing the mod patch");
    else if (what == "the game index") std::snprintf(text, sizeof text, "Custom maps\nIndexing the game's files (once)");
    else if (what == "maps kept") std::snprintf(text, sizeof text, "Custom maps\n%zu of %zu kept from the last merge", index, total);
    else if (what.rfind("map:", 0) == 0)
        std::snprintf(text, sizeof text, "Building custom map %zu/%zu\n%.70s", index, total, display_name(what.substr(4)).c_str());
    else if (total) std::snprintf(text, sizeof text, "Merging mod %zu/%zu\n%.75s", index, total, display_name(what).c_str());
    else std::snprintf(text, sizeof text, "Merging mod\n%.80s", display_name(what).c_str());
    while (g_status_lock.test_and_set(std::memory_order_acquire)) {
    }
    std::snprintf(g_shown, sizeof g_shown, "%s", text);
    g_status_lock.clear(std::memory_order_release);
    notify(text);
}

extern "C" int modmerge_status(char *out, unsigned n) {
    if (!g_merging.load(std::memory_order_acquire)) return 0;
    if (out && n) {
        while (g_status_lock.test_and_set(std::memory_order_acquire)) {
        }
        std::snprintf(out, n, "%s", g_status[0] ? g_status : "Merging mods...");
        g_status_lock.clear(std::memory_order_release);
    }
    return 1;
}

namespace {
void run() {
    const std::string root = kMods, patch = root + "/patch", fresh = root + "/patch.new", stamp_file = root + "/patch.stamp";
    std::error_code ec;
    try {
        if (!mm::file_exists(root + "/mods.json")) {
            if (fs::exists(patch, ec) || fs::exists(stamp_file, ec)) {
                mm::remove_tree(patch);
                mm::remove_tree(stamp_file);
                rs_log("OrbiSkate: modmerge: no mods.json, the last patch is removed");
            }
            return;
        }
        const auto stamp = mm::vfs::stamp(root, kStampVersion);
        const auto last = read_text(stamp_file);
        if (last == "none\n" + stamp || (last == "patch\n" + stamp && mm::file_exists(patch + "/layout.toc"))) {
            rs_log("OrbiSkate: modmerge: mods unchanged since the last merge (%s), %s", stamp.c_str(),
                   last[0] == 'p' ? "patch kept" : "no patch");
            char text[64];
            const auto n = enabled_mods().size();
            std::snprintf(text, sizeof text, "%zu mod%s loaded", n, n == 1 ? "" : "s");
            notify(text);
            return;
        }
        rs_log("OrbiSkate: modmerge: merging (stamp %s, last '%.6s')", stamp.c_str(), last.c_str());
        notify("Mods changed: merging them\nThe game starts once it is done");
        g_notified.clear();
        g_notify = true;
        mm::remove_tree(stamp_file);
        mm::remove_tree(fresh);
        fs::create_directories(fresh);
        const unsigned long start = sceKernelGetProcessTime();
        const bool changed = mm::vfs::merge("/app0/Data", root, fresh, {}, patch, kStampVersion);
        mm::remove_tree(patch);
        if (!changed)
            mm::remove_tree(fresh);
        else if (sceKernelRename(fresh.c_str(), patch.c_str()) != 0)
            throw std::runtime_error("cannot rename " + fresh);
        write_text(stamp_file, (changed ? "patch\n" : "none\n") + stamp);
        const unsigned long ms = (sceKernelGetProcessTime() - start) / 1000;
        rs_log("OrbiSkate: modmerge: %s in %lu ms", changed ? "patch written" : "nothing to patch", ms);
        char text[128];
        std::snprintf(text, sizeof text, changed ? "Mods merged in %lu s" : "Mods merged in %lu s\nNothing the PS4 game can use",
                      (ms + 999) / 1000);
        notify(text);
    } catch (const std::exception &e) {
        rs_log("OrbiSkate: modmerge: merge failed, the game runs without mods: %.300s", e.what());
        notify("Mod merge failed\nPlaying without mods");
        mm::remove_tree(fresh);
        mm::remove_tree(patch);
        mm::remove_tree(stamp_file);
    } catch (...) {
        rs_log("OrbiSkate: modmerge: merge failed (unknown exception), the game runs without mods");
        notify("Mod merge failed\nPlaying without mods");
        mm::remove_tree(fresh);
        mm::remove_tree(patch);
        mm::remove_tree(stamp_file);
    }
}

// Live merge (ReSkate live_mods.cpp) over the patch the game has mounted: the archives grow in place, the new TOCs are
// written aside, then renamed over the mounted ones. A TOC the new mods no longer change goes back to the game's own.
// The game reads a superbundle's TOC when it mounts it (notes/re/mods_live_merge.md): a level loaded after this may see
// the new TOCs. 0 applied, 1 restart needed (the next boot merges), 2 nothing changed, -1 failed.
int run_live() {
    const std::string root = kMods, patch = root + "/patch", staging = root + "/.patch-live",
                      stamp_file = root + "/patch.stamp";
    std::error_code ec;
    try {
        if (!mm::file_exists(root + "/mods.json")) return 1;
        const auto stamp = mm::vfs::stamp(root, kStampVersion);
        const auto last = read_text(stamp_file);
        if (last == "patch\n" + stamp || last == "live\n" + stamp) {
            rs_log("OrbiSkate: modmerge: live: mods unchanged (%s)", stamp.c_str());
            return 2;
        }
        rs_log("OrbiSkate: modmerge: live: merging (stamp %s, last '%.6s')", stamp.c_str(), last.c_str());
        mm::remove_tree(staging);
        fs::create_directories(staging);
        const unsigned long start = sceKernelGetProcessTime();
        mm::vfs::merge("/app0/Data", root, staging, patch);
        // Every TOC of the mounted patch: the staged one, or the game's own when no mod changes it any more.
        std::vector<std::string> tocs;
        for (auto it = fs::recursive_directory_iterator(patch + "/Gen4b", ec); !ec && it != fs::end(it); it.increment(ec))
            if (it->path().extension() == ".toc") tocs.push_back(fs::relative(it->path(), patch, ec).string());
        for (auto it = fs::recursive_directory_iterator(staging + "/Gen4b", ec); !ec && it != fs::end(it); it.increment(ec))
            if (it->path().extension() == ".toc") {
                const auto rel = fs::relative(it->path(), staging, ec).string();
                if (std::find(tocs.begin(), tocs.end(), rel) == tocs.end()) tocs.push_back(rel);
            }
        std::size_t staged = 0, restored = 0;
        for (const auto &rel : tocs) {
            const auto to = patch + "/" + rel, tmp = to + ".tmp";
            std::string from = staging + "/" + rel;
            if (!mm::file_exists(from)) {
                const auto base = mm::read_file("/app0/Data/" + rel);
                mm::write_file(tmp, base);
                from = tmp;
                ++restored;
            } else {
                ++staged;
            }
            fs::create_directories(fs::path(to).parent_path(), ec);
            if (sceKernelRename(from.c_str(), to.c_str()) != 0) throw std::runtime_error("cannot replace " + to);
        }
        mm::remove_tree(staging);
        write_text(stamp_file, "live\n" + stamp);
        rs_log("OrbiSkate: modmerge: live: %zu TOCs replaced, %zu back to the game's, in %lu ms", staged, restored,
               (sceKernelGetProcessTime() - start) / 1000);
        return 0;
    } catch (const mm::vfs::NeedsRestart &e) {
        rs_log("OrbiSkate: modmerge: live: restart needed: %.300s", e.what());
        mm::remove_tree(staging);
        mm::remove_tree(stamp_file); // the next boot merges
        return 1;
    } catch (const std::exception &e) {
        rs_log("OrbiSkate: modmerge: live: merge failed, the next boot merges again: %.300s", e.what());
    } catch (...) {
        rs_log("OrbiSkate: modmerge: live: merge failed (unknown exception), the next boot merges again");
    }
    mm::remove_tree(staging);
    mm::remove_tree(stamp_file);
    return -1;
}

std::atomic<bool> g_oodle{false}; // modmerge_run set the decoder

struct Job {
    bool live;
    int result;
    std::atomic<bool> done{false};
};

void *worker(void *arg) {
    auto *job = static_cast<Job *>(arg);
    const mm::ExactFloats exact;
    set_status("Merging mods...");
    g_merging.store(1, std::memory_order_release);
    if (job->live)
        job->result = run_live();
    else
        run();
    g_merging.store(0, std::memory_order_release);
    g_notify = false;
    mm_heap_trim();
    log_memory();
    job->done.store(true, std::memory_order_release);
    return nullptr;
}

// 4 MiB stack: EBX reading recurses up to 128 nested types, and a stack overflow kills the game without a log line
// (the crash handler has no alternate stack); 512 KiB crashed the game in the EBX pass (2026-11-21).
bool on_merge_thread(Job &job) {
    void *attr = nullptr, *thread = nullptr;
    scePthreadAttrInit(&attr);
    scePthreadAttrSetstacksize(&attr, 4ul * 1024 * 1024);
    const int rc = scePthreadCreate(&thread, &attr, worker, &job, "modmerge");
    scePthreadAttrDestroy(&attr);
    if (rc != 0) {
        rs_log("OrbiSkate: modmerge: thread not started (0x%x), no merge", rc);
        return false;
    }
    // A notification shows about 5 s and a custom map takes minutes: while a boot merge runs, its last step comes
    // again every 10 s with the time so far, so the screen never stays empty.
    for (unsigned s = 1; !job.done.load(std::memory_order_acquire); ++s) {
        sceKernelUsleep(1000000);
        if (s % 10 || !g_notify) continue;
        char text[160];
        while (g_status_lock.test_and_set(std::memory_order_acquire)) {
        }
        std::snprintf(text, sizeof text, "%s\nStill merging: %u:%02u", g_shown[0] ? g_shown : "Merging mods", s / 60, s % 60);
        g_status_lock.clear(std::memory_order_release);
        notify(text);
    }
    scePthreadJoin(thread, nullptr);
    return true;
}
} // namespace

extern "C" void modmerge_run(void *oodle) {
    fb::set_oodle_decompress(reinterpret_cast<fb::OodleDecompress>(oodle));
    g_oodle.store(oodle != nullptr);
    if (!mm_heap_init()) {
        rs_log("OrbiSkate: modmerge: no heap of its own, no merge (the game's libc heap is too small)");
        return;
    }
    Job job{false, 0};
    on_merge_thread(job);
}

extern "C" int modmerge_live(int mounted) {
    if (!g_oodle.load() || !mm_heap_init()) return -1; // only after modmerge_run, which set the decoder
    Job job{mounted != 0, 1};
    if (!on_merge_thread(job)) return -1;
    return mounted ? job.result : 1; // not mounted: run() wrote the patch the next boot mounts
}

namespace {
struct UiImage {
    const unsigned char *alpha;
    int w, h;
};
UiImage g_ui[mm::vfs::ui_image_count];
std::atomic<bool> g_ui_read{false};
} // namespace

extern "C" int modmerge_ui_images(void) {
    if (!g_oodle.load() || !mm_heap_init()) return 0;
    alignas(16) static unsigned char pool[192 * 1024]; // the 13 at vfs/ui_images.cpp's sides: 172 KiB
    std::size_t used = 0;
    int read = 0;
    try {
        mm::vfs::ui_images("/app0/Data", [&](std::size_t i, std::span<const std::uint8_t> a, std::uint32_t w, std::uint32_t h) {
            if (used + a.size() > sizeof(pool)) return rs_log("OrbiSkate: game images: no room for picture %zu", i);
            std::memcpy(pool + used, a.data(), a.size());
            g_ui[i] = {pool + used, static_cast<int>(w), static_cast<int>(h)};
            used += a.size(), ++read;
        });
    } catch (const std::exception &e) {
        rs_log("OrbiSkate: game images: %.200s", e.what());
    } catch (...) {
        rs_log("OrbiSkate: game images: unknown exception");
    }
    g_ui_read.store(true, std::memory_order_release);
    rs_log("OrbiSkate: game images: %d of %zu read, %zu KiB", read, mm::vfs::ui_image_count, used >> 10);
    return read;
}

extern "C" const unsigned char *modmerge_ui_image(int index, int *w, int *h) {
    if (!g_ui_read.load(std::memory_order_acquire) || index < 0 || index >= static_cast<int>(mm::vfs::ui_image_count)) return nullptr;
    *w = g_ui[index].w, *h = g_ui[index].h;
    return g_ui[index].alpha;
}

extern "C" int modmerge_map_picture(const char *mod, const char *level, unsigned char *out, unsigned long cap,
                                    unsigned long *size, unsigned *format, unsigned *width, unsigned *height) {
    if (!g_oodle.load() || !mm_heap_init()) return 0; // the decoder is the eboot's, set by modmerge_run
    try {
        const auto p = mm::vfs::map_picture(std::string(kMods) + "/" + mod, level);
        if (p.header.empty() || p.pixels.size() > cap) return 0;
        std::uint32_t type{}, fmt{};
        std::uint16_t w{}, h{};
        std::memcpy(&type, p.header.data() + 0x08, 4); // offsets as texture_ps4.cpp's
        std::memcpy(&fmt, p.header.data() + 0x0c, 4);
        std::memcpy(&w, p.header.data() + 0x16, 2);
        std::memcpy(&h, p.header.data() + 0x18, 2);
        if (type != 0) return 0;
        std::memcpy(out, p.pixels.data(), p.pixels.size());
        *size = p.pixels.size(), *format = fmt, *width = w, *height = h;
        return 1;
    } catch (const std::exception &e) {
        rs_log("OrbiSkate: map picture of %s: %.200s", mod, e.what());
    } catch (...) {
        rs_log("OrbiSkate: map picture of %s: unknown exception", mod);
    }
    return 0;
}
