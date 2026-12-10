// SPDX-License-Identifier: GPL-3.0-or-later
// reskate.camera (ReSkate plugin_api_world.cpp camera_*, plugin_api_services.cpp free_camera / pad_flight, and
// plugin_game_runtime.cpp's holders of each), through OrbiSkate's own cameras: the Freecam (features/skater/freecam.c)
// shows a plugin's pose, spectate (features/multiplayer/spectate.c) follows a player, and the camera height button's
// cycle (features/profile/native_settings.c) steps into a plugin's camera. No game address here. Game thread only.
#include "features/plugins/host.h"
extern "C" {
#include "core/config.h"
#include "features/multiplayer/spectate.h"
#include "features/online/online.h"
#include "features/plugins/plugins.h"
#include "features/skater/freecam.h"
#include "runtime/client_tick.h"
unsigned long elapsed_ms(void);
}
#include <atomic>
#include <charconv>
#include <cmath>

namespace plug {
namespace {
using Vec3 = float[3];
Plugin *g_holder, *g_follower, *g_free_owner, *g_pad_owner, *g_cycler;
unsigned long g_cycle_at;

// first_person_cycle.h PluginLink: the cycler's flags, published each time it calls camera.cycle, read by the height
// write (native_settings.c, on the thread that handles the button), which leaves the step it asks for in g_request.
enum : std::uint8_t { flag_enabled = 1, flag_on = 2, flag_can_enter = 4 };
std::atomic<std::uint8_t> g_flags, g_request; // g_request: 0 none, 1 enter, 2 leave
std::atomic<unsigned long> g_published;

std::string holder_text(const Plugin *p, const char *what) { return p->id + what; }

// set_camera: the plugin holds the camera; the Freecam shows the pose.
int set_camera(lua_State *L, Plugin &p, const float pose[16], float fov) {
    if (g_holder && g_holder != &p) return result(L, holder_text(g_holder, " has the camera"));
    if (g_follower && g_follower != &p) return result(L, holder_text(g_follower, " is following a player with it"));
    if (!cfg_enabled("freecam")) return result(L, "the free camera is off (freecam=0)");
    if (!rs_freecam_pose(pose, fov)) return result(L, "the camera's pose is not a rotation");
    g_holder = &p;
    rs_freecam_request(1);
    return result(L, "");
}

void release_camera(Plugin &p);

void follow(Plugin &p, int slot) { // -1 stops
    if (slot < 0) {
        if (g_follower == &p) {
            spectate_request(-1);
            g_follower = nullptr;
        }
        return;
    }
    if (g_holder == &p) release_camera(p);
    g_follower = &p;
    spectate_request(slot);
}

void release_camera(Plugin &p) {
    if (g_follower == &p) follow(p, -1);
    if (g_holder != &p) return;
    g_holder = nullptr;
    rs_freecam_pose(nullptr, 0);
    if (!g_free_owner && spectate_slot() < 0) rs_freecam_request(0);
}

float fov_at(lua_State *L, int index) {
    const double fov = luaL_optnumber(L, index, 0);
    if (!(fov == 0 || (fov >= 10 && fov <= 150))) luaL_argerror(L, index, "a field of view is 10 to 150 degrees (0 or none: the camera's own)");
    return static_cast<float>(fov);
}

// look(position, target, fov): the view from position towards target.
int camera_look(lua_State *L) {
    auto &p = plugin_of(L);
    need(L, p, "camera", "reskate.camera.look");
    Vec3 eye, target;
    position_of(L, 1, "the camera's position", eye);
    position_of(L, 2, "what the camera looks at", target);
    const float fov = fov_at(L, 3);
    float back[3] = {eye[0] - target[0], eye[1] - target[1], eye[2] - target[2]};
    const float length = std::sqrt(back[0] * back[0] + back[1] * back[1] + back[2] * back[2]);
    if (!(length > 0.01f)) luaL_error(L, "the camera's position and what it looks at are the same point");
    for (auto &v : back) v /= length;
    float right[3] = {back[2], 0, -back[0]};
    const float flat = std::sqrt(right[0] * right[0] + right[2] * right[2]);
    if (flat > 0.001f) {
        right[0] /= flat;
        right[2] /= flat;
    } else right[0] = 1, right[2] = 0; // straight up or down
    const float up[3] = {back[1] * right[2] - back[2] * right[1], back[2] * right[0] - back[0] * right[2], back[0] * right[1] - back[1] * right[0]};
    const float pose[16] = {right[0], right[1], right[2], 0, up[0], up[1], up[2], 0, back[0], back[1], back[2], 0, eye[0], eye[1], eye[2], 1};
    return set_camera(L, p, pose, fov);
}

// set(position, forward, up, fov): the view from position along forward, `up` giving its roll.
int camera_set(lua_State *L) {
    auto &p = plugin_of(L);
    need(L, p, "camera", "reskate.camera.set");
    Vec3 eye, forward, up_hint;
    position_of(L, 1, "the camera's position", eye);
    position_of(L, 2, "the camera's forward", forward);
    position_of(L, 3, "the camera's up", up_hint);
    const float fov = fov_at(L, 4);
    const auto length = [](const float *v) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); };
    const auto cross = [](const float *a, const float *b, float *o) {
        o[0] = a[1] * b[2] - a[2] * b[1], o[1] = a[2] * b[0] - a[0] * b[2], o[2] = a[0] * b[1] - a[1] * b[0];
    };
    float back[3] = {-forward[0], -forward[1], -forward[2]}, right[3], up[3];
    const float lb = length(back);
    if (!(lb > 1e-4f)) luaL_error(L, "the camera's forward has no length");
    for (auto &v : back) v /= lb;
    cross(up_hint, back, right);
    const float lr = length(right);
    if (!(lr > 1e-4f)) luaL_error(L, "the camera's up is along its forward");
    for (auto &v : right) v /= lr;
    cross(back, right, up);
    const float pose[16] = {right[0], right[1], right[2], 0, up[0], up[1], up[2], 0, back[0], back[1], back[2], 0, eye[0], eye[1], eye[2], 1};
    return set_camera(L, p, pose, fov);
}

// plugin_api.cpp player_id: a player's id as a decimal string, a number, or a table with `id` (OrbiSkate: the account id).
std::uint64_t player_id(lua_State *L, int index, const char *problem) {
    index = lua_absindex(L, index);
    const bool table = lua_istable(L, index);
    if (table) lua_getfield(L, index, "id");
    const int at = table ? lua_gettop(L) : index;
    std::uint64_t id = 0;
    bool valid = false;
    if (lua_type(L, at) == LUA_TNUMBER) {
        const double value = lua_tonumber(L, at);
        valid = value > 0 && value < 9007199254740992.0 && value == std::floor(value);
        id = valid ? static_cast<std::uint64_t>(value) : 0;
    } else if (lua_type(L, at) == LUA_TSTRING) {
        std::size_t length = 0;
        const char *text = lua_tolstring(L, at, &length);
        const auto [end, error] = std::from_chars(text, text + length, id);
        valid = error == std::errc{} && end == text + length && id != 0;
    }
    if (table) lua_pop(L, 1);
    if (!valid) luaL_argerror(L, index, problem);
    return id;
}

// follow(player): the camera behind a player of the session (spectate); nil stops.
int camera_follow(lua_State *L) {
    auto &p = plugin_of(L);
    need(L, p, "camera", "reskate.camera.follow");
    if (!within(p, "control", 20, 1000)) return result(L, "asked more than 20 times in a second");
    const std::uint64_t player = lua_isnoneornil(L, 1) ? 0 : player_id(L, 1, "not a player");
    if (g_holder && g_holder != &p) return result(L, holder_text(g_holder, " has the camera"));
    if (!player) {
        follow(p, -1);
        return result(L, "");
    }
    if (online_slot() < 0) return result(L, "not in a session");
    if (!cfg_enabled("freecam")) return result(L, "the free camera is off (freecam=0)");
    OnlineMember m[ONLINE_MEMBERS_MAX];
    const int count = online_members(m, ONLINE_MEMBERS_MAX);
    for (int i = 0; i < count; ++i)
        if (m[i].account_id == player && m[i].slot != online_slot()) {
            follow(p, m[i].slot);
            return result(L, "");
        }
    return result(L, "no other player of the session has that id");
}

int camera_release(lua_State *L) {
    auto &p = plugin_of(L);
    need(L, p, "camera", "reskate.camera.release");
    release_camera(p);
    return 0;
}

// held(): true while the plugin's camera (or the player it follows) is what the game shows, else false and why.
int camera_held(lua_State *L) {
    auto &p = plugin_of(L);
    need(L, p, "camera", "reskate.camera.held");
    if (g_follower == &p) return result(L, spectate_slot() >= 0 && rs_freecam_active() ? "" : "Spectate is starting");
    if (g_holder != &p) return result(L, "it does not hold the camera");
    if (spectate_slot() >= 0) return result(L, "Spectate has the camera");
    if (rs_freecam_active() && rs_freecam_posed()) return result(L, "");
    return result(L, std::string("waiting for the game's camera (freecam: ") + rs_freecam_status() + ")");
}

// cycle(state): the plugin's camera as a step of the camera height button's cycle: nil (out of it), "ready" (in it,
// off) or "active" (in it, on). For 300 ms, so every tick.
int camera_cycle(lua_State *L) {
    auto &p = plugin_of(L);
    need(L, p, "camera", "reskate.camera.cycle");
    int state = 0; // out
    if (!lua_isnoneornil(L, 1)) {
        const std::string s = luaL_checkstring(L, 1);
        if (s == "ready") state = 1;
        else if (s == "active") state = 2;
        else luaL_argerror(L, 1, "a camera's place in the cycle is nil, \"ready\" or \"active\"");
    }
    const unsigned long now = elapsed_ms();
    if (g_cycler && g_cycler != &p && now < g_cycle_at + 300)
        return result(L, state == 0 ? "" : holder_text(g_cycler, " is in the camera cycle"));
    if (state == 0) {
        if (g_cycler == &p) {
            g_flags.store(0, std::memory_order_release);
            g_cycler = nullptr;
        }
        return result(L, "");
    }
    if (g_cycler != &p) g_request.store(0, std::memory_order_release); // (a step asked of another plugin)
    g_cycler = &p;
    g_cycle_at = now;
    g_flags.store(flag_enabled | (state == 2 ? flag_on : flag_can_enter), std::memory_order_release);
    g_published.store(now, std::memory_order_release);
    return result(L, "");
}

int camera_get(lua_State *L) {
    need(L, plugin_of(L), "camera", "reskate.camera.get");
    float m[16];
    const uint64_t client = g_client;
    const float fov = client ? rs_view_fov(client) : 0;
    if (!client || !(fov > 1 && fov < 175) || !rs_view_pose(client, m)) {
        lua_pushnil(L);
        return 1;
    }
    const float position[3] = {m[12], m[13], m[14]}, forward[3] = {-m[8], -m[9], -m[10]};
    lua_createtable(L, 0, 6);
    push_vector(L, position);
    lua_setfield(L, -2, "position");
    push_vector(L, forward);
    lua_setfield(L, -2, "forward");
    push_vector(L, m);
    lua_setfield(L, -2, "right");
    push_vector(L, m + 4);
    lua_setfield(L, -2, "up");
    lua_pushnumber(L, fov);
    lua_setfield(L, -2, "fov");
    lua_pushboolean(L, rs_freecam_active() && !rs_freecam_posed() && spectate_slot() < 0); // the player's Freecam
    lua_setfield(L, -2, "free");
    return 1;
}

// free(on): the Freecam (plugin_game_runtime.cpp free_camera: the last plugin to turn it on owns it; another's off is ignored).
int camera_free(lua_State *L) {
    auto &p = permitted(L, "camera", "reskate.camera.free");
    const bool on = lua_toboolean(L, 1);
    if (on) {
        if (!cfg_enabled("freecam")) return result(L, "the free camera is off (freecam=0)");
        g_free_owner = &p;
    } else if (g_free_owner != &p) return result(L, "");
    else g_free_owner = nullptr;
    rs_freecam_request(on);
    return result(L, "");
}

// pad_flight(on): the Freecam's height on the bumpers (R1 / L1), the triggers left to the plugin. Held by one plugin.
int camera_pad_flight(lua_State *L) {
    auto &p = permitted(L, "camera", "reskate.camera.pad_flight");
    const bool on = lua_toboolean(L, 1);
    if (on) {
        if (g_pad_owner && g_pad_owner != &p) return result(L, holder_text(g_pad_owner, " flies the camera from the pad"));
        g_pad_owner = &p;
    } else if (g_pad_owner != &p) return result(L, "");
    else g_pad_owner = nullptr;
    rs_freecam_set_bumpers(on);
    return result(L, "");
}
} // namespace

void install_camera(lua_State *L) {
    add_functions(L, "camera", {{"look", camera_look}, {"set", camera_set}, {"follow", camera_follow}, {"release", camera_release},
                                {"held", camera_held}, {"get", camera_get}, {"cycle", camera_cycle}, {"free", camera_free},
                                {"pad_flight", camera_pad_flight}});
}

// Each tick: what a stopped plugin held is given back (plugin_game_runtime.cpp remove_plugin), then the cycle's step
// is told to the plugin in it (plugin_host.cpp take_camera_cycle).
void camera_tick() {
    for (Plugin *p : {g_holder, g_follower, g_free_owner, g_pad_owner, g_cycler}) {
        if (!p || p->running) continue;
        release_camera(*p);
        if (g_free_owner == p) {
            g_free_owner = nullptr;
            rs_freecam_request(0);
        }
        if (g_pad_owner == p) {
            g_pad_owner = nullptr;
            rs_freecam_set_bumpers(0);
        }
        if (g_cycler == p) {
            g_flags.store(0, std::memory_order_release);
            g_cycler = nullptr;
        }
    }
    const auto step = g_request.exchange(0, std::memory_order_acq_rel);
    if (step && g_cycler && elapsed_ms() < g_cycle_at + 300) fire(*g_cycler, "camera_cycle", {step == 1 ? "enter" : "leave"});
}
} // namespace plug

// first_person_cycle.h's plugin flags, as the height write reads them: 0 no plugin camera in the cycle, 1 in it and off
// (it can enter), 2 in it and on. Stale after 250 ms (cycle_flags_lifetime_ms). Any thread.
extern "C" int rs_plugin_camera_cycle(void) {
    const unsigned long now = elapsed_ms(), published = plug::g_published.load(std::memory_order_acquire);
    const auto flags = plug::g_flags.load(std::memory_order_acquire);
    if (now < published || now - published > 250 || !(flags & plug::flag_enabled)) return 0;
    return flags & plug::flag_on ? 2 : flags & plug::flag_can_enter ? 1 : 0;
}

extern "C" void rs_plugin_camera_cycle_step(int enter) { plug::g_request.store(enter ? 1 : 2, std::memory_order_release); }
