// SPDX-License-Identifier: GPL-3.0-or-later
//
// reskate.hud.corner: skate.'s bottom left HUD hidden while a plugin asks. ReSkate Extension/UI/hud_corner.cpp and
// hud_stack.cpp, Engine/Game/Build/20260929/hud_corner.h:
// - the d-pad hides itself while it is not alone in HudViewModel's DpadScoringStack: an empty item of ours (priority 2)
//   lies beside it. ReSkate takes it out to give the d-pad back; here it stays and its priority goes to 4, which the
//   d-pad does not count (PC measure, hud_corner.h). Taking an item out moves the later ones down, and ReSkate stages
//   that with the model destroy OrbiSkate has not ported (native_menu_data.cpp array: the engine's copy could free a
//   moved row's arrays).
// - the score HUD is held down by its view model: HudWidgetActive 0, ExtraInfoStyle 2 (None), SequenceState 0 are
//   published, and the game's later writes of them go through the model write hook (score_hud.c), which writes ours
//   and keeps the game's to give back.
// No new address: hub.c's model functions (ui_hub_tiles.md) and model_write (skater_score_hud.md). The schema and field
// hashes are UI data, checked at run time. notes/re/ui_hud_corner.md

#include "core/common.h"
#include "features/skater/hud_corner.h"

#if defined(ADDR_UI_MANAGER)
typedef uint64_t (*model_record_fn)(uint64_t mgr, uint64_t handle, uint8_t);
typedef uint64_t (*model_create_fn)(uint64_t mgr, uint64_t type, uint64_t id, uint32_t ns, uint8_t, uint8_t);
typedef uint64_t (*model_value_fn)(uint64_t mgr, uint64_t handle, uint8_t, uint8_t);
typedef uint64_t (*model_field_fn)(uint64_t mgr, uint64_t handle, uint32_t index, uint32_t element, uint8_t);
typedef uint8_t (*model_publish_fn)(uint64_t mgr, uint64_t handle, uint64_t type, const void *data);

#define HUD_VIEW 0xe4c44873u           // HudViewModel
#define DPAD_STACK 0xeae7b84fu         // its DpadScoringStack
#define STACK_ITEMS 0x61742cb4u        // StackViewModel Items
#define DEFAULT_TRANSITION 0x54c9abeeu // StackViewModel DefaultTransitionStyle
#define ITEM_SCHEMA 0xbd3e10f0u        // StackItemViewModel (native_menu_data.h stack_item; hub.c MENU_STACK_STRIDE)
#define ITEM_SIZE 1424
#define ITEM_KEY 0x1e95752cu
#define ITEM_PRIORITY 0x644a8875u
#define ITEM_TRANSITION 0xd78d240bu
#define ITEM_CONTENT 0x716496c8u
#define CONTENT_BLUEPRINT 0x8d1441c7u
#define SCORE_VIEW 0x9b74fc7cu // ScoringHUDViewModel
#define COVER_KEY 0x52534843u  // "RSHC", ReSkate's cover_key
#define COVER_ID 0x5253484300000000ull
#define COVER_COUNTED 2 // dpad_priority + 1
#define COVER_IDLE 4    // not counted by the d-pad
#define MOST_ITEMS 16
#define MOST_ITEMS_OUT 64
static const char k_dpad[] = "UI/Features/HUD/Dpad/Widgets/HUDDpad_Widget";

static model_record_fn g_record;
static model_create_fn g_create;
static model_value_fn g_value;
static model_field_fn g_field;
static model_publish_fn g_publish;

typedef struct {
    uint64_t handle, type;
} Value;

// ---- hub.c's Context, fail soft: the first error is kept and the rest become no-ops ----

static uint64_t g_mgr;
static const char *g_err;
static void fail(const char *why) {
    if (!g_err)
        g_err = why;
}
#define RS_LOW 0x10000ull
static uint64_t rd64(uint64_t at) { return at >= RS_LOW ? *(const volatile uint64_t *)at : 0; }
static uint32_t rd32(uint64_t at) { return at >= RS_LOW ? *(const volatile uint32_t *)at : 0; }
static uint16_t rd16(uint64_t at) { return at >= RS_LOW ? *(const volatile uint16_t *)at : 0; }
static unsigned kind(uint64_t type) { return (rd16(rd64(type) + 4) >> 5) & 31; }
static unsigned size_of(uint64_t type) { return kind(type) == 3 ? 8 : rd16(rd64(type) + 6); }

static uint64_t type_of(uint64_t handle) {
    uint64_t rec = handle ? g_record(g_mgr, handle, 0) : 0;
    if (!rec)
        return 0;
    uint64_t entry = rd64(g_mgr + 0x600) + 72ull * (rd16(rec + 4) & 0x7fff);
    uint64_t begin = rd64(entry + 8);
    return begin != rd64(entry + 16) ? rd64(begin) : 0;
}
static int alive(Value v) { return v.handle && v.type && type_of(v.handle) == v.type; }

static uint64_t schema_type(uint32_t hash, unsigned size) {
    uint64_t first = rd64(g_mgr + 0x600), last = rd64(g_mgr + 0x608);
    if (!first || last < first || (last - first) % 72 || last - first > 65536ull * 72)
        return fail("type registry differs"), 0;
    for (uint64_t at = first; at < last; at += 72) {
        uint64_t begin = rd64(at + 8);
        if (!begin || rd64(at + 16) <= begin)
            continue;
        uint64_t t = rd64(begin);
        if (t && rd32(rd64(t)) == hash)
            return kind(t) == 2 && size_of(t) == size ? t : (fail("schema differs"), 0);
    }
    return 0;
}

static uint64_t address(Value v) {
    if (g_err)
        return 0;
    if (!alive(v))
        return fail("model expired"), 0;
    uint64_t at = g_value(g_mgr, v.handle, 0, 1);
    return at ? at : (fail("model value unavailable"), 0);
}

// A structure's member: its type and offset (-1 when missing).
static int member(uint64_t type, uint32_t hash, uint64_t *member_type) {
    uint64_t meta = rd64(type), fields = rd64(meta + 0x60);
    unsigned count = rd16(meta + 0x2a);
    for (unsigned i = 0; i < count && i < 128; i++)
        if (rd32(fields + i * 24ull) == hash) {
            *member_type = rd64(fields + i * 24ull + 16);
            return rd16(fields + i * 24ull + 8);
        }
    return -1;
}

static Value field(Value v, uint32_t hash) {
    Value none = {0, 0};
    if (!address(v))
        return none;
    if (kind(v.type) != 2)
        return fail("field of a non-structure"), none;
    uint64_t meta = rd64(v.type), fields = rd64(meta + 0x60);
    unsigned count = rd16(meta + 0x2a);
    for (unsigned i = 0; i < count && i < 128; i++) {
        uint64_t entry = fields + i * 24ull;
        if (rd32(entry) != hash)
            continue;
        uint64_t type = rd64(entry + 16), h = g_field(g_mgr, v.handle, i, ~0u, 0);
        if (!h || type_of(h) != type)
            return fail("field handle differs"), none;
        Value r = {h, type};
        return r;
    }
    return fail("field schema differs"), none;
}

static uint32_t array_count(Value array) {
    if (kind(array.type) != 4)
        return fail("not an array"), 0;
    uint64_t p = rd64(address(array));
    return p ? rd32(p - 4) & 0x7fffffff : 0;
}

static Value element(Value array, uint32_t index) {
    Value none = {0, 0};
    if (index >= array_count(array) || g_err)
        return fail("array index differs"), none;
    uint64_t type = rd64(rd64(array.type) + 0x30), h = g_field(g_mgr, array.handle, ~0u, index, 0);
    if (!h || type_of(h) != type)
        return fail("array element differs"), none;
    Value r = {h, type};
    return r;
}

static void set(Value target, const void *data, unsigned size) {
    if (!address(target))
        return;
    if (size_of(target.type) != size)
        return fail("value size differs");
    g_publish(g_mgr, target.handle, target.type, data);
}

// hub.c init_text: the typed read of a text field calls strlen even on an optional empty one.
static void init_text(Value v, unsigned depth) {
    if (g_err || depth > 8)
        return;
    unsigned k = kind(v.type);
    if (k == 7) {
        if (!rd64(address(v))) {
            uint64_t empty = g_base + ADDR_EMPTY_STRING;
            set(v, &empty, 8);
        }
        return;
    }
    if (k != 2)
        return;
    uint64_t meta = rd64(v.type), fields = rd64(meta + 0x60);
    unsigned count = rd16(meta + 0x2a);
    if (count > 128)
        return fail("text field table differs");
    for (unsigned i = 0; i < count && !g_err; i++) {
        uint64_t entry = fields + i * 24ull, child = rd64(entry + 16);
        if (kind(child) == 2 || kind(child) == 7)
            init_text(field(v, rd32(entry)), depth + 1);
    }
}

// The first registry root (manager +0x98/+0xa0, 40-byte records) of the schema `hash` that `pick` takes.
typedef int (*pick_fn)(Value root);
static Value find_root(uint32_t hash, pick_fn pick) {
    Value none = {0, 0};
    uint64_t first = rd64(g_mgr + 0x98), last = rd64(g_mgr + 0xa0);
    uint64_t table = rd64(g_mgr + 0x600), table_end = rd64(g_mgr + 0x608);
    if (!first || last < first || (last - first) % 40 || last - first > 131072ull * 40 || !table || table_end < table ||
        (table_end - table) % 72)
        return fail("model registry differs"), none;
    uint64_t types = (table_end - table) / 72;
    for (uint64_t at = first; at < last; at += 40) {
        uint16_t t = rd16(at + 24);
        if (rd32(at + 28) != ~0u || !rd64(at + 8) || t >= types)
            continue;
        uint64_t begin = rd64(table + t * 72ull + 8), candidate = begin ? rd64(begin) : 0;
        if (!candidate || rd32(rd64(candidate)) != hash)
            continue;
        Value root = {rd64(at + 16), candidate};
        if (type_of(root.handle) != candidate)
            continue;
        g_err = NULL; // a root that does not fit is not the one
        if (!pick || pick(root))
            return root;
    }
    return none;
}

// ---- the d-pad's stack (hud_stack.cpp) ----

static Value g_stack, g_cover;  // the stack holding the d-pad, our item model
static int g_counted;           // our item may be in the stack at COVER_COUNTED
static unsigned long g_next_stack_scan, g_next_score_scan;

static int holds_dpad(Value root) {
    Value items = field(field(root, DPAD_STACK), STACK_ITEMS);
    uint32_t n = array_count(items);
    for (uint32_t i = 0; i < n && i < MOST_ITEMS && !g_err; i++) {
        uint64_t at = address(field(field(element(items, i), ITEM_CONTENT), CONTENT_BLUEPRINT)), asset = rd64(at);
        char name[sizeof(k_dpad) + 1];
        if (!asset)
            continue;
        read_cstr(rd64(asset + 0x18), name, sizeof(name)); // Asset.Name (reference_lists.h asset_name, as hub.c)
        if (!strcmp(name, k_dpad))
            return 1;
    }
    return 0;
}

// Our item's index in the stack's items, -1 none; *priority its priority.
static int cover_index(Value items, int32_t *priority) {
    uint64_t item_type = rd64(rd64(items.type) + 0x30), t;
    int key_at = member(item_type, ITEM_KEY, &t), priority_at = member(item_type, ITEM_PRIORITY, &t);
    uint32_t n = array_count(items);
    uint64_t data = rd64(address(items));
    if (g_err || key_at < 0 || priority_at < 0 || size_of(item_type) != ITEM_SIZE || n > MOST_ITEMS_OUT)
        return fail("the stack's items differ"), -1;
    for (uint32_t i = 0; i < n; i++)
        if (rd32(data + i * (uint64_t)ITEM_SIZE + key_at) == COVER_KEY) {
            *priority = (int32_t)rd32(data + i * (uint64_t)ITEM_SIZE + priority_at);
            return (int)i;
        }
    return -1;
}

static uint32_t corner_namespace(void) {
    uint32_t ns = 5381;
    for (const char *c = "OrbiSkate.HudCorner"; *c; c++)
        ns = ns * 33 ^ (uint8_t)*c;
    return ns;
}

// Our item put last into the stack: empty content, our key, the stack's transition as a push gives it.
static void insert_cover(Value items) {
    if (!alive(g_cover)) { // ponytail: never destroyed (no model destroy ported): one item model per HUD load
        uint64_t type = schema_type(ITEM_SCHEMA, ITEM_SIZE);
        Value cover = {type ? g_create(g_mgr, type, COVER_ID, corner_namespace(), 0, 2) : 0, type};
        if (!address(cover))
            return fail("stack item create failed");
        init_text(cover, 0);
        uint32_t key = COVER_KEY;
        int32_t priority = COVER_COUNTED;
        set(field(cover, ITEM_KEY), &key, 4);
        set(field(cover, ITEM_PRIORITY), &priority, 4);
        Value from = field(g_stack, DEFAULT_TRANSITION), to = field(cover, ITEM_TRANSITION);
        uint8_t transition[16];
        if (!g_err && (size_of(from.type) != sizeof(transition) || size_of(to.type) != sizeof(transition)))
            fail("the stack's transition differs");
        uint64_t at = address(from);
        if (at) {
            memcpy(transition, (const void *)at, sizeof(transition));
            set(to, transition, sizeof(transition));
        }
        if (g_err)
            return;
        g_cover = cover;
    }
    // hub.c set_items: {count, capacity} then the items, deep-copied by the engine; the game's rows keep their slots.
    static uint64_t storage[1 + (MOST_ITEMS + 1) * ITEM_SIZE / 8];
    uint32_t n = array_count(items);
    uint64_t data = rd64(address(items)), cover_at = address(g_cover);
    if (g_err || n >= MOST_ITEMS || (n && !data))
        return fail("the stack is full");
    uint32_t header[2] = {n + 1, n + 1};
    memcpy(storage, header, 8);
    if (n)
        memcpy(storage + 1, (const void *)data, (size_t)n * ITEM_SIZE);
    memcpy((uint8_t *)(storage + 1) + (size_t)n * ITEM_SIZE, (const void *)cover_at, ITEM_SIZE);
    uint64_t pointer = (uint64_t)(storage + 1);
    set(items, &pointer, 8);
}

static void hide_dpad(int hidden) {
    if (!alive(g_stack)) {
        g_stack = (Value){0, 0};
        if (elapsed_ms() < g_next_stack_scan)
            return;
        g_next_stack_scan = elapsed_ms() + 1000;
        Value root = find_root(HUD_VIEW, holds_dpad);
        g_err = NULL;
        g_stack = root.handle ? field(root, DPAD_STACK) : root;
        if (!g_stack.handle) {
            g_counted = 0; // no HUD: our item, if any, went with the old one
            return;
        }
    }
    Value items = field(g_stack, STACK_ITEMS);
    int32_t priority = 0;
    const int i = cover_index(items, &priority);
    const int32_t want = hidden ? COVER_COUNTED : COVER_IDLE;
    if (i < 0 && hidden)
        insert_cover(items);
    else if (i >= 0 && priority != want)
        set(field(element(items, (uint32_t)i), ITEM_PRIORITY), &want, 4);
    g_counted = hidden || (g_err && i >= 0 && priority == COVER_COUNTED);
}

// ---- the score HUD held down (the model write hook writes ours) ----

typedef struct {
    uint32_t hash;
    unsigned size;
    uint64_t down;
} Switch;
static const Switch k_switches[3] = {
    {0x3aa2f739u, 1, 0}, // HudWidgetActive
    {0x0426783fu, 4, 2}, // ScoringWidgetExtraInfoStyle: None
    {0x7f3e74e7u, 4, 0}, // SequenceState: down
};
static Value g_score, g_fields[3];
static int g_offsets[3];
static volatile uint64_t g_handles[3], g_meant[3];
static volatile int g_taken[3], g_any_taken;

static void bind(int i, Value v) {
    if (g_handles[i] == v.handle)
        return;
    g_taken[i] = 0;
    __sync_synchronize();
    g_handles[i] = v.handle;
    g_fields[i] = v;
}

const void *rs_hud_corner_write(uint64_t handle, const void *value) {
    if (!g_any_taken || !handle || !value)
        return value;
    for (int i = 0; i < 3; i++) {
        if (!g_taken[i] || handle != g_handles[i])
            continue;
        if (value == &k_switches[i].down) // our own publish
            return value;
        uint64_t meant = 0;
        memcpy(&meant, value, k_switches[i].size);
        g_meant[i] = meant;
        return &k_switches[i].down;
    }
    return value;
}

static int find_score(void) {
    if (alive(g_score))
        return 1;
    g_score = (Value){0, 0};
    for (int i = 0; i < 3; i++)
        bind(i, g_score);
    g_any_taken = 0; // the model went, and what we held with it
    if (elapsed_ms() < g_next_score_scan)
        return 0;
    g_next_score_scan = elapsed_ms() + 1000;
    Value root = find_root(SCORE_VIEW, NULL);
    g_err = NULL;
    if (!root.handle)
        return 0;
    for (int i = 0; i < 3; i++) {
        uint64_t t = 0;
        g_offsets[i] = member(root.type, k_switches[i].hash, &t);
        if (g_offsets[i] < 0 || size_of(t) != k_switches[i].size)
            return fail("a score HUD field differs"), 0;
        bind(i, field(root, k_switches[i].hash));
    }
    if (g_err)
        return 0;
    g_score = root;
    return 1;
}

static void hold_score(int held) {
    static uint64_t back[3]; // what is given back, alive while the publish reads it
    uint64_t at = address(g_score);
    if (!at)
        return;
    for (int i = 0; i < 3; i++) {
        uint64_t now = 0;
        memcpy(&now, (const void *)(at + g_offsets[i]), k_switches[i].size);
        if (held) {
            if (!g_taken[i]) {
                g_meant[i] = now; // what the game means until it writes otherwise
                __sync_synchronize();
                g_taken[i] = 1;
                g_any_taken = 1;
            }
            if (now != k_switches[i].down)
                set(g_fields[i], &k_switches[i].down, k_switches[i].size);
        } else if (g_taken[i]) {
            g_taken[i] = 0;
            __sync_synchronize();
            back[i] = g_meant[i];
            if (now != back[i])
                set(g_fields[i], &back[i], k_switches[i].size);
        }
    }
    g_any_taken = g_taken[0] || g_taken[1] || g_taken[2];
}

int rs_hud_corner_tick(int hidden) {
    static int s_ready = -1;
    static const char *s_last_err;
    if (!hidden && !g_counted && !g_any_taken)
        return 1; // the game's own corner, untouched
    if (s_ready < 0) {
        g_record = (model_record_fn)checked_function("model_record");
        g_create = (model_create_fn)checked_site(&ADDR_CHALLENGE_SITES[0], "model_create");
        g_value = (model_value_fn)checked_function("model_value");
        g_field = (model_field_fn)checked_function("model_field");
        g_publish = (model_publish_fn)checked_site(&ADDR_CHALLENGE_SITES[1], "model_publish_value");
        s_ready = g_record && g_create && g_value && g_field && g_publish;
        if (!s_ready)
            rs_log("OrbiSkate: hud corner: the UI model functions differ, the corner stays as it is");
    }
    if (!s_ready)
        return 1;
    uint64_t ui = stall_u64(g_base + ADDR_UI_MANAGER), mgr = ui && ui != ~0ull ? stall_u64(ui + ADDR_UI_MODEL) : 0;
    if (mgr != g_mgr) { // a new registry holds the game's own state: ours went with the old one
        g_mgr = mgr;
        g_stack = g_cover = g_score = (Value){0, 0};
        g_counted = 0;
        for (int i = 0; i < 3; i++)
            bind(i, g_score);
        g_any_taken = 0;
    }
    if (!g_mgr || g_mgr == ~0ull)
        return 1;
    g_err = NULL;
    hide_dpad(hidden);
    // Without the model write hook the score HUD is never taken (ReSkate), but what was taken is always given back.
    const int hold = hidden && rs_trick_feed_hooked();
    if (!g_err && (hold || g_any_taken) && find_score())
        hold_score(hold);
    if (g_err != s_last_err) {
        s_last_err = g_err;
        if (g_err)
            rs_log("OrbiSkate: [+%lu ms] hud corner: %s", elapsed_ms(), g_err);
    }
    if (g_err) // the stack is looked for again; a gone score model is found again by find_score
        g_stack = (Value){0, 0};
    return !g_counted && !g_any_taken;
}
#else
int rs_hud_corner_tick(int hidden) { return 1; }
const void *rs_hud_corner_write(uint64_t handle, const void *value) { return value; }
#endif
