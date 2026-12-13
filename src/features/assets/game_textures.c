// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

#include <gpuaddr.h> // opengnm (MIT): undoes the GPU tiling of the textures' pixels

#define BCDEC_STATIC // opengnm (gpuaddr/decompress.c) already defines bcdec_*
#define BCDEC_IMPLEMENTATION
#include <bcdec.h> // reference/ReSkate/External/bcdec (MIT / public domain)

#define STBIW_ASSERT(x) ((void)0) // the console's libc has no __assert_fail
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb/stb_image_write.h>

#include "features/assets/game_textures.h"
#include "features/progression/travel.h"
#include "modmerge/modmerge.h"

// The pictures of the official maps, read from the game's own files the way ReSkate PC does (Engine/Vfs/game_textures.cpp,
// Extension/Assets/map_icons.cpp game_picture): TOC -> bundle -> manifest -> texture header (a CAS block, Oodle) -> pixel chunk
// (TOC, else the bundle) -> BC blocks -> RGBA, cut to the tile's shape. Own thread: file reads and the game's Oodle on buffers of
// its own, no game state (notes/re/assets_oodle_decompress.md). The PS4 pixels are in GPU layout: the tiling is found by trying
// opengnm's thin modes and keeping the one whose picture is smoothest (a wrong layout is noise). The best layout of each picture is
// also written as /data/OrbiSkate/maps/game_<n>.png, to look at.

#define RS_DATA "/app0/Data/"
#define RS_CAS_DIR RS_DATA "Gen4b/configurations/layout/initialinstallpackage/"
#define RS_ENVELOPE 0x22c
#define RS_TEXTURE_DIR "ui/textures/screens/loadscreen/"
#define RS_BUNDLE_DIR "gen4b/ui/foundations/loading/loadscreen/"

static const struct {
    const char *bundle, *texture;
} k_maps[RS_MAP_PICTURES] = {
    {RS_BUNDLE_DIR "loadscreen_isleofgrom_widget_bundle", RS_TEXTURE_DIR "img_loadscreen_gromday_1440_1280_720"},
    {RS_BUNDLE_DIR "loadscreen_bam_widget_bundle", RS_TEXTURE_DIR "img_loadscreen_sanvan_1440_1280_720"},
    {RS_BUNDLE_DIR "loadscreen_stadium_widget_bundle", RS_TEXTURE_DIR "img_loadscreen_stadium_default_1440_1280_720"},
    {RS_BUNDLE_DIR "loadscreen_stadium_nanaimo_widget_bundle", RS_TEXTURE_DIR "img_loadscreen_stadium_nanaimo_1440_1280_720"},
    {RS_BUNDLE_DIR "loadscreen_megapark_widget_bundle", RS_TEXTURE_DIR "img_loadscreen_summercamp_default_1440_1280_720"},
};

typedef int64_t (*oodle_decompress_fn)(const void *, int64_t, void *, int64_t, int, int, int, void *, int64_t, void *, void *, void *,
                                       int64_t, int);
static oodle_decompress_fn g_oodle;

static uint32_t g_pictures[RS_MAP_PICTURES][RS_MAP_PICTURE_W * RS_MAP_PICTURE_H];
static volatile int g_ready[RS_MAP_PICTURES];

int game_map_picture(int index, uint32_t *out) {
    if (index < 0 || index >= RS_MAP_PICTURES || !__atomic_load_n(&g_ready[index], __ATOMIC_ACQUIRE))
        return 0;
    memcpy(out, g_pictures[index], sizeof(g_pictures[index]));
    return 1;
}

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint64_t be64(const uint8_t *p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]; }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[1] << 8 | p[0]); }

// `size` bytes at `offset` of `path` (malloc'd, NULL on failure). size 0: the whole file, *got is its size.
static uint8_t *read_at(const char *path, uint64_t offset, uint64_t size, uint64_t *got, uint8_t *into, uint64_t cap) {
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    if (!size) {
        fseek(f, 0, SEEK_END);
        size = (uint64_t)ftell(f);
    }
    uint8_t *buf = !size ? NULL : into ? (size <= cap ? into : NULL) : malloc(size);
    if (buf && (fseek(f, (long)offset, SEEK_SET) != 0 || fread(buf, 1, size, f) != size)) {
        if (buf != into)
            free(buf);
        buf = NULL;
    }
    fclose(f);
    if (buf && got)
        *got = size;
    return buf;
}

// ---- TOC bundle names (Huffman, as Engine/Resource/toc.cpp HuffmanNames) ----
typedef struct {
    uint32_t value;
    int32_t left, right; // -1: leaf
} HuffNode;

typedef struct {
    const uint8_t *words; // big-endian u32 bit words
    uint32_t word_count;
    HuffNode *nodes;
    int32_t count, root;
} Huffman;

static int huff_init(Huffman *h, const uint8_t *b, uint32_t names, uint32_t name_words, uint32_t table, uint32_t table_count) {
    h->words = b + names, h->word_count = name_words;
    h->nodes = malloc(sizeof(HuffNode) * (table_count * 2 + 2));
    if (!h->nodes)
        return 0;
    h->count = 0, h->root = -1;
    int32_t left = -1;
    uint32_t counter = 0;
    for (uint32_t i = 0; i < table_count; i++) {
        const uint32_t v = be32(b + table + 4 * i);
        int32_t node = -1;
        for (int32_t k = 0; k < h->count; k++)
            if (h->nodes[k].value == v) {
                node = k;
                break;
            }
        if (node < 0) {
            h->nodes[h->count] = (HuffNode){v, -1, -1};
            node = h->count++;
        }
        if (left < 0) {
            left = node;
            continue;
        }
        const int32_t parent = h->count++;
        h->nodes[parent] = (HuffNode){counter, left, node};
        h->root = parent;
        counter++;
        left = -1;
    }
    return left < 0 && h->root >= 0;
}

static int huff_decode(const Huffman *h, uint32_t bit, char *out, size_t out_size) {
    const uint32_t bits = h->word_count * 32;
    size_t n = 0;
    while (bit < bits) {
        int32_t node = h->root;
        while (h->nodes[node].left >= 0) {
            if (bit >= bits)
                return 0;
            const int one = (be32(h->words + 4 * (bit >> 5)) >> (bit & 31)) & 1;
            node = one ? h->nodes[node].right : h->nodes[node].left;
            bit++;
        }
        const uint16_t c = (uint16_t)~h->nodes[node].value;
        if (c == 0) {
            out[n] = 0;
            return 1;
        }
        if (c > 0x7f || n + 1 >= out_size)
            return 0;
        out[n++] = (char)c;
    }
    return 0;
}

// ---- CAS blocks ----
// Decoded bytes of one CAS payload (malloc'd), or NULL. Only raw (0) and Oodle (0x11 0x15 0x19) blocks are handled here.
// `into` (cap bytes, not freed) instead of the heap when given.
static uint8_t *cas_decode(const uint8_t *in, uint64_t in_size, uint64_t *out_size, uint8_t *into, uint64_t into_cap) {
    uint64_t total = 0, cap = into ? into_cap : 1 << 16;
    uint8_t *out = into ? into : malloc(cap);
    uint64_t at = 0;
    while (out && at + 8 <= in_size) {
        uint32_t decoded = be32(in + at);
        const uint16_t compression = le16(in + at + 4);
        uint64_t encoded = (uint64_t)in[at + 6] << 8 | in[at + 7];
        encoded += (uint64_t)((compression >> 8) & 0x0f) << 16;
        decoded &= 0x00ffffffu;
        const unsigned kind = compression & 0x7f;
        at += 8;
        if (at + encoded > in_size)
            break;
        while (total + decoded + 0x40000 > cap) {
            if (into) {
                rs_log("OrbiSkate: game textures: CAS payload over %lu bytes", (unsigned long)into_cap);
                return NULL;
            }
            cap *= 2;
            uint8_t *bigger = realloc(out, cap);
            if (!bigger) {
                free(out);
                return NULL;
            }
            out = bigger;
        }
        if (kind == 0 && encoded == decoded) {
            memcpy(out + total, in + at, decoded);
        } else if ((kind == 0x11 || kind == 0x15 || kind == 0x19) && g_oodle) {
            // as ReSkate oodle_decode: the output may be written past `decoded` (a block can be corrupt), hence the 0x40000 slack
            if (g_oodle(in + at, (int64_t)encoded, out + total, decoded, 1, 0, 0, NULL, 0, NULL, NULL, NULL, 0, 3) != (int64_t)decoded) {
                rs_log("OrbiSkate: game textures: Oodle block failed (%u bytes)", decoded);
                break;
            }
        } else {
            rs_log("OrbiSkate: game textures: CAS compression 0x%02x not handled", kind);
            break;
        }
        total += decoded;
        at += encoded;
    }
    if (at != in_size) {
        if (out != into)
            free(out);
        return NULL;
    }
    *out_size = total;
    return out;
}

typedef struct {
    uint32_t install, archive, offset, size;
} BundleFile;

static uint8_t *read_cas(const BundleFile *f, uint64_t *got, uint8_t *into, uint64_t cap) {
    char path[160];
    snprintf(path, sizeof(path), RS_CAS_DIR "cas_%02u.cas", (unsigned)f->archive);
    return read_at(path, f->offset, f->size, got, into, cap);
}

// ---- globals.toc, read once ----
static uint8_t *g_toc;
static Huffman g_huff;
static uint32_t g_bundle_data, g_bundle_count, g_chunk_guids, g_chunk_count, g_chunk_data, g_data_count;

static int toc_open(void) {
    uint64_t size = 0;
    g_toc = read_at(RS_DATA "Gen4b/globals.toc", 0, 0, &size, NULL, 0);
    if (!g_toc || size < RS_ENVELOPE + 60) {
        rs_log("OrbiSkate: game textures: cannot read globals.toc");
        return 0;
    }
    const uint8_t *b = g_toc + RS_ENVELOPE;
    g_bundle_data = be32(b + 4), g_bundle_count = be32(b + 8), g_chunk_guids = be32(b + 16), g_chunk_count = be32(b + 20);
    g_chunk_data = be32(b + 36), g_data_count = be32(b + 40);
    const uint32_t flags = be32(b + 44);
    rs_log("OrbiSkate: game textures: globals.toc flags %u, %u bundles, %u chunks", flags, g_bundle_count, g_chunk_count);
    if (!(flags & 4) || g_bundle_count > 4096 || !huff_init(&g_huff, b, be32(b + 32), be32(b + 48), be32(b + 56), be32(b + 52))) {
        rs_log("OrbiSkate: game textures: TOC layout not as expected");
        return 0;
    }
    return 1;
}

typedef struct {
    BundleFile *files;
    uint32_t total;
    uint8_t *manifest;
    uint32_t ebx, res, chunks, strings, types_at, chunks_at; // chunks_at: first chunk entry (24 bytes each) in the manifest
} Bundle;

static void bundle_free(Bundle *bu) {
    free(bu->files), free(bu->manifest);
    memset(bu, 0, sizeof(*bu));
}

static int bundle_open(const char *name, Bundle *bu) {
    const uint8_t *b = g_toc + RS_ENVELOPE;
    uint32_t region_offset = 0, region_size = 0;
    for (uint32_t i = 0; i < g_bundle_count; i++) {
        char n[200];
        if (!huff_decode(&g_huff, be32(b + g_bundle_data + 16 * i), n, sizeof(n)) || strcmp(n, name))
            continue;
        region_size = be32(b + g_bundle_data + 16 * i + 4) & 0x3fffffffu;
        region_offset = (uint32_t)be64(b + g_bundle_data + 16 * i + 8);
    }
    if (!region_size) {
        rs_log("OrbiSkate: game textures: bundle %s not in the TOC", name);
        return 0;
    }
    memset(bu, 0, sizeof(*bu));
    const uint8_t *r = b + region_offset;
    const uint32_t total = be32(r + 12), flags_at = be32(r + 8), table_at = be32(r + 16);
    if (!total || total > 4096 || be32(r) /* inline manifest: not seen on PS4 */) {
        rs_log("OrbiSkate: game textures: bundle region not as expected (%u files)", total);
        return 0;
    }
    bu->files = calloc(total, sizeof(BundleFile));
    if (!bu->files)
        return 0;
    bu->total = total;
    uint32_t install = 0, archive = 0, p = table_at;
    for (uint32_t i = 0; i < total; i++) {
        const uint8_t flag = r[flags_at + i];
        if (flag == 1) {
            const uint32_t e = be32(r + p);
            p += 4;
            install = (e >> 8) & 0xff, archive = e & 0xff;
        } else if (flag != 0) {
            const uint64_t v = be64(r + p);
            p += 8;
            install = (uint32_t)(v >> 16), archive = (uint32_t)(v & 0xffff);
        }
        bu->files[i] = (BundleFile){install, archive, be32(r + p), be32(r + p + 4)};
        p += 8;
    }
    uint64_t manifest_size = 0;
    bu->manifest = read_cas(&bu->files[0], &manifest_size, NULL, 0);
    const uint8_t *m = bu->manifest;
    if (!m || manifest_size < 36 || be32(m) != manifest_size - 4 || (le32(m + 4) ^ 0x7065636eu) != 0xed1cedb8u) {
        rs_log("OrbiSkate: game textures: manifest of %s unreadable", name);
        bundle_free(bu);
        return 0;
    }
    const uint32_t all = le32(m + 8);
    bu->ebx = le32(m + 12), bu->res = le32(m + 16), bu->chunks = le32(m + 20), bu->strings = le32(m + 24) + 4;
    bu->types_at = 36 + all * 20 + bu->ebx * 8 + bu->res * 8;
    bu->chunks_at = bu->types_at + bu->res * (4 + 16 + 8);
    return 1;
}

// ---- texture formats (Engine/Resource/texture.cpp) ----
typedef enum { CODEC_BC1, CODEC_BC2, CODEC_BC3, CODEC_BC7, CODEC_RGBA, CODEC_BGRA } Codec;

static int format_info(uint32_t ordinal, Codec *codec, uint32_t *unit, int *block) {
    *block = 1;
    switch (ordinal) {
    case 18: case 20: *codec = CODEC_RGBA, *unit = 4, *block = 0; return 1;
    case 23: case 24: *codec = CODEC_BGRA, *unit = 4, *block = 0; return 1;
    case 54: case 55: case 56: case 57: *codec = CODEC_BC1, *unit = 8; return 1;
    case 58: case 59: *codec = CODEC_BC2, *unit = 16; return 1;
    case 60: case 61: *codec = CODEC_BC3, *unit = 16; return 1;
    case 66: case 67: *codec = CODEC_BC7, *unit = 16; return 1;
    }
    return 0;
}

// Where block (bx, by) of level 0 is in the chunk: tiled by one of opengnm's thin modes, or plain rows.
typedef struct {
    const char *name;
    int mode;           // GnmTileMode, -1: plain rows
    int in_blocks;      // 1: the surface is blocks wide (isblockcompressed 0, bits per block); 0: pixels wide with isblockcompressed
} Layout;

static const Layout k_layouts[] = {
    {"linear", -1, 0},
    {"1d-thin/blocks", GNM_TM_THIN_1D_THIN, 1},
    {"2d-thin/blocks", GNM_TM_THIN_2D_THIN, 1},
    {"2d-thin-prt/blocks", GNM_TM_THIN_2D_THIN_PRT, 1},
    {"1d-thin/bc", GNM_TM_THIN_1D_THIN, 0},
    {"2d-thin/bc", GNM_TM_THIN_2D_THIN, 0},
    {"2d-thin-prt/bc", GNM_TM_THIN_2D_THIN_PRT, 0},
};
#define RS_LAYOUTS (sizeof(k_layouts) / sizeof(k_layouts[0]))

// offs[by * bw + bx] for the layout; 0 when the layout cannot hold the surface.
static int layout_offsets(const Layout *l, uint32_t w, uint32_t h, uint32_t unit, uint64_t chunk_size, uint64_t *offs) {
    const uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4;
    if (l->mode < 0) {
        for (uint32_t i = 0; i < bw * bh; i++)
            offs[i] = (uint64_t)i * unit;
        return (uint64_t)bw * bh * unit <= chunk_size;
    }
    GpaTilingParams tp;
    GpaSurfaceInfo si;
    GpaSurfaceContext ctx;
    memset(&tp, 0, sizeof(tp));
    tp.tilemode = (GnmTileMode)l->mode;
    tp.mingpumode = GNM_GPU_BASE;
    tp.linearwidth = l->in_blocks ? bw : w;
    tp.linearheight = l->in_blocks ? bh : h;
    tp.lineardepth = 1;
    tp.numfragsperpixel = 1;
    tp.bitsperfrag = unit * 8;
    tp.surfaceflags.texture = 1;
    tp.isblockcompressed = !l->in_blocks;
    const int rc_info = sceGpaComputeSurfaceInfo(&si, &tp);
    if (rc_info != GPA_ERR_OK || si.surfacesize > chunk_size + (1u << 20)) {
        rs_log("OrbiSkate: game textures: surface info rc %d size %lu (chunk %lu)", rc_info, (unsigned long)si.surfacesize, (unsigned long)chunk_size);
        return 0;
    }
    const int rc_ctx = sceGpaInitSurfaceContext(&ctx, si.surfacesize, &tp);
    if (rc_ctx != GPA_ERR_OK) {
        rs_log("OrbiSkate: game textures: surface context rc %d size %lu", rc_ctx, (unsigned long)si.surfacesize);
        return 0;
    }
    for (uint32_t by = 0; by < bh; by++)
        for (uint32_t bx = 0; bx < bw; bx++) {
            uint64_t off = 0, bits = 0;
            const int rc = sceGpaComputeSurfaceCoord(&off, &bits, &ctx, bx, by, 0, 0);
            if (rc != GPA_ERR_OK || off + unit > chunk_size) {
                rs_log("OrbiSkate: game textures: coord (%u,%u) rc %d off %lu (surface %lu, chunk %lu)", bx, by, rc, (unsigned long)off,
                       (unsigned long)si.surfacesize, (unsigned long)chunk_size);
                return 0;
            }
            offs[by * bw + bx] = off;
        }
    return 1;
}

// Level 0 as RGBA (R in the lowest byte) at half size, `(w / 2) * (h / 2) * 4` bytes (malloc'd): 4 samples of each 4x4 block. The map
// pictures are shown at 320 x 190 and the layout test needs no more; the console's heap, in the world, has no room for 3.7 MB.
static uint8_t *decode_level0(const uint8_t *chunk, const uint64_t *offs, Codec codec, uint32_t w, uint32_t h) {
    // Static, not malloc: on a PS4 Pro at 4K the heap had no room left for it after the first two pictures (Tatsuki's log of
    // 2026-10-30: [2]..[4] "decode failed" on every layout). One worker thread, one picture at a time.
    static uint8_t out[1280 / 2 * 720 / 2 * 4];
    const uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4, hw = w / 2, hh = h / 2;
    if ((size_t)hw * hh * 4 > sizeof(out))
        return NULL;
    uint8_t tile[4 * 4 * 4];
    for (uint32_t by = 0; by < bh; by++)
        for (uint32_t bx = 0; bx < bw; bx++) {
            const uint8_t *src = chunk + offs[by * bw + bx];
            switch (codec) {
            case CODEC_BC1: bcdec_bc1(src, tile, 16); break;
            case CODEC_BC2: bcdec_bc2(src, tile, 16); break;
            case CODEC_BC3: bcdec_bc3(src, tile, 16); break;
            default: bcdec_bc7(src, tile, 16); break;
            }
            for (uint32_t y = 0; y < 2; y++)
                for (uint32_t x = 0; x < 2; x++) {
                    const uint32_t ox = bx * 2 + x, oy = by * 2 + y;
                    if (ox < hw && oy < hh)
                        memcpy(out + ((size_t)oy * hw + ox) * 4, tile + ((y * 2) * 4 + x * 2) * 4, 4);
                }
        }
    return out;
}

// How rough a picture is: the sum of the luma differences between neighbours (a wrong tiling is noise, a picture is smooth).
static uint64_t roughness(const uint8_t *rgba, uint32_t w, uint32_t h) {
    uint64_t sum = 0;
    for (uint32_t y = 0; y + 1 < h; y += 3)
        for (uint32_t x = 0; x + 1 < w; x += 3) {
            const uint8_t *p = rgba + ((size_t)y * w + x) * 4, *r = p + 4, *d = p + (size_t)w * 4;
            const int l0 = p[0] + p[1] * 2 + p[2], l1 = r[0] + r[1] * 2 + r[2], l2 = d[0] + d[1] * 2 + d[2];
            sum += (uint64_t)(l0 > l1 ? l0 - l1 : l1 - l0) + (uint64_t)(l0 > l2 ? l0 - l2 : l2 - l0);
        }
    return sum;
}

// Box-average the image cut to the shape of RS_MAP_PICTURE_W x RS_MAP_PICTURE_H into `out`.
static void cover_scale(const uint8_t *rgba, uint32_t w, uint32_t h, uint32_t *out) {
    const float dst_aspect = (float)RS_MAP_PICTURE_W / (float)RS_MAP_PICTURE_H;
    float cw = (float)w, ch = (float)h;
    if (cw / ch > dst_aspect)
        cw = ch * dst_aspect;
    else
        ch = cw / dst_aspect;
    const float x0 = ((float)w - cw) * .5f, y0 = ((float)h - ch) * .5f;
    for (int y = 0; y < RS_MAP_PICTURE_H; y++)
        for (int x = 0; x < RS_MAP_PICTURE_W; x++) {
            const uint32_t sx0 = (uint32_t)(x0 + cw * (float)x / RS_MAP_PICTURE_W), sx1 = (uint32_t)(x0 + cw * (float)(x + 1) / RS_MAP_PICTURE_W);
            const uint32_t sy0 = (uint32_t)(y0 + ch * (float)y / RS_MAP_PICTURE_H), sy1 = (uint32_t)(y0 + ch * (float)(y + 1) / RS_MAP_PICTURE_H);
            uint32_t sum[3] = {0, 0, 0}, n = 0;
            for (uint32_t sy = sy0; sy < (sy1 > sy0 ? sy1 : sy0 + 1) && sy < h; sy++)
                for (uint32_t sx = sx0; sx < (sx1 > sx0 ? sx1 : sx0 + 1) && sx < w; sx++) {
                    const uint8_t *p = rgba + ((size_t)sy * w + sx) * 4;
                    sum[0] += p[0], sum[1] += p[1], sum[2] += p[2], n++;
                }
            if (!n)
                n = 1;
            out[y * RS_MAP_PICTURE_W + x] = 0xff000000u | (sum[2] / n) << 16 | (sum[1] / n) << 8 | (sum[0] / n);
        }
}

// The pixel chunk (raw and decoded) and the block offsets are static, not malloc: on a PS4 Pro at 4K the heap, in the world,
// had no room for them after a while (Tatsuki's log of 2026-10-31: [2]..[4] "pixels not found or not decoded"). One worker
// thread, one picture at a time. The maps' chunks: 942080 bytes decoded, under 900 KB raw.
static uint8_t s_raw[1u << 20], s_chunk[(1u << 20) + 0x40000];
static uint64_t s_offs[(1280 / 4) * (720 / 4)];

// One texture of one bundle into g_pictures[index].
static int load_picture(int index) {
    Bundle bu;
    if (!bundle_open(k_maps[index].bundle, &bu))
        return 0;
    int ok = 0;
    uint8_t *header_raw = NULL, *hdr = NULL, *chunk_raw = NULL, *chunk = NULL, *best_rgba = NULL;
    uint64_t *offs = NULL;
    const uint8_t *m = bu.manifest;
    int found = -1;
    for (uint32_t i = 0; i < bu.res; i++)
        if (!strcmp((const char *)m + bu.strings + le32(m + 36 + le32(m + 8) * 20 + bu.ebx * 8 + 8 * i), k_maps[index].texture))
            found = (int)i;
    if (found < 0) {
        rs_log("OrbiSkate: game textures: %s not in the manifest", k_maps[index].texture);
        goto out;
    }
    const uint32_t version = le32(m + bu.types_at + bu.res * 4 + (uint32_t)found * 16);
    uint64_t raw_size = 0, hdr_len = 0;
    header_raw = read_cas(&bu.files[1 + bu.ebx + (uint32_t)found], &raw_size, NULL, 0);
    hdr = header_raw ? cas_decode(header_raw, raw_size, &hdr_len, NULL, 0) : NULL;
    if (!hdr || (hdr_len != 144 && hdr_len != 180)) {
        rs_log("OrbiSkate: game textures: header of %s not decoded (%lu bytes)", k_maps[index].texture, (unsigned long)hdr_len);
        goto out;
    }
    const uint8_t *h = hdr + 8;
    const uint32_t type = le32(h), format = le32(h + 4);
    h += 8 + (version >= 12 ? 4 : 0);
    const uint32_t width = le16(h + 2), height = le16(h + 4), mips = h[10];
    h += 12 + (hdr_len == 180 ? 8 : 4);
    uint8_t want[16];
    char guid[40];
    for (int i = 0; i < 16; i++)
        want[i] = h[15 - i], snprintf(guid + 2 * i, 3, "%02x", h[i]);
    const uint32_t chunk_size = le32(h + 16 + 60);
    Codec codec;
    uint32_t unit;
    int block;
    rs_log("OrbiSkate: game textures: [%d] header type %u format %u %ux%u, %u mips, chunk %s (%u bytes)", index, type, format, width, height,
           mips, guid, chunk_size);
    if (type != 0 || !width || !height || width > 4096 || height > 4096 || !format_info(format, &codec, &unit, &block) || !block) {
        rs_log("OrbiSkate: game textures: [%d] texture type/format not handled", index);
        goto out;
    }
    // the pixel chunk: the TOC's own (all mips), else the bundle's
    const uint8_t *b = g_toc + RS_ENVELOPE;
    for (uint32_t i = 0; i < g_chunk_count && !chunk_raw; i++) {
        const uint8_t *g = b + g_chunk_guids + 20 * i;
        const uint32_t e = be32(g + 16), w = e & 0xffffff;
        if (memcmp(g, want, 16) || e == 0xffffffffu || (e >> 24) != 0x80 || w + 4 > g_data_count)
            continue;
        const uint8_t *d = b + g_chunk_data + 4 * w;
        const uint64_t id = be64(d);
        BundleFile c = {(uint32_t)(id >> 16), (uint32_t)(id & 0xffff), be32(d + 8), be32(d + 12)};
        rs_log("OrbiSkate: game textures: [%d] pixels in the TOC: archive %u at %u (%u bytes)", index, c.archive, c.offset, c.size);
        chunk_raw = read_cas(&c, &raw_size, s_raw, sizeof(s_raw));
    }
    for (uint32_t i = 0; i < bu.chunks && !chunk_raw; i++) { // a streamed texture's bundle holds only small mips; used when the TOC has none
        const uint8_t *g = m + bu.chunks_at + 24 * i;
        if (memcmp(g, h, 16))
            continue;
        rs_log("OrbiSkate: game textures: [%d] pixels in the bundle (chunk %u)", index, i);
        chunk_raw = read_cas(&bu.files[1 + bu.ebx + bu.res + i], &raw_size, s_raw, sizeof(s_raw));
    }
    uint64_t chunk_len = 0;
    chunk = chunk_raw ? cas_decode(chunk_raw, raw_size, &chunk_len, s_chunk, sizeof(s_chunk)) : NULL;
    if (!chunk) {
        rs_log("OrbiSkate: game textures: [%d] pixels not found or not decoded", index);
        goto out;
    }
    rs_log("OrbiSkate: game textures: [%d] pixels %lu bytes, first 8: %02x %02x %02x %02x %02x %02x %02x %02x", index, (unsigned long)chunk_len,
           chunk[0], chunk[1], chunk[2], chunk[3], chunk[4], chunk[5], chunk[6], chunk[7]);
    // the layout: the smoothest picture wins
    const uint32_t bw = (width + 3) / 4, bh = (height + 3) / 4;
    if ((size_t)bw * bh > sizeof(s_offs) / sizeof(s_offs[0])) {
        rs_log("OrbiSkate: game textures: [%d] %ux%u is over the 1280x720 handled", index, width, height);
        goto out;
    }
    offs = s_offs;
    uint64_t best = ~0ull;
    int best_layout = -1;
    for (unsigned li = 0; li < RS_LAYOUTS; li++) {
        if (!layout_offsets(&k_layouts[li], width, height, unit, chunk_len, offs)) {
            rs_log("OrbiSkate: game textures: [%d] layout %s does not fit", index, k_layouts[li].name);
            continue;
        }
        uint8_t *rgba = decode_level0(chunk, offs, codec, width, height);
        if (!rgba) {
            rs_log("OrbiSkate: game textures: [%d] layout %s decode failed", index, k_layouts[li].name);
            continue;
        }
        const uint64_t rough = roughness(rgba, width / 2, height / 2);
        rs_log("OrbiSkate: game textures: [%d] layout %s roughness %lu", index, k_layouts[li].name, (unsigned long)rough);
        if (rough < best)
            best = rough, best_layout = (int)li;
    }
    if (best_layout >= 0 && layout_offsets(&k_layouts[best_layout], width, height, unit, chunk_len, offs))
        best_rgba = decode_level0(chunk, offs, codec, width, height);
    if (!best_rgba) {
        rs_log("OrbiSkate: game textures: [%d] no layout decoded", index);
        goto out;
    }
    rs_log("OrbiSkate: game textures: [%d] layout %s kept", index, k_layouts[best_layout].name);
    cover_scale(best_rgba, width / 2, height / 2, g_pictures[index]);
    {
        char path[96];
        snprintf(path, sizeof(path), "/data/OrbiSkate/maps/game_%d.png", index);
        sceKernelMkdir("/data/OrbiSkate/maps", 0777);
        const int wrote = stbi_write_png(path, RS_MAP_PICTURE_W, RS_MAP_PICTURE_H, 4, g_pictures[index], RS_MAP_PICTURE_W * 4); // the small picture: the full-size encode starved the game
        rs_log("OrbiSkate: game textures: [%d] %s %s", index, path, wrote ? "written" : "NOT written");
    }
    ok = 1;
out:
    free(header_raw), free(hdr); // chunk_raw, chunk and offs are static
    bundle_free(&bu);
    return ok;
}

// The custom maps' own loading-screen pictures, from their mods' PC files (modmerge_map_picture): linear BC blocks, no tiling to
// find. Each is written as /data/OrbiSkate/maps/<destination id>.png for the MAPS tab (overlay/ui.cpp blit_custom_map).
static volatile int g_custom_done;

int game_custom_pictures_done(void) { return __atomic_load_n(&g_custom_done, __ATOMIC_ACQUIRE); }

static void custom_pictures(void) {
    static uint32_t picture[RS_MAP_PICTURE_W * RS_MAP_PICTURE_H];
    int written = 0;
    sceKernelMkdir("/data/OrbiSkate/maps", 0777);
    for (int i = travel_custom_first(); i < travel_destination_count(); i++) {
        const char *mod = travel_destination_mod(i), *id = travel_destination_id(i);
        unsigned long size = 0;
        unsigned format = 0, width = 0, height = 0;
        // id: "custom_<level folder>" (travel.c), the level the picture is named after
        if (!*mod || strncmp(id, "custom_", 7) || !modmerge_map_picture(mod, id + 7, s_chunk, sizeof(s_chunk), &size, &format, &width, &height)) {
            rs_log("OrbiSkate: game textures: custom map %s: no loading-screen picture in its mod", id);
            continue;
        }
        Codec codec;
        uint32_t unit;
        int block;
        uint8_t *rgba = NULL;
        char path[128];
        snprintf(path, sizeof(path), "/data/OrbiSkate/maps/%s.png", id);
        // Nuke (CS2) and Bo2_Grind ship the engine's magenta/black checkerboard as their picture: 2 distinct BC blocks in all.
        // Such a picture is dropped (and an earlier copy removed) so the tile keeps the mod's icon.png.
        if (format_info(format, &codec, &unit, &block) && block && size >= 3ul * unit) {
            const uint8_t *a = s_chunk, *b = NULL;
            int distinct = 1;
            for (unsigned long at = unit; at + unit <= size && distinct < 3; at += unit) {
                const uint8_t *p = s_chunk + at;
                if (!memcmp(p, a, unit) || (b && !memcmp(p, b, unit)))
                    continue;
                if (!b)
                    b = p;
                distinct++;
            }
            if (distinct < 3) {
                sceKernelUnlink(path);
                rs_log("OrbiSkate: game textures: custom map %s: picture is a placeholder (%d distinct blocks), icon kept", id, distinct);
                continue;
            }
        }
        if (format_info(format, &codec, &unit, &block) && block && width <= 1280 && height <= 720 &&
            layout_offsets(&k_layouts[0], width, height, unit, size, s_offs))
            rgba = decode_level0(s_chunk, s_offs, codec, width, height);
        if (!rgba) {
            rs_log("OrbiSkate: game textures: custom map %s: format %u %ux%u not handled", id, format, width, height);
            continue;
        }
        cover_scale(rgba, width / 2, height / 2, picture);
        const int wrote = stbi_write_png(path, RS_MAP_PICTURE_W, RS_MAP_PICTURE_H, 4, picture, RS_MAP_PICTURE_W * 4);
        written += wrote != 0;
        rs_log("OrbiSkate: game textures: custom map %s: format %u %ux%u, %s %s", id, format, width, height, path, wrote ? "written" : "NOT written");
    }
    rs_log("OrbiSkate: game textures: %d custom map pictures written", written);
    __atomic_store_n(&g_custom_done, 1, __ATOMIC_RELEASE);
}

static void *worker(void *arg) {
    (void)arg;
    if (toc_open()) {
        for (int i = 0; i < RS_MAP_PICTURES; i++)
            if (load_picture(i))
                __atomic_store_n(&g_ready[i], 1, __ATOMIC_RELEASE);
        rs_log("OrbiSkate: game textures: %d of %d map pictures read", g_ready[0] + g_ready[1] + g_ready[2] + g_ready[3] + g_ready[4], RS_MAP_PICTURES);
    }
    free(g_toc), free(g_huff.nodes);
    g_toc = NULL, g_huff.nodes = NULL;
    custom_pictures();
    modmerge_ui_images();
    return NULL;
}

void game_textures_start(void) {
    if (!cfg_enabled("game_texture_probe"))
        return;
    g_oodle = (oodle_decompress_fn)checked_function("oodle_lz_decompress");
    if (!g_oodle)
        return; // bytes did not match: nothing is called
    if (!rs_thread_start(worker, NULL, 512 * 1024, "game_textures"))
        rs_log("OrbiSkate: game textures: scePthreadCreate failed");
}
