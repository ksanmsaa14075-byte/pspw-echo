// SPDX-License-Identifier: GPL-3.0-or-later
// ReSkate's launcher::sha256_file / sha256_bytes (Engine/Core/Platform/launcher_pe.cpp), which the plugin host uses for
// a plugin's fingerprint and reskate.hash.sha256, on OrbiSkate's own SHA-256 (src/core/sha256.c). Lower-case hex; a
// file that cannot be read throws, as on PC.
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
extern "C" {
#include "core/sha256.h"
}

// As launcher_support.h declares them (that header pulls in the game build pins).
namespace dingosdk::launcher {
std::string sha256_file(const std::filesystem::path& path);
std::string sha256_bytes(std::string_view data);

std::string sha256_file(const std::filesystem::path& path) {
    char hex[65];
    if (!rs_sha256_file(path.c_str(), hex, nullptr)) throw std::runtime_error("Cannot read " + path.string());
    return hex;
}

std::string sha256_bytes(std::string_view data) {
    RsSha256 c;
    std::uint8_t digest[32];
    char hex[65];
    rs_sha256_init(&c);
    rs_sha256_update(&c, data.data(), data.size());
    rs_sha256_final(&c, digest);
    rs_sha256_hex(digest, hex);
    return hex;
}
} // namespace dingosdk::launcher
