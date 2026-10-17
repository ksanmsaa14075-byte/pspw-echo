// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

#if defined(ADDR_RECIPE_TEMPLATE_KEY) // 1.29 only
// local_loadouts=1: ReSkate load_cosmetic_hook / save_cosmetic_hook (Extension/Customization/local_customization_runtime.cpp)
// without the catalog checks and the held slots. Saving stores the preset in cosmetic_loadouts and runs the game's own
// success callback (copies the outfit to the record's baseline) instead of sending it to the character service. Loading
// fills the game's default recipes, slot by slot, with the saved items through the game's recipe copy.
// Both call game functions from inside the hook, on the game's calling thread (user-approved exception, as ReSkate).
// notes/re/profile_cosmetic_loadouts.md
#define RS_CARD_TEMPLATE 2169419386u // RIP Card recipe: never a skater preset (ReSkate card_is_not_skater_preset)
typedef uint8_t (*load_cosmetic_fn)(const char *const *, uint64_t *);
typedef void (*save_cosmetic_fn)(uint64_t, uint64_t *, const char *, const char *, int);
typedef void (*save_done_fn)(const uint64_t *, uint64_t *, uint64_t *);
typedef void (*recipe_assign_fn)(uint64_t, const void *);
static Detour g_load_cosmetic_detour, g_save_cosmetic_detour;
static volatile int g_load_cosmetic_installed, g_save_cosmetic_installed;
static uint64_t g_save_done, g_recipe_assign; // checked once at install
static uint32_t g_loadout_blob[SAVE_DB_MAX_LOADOUT_WORDS];
static volatile int g_loadout_lock;
// Presets whose saved outfit could not be loaded: never overwritten this session (ReSkate blocked_loadouts).
static char g_blocked_loadouts[SAVE_DB_MAX_LOADOUTS][64];

static uint32_t cosmetic_hash(const char *s) {
    if (!*s)
        return 0;
    uint32_t h = 5381;
    for (; *s; s++)
        h = h * 33 ^ (unsigned char)*s;
    return h;
}

static int loadout_blocked(const char *id, int add) {
    for (int i = 0; i < SAVE_DB_MAX_LOADOUTS; i++) {
        if (strcmp(g_blocked_loadouts[i], id) == 0)
            return 1;
        if (add && !g_blocked_loadouts[i][0] && strlen(id) < sizeof(g_blocked_loadouts[i])) {
            strcpy(g_blocked_loadouts[i], id);
            return 1;
        }
    }
    return 0;
}

// vector<Recipe> at `vec` -> blob (save_db.h layout) in g_loadout_blob. Returns the word count, 0 if refused.
static uint32_t read_native_recipes(uint64_t vec, const char **why) {
    uint64_t begin = 0, end = 0;
    if (!read_u64(vec, &begin) || !read_u64(vec + 8, &end) || !begin || end <= begin || (end - begin) % 0x28 ||
        (end - begin) / 0x28 > SAVE_DB_MAX_LOADOUT_RECIPES || !readable(begin, end - begin, NULL, NULL)) {
        *why = "invalid recipe vector";
        return 0;
    }
    uint32_t *b = g_loadout_blob, p = 0, cap = SAVE_DB_MAX_LOADOUT_WORDS;
    b[p++] = (uint32_t)((end - begin) / 0x28);
    for (uint64_t r = begin; r < end; r += 0x28) {
        uint64_t res = stall_u64(r), scalars = stall_u64(r + 8), items = stall_u64(r + 0x10);
        int64_t ns = native_count(scalars, 4, 512), ni = native_count(items, 0x18, 256);
        if (!readable(res + ADDR_RECIPE_TEMPLATE_KEY, 8, NULL, NULL) || ns < 0 || ni < 0 || p + 4 + ns > cap) {
            *why = "unreadable recipe";
            return 0;
        }
        b[p++] = stall_u32(res + ADDR_RECIPE_TEMPLATE_KEY);
        b[p++] = stall_u32(res + ADDR_RECIPE_TEMPLATE_KEY + 4);
        b[p++] = (uint32_t)ns;
        memcpy(b + p, (const void *)scalars, (size_t)ns * 4);
        p += (uint32_t)ns;
        b[p++] = (uint32_t)ni;
        for (int64_t i = 0; i < ni; i++) {
            uint64_t item = items + (uint64_t)i * 0x18, params = stall_u64(item + 8);
            uint32_t hash = stall_u32(item + 0x10);
            char asset[256];
            read_cstr(stall_u64(item), asset, sizeof(asset));
            int64_t np = native_count(params, 4, 128);
            uint32_t asset_words = (uint32_t)(strlen(asset) + 4) / 4;
            if (np < 0 || hash != cosmetic_hash(asset) || p + 4 + asset_words + np > cap) {
                *why = hash && !asset[0] ? "item without asset name (catalog lookup not ported)" : "unreadable item";
                return 0;
            }
            b[p++] = stall_u32(item + 0x14);
            b[p++] = hash;
            b[p++] = asset_words;
            memset(b + p, 0, asset_words * 4u);
            memcpy(b + p, asset, strlen(asset));
            p += asset_words;
            b[p++] = (uint32_t)np;
            memcpy(b + p, (const void *)params, (size_t)np * 4);
            p += (uint32_t)np;
        }
    }
    if (b[0] == 1 && b[1] == RS_CARD_TEMPLATE) {
        *why = "RIP Card is not a skater preset";
        return 0;
    }
    return p;
}

static void save_cosmetic_hook(uint64_t manager, uint64_t *record, const char *id, const char *reason, int changed_only) {
    char name[64];
    read_cstr((uint64_t)id, name, sizeof(name));
    const char *why = NULL;
    while (__sync_lock_test_and_set(&g_loadout_lock, 1))
        ;
    uint32_t words = name[0] && !loadout_blocked(name, 0) ? read_native_recipes((uint64_t)record, &why) : 0;
    int saved = words && save_db_record_loadout(name, g_loadout_blob, words);
    __sync_lock_release(&g_loadout_lock);
    rs_log("OrbiSkate: [+%lu ms] loadouts: save '%s' (%u words): %s", elapsed_ms(), name, words,
           saved ? "saved" : why ? why : loadout_blocked(name, 0) ? "blocked (its saved outfit did not load)" : "not saved");
    if (!saved) {
        if (!loadout_blocked(name, 0))
            ((save_cosmetic_fn)g_save_cosmetic_detour.StubPtr)(manager, record, id, reason, changed_only);
        return;
    }
    // As the character service's success: the callback copies the record to its baseline (record +0x20).
    uint64_t functor[2] = {0, (uint64_t)record};
    uint64_t error[5] = {g_base + ADDR_EMPTY_STRING, 0, 0, 0, 0}; // code u32 +0x20 = 0
    uint64_t response[2] = {0, 0};
    ((save_done_fn)g_save_done)(functor, error, response);
}

// Bump allocator for the borrowed arrays handed to the game's copy (it copies them into its own memory).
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

// Blob item at q: slot, hash, asset_words, asset..., param_count, params... Returns the next index, 0 if out of bounds.
static uint32_t next_item(const uint32_t *b, uint32_t q, uint32_t n) {
    if (q + 3 > n || q + 3 + b[q + 2] >= n)
        return 0;
    uint32_t next = q + 4 + b[q + 2] + b[q + 3 + b[q + 2]];
    return next <= n ? next : 0;
}

static int apply_loadout(const uint32_t *b, uint32_t n, uint64_t dest, const char **why) {
    uint64_t begin = 0, end = 0;
    if (!read_u64(dest, &begin) || !read_u64(dest + 8, &end) || !begin || end <= begin || (end - begin) % 0x28 ||
        !readable(begin, end - begin, NULL, NULL) || (end - begin) / 0x28 != b[0]) {
        *why = "recipe count differs from the game's";
        return 0;
    }
    Arena a = {malloc(1u << 20), 0, 1u << 20}; // ponytail: fixed 1 MiB, raise if "arena full" is logged
    struct {
        void *scalars, *items;
        uint64_t mask;
        uint32_t word;
        uint8_t flag, pad[3];
    } bodies[SAVE_DB_MAX_LOADOUT_RECIPES];
    uint32_t p = 1, recipes = b[0];
    *why = a.base ? NULL : "out of memory";
    for (uint32_t r = 0; !*why && r < recipes; r++) {
        uint64_t rec = begin + r * 0x28ull, res = stall_u64(rec), items = stall_u64(rec + 0x10);
        int64_t ns = native_count(stall_u64(rec + 8), 4, 512), ni = native_count(items, 0x18, 256);
        if (p + 3 > n || ns < 0 || ni < 0 || !readable(res + ADDR_RECIPE_TEMPLATE_KEY, 8, NULL, NULL) ||
            b[p] != stall_u32(res + ADDR_RECIPE_TEMPLATE_KEY) || b[p + 1] != stall_u32(res + ADDR_RECIPE_TEMPLATE_KEY + 4) ||
            b[p + 2] != (uint32_t)ns || p + 3 + ns >= n) {
            *why = "recipe template differs from the game's";
            break;
        }
        uint32_t *scalars = arena_array(&a, (uint32_t)ns, 4);
        if (scalars)
            memcpy(scalars, b + p + 3, (size_t)ns * 4);
        p += 3 + (uint32_t)ns;
        uint32_t saved_items = b[p++], first_item = p;
        for (uint32_t i = 0; p && i < saved_items; i++)
            p = next_item(b, p, n);
        if (!p) {
            *why = "malformed saved outfit";
            break;
        }
        uint64_t *out = arena_array(&a, (uint32_t)ni, 0x18);
        for (int64_t j = 0; out && scalars && j < ni; j++) {
            uint64_t def = items + (uint64_t)j * 0x18;
            uint32_t slot = stall_u32(def + 0x14);
            const uint32_t *match = NULL;
            for (uint32_t i = 0, q = first_item; i < saved_items; i++, q = next_item(b, q, n))
                if (b[q] == slot)
                    match = b + q;
            // Copies of the default item too: the game must never copy a string or array onto itself.
            char asset[256];
            const uint32_t *params;
            uint32_t np, hash;
            int64_t def_np = native_count(stall_u64(def + 8), 4, 128);
            if (match) {
                strcpy(asset, (const char *)(match + 3));
                hash = match[1];
                np = match[3 + match[2]];
                params = match + 4 + match[2];
            } else {
                read_cstr(stall_u64(def), asset, sizeof(asset));
                hash = stall_u32(def + 0x10);
                np = def_np < 0 ? 0 : (uint32_t)def_np;
                params = (const uint32_t *)stall_u64(def + 8);
            }
            char *text = arena_array(&a, (uint32_t)strlen(asset) + 1, 1);
            uint32_t *copy = arena_array(&a, np, 4);
            if (!text || !copy || (!match && def_np < 0)) {
                out = NULL;
                break;
            }
            strcpy(text, asset);
            if (np)
                memcpy(copy, params, (size_t)np * 4);
            out[j * 3] = (uint64_t)text;
            out[j * 3 + 1] = (uint64_t)copy;
            out[j * 3 + 2] = hash | (uint64_t)slot << 32;
        }
        if (!out || !scalars) {
            *why = "arena full or unreadable default item";
            break;
        }
        bodies[r].scalars = scalars;
        bodies[r].items = out;
        bodies[r].mask = stall_u64(rec + 0x18); // same array as the destination: the copy skips it
        bodies[r].word = stall_u32(rec + 0x20);
        bodies[r].flag = stall_u8(rec + 0x24);
    }
    if (!*why && p != n)
        *why = "malformed saved outfit";
    if (!*why)
        for (uint32_t r = 0; r < recipes; r++)
            ((recipe_assign_fn)g_recipe_assign)(begin + r * 0x28ull + 8, &bodies[r]);
    free(a.base);
    return !*why;
}

static uint8_t load_cosmetic_hook(const char *const *id, uint64_t *dest) {
    static uint32_t blob[SAVE_DB_MAX_LOADOUT_WORDS];
    char name[64] = "";
    if (id)
        read_cstr(stall_u64((uint64_t)id), name, sizeof(name));
    int n = name[0] ? save_db_loadout(name, blob, SAVE_DB_MAX_LOADOUT_WORDS) : 0;
    if (n <= 0)
        return ((load_cosmetic_fn)g_load_cosmetic_detour.StubPtr)(id, dest);
    const char *why = NULL;
    int ok = apply_loadout(blob, (uint32_t)n, (uint64_t)dest, &why);
    if (!ok)
        loadout_blocked(name, 1);
    rs_log("OrbiSkate: [+%lu ms] loadouts: load '%s' (%d words): %s", elapsed_ms(), name, n,
           ok ? "applied" : why ? why : "refused");
    return (uint8_t)ok;
}

void hook_loadouts(void) {
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x108  (20 bytes, no RIP use), both functions
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x08, 0x01, 0x00, 0x00};
    if (!cfg_enabled("local_loadouts") || !cfg_enabled("save_db")) {
        rs_log("OrbiSkate: local_loadouts disabled (local_loadouts=0 or save_db=0)");
        return;
    }
    g_save_done = checked_function("save_cosmetic_done");
    g_recipe_assign = checked_function("recipe_body_assign");
    if (!g_save_done || !g_recipe_assign)
        return;
    install_logging_hook("local_loadouts", "save_cosmetic", &g_save_cosmetic_detour, (void *)save_cosmetic_hook, displaced,
                         sizeof(displaced), &g_save_cosmetic_installed);
    install_logging_hook("local_loadouts", "load_cosmetic", &g_load_cosmetic_detour, (void *)load_cosmetic_hook, displaced,
                         sizeof(displaced), &g_load_cosmetic_installed);
}
#else
void hook_loadouts(void) { rs_log("OrbiSkate: local_loadouts: no address for this game version"); }
#endif
