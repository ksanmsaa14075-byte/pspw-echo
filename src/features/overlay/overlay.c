// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

#if defined(ADDR_VO_REGISTER_BUFFERS_PLT)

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

// Marker: a 64x64 red square at (16,16), assuming a linear 32-bit layout. If the buffer is tiled the square comes out as scattered dots.
static void draw_marker(void *buf) {
    uint32_t pitch = g_attr.pixelPitch ? g_attr.pixelPitch : g_attr.width;
    if (!buf || !g_attr.width || g_attr.height < 96 || !readable((uintptr_t)buf, (size_t)pitch * 96 * 4, NULL, NULL))
        return;
    for (uint32_t y = 16; y < 80; y++)
        for (uint32_t x = 16; x < 80; x++)
            ((volatile uint32_t *)buf)[y * pitch + x] = 0xffff0000u;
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
    uint32_t flips = 0, shown = 0;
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
