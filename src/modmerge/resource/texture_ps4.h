// SPDX-License-Identifier: GPL-3.0-or-later
// PC texture to PS4 texture (no ReSkate counterpart: the PC game reads its own layout). Measured on the 1.29 files
// (notes/re/mods_pc_ps4_compat.md, "Textures"): same 180-byte header, flags | 0x800, every mip tiled THIN_1D_THIN with
// the BC blocks as elements and padded to whole micro tiles, mips stored mip-major as on PC.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace dingosdk::frostbite::texture {

inline constexpr std::uint32_t resourceType = 0x6BDE20BA;
inline constexpr std::size_t headerSize = 180;

// The PS4 header for a PC one: mip sizes padded, mip 1 and 2 block offsets for the raw CAS blocks the merge writes.
// Throws std::runtime_error for a format the converter does not know (only BC1, BC2, BC3 and BC7 are) or a header it
// cannot read.
[[nodiscard]] std::vector<std::byte> ps4_header(std::span<const std::byte> header);

struct Ps4Data {
    std::vector<std::byte> data; // from the first mip to the end of the chunk
    std::uint64_t offset{};      // where that mip starts in the PS4 chunk
};

// The PS4 bytes of a PC chunk part: `data` runs from the mip starting at `pcOffset` (0 for the whole chunk, a bundle's
// part starts at a mip) to the last one. Throws when no mip starts there or the data does not end with the last mip.
[[nodiscard]] Ps4Data to_ps4(std::span<const std::byte> header, std::span<const std::byte> data, std::uint64_t pcOffset = 0);

// A game texture's mip as RGBA (red in the lowest byte), the way to_ps4 laid it out, undone: the smallest mip whose
// longer side still covers `side` (mip 0 when none does), else the nearest one `data` holds whole. `data` starts
// `offset` bytes into the PS4 chunk (header sizes are the PS4 ones). Only BC1, BC2, BC3 and BC7; throws otherwise or
// when `data` holds no mip whole.
struct Rgba {
    std::vector<std::uint8_t> pixels;
    std::uint32_t width{}, height{};
};
[[nodiscard]] Rgba from_ps4(std::span<const std::byte> header, std::span<const std::byte> data, std::uint64_t offset,
                            std::uint32_t side);

// The resource meta for the converted header (bytes 4-5 repeat the flags).
void set_meta_flags(std::span<std::byte> meta, std::span<const std::byte> ps4Header);

} // namespace dingosdk::frostbite::texture
