// SPDX-License-Identifier: GPL-3.0-or-later
// The game, for ReSkate's plugin host on the console (Extension/Plugins/plugin_game.h Game): what OrbiSkate's features
// can do, as ReSkate's plugin_game_runtime.cpp does it on PC. A call OrbiSkate cannot do keeps Game's own answer
// ("unavailable here"). No game address here: those are behind the features (src/build/ps4-<ver>/). Game thread
// (the client tick, where the host runs) unless said.
//
// The camera goes through OrbiSkate's Freecam (features/skater/freecam.c, a plugin's pose) and spectate
// (features/multiplayer/spectate.c, a player followed), and the camera height button's cycle (native_settings.c).
// The score line is drawn by OrbiSkate's overlay in its top-left pills (plugins_score_rows), not in skate.'s score HUD.
// Sounds are mixed into a system audio port (sceAudioOut, 48 kHz mono) on a thread of their own, as voice.c mixes the
// players' voices: ReSkate's positioned game voice has no 1.29 address (notes/re/multiplayer_remote_audio.md).
// ponytail: mono, no panning, no echo of the level; the ear is the free camera when it flies, else the skater.
#include "Extension/Plugins/plugin_game.h"
#include "Extension/Plugins/plugin_wave.h"
#include "Extension/Skater/motor_synth.h"
#include "Engine/Game/Skater/skater_body.h"
extern "C" {
#include "core/config.h"
#include "features/multiplayer/spectate.h"
#include "features/multiplayer/voice.h"
#include "features/online/chat.h"
#include "features/online/online.h"
#include "features/plugins/plugins.h"
#include "features/profile/hub.h"
#include "features/skater/freecam.h"
#include "features/skater/hud_corner.h"
#include "features/skater/physics_steps.h"
#include "features/skater/score_hud.h"
#include "features/skater/skater_api.h"
#include "features/world/time_of_day.h"
#include "runtime/client_tick.h"
#include <orbis/AudioOut.h>
unsigned long elapsed_ms(void);
int rs_thread_start(void *(*fn)(void *), void *arg, unsigned long stack, const char *name);
void rs_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int sceKernelUsleep(unsigned int us);
int scePthreadYield(void);
}
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <set>

namespace dp = dingosdk::plugins;
static_assert(RS_STEP_BODIES == dingosdk::skater_body::count);

namespace {
// --- sounds (plugin_sound.cpp) ---------------------------------------------------------------------------------------
constexpr std::size_t kMostEach = 128, kMostAll = 256; // plugin_sound.cpp most_each, most_all
constexpr unsigned kGrain = 256;                       // samples a sceAudioOutOutput (5.3 ms)
// sceAudioOutOpen takes 48 kHz only (0x80260008 otherwise): waves are read at wave_rate / kOutRate a sample.
constexpr unsigned kOutRate = 48000;

struct Sound {
    std::string owner;
    std::shared_ptr<const dp::Wave> wave; // empty: the motor
    float volume = 1, pitch = 1, range = 40, throttle = 0, speed = 0;
    bool loop = false, listener = false;
    std::optional<dp::Vec3> at; // empty: at the skater
    float gain = 0;  // set on the game thread from where it is
    float heard = 0; // the mixer's: the gain its last samples were made at, the next ramp from it
    double cursor = 0;
    bool ended = false;
    dingosdk::audio::MotorSynth synth{static_cast<int>(kOutRate)};
};

std::atomic_flag g_lock = ATOMIC_FLAG_INIT;
struct Lock {
    Lock() {
        while (g_lock.test_and_set(std::memory_order_acquire)) scePthreadYield();
    }
    ~Lock() { g_lock.clear(std::memory_order_release); }
};
std::map<std::uint64_t, Sound> g_sounds; // under g_lock
std::uint64_t g_next_sound = 1;
bool g_in_level, g_mixer_started, g_have_skater;
dp::Vec3 g_ear{}, g_skater{};

float gain_of(const Sound &s) {
    const dp::Vec3 &at = s.listener ? g_ear : s.at ? *s.at : g_have_skater ? g_skater : g_ear;
    const float x = at[0] - g_ear[0], y = at[1] - g_ear[1], z = at[2] - g_ear[2];
    const float fall = std::clamp(1.0f - std::sqrt(x * x + y * y + z * z) / std::max(s.range, 1.0f), 0.0f, 1.0f);
    return std::clamp(s.volume, 0.0f, 1.0f) * fall * fall;
}

// One grain of every sound, each ramped from the gain it was last heard at to its gain now. A wave that plays out is
// marked ended; the game thread lets go of it (its memory is freed there, not here). Under g_lock.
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
            const double step = std::clamp(static_cast<double>(s.pitch), 0.25, 4.0) * dp::wave_rate / kOutRate;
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
            port = sceAudioOutOpen(255 /* system user */, ORBIS_AUDIO_OUT_PORT_TYPE_MAIN, 0, kGrain, kOutRate,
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

// --- the score line (score_line.h LineOwner, plugin_game_runtime.cpp score_line) ---------------------------------------
constexpr double kLeaseMs = 500, kGameHoldMs = 500;

// The overlay's rows ("value\tlabel" pills), written on the game thread, read on the overlay's.
char g_rows[2][48];
volatile int g_rows_lock;

void show(const dp::ScoreLine *line) {
    char rows[2][48]{};
    if (line) {
        int n = 0;
        if (!line->closed && !line->tricks.empty()) { // the widget draws the newest 3
            std::string text;
            for (auto i = line->tricks.size() > 3 ? line->tricks.size() - 3 : 0; i < line->tricks.size(); i++)
                text += (text.empty() ? "" : " + ") + line->tricks[i];
            std::size_t cut = std::min<std::size_t>(text.size(), sizeof(rows[0]) - sizeof("\tTRICKS"));
            while (cut < text.size() && (static_cast<unsigned char>(text[cut]) & 0xc0) == 0x80) cut--; // whole UTF-8 characters
            std::snprintf(rows[n++], sizeof(rows[0]), "%.*s\tTRICKS", static_cast<int>(cut), text.c_str());
        }
        if (line->closed) std::snprintf(rows[n], sizeof(rows[0]), "%.0f\tLINE", line->line);
        else if (line->line > 0) std::snprintf(rows[n], sizeof(rows[0]), "%.0f  x%g  LINE %.0f\tSCORE", line->points, line->multiplier, line->line);
        else std::snprintf(rows[n], sizeof(rows[0]), "%.0f  x%g\tSCORE", line->points, line->multiplier);
    }
    while (__sync_lock_test_and_set(&g_rows_lock, 1)) {}
    std::memcpy(g_rows, rows, sizeof(rows));
    __sync_lock_release(&g_rows_lock);
}

// --- the camera height button's cycle (first_person_cycle.h PluginLink) -----------------------------------------------
// The cycler's flags, published each time it calls camera.cycle, read by the height write (native_settings.c, on the
// thread that handles the button), which leaves the step it asks for in g_request (0 none, 1 enter, 2 leave).
enum : std::uint8_t { flag_enabled = 1, flag_on = 2, flag_can_enter = 4 };
std::atomic<std::uint8_t> g_flags, g_request;
std::atomic<unsigned long> g_published;

constexpr const char *kTimes[] = {"default", "morning", "noon", "afternoon", "evening", "night", "weatherday", "weathernight"};

bool in_level() { return rs_skater_map()[0] != 0; }

class Ps4Game final : public dp::Game {
public:
    // ---- world, skater, hud -----------------------------------------------------------------------------------------
    std::string time_of_day_now() override {
        const int now = rs_time_of_day();
        return in_level() && now >= 0 && now < static_cast<int>(std::size(kTimes)) ? kTimes[now] : "";
    }
    // Only the time of day ("tod"): OrbiSkate has the map's tod_<n> layers, not its controls or park.
    std::string set_environment(std::string_view kind, std::string_view key, std::string_view) override {
        if (kind != "tod") return dp::unavailable;
        const auto found = std::find_if(std::begin(kTimes), std::end(kTimes), [&](const char *t) { return key == t; });
        if (found == std::end(kTimes)) return "a time of day is default, morning, noon, afternoon, evening, night, weatherday or weathernight";
        if (!in_level()) return "no map is loaded";
        if (!rs_time_of_day_available()) return "this map has no time of day";
        rs_time_of_day_set(static_cast<int>(found - std::begin(kTimes)));
        return {};
    }
    // The state the no_bail hook saw (200/201 the air); none before it saw one.
    std::optional<std::uint32_t> physics_state() override {
        const auto state = rs_skater_physics_state();
        return state ? std::optional<std::uint32_t>(state) : std::nullopt;
    }
    // The skeleton response hook's steps (features/skater/physics_steps.c), as RealGame::take_physics_steps: touching bodies only.
    std::vector<dp::PhysicsStep> take_physics_steps() override {
        static RsPhysicsStep steps[64];
        std::vector<dp::PhysicsStep> out;
        const std::size_t n = rs_physics_steps_take(steps, std::size(steps));
        for (std::size_t k = 0; k < n; ++k) {
            const auto &s = steps[k];
            dp::PhysicsStep step{s.at, s.seconds, s.wipeout != 0, s.airborne != 0};
            if (s.has_ragdoll) step.ragdoll = s.ragdoll != 0;
            if (s.has_velocity) step.velocity = dp::Vec3{s.velocity[0], s.velocity[1], s.velocity[2]}, step.spin = s.spin;
            if (s.has_state) step.state = s.state;
            for (std::size_t i = 1; i < dingosdk::skater_body::count; ++i) {
                const auto &b = s.bodies[i];
                if (b.touching)
                    step.bodies.push_back({dingosdk::skater_body::names[i], b.impact, b.slide, b.board != 0, b.vehicle != 0, b.world != 0});
            }
            out.push_back(std::move(step));
        }
        return out;
    }
    // ReSkate's three boosts are OrbiSkate's boosts of the skater off the board, at the SKATER page's strengths.
    std::string control(std::string_view action) override {
        if (action == "noclip_on" || action == "noclip_off") {
            if (!rs_skater_noclip_ready()) return "noclip is unavailable (its hooks are off)";
            rs_skater_set_noclip(action == "noclip_on");
            return {};
        }
        if (action != "boost_forward" && action != "boost_up" && action != "boost_offboard") return dp::unavailable;
        float at[3];
        if (!rs_skater_position(at)) return "no skater";
        if (action == "boost_up") rs_skater_boost_now(0.0f, cfg_value("boost_up", 8.0f));
        else rs_skater_boost_now(cfg_value("boost_forward", 15.0f), 0.0f);
        return {};
    }
    // Hidden while any plugin asks (plugin_game_runtime.cpp hide_hud).
    void hide_hud(std::string_view plugin, bool hidden) override {
        if (hidden) hud_hiders_.emplace(plugin);
        else hud_hiders_.erase(std::string(plugin));
        apply_hud();
    }
    std::string hud_corner(std::string_view plugin, bool hidden) override {
        if (hidden) corner_.emplace(plugin);
        else corner_.erase(std::string(plugin));
        return {};
    }
    std::string score_line(std::string_view plugin, const std::optional<dp::ScoreLine> &line) override {
        const double now = elapsed_ms();
        if (!line) {
            if (line_owner_ == plugin) line_owner_.clear();
            return {};
        }
        if (const char *why = line_refusal()) {
            if (line_owner_ == plugin) line_owner_.clear(); // a refused line does not stay up
            return why;
        }
        if (!line_owner_.empty() && line_owner_ != plugin && now - line_asked_ < kLeaseMs) return line_owner_ + " shows its line there";
        line_owner_ = plugin;
        line_ = *line;
        line_asked_ = now;
        return line_status(now);
    }
    std::string game_speed(std::string_view plugin, float speed) override {
        if (online_slot() >= 0) return "single player only";
        if (speed < 0.1f) return "OrbiSkate's slowest game speed is 0.1";
        rs_skater_set_game_speed(speed);
        if (speed >= 1) speed_owner_.clear();
        else speed_owner_ = plugin;
        return {};
    }
    float game_speed_now() override { return rs_skater_game_speed(); }
    std::string world_map() override { return rs_skater_map(); }

    // ---- session: voice, chat ---------------------------------------------------------------------------------------
    // A player's id is its account id. voice.c holds a player at 0..200 %, so above 2 is 2.
    std::string voice_volume(std::uint64_t player, float volume) override {
        const int slot = member_slot(player);
        if (slot < 0) return online_slot() < 0 ? "not in a session" : "no such player in the session";
        if (slot == online_slot()) return "that is this player";
        voice_peer_mute_set(slot, volume <= 0);
        if (volume > 0) voice_peer_volume_set(slot, static_cast<int>(std::lround(std::min(volume, 2.0f) * 100)));
        return {};
    }
    std::string send_chat(std::string_view text) override {
        if (text.size() > RS_CHAT_TEXT) return "a chat line is at most 64 characters on OrbiSkate (the system keyboard's)";
        return chat_say(std::string(text).c_str()) ? "" : "not in a session, or chat is off";
    }
    // ponytail: the colour is not drawn (chat_console_line has the console's).
    std::string local_chat(std::string_view plugin, std::string_view text, std::uint32_t) override {
        chat_console_line((std::string(plugin) + ": " + std::string(text)).c_str(), 0);
        return {};
    }

    // ---- camera -----------------------------------------------------------------------------------------------------
    std::optional<dp::CameraView> camera_view() override {
        float m[16];
        const std::uint64_t client = g_client;
        const float fov = client ? rs_view_fov(client) : 0;
        if (!client || !(fov > 1 && fov < 175) || !rs_view_pose(client, m)) return std::nullopt;
        dp::CameraView view;
        view.position = {m[12], m[13], m[14]};
        view.forward = {-m[8], -m[9], -m[10]};
        view.fov = fov;
        view.right = {m[0], m[1], m[2]};
        view.up = {m[4], m[5], m[6]};
        view.free_camera = rs_freecam_active() && !rs_freecam_posed() && spectate_slot() < 0; // the player's Freecam
        return view;
    }
    // The plugin holds the camera; the Freecam shows the pose.
    std::string set_camera(std::string_view plugin, const std::array<float, 16> &pose, float fov) override {
        if (!holder_.empty() && holder_ != plugin) return holder_ + " has the camera";
        if (!follower_.empty() && follower_ != plugin) return follower_ + " is following a player with it";
        if (!cfg_enabled("freecam")) return "the free camera is off (freecam=0)";
        if (!rs_freecam_pose(pose.data(), fov)) return "the camera's pose is not a rotation";
        holder_ = plugin;
        rs_freecam_request(1);
        return {};
    }
    // The camera behind a player of the session (spectate); 0 stops.
    std::string follow_player(std::string_view plugin, std::uint64_t player) override {
        if (!holder_.empty() && holder_ != plugin) return holder_ + " has the camera";
        if (!player) {
            stop_following(plugin);
            return {};
        }
        if (online_slot() < 0) return "not in a session";
        if (!cfg_enabled("freecam")) return "the free camera is off (freecam=0)";
        const int slot = member_slot(player);
        if (slot < 0 || slot == online_slot()) return "no other player of the session has that id";
        if (holder_ == plugin) release_camera(plugin);
        follower_ = plugin;
        spectate_request(slot);
        return {};
    }
    void release_camera(std::string_view plugin) override {
        stop_following(plugin);
        if (holder_ != plugin) return;
        holder_.clear();
        rs_freecam_pose(nullptr, 0);
        if (free_owner_.empty() && spectate_slot() < 0) rs_freecam_request(0);
    }
    std::string camera_status(std::string_view plugin) override {
        if (follower_ == plugin) return spectate_slot() >= 0 && rs_freecam_active() ? "" : "Spectate is starting";
        if (holder_ != plugin) return "it does not hold the camera";
        if (spectate_slot() >= 0) return "Spectate has the camera";
        if (rs_freecam_active() && rs_freecam_posed()) return {};
        return std::string("waiting for the game's camera (freecam: ") + rs_freecam_status() + ")";
    }
    // The last plugin to turn it on owns it; another's off is ignored (plugin_game_runtime.cpp free_camera).
    std::string free_camera(std::string_view plugin, bool on) override {
        if (on) {
            if (!cfg_enabled("freecam")) return "the free camera is off (freecam=0)";
            free_owner_ = plugin;
        } else if (free_owner_ != plugin) return {};
        else free_owner_.clear();
        rs_freecam_request(on);
        return {};
    }
    // The Freecam's height on the bumpers (R1 / L1), the triggers left to the plugin. One plugin at a time.
    std::string pad_flight(std::string_view plugin, bool on) override {
        if (on) {
            if (!pad_owner_.empty() && pad_owner_ != plugin) return pad_owner_ + " flies the camera from the pad";
            pad_owner_ = plugin;
        } else if (pad_owner_ != plugin) return {};
        else pad_owner_.clear();
        rs_freecam_set_bumpers(on);
        return {};
    }
    std::string camera_cycle(std::string_view plugin, CycleCamera state) override {
        const unsigned long now = elapsed_ms();
        if (!cycler_.empty() && cycler_ != plugin && now < cycle_at_ + 300)
            return state == CycleCamera::out ? "" : cycler_ + " is in the camera cycle";
        if (state == CycleCamera::out) {
            if (cycler_ == plugin) leave_cycle();
            return {};
        }
        if (cycler_ != plugin) g_request.store(0, std::memory_order_release); // (a step asked of another plugin)
        cycler_ = plugin;
        cycle_at_ = now;
        g_flags.store(flag_enabled | (state == CycleCamera::active ? flag_on : flag_can_enter), std::memory_order_release);
        g_published.store(now, std::memory_order_release);
        return {};
    }
    std::vector<CycleNews> take_camera_cycle() override {
        const auto step = g_request.exchange(0, std::memory_order_acq_rel);
        if (!step || cycler_.empty() || elapsed_ms() >= cycle_at_ + 300) return {};
        return {{cycler_, step == 1}};
    }

    // ---- sounds -----------------------------------------------------------------------------------------------------
    std::uint64_t play_sound(std::string_view plugin, dp::SoundStart start) override {
        Sound s;
        s.owner = plugin;
        s.wave = std::move(start.wave);
        s.volume = start.volume, s.pitch = start.pitch, s.range = start.range, s.throttle = start.throttle, s.speed = start.speed;
        s.loop = start.loop, s.listener = start.listener, s.at = start.position;
        s.gain = gain_of(s);
        s.heard = s.wave ? s.gain : 0; // a recording starts at its own volume; the motor comes up from silence
        std::uint64_t id = 0;
        {
            Lock lock;
            std::size_t mine = 0;
            for (const auto &[n, o] : g_sounds) mine += o.owner == plugin && !o.ended;
            if (g_in_level && mine < kMostEach && g_sounds.size() < kMostAll) g_sounds.emplace(id = g_next_sound++, std::move(s));
        }
        if (id && !g_mixer_started) {
            g_mixer_started = true;
            if (!rs_thread_start(mixer, nullptr, 64 * 1024, "OrbiSkateSounds")) rs_log("OrbiSkate: plugins: the sound thread did not start");
        }
        return id;
    }
    bool change_sound(std::string_view plugin, std::uint64_t id, const dp::SoundChange &c) override {
        Lock lock;
        const auto it = g_sounds.find(id);
        if (it == g_sounds.end() || it->second.owner != plugin || it->second.ended) return false;
        auto &s = it->second;
        if (c.volume) s.volume = *c.volume;
        if (c.pitch) s.pitch = *c.pitch;
        if (c.range) s.range = *c.range;
        if (c.throttle) s.throttle = *c.throttle;
        if (c.speed) s.speed = *c.speed;
        if (c.position) s.at = *c.position, s.listener = c.listener.value_or(false);
        s.gain = gain_of(s);
        return true;
    }
    void stop_sound(std::string_view plugin, std::uint64_t id) override {
        Lock lock;
        if (const auto it = g_sounds.find(id); it != g_sounds.end() && it->second.owner == plugin) it->second.ended = true;
    }
    bool sound_playing(std::string_view plugin, std::uint64_t id) override {
        Lock lock;
        const auto it = g_sounds.find(id);
        return it != g_sounds.end() && it->second.owner == plugin && !it->second.ended;
    }

    // A plugin unloaded: what it held is given back (plugin_game_runtime.cpp remove_plugin).
    void release(std::string_view plugin) override {
        release_camera(plugin);
        if (free_owner_ == plugin) free_owner_.clear(), rs_freecam_request(0);
        if (pad_owner_ == plugin) pad_owner_.clear(), rs_freecam_set_bumpers(0);
        if (cycler_ == plugin) leave_cycle();
        if (hud_hiders_.erase(std::string(plugin))) apply_hud();
        corner_.erase(std::string(plugin));
        if (line_owner_ == plugin) line_owner_.clear();
        if (speed_owner_ == plugin) speed_owner_.clear(), rs_skater_set_game_speed(1.0f);
        Lock lock;
        for (auto &[id, s] : g_sounds)
            if (s.owner == plugin) s.ended = true;
    }

    // Each client tick, before the host's: the corner and the score line, then the ear and each sound's volume; the
    // sounds of every plugin end out of a level, and ended ones are let go of (plugin_sound.cpp tick).
    void tick() {
        const bool hidden = !corner_.empty();
        if (hidden || corner_held_) corner_held_ = !rs_hud_corner_tick(hidden);
        const double now = elapsed_ms();
        if (!line_owner_.empty() && (now - line_asked_ >= kLeaseMs || line_refusal())) line_owner_.clear(); // let go
        const bool shown = line_status(now).empty(); // every tick: skate.'s own line is watched before a plugin asks
        show(!line_owner_.empty() && shown ? &line_ : nullptr);

        g_in_level = in_level();
        float at[3];
        g_have_skater = rs_skater_position(at) != 0;
        if (g_have_skater) g_skater = {at[0], at[1] + 0.3f, at[2]}; // plugin_sound.cpp: "at the skater" is 0.3 m above its root
        bool ear = rs_freecam_position(at) != 0;
        if (ear) g_ear = {at[0], at[1], at[2]};
        else if (g_have_skater) g_ear = g_skater, ear = true;
        std::vector<std::shared_ptr<const dp::Wave>> gone; // freed after the lock
        Lock lock;
        for (auto it = g_sounds.begin(); it != g_sounds.end();) {
            auto &s = it->second;
            if (!g_in_level) s.ended = true;
            if (s.ended) {
                gone.push_back(std::move(s.wave));
                it = g_sounds.erase(it);
                continue;
            }
            if (ear) s.gain = gain_of(s);
            ++it;
        }
    }

private:
    void apply_hud() {
        if (rs_skater_hud_ready()) rs_skater_set_hud_hidden(!hud_hiders_.empty());
    }
    void stop_following(std::string_view plugin) {
        if (follower_ != plugin) return;
        spectate_request(-1);
        follower_.clear();
    }
    void leave_cycle() {
        g_flags.store(0, std::memory_order_release);
        cycler_.clear();
    }
    // The session's slot of the player with that account id, -1 for none (or no session).
    static int member_slot(std::uint64_t player) {
        if (online_slot() < 0) return -1;
        OnlineMember m[ONLINE_MEMBERS_MAX];
        const int count = online_members(m, ONLINE_MEMBERS_MAX);
        for (int i = 0; i < count; ++i)
            if (m[i].account_id == player) return m[i].slot;
        return -1;
    }
    // plugin_game_runtime.cpp score_line_refusal, with what OrbiSkate can tell (an online session covers the throwdowns).
    static const char *line_refusal() {
        if (online_slot() >= 0) return "never in a multiplayer session";
        if (rs_hub_pause_menu_open()) return "not while a menu is open";
        return nullptr;
    }
    // score_line_hud.cpp tick's status: why the line is not shown now ("" when it is).
    std::string line_status(double now) {
        if (!corner_.empty()) return "skate.'s HUD corner is hidden";
        if (const char *why = line_refusal()) return why;
        RsScoreHud hud;
        rs_score_hud(&hud);
        if (!hud.ready) return "skate.'s score HUD is not loaded";
        // GameLine: ActionActive, Multiplier (0 at rest) or LineScore on, then game_hold_ms after all are idle.
        if (hud.action || hud.multiplier > 0 || hud.line_score > 0) game_line_ms_ = now;
        if (now - game_line_ms_ < kGameHoldMs) return "skate.'s own line is showing";
        return {};
    }

    std::string holder_, follower_, free_owner_, pad_owner_, cycler_, line_owner_, speed_owner_;
    unsigned long cycle_at_ = 0;
    std::set<std::string, std::less<>> hud_hiders_, corner_;
    bool corner_held_ = false; // something of ours is left in skate.'s UI
    dp::ScoreLine line_;
    double line_asked_ = 0, game_line_ms_ = -1e9;
};

Ps4Game &game() {
    static Ps4Game g;
    return g;
}
} // namespace

dingosdk::plugins::Game &ps4_game() { return game(); }
void ps4_game_tick() { game().tick(); }

int plugins_score_rows(char rows[][48], int most) {
    int n = 0;
    while (__sync_lock_test_and_set(&g_rows_lock, 1)) {}
    for (; n < most && n < 2 && g_rows[n][0]; n++) std::memcpy(rows[n], g_rows[n], sizeof(g_rows[n]));
    __sync_lock_release(&g_rows_lock);
    return n;
}

// first_person_cycle.h's plugin flags, as the height write reads them: 0 no plugin camera in the cycle, 1 in it and off
// (it can enter), 2 in it and on. Stale after 250 ms (cycle_flags_lifetime_ms). Any thread.
int rs_plugin_camera_cycle(void) {
    const unsigned long now = elapsed_ms(), published = g_published.load(std::memory_order_acquire);
    const auto flags = g_flags.load(std::memory_order_acquire);
    if (now < published || now - published > 250 || !(flags & flag_enabled)) return 0;
    return flags & flag_on ? 2 : flags & flag_can_enter ? 1 : 0;
}

void rs_plugin_camera_cycle_step(int enter) { g_request.store(enter ? 1 : 2, std::memory_order_release); }
