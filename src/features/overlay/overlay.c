// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

#if defined(ADDR_VO_REGISTER_BUFFERS_PLT)

#include <gpuaddr.h> // opengnm (MIT), see notes/re/overlay_00_plan.md
#include <orbis/VideoOut.h>

// Stage 1 probe (config overlay_probe). The game registers its display buffers with sceVideoOutRegisterBuffers: the GOT slot behind the
// game's import stub is replaced to read the handle, the addresses and the attribute (format, tiling mode, size). A thread then waits for
// the video-out flip event of that handle (a second event queue: the game's own is not touched). After a flip the displayed buffer is no
// longer written by the GPU, so the thread draws a marker square in it with the CPU and logs what it saw.
#define RS_OVERLAY_MAX_BUFFERS 16

typedef int32_t (*voreg_fn)(int32_t, int32_t, void *const *, int32_t, const OrbisVideoOutBufferAttribute *);
static voreg_fn g_orig_voreg;
static volatile int32_t g_vo_handle = -1;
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
    GpaSurfaceContext ctx;
    uint32_t pitch;
    uint64_t size;
} layout;
static layout g_layout;

static int layout_init(layout *l, int mode, int gpu) {
    GpaTilingParams tp;
    GpaSurfaceInfo si;
    memset(&tp, 0, sizeof(tp));
    memset(l, 0, sizeof(*l));
    tp.tilemode = (GnmTileMode)mode;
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
    return 1;
}

// Byte offset of the pixel in the buffer, or ~0 outside it.
static uint64_t pixel_offset(const layout *l, uint32_t x, uint32_t y) {
    uint64_t off = 0, bits = 0;
    if (sceGpaComputeSurfaceCoord(&off, &bits, &l->ctx, x, y, 0, 0) != GPA_ERR_OK || off + 4 > l->size)
        return ~0ull;
    return off;
}

static const struct {
    int mode;
    const char *name;
} k_modes[] = {{GNM_TM_DISPLAY_LINEAR_ALIGNED, "linear-aligned"}, {GNM_TM_DISPLAY_1D_THIN, "1d-thin"}, {GNM_TM_DISPLAY_2D_THIN, "2d-thin"}};

// Mean absolute difference between horizontal neighbours in a 96x96 block (about 3 on a photo-like picture, 40+ when scrambled).
static int roughness(const uint8_t *buf, const layout *l, uint32_t x0, uint32_t y0) {
    uint64_t sum = 0, n = 0;
    for (uint32_t y = y0; y < y0 + 96; y++)
        for (uint32_t x = x0; x < x0 + 96; x++) {
            uint64_t a = pixel_offset(l, x, y), b = pixel_offset(l, x + 1, y);
            if (a == ~0ull || b == ~0ull)
                return -1;
            const volatile uint8_t *pa = buf + a, *pb = buf + b;
            for (int c = 0; c < 3; c++)
                sum += (uint64_t)(pa[c] > pb[c] ? pa[c] - pb[c] : pb[c] - pa[c]);
            n += 3;
        }
    return (int)(sum * 100 / n); // hundredths
}

// Returns 1 once the layout is chosen: the picture must have detail (a flat picture, black or a loading screen, fits every layout).
static int detect_tiling(const uint8_t *buf) {
    int best = -1, worst = -1;
    layout cand, bestl;
    rs_log("OrbiSkate: overlay: tiling detection on %ux%u pitch %u tmode %d format 0x%x", g_attr.width, g_attr.height, g_attr.pixelPitch,
           g_attr.tmode, (unsigned)g_attr.format);
    for (unsigned i = 0; i < sizeof(k_modes) / sizeof(k_modes[0]); i++)
        for (int gpu = 0; gpu < 2; gpu++) {
            if (!layout_init(&cand, k_modes[i].mode, gpu)) {
                rs_log("OrbiSkate: overlay:   %s gpu %d: surface info failed", k_modes[i].name, gpu);
                continue;
            }
            int a = roughness(buf, &cand, 320, 240), b = roughness(buf, &cand, 960, 600);
            rs_log("OrbiSkate: overlay:   %s gpu %d: pitch %u size %lu roughness %d / %d (hundredths)", k_modes[i].name, gpu, cand.pitch,
                   (unsigned long)cand.size, a, b);
            if (a >= 0 && b >= 0 && a + b > worst)
                worst = a + b;
            if (a >= 0 && b >= 0 && (best < 0 || a + b < best)) {
                best = a + b;
                bestl = cand;
            }
        }
    if (best >= 0 && worst >= 200 && worst > 2 * best) { // the best layout is clearly smoother than the worst
        g_layout = bestl;
        const char *name = "?";
        for (unsigned i = 0; i < sizeof(k_modes) / sizeof(k_modes[0]); i++)
            if (k_modes[i].mode == bestl.mode)
                name = k_modes[i].name;
        rs_log("OrbiSkate: overlay: best %s gpu %d (sum %d, worst %d)", name, bestl.gpu, best, worst);
        return 1;
    }
    rs_log("OrbiSkate: overlay: picture too flat to tell (best %d, worst %d), will retry", best, worst);
    return 0;
}

// Marker: a 64x64 red square at (16,16) drawn through the detected layout (none yet: plain linear).
static void draw_marker(void *buf) {
    uint32_t pitch = g_attr.pixelPitch ? g_attr.pixelPitch : g_attr.width;
    if (!g_layout.valid && g_attr.tmode != 1) // tiled and not known yet: nothing, a wrong layout only scatters dots
        return;
    if (!buf || !g_attr.width || g_attr.height < 96 || !readable((uintptr_t)buf, (size_t)pitch * 96 * 4, NULL, NULL))
        return;
    for (uint32_t y = 16; y < 80; y++)
        for (uint32_t x = 16; x < 80; x++) {
            uint64_t off = g_layout.valid ? pixel_offset(&g_layout, x, y) : (uint64_t)(y * pitch + x) * 4;
            if (off != ~0ull)
                *(volatile uint32_t *)((uint8_t *)buf + off) = 0xffff0000u;
        }
}

static void *overlay_thread(void *arg) {
    (void)arg;
    for (int i = 0; i < 300 && !g_client; i++)
        sceKernelUsleep(200 * 1000);
    sceKernelUsleep(3 * 1000 * 1000);
    for (int i = 0; i < 60 && g_vo_handle < 0; i++)
        sceKernelUsleep(500 * 1000);
    if (g_vo_handle < 0) {
        rs_log("OrbiSkate: overlay: no RegisterBuffers call seen (registered before the hook?), giving up");
        return NULL;
    }
    OrbisKernelEqueue eq;
    int32_t rc = sceKernelCreateEqueue(&eq, "orbiskate_overlay");
    int32_t rc2 = rc == 0 ? sceVideoOutAddFlipEvent(eq, g_vo_handle, NULL) : rc;
    rs_log("OrbiSkate: overlay: equeue 0x%x, AddFlipEvent(handle %d) 0x%x", (unsigned)rc, g_vo_handle, (unsigned)rc2);
    if (rc2 != 0)
        return NULL;
    uint32_t flips = 0, shown = 0, tries = 0;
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
        int cur = st.currentBuffer;
        if (cur >= 0 && cur < g_buffer_count && g_buffers[cur]) {
            if (!g_layout.valid && g_attr.tmode != 1 && flips >= 120 && flips % 120 == 0 && tries < 30) { // until the picture has detail
                tries++;
                detect_tiling(g_buffers[cur]);
            }
            draw_marker(g_buffers[cur]);
            if (shown++ < 3 || flips % 600 == 0)
                rs_log("OrbiSkate: overlay: flip #%u current buffer %d pending gpu %d flip %d (drew %u)", flips, cur, st.numGpuFlipPending,
                       st.numFlipPending, shown);
        }
    }
    return NULL;
}

void hook_overlay(void) {
    if (!cfg_enabled("overlay_probe"))
        return;
    const AddrSite *site = find_site("vo_register_buffers_plt");
    uint64_t stub = checked_site(site, "overlay");
    if (!stub)
        return;
    // The stub is `jmp [rip+rel32]`: its GOT slot holds the library function.
    uintptr_t slot = stub + 6 + (uintptr_t)(int64_t)*(const int32_t *)(stub + 2);
    if (!readable(slot, 8, NULL, NULL) || !*(const uint64_t *)slot) {
        rs_log("OrbiSkate: overlay: GOT slot 0x%lx unreadable or empty", (unsigned long)slot);
        return;
    }
    g_orig_voreg = (voreg_fn)*(const uint64_t *)slot;
    uint64_t hook = (uint64_t)voreg_hook;
    apply_patch("overlay_got", "overlay_probe", slot, site->bytes, site->length, stub, (const uint8_t *)&hook, 8);
    if (*(const uint64_t *)slot != hook)
        return;
    rs_log("OrbiSkate: overlay: RegisterBuffers hooked (GOT 0x%lx, original %p)", (unsigned long)slot, (void *)g_orig_voreg);
    if (!rs_thread_start(overlay_thread, NULL, 128 * 1024, "orbiskate_overlay"))
        rs_log("OrbiSkate: overlay: cannot start the thread");
}

#else
void hook_overlay(void) {}
#endif
