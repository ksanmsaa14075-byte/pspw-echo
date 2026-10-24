// SPDX-License-Identifier: GPL-3.0-or-later

// Spectate camera, ReSkate Extension/Multiplayer/Hud/follow_camera.cpp: while the player skates, the game camera's distance behind
// the local skater, height, pitch and FOV are measured and averaged; a spectated peer is framed the same way, behind their direction
// of travel. The camera itself is the Freecam's (freecam.c drives it with spectate_frame instead of the pad).

#include "core/common.h"
#include "features/multiplayer/spectate.h"
#include "features/skater/first_person.h"
#include "features/skater/freecam.h"

#include <math.h>

typedef struct {
    float distance, height, pitch, fov; // horizontal behind the skater, camera above the root, radians (negative looks down), degrees
} profile;
static profile g_profile = {3.4f, 1.5f, -0.15f, 60.0f}; // a typical skating frame until the first measurements
static float g_prev[16], g_cur[16];
static int g_have_prev, g_have_cur;
static unsigned g_samples;
static uint64_t g_observed_us;

static volatile int g_want = -1; // slot asked by the menu, -1 none
static int g_slot = -1;          // slot followed, game thread
static uint64_t g_at_us;
static float g_hx, g_hz = 1, g_last[3];

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

void spectate_observe(uint64_t client) {
    float root[16], view[16];
    memcpy(g_prev, g_cur, sizeof(g_prev));
    g_have_prev = g_have_cur;
    g_have_cur = pose_sync_local_root(root);
    if (g_have_cur)
        memcpy(g_cur, root, sizeof(g_cur));
    // The view read now is the camera the game placed after the previous tick: measured against the previous root. Freecam,
    // first person and spectate use other cameras and say nothing about the game's.
    if (!g_have_prev || rs_freecam_active() || rs_first_person() || !rs_view_pose(client, view))
        return;
    float fov = rs_view_fov(client);
    float dx = view[12] - g_prev[12], dy = view[13] - g_prev[13], dz = view[14] - g_prev[14], distance = sqrtf(dx * dx + dz * dz);
    // Cutscenes, menus and teleports frame something else.
    if (!isfinite(distance) || distance < 0.5f || distance > 15.0f || dy < -2.0f || dy > 8.0f || !(fov > 10.0f && fov < 150.0f))
        return;
    float pitch = asinf(clampf(-view[9], -1.0f, 1.0f)); // forward is minus the back row
    uint64_t now = sceKernelGetProcessTime();
    float dt = g_samples ? clampf((float)(now - g_observed_us) / 1e6f, 0.0f, 0.1f) : 1.0f;
    g_observed_us = now;
    // A slow average: the game's camera swings about while skating; its usual framing is wanted.
    float k = g_samples ? 1.0f - expf(-dt / 2.5f) : 1.0f;
    profile *p = &g_profile;
    p->distance += (distance - p->distance) * k;
    p->height += (dy - p->height) * k;
    p->pitch += (pitch - p->pitch) * k;
    p->fov += (fov - p->fov) * k;
    if (++g_samples == 600)
        rs_log("OrbiSkate: spectate: the game frames the skater from %.1f m behind, %.1f m up, pitch %.0f degrees, FOV %.0f",
               (double)p->distance, (double)p->height, (double)(p->pitch * 57.2958f), (double)p->fov);
}

void spectate_request(int slot) {
    g_want = slot;
    rs_freecam_request(slot >= 0);
}
int spectate_slot(void) { return g_want; }

int spectate_frame(float m[16], float *fov) {
    float root[16];
    int slot = g_want;
    if (slot < 0 || !pose_sync_peer_root(slot, root)) {
        if (slot >= 0)
            rs_log("OrbiSkate: spectate: slot %d has no pose any more, camera given back", slot);
        g_want = g_slot = -1;
        return 0;
    }
    uint64_t now = sceKernelGetProcessTime();
    const float *pos = root + 12;
    if (g_slot != slot || now - g_at_us > 500000u) {
        // Start behind the way the skater faces; their travel takes over once they move.
        float hx = root[8], hz = root[10], length = sqrtf(hx * hx + hz * hz);
        g_hx = length > .01f ? hx / length : 0, g_hz = length > .01f ? hz / length : 1;
        memcpy(g_last, pos, sizeof(g_last));
        g_slot = slot, g_at_us = now;
        rs_log("OrbiSkate: spectate: following slot %d at %.1f %.1f %.1f", slot, (double)pos[0], (double)pos[1], (double)pos[2]);
    }
    float dt = clampf((float)(now - g_at_us) / 1e6f, 0.0005f, 0.1f);
    float vx = (pos[0] - g_last[0]) / dt, vz = (pos[2] - g_last[2]) / dt, speed = sqrtf(vx * vx + vz * vz);
    if (speed > 1.0f && speed < 60.0f) {
        // The heading follows the travel a little behind, so the camera swings round smoothly.
        float turn = 1.0f - expf(-dt / 0.2f), hx = g_hx + (vx / speed - g_hx) * turn, hz = g_hz + (vz / speed - g_hz) * turn;
        float length = sqrtf(hx * hx + hz * hz);
        if (length > .01f)
            g_hx = hx / length, g_hz = hz / length;
    }
    memcpy(g_last, pos, sizeof(g_last));
    g_at_us = now;
    // Rigidly at the game's own offset from the skater, so it never trails their position.
    const profile *p = &g_profile;
    float cp = cosf(p->pitch), sp = sinf(p->pitch);
    float back[3] = {-g_hx * cp, -sp, -g_hz * cp}, right[3] = {back[2], 0, -back[0]};
    float flat = sqrtf(right[0] * right[0] + right[2] * right[2]);
    if (flat > .001f)
        right[0] /= flat, right[2] /= flat;
    else
        right[0] = 1, right[2] = 0;
    float up[3] = {back[1] * right[2] - back[2] * right[1], back[2] * right[0] - back[0] * right[2], back[0] * right[1] - back[1] * right[0]};
    const float out[16] = {right[0], right[1], right[2], 0, up[0], up[1], up[2], 0, back[0], back[1], back[2], 0,
                           pos[0] - g_hx * p->distance, pos[1] + p->height, pos[2] - g_hz * p->distance, 1};
    memcpy(m, out, sizeof(out));
    *fov = p->fov;
    return 1;
}
