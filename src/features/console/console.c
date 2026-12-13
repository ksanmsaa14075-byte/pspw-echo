// SPDX-License-Identifier: GPL-3.0-or-later
// Developer console: ReSkate Extension/Console/commands.cpp (help, commands, clear, history, echo, status) and the commands
// whose features exist on the PS4 (movement, game speed, teleport, progression, session, perf, items). A command line comes
// from the menu (any thread), waits in one slot and runs in console_tick on the game thread (client tick). Every command goes
// through the setters the menu uses; none calls a game function itself. Untested on console.

#include "core/common.h"

#include "features/console/console.h"
#include "features/online/chat.h"
#include "features/plugins/plugins.h"
#include "features/overlay/ui.h"
#include "features/world/time_of_day.h"
#include "features/render/fps60.h"
#include "features/skater/first_person.h"
#include "features/skater/freecam.h"
#include "features/skater/noclip.h"
#include "features/skater/skater_api.h"

#include <strings.h>

float overlay_flip_rate(void); // features/overlay/overlay.c

#define HISTORY 16

static char s_lines[RS_CONSOLE_LINES][RS_CONSOLE_TEXT];
static unsigned s_written; // lines ever written
static char s_history[HISTORY][RS_CONSOLE_TEXT];
static unsigned s_submitted;
static char s_pending[RS_CONSOLE_TEXT];
static int s_waiting; // s_pending holds a command for the next tick
static int s_lock;

static void lock(void) {
    while (__atomic_test_and_set(&s_lock, __ATOMIC_ACQUIRE))
        ;
}
static void unlock(void) { __atomic_clear(&s_lock, __ATOMIC_RELEASE); }

static void out(const char *fmt, ...) {
    char line[RS_CONSOLE_TEXT];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    lock();
    memcpy(s_lines[s_written++ % RS_CONSOLE_LINES], line, sizeof(line));
    unlock();
    chat_console_line(line, !strncmp(line, "error:", 6)); // the on-screen panel (chat feed), touchpad keyboard
}

void console_print(const char *line) { out("%s", line); }

int console_submit(const char *line) {
    while (*line == ' ')
        line++;
    if (!*line)
        return 0;
    lock();
    const int busy = s_waiting;
    if (!busy) {
        snprintf(s_pending, sizeof(s_pending), "%s", line);
        snprintf(s_history[s_submitted++ % HISTORY], RS_CONSOLE_TEXT, "%s", line);
        s_waiting = 1;
    }
    unlock();
    return !busy;
}

int console_lines(char (*dst)[RS_CONSOLE_TEXT], int max) {
    lock();
    const unsigned total = s_written, keep = (unsigned)max < RS_CONSOLE_LINES ? (unsigned)max : RS_CONSOLE_LINES;
    int n = 0;
    for (unsigned i = total > keep ? total - keep : 0; i < total; i++)
        memcpy(dst[n++], s_lines[i % RS_CONSOLE_LINES], RS_CONSOLE_TEXT);
    unlock();
    return n;
}

int console_history(char (*dst)[RS_CONSOLE_TEXT], int max) {
    lock();
    int n = 0;
    for (unsigned i = s_submitted; i > 0 && n < max && s_submitted - i < HISTORY; i--)
        memcpy(dst[n++], s_history[(i - 1) % HISTORY], RS_CONSOLE_TEXT);
    unlock();
    return n;
}

// ---------------------------------------------------------------- commands

typedef struct {
    const char *name, *usage, *help;
    void (*run)(int argc, char **argv);
} Command;

static const Command k_commands[];

static int number(const char *text, float *value) {
    char *end;
    *value = strtof(text, &end);
    return end != text && !*end;
}

// "0" / "1" / "on" / "off" into *on; 0 if the text is neither.
static int boolean(const char *text, int *on) {
    if (!strcmp(text, "1") || !strcasecmp(text, "on"))
        return *on = 1, 1;
    if (!strcmp(text, "0") || !strcasecmp(text, "off"))
        return *on = 0, 1;
    return 0;
}

// A switch variable: read it with no argument, set it with 0 / 1.
static void switch_var(const char *name, int argc, char **argv, int ready, int (*get)(void), void (*set)(int)) {
    int on;
    if (argc > 1 && !ready) {
        out("error: %s is not available (hook missing).", name);
        return;
    }
    if (argc > 1) {
        if (!boolean(argv[1], &on)) {
            out("error: %s takes 0 or 1.", name);
            return;
        }
        set(on);
    }
    out("%s %d", name, argc > 1 ? on : get());
}

static void cmd_help(int argc, char **argv) {
    if (argc < 2) {
        out("Enter a variable by itself to read it, or follow it with a value: noclip 1, gamespeed 0.5.");
        out("commands [prefix] lists entries, help <command> shows one.");
        return;
    }
    for (const Command *c = k_commands; c->name; c++)
        if (!strcasecmp(c->name, argv[1])) {
            out("%s %s", c->name, c->usage);
            out("%s", c->help);
            return;
        }
    out("error: Unknown help topic.");
}

static void cmd_commands(int argc, char **argv) {
    int n = 0;
    for (const Command *c = k_commands; c->name; c++)
        if (argc < 2 || !strncasecmp(c->name, argv[1], strlen(argv[1])))
            out("%s %s - %s", c->name, c->usage, c->help), n++;
    out("%d matching entries.", n);
}

static void cmd_clear(int argc, char **argv) {
    (void)argc, (void)argv;
    lock();
    s_written = 0;
    unlock();
}

static void cmd_history(int argc, char **argv) {
    (void)argc, (void)argv;
    char rows[HISTORY][RS_CONSOLE_TEXT];
    const int n = console_history(rows, HISTORY);
    for (int i = n - 1; i >= 0; i--)
        out("%s", rows[i]);
}

static void cmd_echo(int argc, char **argv) {
    char text[RS_CONSOLE_TEXT] = "";
    size_t len = 0;
    for (int i = 1; i < argc && len < sizeof(text); i++)
        len += (size_t)snprintf(text + len, sizeof(text) - len, i > 1 ? " %s" : "%s", argv[i]);
    out("%s", text);
}

static void cmd_status(int argc, char **argv) {
    (void)argc, (void)argv;
    out("freecam=%d noclip=%d nobail=%d flyspeed=%.1f gamespeed=%.2f hud=%d", rs_freecam_requested(), rs_skater_noclip(),
        rs_skater_no_bail(), (double)rs_freecam_speed(), (double)rs_skater_game_speed(), !rs_skater_hud_hidden());
    out("freecam: %s", rs_freecam_status());
}

static void cmd_noclip(int argc, char **argv) {
    switch_var("noclip", argc, argv, rs_skater_noclip_ready(), rs_skater_noclip, rs_skater_set_noclip);
}
static void cmd_nobail(int argc, char **argv) {
    switch_var("nobail", argc, argv, rs_skater_no_bail_ready(), rs_skater_no_bail, rs_skater_set_no_bail);
}
static void cmd_freecam(int argc, char **argv) { switch_var("freecam", argc, argv, 1, rs_freecam_requested, rs_freecam_request); }
static void cmd_firstperson(int argc, char **argv) {
    switch_var("firstperson", argc, argv, cfg_enabled("first_person"), rs_first_person, rs_first_person_set);
}
static int hud_shown(void) { return !rs_skater_hud_hidden(); }
static void hud_show(int on) { rs_skater_set_hud_hidden(!on); }
static void cmd_hud(int argc, char **argv) { switch_var("hud", argc, argv, rs_skater_hud_ready(), hud_shown, hud_show); }

// The freecam flies 0.6..1500 m/s, Noclip 0.6..150 (the menu's ranges); one value for both, as ReSkate's flyspeed.
static void cmd_flyspeed(int argc, char **argv) {
    float v;
    if (argc > 1) {
        if (!number(argv[1], &v) || v < 0.6f || v > 1500.0f) {
            out("error: flyspeed range: 0.6 to 1500.");
            return;
        }
        rs_freecam_set_speed(v);
        rs_skater_set_fly_speed(v > 150.0f ? 150.0f : v);
    }
    out("flyspeed %.1f (noclip %.1f)", (double)rs_freecam_speed(), (double)rs_skater_fly_speed());
}

static void cmd_gamespeed(int argc, char **argv) {
    float v;
    if (argc > 1) {
        if (!number(argv[1], &v) || v < 0.1f || v > 1.0f) {
            out("error: gamespeed range: 0.1 to 1.");
            return;
        }
        rs_skater_set_game_speed(v);
    }
    out("gamespeed %.2f", (double)rs_skater_game_speed());
}

static void cmd_pos(int argc, char **argv) {
    (void)argc, (void)argv;
    float p[3];
    if (rs_skater_position(p))
        out("%.2f %.2f %.2f", (double)p[0], (double)p[1], (double)p[2]);
    else
        out("error: No local skater position (outside a level?).");
}

static void cmd_tp(int argc, char **argv) {
    float p[4];
    if (!rs_skater_teleport_ready()) {
        out("error: Teleport is not available (site missing).");
        return;
    }
    if (argc == 2 && !strcasecmp(argv[1], "set")) {
        if (!rs_skater_position(p))
            out("error: No local skater position.");
        else
            rs_skater_spot_set(p), out("Spot set to %.1f %.1f %.1f.", (double)p[0], (double)p[1], (double)p[2]);
        return;
    }
    if (argc == 2 && !strcasecmp(argv[1], "spot")) {
        out(rs_skater_go_to_spot() ? "Teleporting to the spot." : "error: No saved spot (tp set) or a teleport is pending.");
        return;
    }
    if (argc == 2 && !strcasecmp(argv[1], "freecam")) {
        out(rs_skater_teleport_to_freecam() ? "Teleporting to the freecam." : "error: The freecam is not flying.");
        return;
    }
    if ((argc == 4 || argc == 5) && number(argv[1], &p[0]) && number(argv[2], &p[1]) && number(argv[3], &p[2]) &&
        (argc == 4 || number(argv[4], &p[3]))) {
        const int ok = argc == 4 ? rs_skater_teleport(p[0], p[1], p[2])
                                 : rs_skater_teleport_heading(p[0], p[1], p[2], p[3] * 3.14159265f / 180.0f);
        out(ok ? "Teleporting." : "error: A teleport is already pending.");
        return;
    }
    out("error: Usage: tp <x> <y> <z> [heading deg] | tp set | tp spot | tp freecam");
}

static void cmd_rip(int argc, char **argv) {
    SaveDbRipScore rip = {0};
    const int rc = save_db_rip_score(&rip);
    if (rc < 0) {
        out("error: The save is still loading.");
        return;
    }
    if (argc == 4) {
        float v[3];
        if (!number(argv[1], &v[0]) || !number(argv[2], &v[1]) || !number(argv[3], &v[2]) ||
            !save_db_set_rip_score((int64_t)v[0], (int64_t)v[1], (int32_t)v[2])) {
            out("error: Refused: 0 <= score <= cap <= 1e9, 1 <= level <= 10000.");
            return;
        }
        save_db_rip_score(&rip);
    } else if (argc != 1) {
        out("error: Usage: rip [<score> <cap> <level>]");
        return;
    }
    if (rc == 0 && argc == 1)
        out("No saved RIP score.");
    else
        out("rip score %lld cap %lld level %d", (long long)rip.score, (long long)rip.cap, rip.level);
}

static void cmd_challenges(int argc, char **argv) {
    const SaveDbChallenge *list = NULL;
    const int total = save_db_challenges(&list);
    if (total < 0) {
        out("Catalog still loading.");
        return;
    }
    const int force = cfg_enabled("complete_challenges");
    int fully = 0, shown = 0;
    for (int i = 0; i < total; i++) {
        int done = 0;
        for (int g = 0; g < list[i].goal_count; g++)
            done += force || save_db_challenge_goal_done(list[i].id, list[i].goals[g].id);
        fully += list[i].goal_count > 0 && done >= list[i].goal_count;
        if (argc > 1 && strstr(list[i].id, argv[1]) && shown++ < 20)
            out("%s %d/%d", list[i].id, done, list[i].goal_count);
    }
    out("%d challenges, %d fully complete (local_challenges=%d, %s).", total, fully, cfg_enabled("local_challenges"),
        force ? "forced" : "saved");
}

static void cmd_session(int argc, char **argv) {
    (void)argc, (void)argv;
    static const char *const k_states[] = {"offline", "logged in", "joining", "in session", "pairing", "connecting"};
    const int state = online_state();
    out("online: %s, account '%s', slot %d", state >= 0 && state < 6 ? k_states[state] : "?", online_account_name(),
        online_slot());
    OnlineSession s;
    if (online_current(&s))
        out("session %u '%s' code %s map '%s', %d/%d players%s", s.id, s.name, s.code, s.map, s.players, s.capacity,
            s.locked ? ", locked" : "");
}

static void cmd_perf(int argc, char **argv) {
    (void)argc, (void)argv;
    out("frame rate %.1f, render scale %.2f, uptime %lu ms", (double)overlay_flip_rate(), (double)fps60_render_scale(),
        elapsed_ms());
    RsSimTime sim = {0};
    rs_skater_sim_time(&sim);
    if (sim.ready)
        out("time scale %.3f, sim rate %u/s, max sim fps %.0f", (double)sim.time_scale, sim.sim_rate, (double)sim.max_sim_fps);
}

static void cmd_tod(int argc, char **argv) {
    static const char *const k_names[] = {"default", "morning", "noon", "afternoon", "evening", "night", "weathernight", "weatherday"}; // 6/7: bundles named the other way round (menu.cpp k_times)
    if (argc > 1) {
        int i = 0;
        while (i < 8 && strcasecmp(argv[1], k_names[i]))
            i++;
        if (i == 8 || !rs_time_of_day_available()) {
            out("error: %s", i == 8 ? "tod: default morning noon afternoon evening night weathernight weatherday" : "Time of day is not available (level not ready).");
            return;
        }
        rs_time_of_day_set(i);
    }
    out("tod %s (%s)", k_names[rs_time_of_day() & 7], rs_time_of_day_status());
}

// Nametags and chat text size: ReSkate's `ui scale`, here the three steps of SETTINGS > SCREEN (overlay_text_size 0..2).
static void cmd_uiscale(int argc, char **argv) {
    float v;
    if (argc > 1) {
        if (!number(argv[1], &v) || (v != 100.0f && v != 125.0f && v != 150.0f)) {
            out("error: uiscale: 100, 125 or 150.");
            return;
        }
        cfg_value_set("overlay_text_size", v == 100.0f ? 0.0f : v == 125.0f ? 1.0f : 2.0f);
    }
    out("uiscale %d", (int)(100.0f * rs_ui_text_scale() + 0.5f));
}

static void cmd_freecamfov(int argc, char **argv) {
    float v;
    if (argc > 1) {
        if (!number(argv[1], &v) || (v != 0.0f && (v < 40.0f || v > 120.0f))) {
            out("error: freecamfov: 40 to 120, 0 for the game's own.");
            return;
        }
        rs_freecam_set_fov(v);
    }
    out("freecamfov %.0f (game %.0f)", (double)rs_freecam_fov(), (double)rs_freecam_game_fov());
}

// A switch of RS_CONFIG, as the menu's cfg_toggle (saved to menu.ini).
static void cmd_set(int argc, char **argv) {
    int on;
    if (argc == 3 && boolean(argv[2], &on))
        cfg_set(argv[1], on);
    else if (argc != 2) {
        out("error: Usage: set <key> [0|1]");
        return;
    }
    out("%s %d", argv[1], cfg_enabled(argv[1]));
}

// `needle` in `text`, ignoring ASCII case.
static int has_text(const char *text, const char *needle) {
    for (size_t n = strlen(needle); *text; text++)
        if (!strncasecmp(text, needle, n))
            return 1;
    return 0;
}

// The cosmetic catalogue (cosmetics.json) by key or title, with where each item comes from (cosmetics_origin).
static void cmd_items(int argc, char **argv) {
    const SaveDbCosmetic *items = NULL;
    const int total = save_db_cosmetics(&items);
    if (total < 0) {
        out("Catalog still loading.");
        return;
    }
    int found = 0;
    for (int i = 0; i < total; i++)
        if (argc < 2 || has_text(items[i].key, argv[1]) || (items[i].title && has_text(items[i].title, argv[1])))
            if (found++ < 20)
                out("%s '%s' [%s]", items[i].key, items[i].title ? items[i].title : "", cosmetics_origin(&items[i]));
    out("%d of %d items.", found, total);
}

static const Command k_commands[] = {
    {"help", "[command]", "Show command syntax", cmd_help},
    {"commands", "[prefix]", "List commands, optionally filtered by prefix", cmd_commands},
    {"clear", "", "Clear console scrollback", cmd_clear},
    {"history", "", "Show recent commands", cmd_history},
    {"echo", "<text>", "Print text to the console", cmd_echo},
    {"status", "", "Show current game state", cmd_status},
    {"noclip", "[0|1]", "Off-board flight through anything", cmd_noclip},
    {"nobail", "[0|1]", "Prevent new wipeouts", cmd_nobail},
    {"freecam", "[0|1]", "Detach the camera (close the menu to fly)", cmd_freecam},
    {"firstperson", "[0|1]", "See through the skater's eyes", cmd_firstperson},
    {"flyspeed", "[m/s]", "Freecam and Noclip flight speed", cmd_flyspeed},
    {"gamespeed", "[0.1-1]", "Slow motion; never in an online session", cmd_gamespeed},
    {"hud", "[0|1]", "Show or hide the game's interface", cmd_hud},
    {"pos", "", "The local skater's position", cmd_pos},
    {"tp", "<x> <y> <z> [heading]|set|spot|freecam", "Teleport the local skater", cmd_tp},
    {"rip", "[<score> <cap> <level>]", "Read or set the saved RIP score", cmd_rip},
    {"challenges", "[id filter]", "Local challenge catalog and progress", cmd_challenges},
    {"session", "", "Online state and the current session", cmd_session},
    {"perf", "", "Frame rate, render scale and simulation clock", cmd_perf},
    {"tod", "[name]", "Time of day: default, morning, noon, afternoon, evening, night, weathernight, weatherday", cmd_tod},
    {"uiscale", "[100|125|150]", "Nametag and chat text size in percent", cmd_uiscale},
    {"freecamfov", "[40-120|0]", "Freecam field of view in degrees; 0 is the game's own", cmd_freecamfov},
    {"set", "<key> [0|1]", "Read or change an OrbiSkate switch (saved to menu.ini)", cmd_set},
    {"items", "[text]", "Search the cosmetic catalogue by key or title", cmd_items},
    {NULL, NULL, NULL, NULL},
};

int console_builtin(const char *word) {
    for (const Command *c = k_commands; c->name; c++)
        if (!strcasecmp(c->name, word))
            return 1;
    return 0;
}

void console_tick(void) {
    if (!__atomic_load_n(&s_waiting, __ATOMIC_ACQUIRE))
        return;
    char line[RS_CONSOLE_TEXT], *argv[12];
    lock();
    memcpy(line, s_pending, sizeof(line));
    unlock();
    out("> %s", line);
    int argc = 0;
    for (char *p = strtok(line, " \t"); p && argc < 12; p = strtok(NULL, " \t"))
        argv[argc++] = p;
    const Command *c = k_commands;
    while (c->name && strcasecmp(c->name, argv[0]))
        c++;
    if (c->name) {
        rs_log("OrbiSkate: console: %s", argv[0]);
        c->run(argc, argv);
    } else if (!plugins_console(argc, argv))
        out("error: Unknown command '%s'. Try commands.", argv[0]);
    __atomic_store_n(&s_waiting, 0, __ATOMIC_RELEASE);
}
