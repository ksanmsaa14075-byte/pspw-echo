// SPDX-License-Identifier: GPL-3.0-or-later

// mp_host_mods=1: the session's mods are the host's. ReSkate's session holds a guest's map load while the host's map
// package and the server's required plugins download and are applied (Extension/Multiplayer/Session/session.cpp,
// MapNeed, hold_map_load, "Waiting for <map> to download..."); here the same is done for every mod the host has enabled:
// - the host publishes its enabled mods (catalog id + version, mods.json) with POST /v1/sessions/{id}/mods, again
//   whenever they differ from the server's copy (a live apply, or the host role handed over);
// - a guest reads them back (join reply, members, relay EVENT 6), installs from the catalog the ones it lacks or has at
//   another version, then starts a live merge that reloads the level;
// - the join itself goes on (the guest is in the session, keeps its relay and sees the others), but its follow-travel to
//   the host's map (session_map.c) waits until that is done, so the host's map is loaded once, with the mods, the way
//   ReSkate holds the map load. The wait has an end (RS_MODS_HOLD_US): a stuck download does not keep the guest away.
// Each host list is handled once per session: a mod that fails to install is reported, not retried, until the host's
// list changes or the guest joins again. Mods the guest has and the host has not stay enabled (only logged).
// Installs block, so the work runs on a thread of its own, never the game thread nor the net thread (whose relay
// keepalives must go on).

#ifndef SESSION_MODS_PURE
#include "core/common.h"
#include "plugin/notify.h"
#endif
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

// In-game mod API (features/mods/live.h). Weak stubs so this builds without it: the real definitions win at link.
int mods_install(const char *mod_id);        // download from the catalog + enable; 0 = ok (blocking, off the game thread)
void mods_request_apply(bool reload_level); // schedule a live merge
bool mods_busy(void);
int mods_enabled_json(char *out, unsigned n); // JSON array [{"id":..,"version":..}], returns length or -1
__attribute__((weak)) int mods_install(const char *mod_id) { (void)mod_id; return -1; }
__attribute__((weak)) void mods_request_apply(bool reload_level) { (void)reload_level; }
__attribute__((weak)) bool mods_busy(void) { return false; }
__attribute__((weak)) int mods_enabled_json(char *out, unsigned n) { (void)out, (void)n; return -1; }

#define RS_MODS_MAX 32 // backend maxMods
#define RS_MODS_JSON 2048 // backend maxModsLength
typedef struct {
    char id[97], version[25];
} ModRef;

// Thunderstore characters only (backend modToken): what the plugin sends and compares is never escaped.
static int token_ok(const char *s) {
    for (; *s; s++)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || strchr("_.+-", *s)))
            return 0;
    return 1;
}

// "key": "value" inside [p, e), spaces allowed around the colon. 1 when found and it fits.
static int field(const char *p, const char *e, const char *key, char *out, size_t cap) {
    size_t k = strlen(key);
    for (; p + k + 2 < e; p++) {
        if (*p != '"' || strncmp(p + 1, key, k) || p[k + 1] != '"')
            continue;
        const char *v = p + k + 2;
        while (v < e && (*v == ' ' || *v == ':'))
            v++;
        if (v >= e || *v != '"')
            return 0;
        const char *q = memchr(v + 1, '"', (size_t)(e - v - 1));
        if (!q || (size_t)(q - v - 1) >= cap)
            return 0;
        memcpy(out, v + 1, (size_t)(q - v - 1));
        out[q - v - 1] = 0;
        return 1;
    }
    return 0;
}

// The objects of a [{"id":..,"version":..}] array; one without a usable id is left out. Returns the count.
static int parse_mods(const char *json, ModRef *out, int max) {
    int n = 0;
    for (const char *p = strchr(json, '{'); p && n < max; p = strchr(p, '{')) {
        const char *e = strchr(p, '}');
        if (!e)
            break;
        ModRef *m = &out[n];
        m->version[0] = 0;
        if (field(p, e, "id", m->id, sizeof(m->id)) && m->id[0] && token_ok(m->id) &&
            (!field(p, e, "version", m->version, sizeof(m->version)) || token_ok(m->version)))
            n++;
        p = e;
    }
    return n;
}

// The array the backend stores, as it writes it back; entries that would not fit are left out.
static void write_mods(const ModRef *m, int n, char *out, size_t cap) {
    size_t len = (size_t)snprintf(out, cap, "[");
    for (int i = 0; i < n; i++) {
        char one[160];
        int k = snprintf(one, sizeof(one), "%s{\"id\":\"%s\",\"version\":\"%s\"}", len > 1 ? "," : "", m[i].id, m[i].version);
        if (len + (size_t)k + 2 > cap)
            break;
        memcpy(out + len, one, (size_t)k + 1);
        len += (size_t)k;
    }
    snprintf(out + len, cap - len, "]");
}

// The host's mods this guest lacks or has at another version (catalog ids compare like mods.json folders, any case).
static int missing_mods(const ModRef *host, int nh, const ModRef *local, int nl, ModRef *out) {
    int n = 0;
    for (int i = 0; i < nh; i++) {
        int j = 0;
        while (j < nl && strcasecmp(host[i].id, local[j].id) != 0)
            j++;
        if (j == nl || (host[i].version[0] && strcmp(host[i].version, local[j].version) != 0))
            out[n++] = host[i];
    }
    return n;
}

#ifndef SESSION_MODS_PURE

#define RS_MODS_HOLD_US (10ull * 60 * 1000000)   // a guest's travel waits for the host's mods at most this long
#define RS_MODS_PUBLISH_US (10ull * 1000000)     // host: at most one publish per 10 s until the server has it

static volatile int s_running, s_hold; // s_running: 1 worker up, 2 it could not start
static volatile uint32_t s_checked;    // the session whose host list the guest has handled (0: none)
static volatile uint64_t s_hold_since; // when the installs began
static uint32_t s_wait_sid;            // the session the first holding() call saw, and when (game thread)
static uint64_t s_wait_since;

int session_mods_holding(void) {
    uint32_t sid = online_session_id();
    if (s_running != 1 || !sid || !cfg_enabled("mp_host_mods") || online_is_host() != 0)
        return 0;
    if (!s_hold && s_checked == sid)
        return 0;
    uint64_t now = sceKernelGetProcessTime();
    if (s_wait_sid != sid)
        s_wait_sid = sid, s_wait_since = now;
    return now - (s_hold ? s_hold_since : s_wait_since) < RS_MODS_HOLD_US;
}

// The chat panel (the overlay's session lines) and a system toast: the toast shows with the chat off too.
static void say(int toast, const char *fmt, ...) {
    char text[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    rs_log("OrbiSkate: [+%lu ms] session_mods: %s", elapsed_ms(), text);
    chat_console_line(text, 0);
    if (toast)
        rs_notify(text);
}

static void sync_guest(const ModRef *host, int nh, const ModRef *local, int nl) {
    ModRef need[RS_MODS_MAX];
    int nn = missing_mods(host, nh, local, nl, need), ok = 0;
    for (int i = 0; i < nl; i++) {
        int j = 0;
        while (j < nh && strcasecmp(local[i].id, host[j].id) != 0)
            j++;
        if (nh && j == nh)
            rs_log("OrbiSkate: session_mods: '%s' is enabled here, not on the host", local[i].id);
    }
    if (!nn) {
        rs_log("OrbiSkate: session_mods: the host's %d mod(s) are all here", nh);
        return;
    }
    s_hold_since = sceKernelGetProcessTime();
    s_hold = 1;
    say(1, "Installing %d mod%s of the host...", nn, nn > 1 ? "s" : "");
    for (int i = 0; i < nn; i++) {
        say(0, "Installing %s %s", need[i].id, need[i].version);
        int rc = mods_install(need[i].id);
        if (rc == 0)
            ok++;
        else
            say(0, "Could not install %s (%d)", need[i].id, rc);
    }
    if (ok) {
        mods_request_apply(true);
        say(0, "Merging the host's mods, the level reloads");
        // ponytail: fixed 2 s for the scheduled merge to start; a request id from live.h would make it exact
        sceKernelUsleep(2 * 1000 * 1000);
        while (mods_busy() && sceKernelGetProcessTime() - s_hold_since < RS_MODS_HOLD_US)
            sceKernelUsleep(500 * 1000);
    }
    s_hold = 0;
    if (ok == nn)
        say(1, "Host's mods installed (%d)", ok);
    else
        say(1, "%d of the host's %d missing mods could not be installed", nn - ok, nn);
}

static void *worker(void *arg) {
    (void)arg;
    static char local_raw[8192], host_raw[RS_MODS_JSON + 256], mine[RS_MODS_JSON], theirs[RS_MODS_JSON],
        synced[RS_MODS_JSON + 256];
    static ModRef local[RS_MODS_MAX], host[RS_MODS_MAX];
    uint64_t published = 0;
    for (;; sceKernelUsleep(1000 * 1000)) {
        uint32_t sid = online_session_id();
        int role = online_is_host();
        if (!cfg_enabled("mp_host_mods") || !sid || role < 0 || mods_busy())
            continue;
        online_session_mods(host_raw, sizeof(host_raw));
        int n = mods_enabled_json(local_raw, sizeof(local_raw));
        if (n < 0 || (size_t)n >= sizeof(local_raw)) { // no mod API (or its list does not fit): nothing to compare
            if (s_checked != sid)
                rs_log("OrbiSkate: session_mods: local mod list unavailable (%d), host mods not followed", n);
            s_checked = sid;
            continue;
        }
        local_raw[n] = 0;
        int nl = parse_mods(local_raw, local, RS_MODS_MAX), nh = parse_mods(host_raw, host, RS_MODS_MAX);
        if (role == 1) {
            write_mods(local, nl, mine, sizeof(mine));
            write_mods(host, nh, theirs, sizeof(theirs));
            uint64_t now = sceKernelGetProcessTime();
            if (strcmp(mine, theirs) != 0 && now - published >= RS_MODS_PUBLISH_US) {
                published = now;
                online_request_mods(mine);
            }
            s_checked = sid;
            continue;
        }
        if (s_checked == sid && strcmp(host_raw, synced) == 0)
            continue;
        snprintf(synced, sizeof(synced), "%s", host_raw);
        sync_guest(host, nh, local, nl);
        s_checked = sid;
    }
    return NULL;
}

void session_mods_tick(void) {
    if (s_running || !cfg_enabled("mp_host_mods") || online_state() != ONLINE_IN_SESSION)
        return;
    s_running = 1;
    if (!rs_thread_start(worker, NULL, 64 * 1024, "orbiskate_session_mods")) {
        s_running = 2; // not tried again every tick, and nothing is held
        rs_log("OrbiSkate: session_mods: cannot start the worker thread, host mods not followed");
    }
}

#endif
