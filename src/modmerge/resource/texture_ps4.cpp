// SPDX-License-Identifier: GPL-3.0-or-later
#include "texture_ps4.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>

extern "C" {
#include "gpuaddr.h"
// opengnm's gpuaddr/decompress.c builds bcdec (tools/opengnm/src/deps/bcdec.h) with these left global.
void bcdec_bc1(const void *block, void *rgba, int pitch);
void bcdec_bc2(const void *block, void *rgba, int pitch);
void bcdec_bc3(const void *block, void *rgba, int pitch);
void bcdec_bc7(const void *block, void *rgba, int pitch);
}

namespace dingosdk::frostbite::texture {
namespace {

std::uint32_t get(std::span<const std::byte> h, std::size_t at, std::size_t size) {
    std::uint32_t value{};
    std::memcpy(&value, h.data() + at, size); // little-endian on both machines
    return value;
}

void put(std::span<std::byte> h, std::size_t at, std::uint32_t value, std::size_t size) {
    std::memcpy(h.data() + at, &value, size);
}

// Bytes per 4x4 block (Engine/Resource/texture.cpp ordinals, as src/features/assets/game_textures.c). 63 is BC5_UNORM:
// the 64th RenderFormat_ name in both eboot 1.29 and Skate.exe (notes/re/mods_pc_ps4_compat.md).
std::uint32_t block_bytes(std::uint32_t format) {
    switch (format) {
    case 54: case 55: case 56: case 57: return 8;          // BC1
    case 58: case 59: case 60: case 61: case 63: case 66: case 67: return 16; // BC2, BC3, BC5, BC7
    }
    throw std::runtime_error("texture format " + std::to_string(format) + " has no PS4 conversion");
}

struct Mip {
    std::uint32_t blocksWide{}, blocksHigh{};
    std::uint64_t pcSize{}, pcOffset{}, ps4Size{}, ps4Offset{};
};

struct Layout {
    std::uint32_t unit{}, slices{};
    std::uint64_t pcTotal{}, ps4Total{};
    std::vector<Mip> mips;
};

GpaTilingParams tiling(const Mip& mip, std::uint32_t unit) {
    GpaTilingParams tp;
    std::memset(&tp, 0, sizeof tp);
    tp.tilemode = GNM_TM_THIN_1D_THIN;
    tp.mingpumode = GNM_GPU_BASE;
    tp.linearwidth = mip.blocksWide;
    tp.linearheight = mip.blocksHigh;
    tp.lineardepth = 1;
    tp.numfragsperpixel = 1;
    tp.bitsperfrag = unit * 8;
    tp.surfaceflags.texture = 1;
    return tp;
}

Layout layout(std::span<const std::byte> h) {
    if (h.size() < headerSize) throw std::runtime_error("texture header is truncated");
    const auto type = get(h, 0x08, 4);
    if (type != 0 && type != 3) throw std::runtime_error("texture type " + std::to_string(type) + " has no PS4 conversion");
    Layout l;
    l.unit = block_bytes(get(h, 0x0c, 4));
    l.slices = get(h, 0x1c, 2);
    // A 2D array (type 3) repeats its slice count in the depth field.
    // ponytail: array slices tiled one surface each, mip-major as the PC stores them; no PS4 array was at hand to
    // compare (the 1.29 bundles read held none), check one if mod arrays show garbled.
    const auto depth = get(h, 0x1a, 2);
    if (depth != 1 && !(type == 3 && depth == l.slices)) throw std::runtime_error("volume texture has no PS4 conversion");
    const auto width = get(h, 0x16, 2), height = get(h, 0x18, 2), count = get(h, 0x1e, 1);
    if (!l.slices || !width || !height || !count || count > 15) throw std::runtime_error("texture header is invalid");
    std::uint64_t pc{}, ps4{};
    for (std::uint32_t m = 0; m < count; ++m) {
        Mip mip;
        mip.blocksWide = (std::max(1u, width >> m) + 3) / 4;
        mip.blocksHigh = (std::max(1u, height >> m) + 3) / 4;
        mip.pcSize = get(h, 0x38 + 4 * m, 4);
        if (mip.pcSize < std::uint64_t{mip.blocksWide} * mip.blocksHigh * l.unit)
            throw std::runtime_error("texture mip " + std::to_string(m) + " is smaller than its blocks");
        const auto tp = tiling(mip, l.unit);
        GpaSurfaceInfo si;
        if (sceGpaComputeSurfaceInfo(&si, &tp) != GPA_ERR_OK) throw std::runtime_error("GNM surface info failed");
        mip.ps4Size = si.surfacesize;
        mip.pcOffset = pc;
        mip.ps4Offset = ps4;
        pc += mip.pcSize * l.slices;
        ps4 += mip.ps4Size * l.slices;
        l.mips.push_back(mip);
    }
    l.pcTotal = pc;
    l.ps4Total = ps4;
    return l;
}

// Compressed offset of the CAS block holding `decoded`, for the raw 64 KiB blocks the merge writes (8-byte block header).
std::uint32_t block_offset(std::uint64_t decoded) {
    return static_cast<std::uint32_t>(decoded / 0x10000 * (0x10000 + 8));
}

} // namespace

std::vector<std::byte> ps4_header(std::span<const std::byte> header) {
    const auto l = layout(header);
    std::vector<std::byte> out(header.begin(), header.end());
    std::uint32_t perSlice{};
    for (std::size_t m = 0; m < l.mips.size(); ++m) {
        put(out, 0x38 + 4 * m, static_cast<std::uint32_t>(l.mips[m].ps4Size), 4);
        perSlice += static_cast<std::uint32_t>(l.mips[m].ps4Size);
    }
    put(out, 0x74, perSlice, 4);
    put(out, 0x00, l.mips.size() > 1 ? block_offset(l.mips[1].ps4Offset) : 0, 4);
    put(out, 0x04, l.mips.size() > 2 ? block_offset(l.mips[2].ps4Offset) : 0, 4);
    put(out, 0x14, get(header, 0x14, 2) | 0x800, 2);
    return out;
}

Ps4Data to_ps4(std::span<const std::byte> header, std::span<const std::byte> data, std::uint64_t pcOffset) {
    const auto l = layout(header);
    std::size_t first = 0;
    while (first < l.mips.size() && l.mips[first].pcOffset != pcOffset) ++first;
    if (first == l.mips.size()) throw std::runtime_error("no texture mip starts at " + std::to_string(pcOffset));
    if (l.pcTotal - pcOffset != data.size()) throw std::runtime_error("texture data does not end with the last mip");
    Ps4Data out;
    out.offset = l.mips[first].ps4Offset;
    out.data.assign(l.ps4Total - out.offset, std::byte{});
    for (std::size_t m = first; m < l.mips.size(); ++m) {
        const auto& mip = l.mips[m];
        const auto tp = tiling(mip, l.unit);
        GpaSurfaceContext ctx;
        if (sceGpaInitSurfaceContext(&ctx, mip.ps4Size, &tp) != GPA_ERR_OK) throw std::runtime_error("GNM surface context failed");
        const auto to = mip.ps4Offset - out.offset, from = mip.pcOffset - pcOffset;
        const auto coord = [&](std::uint32_t x, std::uint32_t y) {
            uint64_t at = 0, bits = 0;
            if (sceGpaComputeSurfaceCoord(&at, &bits, &ctx, x, y, 0, 0) != GPA_ERR_OK) throw std::runtime_error("GNM surface coord failed");
            return at;
        };
        // 1D thin tiling: 8x8 micro tiles, each laid out alike, and no bank or pipe swizzle. One coord call per tile
        // and the in-tile offsets of tile (0, 0), instead of one call per block (most of the merge's minutes).
        std::uint64_t in_tile[64];
        for (std::uint32_t y = 0; y < 8; ++y)
            for (std::uint32_t x = 0; x < 8; ++x) in_tile[y * 8 + x] = coord(x, y) - coord(0, 0);
        for (std::uint32_t ty = 0; ty < mip.blocksHigh; ty += 8)
            for (std::uint32_t tx = 0; tx < mip.blocksWide; tx += 8) {
                const auto base = coord(tx, ty);
                for (std::uint32_t by = ty; by < std::min(ty + 8, mip.blocksHigh); ++by)
                    for (std::uint32_t bx = tx; bx < std::min(tx + 8, mip.blocksWide); ++bx) {
                        const auto at = base + in_tile[(by - ty) * 8 + (bx - tx)];
                        if (at + l.unit > mip.ps4Size) throw std::runtime_error("GNM surface coord failed");
                        const auto block = (std::uint64_t{by} * mip.blocksWide + bx) * l.unit;
                        for (std::uint32_t s = 0; s < l.slices; ++s)
                            std::memcpy(out.data.data() + to + s * mip.ps4Size + at, data.data() + from + s * mip.pcSize + block, l.unit);
                    }
            }
    }
    return out;
}

Rgba from_ps4(std::span<const std::byte> header, std::span<const std::byte> data, std::uint64_t offset, std::uint32_t side) {
    const auto l = layout(header); // pcSize / pcOffset: the header's own sizes, here the PS4 ones
    const auto format = get(header, 0x0c, 4), width = get(header, 0x16, 2), height = get(header, 0x18, 2);
    void (*decode)(const void *, void *, int) = format <= 57 ? bcdec_bc1 : format <= 59 ? bcdec_bc2 : format <= 61 ? bcdec_bc3
                                                : format >= 66 ? bcdec_bc7 : nullptr;
    if (!decode) throw std::runtime_error("texture format " + std::to_string(format) + " is not decoded");
    const auto held = [&](std::size_t m) {
        return l.mips[m].pcOffset >= offset && l.mips[m].pcOffset + l.mips[m].pcSize <= offset + data.size() &&
               l.mips[m].pcSize >= l.mips[m].ps4Size;
    };
    std::size_t want = 0;
    while (want + 1 < l.mips.size() && std::max(width >> (want + 1), height >> (want + 1)) >= side) ++want;
    std::size_t m = want;
    while (m > 0 && !held(m)) --m;
    if (!held(m))
        for (m = want + 1; m < l.mips.size() && !held(m); ++m) {
        }
    if (m >= l.mips.size()) throw std::runtime_error("no texture mip is held whole");
    const auto &mip = l.mips[m];
    const auto tp = tiling(mip, l.unit);
    GpaSurfaceContext ctx;
    if (sceGpaInitSurfaceContext(&ctx, mip.ps4Size, &tp) != GPA_ERR_OK) throw std::runtime_error("GNM surface context failed");
    const auto coord = [&](std::uint32_t x, std::uint32_t y) {
        uint64_t at = 0, bits = 0;
        if (sceGpaComputeSurfaceCoord(&at, &bits, &ctx, x, y, 0, 0) != GPA_ERR_OK) throw std::runtime_error("GNM surface coord failed");
        return at;
    };
    std::uint64_t in_tile[64]; // as to_ps4
    for (std::uint32_t y = 0; y < 8; ++y)
        for (std::uint32_t x = 0; x < 8; ++x) in_tile[y * 8 + x] = coord(x, y) - coord(0, 0);
    const std::uint32_t pw = mip.blocksWide * 4, ph = mip.blocksHigh * 4; // whole blocks, cropped below
    std::vector<std::uint8_t> padded(std::size_t{pw} * ph * 4);
    const auto *src = data.data() + (mip.pcOffset - offset);
    for (std::uint32_t ty = 0; ty < mip.blocksHigh; ty += 8)
        for (std::uint32_t tx = 0; tx < mip.blocksWide; tx += 8) {
            const auto base = coord(tx, ty);
            for (std::uint32_t by = ty; by < std::min(ty + 8, mip.blocksHigh); ++by)
                for (std::uint32_t bx = tx; bx < std::min(tx + 8, mip.blocksWide); ++bx) {
                    const auto at = base + in_tile[(by - ty) * 8 + (bx - tx)];
                    if (at + l.unit > mip.ps4Size) throw std::runtime_error("GNM surface coord failed");
                    decode(src + at, padded.data() + (std::size_t{by} * 4 * pw + bx * 4) * 4, static_cast<int>(pw * 4));
                }
        }
    Rgba out;
    out.width = std::max(1u, width >> m), out.height = std::max(1u, height >> m);
    out.pixels.resize(std::size_t{out.width} * out.height * 4);
    for (std::uint32_t y = 0; y < out.height; ++y)
        std::memcpy(out.pixels.data() + std::size_t{y} * out.width * 4, padded.data() + std::size_t{y} * pw * 4, std::size_t{out.width} * 4);
    return out;
}

void set_meta_flags(std::span<std::byte> meta, std::span<const std::byte> ps4Header) {
    if (meta.size() >= 6) std::memcpy(meta.data() + 4, ps4Header.data() + 0x14, 2);
}

} // namespace dingosdk::frostbite::texture
