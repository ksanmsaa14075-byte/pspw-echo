// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/discord/discord.h"
#include "plugin/notify.h"

#include <orbis/SystemService.h>

// The OrbiSkate application on discord.com/developers (Social SDK on, Public Client on: no secret in the plugin). Its
// Rich Presence art asset "orbiskate" is the picture, sent by its ID: the Discord app turns an asset's name into its ID for
// a local status, a headless session takes the ID as is (by name: a "?" picture, console test 2026-10-30). ID from
// GET /oauth2/applications/{app}/assets.
#define DISCORD_APP_ID "1565510145776291933"
#define DISCORD_ASSET_ID "1565511555745845341"
#define DISCORD_API "https://discord.com/api/v10"
#define DISCORD_SCOPE "openid%20sdk.social_layer_presence"
// The link's tokens (access, refresh: one per line) give access to the player's Discord account: in a folder of their
// own, owner only, never logged.
#define DISCORD_DIR RS_LOG_DIR "/discord"
#define DISCORD_TOKEN_FILE DISCORD_DIR "/token"
#define DISCORD_OLD_TOKEN_FILE RS_LOG_DIR "/discord_token" // 0.1.5 test builds: moved on start
#define DISCORD_TIMEOUT_US (8u * 1000000u)
#define DISCORD_FORM "application/x-www-form-urlencoded"
// A headless session lasts 20 min unless sent again: every 5 min, or after a change (at most one send per 15 s).
#define DISCORD_RESEND_US (300u * 1000000u)
#define DISCORD_MIN_GAP_US (15u * 1000000u)

static volatile int s_state = DISCORD_UNLINKED;
static volatile int s_link_req, s_unlink_req, s_quit_req, s_running;
static char s_code[16];
static const char *volatile s_status = "Not linked";
static char s_access[128], s_refresh[128];
static char s_session[512]; // the headless session's token, "" when none is up
static int s_no_assets;     // Discord refused the art asset once: sent without it from then on
static uint64_t s_started_ms;

// What to show: written by the game thread (discord_tick), read by the Discord thread.
typedef struct {
    char details[96], state[96], party[24];
    int size, most;
} Presence;
static Presence s_wanted;
static volatile int s_wanted_lock;
static void wanted_lock(void) { while (__sync_lock_test_and_set(&s_wanted_lock, 1)) sceKernelUsleep(50); }
static void wanted_unlock(void) { __sync_lock_release(&s_wanted_lock); }

int discord_state(void) { return s_state; }
const char *discord_link_code(void) { return s_state == DISCORD_LINKING && s_code[0] ? s_code : NULL; }
const char *discord_status_text(void) { return s_status; }
void discord_request_link(void) { s_link_req = 1; }
void discord_request_unlink(void) { s_unlink_req = 1; }

static void quit_now(void) {
    rs_log("OrbiSkate: quit from the menu");
    sceSystemServiceLoadExec("exit", NULL);
}
// The Discord thread clears the status first: a game the system closed cannot, and the status would stay up 20 min.
void discord_quit(void) {
    if (s_running)
        s_quit_req = 1;
    else
        quit_now();
}

// `"key": "value"` or `"key": number` anywhere in a reply (Discord puts a space after the colon in its OAuth replies, not
// in the others). Values read here never hold an escape.
static const char *json_value(const char *json, const char *key) {
    char pat[40];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p)
        return NULL;
    for (p += strlen(pat); *p == ' ' || *p == ':'; p++)
        ;
    return p;
}
static int json_str(const char *json, const char *key, char *out, size_t cap) {
    const char *p = json_value(json, key), *e;
    if (!p || *p++ != '"' || !(e = strchr(p, '"')) || (size_t)(e - p) >= cap)
        return 0;
    memcpy(out, p, (size_t)(e - p));
    out[e - p] = 0;
    return 1;
}
static long json_num(const char *json, const char *key, long fallback) {
    const char *p = json_value(json, key);
    return p && *p >= '0' && *p <= '9' ? strtol(p, NULL, 10) : fallback;
}

// A name for the JSON body: quotes, backslashes and control characters become spaces.
static void json_text(char *out, size_t cap, const char *s) {
    size_t n = 0;
    for (; *s && n + 1 < cap; s++)
        out[n++] = *s == '"' || *s == '\\' || (unsigned char)*s < 0x20 ? ' ' : *s;
    out[n] = 0;
}

static uint64_t unix_ms(void) {
    OrbisKernelTimeval tv;
    sceKernelGettimeofday(&tv);
    return (uint64_t)tv.tv_sec * 1000u + (uint64_t)tv.tv_usec / 1000u;
}

static void save_tokens(void) {
    sceKernelMkdir(DISCORD_DIR, 0700);
    int32_t fd = sceKernelOpen(DISCORD_TOKEN_FILE, RS_O_WRONLY | RS_O_CREAT | RS_O_TRUNC, 0600);
    if (fd < 0)
        return;
    char buf[sizeof(s_access) + sizeof(s_refresh) + 2];
    int n = s_access[0] ? snprintf(buf, sizeof(buf), "%s\n%s\n", s_access, s_refresh) : 0;
    if (n > 0)
        sceKernelWrite(fd, buf, (size_t)n);
    sceKernelClose(fd);
}

static void load_tokens(void) {
    char buf[sizeof(s_access) + sizeof(s_refresh) + 2] = {0};
    sceKernelMkdir(DISCORD_DIR, 0700);
    sceKernelRename(DISCORD_OLD_TOKEN_FILE, DISCORD_TOKEN_FILE); // fails, harmlessly, once moved
    int32_t fd = sceKernelOpen(DISCORD_TOKEN_FILE, 0, 0);
    s_access[0] = s_refresh[0] = 0;
    if (fd < 0)
        return;
    sceKernelRead(fd, buf, sizeof(buf) - 1);
    sceKernelClose(fd);
    char *nl = strchr(buf, '\n');
    if (!nl)
        return;
    *nl++ = 0;
    nl[strcspn(nl, "\r\n")] = 0;
    snprintf(s_access, sizeof(s_access), "%s", buf);
    snprintf(s_refresh, sizeof(s_refresh), "%s", nl);
}

// The token endpoint's reply: both tokens kept. Returns 1 if it had an access token.
static int take_tokens(const char *reply) {
    if (!json_str(reply, "access_token", s_access, sizeof(s_access)))
        return 0;
    if (!json_str(reply, "refresh_token", s_refresh, sizeof(s_refresh)))
        s_refresh[0] = 0;
    save_tokens();
    return 1;
}

static void forget_tokens(const char *why) {
    s_access[0] = s_refresh[0] = s_session[0] = 0;
    save_tokens();
    s_state = DISCORD_UNLINKED;
    s_status = why;
}

static char s_reply[2048];

// OAuth2 device flow: a code on screen, typed on discord.com/activate. Returns 1 once linked.
static int link_console(void) {
    char device[128], body[256];
    s_state = DISCORD_LINKING;
    s_code[0] = 0;
    s_status = "Asking Discord for a code...";
    int st = rs_http(1, DISCORD_API "/oauth2/device/authorize", DISCORD_FORM,
                     "client_id=" DISCORD_APP_ID "&scope=" DISCORD_SCOPE, NULL, s_reply, sizeof(s_reply), DISCORD_TIMEOUT_US);
    if (st != 200 || !json_str(s_reply, "device_code", device, sizeof(device)) || !json_str(s_reply, "user_code", s_code, sizeof(s_code))) {
        rs_log("OrbiSkate: discord: device code request -> HTTP %d %.200s", st, s_reply);
        s_code[0] = 0;
        s_state = DISCORD_UNLINKED;
        s_status = st ? "Discord refused the link request" : "Discord unreachable";
        return 0;
    }
    long interval = json_num(s_reply, "interval", 5), expires = json_num(s_reply, "expires_in", 300);
    interval = interval < 1 ? 1 : interval > 30 ? 30 : interval;
    rs_log("OrbiSkate: discord: link code %s at discord.com/activate (%ld s)", s_code, expires);
    char toast[96];
    snprintf(toast, sizeof(toast), "Discord code: %s\ndiscord.com/activate", s_code);
    rs_notify(toast);
    s_status = "Waiting for the code on discord.com/activate";
    snprintf(body, sizeof(body), "client_id=" DISCORD_APP_ID "&grant_type=urn%%3Aietf%%3Aparams%%3Aoauth%%3Agrant-type%%3Adevice_code&device_code=%s",
             device);
    uint64_t deadline = sceKernelGetProcessTime() + (uint64_t)expires * 1000000u;
    while (sceKernelGetProcessTime() < deadline && !s_unlink_req && !s_quit_req && cfg_enabled("discord")) {
        sceKernelUsleep((unsigned)interval * 1000000u);
        st = rs_http(1, DISCORD_API "/oauth2/token", DISCORD_FORM, body, NULL, s_reply, sizeof(s_reply), DISCORD_TIMEOUT_US);
        if (st == 200 && take_tokens(s_reply)) {
            s_code[0] = 0;
            s_state = DISCORD_LINKED;
            s_status = "Linked";
            rs_log("OrbiSkate: discord: linked");
            rs_notify("Discord linked");
            return 1;
        }
        if (strstr(s_reply, "slow_down"))
            interval += 5;
        else if (st && !strstr(s_reply, "authorization_pending")) { // denied or expired; transport errors (0) keep waiting
            rs_log("OrbiSkate: discord: link -> HTTP %d %.200s", st, s_reply);
            break;
        }
    }
    s_code[0] = 0;
    s_state = DISCORD_UNLINKED;
    s_status = "Not linked (code expired or refused)";
    return 0;
}

static int refresh(void) {
    char body[256];
    if (!s_refresh[0])
        return 0;
    snprintf(body, sizeof(body), "client_id=" DISCORD_APP_ID "&grant_type=refresh_token&refresh_token=%s", s_refresh);
    int st = rs_http(1, DISCORD_API "/oauth2/token", DISCORD_FORM, body, NULL, s_reply, sizeof(s_reply), DISCORD_TIMEOUT_US);
    rs_log("OrbiSkate: discord: token refresh -> HTTP %d", st);
    return st == 200 && take_tokens(s_reply);
}

static int post(const char *path, const char *body) {
    return rs_http(1, path, "application/json", body, s_access, s_reply, sizeof(s_reply), DISCORD_TIMEOUT_US);
}

static void end_session(void) {
    char body[sizeof(s_session) + 16];
    if (!s_session[0] || !s_access[0])
        return;
    snprintf(body, sizeof(body), "{\"token\":\"%s\"}", s_session);
    int st = post(DISCORD_API "/users/@me/headless-sessions/delete", body);
    rs_log("OrbiSkate: discord: status cleared -> HTTP %d", st);
    s_session[0] = 0;
}

// Shows `p`. Returns 1 once Discord has it.
static int send_presence(const Presence *p) {
    static char body[1536];
    char party[96] = "", assets[96] = "", session[sizeof(s_session) + 16] = "";
    if (p->size > 0)
        snprintf(party, sizeof(party), ",\"party\":{\"id\":\"%s\",\"size\":[%d,%d]}", p->party, p->size, p->most);
    if (!s_no_assets)
        snprintf(assets, sizeof(assets), ",\"assets\":{\"large_image\":\"" DISCORD_ASSET_ID "\",\"large_text\":\"OrbiSkate\"}");
    if (s_session[0])
        snprintf(session, sizeof(session), ",\"token\":\"%s\"", s_session);
    snprintf(body, sizeof(body),
             "{\"activities\":[{\"application_id\":\"" DISCORD_APP_ID "\",\"platform\":\"ps4\",\"type\":0,\"name\":\"OrbiSkate\","
             "\"details\":\"%s\",\"state\":\"%s\",\"timestamps\":{\"start\":%lu}%s%s}]%s}",
             p->details, p->state, (unsigned long)s_started_ms, assets, party, session);
    int st = post(DISCORD_API "/users/@me/headless-sessions", body);
    if (st == 401 && refresh())
        st = post(DISCORD_API "/users/@me/headless-sessions", body);
    if (st == 200) {
        if (!json_str(s_reply, "token", s_session, sizeof(s_session)))
            s_session[0] = 0;
        s_status = "Linked, status shown";
        return 1;
    }
    rs_log("OrbiSkate: discord: status -> HTTP %d %.300s", st, s_reply);
    if (st == 401) {
        forget_tokens("Not linked (Discord dropped the link)");
        rs_notify("Discord unlinked: link it again in the menu");
    } else if (st >= 400 && st < 500 && s_session[0]) {
        s_session[0] = 0; // the session expired on Discord's side: the next send starts a new one
    } else if (st == 400 && !s_no_assets) {
        s_no_assets = 1; // art asset refused: the next send goes without it
    } else
        s_status = st ? "Linked, Discord refused the status" : "Linked, Discord unreachable";
    return 0;
}

static void *discord_thread(void *arg) {
    // Same wait as the online thread: no TLS while the game boots on its own threads.
    for (int i = 0; i < 300 && !g_client; i++)
        sceKernelUsleep(200 * 1000);
    sceKernelUsleep(3 * 1000 * 1000);
    load_tokens();
    if (s_access[0]) {
        s_state = DISCORD_LINKED;
        s_status = "Linked";
    }
    Presence sent = {0};
    uint64_t sent_at = 0;
    s_running = 1;
    for (;;) {
        for (int i = 0; i < 10 && !s_quit_req; i++)
            sceKernelUsleep(100 * 1000);
        if (s_quit_req) {
            s_quit_req = 0;
            end_session();
            quit_now();
        }
        if (s_unlink_req) {
            s_unlink_req = s_link_req = 0;
            end_session();
            forget_tokens("Not linked");
            rs_log("OrbiSkate: discord: unlinked");
            continue;
        }
        if (s_link_req) {
            s_link_req = 0;
            if (s_state == DISCORD_UNLINKED && cfg_enabled("discord"))
                link_console();
        }
        if (s_state != DISCORD_LINKED)
            continue;
        if (!cfg_enabled("discord")) { // switched off in the menu: the status goes away, the link stays
            end_session();
            s_status = "Linked, status off";
            continue;
        }
        Presence now;
        wanted_lock();
        now = s_wanted;
        wanted_unlock();
        if (!now.details[0]) { // no skater in a level (boot, splash, loading, menus): nothing shown
            if (sent.details[0]) {
                end_session();
                memset(&sent, 0, sizeof(sent));
                sent_at = 0;
            }
            continue;
        }
        uint64_t t = sceKernelGetProcessTime();
        int changed = memcmp(&now, &sent, sizeof(now)) != 0;
        if (sent_at && t - sent_at < (changed ? DISCORD_MIN_GAP_US : DISCORD_RESEND_US))
            continue;
        sent_at = t; // a failed send waits as long as a change does before the next try
        if (send_presence(&now))
            sent = now;
        else
            memset(&sent, 0, sizeof(sent));
    }
    return NULL;
}

int discord_start(void) {
    s_started_ms = unix_ms();
    return rs_thread_start(discord_thread, NULL, 64 * 1024, "orbiskate_discord");
}

// ReSkate client_tick: "On <map>", then "Solo skating" or the session, with its player count.
void discord_tick(void) {
    static uint64_t s_next;
    uint64_t t = sceKernelGetProcessTime();
    if (t < s_next || s_state != DISCORD_LINKED)
        return;
    s_next = t + 2u * 1000000u;
    Presence p = {0};
    static int s_was_ready;
    if (!g_world_ready) { // the status is up only while the skater is in a level, not at boot or an update restart
        s_was_ready = 0;
        wanted_lock();
        s_wanted = p;
        wanted_unlock();
        return;
    }
    if (!s_was_ready) {
        s_was_ready = 1;
        s_started_ms = unix_ms(); // "elapsed" counts from entering the world
    }
    OnlineSession s;
    int here = session_map_here(), session = online_current(&s);
    char name[80];
    json_text(name, sizeof(name), here >= 0 ? travel_destination_name(here) : session ? s.map : "");
    if (name[0])
        snprintf(p.details, sizeof(p.details), "On %s", name);
    else
        snprintf(p.details, sizeof(p.details), "Skating");
    if (!session) {
        snprintf(p.state, sizeof(p.state), "Solo skating");
    } else {
        json_text(name, sizeof(name), s.name);
        // A session behind a password keeps its name to itself.
        if (s.locked || !name[0])
            snprintf(p.state, sizeof(p.state), s.locked ? "Private lobby" : "In a lobby");
        else
            snprintf(p.state, sizeof(p.state), "Lobby: %s", name);
        p.size = s.players;
        p.most = s.capacity > s.players ? s.capacity : s.players;
        snprintf(p.party, sizeof(p.party), "orbiskate-%u", (unsigned)s.id);
    }
    wanted_lock();
    s_wanted = p;
    wanted_unlock();
}
