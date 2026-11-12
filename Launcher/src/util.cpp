// SPDX-License-Identifier: GPL-3.0-or-later
#include "util.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace util {

bool exists(const std::string &p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0;
}

bool is_dir(const std::string &p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool mkdirs(const std::string &p) {
    for (size_t i = 1; i <= p.size(); i++) {
        if (i == p.size() || p[i] == '/') {
            std::string part = p.substr(0, i);
            if (!is_dir(part) && mkdir(part.c_str(), 0777) != 0 && !is_dir(part))
                return false;
        }
    }
    return true;
}

bool read_file(const std::string &p, std::string &out) {
    FILE *f = fopen(p.c_str(), "rb");
    if (!f)
        return false;
    out.clear();
    char buf[16384];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0)
        out.append(buf, n);
    fclose(f);
    return true;
}

bool write_file(const std::string &p, const std::string &data) {
    FILE *f = fopen(p.c_str(), "wb");
    if (!f)
        return false;
    bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
    return fclose(f) == 0 && ok;
}

std::vector<std::string> list_dir(const std::string &p) {
    std::vector<std::string> out;
    DIR *d = opendir(p.c_str());
    if (!d)
        return out;
    while (struct dirent *e = readdir(d)) {
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
            out.push_back(e->d_name);
    }
    closedir(d);
    return out;
}

bool rm_rf(const std::string &p) {
    if (is_dir(p)) {
        for (auto &n : list_dir(p))
            rm_rf(p + "/" + n);
        return rmdir(p.c_str()) == 0;
    }
    return unlink(p.c_str()) == 0;
}

std::string kv(const std::string &text, const char *key) {
    std::string k = std::string(key) + "=";
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos)
            end = text.size();
        if (text.compare(pos, k.size(), k) == 0) {
            std::string v = text.substr(pos + k.size(), end - pos - k.size());
            while (!v.empty() && (v.back() == '\r' || v.back() == ' '))
                v.pop_back();
            return v;
        }
        pos = end + 1;
    }
    return "";
}

std::string human_size(unsigned long long n) {
    char b[32];
    if (n >= 1ull << 30)
        snprintf(b, sizeof b, "%.1f GB", n / (double)(1ull << 30));
    else if (n >= 1ull << 20)
        snprintf(b, sizeof b, "%.1f MB", n / (double)(1ull << 20));
    else
        snprintf(b, sizeof b, "%llu KB", (n + 1023) >> 10);
    return b;
}

} // namespace util
