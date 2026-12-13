// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/debug_ui/debug_ui.h"

#if defined(ADDR_VO_REGISTER_BUFFERS_PLT)

#include <math.h>
#include <gpuaddr.h> // opengnm (MIT), see notes/re/overlay_00_plan.md
#include <pm4/sid.h>  // opengnm (MIT): PM4 packet encodings (DMA_DATA, ACQUIRE_MEM), see notes/re/overlay_01_gpu.md
#include <orbis/VideoOut.h>

#include "features/mods/live.h" // mods_status: the merge toast
#include "features/multiplayer/nametags.h"
#include "features/online/chat.h"
#include "features/profile/hub.h" // rs_hub_pause_menu_open: hide the HUD/nametags/chat over the game's pause menu
#include "features/overlay/overlay.h"
#include "features/overlay/ui.h"
#include "features/replay/video_export.h"

// Stage 1 probe (config overlay_probe). The game registers its display buffers with sceVideoOutRegisterBuffers: the GOT slot behind the
// game's import stub is replaced to read the handle, the addresses and the attribute (format, tiling mode, size). A thread then waits for
// the video-out flip event of that handle (a second event queue: the game's own is not touched). After a flip the displayed buffer is no
// longer written by the GPU, so the thread draws a marker square in it with the CPU and logs what it saw.
#define RS_OVERLAY_MAX_BUFFERS 16

typedef int32_t (*voreg_fn)(int32_t, int32_t, void *const *, int32_t, const OrbisVideoOutBufferAttribute *);
static voreg_fn g_orig_voreg;
static volatile int32_t g_vo_handle = -1;
static volatile float g_flip_rate; // flips a second, measured by the flip watcher
static volatile float g_flip_gap_ms; // the longest time between two flips over the same second (performance HUD)
float overlay_flip_rate(void) { return g_flip_rate; }
static void *g_buffers[RS_OVERLAY_MAX_BUFFERS];
static volatile int g_buffer_count;
static OrbisVideoOutBufferAttribute g_attr;

static int32_t voreg_hook(int32_t handle, int32_t start, void *const *addrs, int32_t num, const OrbisVideoOutBufferAttribute *attr) {
    int32_t rc = g_orig_voreg(handle, start, addrs, num, attr);
    rs_log("OrbiSkate: [+%lu ms] overlay: RegisterBuffers handle %d start %d num %d -> 0x%x", elapsed_ms(), handle, start, num, (unsigned)rc);
    if (rc == 0 && attr && addrs && num > 0 && start >= 0) {
        rs_log("OrbiSkate: overlay:   attribute format 0x%x tmode %d aspect %d %ux%u pitch %u", (unsigned)attr->format, attr->tmode, attr->aspect,
               attr->width, attr->height, attr->pixelPitch);
        for (int32_t i = 0; i < num && start + i < RS_OVERLAY_MAX_BUFFERS; i++) {
            g_buffers[start + i] = addrs[i];
            rs_log("OrbiSkate: overlay:   buffer %d at %p", start + i, addrs[i]);
        }
        g_attr = *attr;
        g_buffer_count = start + num < RS_OVERLAY_MAX_BUFFERS ? start + num : RS_OVERLAY_MAX_BUFFERS;
        g_vo_handle = handle;
    }
    return rc;
}

// Where pixel (x, y) of a displayed buffer lives. The attribute only says tiled or linear; the tile mode of a tiled display buffer is
// found by trying the display modes and keeping the one that gives a smooth picture (detect_tiling).
typedef struct {
    int mode, gpu, valid; // GnmTileMode, GnmGpuMode
    int neo4k;            // PS4 Pro 4K display buffer: the panel is drawn x2
    int perm;             // RS_PERM_* corrections of the address library's answer, see neo_x
    GpaSurfaceContext ctx;
    uint32_t pitch;
    uint64_t size;
} layout;
static layout g_layout;
static volatile int g_layout_gen; // bumped when the layout changes: the panel offsets are rebuilt

// Detection candidates above a GnmTileMode: the same mode read through the Neo permutations of pixel_offset.
#define RS_PERM_TILES 0x100 // micro tile order 0, 2, 3, 1
#define RS_PERM_ROWS 0x200  // 32-pixel block pairs swapped in rows 1 and 2 (mod 4)

static int layout_init(layout *l, int mode, int gpu) {
    GpaTilingParams tp;
    GpaSurfaceInfo si;
    memset(&tp, 0, sizeof(tp));
    memset(l, 0, sizeof(*l));
    tp.tilemode = (GnmTileMode)(mode & 0xff);
    tp.mingpumode = (GnmGpuMode)gpu;
    tp.linearwidth = g_attr.pixelPitch ? g_attr.pixelPitch : g_attr.width;
    tp.linearheight = g_attr.height;
    tp.lineardepth = 1;
    tp.numfragsperpixel = 1;
    tp.bitsperfrag = 32;
    tp.surfaceflags.display = 1;
    if (sceGpaComputeSurfaceInfo(&si, &tp) != GPA_ERR_OK || sceGpaInitSurfaceContext(&l->ctx, si.surfacesize, &tp) != GPA_ERR_OK)
        return 0;
    l->mode = mode, l->gpu = gpu, l->pitch = si.pitch, l->size = si.surfacesize, l->valid = 1;
    l->neo4k = mode == GNM_TM_DISPLAY_2D_THIN && gpu == GNM_GPU_NEO && g_attr.width == 3840;
    l->perm = l->neo4k ? RS_PERM_TILES | RS_PERM_ROWS : mode & (RS_PERM_TILES | RS_PERM_ROWS);
    return 1;
}

// Byte offset of the pixel in the buffer, or ~0 outside it.
//
// PS4 Pro, 3840x2160, display 2D thin read the Neo way: found by solving a raw dump of the buffer (ppl_logs/display_dump.raw, 2026-10-27), then
// checked by redrawing the dump (the picture, HUD text included, comes out clean). Two permutations of the address library's answer, both along x:
// the 8x8 micro tiles of every group of four columns come in the order 0, 2, 3, 1; and in the rows of 32 pixels whose index is 1 or 2 (mod 4)
// the 32-pixel blocks swap in pairs. On a 1080p Neo buffer (PS5 photo of 2026-10-30: the panel's small blocks scrambled with the plain
// layout) the permutations are detection candidates (k_modes), not assumed.
static uint32_t neo_x(uint32_t x, uint32_t y, int perm) {
    static const uint8_t k_order[4] = {0, 2, 3, 1};
    uint32_t row = (y >> 5) & 3;
    if ((perm & RS_PERM_ROWS) && (row == 1 || row == 2))
        x ^= 32;
    if (!(perm & RS_PERM_TILES))
        return x;
    uint32_t tile = x >> 3;
    return (((tile & ~3u) + k_order[tile & 3]) << 3) | (x & 7);
}

static uint64_t pixel_offset(const layout *l, uint32_t x, uint32_t y) {
    uint64_t off = 0, bits = 0;
    if (l->perm)
        x = neo_x(x, y, l->perm);
    if (sceGpaComputeSurfaceCoord(&off, &bits, &l->ctx, x, y, 0, 0) != GPA_ERR_OK || off + 4 > l->size)
        return ~0ull;
    return off;
}

static const struct {
    int mode;
    const char *name;
} k_modes[] = {{GNM_TM_DISPLAY_LINEAR_ALIGNED, "linear-aligned"}, {GNM_TM_DISPLAY_1D_THIN, "1d-thin"}, {GNM_TM_DISPLAY_2D_THIN, "2d-thin"},
               // PS4 Pro (testers' photo of 2026-10-27): display 2D thin read the Neo way still scrambled the panel's small blocks
               {GNM_TM_DISPLAY_THIN_PRT, "thin-prt"}, {GNM_TM_DISPLAY_2D_THIN_PRT, "2d-thin-prt"}, {GNM_TM_THIN_1D_THIN, "thin 1d-thin"},
               {GNM_TM_THIN_2D_THIN, "thin 2d-thin"}, {GNM_TM_DISPLAY_2D_THIN | RS_PERM_TILES, "2d-thin tile order"},
               {GNM_TM_DISPLAY_2D_THIN | RS_PERM_TILES | RS_PERM_ROWS, "2d-thin tile order + rows"}};

// Coherence of the picture read through a layout: the sum of differences between a pixel and its right and lower neighbours (near), against
// the same with pixels 24 away (far). A correct layout reads a picture, so near is much smaller than far; a wrong one reads scrambled memory,
// near is about far. A flat picture has far = 0: it fits every layout and says nothing. Returns near*1000/far, or -1 if there is no detail.
static const uint32_t k_blocks[][2] = {{320, 240}, {600, 430}, {700, 560}, {960, 600}, {1000, 500}, {1280, 540}, {1500, 800}, {200, 900}};

// The three colour channels of a pixel as 8-bit values. HDR (A2R10G10B10) packs 10-bit channels across the bytes: comparing bytes read
// mostly the low bits' noise there (PS4 Pro log of 2026-10-27: no layout ever stood out), so take each channel's top 8 bits.
static void pixel_channels(const volatile uint8_t *px, uint8_t out[3]) {
    if (g_attr.format == (int32_t)0x88740000 || g_attr.format == (int32_t)0x88000000) {
        uint32_t v = *(const volatile uint32_t *)px;
        out[0] = (uint8_t)(v >> 22), out[1] = (uint8_t)(v >> 12), out[2] = (uint8_t)(v >> 2);
        return;
    }
    out[0] = px[0], out[1] = px[1], out[2] = px[2];
}

// "near" samples cross the 8x8 micro-tile edges (x|7 -> x|7 + 1, y|7 -> y|7 + 1): every tiled mode agrees inside a tile, so neighbours inside
// one told the candidates apart badly (PS4 Pro log of 2026-10-27: 0.116 against 0.120). Across the edge only the layout that also puts the
// tiles in the right place reads a continuous picture; the others read two unrelated tiles.
static uint64_t pixel_diff(const uint8_t *buf, uint64_t a, uint64_t b) {
    uint8_t p[3], q[3];
    uint64_t d = 0;
    pixel_channels(buf + a, p);
    pixel_channels(buf + b, q);
    for (int c = 0; c < 3; c++)
        d += (uint64_t)(p[c] > q[c] ? p[c] - q[c] : q[c] - p[c]);
    return d;
}

static int coherence(const uint8_t *buf, const layout *l) {
    uint64_t near_sum = 0, far_sum = 0;
    for (unsigned k = 0; k < sizeof(k_blocks) / sizeof(k_blocks[0]); k++)
        for (uint32_t y = k_blocks[k][1]; y < k_blocks[k][1] + 40; y++)
            for (uint32_t x = k_blocks[k][0]; x < k_blocks[k][0] + 40; x++) {
                uint32_t xe = x | 7, ye = y | 7;
                uint64_t o[8] = {pixel_offset(l, xe, y), pixel_offset(l, xe + 1, y), pixel_offset(l, x, ye), pixel_offset(l, x, ye + 1),
                                 pixel_offset(l, x, y), pixel_offset(l, x + 24, y), pixel_offset(l, x, y + 24), 0};
                for (int i = 0; i < 7; i++)
                    if (o[i] == ~0ull)
                        return -1;
                near_sum += pixel_diff(buf, o[0], o[1]) + pixel_diff(buf, o[2], o[3]);
                far_sum += pixel_diff(buf, o[4], o[5]) + pixel_diff(buf, o[4], o[6]);
            }
    return far_sum < 20000 ? -1 : (int)(near_sum * 1000 / far_sum);
}

// Picks the layout that reads the picture best; accepted once the same one wins twice in a row, clearly (under 0.8 and under 0.8 of the next).
static __attribute__((unused)) int detect_tiling(const uint8_t *buf) {
    static int last_mode = -1, last_gpu = -1;
    int best = 100000, second = 100000, best_mode = -1, best_gpu = -1;
    layout cand, bestl;
    rs_log("OrbiSkate: overlay: tiling detection on %ux%u pitch %u tmode %d format 0x%x", g_attr.width, g_attr.height, g_attr.pixelPitch,
           g_attr.tmode, (unsigned)g_attr.format);
    for (unsigned i = 0; i < sizeof(k_modes) / sizeof(k_modes[0]); i++)
        for (int gpu = 0; gpu < 2; gpu++) {
            if (!layout_init(&cand, k_modes[i].mode, gpu)) {
                rs_log("OrbiSkate: overlay:   %s gpu %d: surface info failed", k_modes[i].name, gpu);
                continue;
            }
            int c = coherence(buf, &cand);
            rs_log("OrbiSkate: overlay:   %s gpu %d: pitch %u size %lu near/far %d (per mille)", k_modes[i].name, gpu, cand.pitch,
                   (unsigned long)cand.size, c);
            if (c < 0)
                continue;
            if (c < best) {
                second = best;
                best = c;
                bestl = cand;
                best_mode = k_modes[i].mode;
                best_gpu = gpu;
            } else if (c < second)
                second = c;
        }
    int clear = best_mode >= 0 && best < 800 && best * 10 < second * 8;
    int same = clear && best_mode == last_mode && best_gpu == last_gpu;
    last_mode = clear ? best_mode : -1, last_gpu = clear ? best_gpu : -1;
    if (same) {
        if (bestl.mode != g_layout.mode || bestl.gpu != g_layout.gpu) {
            g_layout = bestl;
            g_layout_gen++;
        }
        rs_log("OrbiSkate: overlay: layout chosen: mode 0x%x gpu %d (near/far %d, next %d)", best_mode, best_gpu, best, second);
        return 1;
    }
    rs_log("OrbiSkate: overlay: no clear layout yet (best %d, next %d, %s), will retry", best, second, clear ? "once" : "unclear");
    return 0;
}

// ---- the ImGui panel (ui.cpp) copied into the displayed buffer ----
// The panel sits in the middle of the screen (user request 2026-10-23; the copy takes ~1 ms since the UI thread split, the
// bottom's head start on the scan-out is no longer needed).
// The copy runs in the order of the addresses: video memory is write-combined, scattered stores (row by row in a tiled buffer) were too slow.
typedef struct {
    uint32_t off, idx; // byte offset in the display buffer, pixel index in the panel image
} blit_entry;
typedef struct {
    uint32_t off, start, count; // a run of pixels at consecutive offsets: count pixels from g_disp[start] to buffer + off
} blit_run;
// The two big tables live in the plugin's own memory, never in the game's malloc heap: 9 MB taken from it (gpu_overlay=0,
// run of 2026-10-23) left the game's audio unable to create a mutex 5 s into San Van (scePthreadMutexInit ENOMEM, the
// game's fatal error at 0x50e25d1).
static blit_entry g_order_buf[RS_UI_W * RS_UI_H];
static uint32_t g_disp_buf[RS_UI_W * RS_UI_H];
static uint32_t g_disp_buf2[RS_UI_W * RS_UI_H]; // CPU path: the panel is converted into one while the other is copied
// PS4 Pro 4K (3840 wide): the panel is shown at x2 (nearest), too small otherwise. Its pixels are then not tabled one by one: one entry per
// 8x8 display tile (a 4x4 block of the panel), the 64 pixels of a tile being consecutive in memory, row by row (checked in build_order).
#define RS_TILE_COUNT ((RS_UI_W * 2 / 8) * (RS_UI_H * 2 / 8))
static uint32_t g_tile_off[RS_TILE_COUNT];
static uint8_t g_tile_pix[64]; // dword index in a tile of the pixel (dx, dy) at [dy * 8 + dx], measured on the first tile
static int panel_scale(void) { return g_layout.valid && g_layout.neo4k && !cfg_enabled("gpu_overlay") ? 2 : 1; }
// Centred in the display (in 1080-line units, whole tiles): 416,160 at 1080p (x2 at 4K). A 720p display (base PS4 set to 720p,
// log of 2026-10-29) is 1280x720: at 416,160 the panel did not fit, nothing was drawn while the menu held the pad; there it is at 96,0.
static uint32_t ui_pos(uint32_t size, uint32_t ui) {
    const uint32_t s = (uint32_t)panel_scale(), free = size / s > ui ? size / s - ui : 0;
    return (free / 2 & ~31u) * s;
}
static uint32_t ui_x(void) { return ui_pos(g_attr.width, RS_UI_W); }
static uint32_t ui_y(void) { return ui_pos(g_attr.height, RS_UI_H); }
static blit_entry *g_order;
static uint32_t g_order_n;
static int g_order_gen;
static blit_run *g_runs;
static uint32_t g_run_n;
static uint32_t *g_disp; // the panel in display format, in the order of g_order: a run is one memcpy
#define RS_OVERLAY_DETECT 0 // the layout is known on this console; detection costs CPU every frame it runs
static int g_detected = !RS_OVERLAY_DETECT;

static int cmp_order(const void *a, const void *b) {
    uint32_t x = ((const blit_entry *)a)->off, y = ((const blit_entry *)b)->off;
    return x < y ? -1 : x > y;
}

static int build_order(void) {
    g_order = g_order_buf;
    if (!g_disp)
        g_disp = g_disp_buf;
    g_order_n = 0;
    if (panel_scale() == 2) {
        const uint32_t tiles_x = RS_UI_W * 2 / 8, tiles_y = RS_UI_H * 2 / 8;
        uint64_t first = 0xffffffffull, seen = 0;
        for (uint32_t k = 0; k < 64; k++) { // the in-tile pixel order: the first tile's 64 offsets are 64 distinct dwords of 256 bytes
            uint64_t o = pixel_offset(&g_layout, ui_x() + k % 8, ui_y() + k / 8);
            if (o < first)
                first = o;
            g_tile_pix[k] = (uint8_t)o; // provisional: absolute offset, rebased below
            g_tile_off[k] = (uint32_t)o;
        }
        for (uint32_t k = 0; k < 64; k++) {
            uint64_t d = g_tile_off[k] - first;
            if (d >= 256 || d % 4 || (seen >> (d / 4) & 1)) {
                rs_log("OrbiSkate: overlay: first tile is not a 256-byte block of distinct pixels (offset 0x%x from 0x%llx), panel not drawn", g_tile_off[k], (unsigned long long)first);
                return 0;
            }
            seen |= 1ull << (d / 4);
            g_tile_pix[k] = (uint8_t)(d / 4);
        }
        for (uint32_t ty = 0; ty < tiles_y; ty++)
            for (uint32_t tx = 0; tx < tiles_x; tx++) {
                uint32_t x = ui_x() + tx * 8, y = ui_y() + ty * 8;
                uint64_t off = pixel_offset(&g_layout, x, y) - g_tile_pix[0] * 4ull;
                if (off >= 0xffffffffull || pixel_offset(&g_layout, x + 7, y + 7) != off + g_tile_pix[63] * 4ull ||
                    pixel_offset(&g_layout, x + 3, y + 5) != off + g_tile_pix[43] * 4ull || pixel_offset(&g_layout, x + 6, y + 1) != off + g_tile_pix[14] * 4ull) {
                    rs_log("OrbiSkate: overlay: tile (%u,%u) differs from the first one at offset 0x%llx, panel not drawn", tx, ty, (unsigned long long)off);
                    return 0;
                }
                g_tile_off[ty * tiles_x + tx] = (uint32_t)off;
            }
        rs_log("OrbiSkate: overlay: in-tile order %u %u %u %u %u %u %u %u / %u %u %u %u %u %u %u %u", g_tile_pix[0], g_tile_pix[1], g_tile_pix[2], g_tile_pix[3],
               g_tile_pix[4], g_tile_pix[5], g_tile_pix[6], g_tile_pix[7], g_tile_pix[8], g_tile_pix[9], g_tile_pix[10], g_tile_pix[11], g_tile_pix[12],
               g_tile_pix[13], g_tile_pix[14], g_tile_pix[15]);
        free(g_runs);
        g_runs = NULL;
        g_run_n = 0;
        g_order_gen = g_layout_gen;
        rs_log("OrbiSkate: [+%lu ms] overlay: panel x2 on %u tiles for layout 0x%x gpu %d", elapsed_ms(), tiles_x * tiles_y, g_layout.mode, g_layout.gpu);
        return 1;
    }
    for (uint32_t y = 0; y < RS_UI_H; y++)
        for (uint32_t x = 0; x < RS_UI_W; x++) {
            uint64_t off = pixel_offset(&g_layout, ui_x() + x, ui_y() + y);
            if (off < 0xffffffffull)
                g_order[g_order_n++] = (blit_entry){(uint32_t)off, y * RS_UI_W + x};
        }
    qsort(g_order, g_order_n, sizeof(blit_entry), cmp_order);
    uint32_t runs = 0;
    for (uint32_t i = 0; i < g_order_n; i++)
        runs += i == 0 || g_order[i].off != g_order[i - 1].off + 4;
    free(g_runs);
    g_runs = (blit_run *)malloc((size_t)(runs ? runs : 1) * sizeof(blit_run));
    if (!g_runs)
        return 0;
    g_run_n = 0;
    for (uint32_t i = 0; i < g_order_n; i++) {
        if (i == 0 || g_order[i].off != g_order[i - 1].off + 4)
            g_runs[g_run_n++] = (blit_run){g_order[i].off, i, 0};
        g_runs[g_run_n - 1].count++;
    }
    g_order_gen = g_layout_gen;
    rs_log("OrbiSkate: [+%lu ms] overlay: panel blit order built (%u pixels, %u runs) for layout 0x%x gpu %d", elapsed_ms(), g_order_n, g_run_n,
           g_layout.mode, g_layout.gpu);
    return 1;
}

// HDR on (A2R10G10B10, BT.2020 PQ: testers' logs of 2026-10-27, nothing was drawn): an sRGB 8-bit value as a 10-bit PQ code,
// white at 200 nits. ponytail: no BT.709 -> BT.2020 primaries matrix, the panel's colours are a little more saturated.
static const uint16_t k_srgb_to_pq[256] = {
    0, 51, 69, 82, 91, 100, 107, 113, 119, 124, 129, 133, 138, 142, 147, 151,
    155, 159, 164, 168, 172, 176, 179, 183, 187, 191, 195, 198, 202, 205, 209, 212,
    216, 219, 222, 226, 229, 232, 236, 239, 242, 245, 248, 251, 254, 257, 260, 263,
    266, 269, 272, 274, 277, 280, 283, 285, 288, 291, 293, 296, 298, 301, 304, 306,
    309, 311, 314, 316, 318, 321, 323, 326, 328, 330, 333, 335, 337, 339, 342, 344,
    346, 348, 350, 353, 355, 357, 359, 361, 363, 365, 367, 369, 371, 373, 375, 377,
    379, 381, 383, 385, 387, 389, 391, 393, 395, 396, 398, 400, 402, 404, 406, 407,
    409, 411, 413, 414, 416, 418, 420, 421, 423, 425, 426, 428, 430, 431, 433, 435,
    436, 438, 439, 441, 443, 444, 446, 447, 449, 450, 452, 454, 455, 457, 458, 460,
    461, 463, 464, 466, 467, 468, 470, 471, 473, 474, 476, 477, 478, 480, 481, 483,
    484, 485, 487, 488, 490, 491, 492, 494, 495, 496, 498, 499, 500, 501, 503, 504,
    505, 507, 508, 509, 510, 512, 513, 514, 515, 517, 518, 519, 520, 522, 523, 524,
    525, 526, 528, 529, 530, 531, 532, 533, 535, 536, 537, 538, 539, 540, 542, 543,
    544, 545, 546, 547, 548, 549, 550, 552, 553, 554, 555, 556, 557, 558, 559, 560,
    561, 562, 563, 564, 566, 567, 568, 569, 570, 571, 572, 573, 574, 575, 576, 577,
    578, 579, 580, 581, 582, 583, 584, 585, 586, 587, 588, 589, 590, 591, 591, 592,
};

// One RGBA8 pixel (R in the lowest byte) in the pixel format of the display buffer.
static inline uint32_t to_display(uint32_t p) {
    uint32_t r = p & 0xff, g = (p >> 8) & 0xff, b = (p >> 16) & 0xff;
    if (g_attr.format == (int32_t)0x88000000) // A2R10G10B10 (the yellow of 0xffff0000 showed it): R bits 29:20, G 19:10, B 9:0
        return 3u << 30 | ((r << 2 | r >> 6) << 20) | ((g << 2 | g >> 6) << 10) | (b << 2 | b >> 6);
    if (g_attr.format == (int32_t)0x88740000) // the same bits, PQ coded
        return 3u << 30 | (uint32_t)k_srgb_to_pq[r] << 20 | (uint32_t)k_srgb_to_pq[g] << 10 | k_srgb_to_pq[b];
    if (g_attr.format == (int32_t)0x80002200) // A8B8G8R8 (late load: a render target with the standard component order)
        return 0xff000000u | b << 16 | g << 8 | r;
    return 0xff000000u | r << 16 | g << 8 | b; // A8R8G8B8
}
static int format_handled(void) {
    return g_attr.format == (int32_t)0x88000000 || g_attr.format == (int32_t)0x88740000 || g_attr.format == (int32_t)0x80000000 ||
           g_attr.format == (int32_t)0x80002200;
}

// The panel image in the pixel format of the display buffer (cached memory, off the critical path); 0 if the format is not handled.
static int convert(const uint32_t *img) {
    if (!format_handled())
        return 0;
    if (panel_scale() == 2) { // the panel as it is, in display format; blit() spreads it over the tiles
        for (uint32_t i = 0; i < RS_UI_W * RS_UI_H; i++)
            g_disp[i] = to_display(img[i]);
        return 1;
    }
    for (uint32_t i = 0; i < g_order_n; i++)
        g_disp[i] = to_display(img[g_order[i].idx]);
    return 1;
}

// ---- nametags (features/multiplayer/nametags.c), drawn with the menu closed ----
// The ui thread renders the labels (rs_ui_labels) into one of two sheets; after each flip the overlay thread writes their drawn pixels
// into the buffer on screen. A pixel's offset is its 8x8 tile's (one sceGpaComputeSurfaceCoord, ~1 us) plus its place in the tile,
// measured once and checked on a few tiles (tag_tiles_ok); if the check fails every pixel is computed (slower).
typedef struct {
    uint32_t px[RS_UI_W * RS_LABEL_ROWS * RS_LABEL_H_MAX];
    int width[RS_LABEL_ROWS];
    int row_h; // pixels a row (the player's text size)
} tag_sheet;
static tag_sheet g_sheets[2];
static tag_sheet *volatile g_tag_front;
static int64_t g_intra[64];
static int g_intra_gen = -1, g_intra_ok, g_intra_block; // g_intra_block: the 64 pixels fill 256 contiguous bytes (one memcpy per tile)

static void tag_tiles(void) {
    if (g_intra_gen == g_layout_gen)
        return;
    g_intra_gen = g_layout_gen;
    uint64_t base = pixel_offset(&g_layout, 64, 64);
    for (int i = 0; i < 64; i++)
        g_intra[i] = (int64_t)pixel_offset(&g_layout, 64 + (i & 7), 64 + (i >> 3)) - (int64_t)base;
    static const uint32_t k_tiles[][2] = {{8, 8}, {512, 296}, {1000, 520}, {1904, 1064}, {1336, 72}};
    g_intra_ok = base != ~0ull;
    g_intra_block = g_intra_ok;
    uint64_t seen = 0;
    for (int i = 0; i < 64 && g_intra_block; i++) {
        const int64_t o = g_intra[i];
        g_intra_block = o >= 0 && o < 256 && !(o & 3) && !(seen >> (o >> 2) & 1);
        seen |= 1ull << (o >> 2 & 63);
    }
    for (unsigned t = 0; g_intra_ok && t < sizeof(k_tiles) / sizeof(k_tiles[0]); t++) {
        if (k_tiles[t][0] + 8 > g_attr.width || k_tiles[t][1] + 8 > g_attr.height) // 720p: off screen (it read "NOT uniform", log of 2026-10-29)
            continue;
        uint64_t b = pixel_offset(&g_layout, k_tiles[t][0], k_tiles[t][1]);
        for (int i = 0; i < 64 && g_intra_ok; i++)
            g_intra_ok = b != ~0ull && (int64_t)pixel_offset(&g_layout, k_tiles[t][0] + (i & 7), k_tiles[t][1] + (i >> 3)) - (int64_t)b == g_intra[i];
    }
    rs_log("OrbiSkate: overlay: nametag tile offsets %s for layout 0x%x gpu %d", g_intra_ok ? "uniform (8x8 lookup)" : "NOT uniform (per pixel)",
           g_layout.mode, g_layout.gpu);
}

// Ui thread, menu closed: renders the labels again when they change (at most 5 times a second).
static void tags_ui(void) {
    static char shown[RS_LABEL_ROWS][64];
    static uint64_t last_us;
    NametagFrame f;
    if (!nametags_frame(&f)) {
        g_tag_front = NULL;
        memset(shown, 0, sizeof(shown));
        return;
    }
    uint64_t now = sceKernelGetProcessTime();
    static float scale; // the text size the sheet was rendered at: a new one (SETTINGS) renders again
    if ((g_tag_front && memcmp(shown, f.label, sizeof(shown)) == 0 && scale == rs_ui_text_scale()) || now - last_us < 200000u)
        return;
    scale = rs_ui_text_scale();
    last_us = now;
    const char *text[RS_LABEL_ROWS];
    for (int i = 0; i < RS_LABEL_ROWS; i++)
        text[i] = f.label[i];
    // ponytail: two sheets and no handshake; the overlay thread copies one in ~1 ms, the next swap is 200 ms away.
    tag_sheet *back = g_tag_front == &g_sheets[0] ? &g_sheets[1] : &g_sheets[0];
    memcpy(back->px, rs_ui_labels(text, RS_LABEL_ROWS, back->width, &back->row_h), sizeof(back->px));
    memcpy(shown, f.label, sizeof(shown));
    __atomic_store_n(&g_tag_front, back, __ATOMIC_RELEASE);
}

// Sheets are drawn for a 1080-line screen: on the 4K display (PS4 Pro) each sheet pixel is a 2x2 block, on a 720-line one (base PS4
// set to 720p, log of 2026-10-29: nametags and chat 1.5x too big) the sheet shrinks to 2/3, nearest pixel.
static int sheet_den(void) { return g_attr.height == 720 ? 3 : 1; }
static int sheet_num(void) { return g_attr.width >= 3840 || g_attr.height == 720 ? 2 : 1; }
static int sheet_px(int v) { return v * sheet_num() / sheet_den(); } // sheet pixels -> display pixels

// A drawn sheet's pixels (`stride` pixels a row) into the buffer on screen, its top left at (x0, y0), scaled by sheet_px.
// Only the drawn ones are written: a sheet pixel with no alpha is where the game's picture stays. Bounds are checked per pixel.
static void write_sheet(uint8_t *buf, const uint32_t *src, int stride, int x0, int y0, int w, int h) {
    int W = (int)g_attr.width, H = (int)g_attr.height, num = sheet_num(), den = sheet_den();
    const int x1 = x0 + sheet_px(w), y1 = y0 + sheet_px(h);
    if (g_intra_ok && W <= 3840 && H <= 2160) {
        // Tile by tile: the display's 8x8 tiles each cost a sceGpaComputeSurfaceCoord (~1 us), so a tile's base is computed once per
        // layout (cached in g_tile_base) and the 64 pixels inside follow g_intra. 0: not computed, 1: no such tile, else base + 2.
        static uint64_t g_tile_base[(3840 / 8) * (2160 / 8)];
        static int g_tile_gen = -1;
        if (g_tile_gen != g_layout_gen)
            g_tile_gen = g_layout_gen, memset(g_tile_base, 0, sizeof(g_tile_base));
        const int tiles_x = 3840 / 8;
        for (int ty = y0 & ~7; ty < y1; ty += 8)
            for (int tx = x0 & ~7; tx < x1; tx += 8) {
                if (tx < 0 || ty < 0 || tx >= W || ty >= H)
                    continue;
                uint64_t *cell = &g_tile_base[(ty / 8) * tiles_x + tx / 8];
                if (!*cell) {
                    uint64_t b = pixel_offset(&g_layout, (uint32_t)tx, (uint32_t)ty);
                    *cell = b == ~0ull ? 1 : b + 2;
                }
                if (*cell == 1)
                    continue;
                const uint64_t base = *cell - 2;
                if (num == den && tx >= x0 && ty >= y0 && tx + 8 <= x1 && ty + 8 <= y1 && base + 256 <= g_layout.size) {
                    // inside the sheet (the common case): no division, no bounds test; a panel is ~1M pixels, ~40 ms the slow way
                    const uint32_t *row = src + (ty - y0) * stride + (tx - x0);
                    if (g_intra_block) { // a fully written tile (a panel, a backdrop): built in order, stored as one block
                        uint32_t tile[64];
                        int whole = 1;
                        for (int i = 0; i < 64 && whole; i++) {
                            const uint32_t p = row[(i >> 3) * stride + (i & 7)];
                            whole = (p >> 24) != 0;
                            tile[g_intra[i] >> 2] = to_display(p);
                        }
                        if (whole) {
                            memcpy(buf + base, tile, sizeof(tile));
                            continue;
                        }
                    }
                    for (int i = 0; i < 64; i++) {
                        const uint32_t p = row[(i >> 3) * stride + (i & 7)];
                        if (p >> 24)
                            *(volatile uint32_t *)(buf + base + g_intra[i]) = to_display(p);
                    }
                    continue;
                }
                for (int i = 0; i < 64; i++) {
                    const int X = tx + (i & 7), Y = ty + (i >> 3);
                    if (X < x0 || X >= x1 || Y < y0 || Y >= y1)
                        continue;
                    const uint32_t p = src[((Y - y0) * den / num) * stride + (X - x0) * den / num];
                    if (!(p >> 24))
                        continue;
                    const uint64_t off = (uint64_t)((int64_t)base + g_intra[i]);
                    if (off + 4 <= g_layout.size)
                        *(volatile uint32_t *)(buf + off) = to_display(p);
                }
            }
        return;
    }
    int tx = -1, ty = -1;
    uint64_t tile = ~0ull;
    for (int Y = y0; Y < y1; Y++)
        for (int X = x0; X < x1; X++) {
            uint32_t p = src[((Y - y0) * den / num) * stride + (X - x0) * den / num];
            if (!(p >> 24))
                continue;
            if (X < 0 || Y < 0 || X >= W || Y >= H)
                continue;
            uint64_t off = pixel_offset(&g_layout, (uint32_t)X, (uint32_t)Y);
            if (off + 4 <= g_layout.size)
                *(volatile uint32_t *)(buf + off) = to_display(p);
        }
    (void)tx, (void)ty, (void)tile;
}

#define RS_DOT_SIZE 12

// Overlay thread, after a flip: each label centred over its anchor, its bottom on it.
static void draw_tags(uint8_t *buf) {
    const tag_sheet *sh = __atomic_load_n(&g_tag_front, __ATOMIC_ACQUIRE);
    NametagFrame f;
    if (!buf || !sh || overlay_menu_open() || rs_hub_pause_menu_open() || !g_world_ready || !g_layout.valid || !format_handled() ||
        !nametags_frame(&f))
        return;
    tag_tiles();
    int W = (int)g_attr.width, H = (int)g_attr.height;
    // nametag_dots: a filled disc with a dark outline (ReSkate outlined_dot), on the head or pushed out to the screen's edge.
    static uint32_t dot_px[RS_DOT_SIZE * RS_DOT_SIZE];
    if (!dot_px[RS_DOT_SIZE * RS_DOT_SIZE / 2 + RS_DOT_SIZE / 2])
        for (int y = 0; y < RS_DOT_SIZE; y++)
            for (int x = 0; x < RS_DOT_SIZE; x++) {
                float r2 = (x - 5.5f) * (x - 5.5f) + (y - 5.5f) * (y - 5.5f);
                dot_px[y * RS_DOT_SIZE + x] = r2 <= 16.0f ? 0xFFFFFFFFu : r2 <= 30.0f ? 0xFF000000u : 0;
            }
    for (int s = 0; s < NAMETAG_SLOTS; s++) {
        if (!f.dot[s])
            continue;
        float fx = f.x[s], fy = -f.y[s]; // pixels go down
        const int d = sheet_px(RS_DOT_SIZE);
        if (f.dot[s] == 2) {
            float hx = (float)W * 0.5f - (float)sheet_px(28), hy = (float)H * 0.5f - (float)sheet_px(28);
            float ax = fabsf(fx), ay = fabsf(fy);
            float sc = fminf(ax > 1e-6f ? hx / ax : 1e30f, ay > 1e-6f ? hy / ay : 1e30f);
            fx *= sc, fy *= sc; // pixels from the centre
        } else {
            fx *= (float)H * 0.5f, fy *= (float)H * 0.5f;
        }
        write_sheet(buf, dot_px, RS_DOT_SIZE, W / 2 + (int)fx - d / 2, H / 2 + (int)fy - d / 2, RS_DOT_SIZE,
                    RS_DOT_SIZE);
    }
    for (int s = 0; s < RS_LABEL_ROWS; s++) {
        int w = sh->width[s];
        if (!f.label[s][0] || w <= 0)
            continue;
        int cx = W / 2 + (int)(f.x[s] * (float)H * 0.5f), cy = H / 2 - (int)(f.y[s] * (float)H * 0.5f);
        int x0 = cx - sheet_px(w) / 2, y0 = cy - sheet_px(sh->row_h);
        if (x0 < 0 || y0 < 0 || x0 + sheet_px(w) > W || cy > H)
            continue; // ponytail: a label touching the edge is dropped, not clipped
        write_sheet(buf, sh->px + (size_t)s * sh->row_h * RS_UI_W, RS_UI_W, x0, y0, w, sh->row_h);
    }
}

// ---- chat (features/online/chat.c), drawn with the menu closed ----
// The same two sheets as the nametags: the ui thread renders the lines (rs_ui_chat) into one, the flip thread writes the drawn ones
// stacked up from the bottom right.
typedef struct {
    uint32_t px[RS_CHAT_W * RS_CHAT_ROWS * RS_CHAT_H_MAX];
    int width[RS_CHAT_ROWS];
    int row_h; // pixels a row (the player's text size)
} chat_sheet;
static chat_sheet g_chat_sheets[2];
static chat_sheet *volatile g_chat_front;

// Ui thread, menu closed: the touchpad and the keyboard first, then the lines still on screen, rendered again when one comes or goes
// and while one fades.
static void chat_ui(void) {
    static ChatLine shown[RS_CHAT_ROWS];
    static int shown_count;
    static uint64_t last_us;
    // Scrolled back (L1+R1 + D-pad): `off` lines older than the newest, the view anchored while new ones arrive, back to the newest
    // 8 s after the last step. The last row is the "N newer" indicator.
    static int off;
    static uint64_t scroll_us;
    static unsigned last_written;
    static ChatLine hist[RS_CHAT_KEEP];
    static uint64_t hist_at[RS_CHAT_KEEP];
    ChatLine rows[RS_CHAT_ROWS];
    uint64_t at[RS_CHAT_ROWS];
    unsigned written;
    uint64_t now = sceKernelGetProcessTime();
    const int total = chat_history(hist, hist_at, RS_CHAT_KEEP, &written), step = overlay_pad_chat_scroll();
    if (off > 0)
        off += (int)(written - last_written);
    last_written = written;
    if (step)
        off += step, scroll_us = now;
    if (off > 0 && now - scroll_us > 8000000u)
        off = 0;
    off = off > total - (RS_CHAT_ROWS - 1) ? total - (RS_CHAT_ROWS - 1) : off;
    off = off < 0 ? 0 : off;
    int n;
    if (off > 0) {
        n = RS_CHAT_ROWS - 1;
        memcpy(rows, hist + total - off - n, (size_t)n * sizeof(rows[0]));
        memset(&rows[n], 0, sizeof(rows[n]));
        snprintf(rows[n].text, sizeof(rows[n].text), "Scrolled up, %d newer", off);
        rows[n].colour = RS_CHAT_COLOUR;
        n++;
        for (int i = 0; i < n; i++)
            at[i] = now; // fully lit, no fade
    } else {
        n = chat_rows(rows, at, RS_CHAT_ROWS);
    }
    int fading = 0;
    for (int i = 0; i < n; i++)
        fading |= now - at[i] >= RS_CHAT_HOLD_US;
    static float scale;
    if (n == shown_count && memcmp(shown, rows, (size_t)n * sizeof(rows[0])) == 0 && (!fading || now - last_us < 100000u) &&
        scale == rs_ui_text_scale())
        return;
    scale = rs_ui_text_scale();
    last_us = now;
    memcpy(shown, rows, sizeof(shown));
    shown_count = n;
    if (!n) {
        __atomic_store_n(&g_chat_front, (chat_sheet *)NULL, __ATOMIC_RELEASE);
        return;
    }
    static char text[RS_CHAT_ROWS][RS_CHAT_NAME + RS_CHAT_TEXT + 4];
    static const char *lines[RS_CHAT_ROWS];
    uint32_t colours[RS_CHAT_ROWS];
    uint8_t alpha[RS_CHAT_ROWS];
    for (int i = 0; i < n; i++) {
        if (rows[i].name[0])
            snprintf(text[i], sizeof(text[i]), "%s\t%s", rows[i].name, rows[i].text);
        else
            snprintf(text[i], sizeof(text[i]), "%s", rows[i].text);
        lines[i] = text[i];
        colours[i] = rows[i].colour;
        uint64_t over = now - at[i] > RS_CHAT_HOLD_US ? now - at[i] - RS_CHAT_HOLD_US : 0;
        alpha[i] = (uint8_t)(over >= RS_CHAT_FADE_US ? 0 : 255 - over * 255 / RS_CHAT_FADE_US);
    }
    chat_sheet *back = g_chat_front == &g_chat_sheets[0] ? &g_chat_sheets[1] : &g_chat_sheets[0];
    memcpy(back->px, rs_ui_chat(lines, colours, alpha, n, back->width, &back->row_h), sizeof(back->px));
    __atomic_store_n(&g_chat_front, back, __ATOMIC_RELEASE);
}

// ---- merge toast (features/mods/live.h), menu closed: "Merging <mod>..." at the bottom right while a merge runs ----
// Two sheets as the chat's; the chat goes up above it. No g_world_ready: a merge may run on a loading screen.
typedef struct {
    uint32_t px[RS_CHAT_W * RS_CHAT_H_MAX];
    int w, h;
} toast_sheet;
static toast_sheet g_toast_sheets[2];
static toast_sheet *volatile g_toast_front;

static void toast_ui(void) {
    static char shown[96];
    static float scale;
    char text[96];
    if (!mods_status(text, sizeof(text))) {
        shown[0] = 0;
        __atomic_store_n(&g_toast_front, (toast_sheet *)NULL, __ATOMIC_RELEASE);
        return;
    }
    if (g_toast_front && strcmp(text, shown) == 0 && scale == rs_ui_text_scale())
        return;
    snprintf(shown, sizeof(shown), "%s", text);
    scale = rs_ui_text_scale();
    toast_sheet *back = g_toast_front == &g_toast_sheets[0] ? &g_toast_sheets[1] : &g_toast_sheets[0];
    memcpy(back->px, rs_ui_toast(text, &back->w, &back->h), sizeof(back->px));
    __atomic_store_n(&g_toast_front, back, __ATOMIC_RELEASE);
}

static int toast_shown(void) {
    return __atomic_load_n(&g_toast_front, __ATOMIC_ACQUIRE) && !overlay_menu_open() && g_layout.valid && format_handled();
}

// Overlay thread, after a flip: the toast's height above the bottom margin (0: none).
static int draw_toast(uint8_t *buf) {
    const toast_sheet *sh = __atomic_load_n(&g_toast_front, __ATOMIC_ACQUIRE);
    if (!buf || !sh || sh->w <= 0 || !toast_shown())
        return 0;
    tag_tiles();
    const int W = (int)g_attr.width, H = (int)g_attr.height, margin = W / 48, line = sheet_px(sh->h);
    write_sheet(buf, sh->px, RS_CHAT_W, W - margin - sheet_px(sh->w), H - margin - line, sh->w, sh->h);
    return line;
}

// Overlay thread, after a flip: the lines right-aligned, the newest at the bottom, `margin` from the edges, above the toast (`lift`).
static void draw_chat(uint8_t *buf, int lift) {
    const chat_sheet *sh = __atomic_load_n(&g_chat_front, __ATOMIC_ACQUIRE);
    if (!buf || !sh || overlay_menu_open() || rs_hub_pause_menu_open() || !g_world_ready || !g_layout.valid || !format_handled())
        return;
    int rows = 0;
    for (int i = 0; i < RS_CHAT_ROWS; i++)
        rows = sh->width[i] > 0 ? i + 1 : rows;
    if (!rows)
        return;
    tag_tiles();
    const int W = (int)g_attr.width, H = (int)g_attr.height, margin = W / 48;
    const int line = sheet_px(sh->row_h), top = H - margin - lift - rows * line;
    static int logged_rows, logged_top; // what the klog says about the panel, once per layout of the lines
    if (rows != logged_rows || top != logged_top) {
        logged_rows = rows, logged_top = top;
        rs_log("OrbiSkate: overlay: chat %d line(s) at y %d..%d, %d px wide, display %dx%d", rows, top, top + rows * line,
               sh->width[0], W, H);
    }
    for (int s = 0; s < rows; s++) {
        int w = sh->width[s];
        if (w <= 0)
            continue;
        write_sheet(buf, sh->px + (size_t)s * sh->row_h * RS_CHAT_W, RS_CHAT_W, W - margin - sheet_px(w), top + s * line, w, sh->row_h);
    }
}

// ---- the plugins' screen shapes (features/plugins/host_ps4.cpp, ReSkate's layers), menu closed: Hall of Meat's card ----
#define RS_LAYER_SHAPES 256
typedef struct {
    uint32_t px[RS_LAYER_W * RS_LAYER_H];
    int x, y, w, h; // its place on a 1080-line screen and its drawn part
} layer_sheet;
static layer_sheet g_layer_sheets[2];
static layer_sheet *volatile g_layer_front;

// Ui thread, menu closed: drawn again when the shapes change.
static void layers_ui(void) {
    static RsShape shapes[RS_LAYER_SHAPES], shown[RS_LAYER_SHAPES];
    static int shown_n = -1;
    const int n = plugins_shapes(shapes, RS_LAYER_SHAPES);
    if (n == shown_n && memcmp(shapes, shown, (size_t)n * sizeof(RsShape)) == 0) // plugins_shapes zeroes each one first
        return;
    shown_n = n;
    memcpy(shown, shapes, (size_t)n * sizeof(RsShape));
    // ponytail: two sheets and no handshake, as the nametags
    layer_sheet *back = g_layer_front == &g_layer_sheets[0] ? &g_layer_sheets[1] : &g_layer_sheets[0];
    const int drawn = n && rs_ui_shapes(shapes, n, back->px, &back->x, &back->y, &back->w, &back->h);
    __atomic_store_n(&g_layer_front, drawn ? back : (layer_sheet *)NULL, __ATOMIC_RELEASE);
}

// Overlay thread, after a flip.
static void draw_layers(uint8_t *buf) {
    const layer_sheet *sh = __atomic_load_n(&g_layer_front, __ATOMIC_ACQUIRE);
    if (!buf || !sh || overlay_menu_open() || rs_hub_pause_menu_open() || !g_world_ready || !g_layout.valid || !format_handled())
        return;
    tag_tiles();
    write_sheet(buf, sh->px, RS_LAYER_W, sheet_px(sh->x), sheet_px(sh->y), sh->w, sh->h);
}

// ---- speed and air HUD (features/skater/speed_hud.c) and performance HUD (rs_perf, runtime/client_tick.c), menu closed ----
// The nametags' renderer (rs_ui_labels, "value\tlabel" pills), its first RS_HUD_ROWS rows kept in two sheets of their own, written
// at the top left.
#define RS_HUD_ROWS 8 // speed 3, perf 3, a plugin's score line 2 (reskate.hud.score_line)
#define RS_HUD_TEXT 48
typedef struct {
    uint32_t px[RS_UI_W * RS_HUD_ROWS * RS_LABEL_H_MAX];
    int width[RS_HUD_ROWS];
    int row_h;
} hud_sheet;
static hud_sheet g_hud_sheets[2];
static hud_sheet *volatile g_hud_front;

// Ui thread, menu closed: renders the lines again when they change, 5 times a second at most.
static void hud_ui(void) {
    static char shown[RS_HUD_ROWS][RS_HUD_TEXT];
    static uint64_t last_us;
    static float scale;
    float speed, air, height;
    RsPerf perf;
    const int speed_on = rs_speed_hud(&speed, &air, &height), perf_on = rs_perf(&perf);
    char score[2][RS_HUD_TEXT];
    const int score_n = plugins_score_rows(score, 2);
    if (!speed_on && !perf_on && !score_n) {
        __atomic_store_n(&g_hud_front, (hud_sheet *)NULL, __ATOMIC_RELEASE);
        return;
    }
    const uint64_t now = sceKernelGetProcessTime();
    if (g_hud_front && now - last_us < 200000u)
        return;
    char text[RS_HUD_ROWS][RS_HUD_TEXT];
    memset(text, 0, sizeof(text));
    int n = 0;
    if (speed_on) {
        const int imp = cfg_enabled("speed_hud_imperial");
        snprintf(text[n++], RS_HUD_TEXT, imp ? "%.0f mph\tSPEED" : "%.0f km/h\tSPEED", (double)(speed * (imp ? 2.23694f : 3.6f)));
        snprintf(text[n++], RS_HUD_TEXT, "%.2f s\tAIR", (double)air);
        snprintf(text[n++], RS_HUD_TEXT, imp ? "%.1f ft\tHEIGHT" : "%.2f m\tHEIGHT", (double)(height * (imp ? 3.28084f : 1.0f)));
    }
    if (perf_on) { // ReSkate perf_overlay.cpp's CLIENT / FRAMES lines, with this plugin's own tick on a line of its own
        snprintf(text[n++], RS_HUD_TEXT, "%.0f/s  %.1f ms, max %.1f, gap %.0f\tCLIENT", (double)perf.updates, (double)perf.game_ms,
                 (double)perf.game_max_ms, (double)perf.gap_max_ms);
        snprintf(text[n++], RS_HUD_TEXT, "%.2f ms, max %.1f\tORBISKATE", (double)perf.own_ms, (double)perf.own_max_ms);
        snprintf(text[n++], RS_HUD_TEXT, "%.0f/s, gap %.0f ms\tFRAMES", (double)g_flip_rate, (double)g_flip_gap_ms);
    }
    for (int i = 0; i < score_n; i++)
        memcpy(text[n++], score[i], RS_HUD_TEXT);
    if (g_hud_front && memcmp(shown, text, sizeof(shown)) == 0 && scale == rs_ui_text_scale())
        return;
    scale = rs_ui_text_scale();
    last_us = now;
    memcpy(shown, text, sizeof(shown));
    const char *rows[RS_HUD_ROWS];
    for (int i = 0; i < RS_HUD_ROWS; i++)
        rows[i] = text[i];
    // ponytail: two sheets and no handshake, as the nametags
    hud_sheet *back = g_hud_front == &g_hud_sheets[0] ? &g_hud_sheets[1] : &g_hud_sheets[0];
    const uint32_t *img = rs_ui_labels(rows, RS_HUD_ROWS, back->width, &back->row_h);
    memcpy(back->px, img, (size_t)RS_HUD_ROWS * (size_t)back->row_h * RS_UI_W * sizeof(uint32_t));
    __atomic_store_n(&g_hud_front, back, __ATOMIC_RELEASE);
}

// Overlay thread, after a flip: the rows stacked down from the top left, `margin` from the edges.
static void draw_hud(uint8_t *buf) {
    const hud_sheet *sh = __atomic_load_n(&g_hud_front, __ATOMIC_ACQUIRE);
    if (!buf || !sh || overlay_menu_open() || rs_hub_pause_menu_open() || !g_world_ready || !g_layout.valid || !format_handled())
        return;
    tag_tiles();
    // Two lines lower than the margin: the scan-out reaches the top row before this write (2026-11-12, SPEED in row 0 still
    // flickered, AIR and HEIGHT below it did not).
    const int margin = (int)g_attr.width / 48, line = sheet_px(sh->row_h), top = margin + 2 * line;
    for (int s = 0; s < RS_HUD_ROWS; s++)
        if (sh->width[s] > 0)
            write_sheet(buf, sh->px + (size_t)s * sh->row_h * RS_UI_W, RS_UI_W, margin, top + s * line, sh->width[s], sh->row_h);
}

// ---- pause-menu pages (features/profile/hub.c), drawn with the menu closed ----
// Multiplayer, Mod Options and Mod Manager: the game's page keeps its frame, the ui thread renders the page under the title
// (rs_ui_page) into one of two sheets and the flip thread writes the drawn pixels, as for the chat. L2 / R2 move the page's own tab.
// The page's backdrop band (page rows RS_BAND_Y0..RS_BAND_Y1, the whole width) is opaque, unless the game draws the backdrop
// (overlay_page_native_backdrop): then only the drawn pixels are written, in the same order. The ui thread stores its 8x8 tiles in the
// display's format, sorted by their offset in the display buffer (band_convert), and the flip thread copies them in address order, one
// memcpy per run of consecutive tiles, as the panel (blit). Written pixel by pixel it took ~23 ms a flip (log of 2026-10-29): the
// scan-out overtook the writes, the bottom of the page did not show and it flickered. The tile rows are not contiguous on this
// console (display 2D thin, same log), hence the sort.
// Other displays (page_ratio): PS4 Pro 4K buffer (supersampling on, even on a 1080p TV: log of 2026-10-29, 43..73 ms a flip pixel by
// pixel, the page flickered) at x2, 720p (base PS4 set to 720p, same day: cut off, ~80 ms) at x2/3. The whole page goes by display
// tiles, each display pixel the nearest sheet pixel (g_page_sx / g_page_sy): the ui thread converts the sheet in place (0 where nothing
// is drawn) and notes each tile's fill, the flip thread builds the drawn tiles, still in address order.
#define RS_BAND_Y0 2 // page rows; RS_PAGE_Y + each is a multiple of 8 (whole tile rows)
#define RS_BAND_Y1 690
#define RS_BAND_ROWS ((RS_BAND_Y1 - RS_BAND_Y0) / 8)
#define RS_BAND_TILES (RS_BAND_ROWS * (RS_PAGE_W / 8))
#define RS_PAGE_ROWS_MAX (RS_PAGE_H * 2 + 16) // display rows of the scaled page, from its first whole tile row (4K)
#define RS_PAGE_TILES_MAX ((3840 / 8) * (RS_PAGE_ROWS_MAX / 8))
typedef struct {
    uint32_t px[RS_PAGE_W * RS_PAGE_H];
    int band_gen; // g_layout_gen the band rows of px were converted for, -1: px is RGBA throughout
    int sparse;   // some band tile is not fully drawn: the copy goes tile by tile (fill)
    uint8_t fill[RS_PAGE_TILES_MAX]; // per tile of g_band_tiles: 0 nothing drawn, 1 partly (0 words are skipped), 2 fully
} page_sheet;
static page_sheet g_page_sheets[2];
static page_sheet *volatile g_page_front;
static volatile int g_page_slot = -1; // 0..2: the page shown, -1: none (the pause menu is on another tab)
static volatile uint64_t g_page_at;    // when the slot was last set: the pause menu is closed when it stops being set
#define RS_PAGE_GRACE_US 100000u        // a page lives this long past its last sighting (it is set every client tick, ~33 ms)
static volatile int g_page_side;       // the game's Options menu is over the page: the depth of the screens opened in it, 0: none
static volatile int g_page_dismissed = -1; // Circle closed the pause menu on this page: hidden while the menu fades out (its tab is still read)
static blit_entry g_band_tiles[RS_PAGE_TILES_MAX]; // by offset: off, idx = tile row * (display width / 8) + tile column
static blit_run g_band_runs[RS_BAND_TILES];        // start and count in tiles of g_band_tiles (1080p only)
static uint32_t g_band_run_n, g_band_n;            // g_band_n: tiles in g_band_tiles
static volatile int g_band_gen = -1, g_band_ok, g_page_scaled; // g_page_scaled: the tiles cover the whole page (page_ratio)
static int16_t g_page_sx[3840];             // scaled: the sheet column of each display column
static int16_t g_page_sy[RS_PAGE_ROWS_MAX]; // scaled: the sheet row of each display row from the first tile row, -1 outside the page
static uint32_t g_page_cols;                // scaled: display tiles a row
static volatile int g_page_wanted;
static void *volatile g_shown_buf; // the display buffer of the last flip
// The scene behind the page, read once when the page opens, before anything of it is drawn: 120x68, each pixel the average of a
// 16x16 block of the screen at 19 % of its brightness (ReSkate's backdrop is black at 0.75 opacity), blurred so that the game's
// own page under ours (the Social tab's text) does not read. ui.cpp spreads it bilinearly over the band.
#define RS_SCENE_W 120
#define RS_SCENE_H 68
static uint32_t g_scene[RS_SCENE_W * RS_SCENE_H];
static volatile int g_scene_state; // 0: wanted, 1: read, -1: not available (the page uses a flat backdrop)
// 1: hub.c gave our pages the game's own translucent backdrop (a Background_Widget, as ReSkate): the overlay draws only the content.
static volatile int g_native_backdrop;
void overlay_page_native_backdrop(int on) { g_native_backdrop = on; }
static volatile int g_page_focus_known; // hub.c reads the page's focus
void overlay_page_focus_known(int on) { g_page_focus_known = on; }
// hub.c: a menu covers the page (its focus is -1). Kept apart from the slot: the focus drops to -1 for ~70 ms when the Start popup
// opens Experimental or Skatepedia, then reads >= 0 again under them; as a slot of -1 it reset the button tracking below and the
// page came back over those screens, with the controller (0.1.8 report, PS4 Pro).
static volatile int g_page_covered;
void overlay_page_covered(int on) { g_page_covered = on; }

const uint32_t *overlay_page_scene(void) { return g_scene_state == 1 ? g_scene : NULL; }
// The overlay's own backdrop: 1080p and 720p displays. ponytail: on the PS4 Pro's 4K one it would be ~21 MB written a flip, never measured;
// the native backdrop (hub.c) covers it there.
int overlay_page_backdrop(void) { return g_attr.width < 3840 && !g_native_backdrop; }

// Ui thread, before the page's first sheet: the buffers hold only the game's picture. ~200 ms (video memory is slow to read), so not
// on the flip thread. Frames that change during the read only mix in the blur.
static void scene_read(void) {
    static uint8_t full[960 * 540 * 4];
    void *buf = g_shown_buf;
    if (!buf || !overlay_grab_frame(buf, full, 960, 540)) {
        g_scene_state = -1;
        return;
    }
    if (g_attr.format == (int32_t)0x88740000) { // HDR: the grab holds PQ codes (top 8 of 10 bits); back to sRGB, as the page is drawn
        static uint8_t from_pq[256];
        for (int c = 0, i = 0; c < 256; c++) { // k_srgb_to_pq rises: the first sRGB value whose code reaches this one
            while (i < 255 && k_srgb_to_pq[i] < c * 4 + 2)
                i++;
            from_pq[c] = (uint8_t)i;
        }
        for (size_t i = 0; i < sizeof(full); i++)
            if ((i & 3) != 3)
                full[i] = from_pq[full[i]];
    }
    for (int y = 0; y < RS_SCENE_H; y++)
        for (int x = 0; x < RS_SCENE_W; x++) {
            uint32_t r = 0, g = 0, b = 0;
            const int sy = y < 67 ? y : 66; // 540 rows: 67 whole blocks
            for (int dy = 0; dy < 8; dy++)
                for (int dx = 0; dx < 8; dx++) {
                    const uint8_t *q = full + ((size_t)(sy * 8 + dy) * 960 + x * 8 + dx) * 4; // BGRA
                    b += q[0], g += q[1], r += q[2];
                }
            g_scene[y * RS_SCENE_W + x] = 0xff000000u | (b * 3 >> 10) << 16 | (g * 3 >> 10) << 8 | r * 3 >> 10; // 64 pixels at 3/16 (19 %)
        }
    for (int pass = 0; pass < 16; pass++) { // [1 2 1] across and down, 8 times each (~50 screen pixels wide): no shape reads
        static uint32_t tmp[RS_SCENE_W * RS_SCENE_H];
        const int dx = !(pass & 1), dy = pass & 1;
        for (int y = 0; y < RS_SCENE_H; y++)
            for (int x = 0; x < RS_SCENE_W; x++) {
                const int x0 = x - dx < 0 ? x : x - dx, x1 = x + dx >= RS_SCENE_W ? x : x + dx;
                const int y0 = y - dy < 0 ? y : y - dy, y1 = y + dy >= RS_SCENE_H ? y : y + dy;
                const uint32_t a = g_scene[y0 * RS_SCENE_W + x0], m = g_scene[y * RS_SCENE_W + x], c = g_scene[y1 * RS_SCENE_W + x1];
                uint32_t out = 0xff000000u;
                for (int k = 0; k < 24; k += 8)
                    out |= (((a >> k & 0xff) + 2 * (m >> k & 0xff) + (c >> k & 0xff)) >> 2) << k;
                tmp[y * RS_SCENE_W + x] = out;
            }
        memcpy(g_scene, tmp, sizeof(tmp));
    }
    g_scene_state = 1;
}

// ponytail: the model scan sometimes misses the menu for a tick; a page lives RS_PAGE_GRACE_US past its last sighting (it is scanned every
// client tick), so the menu closing shows the page for up to that long more (the flip thread checks it too). Upgrade: a real "pause menu open" flag.
void overlay_page_set(int slot) {
    g_page_slot = slot;
    g_page_at = sceKernelGetProcessTime();
}

// 1 while the Multiplayer page is up: it takes the controller (pad.c hides the D-pad, face buttons, triggers and sticks from the game).
int overlay_page_captures(void) {
    return (g_page_slot == 0 || g_page_slot == 1) && !g_page_side && !g_page_covered && g_page_dismissed < 0 &&
           sceKernelGetProcessTime() - g_page_at < RS_PAGE_GRACE_US;
}

// Scaled display: tile t of the page (t = tile row * g_page_cols + column) from the converted sheet `px`, its pixels where the
// display stores them; 0 where the page draws nothing. Returns the drawn pixels.
static int page_tile(const uint32_t *px, uint32_t t, uint32_t tile[64]) {
    const uint32_t x = t % g_page_cols * 8, r = t / g_page_cols * 8;
    int drawn = 0;
    for (int i = 0; i < 64; i++) {
        const int sy = g_page_sy[r + (i >> 3)];
        const uint32_t p = sy < 0 ? 0 : px[sy * RS_PAGE_W + g_page_sx[x + (i & 7)]];
        drawn += p != 0;
        tile[g_intra[i] >> 2] = p;
    }
    return drawn;
}

// The same tile on the PS4 Pro 4K display (x2, whole tile rows inside the page): each sheet pixel a 2x2 block, no table but the
// in-tile order. page_tile took 11..17 ms a flip there, up to 28 (Tatsuki's log of 2026-10-30, 4K HDR): the scan-out overtook the
// writes and the page flickered; the panel, built this way, is ~4 ms. Returns 0 if the tile is not such a one (page_tile then).
static int page_tile_x2(const uint32_t *px, uint32_t t, uint32_t tile[64], const uint8_t *order) {
    const uint32_t x = t % g_page_cols * 8, r = t / g_page_cols * 8;
    if (g_page_sx[1] != 0 || g_page_sy[r] < 0 || g_page_sy[r + 1] != g_page_sy[r] || g_page_sy[r + 7] != g_page_sy[r] + 3)
        return 0; // also the first and last tile rows, where the page starts or ends mid-tile
    const uint32_t *b = px + g_page_sy[r] * RS_PAGE_W + x / 2;
    for (int dy = 0; dy < 8; dy++, b += (dy & 1) ? 0 : RS_PAGE_W) {
        const uint8_t *o = order + dy * 8;
        tile[o[0]] = tile[o[1]] = b[0], tile[o[2]] = tile[o[3]] = b[1];
        tile[o[4]] = tile[o[5]] = b[2], tile[o[6]] = tile[o[7]] = b[3];
    }
    return 1;
}

// Ui thread: the band of `src` (the RGBA page) into the band rows of `dst`, tile after tile in the order of g_band_tiles, each tile's
// pixels where the display stores them (g_intra). A pixel with no alpha becomes 0 (to_display never gives 0): the game's picture stays.
static void band_convert(page_sheet *sh, const uint32_t *src) {
    uint32_t *out = sh->px + RS_BAND_Y0 * RS_PAGE_W;
    sh->sparse = 0;
    if (g_page_scaled) { // the whole sheet in place; fill per display tile
        for (uint32_t i = 0; i < RS_PAGE_W * RS_PAGE_H; i++)
            sh->px[i] = sh->px[i] >> 24 ? to_display(sh->px[i]) : 0;
        for (uint32_t k = 0; k < g_band_n; k++) {
            uint32_t tile[64];
            const int drawn = page_tile(sh->px, g_band_tiles[k].idx, tile);
            sh->fill[k] = drawn == 64 ? 2 : drawn ? 1 : 0;
            sh->sparse = 1;
        }
        return;
    }
    for (uint32_t k = 0; k < RS_BAND_TILES; k++, out += 64) {
        const uint32_t t = g_band_tiles[k].idx;
        const uint32_t *tile = src + (RS_BAND_Y0 + t / (RS_PAGE_W / 8) * 8) * RS_PAGE_W + t % (RS_PAGE_W / 8) * 8;
        int drawn = 0;
        for (int i = 0; i < 64; i++) {
            const uint32_t p = tile[(i >> 3) * RS_PAGE_W + (i & 7)];
            drawn += (p >> 24) != 0;
            out[g_intra[i] >> 2] = p >> 24 ? to_display(p) : 0;
        }
        sh->fill[k] = drawn == 64 ? 2 : drawn ? 1 : 0;
        sh->sparse |= drawn != 64;
    }
}

// Ui thread, menu closed.
void rs_ui_travel_tick(void);
int debug_ui_typing(void); // features/debug_ui/menu.cpp
static void page_ui(void) {
    rs_ui_travel_tick();
    static int shown_slot = -2;
    static uint32_t last_buttons;
    static int last_sticks[4];
    static uint32_t last_buttons_drawn;
    static uint64_t last_us;
    int slot = sceKernelGetProcessTime() - g_page_at < RS_PAGE_GRACE_US ? g_page_slot : -1;
    OverlayPadFlight pad;
    overlay_pad_flight(&pad);
    const uint32_t buttons = overlay_pad_page_buttons() | pad.buttons;
    // ORBIS_PAD_BUTTON_L2 0x100, R2 0x200, OPTIONS 0x8, CIRCLE 0x2000, CROSS 0x4000
    const uint32_t press = buttons & ~last_buttons;
    last_buttons = buttons;
    const int step = ((press & 0x200u) ? 1 : 0) - ((press & 0x100u) ? 1 : 0);
    // Circle on the page is the pause menu's Back: it closes the menu, whose fade-out still shows our tab for a few ticks.
    if (slot < 0 || (g_page_dismissed >= 0 && slot != g_page_dismissed))
        g_page_dismissed = -1;
    if (slot >= 0 && !g_page_side && !debug_ui_typing() && (press & 0x2000u))
        g_page_dismissed = slot;
    if (g_page_dismissed >= 0) {
        __atomic_store_n(&g_page_front, (page_sheet *)NULL, __ATOMIC_RELEASE);
        g_page_wanted = 0, g_scene_state = 0, shown_slot = -2;
        return;
    }
    // ponytail: the game's Options menu (Settings, Skatepedia, ...) is followed from the buttons: Options opens or closes it, Cross goes
    // one screen deeper, Circle one back. A Cross that opens nothing leaves the page hidden until the tab or the pause menu changes.
    // Upgrade: the menu's own model, as watch_tabs reads the tabs.
    // The focus read (hub.c) hides the page under the side menu and the profile, but it stayed >= 0 under the Start popup (Experimental menu,
    // Skatepedia: 0.1.7 report), so the buttons are always followed too; either one hides the page.
    // Reset only when the pause menu is gone (hub.c sets -1) or another tab shows: a client tick slower than the grace (189 ms in the
    // log of 2026-11-12, opening Experimental) also makes `slot` -1 for a moment, and resetting then put the page over the popup.
    if (g_page_slot < 0 || (slot >= 0 && shown_slot >= 0 && slot != shown_slot))
        g_page_side = 0;
    if (slot >= 0 && (press & 0x8u))
        g_page_side = !g_page_side;
    else if (g_page_side && (press & 0x4000u))
        g_page_side++;
    else if (g_page_side && (press & 0x2000u))
        g_page_side--;
    static int said_side;
    if (g_page_side != said_side) {
        said_side = g_page_side;
        rs_log("OrbiSkate: [+%lu ms] pause tabs: Options menu depth %d (buttons)", elapsed_ms(), said_side);
    }
    if (g_page_side || g_page_covered)
        slot = -1;
    if (slot < 0) {
        __atomic_store_n(&g_page_front, (page_sheet *)NULL, __ATOMIC_RELEASE);
        g_page_wanted = 0, g_scene_state = 0;
        if (!g_page_side && !g_page_covered)
            shown_slot = -2;
        return;
    }
    g_page_wanted = 1;
    if (!g_scene_state && !g_native_backdrop)
        scene_read();
    // Redrawn as soon as the controller changes (no rate limit on navigation), else 15 times a second for what changes by itself.
    const uint64_t now = sceKernelGetProcessTime();
    const int sticks[4] = {pad.lx / 100, pad.ly / 100, pad.rx / 100, pad.ry / 100};
    const int moved = buttons != last_buttons_drawn || memcmp(sticks, last_sticks, sizeof(sticks)) || sticks[0] || sticks[1] || sticks[2] || sticks[3];
    if (!step && !moved && slot == shown_slot && now - last_us < 66000u)
        return;
    last_buttons_drawn = buttons;
    memcpy(last_sticks, sticks, sizeof(sticks));
    const int fresh = slot != shown_slot || now - last_us > 400000u;
    last_us = now;
    shown_slot = slot;
    page_sheet *back = g_page_front == &g_page_sheets[0] ? &g_page_sheets[1] : &g_page_sheets[0];
    const uint32_t *page = rs_ui_page(slot, step, cfg_enabled("online"), buttons, pad.lx, pad.ly, pad.rx, pad.ry, fresh);
    memcpy(back->px, page, sizeof(back->px));
    const int gen = g_band_gen;
    back->band_gen = g_band_ok && gen == g_layout_gen && format_handled() ? gen : -1;
    if (back->band_gen >= 0)
        band_convert(back, page);
    __atomic_store_n(&g_page_front, back, __ATOMIC_RELEASE);
}

// The page's display size against the sheet's 1920x1080 frame: num / den, 0 when the display is none of the handled ones.
static int page_ratio(uint32_t *num, uint32_t *den) {
    if (g_attr.width == 1920 && g_attr.height == 1080)
        return *num = 1, *den = 1;
    if (g_attr.width == 3840 && g_attr.height == 2160)
        return *num = 2, *den = 1;
    if (g_attr.width == 1280 && g_attr.height == 720)
        return *num = 2, *den = 3;
    return 0;
}

// Overlay thread: the band's tiles sorted by display offset, and the runs of consecutive ones (~20k offsets at 1080p, ~90k at 4K,
// once a layout).
static void band_build(void) {
    if (g_band_gen == g_layout_gen)
        return;
    uint32_t num = 0, den = 1, cols = RS_PAGE_W / 8, top = RS_PAGE_Y + RS_BAND_Y0;
    int ok = g_intra_ok && g_intra_block && page_ratio(&num, &den);
    const int scaled = num != den;
    g_band_n = RS_BAND_TILES;
    if (ok && scaled) {
        const uint32_t y0 = RS_PAGE_Y * num / den, y1 = ((RS_PAGE_Y + RS_PAGE_H) * num + den - 1) / den, rows = (y1 - (y0 & ~7u) + 7) / 8;
        top = y0 & ~7u;
        cols = g_attr.width / 8;
        g_band_n = rows * cols;
        for (uint32_t x = 0; x < g_attr.width; x++)
            g_page_sx[x] = (int16_t)(x * den / num);
        for (uint32_t r = 0; r < rows * 8; r++) {
            const uint32_t y = top + r;
            g_page_sy[r] = (int16_t)(y < y0 || y >= y1 ? -1 : (int)((y - y0) * den / num));
        }
        g_page_cols = cols;
    }
    for (uint32_t t = 0; ok && t < g_band_n; t++) {
        const uint64_t b = pixel_offset(&g_layout, t % cols * 8, top + t / cols * 8);
        ok = b < 0xffffff00ull && b + 256 <= g_layout.size;
        g_band_tiles[t] = (blit_entry){(uint32_t)b, t};
    }
    g_band_run_n = 0;
    if (ok)
        qsort(g_band_tiles, g_band_n, sizeof(blit_entry), cmp_order);
    g_page_scaled = ok && scaled;
    if (ok && !scaled) {
        for (uint32_t k = 0; k < RS_BAND_TILES; k++) {
            if (k == 0 || g_band_tiles[k].off != g_band_tiles[k - 1].off + 256)
                g_band_runs[g_band_run_n++] = (blit_run){g_band_tiles[k].off, k, 0};
            g_band_runs[g_band_run_n - 1].count++;
        }
    }
    g_band_ok = ok;
    g_band_gen = g_layout_gen;
    rs_log("OrbiSkate: overlay: page band %s (%u tiles, %u runs, x%u/%u, display %ux%u) for layout 0x%x",
           ok ? "copied in address order" : "NOT tiled (pixel by pixel)", g_band_n, g_band_run_n, num, den, g_attr.width, g_attr.height, g_layout.mode);
}

// Overlay thread, after a flip.
static void draw_page(uint8_t *buf) {
    const page_sheet *sh = __atomic_load_n(&g_page_front, __ATOMIC_ACQUIRE);
    if (!buf || overlay_menu_open() || !g_world_ready || !g_layout.valid || !format_handled())
        return;
    if (sh && (g_page_dismissed >= 0 || sceKernelGetProcessTime() - g_page_at >= RS_PAGE_GRACE_US)) // the pause menu closed; the ui thread drops the sheet later
        return;
    if (!sh) {
        if (g_page_wanted) { // before the first sheet, so that it is already converted
            tag_tiles();
            band_build();
        }
        return;
    }
    tag_tiles();
    band_build();
    const int y0 = sheet_px(RS_PAGE_Y);
    if (sh->band_gen != g_layout_gen || !g_band_ok) {
        write_sheet(buf, sh->px, RS_PAGE_W, 0, y0, RS_PAGE_W, RS_PAGE_H);
        return;
    }
    uint8_t order[64]; // g_intra in dwords (g_intra_block: 64 distinct dwords of one 256-byte block)
    for (int i = 0; i < 64; i++)
        order[i] = (uint8_t)(g_intra[i] >> 2);
    for (uint32_t k = 0; k < g_band_n && g_page_scaled; k++) { // the whole page, tile by tile
        if (!sh->fill[k])
            continue;
        uint32_t tile[64];
        if (!page_tile_x2(sh->px, g_band_tiles[k].idx, tile, order))
            page_tile(sh->px, g_band_tiles[k].idx, tile);
        if (sh->fill[k] == 2)
            memcpy(buf + g_band_tiles[k].off, tile, 256);
        else
            for (int i = 0; i < 64; i++)
                if (tile[i])
                    *(volatile uint32_t *)(buf + g_band_tiles[k].off + i * 4) = tile[i];
    }
    if (g_page_scaled)
        return;
    const uint32_t *band = sh->px + RS_BAND_Y0 * RS_PAGE_W;
    for (uint32_t i = 0; i < g_band_run_n && !sh->sparse; i++)
        memcpy(buf + g_band_runs[i].off, band + (size_t)g_band_runs[i].start * 64, (size_t)g_band_runs[i].count * 256);
    for (uint32_t k = 0; k < RS_BAND_TILES && sh->sparse; k++) { // still in address order, the empty tiles skipped
        const uint32_t *tile = band + (size_t)k * 64;
        if (sh->fill[k] == 2)
            memcpy(buf + g_band_tiles[k].off, tile, 256);
        else if (sh->fill[k])
            for (int i = 0; i < 64; i++)
                if (tile[i])
                    *(volatile uint32_t *)(buf + g_band_tiles[k].off + i * 4) = tile[i];
    }
    write_sheet(buf, sh->px, RS_PAGE_W, 0, y0, RS_PAGE_W, RS_BAND_Y0);
    write_sheet(buf, sh->px + RS_BAND_Y1 * RS_PAGE_W, RS_PAGE_W, 0, y0 + RS_BAND_Y1, RS_PAGE_W, RS_PAGE_H - RS_BAND_Y1);
}

// ---- frame grab (features/replay/video_export.c) ----
// The replay export records 960x540, half of the 1920x1080 display: an output pixel is the 2x2 box average of the display
// pixels at twice its coordinates, and an 8x8 display tile holds a 4x4 block of them (8 and 2 both divide the tile size).
// The tile bases cost one sceGpaComputeSurfaceCoord each (~1 us), so they are computed once per layout and output size;
// the pixels inside a tile come from the same g_intra permutation the nametags use (tag_tiles).
#define GRAB_MAX_W 1024 // output size limits: 240x135 tiles for the 960x540 the export writes
#define GRAB_MAX_H 576
#define GRAB_COLS (GRAB_MAX_W / 4)
#define GRAB_ROWS (GRAB_MAX_H / 4)
static uint32_t g_tile_base[GRAB_COLS * GRAB_ROWS];
static uint8_t g_grab_slot[64]; // tile pixel i is scratch[g_grab_slot[i]] when the tile is 256 contiguous bytes
static int g_tile_gen = -1, g_tile_dw, g_tile_dh, g_tile_ok, g_grab_contig;
static int64_t g_grab_lo, g_grab_hi; // first and last byte of the tile relative to its (8x, 8y) pixel

static void grab_build(int dw, int dh) {
    if (g_tile_gen == g_layout_gen && g_tile_dw == dw && g_tile_dh == dh)
        return;
    tag_tiles(); // fills g_intra and logs whether the offsets hold for every tile
    g_tile_gen = g_layout_gen, g_tile_dw = dw, g_tile_dh = dh;
    g_tile_ok = g_layout.valid && g_intra_ok;
    g_grab_contig = 0, g_grab_lo = 0, g_grab_hi = 0;
    if (g_tile_ok) {
        int64_t lo = g_intra[0], hi = g_intra[0];
        for (int i = 1; i < 64; i++)
            lo = g_intra[i] < lo ? g_intra[i] : lo, hi = g_intra[i] > hi ? g_intra[i] : hi;
        g_grab_lo = lo, g_grab_hi = hi;
        g_grab_contig = lo >= 0 && hi - lo == 252;
        if (g_grab_contig) { // the 64 pixels must be the 64 four-byte slots, each exactly once
            uint64_t seen = 0;
            for (int i = 0; i < 64 && g_grab_contig; i++) {
                int64_t d = g_intra[i] - lo;
                unsigned bit = (unsigned)(d >> 2);
                g_grab_contig = !(d & 3) && bit < 64 && !(seen >> bit & 1);
                seen |= 1ull << bit;
                g_grab_slot[i] = (uint8_t)bit;
            }
        }
    }
    int cols = dw / 4, rows = dh / 4;
    uint64_t span = (uint64_t)(g_grab_contig ? g_grab_lo + 256 : g_grab_hi + 4);
    for (int y = 0; g_tile_ok && y < rows; y++)
        for (int x = 0; x < cols; x++) {
            uint64_t off = pixel_offset(&g_layout, (uint32_t)(x * 8), (uint32_t)(y * 8));
            g_tile_base[y * cols + x] = off == ~0ull || off > 0xffffff00ull || off + span > g_layout.size ? 0xffffffffu : (uint32_t)off;
        }
    rs_log("OrbiSkate: overlay: grab %dx%d from %ux%u, %d tiles, %s%s", dw, dh, g_attr.width, g_attr.height, cols * rows,
           g_tile_ok ? "8x8 tile lookup" : "unavailable (tile offsets not uniform)", g_tile_ok && g_grab_contig ? ", contiguous" : "");
}

int overlay_grab_supported(void) {
    return g_layout.valid && format_handled() && g_attr.width >= 2 * 8 && g_attr.height >= 2 * 8;
}

int overlay_grab_frame(const void *buf, uint8_t *dst, int dw, int dh) {
    if (!buf || !dst || dw < 8 || dh < 8 || (dw & 3) || (dh & 3) || dw > GRAB_MAX_W || dh > GRAB_MAX_H)
        return 0;
    if (!overlay_grab_supported() || g_attr.width != (uint32_t)dw * 2 || g_attr.height != (uint32_t)dh * 2)
        return 0; // the box is exactly 2x2: a display of another size needs a sampling step, not this fast path
    grab_build(dw, dh);
    if (!g_tile_ok)
        return 0;
    const uint8_t *src = (const uint8_t *)buf;
    int cols = dw / 4, ten = g_attr.format == (int32_t)0x88000000, contig = g_grab_contig; // A2R10G10B10, else A8R8G8B8
    unsigned rs = ten ? 20 : 16, gs = ten ? 10 : 8, mask = ten ? 0x3ffu : 0xffu, shift = ten ? 4 : 2;
    uint32_t scratch[64] __attribute__((aligned(16)));
    for (int ty = 0; ty < dh / 4; ty++)
        for (int tx = 0; tx < cols; tx++) {
            uint32_t base = g_tile_base[ty * cols + tx];
            uint32_t px[64];
            if (base != 0xffffffffu) {
                if (contig) {
                    memcpy(scratch, src + base + (size_t)g_grab_lo, 256);
                    for (int i = 0; i < 64; i++)
                        px[i] = scratch[g_grab_slot[i]];
                } else
                    for (int i = 0; i < 64; i++)
                        px[i] = *(const volatile uint32_t *)(src + base + (size_t)g_intra[i]);
            }
            uint8_t *out = dst + ((size_t)(ty * 4) * (size_t)dw + (size_t)(tx * 4)) * 4;
            for (int by = 0; by < 4; by++, out += (size_t)dw * 4)
                for (int bx = 0; bx < 4; bx++) {
                    uint8_t *q = out + bx * 4;
                    if (base == 0xffffffffu) {
                        memset(q, 0, 4), q[3] = 0xff;
                        continue;
                    }
                    const uint32_t *t = px + (by * 2) * 8 + bx * 2;
                    uint32_t p0 = t[0], p1 = t[1], p2 = t[8], p3 = t[9];
                    uint32_t sr = ((p0 >> rs) & mask) + ((p1 >> rs) & mask) + ((p2 >> rs) & mask) + ((p3 >> rs) & mask);
                    uint32_t sg = ((p0 >> gs) & mask) + ((p1 >> gs) & mask) + ((p2 >> gs) & mask) + ((p3 >> gs) & mask);
                    uint32_t sb = (p0 & mask) + (p1 & mask) + (p2 & mask) + (p3 & mask);
                    q[0] = (uint8_t)(sb >> shift), q[1] = (uint8_t)(sg >> shift), q[2] = (uint8_t)(sr >> shift), q[3] = 0xff;
                }
        }
    return 1;
}

// The critical part, right after a flip: the display is already scanning this buffer, so only memcpy of converted runs.
static void blit(uint8_t *base, const uint32_t *src) {
    if (panel_scale() == 2) {
        const uint32_t tiles_x = RS_UI_W * 2 / 8, tiles_y = RS_UI_H * 2 / 8;
        for (uint32_t ty = 0; ty < tiles_y; ty++)
            for (uint32_t tx = 0; tx < tiles_x; tx++) {
                uint32_t *dst = (uint32_t *)(base + g_tile_off[ty * tiles_x + tx]);
                for (uint32_t dy = 0; dy < 8; dy++) {
                    const uint32_t *row = src + (ty * 4 + dy / 2) * RS_UI_W + tx * 4;
                    for (uint32_t dx = 0; dx < 8; dx++)
                        dst[g_tile_pix[dy * 8 + dx]] = row[dx / 2];
                }
            }
        return;
    }
    for (uint32_t i = 0; i < g_run_n; i++)
        memcpy(base + g_runs[i].off, src + g_runs[i].start, (size_t)g_runs[i].count * 4);
}

static int panel_fits(void) {
    return g_layout.valid && g_attr.width >= ui_x() + RS_UI_W * (uint32_t)panel_scale() && g_attr.height >= ui_y() + RS_UI_H * (uint32_t)panel_scale() && g_order && g_order_gen == g_layout_gen;
}

// The panel last converted, ready to copy (NULL: none yet). The ImGui frame and its software rasterizer take 13-26 ms,
// up to 57 ms (log of 2026-10-23): run on the flip thread they made it miss the next flips, and those frames were shown
// without the panel (the menu flashed). They now run on their own thread (ui_thread) into the buffer not being copied;
// the flip thread only copies, on every flip.
static uint32_t *volatile g_cpu_front;
static int g_gpu_mem_ok; // the GPU path below has its memory (defined again there)

static void *ui_thread(void *arg) {
    (void)arg;
    uint32_t converted_serial = 0;
    int warned = 0;
    for (;;) {
        chat_input_tick(); // the keyboard is the system's: it is polled whether or not the menu or the panel is drawn
        if (!overlay_menu_open() || g_gpu_mem_ok || !panel_fits()) {
            g_cpu_front = NULL;
            if (!overlay_menu_open() && !g_gpu_mem_ok) { // ponytail: no nametags or chat on the GPU path (its panel frame runs ImGui on the overlay thread)
                tags_ui();
                chat_ui();
                toast_ui();
                hud_ui();
                layers_ui();
                page_ui();
            }
            sceKernelUsleep((g_page_wanted ? 8 : 20) * 1000); // a pause page answers the pad as fast as the menu
            continue;
        }
        const uint32_t *img = rs_ui_frame();
        if (!g_cpu_front || rs_ui_serial() != converted_serial) {
            uint32_t *back = g_cpu_front == g_disp_buf ? g_disp_buf2 : g_disp_buf;
            g_disp = back; // convert() writes g_disp
            if (!convert(img)) {
                if (!warned++)
                    rs_log("OrbiSkate: overlay: pixel format 0x%x not handled, nothing drawn", (unsigned)g_attr.format);
                sceKernelUsleep(500 * 1000);
                continue;
            }
            converted_serial = rs_ui_serial();
            __atomic_store_n(&g_cpu_front, back, __ATOMIC_RELEASE);
        }
        sceKernelUsleep(8 * 1000); // ~120 pad polls a second; rs_ui_frame only redraws when something changed
    }
    return NULL;
}

// On a flip: copy the last converted panel into the buffer now on screen.
static void draw_ui(void *buf) {
    const uint32_t *src = __atomic_load_n(&g_cpu_front, __ATOMIC_ACQUIRE);
    if (buf && src && overlay_menu_open() && panel_fits())
        blit((uint8_t *)buf, src);
}


// ---- Late load (PS5): the display buffers read from the game's swap chain and flip ----
// A PS5 (NexHEN) loads the plugin once the game already runs, on its start screen (log of 2026-10-30: client state 13 on the splash
// 0.4 s after the plugin's init, against ~56 s on a PS4 with GoldHEN): the one sceVideoOutRegisterBuffers call of the boot is never
// seen, and without it the panel was never drawn while the pad hook still took the pad. The driver there (libSceGnmDriverForNeoMode.sprx)
// answers no symbol by name, and the flip's ForWorkload submit is a call into Gnm code linked into the eboot whose command buffer holds only
// the flip, so neither can give the buffers. Instead:
// - the swap chain (render device global, vtable checked) gives the video-out handle, the buffer count and the display size;
// - the flip (IDA sub_47FC50, entry detour, prologue checked) is watched for a few seconds: it receives the presented render target
//   object for the buffer counter % count;
// - a Gnm render target (sce::Gnm::RenderTarget, opengnm GnmRenderTarget, 0x40 bytes: CB_COLOR base >> 8, pitch, slice, view, info,
//   attrib, ..., width | height << 16) is looked for in those objects and the objects they point to, then in the swap chain's.
// The result is used only if every buffer has its own address, one shared description, a display tile mode, a drawable format and
// memory the CPU can reach: a wrong address would make the CPU path write the panel into some other object.
#if defined(ADDR_SWAPCHAIN_FLIP)
#define RS_FLIP_SLOTS 8
typedef void (*flip_fn)(void *, void *);
static Detour g_flip_detour;
static volatile int g_flip_rec; // recording: set by the overlay thread, cleared by the hook after enough flips
static volatile uint32_t g_flip_seen, g_flip_conflicts;
static void *volatile g_flip_sc;
static void *volatile g_flip_rt[RS_FLIP_SLOTS];
static int g_late_tilemode = -1; // the tile mode index of the render targets, used for the first layout
static uint32_t g_sc_w, g_sc_h;  // the swap chain's display size

// The game's swap chain, read only: video-out handle, buffer count, display size.
static uintptr_t swapchain_read(int32_t *handle, uint32_t *count) {
    uint64_t dev = 0, sc = 0, vt = 0;
    if (!read_u64(g_base + ADDR_RENDER_DEVICE, &dev) || !read_u64(dev + ADDR_RENDER_DEVICE_SWAPCHAIN, &sc) || !read_u64(sc, &vt) ||
        vt != g_base + ADDR_SWAPCHAIN_VTABLE || !readable(sc, ADDR_SWAPCHAIN_VO_HANDLE + 4, NULL, NULL)) {
        rs_log("OrbiSkate: overlay late: swap chain not found (device 0x%llx, swap chain 0x%llx, vtable 0x%llx)", (unsigned long long)dev,
               (unsigned long long)sc, (unsigned long long)vt);
        return 0;
    }
    *handle = *(const volatile int32_t *)(sc + ADDR_SWAPCHAIN_VO_HANDLE);
    *count = *(const volatile uint32_t *)(sc + ADDR_SWAPCHAIN_BUFFER_COUNT);
    g_sc_w = *(const volatile uint32_t *)(sc + ADDR_SWAPCHAIN_WIDTH);
    g_sc_h = *(const volatile uint32_t *)(sc + ADDR_SWAPCHAIN_HEIGHT);
    rs_log("OrbiSkate: overlay late: swap chain 0x%llx, video-out handle 0x%x, %u buffers, %ux%u", (unsigned long long)sc, (unsigned)*handle,
           *count, g_sc_w, g_sc_h);
    return (uintptr_t)sc;
}

static void flip_hook(void *sc, void *rt) {
    if (g_flip_rec && sc && readable((uintptr_t)sc + ADDR_SWAPCHAIN_FRAME, 8, NULL, NULL)) {
        uint64_t frame = *(const volatile uint64_t *)((uintptr_t)sc + ADDR_SWAPCHAIN_FRAME);
        uint32_t count = *(const volatile uint32_t *)((uintptr_t)sc + ADDR_SWAPCHAIN_BUFFER_COUNT);
        if (count && count <= RS_FLIP_SLOTS) {
            uint32_t idx = (uint32_t)(frame % count); // the buffer this flip shows, as the flip computes it
            g_flip_sc = sc;
            if (!g_flip_rt[idx])
                g_flip_rt[idx] = rt;
            else if (g_flip_rt[idx] != rt)
                g_flip_conflicts++;
            if (++g_flip_seen >= 120)
                g_flip_rec = 0;
        }
    }
    Detour_Stub(&g_flip_detour, flip_fn, sc, rt);
}

// The VideoOut pixel format of a render target's CB_COLOR_INFO, 0 if the plugin cannot draw it.
static int32_t rt_format(uint32_t info) {
    uint32_t fmt = (info >> 2) & 0x1f, swap = (info >> 11) & 3;
    if (fmt == 10 && swap == 1) // COLOR_8_8_8_8, SWAP_ALT: B G R A in memory
        return (int32_t)0x80000000;
    if (fmt == 10 && swap == 0) // COLOR_8_8_8_8, SWAP_STD: R G B A in memory
        return (int32_t)0x80002200;
    if (fmt == 9 && swap == 1) // COLOR_2_10_10_10, R in the top bits. ponytail: PQ (HDR) cannot be told apart here; drawn as SDR
        return (int32_t)0x88000000;
    return 0;
}

// A display render target at w (16 dwords): display tile mode, 8888 or 2_10_10_10, a pitch covering the swap chain's width, and a size
// field equal to the swap chain's size (or that size - 1, or left at 0).
static int rt_plausible(const uint32_t *w) {
    uint32_t width = w[15] & 0xffff, height = w[15] >> 16, fmt = (w[4] >> 2) & 0x1f, tm = w[5] & 0x1f, pitch = ((w[1] & 0x7ff) + 1) * 8;
    int size_ok = (width == g_sc_w && height == g_sc_h) || (width + 1 == g_sc_w && height + 1 == g_sc_h) || w[15] == 0;
    return w[0] && g_sc_w && size_ok && (fmt == 9 || fmt == 10) && tm >= GNM_TM_DISPLAY_LINEAR_ALIGNED && tm <= GNM_TM_DISPLAY_2D_THIN_PRT &&
           pitch >= g_sc_w && pitch < g_sc_w + 256;
}

// Up to max render targets with distinct bases, in [obj, obj + len) and in the first 0x200 bytes of the objects it points to.
static int rt_search(uintptr_t obj, size_t len, uint32_t (*out)[16], uintptr_t *where, int max) {
    int n = 0;
    for (int level = 0; level < 2 && n < max; level++)
        for (size_t o = 0; o + 8 <= len && n < max; o += level ? 8 : 4) {
            uintptr_t at = obj + o, span = 0x40;
            if (level == 1) { // follow a pointer
                uint64_t ptr = *(const volatile uint64_t *)at;
                if (ptr < 0x100000 || (ptr & 3) || !readable(ptr, 0x200, NULL, NULL))
                    continue;
                at = ptr, span = 0x200;
            }
            for (uintptr_t q = at; q + 0x40 <= at + span && n < max; q += 4) {
                if (level == 0 && q != at)
                    break; // level 0 tries every dword offset of the object itself, one per outer step
                if (!readable(q, 0x40, NULL, NULL))
                    break;
                const uint32_t *w = (const uint32_t *)q;
                if (!rt_plausible(w))
                    continue;
                int dup = 0;
                for (int k = 0; k < n; k++)
                    dup |= out[k][0] == w[0];
                if (dup)
                    continue;
                memcpy(out[n], w, 0x40);
                where[n++] = q;
            }
        }
    return n;
}

// Fills what voreg_hook would have, from n render targets in buffer order and the swap chain's handle.
static int rt_adopt(uint32_t (*rt)[16], int n, int32_t handle) {
    const uint32_t *r = rt[0];
    for (int i = 1; i < n; i++)
        if (rt[i][1] != r[1] || rt[i][2] != r[2] || rt[i][4] != r[4] || rt[i][5] != r[5] || rt[i][15] != r[15]) {
            rs_log("OrbiSkate: overlay late: render target %d is described differently from the first, not used", i);
            return 0;
        }
    int32_t format = rt_format(r[4]);
    uint32_t pitch = ((r[1] & 0x7ff) + 1) * 8;
    int tm = (int)(r[5] & 0x1f);
    if (!format) {
        rs_log("OrbiSkate: overlay late: colour format (info 0x%x) not drawable, not used", r[4]);
        return 0;
    }
    for (int i = 0; i < n; i++) {
        uint64_t addr = (uint64_t)rt[i][0] << 8;
        if (!readable(addr, 4, NULL, NULL) || !readable(addr + (uint64_t)pitch * g_sc_h * 4 - 4, 4, NULL, NULL)) {
            rs_log("OrbiSkate: overlay late: buffer %d at 0x%llx is not mapped for the CPU, not used", i, (unsigned long long)addr);
            return 0;
        }
    }
    memset(&g_attr, 0, sizeof(g_attr));
    g_attr.format = format;
    g_attr.tmode = tm == GNM_TM_DISPLAY_LINEAR_ALIGNED ? 1 : 0;
    g_attr.width = g_sc_w, g_attr.height = g_sc_h, g_attr.pixelPitch = pitch;
    for (int i = 0; i < n; i++)
        g_buffers[i] = (void *)(uintptr_t)((uint64_t)rt[i][0] << 8);
    g_late_tilemode = tm;
    g_buffer_count = n;
    __atomic_store_n(&g_vo_handle, handle, __ATOMIC_RELEASE);
    rs_log("OrbiSkate: overlay late: using %d buffers (%p %p %p), %ux%u pitch %u format 0x%x tile mode %d, handle 0x%x", n, g_buffers[0],
           g_buffers[1], n > 2 ? g_buffers[2] : NULL, g_sc_w, g_sc_h, pitch, (unsigned)format, tm, (unsigned)handle);
    return 1;
}

static int late_buffers(void) {
    rs_log("OrbiSkate: overlay late: no RegisterBuffers call seen (plugin loaded after the game set up its display, as on a PS5)");
    int32_t handle = -1;
    uint32_t count = 0;
    if (!swapchain_read(&handle, &count))
        return 0;
    if (count < 2 || count > RS_FLIP_SLOTS || g_sc_w < 640 || g_sc_w > 4096 || g_sc_h < 360 || g_sc_h > 2304) {
        rs_log("OrbiSkate: overlay late: swap chain values not plausible, not used");
        return 0;
    }
    static const uint8_t k_prologue[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x58};
    uintptr_t fn = g_base + ADDR_SWAPCHAIN_FLIP;
    if (!readable(fn, sizeof(k_prologue), NULL, NULL) || memcmp((const void *)fn, k_prologue, sizeof(k_prologue)) != 0) {
        rs_log("OrbiSkate: overlay late: flip prologue at 0x%lx MISMATCH, not hooked", (unsigned long)fn);
        return 0;
    }
    g_flip_rec = 1;
    Detour_Construct(&g_flip_detour, DetourMode_x64);
    if (!Detour_DetourFunction(&g_flip_detour, (uint64_t)fn, (void *)flip_hook)) {
        g_flip_rec = 0;
        rs_log("OrbiSkate: overlay late: flip detour failed");
        return 0;
    }
    if (g_flip_detour.StubSize != sizeof(k_prologue) + 14) { // as install_logging_hook: whole instructions, the 17 checked bytes only
        g_flip_rec = 0;
        rs_log("OrbiSkate: overlay late: flip detour displaced %zu bytes, not %zu, restoring", g_flip_detour.StubSize - 14, sizeof(k_prologue));
        Detour_RestoreFunction(&g_flip_detour);
        return 0;
    }
    rs_log("OrbiSkate: overlay late: flip hooked at 0x%lx (displaced %zu bytes)", (unsigned long)fn, g_flip_detour.StubSize - 14);
    for (int i = 0; i < 100 && g_flip_rec; i++) // 120 flips: 2-4 s
        sceKernelUsleep(100 * 1000);
    g_flip_rec = 0; // the hook stays, only passing through
    sceKernelUsleep(50 * 1000);
    rs_log("OrbiSkate: overlay late: %u flips seen, %u changed target, targets %p %p %p", g_flip_seen, g_flip_conflicts, g_flip_rt[0], g_flip_rt[1],
           g_flip_rt[2]);
    if (!g_flip_seen || !g_flip_sc)
        return 0;

    uint32_t rt[RS_FLIP_SLOTS][16];
    uintptr_t where[RS_FLIP_SLOTS];
    int distinct = !g_flip_conflicts;
    for (uint32_t i = 0; i < count; i++)
        for (uint32_t k = 0; k <= i; k++)
            if (!g_flip_rt[i] || (k < i && g_flip_rt[k] == g_flip_rt[i]))
                distinct = 0;
    if (distinct) { // one presented object per buffer: one display render target in or under each
        int ok = 1;
        for (uint32_t i = 0; i < count && ok; i++)
            ok = rt_search((uintptr_t)g_flip_rt[i], 0x180, &rt[i], &where[i], 1) == 1;
        for (uint32_t i = 0; i < count && ok; i++)
            for (uint32_t k = 0; k < i; k++)
                ok &= rt[i][0] != rt[k][0];
        if (ok) {
            rs_log("OrbiSkate: overlay late: render targets found through the presented objects");
            return rt_adopt(rt, (int)count, handle);
        }
    }
    // the swap chain's own render targets, in the order they are stored (PS5 run of 2026-10-30: three objects 0x1f0 apart at +0x80)
    int n = rt_search((uintptr_t)g_flip_sc, 0x500, rt, where, RS_FLIP_SLOTS);
    for (int i = 0; i < n; i++)
        rs_log("OrbiSkate: overlay late: swap chain render target %d at %p base 0x%llx", i, (void *)where[i], (unsigned long long)rt[i][0] << 8);
    if (n != (int)count) {
        rs_log("OrbiSkate: overlay late: %d render targets in the swap chain for %u buffers, not used", n, count);
        return 0;
    }
    return rt_adopt(rt, n, handle);
}
#else
static int late_buffers(void) { return 0; }
#endif

// ---- GPU path (config gpu_overlay) ----
// The CPU path above draws into a buffer the display is already scanning. Here the panel is instead copied by the GPU: the game's
// sceGnmSubmitAndFlipCommandBuffersForWorkload is hooked and one more command buffer is appended to the submit, after the game's own
// ones and before the flip: wait for the rendering to finish, then DMA_DATA packets (the command processor's copy engine, no shader)
// copy the panel, already in the tile order of the display buffer (the runs of g_runs), from a staging buffer into the buffer being
// flipped. Only OpenOrbis, the GoldHEN SDK (Detour) and opengnm's PM4 definitions are used.
#define RS_GPU_SETS 2
#define RS_GPU_DCBS 16 // run of 2026-10-23: crash with 4 while riding (a command buffer still queued may have been rewritten)
#define RS_GPU_DCB_BYTES 0x4000
#define RS_GPU_SWAP_SUBMITS 8 // game submits before a staging set the GPU may still read can be written again

typedef int32_t (*submit_fn)(uint32_t, uint32_t, void *const[], uint32_t *, void *const[], uint32_t *, uint32_t, uint32_t, uint32_t, int64_t);
static Detour g_submit_detour;
static int g_gpu_active;
static uint32_t *g_sets[RS_GPU_SETS];
static uint32_t *g_dcbs[RS_GPU_DCBS];
static volatile int g_live_set = -1; // staging set the hook copies from; -1: nothing to draw
static volatile uint32_t g_submits, g_injected, g_dcb_next;

// Command buffer: wait for the graphics writes of the game, then one DMA_DATA per run. Returns the size in dwords, 0 if it does not fit.
static uint32_t build_dcb(uint32_t *d, uint64_t dst, uint64_t src) {
    uint32_t n = 0;
    if (7 + (size_t)g_run_n * 7 > RS_GPU_DCB_BYTES / 4)
        return 0;
    // as opengnm's sceGnmDrawCmdWaitGraphicsWrite with all render targets and the depth buffer
    d[n++] = PKT3(PKT3_ACQUIRE_MEM, 5, 0);
    d[n++] = 0x7fc0u | S_0301F0_CB_ACTION_ENA(1) | S_0301F0_DB_ACTION_ENA(1) | S_0301F0_TCL1_VOL_ACTION_ENA(1) | S_0301F0_TC_VOL_ACTION_ENA(1) |
             S_0301F0_TC_WB_ACTION_ENA(1);
    d[n++] = 0xffffffffu;
    d[n++] = 0xffu;
    d[n++] = 0;
    d[n++] = 0;
    d[n++] = 0xa; // poll interval
    for (uint32_t i = 0; i < g_run_n; i++) { // as opengnm's sceGnmDrawCmdCopyMemory
        uint64_t from = src + (uint64_t)g_runs[i].start * 4, to = dst + g_runs[i].off;
        d[n++] = PKT3(PKT3_DMA_DATA, 5, 0);
        d[n++] = S_500_SRC_SEL(V_500_SRC_ADDR) | S_500_DST_SEL(V_500_DST_ADDR) | S_500_CP_SYNC(1);
        d[n++] = (uint32_t)from;
        d[n++] = (uint32_t)(from >> 32);
        d[n++] = (uint32_t)to;
        d[n++] = (uint32_t)(to >> 32);
        d[n++] = S_415_BYTE_COUNT_GFX6(g_runs[i].count * 4);
    }
    return n;
}

// gpu_submit_probe: the submit hooked, nothing injected. The PM4 type 3 opcodes of a command buffer, in order, with its draws and
// dispatches counted: tells whether the game's last command buffer (the one holding the flip) still draws into the display buffer.
static void pm4_walk(const char *label, const uint32_t *d, uint32_t bytes) {
    char ops[512];
    size_t o = 0;
    uint32_t n = bytes / 4, i = 0, pkts = 0, draws = 0, dispatches = 0;
    ops[0] = 0;
    if (!readable((uintptr_t)d, bytes ? bytes : 4, NULL, NULL)) {
        rs_log("OrbiSkate: overlay gpu probe: %s %p (%u bytes) not readable", label, (const void *)d, bytes);
        return;
    }
    while (i < n) {
        uint32_t h = d[i], type = h >> 30;
        if (type == 2) { // filler
            i++;
            continue;
        }
        if (type != 3) {
            snprintf(ops + o, sizeof(ops) - o, " ?%08x@%u", h, i);
            break;
        }
        uint32_t op = (h >> 8) & 0xff, cnt = ((h >> 16) & 0x3fff) + 1;
        pkts++;
        if (op == 0x27 || op == 0x2d || op == 0x2e || op == 0x38 || op == 0x35) // DRAW_INDEX_2, DRAW_INDEX_AUTO, _IMMD, DRAW_INDEX_INDIRECT_MULTI, DRAW_INDEX_OFFSET_2
            draws++;
        if (op == 0x15 || op == 0x16) // DISPATCH_DIRECT, DISPATCH_INDIRECT
            dispatches++;
        if (o < sizeof(ops) - 8)
            o += (size_t)snprintf(ops + o, sizeof(ops) - o, " %02x", op);
        i += 1 + cnt;
    }
    rs_log("OrbiSkate: overlay gpu probe: %s %p %u bytes, %u packets, %u draws, %u dispatches:%s", label, (const void *)d, bytes, pkts, draws,
           dispatches, ops);
}

static int g_gpu_probe; // gpu_submit_probe: hooked for the log only

#define RS_GPU_MAX_DCBS 16
static int32_t submit_hook(uint32_t workload, uint32_t count, void *const dcb[], uint32_t *dcb_sz, void *const ccb[], uint32_t *ccb_sz, uint32_t vo,
                           uint32_t buf, uint32_t mode, int64_t arg) {
    void *dcbs[RS_GPU_MAX_DCBS + 1], *ccbs[RS_GPU_MAX_DCBS + 1];
    uint32_t sizes[RS_GPU_MAX_DCBS + 1], csizes[RS_GPU_MAX_DCBS + 1];
    int set = g_live_set;
    g_submits++;
    if (g_gpu_probe && dcb && dcb_sz && (g_submits <= 3 || g_submits % 1800 == 0)) {
        rs_log("OrbiSkate: overlay gpu probe: submit #%u workload %u, %u command buffers, ccb %s, video out %u, buffer %u, flip mode %u",
               g_submits, workload, count, ccb ? "yes" : "none", vo, buf, mode);
        for (uint32_t i = 0; i < count && i < RS_GPU_MAX_DCBS; i++) {
            char label[24];
            snprintf(label, sizeof(label), "dcb %u/%u", i, count);
            if (i + 2 >= count) // the last two in full (opcodes); the others by size
                pm4_walk(label, (const uint32_t *)dcb[i], dcb_sz[i]);
            else
                rs_log("OrbiSkate: overlay gpu probe: %s %p %u bytes", label, dcb[i], dcb_sz[i]);
        }
    }
    if (set >= 0 && dcb && dcb_sz && count >= 1 && count < RS_GPU_MAX_DCBS && buf < (uint32_t)g_buffer_count && g_buffers[buf] && g_run_n &&
        g_order_gen == g_layout_gen) {
        uint32_t *d = g_dcbs[g_dcb_next++ % RS_GPU_DCBS];
        uint32_t n = build_dcb(d, (uint64_t)g_buffers[buf], (uint64_t)g_sets[set]);
        if (n) {
            // The driver looks for the "prepareFlip packet" in the game's last command buffer (klog of 2026-10-22: "GnmDriver Error:
            // Cannot find 'prepareFlip packet'" and a frozen game with ours appended last): ours goes right before the last one.
            uint32_t at = count - 1;
            memcpy(dcbs, dcb, at * sizeof(void *));
            memcpy(sizes, dcb_sz, at * sizeof(uint32_t));
            dcbs[at] = d, sizes[at] = n * 4;
            dcbs[count] = dcb[at], sizes[count] = dcb_sz[at];
            if (ccb && ccb_sz) { // one constant command buffer entry per command buffer; none for ours
                memcpy(ccbs, ccb, at * sizeof(void *));
                memcpy(csizes, ccb_sz, at * sizeof(uint32_t));
                ccbs[at] = NULL, csizes[at] = 0;
                ccbs[count] = ccb[at], csizes[count] = ccb_sz[at];
                ccb = ccbs, ccb_sz = csizes;
            }
            if (g_injected < 3) { // what the game submits: the last command buffer must hold the flip
                rs_log("OrbiSkate: overlay gpu: submit with %u command buffers, sizes %u %u .. last %u, buffer %u, ccb %s", count,
                       dcb_sz[0], count > 1 ? dcb_sz[1] : 0, dcb_sz[at], buf, ccb ? "yes" : "none");
                dump_bytes("gnm last dcb", (uintptr_t)dcb[at], dcb_sz[at] < 64 ? dcb_sz[at] : 64);
            }
            dcb = dcbs, dcb_sz = sizes, count++;
            g_injected++;
        }
    }
    return Detour_Stub(&g_submit_detour, submit_fn, workload, count, dcb, dcb_sz, ccb, ccb_sz, vo, buf, mode, arg);
}

// Memory both the CPU and the GPU see (direct memory, write-back, coherent): two staging sets for the panel and the command buffers.
static int gpu_alloc(void) {
    size_t set_bytes = (size_t)RS_UI_W * RS_UI_H * 4, total = RS_GPU_SETS * set_bytes + (size_t)RS_GPU_DCBS * RS_GPU_DCB_BYTES;
    total = (total + 0xffff) & ~(size_t)0xffff;
    off_t phys = 0;
    void *addr = NULL;
    int32_t rc = sceKernelAllocateDirectMemory(0, (off_t)sceKernelGetDirectMemorySize(), total, 0x10000, 3 /* WB_ONION */, &phys);
    if (rc != 0) {
        rs_log("OrbiSkate: overlay gpu: direct memory allocation of %zu bytes failed (0x%x)", total, (unsigned)rc);
        return 0;
    }
    rc = sceKernelMapDirectMemory(&addr, total, 0x33 /* CPU and GPU read/write */, 0, phys, 0x10000);
    if (rc != 0 || !addr) {
        rs_log("OrbiSkate: overlay gpu: mapping %zu bytes failed (0x%x)", total, (unsigned)rc);
        return 0;
    }
    uint8_t *p = (uint8_t *)addr;
    for (int i = 0; i < RS_GPU_SETS; i++, p += set_bytes)
        g_sets[i] = (uint32_t *)p;
    for (int i = 0; i < RS_GPU_DCBS; i++, p += RS_GPU_DCB_BYTES)
        g_dcbs[i] = (uint32_t *)p;
    g_disp = g_sets[0];
    rs_log("OrbiSkate: overlay gpu: %zu bytes of direct memory at %p (sets %p %p, command buffers %p)", total, addr, (void *)g_sets[0], (void *)g_sets[1],
           (void *)g_dcbs[0]);
    return 1;
}

static void *find_gnm_symbol(const char *symbol) {
    OrbisKernelModule handles[256];
    size_t count = 0;
    if (sceKernelGetModuleList(handles, sizeof(handles) / sizeof(handles[0]), &count) != 0)
        return NULL;
    for (size_t i = 0; i < count; i++) {
        OrbisKernelModuleInfo info;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelGetModuleInfo(handles[i], &info) != 0 || !strstr(info.name, "GnmDriver"))
            continue;
        void *at = NULL;
        int32_t rc = sceKernelDlsym(handles[i], symbol, &at);
        rs_log("OrbiSkate: overlay gpu: module '%s' %s -> %p (0x%x)", info.name, symbol, at, (unsigned)rc);
        return rc == 0 ? at : NULL;
    }
    // The module list holds the eboot only (run of 2026-10-22). Loading an already loaded module returns its handle.
    static const char *const names[] = {"libSceGnmDriver.sprx", "/system/common/lib/libSceGnmDriver.sprx", "libSceGnmDriverForNeoMode.sprx"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        int32_t handle = (int32_t)sceKernelLoadStartModule(names[i], 0, NULL, 0, NULL, NULL);
        void *at = NULL;
        int32_t rc = handle > 0 ? sceKernelDlsym(handle, symbol, &at) : handle;
        rs_log("OrbiSkate: overlay gpu: LoadStartModule('%s') -> handle %d, %s -> %p (0x%x), %zu modules in the list", names[i], handle, symbol, at,
               (unsigned)rc, count);
        if (rc == 0 && at)
            return at;
    }
    return NULL;
}

static int g_gpu_mem_ok;

static void gpu_init(void) {
    g_gpu_probe = !cfg_enabled("gpu_overlay") && cfg_enabled("gpu_submit_probe");
    if (!cfg_enabled("gpu_overlay")) {
        rs_log("OrbiSkate: overlay gpu: disabled (gpu_overlay=0), CPU path");
        return;
    }
    g_gpu_mem_ok = gpu_alloc();
}

// libSceGnmDriver is not in the module list yet when the plugin loads (run of 2026-10-22: 1 module): hooked from the overlay thread,
// retried a few times; until it is hooked the CPU path draws.
static void gpu_hook(void) {
    void *fn = find_gnm_symbol("sceGnmSubmitAndFlipCommandBuffersForWorkload");
    if (!fn || !readable((uintptr_t)fn, 32, NULL, NULL))
        return;
    dump_bytes("gnm submit (before)", (uintptr_t)fn, 32);
    Detour_Construct(&g_submit_detour, DetourMode_x64);
    void *stub = Detour_DetourFunction(&g_submit_detour, (uint64_t)fn, (void *)submit_hook);
    if (!stub) {
        rs_log("OrbiSkate: overlay gpu: Detour_DetourFunction failed, CPU path");
        return;
    }
    dump_bytes("gnm submit (trampoline)", (uintptr_t)stub, g_submit_detour.StubSize);
    rs_log("OrbiSkate: overlay gpu: submit hooked at %p (hook %p, stub %p, displaced %zu bytes)", fn, (void *)submit_hook, stub,
           g_submit_detour.StubSize - 14);
    g_gpu_active = !g_gpu_probe; // probe: the CPU path keeps drawing
}

// On a flip event (overlay thread): keep the staging set of the panel up to date. The hook does the drawing.
static void gpu_update(uint32_t flips) {
    static uint32_t converted_serial, swap_submit;
    static int was_open;
    int open = overlay_menu_open() && g_world_ready;
    if (!open || !g_layout.valid || g_attr.width < ui_x() + RS_UI_W * (uint32_t)panel_scale() || g_attr.height < ui_y() + RS_UI_H * (uint32_t)panel_scale()) {
        g_live_set = -1;
        was_open = 0;
        return;
    }
    if ((!g_order || g_order_gen != g_layout_gen) && !build_order())
        return;
    if (!was_open) {
        const uint32_t *img = rs_ui_frame();
        g_disp = g_sets[0];
        if (!convert(img)) {
            rs_log("OrbiSkate: overlay gpu: pixel format 0x%x not handled, nothing drawn", (unsigned)g_attr.format);
            return;
        }
        converted_serial = rs_ui_serial();
        swap_submit = g_submits;
        g_live_set = 0;
        was_open = 1;
        return;
    }
    const uint32_t *img = rs_ui_frame();
    // Counted in game submits: the overlay thread wakes far less often than the game flips while it redraws (~90 ms a draw).
    if (rs_ui_serial() != converted_serial && g_submits - swap_submit >= RS_GPU_SWAP_SUBMITS) {
        int idle = 1 - g_live_set;
        g_disp = g_sets[idle];
        convert(img);
        converted_serial = rs_ui_serial();
        swap_submit = g_submits;
        g_live_set = idle;
    }
}

static void *overlay_thread(void *arg) {
    (void)arg;
    sceKernelUsleep(1000 * 1000);
    const int late = g_client != 0 && g_vo_handle < 0; // the game's client already exists a second after the plugin's init: loaded late (PS5)
    for (int i = 0; i < 300 && !g_client; i++)
        sceKernelUsleep(200 * 1000);
    sceKernelUsleep((late ? 1 : 3) * 1000 * 1000);
    // No limit on a normal load: the boot mod merge (src/modmerge/run.cpp) holds the game for minutes before its
    // RegisterBuffers call (108 s seen with 9 mods), and the hook stays in place whatever the wait.
    for (int i = 0; (!late || i < 2) && g_vo_handle < 0; i++)
        sceKernelUsleep(500 * 1000);
    // Only on a late load: a PS4 that missed the call for another reason keeps the old behaviour (no flip hook on running code).
    if (g_vo_handle < 0 && !(late && late_buffers())) {
        rs_log("OrbiSkate: overlay: no RegisterBuffers call seen and no display buffers found, giving up");
        return NULL;
    }
    OrbisKernelEqueue eq;
    int32_t rc = sceKernelCreateEqueue(&eq, "orbiskate_overlay");
    int32_t rc2 = rc == 0 ? sceVideoOutAddFlipEvent(eq, g_vo_handle, NULL) : rc;
    rs_log("OrbiSkate: overlay: equeue 0x%x, AddFlipEvent(handle %d) 0x%x", (unsigned)rc, g_vo_handle, (unsigned)rc2);
    if (rc2 != 0)
        return NULL;
    uint32_t flips = 0, shown = 0, tries = 0, gpu_tries = 0;
    int dumped = 0;
    uint64_t total_us = 0, worst_us = 0; // time spent in draw_ui per flip (closed menu: ~0)
    uint64_t rate_t0 = sceKernelGetProcessTime();
    uint32_t rate_flips = 0;
    uint64_t last_flip_us = 0, flip_gap_us = 0;
    for (;;) {
        OrbisKernelEvent ev;
        int32_t n = 0;
        OrbisKernelUseconds timeout = 1000000;
        if (sceKernelWaitEqueue(eq, &ev, 1, &n, &timeout) != 0 || n < 1)
            continue;
        OrbisVideoOutFlipStatus st;
        memset(&st, 0, sizeof(st));
        if (sceVideoOutGetFlipStatus(g_vo_handle, &st) != 0)
            continue;
        flips++;
        uint64_t now = sceKernelGetProcessTime();
        // ponytail: the gap is seen from this thread's wake-ups (flip events may come grouped), close enough for a HUD
        if (last_flip_us && now - last_flip_us > flip_gap_us)
            flip_gap_us = now - last_flip_us;
        last_flip_us = now;
        if (now - rate_t0 >= 1000000) { // the game's frame rate: its flips over the last second
            g_flip_rate = (float)(flips - rate_flips) * 1e6f / (float)(now - rate_t0);
            g_flip_gap_ms = (float)flip_gap_us / 1000.0f;
            rate_t0 = now, rate_flips = flips, flip_gap_us = 0;
        }
        if ((g_gpu_mem_ok || g_gpu_probe) && !g_gpu_active && !g_submit_detour.StubSize && flips % 120 == 1 && gpu_tries < 5) {
            gpu_tries++;
            gpu_hook();
        }
        int cur = st.currentBuffer;
        if (cur >= 0 && cur < g_buffer_count && g_buffers[cur]) {
            g_shown_buf = g_buffers[cur];
            // Speed and air HUD first: it sits in the top rows, which the scan-out reaches ~1 ms after the flip. Drawn after the
            // tags, chat and video export it missed that scan on some frames (flicker, user test of 2026-11-12).
            draw_hud(g_buffers[cur]);
            if (!g_layout.valid) { // first guess, validated on the console of 2026-10-21: display 2D thin, GPU base (a linear attribute: linear)
                // a PS4 Pro (and a PS5) running the game in Neo mode tiles its display buffers the Neo way: read as base, the panel is scrambled
                const int neo = sceKernelIsNeoMode() == 1;
                int mode = g_attr.tmode == 1 ? GNM_TM_DISPLAY_LINEAR_ALIGNED : GNM_TM_DISPLAY_2D_THIN;
#if defined(ADDR_SWAPCHAIN_FLIP)
                if (g_late_tilemode >= 0)
                    mode = g_late_tilemode; // late load: the tile mode the game's render targets name
#endif
                if (layout_init(&g_layout, mode, neo))
                    g_layout_gen++;
                if (neo && !g_layout.neo4k)
                    g_detected = 0; // that guess is only validated on a base PS4: let the picture choose (the 4K layout is solved, pixel_offset)
                rs_log("OrbiSkate: overlay: first layout %s gpu %d (neo mode %d), %ux%u pitch %u", g_layout.valid ? "set" : "FAILED", neo,
                       sceKernelIsNeoMode(), g_attr.width, g_attr.height, g_attr.pixelPitch);
            } else if (!dumped && flips >= 300 && overlay_menu_open() && g_world_ready && cfg_enabled("display_dump")) {
                // Raw display dump, once per boot, at the first menu opening in a scene with detail (a loading screen would be useless), whatever the
                // resolution: for working a display layout out offline (the PS4 Pro 4K one was solved this way, 2026-10-27). One file per size.
                dumped = 1;
                char path[96];
                snprintf(path, sizeof(path), "/data/OrbiSkate/display_dump_%ux%u.raw", g_attr.width, g_attr.height);
                int32_t fd = sceKernelOpen(path, RS_O_WRONLY | RS_O_CREAT | RS_O_TRUNC, 0666);
                size_t total = (size_t)g_attr.pixelPitch * g_attr.height * 4, done = 0;
                while (fd >= 0 && done < total) {
                    int64_t w = sceKernelWrite(fd, g_buffers[cur] + done, total - done > (1u << 20) ? (1u << 20) : total - done);
                    if (w <= 0)
                        break;
                    done += (size_t)w;
                }
                if (fd >= 0)
                    sceKernelClose(fd);
                rs_log("OrbiSkate: overlay: raw display dump %zu of %zu bytes to %s (fd %d), %ux%u pitch %u format 0x%x tmode %d neo %d", done, total, path, fd,
                       g_attr.width, g_attr.height, g_attr.pixelPitch, (unsigned)g_attr.format, (int)g_attr.tmode, (int)sceKernelIsNeoMode());
            } else if (!g_detected && g_attr.tmode != 1 && flips >= 120 && flips % 60 == 0 && tries < 120) { // check it once the picture has detail
                tries++;
                g_detected = detect_tiling(g_buffers[cur]);
            }
            uint64_t t0 = sceKernelGetProcessTime();
            if (g_layout.valid && video_export_active())
                video_export_on_flip(g_buffers[cur]); // the frame as the game drew it, before this flip's overlay drawing
            if (g_layout.valid && (!g_order || g_order_gen != g_layout_gen))
                build_order(); // once, before the menu is first opened (it takes about a second)
            if (g_gpu_active)
                gpu_update(flips);
            else if (!g_gpu_mem_ok) // gpu_overlay on but not hooked (yet): draw nothing, the CPU copy of 1080x720 into video memory tears badly
                draw_ui(g_buffers[cur]);
            draw_layers(g_buffers[cur]); // the plugins' drawing, under the tags and the chat
            draw_tags(g_buffers[cur]); // a few thousand pixels, menu closed only
            const int lift = draw_toast(g_buffers[cur]); // the merge toast at the bottom right, the chat above it
            draw_chat(g_buffers[cur], lift ? lift + sheet_px(4) : 0); // the same, at the bottom right
            draw_page(g_buffers[cur]); // the pause menu's Multiplayer / Mod Options / Mod Manager page, when one is selected
            uint64_t dt = sceKernelGetProcessTime() - t0;
            if (dt > worst_us)
                worst_us = dt;
            total_us += dt;
            if (shown++ < 3 || flips % 600 == 0) {
                rs_log("OrbiSkate: overlay: flip #%u (%.1f fps) current buffer %d pending gpu %d flip %d (drew %u), draw avg %lu us worst %lu us, gpu submits %u injected %u", flips,
                       (double)g_flip_rate, cur, st.numGpuFlipPending, st.numFlipPending, shown, (unsigned long)(total_us / 600), (unsigned long)worst_us, g_submits,
                       g_injected);
                total_us = worst_us = 0;
            }
        }
    }
    return NULL;
}

void hook_overlay(void) {
    if (!hook_got_import("overlay_got", "overlay_probe", "vo_register_buffers_plt", (void *)voreg_hook, (void **)&g_orig_voreg))
        return;
    rs_log("OrbiSkate: overlay: RegisterBuffers hooked (original %p)", (void *)g_orig_voreg);
    hook_overlay_pad();
    gpu_init();
    if (!rs_thread_start(overlay_thread, NULL, 256 * 1024, "orbiskate_overlay"))
        rs_log("OrbiSkate: overlay: cannot start the thread");
    else if (!rs_thread_start(ui_thread, NULL, 512 * 1024, "orbiskate_ui"))
        rs_log("OrbiSkate: overlay: cannot start the UI thread");
}

#else
void hook_overlay(void) {}
int overlay_grab_supported(void) { return 0; }
int overlay_grab_frame(const void *buf, uint8_t *dst, int dw, int dh) { return 0; }
#endif

// Status for the HOME page of the menu (features/debug_ui/menu.cpp).
void rs_debug_ui_fill_status(RsDebugUiStatus *out) {
    memset(out, 0, sizeof(*out));
    out->elapsed_ms = elapsed_ms();
    out->client_tick_hooked = cfg_enabled("client_tick");
    out->menu_hook_installed = cfg_enabled("hook_menu");
    out->exec_hook_installed = cfg_enabled("hook_exec");
    out->client_ptr = (uint64_t)g_client;
}
