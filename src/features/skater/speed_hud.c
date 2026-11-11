// SPDX-License-Identifier: GPL-3.0-or-later
//
// Speed and air HUD: horizontal speed, the jump's air time and height, live in the air and frozen at the landing.
// ReSkate: Extension/Trainer/trainer.cpp's jump read-out (update_telemetry / finish_jump), from the skater's position and
// transform of each tick: takeoff speed and angle, height, distance, drop, landing speed, spin, flip. Not ported: board turn
// (body angular velocity), the CSV telemetry. Untested on console.
// In the air = physics states 200 / 201 (ReSkate skater_events.cpp), from the No Bail selector hook through first_person.c.
// The overlay draws it (overlay.c hud_ui / draw_hud).

#include "core/common.h"
#include "features/skater/speed_hud.h"

#include <math.h>

static volatile int g_ok;
static volatile float g_speed, g_air, g_height;
static volatile RsJump g_jump; // the last jump that lasted 0.25 s or more, as ReSkate counts one

void rs_speed_hud_tick(void) {
    static float last[3], takeoff_y, top_y;
    static uint64_t last_us, takeoff_us;
    static int have, flying;
    // Per-tick state of the jump read-out: velocity from the last two ticks (ReSkate's m.velocity), the takeoff.
    static float pv[3], pprev[3], fwd[3], up[3], spin, flip, takeoff_vel[3], takeoff_pos[3];
    static uint64_t tick_us;
    static int tick_have, serial;
    float p[3], m[16];
    if (!cfg_enabled("speed_hud") || !rs_skater_position(p)) {
        g_ok = have = flying = tick_have = 0;
        return;
    }
    const uint64_t now = sceKernelGetProcessTime();
    float v[3] = {0, 0, 0};
    const int got_m = rs_skater_transform(m);
    if (tick_have && now > tick_us) {
        const float dt = (float)(now - tick_us) / 1e6f;
        for (int i = 0; i < 3; i++)
            v[i] = (p[i] - pprev[i]) / dt;
        if (sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) > 100.0f) // a teleport is not a speed
            memcpy(v, pv, sizeof(v));
        // Rotation in the air: about the vertical (spin) and of the up axis (flip). A pose snap turns further in one tick
        // than a trick does: leave those out (45 degrees, as ReSkate).
        if (flying && got_m) {
            const float yaw = atan2f(fwd[2] * m[8] - fwd[0] * m[10], fwd[0] * m[8] + fwd[2] * m[10]) * 57.29578f;
            if (fabsf(yaw) < 45.0f)
                spin += yaw;
            float c = up[0] * m[4] + up[1] * m[5] + up[2] * m[6];
            c = c > 1.0f ? 1.0f : c < -1.0f ? -1.0f : c;
            const float tumble = acosf(c) * 57.29578f;
            if (tumble < 45.0f)
                flip += tumble;
        }
    }
    // ponytail: every selector's state (no local-skater check, as no_bail.c); offline there is one skater
    const uint32_t state = rs_first_person_phys_state();
    const int air = state == 200 || state == 201;
    if (air && !flying) {
        flying = 1, takeoff_us = now, takeoff_y = top_y = p[1];
        memcpy(takeoff_pos, p, sizeof(p)), memcpy(takeoff_vel, v, sizeof(v));
        spin = flip = 0;
    }
    if (flying) {
        top_y = p[1] > top_y ? p[1] : top_y;
        g_air = (float)(now - takeoff_us) / 1e6f;
        g_height = top_y - takeoff_y;
        flying = air; // landed (or bailed, teleported): the numbers stay until the next takeoff
        if (!flying && g_air >= 0.25f) {
            // The landing speed is the previous tick's velocity, before the landing changes it (ReSkate finish_jump).
            RsJump j = {.serial = ++serial, .air = g_air, .height = g_height, .drop = takeoff_pos[1] - p[1], .spin = fabsf(spin), .flip = flip};
            const float h = sqrtf(takeoff_vel[0] * takeoff_vel[0] + takeoff_vel[2] * takeoff_vel[2]);
            j.takeoff_speed = sqrtf(h * h + takeoff_vel[1] * takeoff_vel[1]);
            j.takeoff_angle = atan2f(takeoff_vel[1], h > 0.01f ? h : 0.01f) * 57.29578f;
            j.distance = sqrtf((p[0] - takeoff_pos[0]) * (p[0] - takeoff_pos[0]) + (p[2] - takeoff_pos[2]) * (p[2] - takeoff_pos[2]));
            j.landing_speed = sqrtf(pv[0] * pv[0] + pv[1] * pv[1] + pv[2] * pv[2]);
            j.best_distance = j.distance > g_jump.best_distance ? j.distance : g_jump.best_distance;
            *(RsJump *)&g_jump = j;
        }
    }
    if (got_m)
        memcpy(fwd, m + 8, sizeof(fwd)), memcpy(up, m + 4, sizeof(up));
    memcpy(pprev, p, sizeof(p)), memcpy(pv, v, sizeof(v)), tick_us = now, tick_have = 1;
    // Over 0.1 s at least: one tick's step is too coarse a sample.
    if (!have) {
        memcpy(last, p, sizeof(last));
        last_us = now, have = 1;
    } else if (now - last_us >= 100000u) {
        const float dx = p[0] - last[0], dz = p[2] - last[2];
        const float v = sqrtf(dx * dx + dz * dz) / ((float)(now - last_us) / 1e6f);
        if (v < 100.0f) // a teleport is not a speed
            g_speed = v;
        memcpy(last, p, sizeof(last));
        last_us = now;
    }
    g_ok = 1;
}

int rs_speed_hud(float *speed, float *air, float *height) {
    if (!g_ok)
        return 0;
    *speed = g_speed, *air = g_air, *height = g_height;
    return 1;
}

int rs_speed_hud_jump(RsJump *out) {
    if (!g_ok || !g_jump.serial)
        return 0;
    *out = *(const RsJump *)&g_jump;
    return 1;
}
