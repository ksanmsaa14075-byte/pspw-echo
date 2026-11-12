// SPDX-License-Identifier: GPL-3.0-or-later
//
// Score HUD and trick feed. ReSkate: Extension/Skater/score_hud.cpp (ScoringHUDViewModel read through the UI model
// registry), trick_feed.cpp (the trick list read off the UI model's write of one value, hud_corner.cpp's hook),
// skater_events.cpp (the wipeout the trick watch needs, from the physics state selector).
// notes/re/skater_score_hud.md

#include "core/common.h"
#include "features/skater/score_hud.h"
#include <ctype.h>
#include <math.h>

static volatile int g_feed_on;

// ---- Wipeout (physics thread writes, any thread reads) ----

enum { kWipeout = 300 };
static volatile int g_wipeout;

void rs_score_hud_note_state(uint32_t state) {
    // ponytail: every selector (no local-skater check, as no_bail.c); offline there is one skater
    g_wipeout = state == kWipeout;
}

// ---- Score HUD (game thread) ----

#if defined(ADDR_UI_MANAGER)
typedef uint64_t (*model_record_fn)(uint64_t mgr, uint64_t handle, uint8_t);
typedef uint64_t (*model_value_fn)(uint64_t mgr, uint64_t handle, uint8_t, uint8_t);

#define SCORE_SCHEMA 0x9b74fc7cu // ScoringHUDViewModel (hud_corner.h score_view_schema)
enum { F_LINE, F_SLAM, F_MULT, F_ACTION, F_HEADER, F_DESCRIPTOR, F_STATE, F_COUNT };
static const uint32_t k_hashes[F_COUNT] = {1086322279u, 2943226809u, 1782700230u, 2058053468u,
                                           3018447676u, 3894822438u, 2134799591u};
static const char *const k_names[F_COUNT] = {"LineScore",      "IsSlam",             "Multiplier",   "ActionActive",
                                             "SequenceHeader", "SequenceDescriptor", "SequenceState"};

static model_record_fn g_record;
static model_value_fn g_value;
static uint64_t g_mgr, g_handle, g_type;
static int g_off[F_COUNT], g_size[F_COUNT]; // offset -1: field missing
static RsScoreHud g_hud;

// Null-tolerant reads, as hub.c: a failed lookup gives 0.
#define RS_LOW 0x10000ull
static uint64_t rd64(uint64_t at) { return at >= RS_LOW ? *(const volatile uint64_t *)at : 0; }
static uint32_t rd32(uint64_t at) { return at >= RS_LOW ? *(const volatile uint32_t *)at : 0; }
static uint16_t rd16(uint64_t at) { return at >= RS_LOW ? *(const volatile uint16_t *)at : 0; }
static unsigned kind(uint64_t type) { return (rd16(rd64(type) + 4) >> 5) & 31; }
static unsigned size_of(uint64_t type) { return kind(type) == 3 ? 8 : rd16(rd64(type) + 6); }

// hub.c type_of (PC model_type, inlined on PS4; notes/re/ui_hub_tiles.md).
static uint64_t type_of(uint64_t handle) {
    uint64_t rec = handle ? g_record(g_mgr, handle, 0) : 0;
    if (!rec)
        return 0;
    uint64_t entry = rd64(g_mgr + 0x600) + 72ull * (rd16(rec + 4) & 0x7fff);
    uint64_t begin = rd64(entry + 8);
    return begin != rd64(entry + 16) ? rd64(begin) : 0;
}

// hub.c for_roots, first root of the schema only (ReSkate takes roots.front()).
static int bind(void) {
    uint64_t first = rd64(g_mgr + 0x98), last = rd64(g_mgr + 0xa0);
    uint64_t table = rd64(g_mgr + 0x600), table_end = rd64(g_mgr + 0x608);
    if (!first || last < first || (last - first) % 40 || last - first > 131072ull * 40 || !table || table_end < table ||
        (table_end - table) % 72)
        return 0;
    uint64_t types = (table_end - table) / 72;
    for (uint64_t at = first; at < last; at += 40) {
        uint16_t t = rd16(at + 24);
        if (rd32(at + 28) != ~0u || !rd64(at + 8) || t >= types)
            continue;
        uint64_t begin = rd64(table + t * 72ull + 8), candidate = begin ? rd64(begin) : 0;
        if (!candidate || rd32(rd64(candidate)) != SCORE_SCHEMA || kind(candidate) != 2)
            continue;
        uint64_t handle = rd64(at + 16);
        if (type_of(handle) != candidate)
            continue;
        uint64_t meta = rd64(candidate), fields = rd64(meta + 0x60);
        unsigned count = rd16(meta + 0x2a), found = 0, unit = size_of(candidate);
        char layout[256];
        int n = 0;
        for (int f = 0; f < F_COUNT; f++) {
            g_off[f] = -1;
            for (unsigned i = 0; i < count && i < 128; i++) {
                uint64_t e = fields + i * 24ull;
                if (rd32(e) != k_hashes[f])
                    continue;
                unsigned off = rd16(e + 8), size = size_of(rd64(e + 16));
                if (off + (size < 8 ? size : 8) <= unit) {
                    g_off[f] = (int)off, g_size[f] = (int)size;
                    found++;
                }
                break;
            }
            if (n < (int)sizeof(layout) - 40)
                n += snprintf(layout + n, sizeof(layout) - n, g_off[f] < 0 ? " %s:missing" : " %s@+0x%x:%d",
                              k_names[f], g_off[f], g_size[f]);
        }
        rs_log("OrbiSkate: [+%lu ms] score hud: ScoringHUDViewModel 0x%lx (%u bytes)%s", elapsed_ms(),
               (unsigned long)handle, unit, layout);
        if (!found)
            return 0;
        g_handle = handle, g_type = candidate;
        return 1;
    }
    return 0;
}

static float score_at(uint64_t at, int f) {
    if (g_off[f] < 0 || g_size[f] != 4)
        return 0.0f;
    float v = *(const volatile float *)(at + g_off[f]);
    int32_t i = *(const volatile int32_t *)(at + g_off[f]);
    if (isfinite(v) && (v == 0.0f || (fabsf(v) > 1e-3f && fabsf(v) < 1e9f)))
        return v;
    return (float)i;
}

// A label's text: the first 8 bytes of the label are a pointer to its characters. Printable text only.
static void text_at(uint64_t at, int f, char *out, size_t n) {
    out[0] = 0;
    if (g_off[f] < 0 || g_size[f] < 8)
        return;
    read_cstr(*(const volatile uint64_t *)(at + g_off[f]), out, n);
    for (char *c = out; *c; c++)
        if ((unsigned char)*c < 0x20 || (unsigned char)*c >= 0x7f) {
            out[0] = 0;
            return;
        }
}

// ReSkate TrickWatch::update: a trick starts while ActionActive is on; its points show in LineScore within 20 ticks
// after it goes off (LineScore = unscaled points x Multiplier); a slam or a wipeout breaks it.
#define UNSCALED(s, m) ((m) > 0.01f ? (s) / (m) : (s))
static void watch_trick(RsScoreHud *h, int wipeout) {
    static int seen, action, waiting;
    static float score, mult;
    if (!seen)
        seen = 1, score = h->line_score, mult = h->multiplier;
    if (h->slam || wipeout) {
        if (action || waiting)
            h->broken++;
        action = waiting = 0;
        score = h->line_score, mult = h->multiplier;
        return;
    }
    if (h->action) {
        action = 1, waiting = 0;
        return;
    }
    if (action)
        action = 0, waiting = 20;
    if (waiting > 0) {
        if (h->line_score > score + 0.5f) {
            float scale = h->multiplier > 0.01f ? h->multiplier : 1.0f;
            float points = (UNSCALED(h->line_score, h->multiplier) - UNSCALED(score, mult)) * scale;
            h->last_points = points > 0.0f ? points : 0.0f, h->last_multiplier = scale;
            h->landed++;
            score = h->line_score, mult = h->multiplier, waiting = 0;
            return;
        }
        if (--waiting > 0)
            return;
    }
    score = h->line_score, mult = h->multiplier;
}

void rs_score_hud_tick(void) {
    static int state; // 0 unchecked, 1 ready, -1 off
    static unsigned long next_look;
    g_feed_on = cfg_enabled("trick_feed");
    if (state < 0 || !cfg_enabled("score_hud"))
        return;
    if (!state) {
        g_record = (model_record_fn)checked_function("model_record");
        g_value = (model_value_fn)checked_function("model_value");
        state = g_record && g_value ? 1 : -1;
        if (state < 0) {
            rs_log("OrbiSkate: score hud: model_record/model_value MISMATCH, score HUD off");
            return;
        }
    }
    uint64_t ui = *(const volatile uint64_t *)(g_base + ADDR_UI_MANAGER);
    uint64_t mgr = ui >= RS_LOW ? *(const volatile uint64_t *)(ui + ADDR_UI_MODEL) : 0;
    if (mgr != g_mgr)
        g_mgr = mgr, g_handle = 0;
    if (!g_mgr) {
        g_hud.ready = 0;
        return;
    }
    if (g_handle && type_of(g_handle) != g_type)
        g_handle = 0;
    if (!g_handle) {
        g_hud.ready = 0;
        unsigned long now = elapsed_ms();
        if (now < next_look || (next_look = now + 1000, !bind()))
            return;
    }
    uint64_t at = g_value(g_mgr, g_handle, 0, 1);
    if (!at || !readable(at, size_of(g_type), NULL, NULL)) {
        g_handle = 0, g_hud.ready = 0;
        return;
    }
    RsScoreHud h = g_hud; // keeps the trick watch's counts
    h.ready = 1;
    h.line_score = score_at(at, F_LINE);
    h.multiplier = score_at(at, F_MULT);
    h.slam = g_off[F_SLAM] >= 0 && *(const volatile uint8_t *)(at + g_off[F_SLAM]) != 0;
    h.action = g_off[F_ACTION] >= 0 && *(const volatile uint8_t *)(at + g_off[F_ACTION]) != 0;
    h.sequence_state = g_off[F_STATE] >= 0 && g_size[F_STATE] >= 4 ? *(const volatile uint32_t *)(at + g_off[F_STATE]) : 0;
    text_at(at, F_HEADER, h.header, sizeof(h.header));
    text_at(at, F_DESCRIPTOR, h.descriptor, sizeof(h.descriptor));
    watch_trick(&h, g_wipeout);
    if (h.slam != g_hud.slam || strcmp(h.header, g_hud.header) != 0) {
        static int said;
        if (said++ < 100)
            rs_log("OrbiSkate: [+%lu ms] score hud: '%s' / '%s' state %u, slam %d, line %.0f x%.1f", elapsed_ms(), h.header,
                   h.descriptor, h.sequence_state, h.slam, (double)h.line_score, (double)h.multiplier);
    }
    g_hud = h; // ponytail: no lock, the menu may read a half-copied struct for one frame
}

void rs_score_hud(RsScoreHud *out) { *out = g_hud; }
#else
void rs_score_hud_tick(void) { g_feed_on = cfg_enabled("trick_feed"); }
void rs_score_hud(RsScoreHud *out) { memset(out, 0, sizeof(*out)); }
#endif

// ---- Trick feed (any thread: the game's UI writes) ----

typedef uint64_t (*model_write_fn)(uint64_t mgr, uint64_t handle, uint64_t type, const void *value, uint64_t flag);
static Detour g_write_detour;
static volatile int g_write_hooked;

#define FEED_SIZE 16
static RsTrickNote g_notes[FEED_SIZE];
static volatile uint32_t g_note_count; // total pushed; newest at (count - 1) % FEED_SIZE
static volatile int g_feed_lock;
// g_feed_on: cfg trick_feed, copied each client tick: no key lookup on the UI write path

// SmokeyDawg58's members of the trick list entries (PC trick_feed.cpp); low 16 bits of the handle.
enum {
    M_NAME = 0x0002, M_SIDE = 0x009c, M_LANDING = 0x0034, M_BODY_SPIN = 0x00bc, M_BOARD_SPIN = 0x00ac,
    M_STANCE = 0x004e, M_LATE = 0x007c, M_DARKFLIP = 0x010d, M_DARKCATCH = 0x00fd
};

static int starts(const char *s, const char *p) { return strncmp(s, p, strlen(p)) == 0; }

// Some names arrive as the game's string keys, localised later by its own HUD ("BS_ID_TRICK_BSBONELESS..." for a BS fastplant, user
// report 0.1.8): "<side>_ID_TRICK_<side><NAME>" becomes "<side> Name", "ID_TRICK_BS" becomes "BS". Other text is left alone.
// ponytail: key words, not the game's localised name (BSBONELESS reads "Boneless", the HUD says Fastplant); the string table lookup
// is not located on PS4.
static void pretty_key(char *t) {
    char *k = strstr(t, "ID_TRICK_"), out[48], side[8] = "";
    size_t n = 0, sl = k ? (size_t)(k - t) : 0;
    if (!k)
        return;
    if (sl && sl < sizeof(side) && t[sl - 1] == '_')
        memcpy(side, t, sl - 1), side[sl - 1] = 0;
    const char *r = k + 9;
    if (side[0] && starts(r, side))
        r += strlen(side);
    if (side[0])
        n = (size_t)snprintf(out, sizeof(out), "%s", side);
    while (*r) { // words split on '_': two letters or fewer stay upper case (BS, FS), longer ones get a capital
        size_t w = strcspn(r, "_");
        if (w && n + w + 2 < sizeof(out)) {
            if (n)
                out[n++] = ' ';
            for (size_t i = 0; i < w; i++)
                out[n++] = i && w > 2 ? (char)tolower((unsigned char)r[i]) : r[i];
        }
        r += w + (r[w] == '_');
    }
    out[n] = 0;
    if (n)
        strcpy(t, out);
}

// Readable text at `p`: ASCII, or UTF-16 with every other byte zero; empty when not.
static void feed_text(uint64_t p, char *out, size_t n) {
    void *end = NULL;
    out[0] = 0;
    if (p < 0x10000ull || !readable(p, 1, NULL, &end))
        return;
    size_t max = (uintptr_t)end - p < 96 ? (uintptr_t)end - p : 96, i = 0, k = 0;
    const volatile unsigned char *b = (const volatile unsigned char *)p;
    for (; i < max && i < n - 1 && b[i]; i++) {
        if (b[i] < 0x20 || b[i] >= 0x7f)
            break;
        out[i] = (char)b[i];
    }
    out[i] = 0;
    if (i >= 3 && (i == max || i == n - 1 || !b[i]))
        return;
    for (i = 0; i + 1 < max && k < n - 1 && (b[i] || b[i + 1]); i += 2) {
        if (b[i + 1] || b[i] < 0x20 || b[i] >= 0x7f) {
            out[0] = 0;
            return;
        }
        out[k++] = (char)b[i];
    }
    out[k] = 0;
    if (k < 3)
        out[0] = 0;
}

static int readable_name(const char *t) {
    int letter = 0;
    for (; *t; t++) {
        char c = *t;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))
            letter = 1;
        else if (!(c >= '0' && c <= '9') && !strchr(" -'.&/!_", c))
            return 0;
    }
    return letter;
}

static void push_note(char kind, const char *text) {
    while (__sync_lock_test_and_set(&g_feed_lock, 1))
        ;
    RsTrickNote *n = &g_notes[g_note_count % FEED_SIZE];
    n->kind = kind;
    strncpy(n->text, text, sizeof(n->text) - 1);
    n->text[sizeof(n->text) - 1] = 0;
    g_note_count++;
    __sync_lock_release(&g_feed_lock);
    static volatile int said;
    if (__sync_add_and_fetch(&said, 1) <= 40)
        rs_log("OrbiSkate: [+%lu ms] trick feed: %c '%s'", elapsed_ms(), kind, text);
}

static void tap(uint64_t handle, uint64_t type, const void *value) {
    uint32_t m = (uint32_t)(handle & 0xffff);
    if (m != M_NAME && m != M_SIDE && m != M_LANDING && m != M_BODY_SPIN && m != M_BOARD_SPIN && m != M_STANCE &&
        m != M_LATE && m != M_DARKFLIP && m != M_DARKCATCH)
        return;
#if defined(ADDR_STRING_TYPE)
    if (m == M_NAME && type != g_base + ADDR_STRING_TYPE)
        return;
#endif
    if (!readable((uintptr_t)value, 8, NULL, NULL))
        return;
    uint64_t first = *(const volatile uint64_t *)value;
    char text[48];
    feed_text(first, text, sizeof(text));
    if (m == M_NAME && text[0] && !readable_name(text)) { // some names sit one pointer further in (dark flips)
        uint64_t inner = readable(first, 8, NULL, NULL) ? *(const volatile uint64_t *)first : 0;
        feed_text(inner, text, sizeof(text));
        if (!readable_name(text))
            return;
    }
    if (!text[0] && m == M_NAME && first && first < 0x100000000ull)
        snprintf(text, sizeof(text), "Trick #%lx", (unsigned long)first);
    if (!text[0])
        return;
    char kind = 'n';
    switch (m) {
    case M_SIDE:
        if (!starts(text, "ID_TRICK_"))
            return;
        kind = 's';
        break;
    case M_LANDING:
        if (!starts(text, "ID_TRICK_LANDING"))
            return;
        kind = 'l';
        break;
    case M_BODY_SPIN:
        if (strspn(text, "0123456789") != strlen(text))
            return;
        kind = 'b';
        break;
    case M_BOARD_SPIN:
        if (starts(text, "ID_") || strlen(text) > 16)
            return;
        kind = 'r';
        break;
    case M_STANCE:
        if (!starts(text, "ID_STANCE_"))
            return;
        kind = 'k';
        break;
    case M_LATE:
    case M_DARKFLIP:
    case M_DARKCATCH:
        if (m == M_LATE ? strcmp(text, "Late") != 0 : !starts(text, "ID_TRICK_DARK"))
            return;
        strcpy(text, m == M_LATE ? "Late" : m == M_DARKFLIP ? "Darkflip" : "Dark Catch");
        kind = 'm';
        break;
    }
    if (kind == 'n' || kind == 's')
        pretty_key(text);
    push_note(kind, text);
}

static uint64_t model_write_hook(uint64_t mgr, uint64_t handle, uint64_t type, const void *value, uint64_t flag) {
    if (g_feed_on && handle && value)
        tap(handle, type, value);
    return ((model_write_fn)g_write_detour.StubPtr)(mgr, handle, type, value, flag);
}


// ---- Trick ticker names (game thread: the game's own HUD resolving its labels) ----

// The game's localized key resolvers (one vtable, notes/re/progression_string_get.md) copy the raw key and return false when the
// key is missing from the string table, so the game's ticker shows "BS ID_TRICK_BSBOOST" (user report 0.1.8). On that miss
// only, an ID_TRICK_ key is retried without the repeated side ("ID_TRICK_BOOST"), else replaced by its key words ("Boost").
typedef _Bool (*resolve_key_fn)(uint64_t obj, const char *key, char *buf, uint32_t cap);
typedef _Bool (*resolve_fmt_fn)(uint64_t obj, char *buf, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);
static Detour g_resolve_detour, g_fmt_detour, g_fmt_n_detour, g_args_detour;
static volatile int g_resolve_hooked, g_fmt_hooked, g_fmt_n_hooked, g_args_hooked;

static _Bool fix_missing_key(uint64_t obj, const char *key, char *buf, uint32_t cap, const char *via) {
    static volatile int said_other;
    const char *k;
    if (!key || !buf || cap < 16 || strlen(key) >= 64 || !(k = strstr(key, "ID_TRICK_"))) {
        if (key && __sync_add_and_fetch(&said_other, 1) <= 20) // which resolver the ticker uses: diagnostic, capped
            rs_log("OrbiSkate: [+%lu ms] trick names: %s miss '%.63s'", elapsed_ms(), via, key);
        return 0;
    }
    char side[8] = "", alt[80], text[64];
    size_t sl = (size_t)(k - key);
    if (sl && sl < sizeof(side) && key[sl - 1] == '_')
        memcpy(side, key, sl - 1), side[sl - 1] = 0;
    const char *r = k + 9, *strip = side[0] ? side : starts(r, "BS") ? "BS" : starts(r, "FS") ? "FS" : "";
    if (strip[0] && starts(r, strip) && r[strlen(strip)])
        r += strlen(strip);
    snprintf(alt, sizeof(alt), "ID_TRICK_%s", r);
    int how = g_resolve_hooked && strcmp(alt, key) != 0 &&
              ((resolve_key_fn)g_resolve_detour.StubPtr)(obj, alt, text, sizeof(text));
    if (!how) { // "ID_TRICK_BONELESSBACKGRAB" reads "Bonelessbackgrab"
        pretty_key(alt);
        snprintf(text, sizeof(text), "%s", alt);
    }
    snprintf(buf, cap, "%s%s%s", side, side[0] ? " " : "", text);
    static volatile int said;
    if (__sync_add_and_fetch(&said, 1) <= 30)
        rs_log("OrbiSkate: [+%lu ms] trick names: %s '%s' missing, now '%s' (%s)", elapsed_ms(), via, key, buf,
               how ? "string table, side stripped" : "key words");
    return 1;
}

// +0x00 (obj, key, buf, cap)
static _Bool resolve_key_hook(uint64_t obj, const char *key, char *buf, uint32_t cap) {
    _Bool ok = ((resolve_key_fn)g_resolve_detour.StubPtr)(obj, key, buf, cap);
    return ok || fix_missing_key(obj, key, buf, cap, "key");
}
// +0x38 (obj, buf[1024], key, args)
static _Bool resolve_fmt_hook(uint64_t obj, char *buf, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    _Bool ok = ((resolve_fmt_fn)g_fmt_detour.StubPtr)(obj, buf, a3, a4, a5, a6);
    return ok || fix_missing_key(obj, (const char *)a3, buf, 1024, "format");
}
// +0x48 (obj, buf, cap, key, args)
static _Bool resolve_fmt_n_hook(uint64_t obj, char *buf, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    _Bool ok = ((resolve_fmt_fn)g_fmt_n_detour.StubPtr)(obj, buf, a3, a4, a5, a6);
    return ok || fix_missing_key(obj, (const char *)a4, buf, (uint32_t)a3, "format_n");
}
// +0x58 (obj, buf, cap, key, args)
static _Bool resolve_args_hook(uint64_t obj, char *buf, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    _Bool ok = ((resolve_fmt_fn)g_args_detour.StubPtr)(obj, buf, a3, a4, a5, a6);
    return ok || fix_missing_key(obj, (const char *)a4, buf, (uint32_t)a3, "args");
}

void hook_trick_feed(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; sub rsp,0x68  (17 bytes, no RIP use)
    static const uint8_t displaced[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                          0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x68};
    install_logging_hook("trick_feed_hooks", "model_write", &g_write_detour, (void *)model_write_hook, displaced,
                         sizeof(displaced), &g_write_hooked);
    // Resolvers: push rbp; mov rbp,rsp; push r15..r12; push rbx, then sub rsp,0x18 (17 bytes) / sub rsp,0xb8 (20) / push rax (14).
    // No RIP use in those bytes; the stack guard load follows.
    static const uint8_t pro[17] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                    0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x18};
    static const uint8_t pro_b8[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                       0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xb8, 0x00, 0x00, 0x00};
    install_logging_hook("trick_names", "resolve_localized_key", &g_resolve_detour, (void *)resolve_key_hook, pro, 17,
                         &g_resolve_hooked);
    install_logging_hook("trick_names", "resolve_key_format", &g_fmt_detour, (void *)resolve_fmt_hook, pro_b8, 20,
                         &g_fmt_hooked);
    install_logging_hook("trick_names", "resolve_key_format_n", &g_fmt_n_detour, (void *)resolve_fmt_n_hook, pro_b8, 20,
                         &g_fmt_n_hooked);
    static const uint8_t pro_rax[14] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x50};
    install_logging_hook("trick_names", "resolve_key_args", &g_args_detour, (void *)resolve_args_hook, pro_rax, 14,
                         &g_args_hooked);
}

int rs_trick_feed_hooked(void) { return g_write_hooked; }

int rs_trick_feed(RsTrickNote *out, int max) {
    while (__sync_lock_test_and_set(&g_feed_lock, 1))
        ;
    uint32_t total = g_note_count;
    int n = 0;
    for (; n < max && (uint32_t)n < total && n < FEED_SIZE; n++)
        out[n] = g_notes[(total - 1 - n) % FEED_SIZE];
    __sync_lock_release(&g_feed_lock);
    return n;
}
