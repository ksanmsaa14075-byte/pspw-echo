// SPDX-License-Identifier: GPL-3.0-or-later
// Mods in game (src/features/mods/live.h): the launcher's catalog and install (Launcher/src/mods.cpp, mod_order.cpp)
// and the live merge (ReSkate live_mods.cpp, here run.cpp modmerge_live). Every download, extraction and merge runs on
// a job thread of its own, never on the game's or the overlay's. mods.json is only touched under g_files.
#include "features/mods/live.h"
#include "modmerge/modmerge.h"
#include "modmerge/vfs/io.h"

#include "miniz.h"
#include "rapidjson/document.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

extern "C" {
void rs_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int rs_download_max(const char *url, const char *path, unsigned long max);
int rs_download_status(void);
int cfg_enabled(const char *key);
int mods_patch_mounted(void); // features/mods/layer.c
int sceKernelOpen(const char *path, int flags, int mode);
long sceKernelLseek(int fd, long offset, int whence);
unsigned long sceKernelPread(int fd, void *buf, unsigned long size, long offset);
long sceKernelPwrite(int fd, const void *buf, unsigned long size, long offset);
int sceKernelClose(int fd);
int sceKernelUnlink(const char *path);
int sceKernelRename(const char *from, const char *to);
int sceKernelUsleep(unsigned int us);
int scePthreadAttrInit(void **attr);
int scePthreadAttrSetstacksize(void **attr, unsigned long size);
int scePthreadAttrDestroy(void **attr);
int scePthreadCreate(void **thread, void **attr, void *(*fn)(void *), void *arg, const char *name);
int scePthreadDetach(void *thread);
}

namespace fs = std::filesystem;

namespace {
constexpr const char *kMods = "/data/OrbiSkate/mods", *kCache = "/data/OrbiSkate/cache";
// The launcher's catalog (Launcher/src/config.h THUNDERSTORE_LISTING_URL): the plain listing, the index one is gzipped.
constexpr const char *kListing = "https://thunderstore.io/c/reskate/api/v1/package/";

class SpinLock {
public:
    explicit SpinLock(std::atomic_flag &f) : f_(f) {
        while (f_.test_and_set(std::memory_order_acquire)) sceKernelUsleep(1000);
    }
    ~SpinLock() { f_.clear(std::memory_order_release); }

private:
    std::atomic_flag &f_;
};

std::atomic_flag g_files = ATOMIC_FLAG_INIT;  // mods.json and the mods folder: install, order changes, merge
std::atomic_flag g_text = ATOMIC_FLAG_INIT;   // g_message and g_catalog
std::atomic<int> g_jobs{0}, g_applying{0}, g_reload{0}, g_catalog_state{0};
std::atomic<int> g_apply_job{0}, g_apply_want{0}; // an apply job exists; what it must do next: 0, 1 apply, 2 + reload
std::atomic<unsigned> g_listing{0};
std::atomic<unsigned> g_serial{1}, g_message_serial{0};
char g_message[200];

void say(const char *fmt, const char *arg = "") {
    SpinLock lock(g_text);
    std::snprintf(g_message, sizeof g_message, fmt, arg);
    g_message_serial.fetch_add(1);
    rs_log("OrbiSkate: mods: %s", g_message);
}

std::string fold(std::string s) {
    for (auto &c : s)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}

// Launcher/src/mod_order.cpp valid_name.
bool valid_name(const std::string &n) {
    if (n.empty() || n.size() > 64 || n[0] == '.' || fold(n) == "patch") return false;
    for (char c : n)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '_' ||
              c == '-' || c == '.'))
            return false;
    return true;
}

std::string read_text(const std::string &path) {
    try {
        const auto b = mm::read_file(path);
        return {reinterpret_cast<const char *>(b.data()), b.size()};
    } catch (const std::exception &) {
        return {};
    }
}

// --- mods.json (Launcher/src/mod_order.cpp) ---------------------------------------------------------------------
struct Row {
    std::string name;
    bool enabled;
};

std::vector<Row> read_rows() {
    std::vector<Row> listed;
    rapidjson::Document j;
    const auto t = read_text(std::string(kMods) + "/mods.json");
    if (!t.empty() && !j.Parse(t.c_str(), t.size()).HasParseError() && j.IsObject() && j.HasMember("mods") &&
        j["mods"].IsArray())
        for (const auto &r : j["mods"].GetArray()) {
            if (!r.IsObject() || !r.HasMember("name") || !r["name"].IsString()) continue;
            const std::string name = r["name"].GetString();
            const bool on = !r.HasMember("enabled") || !r["enabled"].IsBool() || r["enabled"].GetBool();
            if (valid_name(name) && std::none_of(listed.begin(), listed.end(), [&](const Row &k) { return fold(k.name) == fold(name); }))
                listed.push_back({name, on});
        }
    std::vector<std::string> disk;
    std::error_code ec;
    for (const auto &e : fs::directory_iterator(kMods, ec))
        if (valid_name(e.path().filename().string()) && e.is_directory(ec)) disk.push_back(e.path().filename().string());
    std::sort(disk.begin(), disk.end(), [](const std::string &a, const std::string &b) { return fold(a) < fold(b); });
    std::vector<Row> out;
    for (const auto &r : listed) {
        auto it = std::find_if(disk.begin(), disk.end(), [&](const std::string &d) { return fold(d) == fold(r.name); });
        if (it == disk.end()) continue;
        out.push_back({*it, r.enabled});
        disk.erase(it);
    }
    for (auto &d : disk) out.push_back({d, true}); // a new mod goes last, enabled
    return out;
}

bool write_rows(const std::vector<Row> &rows) {
    std::string o = "{\n  \"schema\": 1,\n  \"mods\": [";
    for (std::size_t i = 0; i < rows.size(); i++) {
        if (!valid_name(rows[i].name)) return false; // names go into JSON unescaped
        o += std::string(i ? "," : "") + "\n    {\"name\": \"" + rows[i].name + "\", \"enabled\": " +
             (rows[i].enabled ? "true" : "false") + "}";
    }
    o += rows.empty() ? "]\n}\n" : "\n  ]\n}\n";
    const std::string target = std::string(kMods) + "/mods.json", tmp = target + ".tmp";
    try {
        std::error_code ec;
        fs::create_directories(kMods, ec);
        mm::write_file(tmp, {reinterpret_cast<const std::byte *>(o.data()), o.size()});
    } catch (const std::exception &) {
        return false;
    }
    if (sceKernelRename(tmp.c_str(), target.c_str()) != 0) return false;
    g_serial.fetch_add(1);
    return true;
}

std::string version_of(const std::string &folder) {
    rapidjson::Document j;
    const auto t = read_text(std::string(kMods) + "/" + folder + "/manifest.json");
    if (t.empty() || j.Parse(t.c_str(), t.size()).HasParseError() || !j.IsObject() || !j.HasMember("version_number") ||
        !j["version_number"].IsString())
        return {};
    return j["version_number"].GetString();
}

// --- catalog (Launcher/src/mods.cpp fetch_listing) ----------------------------------------------------------------
struct Package {
    std::string id, title, owner, version, description, url;
    unsigned long long size = 0, downloads = 0;
    std::vector<std::string> deps;
};
std::vector<Package> g_catalog; // under g_text

const char *str(const rapidjson::Value &o, const char *key) {
    return o.IsObject() && o.HasMember(key) && o[key].IsString() ? o[key].GetString() : "";
}

void add_package(const rapidjson::Value &p, std::vector<Package> &out) {
    if (!p.IsObject() || !p.HasMember("versions") || !p["versions"].IsArray() || p["versions"].Empty()) return;
    if (p.HasMember("is_deprecated") && p["is_deprecated"].IsBool() && p["is_deprecated"].GetBool()) return;
    const auto &vs = p["versions"];
    const auto &v = vs[0]; // newest first
    Package k;
    k.id = str(p, "full_name");
    k.title = str(p, "name");
    std::replace(k.title.begin(), k.title.end(), '_', ' ');
    k.owner = str(p, "owner");
    k.version = str(v, "version_number");
    k.description = str(v, "description");
    k.url = str(v, "download_url");
    if (v.HasMember("file_size") && v["file_size"].IsNumber()) k.size = static_cast<unsigned long long>(v["file_size"].GetDouble());
    for (const auto &x : vs.GetArray())
        if (x.IsObject() && x.HasMember("downloads") && x["downloads"].IsNumber())
            k.downloads += static_cast<unsigned long long>(x["downloads"].GetDouble());
    if (v.HasMember("dependencies") && v["dependencies"].IsArray())
        for (const auto &d : v["dependencies"].GetArray())
            if (d.IsString()) k.deps.emplace_back(d.GetString());
    // Thunderstore's own CDN only: the download goes nowhere the catalog did not come from.
    if (valid_name(k.id) && k.url.rfind("https://thunderstore.io/", 0) == 0) out.push_back(std::move(k));
}

bool fetch_catalog() {
    g_catalog_state.store(1);
    std::error_code ec;
    fs::create_directories(kCache, ec);
    const std::string path = std::string(kCache) + "/listing-" + std::to_string(g_listing.fetch_add(1)) + ".json";
    if (!rs_download_max(kListing, path.c_str(), 64ul << 20)) {
        char why[64];
        std::snprintf(why, sizeof why, "%d", rs_download_status());
        say("Catalog download failed (HTTP %s)", why);
        g_catalog_state.store(3);
        return false;
    }
    std::vector<Package> out;
    {
        const auto body = read_text(path);
        // ~8 MB: one package at a time, as the launcher does.
        std::size_t i = body.find('['), depth = 0, start = 0;
        for (; i != std::string::npos && i < body.size(); i++) {
            const char c = body[i];
            if (c == '"') {
                for (i++; i < body.size() && body[i] != '"'; i++)
                    if (body[i] == '\\') i++;
            } else if (c == '{') {
                if (depth++ == 0) start = i;
            } else if (c == '}' && depth && --depth == 0) {
                rapidjson::Document p;
                if (!p.Parse(body.data() + start, i - start + 1).HasParseError()) add_package(p, out);
            }
        }
    }
    sceKernelUnlink(path.c_str());
    std::sort(out.begin(), out.end(), [](const Package &a, const Package &b) { return a.downloads > b.downloads; });
    const auto n = out.size();
    {
        SpinLock lock(g_text);
        g_catalog.swap(out);
    }
    if (!n) {
        say("The catalog has no mods");
        g_catalog_state.store(3);
        return false;
    }
    g_catalog_state.store(2);
    rs_log("OrbiSkate: mods: catalog: %zu packages", n);
    return true;
}

// --- install (Launcher/src/mods.cpp extract / install) ------------------------------------------------------------
bool program_name(std::string n) {
    n = fold(n);
    static const char *ext[] = {".prx", ".sprx", ".elf", ".self", ".oelf", ".dll", ".exe", ".so", ".dylib", ".bat",
                                ".cmd", ".ps1", ".sh", ".pkg"};
    for (auto e : ext) {
        const std::size_t k = std::strlen(e);
        if (n.size() >= k && n.compare(n.size() - k, k, e) == 0) return true;
    }
    return false;
}

struct Out {
    int fd;
    unsigned char head[4];
    std::size_t got;
};

std::size_t zip_read(void *fd, mz_uint64 ofs, void *buf, std::size_t n) {
    return sceKernelPread(static_cast<int>(reinterpret_cast<intptr_t>(fd)), buf, n, static_cast<long>(ofs));
}

std::size_t zip_write(void *o, mz_uint64 ofs, const void *buf, std::size_t n) {
    auto *out = static_cast<Out *>(o);
    for (std::size_t i = 0; out->got < 4 && i < n; ++i) out->head[out->got++] = static_cast<const unsigned char *>(buf)[i];
    const long w = sceKernelPwrite(out->fd, buf, n, static_cast<long>(ofs));
    return w == static_cast<long>(n) ? n : 0;
}

// Unpacked beside the folder, then renamed over it: all or nothing. Program files are never kept.
bool extract(const std::string &zip, const std::string &folder) {
    const int fd = sceKernelOpen(zip.c_str(), 0, 0);
    if (fd < 0) return false;
    const long size = sceKernelLseek(fd, 0, 2);
    mz_zip_archive z;
    std::memset(&z, 0, sizeof z);
    z.m_pRead = zip_read;
    z.m_pIO_opaque = reinterpret_cast<void *>(static_cast<intptr_t>(fd));
    if (size <= 0 || !mz_zip_reader_init(&z, static_cast<mz_uint64>(size), 0)) {
        sceKernelClose(fd);
        say("%s: not a valid zip", folder.c_str());
        return false;
    }
    const std::string tmp = std::string(kMods) + "/.tmp-" + folder, final_dir = std::string(kMods) + "/" + folder;
    mm::remove_tree(tmp);
    std::error_code ec;
    bool ok = fs::create_directories(tmp, ec);
    std::size_t files = 0, skipped = 0;
    for (mz_uint i = 0; ok && i < mz_zip_reader_get_num_files(&z); i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&z, i, &st)) {
            ok = false;
            break;
        }
        std::string name = st.m_filename;
        std::replace(name.begin(), name.end(), '\\', '/');
        if (name.empty() || name[0] == '/' || name.find("..") != std::string::npos) continue; // zip slip
        const std::string dest = tmp + "/" + name;
        if (mz_zip_reader_is_file_a_directory(&z, i)) {
            fs::create_directories(dest, ec);
            continue;
        }
        if (program_name(name)) {
            ++skipped;
            continue;
        }
        fs::create_directories(fs::path(dest).parent_path(), ec);
        Out out{sceKernelOpen(dest.c_str(), 0x1 | 0x200 | 0x400, 0644), {}, 0};
        ok = out.fd >= 0 && mz_zip_reader_extract_to_callback(&z, i, zip_write, &out, 0);
        if (out.fd >= 0) sceKernelClose(out.fd);
        const unsigned char *b = out.head;
        if (ok && ((out.got == 4 && (!std::memcmp(b, "\x7f" "ELF", 4) || !std::memcmp(b, "\x4f\x15\x3d\x1d", 4))) ||
                   (out.got >= 2 && b[0] == 'M' && b[1] == 'Z'))) {
            sceKernelUnlink(dest.c_str());
            ++skipped;
            continue;
        }
        if (ok) ++files;
        else rs_log("OrbiSkate: mods: %s: cannot extract %.200s", folder.c_str(), name.c_str());
    }
    mz_zip_reader_end(&z);
    sceKernelClose(fd);
    if (ok) {
        mm::remove_tree(final_dir); // its mods.json row (order, enabled) stays
        ok = sceKernelRename(tmp.c_str(), final_dir.c_str()) == 0;
    }
    if (!ok) mm::remove_tree(tmp);
    rs_log("OrbiSkate: mods: %s: %s, %zu files, %zu program files left out", folder.c_str(), ok ? "installed" : "FAILED",
           files, skipped);
    return ok;
}

bool install_one(const Package &p) {
    std::error_code ec;
    fs::create_directories(kCache, ec);
    fs::create_directories(kMods, ec);
    const std::string zip = std::string(kCache) + "/" + p.id + ".zip";
    say("Downloading %s...", p.id.c_str());
    // A mod runs to hundreds of MB; the catalog's own size, with room for a newer upload, else 2 GiB.
    const unsigned long max = p.size ? static_cast<unsigned long>(p.size) * 2 + (1ul << 20) : 2ul << 30;
    if (!rs_download_max(p.url.c_str(), zip.c_str(), max)) {
        char why[96];
        std::snprintf(why, sizeof why, "%.64s (HTTP %d)", p.id.c_str(), rs_download_status());
        say("Download failed: %s", why);
        return false;
    }
    say("Extracting %s...", p.id.c_str());
    bool ok;
    {
        SpinLock lock(g_files);
        ok = extract(zip, p.id);
        if (ok) { // enabled, last in the load order when new
            auto rows = read_rows();
            for (auto &r : rows)
                if (fold(r.name) == fold(p.id)) r.enabled = true;
            ok = write_rows(rows);
        }
    }
    sceKernelUnlink(zip.c_str());
    if (!ok) say("Install failed: %s", p.id.c_str());
    return ok;
}

std::string dep_folder(const std::string &dep) {
    const auto i = dep.rfind('-');
    return i == std::string::npos ? dep : dep.substr(0, i);
}

int install(const std::string &id) {
    if (g_catalog_state.load() != 2 && !fetch_catalog()) return -1;
    std::vector<Package> catalog;
    {
        SpinLock lock(g_text);
        catalog = g_catalog;
    }
    const auto find = [&](const std::string &name) -> const Package * {
        for (const auto &k : catalog)
            if (fold(k.id) == fold(name)) return &k;
        return nullptr;
    };
    const Package *pkg = find(id);
    if (!pkg) {
        say("%s is not in the catalog", id.c_str());
        return -1;
    }
    std::vector<const Package *> order; // dependencies first
    std::vector<std::string> seen;
    const auto visit = [&](const auto &self, const Package &p) -> void {
        if (std::find(seen.begin(), seen.end(), p.id) != seen.end() || seen.size() > 64) return;
        seen.push_back(p.id);
        for (const auto &d : p.deps) {
            const auto f = dep_folder(d);
            std::error_code ec;
            if (fs::is_directory(std::string(kMods) + "/" + f, ec)) continue;
            if (const Package *k = find(f)) self(self, *k);
        }
        order.push_back(&p);
    };
    visit(visit, *pkg);
    for (const auto *p : order)
        if (!install_one(*p)) return -1;
    say("Installed %s", pkg->id.c_str());
    return 0;
}

// --- jobs -----------------------------------------------------------------------------------------------------------
struct Job {
    int kind; // 0 catalog, 1 install, 2 apply
    std::string id;
    bool reload;
};

void apply(bool reload) {
    if (!cfg_enabled("mods_live")) {
        say("Mods saved: they apply at the next start");
        return;
    }
    g_applying.store(1);
    int rc;
    {
        SpinLock lock(g_files);
        rc = modmerge_live(mods_patch_mounted());
    }
    g_applying.store(0);
    switch (rc) {
    case 0:
        say(reload ? "Mods applied: reloading the level" : "Mods applied: they show from the next level load");
        if (reload) g_reload.store(1);
        break;
    case 2: say("Mods unchanged"); break;
    case 1: say("Mods saved: restart the game to apply them"); break;
    default: say("Mod merge failed (see the log): the next start merges again"); break;
    }
}

void *job_main(void *arg) {
    Job *job = static_cast<Job *>(arg);
    try {
        if (job->kind == 0) fetch_catalog();
        else if (job->kind == 1) install(job->id);
        else
            for (;;) {
                if (const int want = g_apply_want.exchange(0)) {
                    apply(want == 2);
                    continue;
                }
                g_apply_job.store(0);
                int idle = 0; // a request between the exchange and here found the job still there
                if (!g_apply_want.load() || !g_apply_job.compare_exchange_strong(idle, 1)) break;
            }
    } catch (const std::exception &e) {
        say("Mods job failed: %.150s", e.what());
    } catch (...) {
        say("Mods job failed");
    }
    delete job;
    g_jobs.fetch_sub(1);
    return nullptr;
}

bool start(Job *job) {
    g_jobs.fetch_add(1);
    void *attr = nullptr, *thread = nullptr;
    scePthreadAttrInit(&attr);
    scePthreadAttrSetstacksize(&attr, 512ul * 1024); // miniz's inflater is on the stack (~11 KiB)
    const int rc = scePthreadCreate(&thread, &attr, job_main, job, "orbiskate_mods");
    scePthreadAttrDestroy(&attr);
    if (rc != 0) {
        rs_log("OrbiSkate: mods: job thread not started (0x%x)", rc);
        delete job;
        g_jobs.fetch_sub(1);
        return false;
    }
    scePthreadDetach(thread);
    return true;
}

void copy(char *out, std::size_t n, const std::string &s) {
    if (n) std::snprintf(out, n, "%s", s.c_str());
}
} // namespace

extern "C" int mods_install(const char *mod_id) {
    if (!mod_id || !valid_name(mod_id)) return -1;
    try {
        return install(mod_id);
    } catch (const std::exception &e) {
        say("Install failed: %.150s", e.what());
    } catch (...) {
        say("Install failed");
    }
    return -1;
}

extern "C" void mods_request_apply(bool reload_level) {
    // One merge at a time: a request during one makes the same job merge once more after it.
    const int want = reload_level ? 2 : 1;
    int have = g_apply_want.load();
    while (have < want && !g_apply_want.compare_exchange_weak(have, want)) {
    }
    int idle = 0;
    if (g_apply_job.compare_exchange_strong(idle, 1) && !start(new Job{2, {}, false})) g_apply_job.store(0);
}

extern "C" bool mods_busy(void) { return g_apply_job.load() || modmerge_status(nullptr, 0); }

extern "C" int mods_enabled_json(char *out, unsigned n) {
    std::string j = "[";
    try { // no lock: mods.json is replaced by a rename, and a merge holds g_files for minutes
        for (const auto &r : read_rows()) {
            if (!r.enabled) continue;
            std::string v;
            for (char c : version_of(r.name))
                if (c >= 0x20 && c != '"' && c != '\\') v += c;
            j += std::string(j.size() > 1 ? "," : "") + "{\"id\":\"" + r.name + "\",\"version\":\"" + v + "\"}";
        }
    } catch (...) {
        return -1;
    }
    j += "]";
    if (!out || j.size() + 1 > n) return -1;
    std::memcpy(out, j.c_str(), j.size() + 1);
    return static_cast<int>(j.size());
}

extern "C" int mods_status(char *out, unsigned n) { return modmerge_status(out, n); }

extern "C" int mods_take_reload(void) { return g_reload.exchange(0); }

extern "C" int mods_job_running(void) { return g_jobs.load() > 0; }

extern "C" int mods_message(char *out, unsigned n) {
    SpinLock lock(g_text);
    if (out && n) std::snprintf(out, n, "%s", g_message);
    return static_cast<int>(g_message_serial.load());
}

extern "C" unsigned mods_serial(void) { return g_serial.load(); }

extern "C" void mods_catalog_request(void) {
    if (g_catalog_state.load() == 1) return;
    g_catalog_state.store(1);
    start(new Job{0, {}, false});
}

extern "C" int mods_catalog_state(void) { return g_catalog_state.load(); }

extern "C" int mods_catalog_count(void) {
    SpinLock lock(g_text);
    return static_cast<int>(g_catalog.size());
}

extern "C" int mods_catalog_get(int i, ModsPackage *out) {
    if (!out) return -1;
    std::string id;
    {
        SpinLock lock(g_text);
        if (i < 0 || static_cast<std::size_t>(i) >= g_catalog.size()) return -1;
        const auto &k = g_catalog[static_cast<std::size_t>(i)];
        copy(out->id, sizeof out->id, k.id);
        copy(out->title, sizeof out->title, k.title);
        copy(out->owner, sizeof out->owner, k.owner);
        copy(out->version, sizeof out->version, k.version);
        copy(out->description, sizeof out->description, k.description);
        out->size = k.size;
        out->downloads = k.downloads;
        id = k.id;
    }
    std::error_code ec;
    out->installed = fs::is_directory(std::string(kMods) + "/" + id, ec);
    return 0;
}

extern "C" void mods_install_async(const char *mod_id) {
    if (!mod_id || !valid_name(mod_id)) return;
    start(new Job{1, mod_id, false});
}

extern "C" int mods_installed(ModsRow *rows, int max) {
    if (!rows || max <= 0) return 0;
    if (g_files.test_and_set(std::memory_order_acquire)) return -1; // an install or a merge holds the folder
    int n = 0;
    try {
        for (const auto &r : read_rows()) {
            if (n == max) break;
            copy(rows[n].name, sizeof rows[n].name, r.name);
            copy(rows[n].version, sizeof rows[n].version, version_of(r.name));
            rows[n++].enabled = r.enabled;
        }
    } catch (...) {
        n = -1;
    }
    g_files.clear(std::memory_order_release);
    return n;
}

namespace {
template <class F> int edit_rows(const char *name, F change) {
    if (!name || g_files.test_and_set(std::memory_order_acquire)) return -1;
    int rc = -1;
    try {
        auto rows = read_rows();
        for (std::size_t i = 0; i < rows.size(); ++i)
            if (fold(rows[i].name) == fold(name)) {
                if (change(rows, i)) rc = write_rows(rows) ? 0 : -1;
                break;
            }
    } catch (...) {
    }
    g_files.clear(std::memory_order_release);
    return rc;
}
} // namespace

extern "C" int mods_set_enabled(const char *name, bool on) {
    return edit_rows(name, [on](std::vector<Row> &rows, std::size_t i) {
        rows[i].enabled = on;
        return true;
    });
}

extern "C" int mods_move(const char *name, int delta) {
    return edit_rows(name, [delta](std::vector<Row> &rows, std::size_t i) {
        const std::size_t j = delta < 0 ? i - 1 : i + 1;
        if ((delta < 0 && i == 0) || j >= rows.size()) return false;
        std::swap(rows[i], rows[j]);
        return true;
    });
}
