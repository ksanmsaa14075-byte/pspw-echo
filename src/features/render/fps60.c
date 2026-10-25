// SPDX-License-Identifier: GPL-3.0-or-later
//
// Render scale. The plugin's own 60 fps swap-chain patch was retired on 2026-10-25: 60 fps now comes from Pooka's
// optimized initfs, installed through the AFR plugin. That initfs disables the replay editor, which crashes and locks
// the game at 30 fps (see README). The plugin no longer patches the flip rate or writes the game's 60 fps settings.
//
// Render scale: GameRenderSettings.ResolutionScale, read on every view (sub_79049E0 +0x164). notes/re/render_fps60.md

#include "core/common.h"

static volatile float g_scale_want, g_scale_now; // render scale asked from the menu (0: the game's own) / in place

#if defined(ADDR_GAME_RENDER_SETTINGS_TYPE)
static void scale_tick(void) {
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
}
#else
static void scale_tick(void) {}
#endif

void fps60_tick(void) { scale_tick(); }

void fps60_set_render_scale(float scale) { g_scale_want = scale >= 0.5f && scale <= 1.0f ? scale : 0; }
float fps60_render_scale(void) { return g_scale_now; }
