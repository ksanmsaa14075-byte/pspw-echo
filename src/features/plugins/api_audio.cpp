// SPDX-License-Identifier: GPL-3.0-or-later
// reskate.audio (plugin_api_world.cpp audio_*, plugin_sound.cpp) and reskate.voice.set_volume.
//
// ReSkate plays a plugin's sounds through the game's positioned voice sound; that path is not found in 1.29
// (notes/re/multiplayer_remote_audio.md). Here they are mixed into a system audio port (sceAudioOut, 48 kHz mono) on a
// thread of the plugin's own, as voice.c mixes the players' voices: no game function, no game address. The Lua calls and
// audio_tick (game thread) edit the sounds under a lock and set each one's volume from where it is; the thread mixes
// them. The WAVE decoder and the motor are ReSkate's own (plugin_wave.cpp, motor_synth.h), built from the submodule.
// ponytail: mono, no panning, no echo of the level, the game's own sound volume not applied; the ear is the free camera
// when it flies, else the skater (the game camera is not read). Upgrade with a camera transform address.
// audio.play_ui stays a stub: the game's menu sounds have no 1.29 address.
#include "features/plugins/host.h"
#include "modmerge/vfs/io.h"
#include "../../../reference/ReSkate/Extension/Plugins/plugin_wave.h"
#include "../../../reference/ReSkate/Extension/Skater/motor_synth.h"
extern "C" {
#include "features/multiplayer/voice.h"
#include "features/online/online.h"
#include "features/skater/freecam.h"
#include "features/skater/skater_api.h"
#include <orbis/AudioOut.h>
int rs_thread_start(void *(*fn)(void *), void *arg, unsigned long stack, const char *name);
void rs_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int sceKernelUsleep(unsigned int us);
int scePthreadYield(void);
}
#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>

namespace plug {
namespace {
using dingosdk::plugins::Wave;
constexpr std::size_t kMostEach = 128, kMostAll = 256; // plugin_sound.cpp most_each, most_all
constexpr std::size_t kSounds = 256;                   // plugin_vm.h Limits::sounds
// ponytail: ReSkate holds 128 MB of waves a plugin; the plugins' heap here is 96 MiB in all. Raise it with the heap.
constexpr std::size_t kSoundBytes = 16u << 20;
constexpr std::size_t kFileBytes = 8u << 20; // read_package_file's cap in wave_at
constexpr unsigned kGrain = 256;             // samples a sceAudioOutOutput (5.3 ms)

struct Sound {
    const Plugin *owner = nullptr;
    std::shared_ptr<const Wave> wave; // empty: the motor
    float volume = 1, pitch = 1, range = 40, throttle = 0, speed = 0;
    bool loop = false, listener = false, placed = false;
    float at[3]{};
    float gain = 0;  // set on the game thread from where it is
    float heard = 0; // the thread's: the gain its last samples were made at, the next ramp from it
    double cursor = 0;
    bool ended = false;
    dingosdk::audio::MotorSynth synth{static_cast<int>(dingosdk::plugins::wave_rate)};
};

// A plugin's waves (ReSkate Plugin::waves_), its per-second counts (plugin_api.cpp within) and its preloads' callbacks.
struct Held {
    struct Cached {
        std::shared_ptr<const Wave> wave;
        std::uint64_t played;
    };
    std::map<std::string, Cached> waves;
    std::size_t bytes = 0;
    std::uint64_t plays = 0;
    double second = 0, voice_second = 0;
    int starts = 0, voices = 0;
    struct Done {
        int callback;
        std::string why;
    };
    std::vector<Done> done;
};

std::atomic_flag g_lock = ATOMIC_FLAG_INIT;
struct Lock {
    Lock() {
        while (g_lock.test_and_set(std::memory_order_acquire)) scePthreadYield();
    }
    ~Lock() { g_lock.clear(std::memory_order_release); }
};
std::map<std::uint64_t, Sound> g_sounds; // under g_lock
std::uint64_t g_next = 1;
std::map<const Plugin *, Held> g_held; // game thread only
bool g_in_level = false, g_started = false;
float g_ear[3]{}, g_skater[3]{};
bool g_have_skater = false;

bool within(double &second, int &count, int most) {
    const double now = now_ms();
    if (now - second >= 1000) second = now, count = 0;
    return ++count <= most;
}

std::string checked_text(lua_State *L, int index, std::size_t most, const char *what) {
    std::size_t length = 0;
    const char *text = luaL_checklstring(L, index, &length);
    if (length > most) luaL_error(L, "%s is longer than %d characters", what, static_cast<int>(most));
    return {text, length};
}

float gain_of(const Sound &s) {
    const float *at = s.listener ? g_ear : s.placed ? s.at : g_have_skater ? g_skater : g_ear;
    const float x = at[0] - g_ear[0], y = at[1] - g_ear[1], z = at[2] - g_ear[2];
    const float fall = std::clamp(1.0f - std::sqrt(x * x + y * y + z * z) / std::max(s.range, 1.0f), 0.0f, 1.0f);
    return std::clamp(s.volume, 0.0f, 1.0f) * fall * fall;
}

// --- the mixer thread -------------------------------------------------------------------------------------------------
// One grain of every sound, each ramped from the gain it was last heard at to its gain now. A wave that plays out is
// marked ended; the game thread lets go of it (its memory is freed there, not here).
void mix(std::int16_t *out) {
    float sum[kGrain]{};
    std::int16_t block[kGrain];
    for (auto &[id, s] : g_sounds) {
        if (s.ended) continue;
        unsigned made = 0;
        if (!s.wave) {
            s.synth.render(block, kGrain, s.throttle, s.speed, 1.0f, s.pitch);
            made = kGrain;
        } else {
            // plugin_sound.cpp tick: the wave at its pitch, read faster or slower, between its samples.
            const auto &samples = s.wave->samples;
            const double step = std::clamp(static_cast<double>(s.pitch), 0.25, 4.0);
            for (; made < kGrain && !samples.empty(); ++made) {
                if (s.cursor >= static_cast<double>(samples.size() - 1)) {
                    if (!s.loop) break;
                    s.cursor = std::fmod(s.cursor, static_cast<double>(samples.size()));
                }
                const auto i = static_cast<std::size_t>(s.cursor);
                const auto f = static_cast<float>(s.cursor - static_cast<double>(i));
                const float a = samples[i], b = samples[std::min(i + 1, samples.size() - 1)];
                block[made] = static_cast<std::int16_t>(a + (b - a) * f);
                s.cursor += step;
            }
            if (made < kGrain) s.ended = true;
        }
        for (unsigned n = 0; n < made; ++n) sum[n] += block[n] * (s.heard + (s.gain - s.heard) * static_cast<float>(n + 1) / kGrain);
        s.heard = s.gain;
    }
    for (unsigned n = 0; n < kGrain; ++n) out[n] = static_cast<std::int16_t>(std::clamp(sum[n], -32768.0f, 32767.0f));
}

void *mixer(void *) {
    std::int32_t port = -1, failed = 0;
    std::int16_t out[kGrain];
    for (;;) {
        bool any;
        {
            Lock lock;
            any = !g_sounds.empty();
            if (any) mix(out);
        }
        if (!any) {
            if (port >= 0) sceAudioOutClose(port), port = -1;
            sceKernelUsleep(10000);
            continue;
        }
        if (port < 0) {
            port = sceAudioOutOpen(255 /* system user */, ORBIS_AUDIO_OUT_PORT_TYPE_MAIN, 0, kGrain, dingosdk::plugins::wave_rate,
                                   ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_MONO);
            if (port < 0) {
                if (failed != port) rs_log("OrbiSkate: plugins: no audio port for the plugins' sounds (sceAudioOutOpen 0x%08x)", (unsigned)port);
                failed = port;
                sceKernelUsleep(1000000);
                continue;
            }
            failed = 0;
        }
        if (sceAudioOutOutput(port, out) < 0) sceAudioOutClose(port), port = -1; // blocks until the last grain played: paces it
    }
    return nullptr;
}

// --- waves (plugin_api_world.cpp wave_at, hold_wave) ------------------------------------------------------------------
std::size_t wave_bytes(const Wave &w) { return w.samples.size() * sizeof(std::int16_t); }

// The wave into the plugin's own, letting go of the one played longest ago that no sound plays; empty, or why not.
std::string hold_wave(Held &h, const std::string &path, const std::shared_ptr<const Wave> &wave) {
    const auto size = wave_bytes(*wave);
    while (h.waves.size() >= kSounds || h.bytes + size > kSoundBytes) {
        // A playing sound holds its own reference; references are only taken and dropped on the game thread.
        auto oldest = h.waves.end();
        for (auto it = h.waves.begin(); it != h.waves.end(); ++it)
            if (it->second.wave.use_count() == 1 && (oldest == h.waves.end() || it->second.played < oldest->second.played)) oldest = it;
        if (oldest == h.waves.end())
            return "a plugin holds at most " + std::to_string(kSounds) + " different sounds (" + std::to_string(kSoundBytes >> 20) +
                   " MB) at once, and all it holds are playing";
        h.bytes -= std::min(h.bytes, wave_bytes(*oldest->second.wave));
        h.waves.erase(oldest);
    }
    h.bytes += size;
    h.waves[path] = {wave, ++h.plays};
    return {};
}

// The sound file of the plugin's own package, decoded; empty and why. The time it takes does not count against the
// plugin's call (ReSkate Plugin::Untimed).
std::shared_ptr<const Wave> read_wave(Plugin &p, const std::string &file, std::string &error) {
    const double from = now_ms();
    std::shared_ptr<const Wave> wave;
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    if (ec) error = "it cannot be read: not found";
    else if (!size) error = "it cannot be read: it is empty";
    else if (size > kFileBytes) error = "it cannot be read: it is larger than 8 MB";
    else {
        try {
            const auto bytes = mm::read_file(file);
            if ((wave = dingosdk::plugins::decode_wave({reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()}, 30, error)) == nullptr)
                error = "it cannot be played: " + error;
        } catch (const std::exception &e) {
            error = std::string("it cannot be read: ") + e.what();
        }
    }
    p.deadline += now_ms() - from;
    return wave;
}

std::string package_file(lua_State *L, const std::string &path, Plugin &p) {
    const auto relative = safe_relative_path(path);
    if (relative.empty()) luaL_error(L, "\"%s\" is not a path inside the plugin's package (use / between folders, no ..)", path.c_str());
    return p.directory + "/" + relative;
}

std::shared_ptr<const Wave> wave_at(lua_State *L, Plugin &p, const std::string &path) {
    auto &h = g_held[&p];
    if (const auto found = h.waves.find(path); found != h.waves.end()) {
        found->second.played = ++h.plays;
        return found->second.wave;
    }
    std::string error;
    const auto wave = read_wave(p, package_file(L, path, p), error);
    if (!wave) luaL_error(L, "the sound %s %s", path.c_str(), error.c_str());
    if (const auto why = hold_wave(h, path, wave); !why.empty()) luaL_error(L, "%s", why.c_str());
    return wave;
}

// --- reskate.audio ----------------------------------------------------------------------------------------------------
// plugin_api_world.cpp sound_options: volume, pitch, range, throttle, speed, loop (at the start only), position (a vector,
// "skater", or "listener").
void sound_options(lua_State *L, int index, Sound &s, bool start) {
    if (lua_isnoneornil(L, index)) return;
    luaL_checktype(L, index, LUA_TTABLE);
    const auto number = [&](const char *name, float least, float most, float &field) {
        lua_getfield(L, index, name);
        if (!lua_isnil(L, -1)) {
            const double v = luaL_checknumber(L, -1);
            if (!(v >= least && v <= most)) luaL_error(L, "%s is %g to %g", name, static_cast<double>(least), static_cast<double>(most));
            field = static_cast<float>(v);
        }
        lua_pop(L, 1);
    };
    number("volume", 0, 1, s.volume);
    number("pitch", 0.25f, 4, s.pitch);
    number("range", 1, 500, s.range);
    number("throttle", 0, 1, s.throttle);
    number("speed", 0, 200, s.speed);
    if (start) {
        lua_getfield(L, index, "loop");
        s.loop = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
    }
    lua_getfield(L, index, "position");
    if (!lua_isnil(L, -1)) {
        const char *word = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
        s.listener = !strcmp(word, "listener");
        s.placed = !s.listener && strcmp(word, "skater");
        if (s.placed) position_of(L, lua_gettop(L), "a sound's position", s.at);
    }
    lua_pop(L, 1);
}

std::uint64_t sound_id(lua_State *L, int index) {
    const double id = luaL_checknumber(L, index);
    if (!(id >= 1 && id < 9007199254740992.0) || id != std::floor(id)) luaL_argerror(L, index, "not a sound's id");
    return static_cast<std::uint64_t>(id);
}

// play(path or "motor", options): a sound where it is, or at the skater; its id, or false and why.
int api_audio_play(lua_State *L) {
    auto &p = plugin_of(L);
    need(L, p, "audio", "reskate.audio.play");
    const auto what = checked_text(L, 1, 200, "a sound");
    Sound s;
    s.owner = &p;
    if (what != "motor") s.wave = wave_at(L, p, what);
    sound_options(L, 2, s, true);
    auto &h = g_held[&p];
    if (!within(h.second, h.starts, 60)) return result(L, "more than 60 sounds in a second");
    s.gain = gain_of(s);
    s.heard = s.wave ? s.gain : 0; // a recording starts at its own volume; the motor comes up from silence
    std::uint64_t id = 0;
    {
        Lock lock;
        std::size_t mine = 0;
        for (const auto &[n, o] : g_sounds) mine += o.owner == &p && !o.ended;
        if (g_in_level && mine < kMostEach && g_sounds.size() < kMostAll) g_sounds.emplace(id = g_next++, std::move(s));
    }
    if (!id) return result(L, "it plays 128 sounds already, or there is no level");
    if (!g_started) {
        g_started = true;
        if (!rs_thread_start(mixer, nullptr, 64 * 1024, "OrbiSkateSounds")) rs_log("OrbiSkate: plugins: the sound thread did not start");
    }
    lua_pushnumber(L, static_cast<double>(id));
    return 1;
}

// set(id, options): true when the sound plays and was changed. The options are checked even for one that has ended.
int api_audio_set(lua_State *L) {
    auto &p = plugin_of(L);
    need(L, p, "audio", "reskate.audio.set");
    const auto id = sound_id(L, 1);
    Sound c; // what it is now, changed by the options outside the lock (a Lua error leaves it as it was)
    {
        Lock lock;
        if (const auto it = g_sounds.find(id); it != g_sounds.end() && it->second.owner == &p && !it->second.ended) c = it->second;
    }
    sound_options(L, 2, c, false);
    c.gain = gain_of(c);
    bool found = false;
    {
        Lock lock;
        if (const auto it = g_sounds.find(id); (found = it != g_sounds.end() && it->second.owner == &p && !it->second.ended)) {
            auto &s = it->second;
            s.volume = c.volume, s.pitch = c.pitch, s.range = c.range, s.throttle = c.throttle, s.speed = c.speed;
            s.listener = c.listener, s.placed = c.placed, s.gain = c.gain;
            std::copy(c.at, c.at + 3, s.at);
        }
    }
    lua_pushboolean(L, found);
    return 1;
}

int api_audio_stop(lua_State *L) {
    auto &p = plugin_of(L);
    need(L, p, "audio", "reskate.audio.stop");
    const auto id = sound_id(L, 1);
    Lock lock;
    if (const auto it = g_sounds.find(id); it != g_sounds.end() && it->second.owner == &p) it->second.ended = true;
    return 0;
}

int api_audio_playing(lua_State *L) {
    auto &p = plugin_of(L);
    need(L, p, "audio", "reskate.audio.playing");
    const auto id = sound_id(L, 1);
    Lock lock;
    const auto it = g_sounds.find(id);
    lua_pushboolean(L, it != g_sounds.end() && it->second.owner == &p && !it->second.ended);
    return 1;
}

// preload(path, fn): the sound of the plugin's own package read and held, so play finds it; fn(ok, why) comes in a later
// tick. ponytail: read here, in the call (ReSkate reads on a thread of its own and allows 8 at once); a thread when a
// large file stalls a tick.
int api_audio_preload(lua_State *L) {
    auto &p = plugin_of(L);
    need(L, p, "audio", "reskate.audio.preload");
    const auto path = checked_text(L, 1, 200, "a sound");
    if (!lua_isnoneornil(L, 2)) luaL_checktype(L, 2, LUA_TFUNCTION);
    if (path == "motor") luaL_error(L, "%s: only a file in the plugin's own package is preloaded", path.c_str());
    const auto file = package_file(L, path, p);
    auto &h = g_held[&p];
    std::string why;
    if (!h.waves.count(path)) {
        if (const auto wave = read_wave(p, file, why)) why = hold_wave(h, path, wave);
    }
    if (!lua_isnoneornil(L, 2)) {
        lua_pushvalue(L, 2);
        h.done.push_back({lua_ref(L, -1), why});
        lua_pop(L, 1);
    }
    lua_pushboolean(L, 1);
    return 1;
}

// --- reskate.voice.set_volume (plugin_api_world.cpp voice_volume, plugin_game_runtime.cpp) ------------------------------
// plugin_api.cpp player_id: a player's id, as a decimal string, a number or a table with an id; here an account id.
std::uint64_t player_id(lua_State *L, int index, const char *problem) {
    index = lua_absindex(L, index);
    const bool table = lua_istable(L, index);
    if (table) lua_getfield(L, index, "id");
    const int at = table ? lua_gettop(L) : index;
    std::uint64_t id = 0;
    bool valid = false;
    if (lua_type(L, at) == LUA_TNUMBER) {
        const double value = lua_tonumber(L, at);
        if (!(value >= 0 && value < 9007199254740992.0) || value != std::floor(value))
            luaL_argerror(L, index, "a player's id is a string: a number cannot hold one exactly");
        id = static_cast<std::uint64_t>(value);
        valid = id != 0;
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

// volume 0 (muted) to 10, 1 as the game has it. ponytail: voice.c holds a player at 0..200 %, so above 2 is 2.
int api_voice_set_volume(lua_State *L) {
    auto &p = plugin_of(L);
    need(L, p, "voice.control", "reskate.voice.set_volume");
    const auto player = player_id(L, 1, "not a player");
    const double volume = luaL_checknumber(L, 2);
    if (!(volume >= 0 && volume <= 10)) luaL_argerror(L, 2, "a volume is 0 (muted) to 10");
    auto &h = g_held[&p];
    if (!within(h.voice_second, h.voices, 10)) return result(L, "more than 10 changes in a second");
    if (online_slot() < 0) return result(L, "not in a session");
    OnlineMember m[ONLINE_MEMBERS_MAX];
    const int count = online_members(m, ONLINE_MEMBERS_MAX);
    for (int i = 0; i < count; ++i)
        if (m[i].account_id == player) {
            if (m[i].slot == online_slot()) return result(L, "that is this player");
            voice_peer_mute_set(m[i].slot, volume <= 0);
            if (volume > 0) voice_peer_volume_set(m[i].slot, static_cast<int>(std::lround(std::min(volume, 2.0) * 100)));
            return result(L, "");
        }
    return result(L, "no such player in the session");
}
} // namespace

// Each tick, on the game thread: the ear and each sound's volume from where it is; the sounds of a stopped plugin, and
// every sound out of a level, end (plugin_sound.cpp tick); ended ones are let go of; preloads' callbacks come.
void audio_tick() {
    g_in_level = !current_level().empty();
    g_have_skater = rs_skater_position(g_skater) != 0;
    if (g_have_skater) g_skater[1] += 0.3f; // plugin_sound.cpp: a sound "at the skater" is 0.3 m above its root
    bool ear = rs_freecam_position(g_ear) != 0;
    if (!ear && g_have_skater) std::copy(g_skater, g_skater + 3, g_ear), ear = true;
    std::vector<std::shared_ptr<const Wave>> gone; // freed after the lock
    {
        Lock lock;
        for (auto it = g_sounds.begin(); it != g_sounds.end();) {
            auto &s = it->second;
            if (!g_in_level || !s.owner->running) s.ended = true;
            if (s.ended) {
                gone.push_back(std::move(s.wave));
                it = g_sounds.erase(it);
                continue;
            }
            if (ear) s.gain = gain_of(s);
            ++it;
        }
    }
    for (auto &[plugin, h] : g_held) {
        if (!plugin->running) {
            h.waves.clear(), h.bytes = 0, h.done.clear(); // its VM is closed: its refs went with it
            continue;
        }
        const auto done = std::move(h.done);
        h.done.clear();
        for (const auto &d : done) {
            auto &p = *const_cast<Plugin *>(plugin);
            if (!p.running) break;
            lua_getref(p.L, d.callback);
            lua_unref(p.L, d.callback);
            lua_pushboolean(p.L, d.why.empty());
            if (d.why.empty()) lua_pushnil(p.L);
            else lua_pushlstring(p.L, d.why.data(), d.why.size());
            call(p, 2, "its preload callback");
        }
    }
}

void install_audio(lua_State *L) {
    add_functions(L, "audio", {{"play", api_audio_play}, {"set", api_audio_set}, {"stop", api_audio_stop}, {"playing", api_audio_playing},
                               {"preload", api_audio_preload}});
    add_functions(L, "voice", {{"set_volume", api_voice_set_volume}});
}
} // namespace plug
