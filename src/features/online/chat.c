// SPDX-License-Identifier: GPL-3.0-or-later

// Session chat and log in the bottom-right corner, as ReSkate's (Extension/UI/Overlay/chat_overlay.cpp): the newest lines stay up
// for a few seconds and fade, and take no input; a press of the touchpad opens the system keyboard (features/online/ime.c) and the
// text goes to the other players as an 'M' datagram beside the pose ones ('C' is the skater's outfit). Config key `chat`.
//
// The lines are the players' messages plus the session's own events, ReSkate's server lines: joined, players in and out, the map the
// host is on, how a session ended, server errors. The feed is only written by this file and read from the overlay thread: each entry
// carries its own sequence word, so a reader skips the one being written instead of taking half a line.

#include "core/common.h"

#include "features/console/console.h"
#include "features/online/chat.h"
#include "features/online/ime.h"


typedef struct {
    volatile uint32_t seq; // odd while written
    ChatLine line;
    uint64_t at_us;
} chat_entry;
static chat_entry g_feed[RS_CHAT_KEEP];
static volatile unsigned g_written; // lines ever written; modulo RS_CHAT_KEEP, the next slot

// The senders' colours (ReSkate's palette), one per name so a player keeps theirs.
static uint32_t sender_colour(const char *name) {
    static const uint32_t palette[] = {0xff00c4ffu, 0xff71d463u, 0xff7a7affu, 0xffff92beu, 0xfffacd5eu, 0xff5aa0ffu};
    uint32_t hash = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)name; *p; p++)
        hash = (hash ^ *p) * 16777619u;
    return palette[(hash ^ (hash >> 15)) % (sizeof(palette) / sizeof(palette[0]))];
}

static void add_line(const char *name, const char *text, uint32_t colour) {
    if (!text || !text[0])
        return;
    chat_entry *e = &g_feed[__sync_fetch_and_add(&g_written, 1) % RS_CHAT_KEEP];
    __atomic_add_fetch(&e->seq, 1, __ATOMIC_ACQ_REL);
    memset(&e->line, 0, sizeof(e->line)); // the bytes past the terminator too: the overlay compares lines whole
    snprintf(e->line.name, sizeof(e->line.name), "%s", name && name[0] ? name : "");
    snprintf(e->line.text, sizeof(e->line.text), "%s", text);
    e->line.colour = colour;
    e->at_us = sceKernelGetProcessTime();
    __atomic_add_fetch(&e->seq, 1, __ATOMIC_ACQ_REL);
}

static void session_line(const char *text) { add_line("", text, RS_CHAT_COLOUR); }

// Bounded copy without the characters that would break the drawing of a line: control codes, and a run cut inside a UTF-8 sequence.
static void clean(char *dst, size_t cap, const char *src, size_t len) {
    size_t n = 0;
    while (len && (*src == ' ' || *src == '\t' || (unsigned char)*src < 0x20))
        src++, len--;
    for (; n + 1 < cap && len; len--) {
        unsigned char c = (unsigned char)*src++;
        if (c < 0x20)
            continue;
        dst[n++] = (char)c;
    }
    while (n && (dst[n - 1] == ' ' || dst[n - 1] == '\t'))
        n--;
    dst[n] = 0;
}

void chat_console_line(const char *text, int error) { add_line("", text, error ? 0xff7a7affu : RS_CHAT_COLOUR); }

int chat_enabled(void) { return cfg_enabled("chat"); }

void chat_receive(int src_slot, const uint8_t *buf, size_t len) {
    if (!chat_enabled() || !buf || len < 3 || buf[0] != RS_CHAT_MAGIC || src_slot == online_slot())
        return;
    unsigned name_len = buf[2];
    if (3 + (size_t)name_len > len)
        return;
    char name[RS_CHAT_NAME + 1], text[RS_CHAT_TEXT + 1];
    clean(name, sizeof(name), (const char *)buf + 3, name_len);
    clean(text, sizeof(text), (const char *)buf + 3 + name_len, len - 3 - (size_t)name_len);
    if (!text[0])
        return;
    add_line(name, text, sender_colour(name));
}

static void own_name(char *out, size_t n) {
    OnlineMember rows[ONLINE_MEMBERS_MAX];
    int me = online_slot(), count = online_members(rows, ONLINE_MEMBERS_MAX);
    for (int i = 0; i < count; i++)
        if (rows[i].slot == me && rows[i].name[0]) {
            snprintf(out, n, "%s", rows[i].name);
            return;
        }
    snprintf(out, n, "You");
}

int chat_say(const char *text) {
    if (!chat_enabled() || online_state() != ONLINE_IN_SESSION || !text)
        return 0;
    char said[RS_CHAT_TEXT + 1];
    clean(said, sizeof(said), text, strlen(text));
    if (!said[0])
        return 0;
    char name[RS_CHAT_NAME + 1];
    own_name(name, sizeof(name));
    uint8_t pkt[3 + RS_CHAT_NAME + RS_CHAT_TEXT];
    size_t name_len = strlen(name), text_len = strlen(said);
    pkt[0] = RS_CHAT_MAGIC, pkt[1] = 0, pkt[2] = (uint8_t)name_len;
    memcpy(pkt + 3, name, name_len);
    memcpy(pkt + 3 + name_len, said, text_len);
    if (!online_send(ONLINE_BROADCAST, pkt, 3 + name_len + text_len)) {
        session_line("Not sent: the session is not connected");
        return 0;
    }
    add_line(name, said, sender_colour(name));
    return 1;
}

void chat_input_tick(void) {
    static int typing, warned;
    if (typing) {
        char text[RS_CHAT_TEXT + 1];
        int r = ime_poll(text, sizeof(text));
        if (r == IME_RUNNING) {
            overlay_pad_chat_press(); // a press seen while the keyboard is up would open it again once this one is done
            return;
        }
        overlay_pad_chat_press(); // same, for the press that closed the keyboard
        typing = 0;
        overlay_pad_chat_capture(0); // the game gets its pad back, and the next press only counts once the touchpad is up
        if (r == IME_DONE) {
            const int slash = text[0] == '/';
            if (slash || online_state() != ONLINE_IN_SESSION)
                console_submit(text + slash); // a developer console line (untested on console)
            else
                chat_say(text);
        }
        return;
    }
    const int pressed = overlay_pad_chat_press(); // read whatever happens: a press outside a session is not kept for later
    if (!pressed || !chat_enabled() || overlay_menu_open())
        return;
    if (ime_open(online_state() == ONLINE_IN_SESSION ? "Chat (/ for a console command)" : "Console", "", RS_CHAT_TEXT)) {
        typing = 1;
        overlay_pad_chat_capture(1); // the game keeps an idle pad while typing
    } else if (!warned++) {
        rs_log("OrbiSkate: chat: the keyboard did not open, chat stays closed");
    }
}

int chat_rows(ChatLine *out, uint64_t *at_us, int max) {
    if (!chat_enabled())
        return 0;
    unsigned total = __atomic_load_n(&g_written, __ATOMIC_ACQUIRE);
    unsigned first = total > RS_CHAT_KEEP ? total - RS_CHAT_KEEP : 0;
    uint64_t now = sceKernelGetProcessTime();
    int n = 0;
    for (unsigned i = total; i > first && n < max; i--) {
        const chat_entry *e = &g_feed[(i - 1) % RS_CHAT_KEEP];
        uint32_t seq = __atomic_load_n(&e->seq, __ATOMIC_ACQUIRE);
        if (seq & 1)
            continue; // being written: the next pass takes it
        ChatLine line = e->line;
        uint64_t at = e->at_us;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&e->seq, __ATOMIC_ACQUIRE) != seq || !line.text[0] || now - at >= RS_CHAT_HOLD_US + RS_CHAT_FADE_US)
            continue;
        out[n] = line, at_us[n] = at, n++;
    }
    for (int i = 0; i < n / 2; i++) { // newest first above, oldest first out
        ChatLine line = out[i];
        uint64_t at = at_us[i];
        out[i] = out[n - 1 - i], at_us[i] = at_us[n - 1 - i];
        out[n - 1 - i] = line, at_us[n - 1 - i] = at;
    }
    return n;
}

int chat_history(ChatLine *out, uint64_t *at_us, int max, unsigned *written) {
    unsigned total = chat_enabled() ? __atomic_load_n(&g_written, __ATOMIC_ACQUIRE) : 0;
    *written = total;
    unsigned first = total > RS_CHAT_KEEP ? total - RS_CHAT_KEEP : 0;
    if (max > 0 && total - first > (unsigned)max)
        first = total - (unsigned)max;
    int n = 0;
    for (unsigned i = first; i < total && n < max; i++) {
        const chat_entry *e = &g_feed[i % RS_CHAT_KEEP];
        uint32_t seq = __atomic_load_n(&e->seq, __ATOMIC_ACQUIRE);
        if (seq & 1)
            continue;
        ChatLine line = e->line;
        uint64_t at = e->at_us;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&e->seq, __ATOMIC_ACQUIRE) != seq || !line.text[0])
            continue;
        out[n] = line, at_us[n] = at, n++;
    }
    return n;
}

void chat_tick(void) {
    static int last_state = -1, baseline = 0, ticks;
    static char last_dest[65], last_error[64];
    static OnlineMember members[ONLINE_MEMBERS_MAX];
    static int member_count;
    if (!chat_enabled()) {
        last_state = -1;
        return;
    }
    int state = online_state();
    if (state != last_state) {
        if (state == ONLINE_IN_SESSION) {
            OnlineSession s;
            char text[96];
            if (online_current(&s) && s.name[0])
                snprintf(text, sizeof(text), "Joined %s", s.name);
            else
                snprintf(text, sizeof(text), "Joined the session");
            session_line(text);
            last_dest[0] = 0;
            member_count = 0;
            baseline = 1; // the players already there are not newcomers
        } else if (last_state == ONLINE_IN_SESSION) {
            const char *why = online_ended();
            char text[96];
            if (why && why[0])
                snprintf(text, sizeof(text), "Session ended: %s", why);
            else
                snprintf(text, sizeof(text), "Left the session");
            session_line(text);
        } else if (state == ONLINE_LOGGED_IN) {
            session_line("Connected");
        }
        last_state = state;
    }
    const char *error = online_last_error();
    if ((error ? error : "")[0] && strcmp(error, last_error) != 0) {
        char text[96];
        snprintf(last_error, sizeof(last_error), "%s", error);
        snprintf(text, sizeof(text), "Error: %s", error);
        session_line(text);
    } else if (!error || !error[0]) {
        last_error[0] = 0;
    }
    if (state != ONLINE_IN_SESSION)
        return;
    if (ticks++ % 15 == 0) { // the member list, at most four times a second
        OnlineMember rows[ONLINE_MEMBERS_MAX];
        int n = online_members(rows, ONLINE_MEMBERS_MAX), me = online_slot();
        for (int i = 0; i < n; i++) {
            if (rows[i].slot == me || !rows[i].name[0] || !rows[i].connected)
                continue;
            int known = 0;
            for (int j = 0; j < member_count; j++)
                known |= members[j].slot == rows[i].slot;
            if (!known && !baseline)
                add_line(rows[i].name, "joined the session", sender_colour(rows[i].name));
        }
        for (int j = 0; j < member_count; j++) {
            int still = 0;
            for (int i = 0; i < n; i++)
                still |= rows[i].slot == members[j].slot && rows[i].connected;
            if (!still && members[j].name[0] && members[j].slot != me)
                add_line(members[j].name, "left the session", sender_colour(members[j].name));
        }
        memcpy(members, rows, (size_t)n * sizeof(rows[0]));
        member_count = n;
        baseline = 0;
    }
    OnlineSession s;
    if (online_current(&s) && s.destination[0] && strcmp(s.destination, last_dest) != 0) {
        char text[96];
        if (last_dest[0]) {
            snprintf(text, sizeof(text), "Map: %s", s.destination);
            session_line(text);
        }
        snprintf(last_dest, sizeof(last_dest), "%s", s.destination);
    }
}
