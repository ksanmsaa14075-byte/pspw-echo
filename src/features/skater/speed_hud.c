// SPDX-License-Identifier: GPL-3.0-or-later
//
// Speed and air HUD: horizontal speed, the jump's air time and height, live in the air and frozen at the landing.
// ReSkate: Extension/Trainer/trainer.cpp's jump read-out (air, height; takeoff speed, distance... not ported).
// In the air = physics states 200 / 201 (ReSkate skater_events.cpp), from the No Bail selector hook through first_person.c.
// The overlay draws it (overlay.c hud_ui / draw_hud).

#include "core/common.h"
#include "features/skater/speed_hud.h"

#include <math.h>

static volatile int g_ok;
static volatile float g_speed, g_air, g_height;

void rs_speed_hud_tick(void) {
    static float last[3], takeoff_y, top_y;
    static uint64_t last_us, takeoff_us;
    static int have, flying;
    float p[3];
    if (!cfg_enabled("speed_hud") || !rs_skater_position(p)) {
        g_ok = have = flying = 0;
        return;
    }
    const uint64_t now = sceKernelGetProcessTime();
    // ponytail: every selector's state (no local-skater check, as no_bail.c); offline there is one skater
    const uint32_t state = rs_first_person_phys_state();
    const int air = state == 200 || state == 201;
    if (air && !flying)
        flying = 1, takeoff_us = now, takeoff_y = top_y = p[1];
    if (flying) {
        top_y = p[1] > top_y ? p[1] : top_y;
        g_air = (float)(now - takeoff_us) / 1e6f;
        g_height = top_y - takeoff_y;
        flying = air; // landed (or bailed, teleported): the numbers stay until the next takeoff
    }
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
