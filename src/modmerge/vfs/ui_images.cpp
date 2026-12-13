// SPDX-License-Identifier: GPL-3.0-or-later
// The game's pictures the plugins' game_image shapes name, read as ReSkate's Extension/UI/Overlay/game_images.cpp
// decode() reads them (sources, cut) from ReSkate's Engine/Game/Build/20260929/ui_textures.h, with the PS4 names
// (Win32 -> Gen4b). Smaller than ReSkate's: the console's overlay draws them at 1080 lines with no filtering, so each is
// box-reduced to about the size the plugins draw it.
#include "modmerge/resource/texture_ps4.h"
#include "modmerge/vfs/io.h"
#include "modmerge/vfs/merge.h"
#include <algorithm>
#include <array>
#include <stdexcept>

namespace mm::vfs {
namespace {
namespace tex = dingosdk::frostbite::texture;

struct Region {
    float left{}, top{}, right{1}, bottom{1};
};
struct Source {
    const char *toc, *bundle, *name;
    std::uint32_t side;  // the longer side it is reduced to
    bool brightness{};   // white with its brightness as alpha (light marks on black), else its own alpha
    Region region{};     // the part of the texture that is the picture
};

constexpr const char *scoring_toc = "globals.toc", *scoring = "gen4b/configurations/gameconfigurations/delmargameconfiguration";
constexpr const char *root_toc = "levels/game/dingolevel_root/dingolevel_root.toc", *root = "gen4b/levels/game/dingolevel_root/dingolevel_root";
constexpr const char *bam_toc = "levels/game/bam_levelroot/bam_levelroot.toc", *bam = "gen4b/levels/game/bam_levelroot/bam_levelroot";

// plugin_ui.h game_images' order, up to the loading board.
constexpr std::array<Source, ui_image_count> sources{{
    {root_toc, root, "ui/textures/icons/generic/img_generic_stopwatch_64_64_64", 32},
    {scoring_toc, scoring, "ui/textures/icons/scoring/img_icon_scoring_wipeout_64_64_64", 32},
    {scoring_toc, scoring, "ui/textures/icons/scoring/img_icon_scoring_wipeout_broken_64_68_64", 32},
    {scoring_toc, scoring, "ui/textures/icons/scoring/img_icon_scoring_spreadeagle_64_64_64", 32},
    {scoring_toc, scoring, "ui/textures/icons/scoring/img_icon_scoring_airtime_64_64_64", 32},
    {scoring_toc, scoring, "ui/textures/icons/scoring/img_icon_scoring_gapheight_64_64_64", 32},
    {bam_toc, bam, "ui/textures/icons/activities/challenges/icon/img_icon_speedlinechallenge_256_128_128", 32},
    {scoring_toc, scoring, "ui/textures/icons/scoring/img_icon_scoring_roll_64_64_64", 32},
    {"items.toc",
     "gen4b/characters/maincharacters/generic/cas/clothing/licensed/thrasher/apparel/top/shirt/tshirtrelaxed/2023/colorways/"
     "thrasher_shirt_tshirtrelaxed_00004_ap_cas_main_bundlereftable",
     "characters/materials/logo/licensed/thrasher/logo_thrasher_2x1_011_co", 256, false,
     {13.0f / 512, 39.0f / 256, 499.0f / 512, 193.0f / 256}},
    {bam_toc, bam, "ui/textures/common/banner/img_bannerbrush_small_692_692_260", 384},
    {root_toc, root, "ui/textures/common/tiles/img_tilebackground_roughfull_256_256_256", 128},
    {root_toc, root, "ui/textures/common/backgrounds/img_background_slicedgrainytexture01_2048_2048_2048", 256, true},
    {root_toc, root, "ui/textures/common/brushs/img_brush_splashstreak_1024_1024_152", 256},
}};

} // namespace

void ui_images(const std::string &data, const UiImageUse &use) {
    std::vector<GameTextureWanted> wanted;
    for (const auto &s : sources) wanted.push_back({s.toc, s.bundle, s.name});
    game_textures(data, wanted, [&](std::size_t i, const GameTexture *t, const char *error) {
        const auto &s = sources[i];
        try {
            if (!t) throw std::runtime_error(error);
            const auto image = tex::from_ps4(t->header, t->pixels, t->offset, s.side);
            // cut (game_images.cpp): the region, white, its alpha or its brightness
            const auto at = [](float f, std::uint32_t n) { return static_cast<std::uint32_t>(f * static_cast<float>(n) + 0.5f); };
            const auto x0 = std::min(at(s.region.left, image.width), image.width - 1), y0 = std::min(at(s.region.top, image.height), image.height - 1);
            const auto x1 = std::clamp(at(s.region.right, image.width), x0 + 1, image.width);
            const auto y1 = std::clamp(at(s.region.bottom, image.height), y0 + 1, image.height);
            const auto cw = x1 - x0, ch = y1 - y0;
            // then box-reduced to `side` on its longer side (never enlarged)
            const auto longer = std::max(cw, ch);
            const auto w = longer > s.side ? std::max(1u, cw * s.side / longer) : cw, h = longer > s.side ? std::max(1u, ch * s.side / longer) : ch;
            std::vector<std::uint8_t> alpha(std::size_t{w} * h);
            for (std::uint32_t y = 0; y < h; ++y)
                for (std::uint32_t x = 0; x < w; ++x) {
                    const auto sx0 = x0 + x * cw / w, sx1 = std::max(sx0 + 1, x0 + (x + 1) * cw / w);
                    const auto sy0 = y0 + y * ch / h, sy1 = std::max(sy0 + 1, y0 + (y + 1) * ch / h);
                    std::uint32_t sum = 0, n = 0;
                    for (auto sy = sy0; sy < sy1; ++sy)
                        for (auto sx = sx0; sx < sx1; ++sx, ++n) {
                            const auto *p = image.pixels.data() + (std::size_t{sy} * image.width + sx) * 4;
                            sum += s.brightness ? std::max({p[0], p[1], p[2]}) : p[3];
                        }
                    alpha[std::size_t{y} * w + x] = static_cast<std::uint8_t>(sum / n);
                }
            const auto u16 = [&](std::size_t at) { return std::to_integer<unsigned>(t->header[at]) | std::to_integer<unsigned>(t->header[at + 1]) << 8; };
            mm::log("OrbiSkate: game images: %s: format %u %ux%u, mip %ux%u, %ux%u", s.name, u16(0x0c), u16(0x16), u16(0x18), image.width,
                    image.height, w, h);
            use(i, alpha, w, h);
        } catch (const std::exception &e) {
            mm::log("OrbiSkate: game images: %s: %s", s.name, e.what());
        }
    });
}

} // namespace mm::vfs
