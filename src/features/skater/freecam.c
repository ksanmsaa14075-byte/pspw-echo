// SPDX-License-Identifier: GPL-3.0-or-later
//
// Freecam, as ReSkate's (Extension/Skater/client_camera_activation.h, client_debug.cpp debug_flight_tick, free_flight.h):
// the local camera controller is switched to its FreeCamera (mode 1), placed at the current view, then the plugin publishes its own pose
// every tick. notes/re/skater_freecam.md
// Controls with the menu closed: left stick moves, right stick looks, R2 / L2 raise / lower, L3 boosts (x4).

#include "core/common.h"
#include "features/skater/freecam.h"
#include "features/multiplayer/spectate.h"

#include <math.h>

#if defined(ADDR_CAMERA_MODE_SWITCH)

#include <orbis/Pad.h>

typedef void (*mode_switch_fn)(uint64_t controller, uint32_t mode);
typedef void (*set_transform_fn)(uint64_t camera, const float *matrix);
typedef void (*get_transform_fn)(uint64_t view_manager, float *out, uint32_t local_id, uint32_t zero);

static volatile int g_want, g_block = 1;
static volatile float g_speed = 15.0f, g_fov, g_game_fov;
static int g_owned, g_checked; // game thread only; g_checked: 1 bytes OK, -1 mismatch (Freecam off for this boot)
static uint64_t g_controller, g_camera;
static float g_matrix[16];
static uint64_t g_last_us;
static char g_status[96] = "off";
static float g_pose[16], g_pose_fov; // a plugin's camera (reskate.camera.set / look), shown instead of the flight
static int g_posed;
static volatile int g_bumpers; // reskate.camera.pad_flight: R1 / L1 raise / lower, the triggers are left alone

static void set_status(const char *msg) {
    if (strcmp(g_status, msg) != 0) {
        snprintf(g_status, sizeof(g_status), "%s", msg);
        rs_log("OrbiSkate: [+%lu ms] freecam: %s", elapsed_ms(), msg);
    }
}

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

// free_flight.h valid_flight_transform: finite, bounded, orthonormal 3x3.
static int valid_matrix(const float *m) {
    for (int row = 0; row < 4; row++)
        for (int col = 0; col < 3; col++)
            if (!isfinite(m[row * 4 + col]) || fabsf(m[row * 4 + col]) > 1000000.0f)
                return 0;
    for (int i = 0; i < 3; i++) {
        float length = 0;
        for (int j = 0; j < 3; j++)
            length += m[i * 4 + j] * m[i * 4 + j];
        if (fabsf(length - 1.0f) > 0.05f)
            return 0;
        for (int k = i + 1; k < 3; k++) {
            float dot = 0;
            for (int j = 0; j < 3; j++)
                dot += m[i * 4 + j] * m[k * 4 + j];
            if (fabsf(dot) > 0.05f)
                return 0;
        }
    }
    return 1;
}

static int code_matches(uint64_t offset, const uint8_t *bytes, size_t n) {
    uintptr_t at = g_base + offset;
    return readable(at, n, NULL, NULL) && memcmp((const void *)at, bytes, n) == 0;
}

static int slot_is(uint64_t vtable, uint32_t slot, uint64_t fn) {
    uint64_t v = 0;
    return read_u64(g_base + vtable + slot, &v) && v == g_base + fn;
}

// Once: every function called and every vtable slot it is reached through (CLAUDE.md: check the bytes, else leave the feature off).
static int check_code(void) {
    if (!g_checked) {
        int ok = code_matches(ADDR_CAMERA_MODE_SWITCH, ADDR_CAMERA_MODE_SWITCH_BYTES, sizeof(ADDR_CAMERA_MODE_SWITCH_BYTES)) &&
                 code_matches(ADDR_FREE_CAMERA_SET_TRANSFORM, ADDR_FREE_CAMERA_SET_TRANSFORM_BYTES,
                              sizeof(ADDR_FREE_CAMERA_SET_TRANSFORM_BYTES)) &&
                 code_matches(ADDR_VIEW_GET_TRANSFORM, ADDR_VIEW_GET_TRANSFORM_BYTES, sizeof(ADDR_VIEW_GET_TRANSFORM_BYTES)) &&
                 slot_is(ADDR_CAMERA_CONTROLLER_VTABLE, ADDR_CAMERA_MODE_SWITCH_SLOT, ADDR_CAMERA_MODE_SWITCH) &&
                 slot_is(ADDR_FREE_CAMERA_VTABLE, ADDR_FREE_CAMERA_SET_TRANSFORM_SLOT, ADDR_FREE_CAMERA_SET_TRANSFORM) &&
                 slot_is(ADDR_VIEW_MANAGER_VTABLE, ADDR_VIEW_GET_TRANSFORM_SLOT, ADDR_VIEW_GET_TRANSFORM);
        g_checked = ok ? 1 : -1;
        rs_log("OrbiSkate: freecam: code and vtable bytes %s", ok ? "OK" : "MISMATCH, Freecam disabled");
    }
    return g_checked == 1;
}

// client -> context -> local player manager -> camera controller -> FreeCamera, each object checked by its vtable.
static int resolve(uint64_t client, uint64_t *controller, uint64_t *camera) {
    uint64_t context = 0, manager = 0, ctrl = 0, cam = 0, vt = 0;
    if (!read_u64(client + ADDR_CLIENT_CONTEXT, &context) || !readable(g_base + ADDR_MP_PLAYER_MANAGER_OFFSET, 4, NULL, NULL))
        return 0;
    uint32_t offset = *(const volatile uint32_t *)(g_base + ADDR_MP_PLAYER_MANAGER_OFFSET);
    if (offset > 0x1000000 || !read_u64(context + offset, &manager) ||
        !read_u64(manager + ADDR_PLAYER_MANAGER_CAMERA_CONTROLLER, &ctrl) || !read_u64(ctrl, &vt) ||
        vt != g_base + ADDR_CAMERA_CONTROLLER_VTABLE || !readable(ctrl, ADDR_CAMERA_CONTROLLER_LOCAL_ID + 4, NULL, NULL) ||
        !read_u64(ctrl + ADDR_CAMERA_CONTROLLER_FREE_CAMERA, &cam) || !read_u64(cam, &vt) || vt != g_base + ADDR_FREE_CAMERA_VTABLE ||
        !readable(cam, ADDR_CAMERA_FOV + 4, NULL, NULL))
        return 0;
    *controller = ctrl, *camera = cam;
    return 1;
}

static uint32_t mode_of(uint64_t ctrl) { return *(const volatile uint32_t *)(ctrl + ADDR_CAMERA_CONTROLLER_MODE); }

static void write_fov(float fov) { *(volatile float *)(g_camera + ADDR_CAMERA_FOV) = fov; }

// The pose the game shows now (what the mode switch itself places a new FreeCamera at).
static int current_view(uint64_t ctrl, float *out) {
    uint64_t vm = 0, vt = 0;
    if (!read_u64(g_base + ADDR_VIEW_MANAGER, &vm) || !read_u64(vm, &vt) || vt != g_base + ADDR_VIEW_MANAGER_VTABLE)
        return 0;
    for (int i = 0; i < 16; i++)
        out[i] = NAN; // left as is when no view matches
    ((get_transform_fn)(g_base + ADDR_VIEW_GET_TRANSFORM))(vm, out,
                                                           *(const volatile uint32_t *)(ctrl + ADDR_CAMERA_CONTROLLER_LOCAL_ID), 0);
    return valid_matrix(out);
}

static void take(uint64_t ctrl, uint64_t cam) {
    float pose[16];
    uint32_t mode = mode_of(ctrl);
    if (mode != 0) {
        char msg[96];
        snprintf(msg, sizeof(msg), "camera mode %u, not the player camera: waiting", mode);
        set_status(msg);
        return;
    }
    if (!current_view(ctrl, pose)) {
        set_status("current view pose unavailable: waiting");
        return;
    }
    ((mode_switch_fn)(g_base + ADDR_CAMERA_MODE_SWITCH))(ctrl, 1);
    if (mode_of(ctrl) != 1) {
        g_want = 0;
        set_status("the game refused the free camera mode");
        return;
    }
    g_controller = ctrl, g_camera = cam, g_owned = 1;
    float fov = *(const volatile float *)(cam + ADDR_CAMERA_FOV);
    g_game_fov = isfinite(fov) && fov > 1.0f && fov < 175.0f ? fov : 0.0f;
    memcpy(g_matrix, pose, sizeof(g_matrix));
    ((set_transform_fn)(g_base + ADDR_FREE_CAMERA_SET_TRANSFORM))(cam, g_matrix);
    g_last_us = sceKernelGetProcessTime();
    rs_log("OrbiSkate: freecam: took camera 0x%lx at (%.2f, %.2f, %.2f), forward (%.2f, %.2f, %.2f), FOV %.1f", (unsigned long)cam,
           (double)pose[12], (double)pose[13], (double)pose[14], (double)-pose[8], (double)-pose[9], (double)-pose[10], (double)fov);
    set_status("on");
}

static void give_back(int restore_mode) {
    if (restore_mode) {
        if (g_game_fov > 0)
            write_fov(g_game_fov);
        if (mode_of(g_controller) == 1)
            ((mode_switch_fn)(g_base + ADDR_CAMERA_MODE_SWITCH))(g_controller, 0);
    }
    g_owned = 0, g_controller = g_camera = 0;
    overlay_pad_capture(0);
    if (spectate_slot() >= 0)
        spectate_request(-1); // the camera is gone: so is the spectating
}

static float axis(int v) { // -1000..1000 -> -1..1, ReSkate's deadzone (7849 / 32767)
    const float dead = 240.0f, f = (float)v;
    if (fabsf(f) <= dead)
        return 0.0f;
    return clampf((fabsf(f) - dead) / (1000.0f - dead), 0.0f, 1.0f) * (f < 0 ? -1.0f : 1.0f);
}

static float trigger(int v) { return v > 30 ? (float)(v - 30) / 225.0f : 0.0f; }

// free_flight.h step_free_flight, with the right stick as the look input (rad/s instead of mouse pixels).
static void fly(float seconds) {
    OverlayPadFlight pad;
    overlay_pad_flight(&pad);
    float right = axis(pad.lx), forward = -axis(pad.ly), up = trigger(pad.r2) - trigger(pad.l2);
    if (g_bumpers)
        up = (float)!!(pad.buttons & ORBIS_PAD_BUTTON_R1) - (float)!!(pad.buttons & ORBIS_PAD_BUTTON_L1);
    float look_x = axis(pad.rx), look_y = axis(pad.ry); // stick down = look down (PC: -XInput ry)
    float *m = g_matrix, saved[16];
    memcpy(saved, m, sizeof(saved));
    if (look_x != 0 || look_y != 0) { // native basis: right / up / backward
        float yaw = atan2f(m[8], m[10]), pitch = asinf(clampf(m[9], -1.0f, 1.0f));
        yaw -= look_x * 2.5f * seconds;
        pitch = clampf(pitch + look_y * 2.0f * seconds, -1.55f, 1.55f);
        float sy = sinf(yaw), cy = cosf(yaw), sp = sinf(pitch), cp = cosf(pitch);
        m[0] = cy, m[1] = 0, m[2] = -sy;
        m[4] = -sy * sp, m[5] = cp, m[6] = -cy * sp;
        m[8] = sy * cp, m[9] = sp, m[10] = cy * cp;
    }
    float v[3], length = 0;
    for (int i = 0; i < 3; i++) {
        v[i] = m[i] * right - m[8 + i] * forward + (i == 1 ? up : 0.0f);
        length += v[i] * v[i];
    }
    float scale = clampf(g_speed, 0.6f, 1500.0f) * ((pad.buttons & ORBIS_PAD_BUTTON_L3) ? 4.0f : 1.0f) /
                  (length > 1.0f ? sqrtf(length) : 1.0f);
    for (int i = 0; i < 3; i++)
        m[12 + i] += v[i] * scale * seconds;
    if (!valid_matrix(m))
        memcpy(m, saved, sizeof(saved));
}

void freecam_tick(uint64_t client) {
    if (!g_owned && !g_want)
        return;
    if (!g_world_ready) { // a level change frees the old camera: forget it without touching it
        if (g_owned)
            give_back(0);
        g_want = 0;
        set_status("off (left the level)");
        return;
    }
    if (!cfg_enabled("freecam") || !check_code()) {
        if (g_owned)
            give_back(1);
        g_want = 0;
        set_status(g_checked == -1 ? "code bytes mismatch: unavailable" : "disabled (config freecam=0)");
        return;
    }
    uint64_t ctrl = 0, cam = 0;
    int found = resolve(client, &ctrl, &cam);
    if (g_owned && (!found || ctrl != g_controller || cam != g_camera || mode_of(ctrl) != 1)) {
        give_back(0);
        g_want = 0;
        set_status("the game took the camera back: off");
        return;
    }
    if (!g_owned) {
        if (!found)
            set_status("no local camera controller: waiting");
        else
            take(ctrl, cam);
        return;
    }
    if (!g_want) {
        give_back(1);
        set_status("off");
        return;
    }
    uint64_t now = sceKernelGetProcessTime();
    float seconds = clampf((float)(now - g_last_us) / 1000000.0f, 0.0f, 0.05f);
    g_last_us = now;
    int menu = overlay_menu_open();
    overlay_pad_capture(!menu && g_block && !g_posed); // a plugin's camera leaves the pad to the skater
    float follow_fov = 0;
    if (spectate_slot() >= 0) { // spectating a session player: the follow camera, not the pad
        if (!spectate_frame(g_matrix, &follow_fov)) {
            give_back(1);
            g_want = 0;
            set_status("off (the spectated player left)");
            return;
        }
    } else if (g_posed) {
        memcpy(g_matrix, g_pose, sizeof(g_matrix));
        follow_fov = g_pose_fov > 0 ? g_pose_fov : g_game_fov;
    } else if (!menu)
        fly(seconds);
    static uint64_t s_diag_us;
    if (now - s_diag_us > 2000000u) { // ponytail: diagnostic while Freecam is not confirmed on console, drop once it is
        OverlayPadFlight pad;
        overlay_pad_flight(&pad);
        s_diag_us = now;
        rs_log("OrbiSkate: freecam: at (%.2f, %.2f, %.2f) mode %u menu %d pad lx %d ly %d rx %d ry %d l2 %d r2 %d", (double)g_matrix[12],
               (double)g_matrix[13], (double)g_matrix[14], mode_of(g_controller), menu, pad.lx, pad.ly, pad.rx, pad.ry, pad.l2, pad.r2);
    }
    // Every tick, as ReSkate: the camera's own input helpers must not drift the pose, and it may refresh its FOV.
    ((set_transform_fn)(g_base + ADDR_FREE_CAMERA_SET_TRANSFORM))(g_camera, g_matrix);
    if (follow_fov > 0)
        write_fov(follow_fov);
    else if (g_fov > 0)
        write_fov(g_fov);
    else if (g_game_fov > 0)
        write_fov(g_game_fov);
}

// The view the game shows now, for the noclip's look-relative flight (game thread: it calls the view manager).
int rs_view_pose(uint64_t client, float *out) {
    uint64_t ctrl = 0, cam = 0;
    return check_code() && resolve(client, &ctrl, &cam) && current_view(ctrl, out);
}

#if defined(ADDR_VIEW_GET_FOV)
// The FOV the game renders the local view with, computed as rs_view_get_fov does (read only, game thread); 0 if unknown.
// notes/re/multiplayer_nametags.md
float rs_view_fov(uint64_t client) {
    static int fov_checked; // 1 bytes OK, -1 mismatch
    static int logged;
    uint64_t ctrl = 0, cam = 0, vm = 0, vt = 0, begin = 0, end = 0;
    if (!fov_checked) {
        int ok = code_matches(ADDR_VIEW_GET_FOV, ADDR_VIEW_GET_FOV_BYTES, sizeof(ADDR_VIEW_GET_FOV_BYTES)) &&
                 slot_is(ADDR_VIEW_VTABLE, ADDR_VIEW_GET_FOV_SLOT, ADDR_VIEW_GET_FOV);
        fov_checked = ok ? 1 : -1;
        rs_log("OrbiSkate: nametags: view FOV getter bytes %s", ok ? "OK" : "MISMATCH, FOV unknown");
    }
    if (fov_checked != 1 || !check_code() || !resolve(client, &ctrl, &cam) || !read_u64(g_base + ADDR_VIEW_MANAGER, &vm) ||
        !read_u64(vm, &vt) || vt != g_base + ADDR_VIEW_MANAGER_VTABLE || !read_u64(vm + ADDR_VIEWS_BEGIN, &begin) ||
        !read_u64(vm + ADDR_VIEWS_END, &end) || end <= begin || (end - begin) % 8 || end - begin > 32 * 8 ||
        !readable(begin, end - begin, NULL, NULL))
        return 0.0f;
    uint32_t id = *(const volatile uint32_t *)(ctrl + ADDR_CAMERA_CONTROLLER_LOCAL_ID);
    for (uint64_t at = begin; at < end; at += 8) {
        uint64_t view = *(const volatile uint64_t *)at, settings = 0, c = 0;
        if (!read_u64(view, &vt) || vt != g_base + ADDR_VIEW_VTABLE || !readable(view, ADDR_VIEW_SETTINGS + 8, NULL, NULL) ||
            *(const volatile uint32_t *)(view + ADDR_VIEW_LOCAL_ID) != id || *(const volatile uint32_t *)(view + ADDR_VIEW_KIND) != 0)
            continue;
        float fov = 0.0f, factor = *(const volatile float *)(view + ADDR_VIEW_FOV_FACTOR);
        c = *(const volatile uint64_t *)(view + ADDR_VIEW_CAMERA);
        if (c && readable(c, ADDR_CAMERA_FOV + 4, NULL, NULL))
            fov = *(const volatile float *)(c + ADDR_CAMERA_FOV);
        if (!(fov > 1e-6f) && read_u64(view + ADDR_VIEW_SETTINGS, &settings) && readable(settings, ADDR_VIEW_SETTINGS_FOV + 4, NULL, NULL))
            fov = *(const volatile float *)(settings + ADDR_VIEW_SETTINGS_FOV);
        fov *= factor;
        if (!logged++)
            rs_log("OrbiSkate: [+%lu ms] nametags: view %p camera %p fov %.1f (factor %.2f)", elapsed_ms(), (void *)view, (void *)c,
                   (double)fov, (double)factor);
        return isfinite(fov) && fov > 1.0f && fov < 175.0f ? fov : 0.0f;
    }
    return 0.0f;
}
#else
float rs_view_fov(uint64_t client) { (void)client; return 0.0f; }
#endif

int rs_freecam_position(float out[3]) {
    if (!g_owned)
        return 0;
    out[0] = g_matrix[12], out[1] = g_matrix[13], out[2] = g_matrix[14];
    return out[0] == out[0] && out[1] == out[1] && out[2] == out[2];
}
void rs_freecam_request(int on) { g_want = on ? 1 : 0; }
int rs_freecam_pose(const float *m, float fov) {
    if (m && !valid_matrix(m))
        return 0;
    if (m)
        memcpy(g_pose, m, sizeof(g_pose));
    g_pose_fov = fov, g_posed = m != NULL;
    return 1;
}
int rs_freecam_posed(void) { return g_posed; }
void rs_freecam_set_bumpers(int on) { g_bumpers = on != 0; }
int rs_freecam_requested(void) { return g_want; }
int rs_freecam_active(void) { return g_owned; }
void rs_freecam_set_block_input(int on) { g_block = on ? 1 : 0; }
int rs_freecam_block_input(void) { return g_block; }
void rs_freecam_set_speed(float speed) { g_speed = clampf(speed, 0.6f, 1500.0f); }
float rs_freecam_speed(void) { return g_speed; }
void rs_freecam_set_fov(float fov) { g_fov = fov == 0.0f ? 0.0f : clampf(fov, 40.0f, 120.0f); }
float rs_freecam_fov(void) { return g_fov; }
float rs_freecam_game_fov(void) { return g_game_fov; }
const char *rs_freecam_status(void) { return g_status; }

#else // no 1.25 / 1.30 addresses

void freecam_tick(uint64_t client) {}
int rs_view_pose(uint64_t client, float *out) { return 0; }
float rs_view_fov(uint64_t client) { return 0.0f; }
int rs_freecam_position(float out[3]) { (void)out; return 0; }
void rs_freecam_request(int on) {}
int rs_freecam_pose(const float *m, float fov) { (void)m, (void)fov; return 0; }
int rs_freecam_posed(void) { return 0; }
void rs_freecam_set_bumpers(int on) { (void)on; }
int rs_freecam_requested(void) { return 0; }
int rs_freecam_active(void) { return 0; }
void rs_freecam_set_block_input(int on) {}
int rs_freecam_block_input(void) { return 0; }
void rs_freecam_set_speed(float speed) {}
float rs_freecam_speed(void) { return 15.0f; }
void rs_freecam_set_fov(float fov) {}
float rs_freecam_fov(void) { return 0.0f; }
float rs_freecam_game_fov(void) { return 0.0f; }
const char *rs_freecam_status(void) { return "no addresses for this game version"; }

#endif
