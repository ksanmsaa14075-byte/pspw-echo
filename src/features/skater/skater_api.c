// SPDX-License-Identifier: GPL-3.0-or-later
//
// Skater API (skater_api.h). No Bail and noclip forward to their modules; game speed is ReSkate's
// Extension/Skater/game_speed.cpp reduced to SimulationTime.TimeScale (slow motion), notes/re/skater_api.md.

#include "core/common.h"
#include "features/skater/skater_api.h"

int rs_skater_no_bail_ready(void) { return rs_no_bail_hooked(); }
int rs_skater_no_bail(void) { return cfg_enabled("no_bail"); }
void rs_skater_set_no_bail(int on) { cfg_set("no_bail", on); }

int rs_skater_noclip_ready(void) {
    RsNoclipStatus nc;
    rs_noclip_fill_status(&nc);
    return nc.step_hooked && nc.motion_hooked;
}
int rs_skater_noclip(void) { return cfg_enabled("noclip"); }
void rs_skater_set_noclip(int on) {
    cfg_set("noclip", on);
    rs_noclip_set_armed(on);
}
float rs_skater_fly_speed(void) {
    RsNoclipStatus nc;
    rs_noclip_fill_status(&nc);
    return nc.fly_speed;
}
void rs_skater_set_fly_speed(float speed) { rs_noclip_set_fly_speed(speed); }

static volatile float g_speed = 1.0f;
static RsSimTime g_sim;

float rs_skater_game_speed(void) { return g_speed; }
void rs_skater_set_game_speed(float speed) {
    if (!(speed >= 0.1f)) // NaN too
        speed = 0.1f;
    g_speed = speed > 1.0f ? 1.0f : speed;
}

void rs_skater_sim_time(RsSimTime *out) { *out = g_sim; }

#if defined(ADDR_SIMULATION_TIME_SETTINGS_TYPE)
void rs_skater_tick(void) {
    static int state; // 0 unchecked, 1 ready, -1 off
    static uint32_t off_scale, off_fps, off_rate;
    static uint64_t cache;
    static float found; // the game's own TimeScale while ours holds
    static int holding;
    if (state < 0)
        return;
    if (!state) {
        uint64_t a = checked_function("setting_sim_time_scale"), b = checked_function("setting_sim_max_fps"),
                 c = checked_function("setting_sim_force_rate");
        off_scale = a ? stall_u32(a + 8) : 0, off_fps = b ? stall_u32(b + 8) : 0, off_rate = c ? stall_u32(c + 8) : 0;
        if (!off_scale || !off_fps || !off_rate || off_scale > 0x3c || off_fps > 0x3c || off_rate > 0x3c) {
            rs_log("OrbiSkate: skater api: SimulationTimeSettings records MISMATCH, game speed off");
            state = -1;
            return;
        }
        state = 1;
    }
    uint64_t o = settings_object(g_base + ADDR_SIMULATION_TIME_SETTINGS_TYPE, &cache);
    if (!o || !readable(o, 0x40, NULL, NULL))
        return;
    volatile float *scale = (volatile float *)(o + off_scale);
    // As ReSkate: no slow motion in a multiplayer session (the clocks of the players would part).
    float speed = online_state() == ONLINE_IN_SESSION ? 1.0f : g_speed;
    if (speed < 1.0f) {
        if (!holding) {
            found = *scale, holding = 1;
            rs_log("OrbiSkate: [+%lu ms] game speed: TimeScale %.3f found (object 0x%lx +0x%x)", elapsed_ms(), (double)found,
                   (unsigned long)o, off_scale);
        }
        if (*scale != found * speed)
            *scale = found * speed;
    } else if (holding) {
        *scale = found, holding = 0;
        rs_log("OrbiSkate: [+%lu ms] game speed: TimeScale %.3f back", elapsed_ms(), (double)found);
    }
    g_sim.time_scale = *scale;
    g_sim.max_sim_fps = *(const volatile float *)(o + off_fps);
    g_sim.sim_rate = *(const volatile uint32_t *)(o + off_rate);
    g_sim.ready = 1;
}
#else
void rs_skater_tick(void) {}
#endif
