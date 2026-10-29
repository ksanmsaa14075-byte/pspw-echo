// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

#include "features/assets/game_textures.h"

// game_texture_probe: reads one of the game's own loading-screen textures the way ReSkate PC does (Engine/Vfs/game_textures.cpp):
// TOC -> bundle -> manifest -> resource payload (a CAS block, Oodle) -> texture header -> pixel chunk. Only logs what it finds,
// on its own thread: file reads and the game's Oodle on buffers of its own, no game state (notes/re/assets_oodle_decompress.md).
// The install chunk of the bundles is the one of Gen4b/configurations/layout/initialinstallpackage (PS4 dump, 2026-10-29).

#define RS_DATA "/app0/Data/"
#define RS_PROBE_BUNDLE "gen4b/ui/foundations/loading/loadscreen/loadscreen_bam_widget_bundle"
#define RS_PROBE_TEXTURE "ui/textures/screens/loadscreen/img_loadscreen_sanvan_1440_1280_720"
#define RS_CAS_DIR RS_DATA "Gen4b/configurations/layout/initialinstallpackage/"
#define RS_ENVELOPE 0x22c

typedef int64_t (*oodle_decompress_fn)(const void *, int64_t, void *, int64_t, int, int, int, void *, int64_t, void *, void *, void *,
                                       int64_t, int);
static oodle_decompress_fn g_oodle;

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint64_t be64(const uint8_t *p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]; }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[1] << 8 | p[0]); }

// `size` bytes at `offset` of `path` (malloc'd, NULL on failure). size 0: the whole file, *got is its size.
static uint8_t *read_at(const char *path, uint64_t offset, uint64_t size, uint64_t *got) {
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    if (!size) {
        fseek(f, 0, SEEK_END);
        size = (uint64_t)ftell(f);
    }
    uint8_t *buf = size ? malloc(size) : NULL;
    if (buf && (fseek(f, (long)offset, SEEK_SET) != 0 || fread(buf, 1, size, f) != size)) {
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
static uint8_t *cas_decode(const uint8_t *in, uint64_t in_size, uint64_t *out_size) {
    uint64_t total = 0, cap = 1 << 16;
    uint8_t *out = malloc(cap);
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
        free(out);
        return NULL;
    }
    *out_size = total;
    return out;
}

typedef struct {
    uint32_t chunk_install;
    uint32_t archive;
    uint32_t offset, size;
} BundleFile;

static uint8_t *read_cas(const BundleFile *f, uint64_t *got) {
    char path[160];
    snprintf(path, sizeof(path), RS_CAS_DIR "cas_%02u.cas", (unsigned)f->archive);
    return read_at(path, f->offset, f->size, got);
}

static void *probe_thread(void *arg) {
    (void)arg;
    uint64_t toc_size = 0;
    uint8_t *toc = read_at(RS_DATA "Gen4b/globals.toc", 0, 0, &toc_size);
    if (!toc || toc_size < RS_ENVELOPE + 60) {
        rs_log("OrbiSkate: game textures: cannot read globals.toc");
        return NULL;
    }
    const uint8_t *b = toc + RS_ENVELOPE;
    const uint32_t bundle_data = be32(b + 4), bundle_count = be32(b + 8), chunk_guids = be32(b + 16), chunk_count = be32(b + 20),
                   names = be32(b + 32), chunk_data = be32(b + 36), data_count = be32(b + 40), flags = be32(b + 44);
    rs_log("OrbiSkate: game textures: globals.toc flags %u, %u bundles, %u chunks", flags, bundle_count, chunk_count);
    if (!(flags & 4) || bundle_count > 4096) {
        rs_log("OrbiSkate: game textures: TOC layout not as expected");
        free(toc);
        return NULL;
    }
    Huffman huff;
    if (!huff_init(&huff, b, names, be32(b + 48), be32(b + 56), be32(b + 52))) {
        rs_log("OrbiSkate: game textures: TOC name table failed");
        free(toc);
        return NULL;
    }
    // the bundle
    uint32_t region_offset = 0, region_size = 0;
    for (uint32_t i = 0; i < bundle_count; i++) {
        char name[200];
        if (!huff_decode(&huff, be32(b + bundle_data + 16 * i), name, sizeof(name)) || strcmp(name, RS_PROBE_BUNDLE))
            continue;
        region_size = be32(b + bundle_data + 16 * i + 4) & 0x3fffffffu;
        region_offset = (uint32_t)be64(b + bundle_data + 16 * i + 8);
    }
    free(huff.nodes);
    if (!region_size) {
        rs_log("OrbiSkate: game textures: bundle %s not in the TOC", RS_PROBE_BUNDLE);
        free(toc);
        return NULL;
    }
    // its file table: the first file is the manifest
    const uint8_t *r = b + region_offset;
    const uint32_t total = be32(r + 12), flags_at = be32(r + 8), table_at = be32(r + 16);
    BundleFile *files = calloc(total ? total : 1, sizeof(BundleFile));
    if (!files || !total || total > 4096 || be32(r) /* inline manifest */) {
        rs_log("OrbiSkate: game textures: bundle region not as expected (%u files, inline manifest at %u)", total, be32(r));
        free(toc);
        free(files);
        return NULL;
    }
    {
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
            files[i] = (BundleFile){install, archive, be32(r + p), be32(r + p + 4)};
            p += 8;
        }
    }
    rs_log("OrbiSkate: game textures: bundle has %u files, manifest in install chunk %u archive %u at %u (%u bytes)", total,
           files[0].chunk_install, files[0].archive, files[0].offset, files[0].size);
    uint64_t manifest_size = 0;
    uint8_t *manifest = read_cas(&files[0], &manifest_size);
    if (!manifest || manifest_size < 36 || be32(manifest) != manifest_size - 4 ||
        (le32(manifest + 4) ^ 0x7065636eu) != 0xed1cedb8u) {
        rs_log("OrbiSkate: game textures: manifest unreadable (%p)", (void *)manifest);
        free(toc), free(files), free(manifest);
        return NULL;
    }
    // the manifest: counts, then the 20-byte hashes, ebx (8 bytes each), resources (8), types (4), metas (16), ids (8)
    const uint32_t all = le32(manifest + 8), ebx = le32(manifest + 12), res = le32(manifest + 16), strings = le32(manifest + 24) + 4;
    uint32_t p = 36 + all * 20 + ebx * 8;
    int found = -1;
    for (uint32_t i = 0; i < res; i++) {
        const char *name = (const char *)manifest + strings + le32(manifest + p + 8 * i);
        if (!strcmp(name, RS_PROBE_TEXTURE))
            found = (int)i;
    }
    if (found < 0) {
        rs_log("OrbiSkate: game textures: %s not in the manifest (%u resources)", RS_PROBE_TEXTURE, res);
        free(toc), free(files), free(manifest);
        return NULL;
    }
    const uint32_t meta_at = p + res * 8 + res * 4 + (uint32_t)found * 16;
    rs_log("OrbiSkate: game textures: texture is resource %d of %u, meta version %u", found, res, le32(manifest + meta_at));
    const uint32_t version = le32(manifest + meta_at);
    // its payload: file 1 + ebx + resource index
    uint64_t header_size = 0;
    uint8_t *header_raw = read_cas(&files[1 + ebx + (uint32_t)found], &header_size);
    uint64_t hdr_len = 0;
    uint8_t *hdr = header_raw ? cas_decode(header_raw, header_size, &hdr_len) : NULL;
    if (!hdr || (hdr_len != 144 && hdr_len != 180)) {
        rs_log("OrbiSkate: game textures: texture header not decoded (%p, %lu bytes)", (void *)hdr, (unsigned long)hdr_len);
        free(toc), free(files), free(manifest), free(header_raw), free(hdr);
        return NULL;
    }
    const uint8_t *h = hdr + 8;
    const uint32_t type = le32(h), format = le32(h + 4);
    h += 8 + (version >= 12 ? 4 : 0);
    const uint32_t width = le16(h + 2), height = le16(h + 4), mips = h[10];
    h += 12 + (hdr_len == 180 ? 8 : 4);
    char guid[40];
    for (int i = 0; i < 16; i++)
        snprintf(guid + 2 * i, 3, "%02x", h[i]);
    uint32_t mip_sizes[15];
    for (int i = 0; i < 15; i++)
        mip_sizes[i] = le32(h + 16 + 4 * i);
    const uint32_t chunk_size = le32(h + 16 + 60);
    rs_log("OrbiSkate: game textures: header %lu bytes, type %u format %u, %ux%u, %u mips, chunk %s (%u bytes), mip sizes %u %u %u",
           (unsigned long)hdr_len, type, format, width, height, mips, guid, chunk_size, mip_sizes[0], mip_sizes[1], mip_sizes[2]);
    // the pixel chunk in the TOC (guids are stored reversed)
    uint8_t want[16];
    for (int i = 0; i < 16; i++)
        want[i] = h[15 - i];
    for (uint32_t i = 0; i < chunk_count; i++) {
        const uint8_t *g = b + chunk_guids + 20 * i;
        if (memcmp(g, want, 16))
            continue;
        const int32_t e = (int32_t)be32(g + 16);
        const uint32_t w = (uint32_t)e & 0xffffff;
        if (e == -1 || ((uint32_t)e >> 24) != 0x80 || w + 4 > data_count) {
            rs_log("OrbiSkate: game textures: pixel chunk removed or unusual reference 0x%08x", (unsigned)e);
            goto done;
        }
        const uint8_t *d = b + chunk_data + 4 * w;
        const uint64_t id = be64(d);
        BundleFile c = {(uint32_t)(id >> 16), (uint32_t)(id & 0xffff), be32(d + 8), be32(d + 12)};
        rs_log("OrbiSkate: game textures: pixel chunk in the TOC: install chunk %u archive %u at %u (%u bytes)", c.chunk_install, c.archive,
               c.offset, c.size);
        uint64_t raw_size = 0;
        uint8_t *raw = read_cas(&c, &raw_size);
        uint64_t px_len = 0;
        uint8_t *px = raw ? cas_decode(raw, raw_size, &px_len) : NULL;
        rs_log("OrbiSkate: game textures: pixels %s: %lu bytes, first 8: %02x %02x %02x %02x %02x %02x %02x %02x", px ? "decoded" : "NOT decoded",
               (unsigned long)px_len, px ? px[0] : 0, px ? px[1] : 0, px ? px[2] : 0, px ? px[3] : 0, px ? px[4] : 0, px ? px[5] : 0,
               px ? px[6] : 0, px ? px[7] : 0);
        free(raw), free(px);
        goto done;
    }
    rs_log("OrbiSkate: game textures: pixel chunk %s is not in globals.toc (it may be in the bundle)", guid);
done:
    free(toc), free(files), free(manifest), free(header_raw), free(hdr);
    return NULL;
}

void game_textures_probe(void) {
    if (!cfg_enabled("game_texture_probe"))
        return;
    g_oodle = (oodle_decompress_fn)checked_function("oodle_lz_decompress");
    if (!g_oodle)
        return; // bytes did not match: nothing is called
    if (!rs_thread_start(probe_thread, NULL, 512 * 1024, "game_textures"))
        rs_log("OrbiSkate: game textures: scePthreadCreate failed");
}
