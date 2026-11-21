// SPDX-License-Identifier: GPL-3.0-or-later
// Ported from ReSkate Engine/Resource/cas_codec.h. PS4: Oodle is linked into the eboot, so the plugin hands its
// OodleLZ_Decompress in (set_oodle_decompress, notes/re/assets_oodle_decompress.md). The eboot has no compressor the
// plugin calls, so encoding writes raw blocks (0x00) only: the game reads them as it reads its own uncompressed blocks.
// zlib, LZ4 and Zstandard blocks (PC tools only) are refused with an error.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace dingosdk::frostbite {

// System V OodleLZ_Decompress: compBuf, compBufSize, rawBuf, rawLen, fuzzSafe, checkCRC, verbosity, decBufBase,
// decBufSize, fpCallback, callbackUserData, decoderMemory, decoderMemorySize, threadPhase.
using OodleDecompress = std::int64_t (*)(const void *, std::int64_t, void *, std::int64_t, int, int, int, void *,
                                         std::int64_t, void *, void *, void *, std::int64_t, int);
void set_oodle_decompress(OodleDecompress function) noexcept;

struct CasDecodeOptions {
    std::filesystem::path gameRoot; // unused on PS4, kept for the ported callers
    std::size_t maximumOutputSize{256ULL * 1024ULL * 1024ULL};
};

enum class CasCompression : std::uint8_t {
    raw = 0x00,
    kraken = 0x11,
    selkie = 0x15,
    leviathan = 0x19
};

struct CasEncodeOptions {
    std::filesystem::path gameRoot; // unused on PS4
    CasCompression compression{CasCompression::raw}; // only raw is written on PS4
    int compressionLevel{4};
    std::size_t blockSize{0x10000};
};

[[nodiscard]] std::vector<std::byte> decode_cas(std::span<const std::byte> encoded,
                                                const CasDecodeOptions& options = {});
[[nodiscard]] std::vector<std::byte> encode_cas(std::span<const std::byte> decoded,
                                                const CasEncodeOptions& options = {});

} // namespace dingosdk::frostbite
