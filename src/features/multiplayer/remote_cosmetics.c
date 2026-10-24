// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/multiplayer/remote_board.h"
#include "features/multiplayer/remote_cosmetics.h"

#if defined(ADDR_MP_ENTITY_INIT_DATA_VTABLE) && defined(ADDR_CUST_RECIPE) && defined(ADDR_RECIPE_TEMPLATE_KEY)

// ReSkate capture_cosmetics / apply_cosmetic_recipe / update_remote_cosmetics (Extension/Multiplayer/Remote/native_cosmetics.cpp):
// two actors, the skater (outfit) and its skateboard (deck, trucks, wheels; remote_board.c), each with its own recipe.
// notes/re/multiplayer_remote_cosmetics.md
//
// Outfit wire format. A blob of u32 words (both ends are PS4, little-endian): template key, version, scalar count, scalars...,
// item count, then per item: slot, hash, asset words, asset (NUL-padded), param count, params... (the layout of one recipe in
// features/profile/loadouts.c). Sent in datagrams: u8 'C' (skater) or 'K' (board), u8 revision, u8 part, u8 parts, then up to
// RS_COS_CHUNK blob bytes.
// The relay is unreliable: the whole outfit goes out again every RS_COS_RESEND_US, and at once when it changes or a peer arrives.
// Values are the recipe's own words and asset names; no address crosses the connection.
#define RS_COS_PEERS 8
#define RS_COS_MAX_BYTES 16384
#define RS_COS_CHUNK 1400
#define RS_COS_MAX_PARTS ((RS_COS_MAX_BYTES + RS_COS_CHUNK - 1) / RS_COS_CHUNK)
#define RS_COS_CAPTURE_US 1000000u
#define RS_COS_RESEND_US 3000000u
#define RS_COS_RETRY_US 5000000u
#define RS_COS_MAX_SLOTS 64
#define RS_COS_MAX_SCALARS 64
#define RS_COS_MAX_PARAMS 128
#define RS_COS_ARENA (192u * 1024u)
#define RS_COS_ACTORS 2 // 0 skater, 1 board

static const char *const k_actor[RS_COS_ACTORS] = {"outfit", "board"};
static const uint8_t k_magic[RS_COS_ACTORS] = {RS_COSMETICS_MAGIC, RS_BOARD_COSMETICS_MAGIC};

typedef void (*recipe_assign_fn)(uint64_t, const void *);

static int cosmetics_on(void) {
    static int on = -1;
    if (on < 0)
        on = cfg_enabled("mp_cosmetics") && cfg_enabled("mp_sync") && cfg_enabled("mp_remote");
    return on;
}

static uint32_t cosmetic_hash(const char *s) { // ReSkate cosmetic_asset_hash
    if (!*s)
        return 0;
    uint32_t h = 5381;
    for (; *s; s++)
        h = h * 33 ^ (unsigned char)*s;
    return h;
}

static uint32_t fnv(const void *d, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++)
        h = (h ^ ((const uint8_t *)d)[i]) * 16777619u;
    return h;
}

static uint64_t resource(uint64_t cust) { return stall_u64(stall_u64(cust + ADDR_CUST_DATA) + ADDR_CUST_DATA_RESOURCE) & ~4ull; }

// ---- local outfit and board ----
static uint32_t g_out[RS_COS_ACTORS][RS_COS_MAX_BYTES / 4], g_out_n[RS_COS_ACTORS], g_out_sum[RS_COS_ACTORS], g_out_named;
static uint8_t g_out_rev[RS_COS_ACTORS];

// Local customization component -> blob in b. Returns the word count, 0 with *why if refused.
static uint32_t capture(uint64_t cust, uint32_t *b, const char **why) {
    uint64_t res = resource(cust), body = cust + ADDR_CUST_RECIPE, items = stall_u64(body + 8);
    if (stall_u8(cust + ADDR_CUST_DIRTY_A) || stall_u8(cust + ADDR_CUST_DIRTY_B)) {
        *why = "waiting for the local recipe to finish updating";
        return 0;
    }
    int64_t ns = native_count(stall_u64(body), 4, RS_COS_MAX_SCALARS), ni = native_count(items, 0x18, RS_COS_MAX_SLOTS);
    if (!readable(res + ADDR_RECIPE_TEMPLATE_KEY, 8, NULL, NULL) || ns < 0 || ni <= 0) {
        *why = "unreadable local recipe";
        return 0;
    }
    uint32_t p = 0, cap = RS_COS_MAX_BYTES / 4, named = 0;
    b[p++] = (uint32_t)stall_u32(res + ADDR_RECIPE_TEMPLATE_KEY);
    b[p++] = (uint32_t)stall_u32(res + ADDR_RECIPE_TEMPLATE_KEY + 4);
    b[p++] = (uint32_t)ns;
    memcpy(b + p, (const void *)stall_u64(body), (size_t)ns * 4);
    p += (uint32_t)ns;
    b[p++] = (uint32_t)ni;
    for (int64_t i = 0; i < ni; i++) {
        uint64_t item = items + (uint64_t)i * 0x18, params = stall_u64(item + 8);
        uint32_t hash = (uint32_t)stall_u32(item + 0x10);
        char asset[256];
        read_cstr(stall_u64(item), asset, sizeof(asset));
        int64_t np = native_count(params, 4, RS_COS_MAX_PARAMS);
        uint32_t asset_words = (uint32_t)(strlen(asset) + 4) / 4;
        // An active model's items may hold only the hash (ReSkate resolves the name in the catalog, not ported): sent as is,
        // the peer runs the same game data.
        if (np < 0 || (asset[0] && hash != cosmetic_hash(asset)) || p + 4 + asset_words + np > cap) {
            *why = "unreadable local item";
            return 0;
        }
        named += asset[0] != 0;
        b[p++] = (uint32_t)stall_u32(item + 0x14);
        b[p++] = hash;
        b[p++] = asset_words;
        memset(b + p, 0, asset_words * 4u);
        memcpy(b + p, asset, strlen(asset));
        p += asset_words;
        b[p++] = (uint32_t)np;
        memcpy(b + p, (const void *)params, (size_t)np * 4);
        p += (uint32_t)np;
    }
    g_out_named = named;
    return p;
}

static void send_outfit(int a) {
    size_t bytes = g_out_n[a] * 4u;
    uint8_t parts = (uint8_t)((bytes + RS_COS_CHUNK - 1) / RS_COS_CHUNK), d[4 + RS_COS_CHUNK];
    for (uint8_t i = 0; i < parts; i++) {
        size_t at = (size_t)i * RS_COS_CHUNK, len = bytes - at < RS_COS_CHUNK ? bytes - at : RS_COS_CHUNK;
        d[0] = k_magic[a], d[1] = g_out_rev[a], d[2] = i, d[3] = parts;
        memcpy(d + 4, (const uint8_t *)g_out[a] + at, len);
        online_send(ONLINE_BROADCAST, d, 4 + len);
    }
}

// ---- received outfits ----
typedef struct {
    uint8_t buf[RS_COS_MAX_BYTES];
    uint32_t got_mask, size;
    int rev; // revision being assembled + 1, 0 none
    uint32_t ready[RS_COS_MAX_BYTES / 4], ready_n, ready_sum;
    uint64_t applied_entity, retry_us, seen_entity, seen_us;
    uint32_t applied_sum;
    const char *last_why;
} rx_outfit;
static rx_outfit g_in[RS_COS_PEERS][RS_COS_ACTORS];

void remote_cosmetics_receive(int slot, const uint8_t *d, size_t len) {
    if (!cosmetics_on() || slot < 0 || slot >= RS_COS_PEERS || len < 5)
        return;
    int a = d[0] == RS_BOARD_COSMETICS_MAGIC;
    rx_outfit *o = &g_in[slot][a];
    unsigned rev = d[1], part = d[2], parts = d[3];
    size_t n = len - 4, at = (size_t)part * RS_COS_CHUNK;
    if (!parts || parts > RS_COS_MAX_PARTS || part >= parts || n > RS_COS_CHUNK || (part + 1u < parts && n != RS_COS_CHUNK) ||
        at + n > RS_COS_MAX_BYTES)
        return;
    if (o->rev != (int)rev + 1)
        o->rev = (int)rev + 1, o->got_mask = 0, o->size = 0;
    memcpy(o->buf + at, d + 4, n);
    o->got_mask |= 1u << part;
    if (part + 1u == parts)
        o->size = (uint32_t)(at + n);
    if (o->got_mask != (1u << parts) - 1 || !o->size || o->size % 4)
        return;
    uint32_t sum = fnv(o->buf, o->size);
    o->got_mask = 0;
    if (sum == o->ready_sum && o->ready_n * 4 == o->size)
        return; // the periodic copy of what we already have
    memcpy(o->ready, o->buf, o->size);
    o->ready_n = o->size / 4, o->ready_sum = sum, o->retry_us = 0;
    rs_log("OrbiSkate: [+%lu ms] cosmetics: slot %d %s received: %u B in %u parts, rev %u, template %u", elapsed_ms(), slot,
           k_actor[a], o->size, parts, rev, o->ready[0]);
}

// Blob item at q: slot, hash, asset_words, asset..., param_count, params... Returns the next index, 0 if out of bounds.
static uint32_t next_item(const uint32_t *b, uint32_t q, uint32_t n) {
    if (q + 3 > n || q + 3 + b[q + 2] >= n || b[q + 2] > 64)
        return 0;
    uint32_t next = q + 4 + b[q + 2] + b[q + 3 + b[q + 2]];
    return next <= n ? next : 0;
}

typedef struct {
    uint8_t *base;
    size_t used, cap;
} Arena;
static void *arena_array(Arena *a, uint32_t count, uint32_t elem) {
    size_t at = (a->used + 7) & ~(size_t)7, size = 8 + (size_t)count * elem;
    if (at + size > a->cap)
        return NULL;
    a->used = at + size;
    uint32_t *head = (uint32_t *)(a->base + at);
    head[0] = head[1] = count; // count read at element pointer -4
    return head + 2;
}

// The peer's recipe onto the remote customization component `cust`, shaped like the local one `mine` (same template: the remote
// skater and board are made from the local ones' blueprints). Each local slot takes the peer's item of the same slot, else stays
// empty (ReSkate fit_slots); a slot whose parameter count differs keeps the peer's item with the local parameters. NULL once applied.
static const char *apply(uint64_t cust, uint64_t mine, const uint32_t *b, uint32_t n, uint32_t *from_peer) {
    static uint64_t assign;
    if (!assign && !(assign = checked_function("recipe_body_assign")))
        return "recipe_body_assign bytes differ (see the MISMATCH line)";
    uint64_t res = resource(cust), body = cust + ADDR_CUST_RECIPE, mine_items = stall_u64(mine + ADDR_CUST_RECIPE + 8);
    if (cust == mine || stall_u64(cust) != stall_u64(mine) || res != resource(mine) || !readable(res + ADDR_RECIPE_TEMPLATE_KEY, 8, NULL, NULL))
        return "remote customization differs from the local one";
    int64_t ns = native_count(stall_u64(mine + ADDR_CUST_RECIPE), 4, RS_COS_MAX_SCALARS), ni = native_count(mine_items, 0x18, RS_COS_MAX_SLOTS),
            slots = native_count(stall_u64(res + ADDR_RECIPE_RES_SLOTS), 24, RS_COS_MAX_SLOTS);
    if (n < 4 || b[0] != (uint32_t)stall_u32(res + ADDR_RECIPE_TEMPLATE_KEY) || b[1] != (uint32_t)stall_u32(res + ADDR_RECIPE_TEMPLATE_KEY + 4))
        return "peer template differs from this game's";
    if (ns < 0 || ni <= 0 || ni != slots || b[2] != (uint32_t)ns || 3 + b[2] >= n)
        return "peer recipe shape differs";
    uint32_t p = 3 + b[2], count = b[p++], first = p;
    for (uint32_t i = 0; p && i < count; i++)
        p = next_item(b, p, n);
    if (!p || p != n || count > RS_COS_MAX_SLOTS)
        return "malformed outfit";

    Arena a = {malloc(RS_COS_ARENA), 0, RS_COS_ARENA}; // ponytail: fixed size, raise if "arena full" is logged
    if (!a.base)
        return "out of memory";
    uint32_t *scalars = arena_array(&a, b[2], 4);
    uint64_t *out = arena_array(&a, (uint32_t)ni, 0x18);
    const char *why = scalars && out ? NULL : "arena full";
    if (scalars)
        memcpy(scalars, b + 3, b[2] * 4u);
    *from_peer = 0;
    for (int64_t j = 0; !why && j < ni; j++) {
        uint64_t own = mine_items + (uint64_t)j * 0x18, own_params = stall_u64(own + 8);
        uint32_t slot = (uint32_t)stall_u32(own + 0x14);
        int64_t own_np = native_count(own_params, 4, RS_COS_MAX_PARAMS);
        const uint32_t *match = NULL;
        for (uint32_t i = 0, q = first; i < count; i++, q = next_item(b, q, n))
            if (b[q] == slot)
                match = b + q;
        const char *asset = match ? (const char *)(match + 3) : "";
        uint32_t np = match ? match[3 + match[2]] : 0;
        const uint32_t *params = match ? match + 4 + match[2] : NULL;
        if (own_np < 0) {
            why = "unreadable local item";
            break;
        }
        if (!match || np != (uint32_t)own_np)
            np = (uint32_t)own_np, params = (const uint32_t *)own_params;
        size_t len = strnlen(asset, match ? match[2] * 4u : 1);
        uint32_t hash = match ? match[1] : 0;
        if (len >= (match ? match[2] * 4u : 1) || (len && hash != cosmetic_hash(asset))) {
            why = "malformed item";
            break;
        }
        // Copies everywhere: the game must never copy a string or array onto itself.
        char *text = arena_array(&a, (uint32_t)len + 1, 1);
        uint32_t *copy = arena_array(&a, np, 4);
        if (!text || !copy) {
            why = "arena full";
            break;
        }
        memcpy(text, asset, len), text[len] = 0;
        if (np)
            memcpy(copy, params, (size_t)np * 4);
        out[j * 3] = (uint64_t)text;
        out[j * 3 + 1] = (uint64_t)copy;
        out[j * 3 + 2] = hash | (uint64_t)slot << 32;
        *from_peer += match != NULL;
    }
    if (!why) {
        struct {
            void *scalars, *items;
            uint64_t mask;
            uint32_t word;
            uint8_t flag, pad[3];
        } src = {scalars, out, stall_u64(body + 0x10), (uint32_t)stall_u32(body + 0x18), (uint8_t)stall_u8(body + 0x1c), {0}};
        // ReSkate: mode 0 (no loadout: rs_customization_mode_update stops following the local player's model), then the game's
        // inlined recipe copy (sub_1F3A8F0 at 0x1f3b793): explicit 2, both dirty bytes, rs_recipe_body_assign. The item count
        // already equals the template's, so the copy's resize is not needed.
        if (stall_u32(cust + ADDR_CUST_MODE) != 0)
            *(volatile uint8_t *)(cust + ADDR_CUST_DIRTY_A) = 1;
        *(volatile uint32_t *)(cust + ADDR_CUST_MODE) = 0;
        *(volatile uint32_t *)(cust + ADDR_CUST_EXPLICIT) = 2;
        *(volatile uint8_t *)(cust + ADDR_CUST_DIRTY_A) = 1;
        *(volatile uint8_t *)(cust + ADDR_CUST_DIRTY_B) = 1;
        ((recipe_assign_fn)assign)(body, &src);
        if (stall_u64(body + 8) == (uint64_t)out || native_count(stall_u64(body + 8), 0x18, RS_COS_MAX_SLOTS) != ni)
            why = "the game's copy did not take the recipe";
    }
    free(a.base);
    return why;
}

// Local and remote entity of actor a (0 skater, 1 board).
static uint64_t local_actor(int a) { return a ? remote_board_local() : pose_sync_local_entity(); }
static uint64_t remote_actor(int a, int slot) { return a ? remote_board_entity(slot) : pose_sync_remote_entity(slot); }

void remote_cosmetics_tick(void) {
    static uint64_t capture_us[RS_COS_ACTORS], send_us[RS_COS_ACTORS];
    static uint32_t peers_seen;
    static const char *last_why[RS_COS_ACTORS];
    if (!cosmetics_on() || online_state() != ONLINE_IN_SESSION)
        return;
    uint64_t now = sceKernelGetProcessTime();
    uint32_t peers = 0;
    for (int s = 0; s < 16; s++)
        if (s != online_slot() && online_peer_present(s))
            peers |= 1u << s;
    int arrived = (peers & ~peers_seen) != 0; // someone arrived: they get both recipes now
    peers_seen = peers;
    for (int a = 0; a < RS_COS_ACTORS; a++) {
        uint64_t le = local_actor(a), mine = le ? pose_sync_customization(le) : 0;
        // capture about once a second; a changed recipe is a new revision, sent at once
        if (mine && now - capture_us[a] >= RS_COS_CAPTURE_US) {
            capture_us[a] = now;
            const char *why = NULL;
            uint32_t n = capture(mine, g_out[a], &why), sum = n ? fnv(g_out[a], n * 4u) : 0;
            if (!n && why != last_why[a])
                rs_log("OrbiSkate: [+%lu ms] cosmetics: local %s not captured: %s", elapsed_ms(), k_actor[a], why);
            last_why[a] = why;
            if (n && (sum != g_out_sum[a] || n != g_out_n[a])) {
                const uint32_t *b = g_out[a];
                g_out_n[a] = n, g_out_sum[a] = sum, g_out_rev[a]++, send_us[a] = 0;
                rs_log("OrbiSkate: [+%lu ms] cosmetics: local %s captured: template %u v%u, %u scalars, %u items (%u named), %u B, rev %u",
                       elapsed_ms(), k_actor[a], b[0], b[1], b[2], b[3 + b[2]], g_out_named, n * 4u, g_out_rev[a]);
            }
        }
        if (arrived)
            send_us[a] = 0;
        if (g_out_n[a] && peers && now - send_us[a] >= RS_COS_RESEND_US) {
            send_us[a] = now;
            send_outfit(a);
        }
        for (int s = 0; s < RS_COS_PEERS; s++) {
            rx_outfit *o = &g_in[s][a];
            uint64_t e = remote_actor(a, s);
            if (!(peers & 1u << s)) {
                if (o->ready_n)
                    o->ready_n = o->ready_sum = o->applied_sum = 0, o->applied_entity = 0, o->rev = 0;
                continue;
            }
            if (e != o->seen_entity)
                o->seen_entity = e, o->seen_us = now, o->last_why = NULL;
            // a second after the spawn: its own appearance request (pose_sync.c, remote_board.c spawn) is handled first, as
            // ReSkate's next pass
            if (!e || !mine || !o->ready_n || (e == o->applied_entity && o->ready_sum == o->applied_sum) || now < o->retry_us ||
                now - o->seen_us < 1000000u)
                continue;
            uint64_t cust = pose_sync_customization(e);
            uint32_t from_peer = 0;
            const char *why = cust ? apply(cust, mine, o->ready, o->ready_n, &from_peer) : "no customization component";
            o->applied_entity = e, o->applied_sum = o->ready_sum;
            if (why) {
                o->applied_sum = 0, o->retry_us = now + RS_COS_RETRY_US; // tried again every 5 s (ReSkate), a new reason logged
                if (why != o->last_why)
                    rs_log("OrbiSkate: [+%lu ms] cosmetics: slot %d %s not applied (it looks like yours): %s", elapsed_ms(), s,
                           k_actor[a], why);
                o->last_why = why;
            } else {
                o->last_why = NULL;
                rs_log("OrbiSkate: [+%lu ms] cosmetics: slot %d %s applied to entity %p customization %p: %u of %u slots from the peer",
                       elapsed_ms(), s, k_actor[a], (void *)e, (void *)cust, from_peer,
                       (uint32_t)native_count(stall_u64(cust + ADDR_CUST_RECIPE + 8), 0x18, RS_COS_MAX_SLOTS));
            }
        }
    }
}

#else
void remote_cosmetics_receive(int slot, const uint8_t *data, size_t len) { (void)slot, (void)data, (void)len; }
void remote_cosmetics_tick(void) {}
#endif
