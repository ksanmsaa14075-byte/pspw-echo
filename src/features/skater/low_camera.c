// SPDX-License-Identifier: GPL-3.0-or-later
// "Low camera" (config low_camera): ReSkate's low camera (Trainer camera tab, "SunJay's Low Cam") moves the game's own camera
// values, which live in the data-driven camera graph and are not found statically on PS4. So the plugin frames the skater
// itself: the FreeCamera (the one first person drives, notes/re/skater_freecam.md) low behind the board, heading after the
// direction of travel. Whenever first person, the Freecam or spectate want the camera, it is given back to the game first.
// notes/re/skater_low_camera.md

#include "core/common.h"
#include "features/multiplayer/pose_sync.h"
#include "features/multiplayer/spectate.h"
#include "features/overlay/overlay.h"
#include "features/skater/first_person.h"
#include "features/skater/freecam.h"
#include "features/skater/low_camera.h"

#include <math.h>

#if defined(ADDR_FREE_CAMERA_VTABLE) && defined(ADDR_CAMERA_CONTROLLER_VTABLE) && defined(ADDR_MP_PLAYER_MANAGER_OFFSET)
typedef void (*set_mode_fn)(uint64_t controller, uint32_t mode);
typedef void (*set_transform_fn)(uint64_t camera, const float *matrix);

static uint64_t g_ctrl, g_cam; // owned while g_owned
static int g_owned;
static float g_hx, g_hz = 1, g_last[3];
static uint64_t g_last_us;

static uint64_t rd64(uint64_t a) {
    uint64_t v = 0;
    return read_u64(a, &v) ? v : 0;
}
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static uint32_t mode_of(uint64_t ctrl) { return *(const volatile uint32_t *)(ctrl + ADDR_CAMERA_CONTROLLER_MODE); }

// Same resolution as first person: [player manager + 0x710] and its FreeCamera, type-checked. 0 if unavailable.
static uint64_t controller(uint64_t client, uint64_t *camera) {
    uint64_t ctx = rd64(client + 8), mgr = 0, ctrl = 0, cam = 0;
    if (ctx && readable(g_base + ADDR_MP_PLAYER_MANAGER_OFFSET, 4, NULL, NULL))
        mgr = rd64(ctx + *(const volatile uint32_t *)(g_base + ADDR_MP_PLAYER_MANAGER_OFFSET));
    if (mgr)
        ctrl = rd64(mgr + ADDR_PLAYER_MANAGER_CAMERA_CONTROLLER);
    if (!ctrl || rd64(ctrl) != g_base + ADDR_CAMERA_CONTROLLER_VTABLE || !readable(ctrl, 0x120, NULL, NULL))
        return 0;
    cam = *(const volatile uint64_t *)(ctrl + ADDR_CAMERA_CONTROLLER_FREE_CAMERA);
    if (!cam || rd64(cam) != g_base + ADDR_FREE_CAMERA_VTABLE || !readable(cam, 0x200, NULL, NULL))
        return 0;
    *camera = cam;
    return ctrl;
}

static int functions(set_mode_fn *mode, set_transform_fn *transform) {
    static int state; // 0 unchecked, 1 ok, -1 refused
    static uint64_t m, t;
    if (!state) {
        m = checked_function("camera_mode_switch"), t = checked_function("free_camera_set_transform");
        state = m && t && rd64(g_base + ADDR_CAMERA_CONTROLLER_VTABLE + ADDR_CAMERA_MODE_SWITCH_SLOT) == m &&
                        rd64(g_base + ADDR_FREE_CAMERA_VTABLE + ADDR_FREE_CAMERA_SET_TRANSFORM_SLOT) == t
                    ? 1
                    : -1;
        rs_log("OrbiSkate: low camera: game camera functions %s", state > 0 ? "ok" : "REFUSED, low camera off");
    }
    *mode = (set_mode_fn)m, *transform = (set_transform_fn)t;
    return state > 0;
}

// Low behind the board: tunable from menu.ini (lc_height, lc_distance, lc_pitch) without a rebuild.
static float g_pitch_add; // degrees from the right stick, on top of lc_pitch

static void frame(const float *root, float seconds, float *m) {
    const float *pos = root + 12;
    float vx = (pos[0] - g_last[0]) / seconds, vz = (pos[2] - g_last[2]) / seconds, speed = sqrtf(vx * vx + vz * vz);
    // The right stick orbits (x) and tilts (y) the camera, as the game's own camera: while it is held the heading stays where the player put it.
    OverlayPadFlight pad;
    overlay_pad_flight(&pad);
    float sx = overlay_menu_open() ? 0.0f : pad.rx / 1000.0f, sy = overlay_menu_open() ? 0.0f : pad.ry / 1000.0f;
    sx = fabsf(sx) < 0.15f ? 0.0f : sx, sy = fabsf(sy) < 0.15f ? 0.0f : sy;
    if (sx != 0.0f) {
        float a = sx * 2.2f * seconds, hx = g_hx + g_hz * a, hz = g_hz - g_hx * a, length = sqrtf(hx * hx + hz * hz);
        if (length > .01f)
            g_hx = hx / length, g_hz = hz / length;
    }
    if (sy != 0.0f)
        g_pitch_add = clampf(g_pitch_add - sy * 50.0f * seconds, -30.0f, 40.0f);
    if (sx == 0.0f && speed > 1.0f && speed < 60.0f) { // the heading follows the travel a little behind, like spectate
        float turn = 1.0f - expf(-seconds / 0.25f), hx = g_hx + (vx / speed - g_hx) * turn, hz = g_hz + (vz / speed - g_hz) * turn;
        float length = sqrtf(hx * hx + hz * hz);
        if (length > .01f)
            g_hx = hx / length, g_hz = hz / length;
    }
    memcpy(g_last, pos, sizeof(g_last));
    float height = clampf(cfg_value("lc_height", 0.15f), 0.05f, 3.0f), distance = clampf(cfg_value("lc_distance", 2.0f), 0.8f, 8.0f);
    float pitch = clampf(clampf(cfg_value("lc_pitch", 8.0f), -45.0f, 45.0f) + g_pitch_add, -60.0f, 60.0f) / 57.2958f; // degrees, positive looks up: the camera sits on the ground
    float cp = cosf(pitch), sp = sinf(pitch);
    float back[3] = {-g_hx * cp, -sp, -g_hz * cp}, right[3] = {back[2], 0, -back[0]};
    float flat = sqrtf(right[0] * right[0] + right[2] * right[2]);
    if (flat > .001f)
        right[0] /= flat, right[2] /= flat;
    else
        right[0] = 1, right[2] = 0;
    float up[3] = {back[1] * right[2] - back[2] * right[1], back[2] * right[0] - back[0] * right[2], back[0] * right[1] - back[1] * right[0]};
    // ponytail: no wall collision and no vertical smoothing; the game camera's own avoidance would need its graph values
    const float out[16] = {right[0], right[1], right[2], 0, up[0], up[1], up[2], 0, back[0], back[1], back[2], 0,
                           pos[0] - g_hx * distance, pos[1] + height, pos[2] - g_hz * distance, 1};
    memcpy(m, out, sizeof(out));
}

static void give_back(set_mode_fn set_mode) {
    if (mode_of(g_ctrl) == 1)
        set_mode(g_ctrl, 0);
    g_owned = 0;
    rs_log("OrbiSkate: [+%lu ms] low camera: game camera restored", elapsed_ms());
}

void low_camera_tick(uint64_t client) {
    float root[16];
    int want = cfg_enabled("low_camera") && g_world_ready && !rs_first_person() && !rs_freecam_requested() && !rs_freecam_active() &&
               spectate_slot() < 0 && pose_sync_local_root(root);
    if (!want && !g_owned)
        return;
    set_mode_fn set_mode;
    set_transform_fn set_transform;
    if (!functions(&set_mode, &set_transform))
        return;
    uint64_t cam = 0, ctrl = g_world_ready ? controller(client, &cam) : 0;
    if (g_owned && (ctrl != g_ctrl || cam != g_cam || mode_of(ctrl) != 1)) {
        g_owned = 0; // a new world, or another camera mode (cutscene, replay) took the view: touch nothing
        rs_log("OrbiSkate: [+%lu ms] low camera: the game took the camera", elapsed_ms());
        return;
    }
    if (!want) {
        give_back(set_mode);
        return;
    }
    if (!ctrl)
        return;
    uint64_t now = sceKernelGetProcessTime();
    if (!g_owned) {
        if (mode_of(ctrl) != 0)
            return; // only the player camera is replaced
        float hx = root[8], hz = root[10], length = sqrtf(hx * hx + hz * hz); // start behind the way the skater faces
        g_hx = length > .01f ? hx / length : 0, g_hz = length > .01f ? hz / length : 1;
        memcpy(g_last, root + 12, sizeof(g_last));
        set_mode(ctrl, 1);
        if (mode_of(ctrl) != 1) {
            static int logged;
            if (!logged++)
                rs_log("OrbiSkate: low camera: the game refused the free camera mode");
            return;
        }
        g_ctrl = ctrl, g_cam = cam, g_owned = 1, g_last_us = now, g_pitch_add = 0.0f;
        rs_log("OrbiSkate: [+%lu ms] low camera: took camera %p at %.1f %.1f %.1f", elapsed_ms(), (void *)cam, (double)root[12],
               (double)root[13], (double)root[14]);
    }
    float m[16];
    frame(root, clampf((float)(now - g_last_us) / 1e6f, 0.0005f, 0.1f), m);
    g_last_us = now;
    for (int i = 0; i < 16; i++)
        if (!isfinite(m[i]))
            return;
    set_transform(cam, m);
}
#else
void low_camera_tick(uint64_t client) { (void)client; }
#endif
