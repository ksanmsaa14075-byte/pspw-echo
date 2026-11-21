// SPDX-License-Identifier: GPL-3.0-or-later
#include "mods.h"
#include "config.h"
#include "json.h"
#include "mod_order.h"
#include "net.h"
#include "util.h"

#include "miniz.h"
#include <algorithm>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

namespace mods {

std::string dep_folder(const std::string &dep) {
    size_t i = dep.rfind('-');
    return i == std::string::npos ? dep : dep.substr(0, i);
}

static bool safe_folder(const std::string &f) {
    return mod_order::valid_name(f);
}

std::vector<Installed> installed() {
    std::vector<Installed> out;
    for (auto &r : mod_order::read(MODS_DIR)) {
        std::string dir = std::string(MODS_DIR) + "/" + r.name;
        Installed m;
        m.folder = r.name;
        m.enabled = r.enabled;
        std::string text;
        Json j;
        if (util::read_file(dir + "/manifest.json", text) && JsonParser::parse(text, j))
            m.version = j.s("version_number");
        out.push_back(m);
    }
    std::sort(out.begin(), out.end(), [](const Installed &a, const Installed &b) { return a.folder < b.folder; });
    return out;
}

bool set_enabled(const std::string &folder, bool on) {
    return safe_folder(folder) && mod_order::set_enabled(MODS_DIR, folder, on);
}

bool remove(const std::string &folder) {
    return safe_folder(folder) && util::rm_rf(std::string(MODS_DIR) + "/" + folder);
}

static void add_package(const Json &p, std::vector<Package> &out) {
    const Json *vs = p.get("versions");
    if (p.b("is_deprecated") || !vs || vs->arr.empty())
        return;
    const Json &v = vs->arr[0]; // newest first
    Package k;
    k.full_name = p.s("full_name");
    k.title = p.s("name");
    std::replace(k.title.begin(), k.title.end(), '_', ' ');
    k.owner = p.s("owner");
    k.version = v.s("version_number");
    k.description = v.s("description");
    k.download_url = v.s("download_url");
    k.size = (uint64_t)v.n("file_size");
    for (auto &vv : vs->arr)
        k.downloads += (uint64_t)vv.n("downloads");
    if (const Json *d = v.get("dependencies"))
        for (auto &x : d->arr)
            k.deps.push_back(x.str);
    if (safe_folder(k.full_name) && !k.download_url.empty())
        out.push_back(k);
}

bool fetch_listing(std::vector<Package> &out, const Cancel &cancel, std::string &err) {
    std::string body;
    if (!net::get(THUNDERSTORE_LISTING_URL, &body, "", cancel, nullptr, err))
        return false;
    out.clear();
    // The listing is ~8 MB: split the top-level array and parse one package at a time, so memory stays small.
    size_t i = body.find('[');
    if (i == std::string::npos) {
        err = "Unreadable Thunderstore answer (not JSON, " + std::to_string(body.size()) + " bytes).";
        return false;
    }
    size_t depth = 0, start = 0;
    for (; i < body.size(); i++) {
        char c = body[i];
        if (c == '"') { // skip the string
            for (i++; i < body.size() && body[i] != '"'; i++)
                if (body[i] == '\\')
                    i++;
        } else if (c == '{') {
            if (depth++ == 0)
                start = i;
        } else if (c == '}' && depth && --depth == 0) {
            if (cancel) {
                err = "Cancelled.";
                return false;
            }
            Json p;
            if (JsonParser::parse(body.substr(start, i - start + 1), p))
                add_package(p, out);
        }
    }
    if (out.empty()) {
        err = "Thunderstore returned no mods.";
        return false;
    }
    std::sort(out.begin(), out.end(), [](const Package &a, const Package &b) { return a.downloads > b.downloads; });
    return true;
}

// Program files have no use in a mod (nothing runs from MODS_DIR) and are never kept: by extension, or by their first
// bytes (ELF, PS4 SELF, Windows MZ).
static bool program_name(std::string n) {
    for (auto &c : n)
        c = (c >= 'A' && c <= 'Z') ? c + 32 : c;
    static const char *ext[] = {".prx", ".sprx", ".elf", ".self", ".oelf", ".dll", ".exe", ".so", ".dylib", ".bat", ".cmd", ".ps1", ".sh", ".pkg"};
    for (auto e : ext) {
        size_t k = strlen(e);
        if (n.size() >= k && n.compare(n.size() - k, k, e) == 0)
            return true;
    }
    return false;
}

static bool program_bytes(const std::string &file) {
    unsigned char b[4] = {0};
    FILE *f = fopen(file.c_str(), "rb");
    size_t got = f ? fread(b, 1, 4, f) : 0;
    if (f)
        fclose(f);
    return (got == 4 && !memcmp(b, "\x7f" "ELF", 4)) || (got == 4 && !memcmp(b, "\x4f\x15\x3d\x1d", 4)) ||
           (got >= 2 && b[0] == 'M' && b[1] == 'Z');
}

// Extracts a mod zip into MODS_DIR/<folder>, replacing the old copy. All-or-nothing: unpacked aside, then renamed.
static bool extract(const std::string &zip_path, const std::string &folder, std::string &err) {
    // Read from the file, never whole: mods run to gigabytes and the launcher's heap does not.
    mz_zip_archive z;
    memset(&z, 0, sizeof z);
    if (!mz_zip_reader_init_file(&z, zip_path.c_str(), 0)) {
        err = util::exists(zip_path) ? "Not a valid zip." : "Cannot read the download.";
        return false;
    }
    std::string tmp = std::string(MODS_DIR) + "/.tmp-" + folder, final_dir = std::string(MODS_DIR) + "/" + folder;
    util::rm_rf(tmp);
    bool ok = util::mkdirs(tmp);
    if (!ok)
        err = "Cannot create " + tmp;
    for (mz_uint i = 0; ok && i < mz_zip_reader_get_num_files(&z); i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&z, i, &st)) {
            err = "Corrupt zip.";
            ok = false;
            break;
        }
        std::string name = st.m_filename;
        std::replace(name.begin(), name.end(), '\\', '/');
        // Zip-slip guard: no absolute path, no `..` component.
        if (name.empty() || name[0] == '/' || name.find("..") != std::string::npos)
            continue;
        std::string dest = tmp + "/" + name;
        if (mz_zip_reader_is_file_a_directory(&z, i)) {
            ok = util::mkdirs(dest);
        } else if (program_name(name)) {
            continue;
        } else {
            size_t slash = dest.rfind('/');
            ok = util::mkdirs(dest.substr(0, slash)) && mz_zip_reader_extract_to_file(&z, i, dest.c_str(), 0);
            if (ok && program_bytes(dest))
                unlink(dest.c_str());
        }
        if (!ok)
            err = "Cannot extract " + name;
    }
    mz_zip_reader_end(&z);
    if (ok) {
        util::rm_rf(final_dir); // its mods.json row (order, enabled) stays
        if (rename(tmp.c_str(), final_dir.c_str()) != 0) {
            err = "Cannot move the mod into place.";
            ok = false;
        }
    }
    if (!ok)
        util::rm_rf(tmp);
    return ok;
}

static bool install_one(const Package &p, const Progress &prog, const Cancel &cancel, std::string &err) {
    util::mkdirs(CACHE_DIR);
    util::mkdirs(MODS_DIR);
    std::string zip = std::string(CACHE_DIR) + "/" + p.full_name + ".zip";
    Progress sub = [&](const std::string &, float f) { prog("Downloading " + p.full_name, f); };
    if (!net::get(p.download_url, nullptr, zip, cancel, sub, err))
        return false;
    prog("Extracting " + p.full_name, -1.0f);
    bool ok = extract(zip, p.full_name, err);
    unlink(zip.c_str());
    return ok;
}

bool install(const Package &pkg, const std::vector<Package> &listing, const Progress &prog, const Cancel &cancel,
             std::string &err) {
    std::vector<const Package *> order; // dependencies first
    std::vector<std::string> seen;
    std::function<void(const Package &)> visit = [&](const Package &p) {
        if (std::find(seen.begin(), seen.end(), p.full_name) != seen.end())
            return;
        seen.push_back(p.full_name);
        for (auto &d : p.deps) {
            std::string f = dep_folder(d);
            if (util::is_dir(std::string(MODS_DIR) + "/" + f))
                continue;
            for (auto &k : listing)
                if (k.full_name == f)
                    visit(k);
        }
        order.push_back(&p);
    };
    visit(pkg);
    for (auto *p : order)
        if (!install_one(*p, prog, cancel, err))
            return false;
    return true;
}

} // namespace mods
