// SPDX-License-Identifier: GPL-3.0-or-later
//
// 60 fps (cfg fps60, off by default). The game's display settings ask for PresentInterval 2, which its
// SwapChain::set_vsync turns into sceVideoOutSetFlipRate(handle, 1): 30 Hz. fps60=1 nops the interval -> rate mapping
// there (the rate stays 0, 60 Hz, whenever the game sets it again) and sets the live swap chain's rate now.
// Off puts both back. notes/re/render_fps60.md

#include "core/common.h"
#include <orbis/VideoOut.h>

static int g_applied; // the state the game runs with: 1 = 60 Hz
static int g_refused;

#if defined(ADDR_RENDER_DEVICE)
// The live swap chain, recognised by its vtable. 0 while the render device is not built.
static uint64_t swapchain(void) {
    uint64_t dev = 0, sc = 0, vt = 0;
    if (!read_u64(g_base + ADDR_RENDER_DEVICE, &dev) || !dev || !read_u64(dev + ADDR_RENDER_DEVICE_SWAPCHAIN, &sc) || !sc ||
        !read_u64(sc, &vt) || vt != g_base + ADDR_SWAPCHAIN_VTABLE || !readable(sc + ADDR_SWAPCHAIN_VO_HANDLE, 4, NULL, NULL))
        return 0;
    return sc;
}

static volatile float g_scale_want, g_scale_now; // render scale asked from the menu (0: the game's own) / in place

// fps60_tear: the swap chain's immediate-flip byte (+0xa9, set_vsync's second argument, which the game passes as 0),
// read by the flip (IDA 0x47fd20): 1 = flip mode 2 (next hsync) instead of 1 (vblank). A frame later than 16.7 ms is then
// shown at once, with a tear line, instead of waiting for the next vblank, which pins the rate at exactly 30 when every
// frame takes 17-33 ms (console log 2026-10-23: 30.0 flips a second, with and without the 60 Hz simulation).
// Render scale: GameRenderSettings.ResolutionScale, read on every view (sub_79049E0 +0x164). notes/re/render_fps60.md
static void extras_tick(void) {
    static int tearing;
    uint64_t sc = swapchain();
    int tear = g_applied && cfg_enabled("fps60_tear");
    if (sc) {
        volatile uint8_t *imm = (volatile uint8_t *)(sc + ADDR_SWAPCHAIN_IMMEDIATE);
        if (tear && *imm != 1) {
            *imm = 1;
            if (!tearing)
                rs_log("OrbiSkate: [+%lu ms] fps60 tearing on: swap chain 0x%lx immediate flip", elapsed_ms(), (unsigned long)sc);
            tearing = 1;
        } else if (!tear && tearing) {
            *imm = 0, tearing = 0;
            rs_log("OrbiSkate: [+%lu ms] fps60 tearing off", elapsed_ms());
        }
    }
#if defined(ADDR_GAME_RENDER_SETTINGS_TYPE)
    static int state; // 0 unchecked, 1 ready, -1 off
    static uint32_t off;
    static uint64_t cache;
    static float found;
    static int holding;
    if (!state) {
        uint64_t record = checked_function("setting_resolution_scale");
        off = record ? stall_u32(record + 8) : 0;
        state = off && off + 4 <= 0x200 ? 1 : -1;
    }
    uint64_t o = state > 0 ? settings_object(g_base + ADDR_GAME_RENDER_SETTINGS_TYPE, &cache) : 0;
    if (!o || !readable(o, 0x200, NULL, NULL))
        return;
    volatile float *scale = (volatile float *)(o + off);
    float want = g_scale_want;
    if (want > 0) {
        if (!holding) {
            found = *scale, holding = 1;
            rs_log("OrbiSkate: [+%lu ms] render scale: %.2f found, %.2f set", elapsed_ms(), (double)found, (double)want);
        }
        if (*scale != want)
            *scale = want;
    } else if (holding) {
        *scale = found, holding = 0;
        rs_log("OrbiSkate: [+%lu ms] render scale: %.2f back", elapsed_ms(), (double)found);
    }
    g_scale_now = *scale;
#endif
}

void fps60_tick(void) {
    extras_tick();
    static const uint8_t cmov[3] = {0x0f, 0x42, 0xf1}, nop[3] = {0x90, 0x90, 0x90};
    int want = cfg_enabled("fps60") != 0;
    if (want == g_applied || g_refused)
        return;
    uint64_t sc = swapchain();
    if (!sc)
        return; // not built yet (or vtable differs): try again next tick
    uint64_t fn = checked_function("swapchain_set_vsync");
    if (!fn) {
        g_refused = 1;
        return;
    }
    uintptr_t at = fn + ADDR_SWAPCHAIN_RATE_CMOV;
    apply_patch("fps60", NULL, at, want ? cmov : nop, 3, at, want ? nop : cmov, 3);
    if (memcmp((const void *)at, want ? nop : cmov, 3) != 0) {
        rs_log("OrbiSkate: fps60: patch not in place, feature off");
        g_refused = 1;
        return;
    }
    // Same mapping as set_vsync: the stored interval-1 n gives rate n for 1..3, else 0.
    uint8_t n = *(const volatile uint8_t *)(sc + ADDR_SWAPCHAIN_INTERVAL);
    int32_t rate = want ? 0 : ((uint8_t)(n - 1) < 3 ? n : 0);
    int32_t handle = *(const volatile int32_t *)(sc + ADDR_SWAPCHAIN_VO_HANDLE);
    int32_t rc = sceVideoOutSetFlipRate(handle, rate);
    rs_log("OrbiSkate: [+%lu ms] fps60 %s: swap chain 0x%lx handle %d stored interval-1 %u, sceVideoOutSetFlipRate(%d) = 0x%x",
           elapsed_ms(), want ? "on" : "off", (unsigned long)sc, handle, (unsigned)n, rate, rc);
    g_applied = want;
}
#else
static volatile float g_scale_want, g_scale_now;
void fps60_tick(void) {}
#endif

void fps60_set_render_scale(float scale) { g_scale_want = scale >= 0.5f && scale <= 1.0f ? scale : 0; }
float fps60_render_scale(void) { return g_scale_now; }

int fps60_state(void) { return g_refused ? -1 : g_applied; }
