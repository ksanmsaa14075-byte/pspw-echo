// SPDX-License-Identifier: GPL-3.0-or-later
// Host check of the ported TOC and bundle-region code on the game's own TOCs (not shipped: fetch them from the
// console, /mnt/sandbox/CUSA37423_000/app0/Data/Gen4b/*.toc). Each TOC must read, its perfect hashes must resolve,
// every bundle region must parse, and a patch TOC written from it must read back to the same bundles and chunks.
// Raw CAS blocks must decode back to what was encoded (Oodle needs the eboot: checked on the console only).
//   make modmerge-test TOCS="<dir>/*.toc"
#include "modmerge/resource/cas_codec.h"
#include "modmerge/resource/toc.h"
#include <cstdio>
#include <fstream>
#include <iterator>

using namespace dingosdk::frostbite;

static bool same(const TocDocument &a, const TocDocument &b) {
    if (a.bundles.size() != b.bundles.size() || a.chunks.size() != b.chunks.size())
        return false;
    for (size_t i = 0; i < a.bundles.size(); ++i)
        if (a.bundles[i].name != b.bundles[i].name || a.bundles[i].region != b.bundles[i].region)
            return false;
    for (size_t i = 0; i < a.chunks.size(); ++i) {
        const auto &x = a.chunks[i], &y = b.chunks[i];
        if (x.guid != y.guid || x.removed != y.removed || x.location != y.location || x.offset != y.offset ||
            x.size != y.size)
            return false;
    }
    return true;
}

// The writer stores bundles and chunks in perfect-hash order, so compare by name / GUID.
static TocDocument sorted(TocDocument d) {
    mm::ranges::sort(d.bundles, {}, &TocBundle::name);
    mm::ranges::sort(d.chunks, {}, &TocChunk::guid);
    return d;
}

int main(int argc, char **argv) {
    int failed = 0;
    {
        std::vector<std::byte> payload(200000);
        for (size_t i = 0; i < payload.size(); ++i)
            payload[i] = std::byte(i * 7 + (i >> 9));
        const auto blocks = encode_cas(payload);
        const bool ok = blocks.size() == payload.size() + 4 * 8 && decode_cas(blocks) == payload;
        std::printf("%s raw CAS blocks: %zu bytes in %zu\n", ok ? "ok  " : "FAIL", payload.size(), blocks.size());
        failed += !ok;
    }
    for (int i = 1; i < argc; ++i) {
        std::ifstream in(argv[i], std::ios::binary);
        std::vector<std::byte> data;
        for (std::istreambuf_iterator<char> it(in), end; it != end; ++it)
            data.push_back(std::byte(*it));
        try {
            const auto toc = read_toc(data);
            verify_toc(toc);
            size_t files = 0, manifests = 0;
            for (const auto &b : toc.bundles) {
                const auto region = read_bundle_region(b.region);
                files += region.files.size();
                manifests += !region.inlineManifest.empty();
                const auto again = read_bundle_region(write_bundle_region(region.files, region.inlineManifest));
                if (again.files.size() != region.files.size() || again.inlineManifest != region.inlineManifest)
                    throw std::runtime_error("bundle region " + b.name + " does not round-trip");
                for (size_t f = 0; f < region.files.size(); ++f)
                    if (again.files[f].location != region.files[f].location ||
                        again.files[f].offset != region.files[f].offset || again.files[f].size != region.files[f].size)
                        throw std::runtime_error("bundle region " + b.name + " file " + std::to_string(f) + " differs");
            }
            const auto patch = read_toc(write_patch_toc(toc.bundles, toc.chunks, toc.flags & ~4U));
            verify_toc(patch);
            if (!same(sorted(toc), sorted(patch)))
                throw std::runtime_error("patch TOC does not read back the same");
            std::printf("ok   %s: flags %u, %zu bundles (%zu files, %zu inline manifests), %zu chunks\n", argv[i],
                        toc.flags, toc.bundles.size(), files, manifests, toc.chunks.size());
        } catch (const std::exception &e) {
            std::printf("FAIL %s: %s\n", argv[i], e.what());
            ++failed;
        }
    }
    return failed != 0;
}
