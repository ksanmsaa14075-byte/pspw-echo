// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <vector>

namespace util {
bool exists(const std::string &p);
bool is_dir(const std::string &p);
bool mkdirs(const std::string &p);                       // mkdir -p
bool read_file(const std::string &p, std::string &out);
bool write_file(const std::string &p, const std::string &data);
std::vector<std::string> list_dir(const std::string &p); // names only, no . and ..
bool rm_rf(const std::string &p);
std::string kv(const std::string &text, const char *key); // `key=value` line of a manifest, "" when absent
std::string human_size(unsigned long long n);
} // namespace util
