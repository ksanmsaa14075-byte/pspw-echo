// SPDX-License-Identifier: GPL-3.0-or-later
//
// Skater API (skater_api.h). No Bail and noclip forward to their modules; game speed is ReSkate's
// Extension/Skater/game_speed.cpp (slow motion: loop rate, MaxSimFps, TimeScale and the skater's step), notes/re/skater_api.md.

#include "core/common.h"
#include "features/skater/skater_api.h"
#include "features/boot/engine_settings.h"
#include "features/skater/freecam.h"
#include "features/skater/noclip.h"
#include "features/skater/physics_steps.h"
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

// Hide HUD: ReSkate writes UISettings +0x4e (DrawEnable) and gives the game's value back. PS4: that class is RimeSettings, the
// one the Rime UI draw path (IDA sub_7E32010) tests at +0x4e each frame; offset from its checked record, object through the
// settings registry (notes/re/skater_hide_hud.md). The overlay menu is drawn by the plugin, not by Rime, so it stays.
static volatile int g_hud_hidden;
#if defined(ADDR_RIME_SETTINGS_TYPE)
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
    uint64_t o = settings_object(g_base + ADDR_RIME_SETTINGS_TYPE, &cache);
    if (!o || !readable(o, 0x50, NULL, NULL))
        return;
    g_hud_ready = 1;
    volatile uint8_t *draw = (volatile uint8_t *)(o + off);
    if (g_hud_hidden) {
        if (!owned) {
            original = *draw ? 1 : 0, owned = 1, *draw = 0;
            rs_log("OrbiSkate: [+%lu ms] hide hud: RimeSettings 0x%lx DrawEnable was %u, now 0", elapsed_ms(), (unsigned long)o, (unsigned)original);
        } else if (*draw) {
            static unsigned rewrites;
            if (rewrites++ < 3)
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

// Teleport. TeleportManager::requestTeleport(manager, transform, mode, transition) (notes/re/skater_teleport.md), called from the client
// tick like ReSkate's update_position_teleport; the transition is the two zeroed words the game's own callers pass, released afterwards.
// Mode (manager+96): 1 adds the "Teleport" streaming agent and waits for the world quality there (states 2, 3: the seconds of wait);
// 0 teleports at once. Near the skater the world is already loaded, so a short hop uses 0; a far one keeps the game's 1.
// rs_skater_teleport keeps the skater's current heading (local_skater_transform), so neither the skater nor the camera turns.
#if defined(ADDR_TELEPORT_MANAGER)
typedef uint32_t (*teleport_fn)(uint64_t manager, const float *transform, int mode, void *transition);
typedef void (*release_fn)(void *);
typedef void (*skater_transform_fn)(float *out);
#define TP_NEAR_M 100.0f // ponytail: fixed radius; read TeleportDistanceToShowTransitionScreen once its settings object is found
static float g_tp[16] __attribute__((aligned(16)));
static volatile int g_tp_pending, g_tp_keep_heading;
static volatile uint64_t g_tp_at_ms;
static uint64_t g_tp_watch_ms; // request time while the manager is being watched, 0 otherwise
static uint32_t g_tp_state;
static float g_pos[3];
static volatile int g_pos_ok; // g_pos read on the last game tick
static float g_mat[16]; // the whole transform of that tick: rows right, up, forward, translation
// Practice markers (ReSkate trainer.cpp: marker_slots per map, save / go / clear, one slot selected). A map is the level the game
// reports (client description: lm_level, else asset); the table is kept in RS_MARKER_FILE, one "slot x y z map" line per marker.
// The old single saved spot is the selected slot of the current map. Untested on console.
#define RS_MARKER_FILE RS_LOG_DIR "/markers.txt"
#define MARKER_MAPS 16
typedef struct {
    char map[96];
    float at[RS_MARKER_SLOTS][3];
    uint8_t set[RS_MARKER_SLOTS];
} MarkerMap;
static MarkerMap g_markers[MARKER_MAPS];
static int g_marker_maps, g_marker_loaded, g_slot;
static char g_map[96]; // the current map, read each tick; "" outside a level
static volatile uint64_t g_return_at_ms; // a bail was seen: teleport to the spot at this time, 0 otherwise
#define RETURN_DELAY_MS 1500 // ReSkate trainer return_delay default
#define RETURN_QUIET_MS 2000 // no bail is armed this long after a return: the teleport's own state changes are not bails
static volatile uint64_t g_return_done_ms;

static int tp_sites(void) { return checked_function("teleport_request") && checked_function("object_release"); }
int rs_skater_teleport_ready(void) { return tp_sites() != 0; }
int rs_skater_teleport_pending(void) { return g_tp_pending || g_tp_watch_ms; }
int rs_skater_position(float out[3]) {
    if (!g_pos_ok)
        return 0;
    memcpy(out, g_pos, sizeof(g_pos));
    return 1;
}

static MarkerMap *marker_map(int add) {
    for (int i = 0; i < g_marker_maps; i++)
        if (strcmp(g_markers[i].map, g_map) == 0)
            return &g_markers[i];
    if (!add || !*g_map || g_marker_maps == MARKER_MAPS)
        return NULL;
    MarkerMap *m = &g_markers[g_marker_maps++];
    memset(m, 0, sizeof(*m));
    strcpy(m->map, g_map);
    return m;
}
static void marker_save(void) {
    char buf[4096];
    size_t len = 0;
    for (int i = 0; i < g_marker_maps; i++)
        for (int s = 0; s < RS_MARKER_SLOTS && len < sizeof(buf) - 160; s++)
            if (g_markers[i].set[s])
                len += (size_t)snprintf(buf + len, sizeof(buf) - len, "%d %.3f %.3f %.3f %s\n", s, (double)g_markers[i].at[s][0],
                                        (double)g_markers[i].at[s][1], (double)g_markers[i].at[s][2], g_markers[i].map);
    int32_t fd = sceKernelOpen(RS_MARKER_FILE, RS_O_WRONLY | RS_O_CREAT | RS_O_TRUNC, 0666);
    if (fd < 0) {
        rs_log("OrbiSkate: markers: cannot write %s (0x%x)", RS_MARKER_FILE, fd);
        return;
    }
    sceKernelWrite(fd, buf, len);
    sceKernelClose(fd);
}
static void marker_load(void) {
    g_marker_loaded = 1;
    int32_t fd = sceKernelOpen(RS_MARKER_FILE, 0, 0);
    if (fd < 0)
        return;
    static char buf[4096];
    int64_t n = (int64_t)sceKernelRead(fd, buf, sizeof(buf) - 1); // the SDK declares size_t, errors are negative
    sceKernelClose(fd);
    if (n <= 0)
        return;
    buf[n] = 0;
    const char *saved = *g_map ? g_map : NULL;
    char keep[96];
    if (saved)
        strcpy(keep, saved);
    for (char *line = strtok(buf, "\n"); line; line = strtok(NULL, "\n")) {
        int slot, at = 0;
        float p[3];
        if (sscanf(line, "%d %f %f %f %n", &slot, &p[0], &p[1], &p[2], &at) < 4 || slot < 0 || slot >= RS_MARKER_SLOTS || !line[at] ||
            strlen(line + at) >= sizeof(g_map))
            continue;
        strcpy(g_map, line + at);
        MarkerMap *m = marker_map(1);
        if (m)
            memcpy(m->at[slot], p, sizeof(p)), m->set[slot] = 1;
    }
    strcpy(g_map, saved ? keep : "");
}
int rs_skater_marker(int slot, float out[3]) {
    if (!g_marker_loaded)
        marker_load();
    const MarkerMap *m = slot >= 0 && slot < RS_MARKER_SLOTS ? marker_map(0) : NULL;
    if (!m || !m->set[slot])
        return 0;
    if (out)
        memcpy(out, m->at[slot], sizeof(m->at[slot]));
    return 1;
}
void rs_skater_marker_set(int slot, const float at[3]) {
    if (!g_marker_loaded)
        marker_load();
    MarkerMap *m = slot >= 0 && slot < RS_MARKER_SLOTS ? marker_map(1) : NULL;
    if (!m)
        return;
    memcpy(m->at[slot], at, sizeof(m->at[slot])), m->set[slot] = 1;
    marker_save();
}
void rs_skater_marker_clear(int slot) {
    MarkerMap *m = slot >= 0 && slot < RS_MARKER_SLOTS ? marker_map(0) : NULL;
    if (m && m->set[slot])
        m->set[slot] = 0, marker_save();
}
int rs_skater_marker_slot(void) { return g_slot; }
void rs_skater_marker_select(int slot) {
    if (slot >= 0 && slot < RS_MARKER_SLOTS)
        g_slot = slot;
}
const char *rs_skater_map(void) { return g_map; }

// The saved spot is the selected slot of the current map.
int rs_skater_transform(float out[16]) {
    if (!g_pos_ok)
        return 0;
    memcpy(out, g_mat, sizeof(g_mat));
    return 1;
}

void rs_skater_spot_set(const float at[3]) { rs_skater_marker_set(g_slot, at); }
int rs_skater_spot(float out[3]) { return rs_skater_marker(g_slot, out); }
int rs_skater_go_to_spot(void) {
    float at[3];
    return rs_skater_marker(g_slot, at) && rs_skater_teleport(at[0], at[1], at[2]);
}

// ReSkate trainer auto_return: a bail sends the skater back to the marker after return_delay. ReSkate counts the game's wipeouts;
// here the physics state selector's choice is the signal (called from the No Bail hook, on the physics thread: only a timestamp).
void rs_skater_note_bail(uint32_t next, int dismounting) {
    static uint32_t last;
    // WipeoutGround, or a fall from the board (the No Bail hook's own rule: 200/201 or 4xx -> 504) the player did not ask for.
    // A 504 from any other state is not a bail: the skater lands in 504 after our own teleport, which looped every 1.5 s (2026-10-31).
    const int from_board = (last >= 200 && last <= 201) || (last >= 400 && last < 500);
    const int bail = next == 300 || (next == 504 && from_board && !dismounting);
    if (bail && last != next && rs_skater_marker(g_slot, NULL) && cfg_enabled("return_after_bail") && !g_return_at_ms &&
        elapsed_ms() > g_return_done_ms + RETURN_QUIET_MS) {
        g_return_at_ms = elapsed_ms() + RETURN_DELAY_MS;
        rs_log("OrbiSkate: [+%lu ms] return after bail: state %u -> %u, back to the spot in %d ms", elapsed_ms(), (unsigned)last,
               (unsigned)next, RETURN_DELAY_MS);
    }
    last = next;
}

// The skater's position for the menu, read on the game thread each tick (zero translation = no local skater).
static void pos_tick(void) {
    {
        const uint64_t client = g_client;
        char lm[160] = "", asset[160] = "";
        if (client && g_world_ready) {
            read_cstr(*(const volatile uint64_t *)(client + ADDR_CLIENT_DESCRIPTION + 0x20), lm, sizeof(lm));
            if (!*lm)
                read_cstr(*(const volatile uint64_t *)(client + ADDR_CLIENT_DESCRIPTION + 0x10), asset, sizeof(asset));
        }
        const char *map = *lm ? lm : asset;
        if (strlen(map) < sizeof(g_map) && strcmp(map, g_map) != 0)
            strcpy(g_map, map);
    }
    float m[16] __attribute__((aligned(16))) = {0};
    uint64_t st = g_world_ready ? checked_function("local_skater_transform") : 0;
    if (st)
        ((skater_transform_fn)st)(m);
    g_pos[0] = m[12], g_pos[1] = m[13], g_pos[2] = m[14];
    memcpy(g_mat, m, sizeof(g_mat));
    g_pos_ok = st && (m[12] != 0.0f || m[13] != 0.0f || m[14] != 0.0f);
}

static int tp_queue(float x, float y, float z, float heading, int keep) {
    float sh = sinf(heading), ch = cosf(heading);
    const float m[16] = {ch, 0, -sh, 0, 0, 1, 0, 0, sh, 0, ch, 0, x, y, z, 1};
    for (int i = 0; i < 16; i++)
        if (!(m[i] == m[i]) || m[i] > 1e6f || m[i] < -1e6f)
            return 0;
    if (!tp_sites() || rs_skater_teleport_pending())
        return 0;
    memcpy(g_tp, m, sizeof(m));
    g_tp_keep_heading = keep;
    g_tp_at_ms = elapsed_ms();
    g_tp_pending = 1;
    return 1;
}
int rs_skater_teleport_heading(float x, float y, float z, float heading) { return tp_queue(x, y, z, heading, 0); }
int rs_skater_teleport(float x, float y, float z) { return tp_queue(x, y, z, 0.0f, 1); }

int rs_skater_teleport_to_freecam(void) {
    float at[3];
    if (!rs_freecam_position(at) || !rs_skater_teleport(at[0], at[1], at[2]))
        return 0;
    rs_freecam_request(0);
    return 1;
}

// ponytail: diagnostic, logs each manager state (1 TransitionOut, 2 WaitingToCheckQuality, 3 CheckingQuality, 4-5 quality done /
// TransitionOut, 6 WaitingToRemoveAgent, 7 TransitionIn, 8 WaitingForPlayer, 0 None) with the ms since the request; drop once fast.
static void tp_watch(void) {
    if (!g_tp_watch_ms || !readable(g_base + ADDR_TELEPORT_MANAGER, 8, NULL, NULL))
        return;
    uint64_t manager = *(const volatile uint64_t *)(g_base + ADDR_TELEPORT_MANAGER);
    if (!manager || !readable(manager, 4, NULL, NULL))
        return;
    uint32_t state = *(const volatile uint32_t *)manager;
    uint64_t dt = elapsed_ms() - g_tp_watch_ms;
    if (state != g_tp_state || dt > 15000) {
        rs_log("OrbiSkate: teleport: manager state %u -> %u at +%lu ms", (unsigned)g_tp_state, (unsigned)state, (unsigned long)dt);
        g_tp_state = state;
        if (!state || dt > 15000)
            g_tp_watch_ms = 0;
    }
}

void rs_skater_teleport_tick(void) {
    hud_tick(); // every tick: the game may write DrawEnable back
    pos_tick();
    if (g_return_at_ms && elapsed_ms() >= g_return_at_ms && !rs_skater_teleport_pending()) {
        g_return_at_ms = 0;
        g_return_done_ms = elapsed_ms();
        rs_skater_go_to_spot();
    }
    uint64_t manager = 0;
    tp_watch();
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
    // The skater's transform (rows right, up, forward, translation): the game's requestTeleport reads it the same way for its distance.
    // Without the site (or a local skater, which gives a zero translation) the hop counts as far and keeps the game's mode 1.
    float cur[16] __attribute__((aligned(16))) = {0};
    uint64_t st = checked_function("local_skater_transform");
    if (st)
        ((skater_transform_fn)st)(cur);
    int have = st && (cur[12] != 0.0f || cur[13] != 0.0f || cur[14] != 0.0f);
    float flat = sqrtf(cur[8] * cur[8] + cur[10] * cur[10]);
    if (have && g_tp_keep_heading && flat > 0.01f) {
        float sh = cur[8] / flat, ch = cur[10] / flat; // forward = (sin h, 0, cos h), kept upright
        g_tp[0] = ch, g_tp[2] = -sh, g_tp[8] = sh, g_tp[10] = ch;
    }
    float dx = g_tp[12] - cur[12], dy = g_tp[13] - cur[13], dz = g_tp[14] - cur[14];
    float dist = sqrtf(dx * dx + dy * dy + dz * dz);
    int mode = have && dist <= TP_NEAR_M ? 0 : 1;
    uint64_t transition[2] __attribute__((aligned(16))) = {0, 0};
    g_tp_watch_ms = elapsed_ms(), g_tp_state = 0;
    uint32_t id = ((teleport_fn)fn)(manager, g_tp, mode, transition);
    ((release_fn)rel)(transition);
    g_tp_pending = 0;
    rs_log("OrbiSkate: [+%lu ms] teleport: requested (%.2f, %.2f, %.2f), %.1f m away, mode %d, heading %s, result %u", elapsed_ms(),
           (double)g_tp[12], (double)g_tp[13], (double)g_tp[14], (double)(have ? dist : -1.0f), mode,
           have && g_tp_keep_heading ? "kept" : "given", (unsigned)id);
    tp_watch(); // the immediate path may already be in state 6
}
#else
int rs_skater_teleport_ready(void) { return 0; }
int rs_skater_teleport_pending(void) { return 0; }
int rs_skater_position(float out[3]) { (void)out; return 0; }
int rs_skater_transform(float out[16]) { (void)out; return 0; }
void rs_skater_spot_set(const float at[3]) { (void)at; }
int rs_skater_spot(float out[3]) { (void)out; return 0; }
int rs_skater_go_to_spot(void) { return 0; }
const char *rs_skater_map(void) { return ""; }
int rs_skater_marker(int slot, float out[3]) { (void)slot, (void)out; return 0; }
void rs_skater_marker_set(int slot, const float at[3]) { (void)slot, (void)at; }
void rs_skater_marker_clear(int slot) { (void)slot; }
int rs_skater_marker_slot(void) { return 0; }
void rs_skater_marker_select(int slot) { (void)slot; }
void rs_skater_note_bail(uint32_t next, int dismounting) { (void)next, (void)dismounting; }
int rs_skater_teleport_heading(float x, float y, float z, float heading) { (void)x, (void)y, (void)z, (void)heading; return 0; }
int rs_skater_teleport(float x, float y, float z) { (void)x, (void)y, (void)z; return 0; }
int rs_skater_teleport_to_freecam(void) { return 0; }
void rs_skater_teleport_tick(void) { hud_tick(); }
#endif

#if defined(ADDR_SIMULATION_TIME_SETTINGS_TYPE)
typedef void (*set_sim_rate_fn)(uint64_t loop, uint32_t rate);

// The game loop, when its set_sim_rate can run (as the retired fps60_sim, notes/re/render_fps60.md); 0 otherwise.
static uint64_t game_loop(void) {
    uint64_t loop = 0, vt = 0, ctx = 0, time = 0;
    if (!read_u64(g_base + ADDR_GAME_LOOP, &loop) || !loop || !read_u64(loop, &vt) || vt != g_base + ADDR_GAME_LOOP_VTABLE ||
        !read_u64(loop + ADDR_GAME_LOOP_CONTEXT, &ctx) || !ctx)
        return 0;
    // set_sim_rate reads [t + 0x60] when the byte at t + 0x140 is set and [0x60] otherwise (IDA 0x54d210..0x54d220)
    uint64_t t = ctx + *(const volatile uint32_t *)(g_base + ADDR_GAME_LOOP_TIME_INDEX);
    if (!readable(t + 0x60, 8, NULL, NULL) || !readable(t + 0x140, 1, NULL, NULL) || !*(const volatile uint8_t *)(t + 0x140) ||
        !read_u64(t + 0x60, &time) || !readable(time, 0x10, NULL, NULL))
        return 0;
    return loop;
}

// The local skater's step length (ReSkate skater_physics::step_length_address), NULL while no core can be reached.
static volatile float *skater_step(void) {
    uint64_t core = rs_physics_local_core(), vt = 0, input = 0;
    if (!core || !read_u64(core, &vt) || (vt != g_base + ADDR_SKATER_CORE_VTABLE && vt != g_base + ADDR_SKATER_CORE_DERIVED_VTABLE) ||
        !read_u64(core + ADDR_CORE_STEP_INPUT, &input) || !input || !readable(input + ADDR_STEP_INPUT_SECONDS, 4, NULL, NULL))
        return NULL;
    return (volatile float *)(input + ADDR_STEP_INPUT_SECONDS);
}

// ReSkate simulation_time::step_seconds.
static float step_seconds(uint32_t rate) { return rate ? (float)((double)(1000000000u / rate) * 1e-9) : 0.0f; }

void rs_skater_tick(void) {
    static int state; // 0 unchecked, 1 ready, -1 off
    static uint32_t off_scale, off_fps, off_rate;
    static uint64_t cache;
    static float found, found_fps; // the game's own TimeScale and MaxSimFps while ours hold
    static uint32_t base;          // the loop's own rate while ours holds, kept until the skater has its step back
    static int holding, stepped;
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
    volatile float *scale = (volatile float *)(o + off_scale), *fps = (volatile float *)(o + off_fps);
    uint64_t loop = game_loop();
    set_sim_rate_fn set = loop ? (set_sim_rate_fn)checked_function("game_loop_set_sim_rate") : NULL;
    volatile uint32_t *loop_rate = set ? (volatile uint32_t *)(loop + ADDR_GAME_LOOP_SIM_RATE) : NULL;
    // As ReSkate: no slow motion in a multiplayer session (the clocks of the players would part).
    float speed = online_state() == ONLINE_IN_SESSION ? 1.0f : g_speed;
    if (speed < 1.0f) {
        if (!holding) {
            found = *scale, found_fps = *fps, holding = 1;
            if (!stepped)
                base = loop_rate ? *loop_rate : 0;
            rs_log("OrbiSkate: [+%lu ms] game speed: TimeScale %.3f, MaxSimFps %.1f, loop rate %u found (object 0x%lx)", elapsed_ms(),
                   (double)found, (double)found_fps, base, (unsigned long)o);
        }
        // ReSkate game_speed.cpp: as many steps each real second as at full speed, each one shorter; the steps first, then
        // the clock. The loop takes ForceSimRate only through its setter (render_fps60.md), and puts its own back at state changes.
        uint32_t rate = base && loop_rate ? (uint32_t)fminf(roundf((float)base / speed), 1200.0f) : 0;
        if (rate) {
            if (*loop_rate != rate)
                set(loop, rate);
            if (*fps != (float)rate)
                *fps = (float)rate;
            volatile float *step = skater_step();
            if (step) {
                if (*step != step_seconds(rate))
                    *step = step_seconds(rate);
                stepped = 1;
            }
        }
        if (*scale != found * speed)
            *scale = found * speed;
    } else if (holding) {
        *scale = found, *fps = found_fps, holding = 0;
        if (base && loop_rate && *loop_rate != base)
            set(loop, base);
        rs_log("OrbiSkate: [+%lu ms] game speed: TimeScale %.3f, MaxSimFps %.1f, loop rate %u back", elapsed_ms(), (double)found,
               (double)found_fps, base);
    }
    // The skater's own step back; while no core can be reached (a teleport under way), the next tick tries again.
    if (!holding && stepped) {
        volatile float *step = skater_step();
        if (step)
            *step = step_seconds(base), stepped = 0;
    }
    g_sim.time_scale = *scale;
    g_sim.max_sim_fps = *fps;
    g_sim.sim_rate = *(const volatile uint32_t *)(o + off_rate);
    g_sim.ready = 1;
}
#else
void rs_skater_tick(void) {}
#endif
