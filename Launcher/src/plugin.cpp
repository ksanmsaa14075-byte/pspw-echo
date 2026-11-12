// SPDX-License-Identifier: GPL-3.0-or-later
#include "plugin.h"
#include "config.h"
#include "net.h"
#include "util.h"

extern "C" {
#include "core/sha256.h" // shared with the plugin itself (../src/core/sha256.c)
}
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <string.h>
#include <unistd.h>

namespace plugin {

bool installed() { return util::exists(PLUGIN_PATH); }

static const char *kSection = "[" GAME_TITLE_ID "]";

bool declared() {
    std::string ini;
    if (!util::read_file(PLUGINS_INI, ini))
        return false;
    size_t s = ini.find(kSection);
    if (s == std::string::npos)
        return false;
    size_t next = ini.find("\n[", s + 1);
    return ini.substr(s, next == std::string::npos ? std::string::npos : next - s).find(PLUGIN_PATH) !=
           std::string::npos;
}

bool ensure_declared(std::string &err) {
    if (declared())
        return true;
    std::string ini;
    util::read_file(PLUGINS_INI, ini);
    size_t s = ini.find(kSection);
    if (s == std::string::npos) {
        if (!ini.empty() && ini.back() != '\n')
            ini += '\n';
        ini += std::string(kSection) + "\n" + PLUGIN_PATH + "\n";
    } else {
        size_t eol = ini.find('\n', s);
        if (eol == std::string::npos) {
            ini += '\n';
            eol = ini.size() - 1;
        }
        ini.insert(eol + 1, std::string(PLUGIN_PATH) + "\n");
    }
    util::mkdirs(PLUGIN_DIR);
    if (!util::write_file(PLUGINS_INI, ini)) {
        err = "Cannot write plugins.ini";
        return false;
    }
    return true;
}

bool update(const Progress &prog, const Cancel &cancel, std::string &err, std::string &version) {
    std::string manifest;
    prog("Checking the update channel", -1.0f);
    if (!net::get(UPDATE_MANIFEST_URL, &manifest, "", cancel, nullptr, err))
        return false;
    std::string url = util::kv(manifest, "prx"), sha = util::kv(manifest, "sha256"),
                size_text = util::kv(manifest, "size");
    version = util::kv(manifest, "version");
    if (url.empty() || sha.size() != 64 || size_text.empty()) {
        err = "updates.txt is incomplete.";
        return false;
    }
    char have[65];
    uint64_t have_size = 0;
    if (installed() && rs_sha256_file(PLUGIN_PATH, have, &have_size) && sha == have)
        return ensure_declared(err); // already the newest build
    util::mkdirs(PLUGIN_DIR);
    std::string part = std::string(PLUGIN_PATH) + ".part";
    Progress sub = [&](const std::string &, float f) { prog("Downloading OrbiSkate " + version, f); };
    if (!net::get(url, nullptr, part, cancel, sub, err))
        return false;
    char got[65];
    uint64_t got_size = 0;
    if (!rs_sha256_file(part.c_str(), got, &got_size) || got_size != strtoull(size_text.c_str(), nullptr, 10) ||
        sha != got) {
        unlink(part.c_str());
        err = "The downloaded plugin does not match the release SHA-256.";
        return false;
    }
    if (installed()) // keep a working build, like the plugin's own updater
        rename(PLUGIN_PATH, PLUGIN_PATH ".bak");
    if (rename(part.c_str(), PLUGIN_PATH) != 0) {
        err = "Cannot install the plugin.";
        return false;
    }
    // GoldHEN's loader needs the exec bit: a 0666 prx fails with VOP_ACCESS() error, 0x8002000d (klog).
    chmod(PLUGIN_PATH, 0777);
    return ensure_declared(err);
}

} // namespace plugin
