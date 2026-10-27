// SPDX-License-Identifier: GPL-3.0-or-later
//
// Skater API (skater_api.h). No Bail and noclip forward to their modules; game speed is ReSkate's
// Extension/Skater/game_speed.cpp reduced to SimulationTime.TimeScale (slow motion), notes/re/skater_api.md.

#include "core/common.h"
#include "features/skater/skater_api.h"
#include "features/boot/engine_settings.h"
#include "features/skater/freecam.h"
#include "features/skater/noclip.h"
#include <math.h>

int rs_skater_no_bail_ready(void) { return rs_no_bail_hooked(); }
int rs_skater_no_bail(void) { return cfg_enabled("no_bail"); }
void rs_skater_set_no_bail(int on) { cfg_set("no_bail", on); }

int rs_skater_noclip_ready(void) {
    RsNoclipStatus nc;
    rs_noclip_fill_status(&nc);
    return nc.hooked && nc.layout_ok;
}
int rs_skater_noclip(void) { return rs_noclip_armed(); }
void rs_skater_set_noclip(int on) { rs_noclip_set_armed(on); } // not saved: off at every boot
float rs_skater_fly_speed(void) {
    RsNoclipStatus nc;
    rs_noclip_fill_status(&nc);
    return nc.fly_speed;
}
void rs_skater_set_fly_speed(float speed) { rs_noclip_set_fly_speed(speed); }

void rs_skater_boost_now(float forward, float up) { rs_skater_boost(forward, up); }

static volatile float g_speed = 1.0f;
static RsSimTime g_sim;

float rs_skater_game_speed(void) { return g_speed; }
void rs_skater_set_game_speed(float speed) {
    if (!(speed >= 0.1f)) // NaN too
        speed = 0.1f;
    g_speed = speed > 1.0f ? 1.0f : speed;
}

void rs_skater_sim_time(RsSimTime *out) { *out = g_sim; }

// Hide HUD: ReSkate writes UISettings +0x4e (DrawEnable) and gives the game's value back. PS4: the field's offset comes from its
// checked record (0x47), the object through the settings registry (notes/re/skater_hide_hud.md).
static volatile int g_hud_hidden;
#if defined(ADDR_UI_SETTINGS_TYPE)
static int g_hud_ready;
int rs_skater_hud_ready(void) { return g_hud_ready; }
static void hud_tick(void) {
    static uint64_t cache;
    static uint32_t off;
    static int owned;
    static uint8_t original;
    if (!off) {
        uint64_t rec = checked_function("setting_ui_draw");
        off = rec ? stall_u32(rec + 8) : 0;
        if (!off || off > 0x4f)
            return;
    }
    uint64_t o = settings_object(g_base + ADDR_UI_SETTINGS_TYPE, &cache);
    if (!o || !readable(o, 0x50, NULL, NULL))
        return;
    g_hud_ready = 1;
    volatile uint8_t *draw = (volatile uint8_t *)(o + off);
    if (g_hud_hidden) {
        if (!owned) {
            original = *draw ? 1 : 0, owned = 1;
            rs_log("OrbiSkate: [+%lu ms] hide hud: UISettings 0x%lx DrawEnable was %u", elapsed_ms(), (unsigned long)o, (unsigned)original);
        }
        if (*draw) {
            static unsigned rewrites;
            if (owned && rewrites++ < 3)
                rs_log("OrbiSkate: hide hud: the game wrote DrawEnable back to %u", (unsigned)*draw); // ponytail: diagnostic, drop once Hide HUD is confirmed
            *draw = 0;
        }
    } else if (owned) {
        *draw = original, owned = 0;
        rs_log("OrbiSkate: [+%lu ms] hide hud: DrawEnable back to %u", elapsed_ms(), (unsigned)original);
    }
}
#else
int rs_skater_hud_ready(void) { return 0; }
static void hud_tick(void) {}
#endif
int rs_skater_hud_hidden(void) { return g_hud_hidden; }
void rs_skater_set_hud_hidden(int hidden) { g_hud_hidden = hidden != 0; }

// Teleport. TeleportManager::requestTeleport(manager, transform, 1, transition) (notes/re/skater_teleport.md), called from the client tick
// like ReSkate's update_position_teleport; the transition is the two zeroed words the game's own callers pass, released afterwards.
#if defined(ADDR_TELEPORT_MANAGER)
typedef uint32_t (*teleport_fn)(uint64_t manager, const float *transform, int flag, void *transition);
typedef void (*release_fn)(void *);
static float g_tp[16] __attribute__((aligned(16)));
static volatile int g_tp_pending;
static volatile uint64_t g_tp_at_ms;

static int tp_sites(void) { return checked_function("teleport_request") && checked_function("object_release"); }
int rs_skater_teleport_ready(void) { return tp_sites() != 0; }
int rs_skater_teleport_pending(void) { return g_tp_pending; }

int rs_skater_teleport_heading(float x, float y, float z, float heading) {
    float sh = sinf(heading), ch = cosf(heading);
    const float m[16] = {ch, 0, -sh, 0, 0, 1, 0, 0, sh, 0, ch, 0, x, y, z, 1};
    for (int i = 0; i < 16; i++)
        if (!(m[i] == m[i]) || m[i] > 1e6f || m[i] < -1e6f)
            return 0;
    if (!tp_sites() || g_tp_pending)
        return 0;
    memcpy(g_tp, m, sizeof(m));
    g_tp_at_ms = elapsed_ms();
    g_tp_pending = 1;
    return 1;
}
int rs_skater_teleport(float x, float y, float z) { return rs_skater_teleport_heading(x, y, z, 0.0f); }

int rs_skater_teleport_to_freecam(void) {
    float at[3];
    if (!rs_freecam_position(at) || !rs_skater_teleport(at[0], at[1], at[2]))
        return 0;
    rs_freecam_request(0);
    return 1;
}

void rs_skater_teleport_tick(void) {
    hud_tick(); // every tick: the game may write DrawEnable back
    uint64_t manager = 0;
    if (!g_tp_pending)
        return;
    if (elapsed_ms() > g_tp_at_ms + 5000) {
        g_tp_pending = 0;
        rs_log("OrbiSkate: teleport: dropped, the manager stayed busy for 5 s");
        return;
    }
    uint64_t fn = checked_function("teleport_request"), rel = checked_function("object_release");
    if (!fn || !rel || !g_world_ready || !readable(g_base + ADDR_TELEPORT_MANAGER, 8, NULL, NULL))
        return;
    manager = *(const volatile uint64_t *)(g_base + ADDR_TELEPORT_MANAGER);
    if (!manager || !readable(manager, 0x80, NULL, NULL) || *(const volatile uint32_t *)manager != 0)
        return; // no manager yet, or a teleport is under way
    uint64_t transition[2] __attribute__((aligned(16))) = {0, 0};
    uint32_t id = ((teleport_fn)fn)(manager, g_tp, 1, transition);
    ((release_fn)rel)(transition);
    g_tp_pending = 0;
    rs_log("OrbiSkate: [+%lu ms] teleport: requested (%.2f, %.2f, %.2f), result %u", elapsed_ms(), (double)g_tp[12], (double)g_tp[13],
           (double)g_tp[14], (unsigned)id);
}
#else
int rs_skater_teleport_ready(void) { return 0; }
int rs_skater_teleport_pending(void) { return 0; }
int rs_skater_teleport_heading(float x, float y, float z, float heading) { (void)x, (void)y, (void)z, (void)heading; return 0; }
int rs_skater_teleport(float x, float y, float z) { (void)x, (void)y, (void)z; return 0; }
int rs_skater_teleport_to_freecam(void) { return 0; }
void rs_skater_teleport_tick(void) { hud_tick(); }
#endif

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
