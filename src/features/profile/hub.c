// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/overlay/overlay.h"

// local_hub=1: ReSkate Extension/UI/NativeMenu/native_hub.cpp (update_hub), with the parts of native_menu_data.cpp's
// Context it needs. The pause menu's Hub lists live-service tiles (Store, skate.Pass, bounties, missions, crew bounties)
// that have no content offline: they are hidden, News and Profile stay (notes/re/ui_hub_tiles.md).

#if defined(ADDR_UI_MANAGER)
typedef uint64_t (*model_record_fn)(uint64_t mgr, uint64_t handle, uint8_t);
typedef uint64_t (*model_create_fn)(uint64_t mgr, uint64_t type, uint64_t id, uint32_t ns, uint8_t, uint8_t);
typedef uint64_t (*model_value_fn)(uint64_t mgr, uint64_t handle, uint8_t, uint8_t);
typedef uint64_t (*model_field_fn)(uint64_t mgr, uint64_t handle, uint32_t index, uint32_t element, uint8_t);
typedef uint8_t (*model_publish_fn)(uint64_t mgr, uint64_t handle, uint64_t type, const void *data);

static model_record_fn g_record;
static model_create_fn g_create;
static model_value_fn g_value;
static model_field_fn g_field;
static model_publish_fn g_publish;

typedef struct {
    uint64_t handle, type;
} Value;
typedef struct {
    uint64_t record, handle;
} Ref;
typedef struct {
    uint64_t blueprint;
    Ref data;
} Widget;

// ---- Context (native_menu_data.cpp). Every call fails soft: the first error is kept and the rest become no-ops. ----

static uint64_t g_mgr;
static const char *g_err;

static void fail(const char *why) {
    if (!g_err)
        g_err = why;
}
// Null-tolerant reads: a failed lookup gives 0, and 0 + a field offset is never dereferenced.
#define RS_LOW 0x10000ull
static uint64_t rd64(uint64_t at) { return at >= RS_LOW ? *(const volatile uint64_t *)at : 0; }
static uint32_t rd32(uint64_t at) { return at >= RS_LOW ? *(const volatile uint32_t *)at : 0; }
static uint16_t rd16(uint64_t at) { return at >= RS_LOW ? *(const volatile uint16_t *)at : 0; }
static unsigned kind(uint64_t type) { return (rd16(rd64(type) + 4) >> 5) & 31; }
static unsigned size_of(uint64_t type) { return kind(type) == 3 ? 8 : rd16(rd64(type) + 6); }

// PC model_type, inlined in rs_model_field on PS4: type table at manager +0x600, 72-byte entries.
static uint64_t type_of(uint64_t handle) {
    uint64_t rec = handle ? g_record(g_mgr, handle, 0) : 0;
    if (!rec)
        return 0;
    uint64_t entry = rd64(g_mgr + 0x600) + 72ull * (rd16(rec + 4) & 0x7fff);
    uint64_t begin = rd64(entry + 8);
    return begin != rd64(entry + 16) ? rd64(begin) : 0;
}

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
    return 0; // not loaded yet
}

static uint64_t address(Value v) {
    if (g_err)
        return 0;
    if (!v.handle || !v.type || type_of(v.handle) != v.type)
        return fail("model expired"), 0;
    uint64_t at = g_value(g_mgr, v.handle, 0, 1);
    return at ? at : (fail("model value unavailable"), 0);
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
        uint64_t type = rd64(entry + 16);
        uint64_t h = g_field(g_mgr, v.handle, i, ~0u, 0);
        if (!h || type_of(h) != type)
            return fail("field handle differs"), none;
        Value r = {h, type};
        return r;
    }
    return fail("field schema differs"), none;
}

static Value path(Value v, const uint32_t *hashes, int n) {
    for (int i = 0; i < n; i++)
        v = field(v, hashes[i]);
    return v;
}
#define PATH(v, ...) path((v), (const uint32_t[]){__VA_ARGS__}, sizeof((const uint32_t[]){__VA_ARGS__}) / 4)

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
    uint64_t type = rd64(rd64(array.type) + 0x30);
    uint64_t h = g_field(g_mgr, array.handle, ~0u, index, 0);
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

static void text(Value v, char *out, size_t n) {
    out[0] = 0;
    uint64_t at = address(v);
    if (!at || kind(v.type) != 7)
        return fail("text field differs");
    read_cstr(rd64(at), out, n);
}

// ---- Hub (native_hub.cpp) ----

#define TILE_LIST_SCHEMA 0x74b1ea1du
#define TILE_LIST_SIZE 392
#define TILE_ITEMS 0x67223da7u
#define TILE_PRESENTER 0x214d4984u
#define TILE_BUTTON 0x0fb0d794u
#define TILE_CONTENT 0x214d4984u
#define TILE_TITLE 0x77b8ed0bu
#define TEXT_FIELD 0x4d8e01b9u
#define NAVIGATION 0xb1e14cd6u
#define DELEGATE 0x9c76b86cu
#define ACTION 0xa2b71c93u
#define ACTION_ACTIVE 0x4b3146e9u
#define LIMITED_INTERACTIVITY 0x67212c85u
#define LAYER_BLUEPRINT 0x8d1441c7u
#define DEFAULT_INDEX 0x1600d48eu
#define BUTTON_STYLE_SCHEMA 0x3d13ff54u
#define BUTTON_STYLE_SIZE 120
#define BUTTON_STYLE_REF 0x8cc042efu
#define STATE_FILLS 0x2d393a3au
#define FOCUS_FILLS 0x343abac3u
#define PARTITION_SCHEMA 0xf0b42cc6u
#define PARTITION_LEFT 0xf750f0a2u
#define PARTITION_RIGHT 0x29023866u
#define LIST_ANCHOR_POINT 0xb9eae335u
#define EMPTY_STYLE_ID 0x52534d5048554253ull // "RSMPHUBS", as ReSkate
#define MAX_TILES 32

static const char *const removed_navigation[] = {"HUB_Nav_Events", "HUB_Nav_Quests", "HUB_Nav_CrewProgression"};
static const char *const removed_titles[] = {"ID_MENU_STORE", "ID_MENU_SKATEPASS"};
static const uint32_t state_fill_fields[] = {0xb6c6aace, 0xe8f882b7, 0x69cf50ca, 0x182004ff,
                                             0xfadedb6a, 0x24996c65, 0xb0db14be};
static const uint32_t focus_fill_fields[] = {0xf622ea66, 0x943abf2d, 0x287f4815};

static Value g_empty_style;
static uint64_t g_empty_style_mgr;

static Value interact(Value item) { return PATH(item, TILE_PRESENTER, TILE_BUTTON, 0xa704272a, 0xc52416ef, 0xa704272a); }

static int listed(const char *const *names, size_t n, const char *name) {
    for (size_t i = 0; i < n; i++)
        if (strcmp(names[i], name) == 0)
            return 1;
    return 0;
}

// A copy of the tile's own style with every fill set to the game's empty fill: nothing of the tile is drawn.
static Value empty_tile_style(Value style_ref) {
    Value none = {0, 0};
    if (g_empty_style.handle && g_empty_style_mgr == g_mgr && type_of(g_empty_style.handle) == g_empty_style.type)
        return g_empty_style;
    uint64_t at = address(style_ref);
    Ref current = {rd64(at), rd64(at + 8)};
    Value source = {current.handle, current.handle ? type_of(current.handle) : 0};
    uint64_t style_type = schema_type(BUTTON_STYLE_SCHEMA, BUTTON_STYLE_SIZE);
    if (g_err || !source.handle || !style_type || source.type != style_type)
        return fail("Hub tile style differs"), none;
    uint64_t empty = rd64(address(PATH(source, STATE_FILLS, 0x69cf50ca)));
    char name[96];
    read_cstr(empty ? rd64(empty + 0x18) : 0, name, sizeof(name));
    if (g_err || strcmp(name, "UI/Foundations/Styles/FIll/Common/FillStyle_Empty") != 0)
        return fail("Hub empty fill is unavailable"), none;
    uint32_t ns = 5381;
    for (const char *c = "OrbiSkate.Hub"; *c; c++)
        ns = ns * 33 ^ (uint8_t)*c;
    Value style = {g_create(g_mgr, style_type, EMPTY_STYLE_ID, ns, 0, 2), style_type};
    uint64_t source_at = address(source);
    if (!address(style) || !source_at)
        return fail("Hub style create failed"), none;
    uint8_t bytes[BUTTON_STYLE_SIZE];
    memcpy(bytes, (const void *)source_at, sizeof(bytes));
    g_publish(g_mgr, style.handle, style.type, bytes);
    for (size_t i = 0; i < sizeof(state_fill_fields) / 4; i++)
        set(PATH(style, STATE_FILLS, state_fill_fields[i]), &empty, 8);
    for (size_t i = 0; i < sizeof(focus_fill_fields) / 4; i++)
        set(PATH(style, FOCUS_FILLS, focus_fill_fields[i]), &empty, 8);
    if (g_err)
        return none;
    g_empty_style = style;
    g_empty_style_mgr = g_mgr;
    return style;
}

// A tile hidden earlier has lost its title and action: it is known by the empty style it was given.
static int already_hidden(Value item) {
    if (!g_empty_style.handle || g_empty_style_mgr != g_mgr)
        return 0;
    return rd64(address(PATH(item, TILE_PRESENTER, TILE_BUTTON, BUTTON_STYLE_REF)) + 8) == g_empty_style.handle;
}

// Keeps the tile's slot so the tiles after it stay where they were; it shows nothing and does nothing.
static void hide_in_place(Value item) {
    Value style_ref = PATH(item, TILE_PRESENTER, TILE_BUTTON, BUTTON_STYLE_REF);
    Value style = empty_tile_style(style_ref);
    if (g_err)
        return;
    if (rd64(address(style_ref) + 8) != style.handle) {
        Ref r = {0, style.handle};
        set(style_ref, &r, sizeof(r));
    }
    Value tile_widget = PATH(item, TILE_PRESENTER, TILE_CONTENT);
    uint64_t w = address(tile_widget);
    if (w && (rd64(w) || rd64(w + 8) || rd64(w + 16))) {
        Widget none = {0, {0, 0}};
        set(tile_widget, &none, sizeof(none));
    }
    // An inactive tile draws the "limited interactivity" layer (a gray panel); without its blueprint nothing is drawn.
    Value limited = PATH(item, TILE_PRESENTER, LIMITED_INTERACTIVITY, LAYER_BLUEPRINT);
    if (rd64(address(limited))) {
        uint64_t zero = 0;
        set(limited, &zero, 8);
    }
    Value handler = interact(item), action = field(handler, ACTION);
    char nav[64];
    text(field(action, NAVIGATION), nav, sizeof(nav));
    if (nav[0]) {
        uint64_t empty = g_base + ADDR_EMPTY_STRING; // the publish copies it
        set(field(action, NAVIGATION), &empty, 8);
    }
    Value del = field(action, DELEGATE);
    if (rd64(address(del))) {
        uint64_t zero = 0;
        set(del, &zero, 8);
    }
    Value active = field(handler, ACTION_ACTIVE);
    uint64_t a = address(active);
    if (a && *(const volatile uint8_t *)a) {
        uint8_t no = 0;
        set(active, &no, 1);
    }
}

static void title_key(Value item, char *out, size_t n) {
    out[0] = 0;
    uint64_t w = address(PATH(item, TILE_PRESENTER, TILE_CONTENT));
    uint64_t handle = w ? rd64(w + 16) : 0, type = handle ? type_of(handle) : 0;
    if (!type || g_err)
        return;
    Value data = {handle, type};
    const char *saved = g_err;
    text(PATH(data, TILE_TITLE, TEXT_FIELD), out, n);
    if (!saved && g_err) { // a tile whose data has no title
        g_err = NULL;
        out[0] = 0;
    }
}

// Roots of the model registry (manager +0x98/+0xa0, 40-byte records) whose type has one of `hash`.
typedef void (*root_fn)(Value root);
static void for_roots(uint32_t hash, root_fn fn) {
    uint64_t first = rd64(g_mgr + 0x98), last = rd64(g_mgr + 0xa0);
    uint64_t table = rd64(g_mgr + 0x600), table_end = rd64(g_mgr + 0x608);
    if (!first || last < first || (last - first) % 40 || last - first > 131072ull * 40 || !table ||
        table_end < table || (table_end - table) % 72)
        return fail("model registry differs");
    uint64_t types = (table_end - table) / 72;
    for (uint64_t at = first; at < last && !g_err; at += 40) {
        uint16_t t = rd16(at + 24);
        if (rd32(at + 28) != ~0u || !rd64(at + 8) || t >= types)
            continue;
        uint64_t begin = rd64(table + t * 72ull + 8);
        uint64_t candidate = begin ? rd64(begin) : 0;
        if (!candidate || (hash && rd32(rd64(candidate)) != hash)) // hash 0: every root
            continue;
        uint64_t handle = rd64(at + 16);
        if (type_of(handle) != candidate)
            continue;
        Value root = {handle, candidate};
        fn(root);
    }
}

static void remove_tiles(Value root) {
    Value list = field(root, TILE_ITEMS);
    uint32_t count = array_count(list);
    if (g_err || count > MAX_TILES) // a longer list of this type is not the Hub's (the music screen's 55 playlists)
        return;
    uint64_t data = rd64(address(list));
    unsigned stride = size_of(rd64(rd64(list.type) + 0x30));
    uint8_t unwanted[MAX_TILES] = {0};
    uint32_t last_kept = 0; // one past the last tile that stays
    for (uint32_t i = 0; i < count && !g_err; i++) {
        Value item = element(list, i);
        char nav[64], title[64];
        text(PATH(interact(item), ACTION, NAVIGATION), nav, sizeof(nav));
        title_key(item, title, sizeof(title));
        unwanted[i] = already_hidden(item) || listed(removed_navigation, 3, nav) || listed(removed_titles, 2, title);
        if (!unwanted[i])
            last_kept = i + 1;
    }
    // Hide the ones before a kept tile; drop the trailing ones.
    for (uint32_t i = 0; i < last_kept && !g_err; i++)
        if (unwanted[i])
            hide_in_place(element(list, i));
    // Focus entering the list starts on its first shown tile, not a hidden one.
    uint32_t first_kept = 0;
    while (first_kept < count && unwanted[first_kept])
        first_kept++;
    Value entry = field(root, DEFAULT_INDEX);
    uint64_t e = address(entry);
    int32_t current = e ? *(const volatile int32_t *)e : -1;
    if (first_kept < last_kept && current >= 0 && (uint32_t)current < count && unwanted[current])
        set(entry, &first_kept, 4);
    int trailing = 0;
    for (uint32_t i = last_kept; i < count; i++)
        trailing |= unwanted[i];
    if (trailing && !g_err && stride && stride <= 8192) {
        // The engine deep-copies the elements synchronously: {u32 count, u32 capacity} then the kept elements.
        static uint64_t storage[1 + (MAX_TILES * 8192) / 8];
        uint32_t header[2] = {last_kept, last_kept};
        memcpy(storage, header, 8);
        memcpy(storage + 1, (const void *)data, (size_t)last_kept * stride);
        uint64_t pointer = (uint64_t)(storage + 1);
        set(list, &pointer, 8);
    }
}

static uint64_t g_list_type;
#define HUB_LIST_RECORD "HUB_Base_ContentResources/HUB_TileList"

// The tile count of a Hub tile list shown in a partition side, or -1.
static int hub_list_tiles(uint64_t w) {
    uint64_t blueprint = rd64(w), record = rd64(w + 8), handle = rd64(w + 16);
    if (!blueprint || !record || !handle)
        return -1;
    char name[64];
    read_cstr(rd64(record + 0x28), name, sizeof(name));
    if (strncmp(name, HUB_LIST_RECORD, strlen(HUB_LIST_RECORD)) != 0 || type_of(handle) != g_list_type)
        return -1;
    Value list = {handle, g_list_type};
    return (int)array_count(field(list, TILE_ITEMS));
}

// With every tile of the left list gone, the Hub has nothing to focus: the right list (News, Profile) moves left.
static void move_column(Value root) {
    Value left = field(root, PARTITION_LEFT), right = field(root, PARTITION_RIGHT);
    uint64_t r = address(right), l = address(left);
    if (!r || !l)
        return;
    Widget right_widget = {rd64(r), {rd64(r + 8), rd64(r + 16)}};
    if (hub_list_tiles(r) <= 0 || hub_list_tiles(l) > 0)
        return;
    Widget none = {0, {0, 0}};
    set(left, &right_widget, sizeof(right_widget));
    set(right, &none, sizeof(none));
}

// The moved list takes the left list's anchor (ListAnchorPoint 0).
static void align_column(Value root) {
    uint64_t l = address(field(root, PARTITION_LEFT)), r = address(field(root, PARTITION_RIGHT));
    if (!l || !r || hub_list_tiles(l) <= 0 || rd64(r))
        return;
    Value list = {rd64(l + 16), g_list_type};
    Value anchor = field(list, LIST_ANCHOR_POINT);
    uint64_t a = address(anchor);
    int32_t zero = 0;
    if (a && *(const volatile int32_t *)a != 0)
        set(anchor, &zero, 4);
}


// ---- Pause tab stack probe (native_menu.cpp insert): read-only, logs the top-bar tabs once (notes/re/ui_pause_tabs.md) ----

#define MENU_CORE 0xde615b97u
#define MENU_CORE_SIZE 1392
#define MENU_CONTENT 0x716496c8u
#define MENU_ITEMS 0x61742cb4u
#define MENU_TAB_DATA 0x0791c4f7u
#define MENU_TAB_LABEL 0x58c9d354u
#define MENU_TARGET_INDEX 0x18f8355bu
#define MENU_STACK_STRIDE 1424
#define MENU_KEY_OFFSET 0x568
#define MENU_COMPANION_INDEX 0x55511280u
#define MENU_KEY_TABS 0x52534d50u // "RSMP", ReSkate's our_key: Multiplayer, +0x100 Mod Options, +0x200 Mod Manager
#define MENU_OWN_TABS 3
#define MENU_MAX_TABS 16

static int g_tabs_logged;

// A tab's label; "" when it is not text (soft: does not poison g_err).
static void tab_label(Value list, uint32_t i, char *out, size_t n) {
    const char *saved = g_err;
    text(PATH(element(list, i), MENU_TAB_DATA, MENU_TAB_LABEL, TEXT_FIELD), out, n);
    if (!saved && g_err) {
        g_err = NULL;
        out[0] = 0;
    }
}

static uint32_t tab_key(uint64_t data, uint32_t i) { return rd32(data + (uint64_t)i * MENU_STACK_STRIDE + MENU_KEY_OFFSET); }

static void log_pause_tabs(Value core) {
    if (g_tabs_logged || size_of(core.type) != MENU_CORE_SIZE)
        return;
    Value list = PATH(core, MENU_CONTENT, MENU_ITEMS);
    uint32_t count = array_count(list);
    if (g_err || count < 2 || count > 16)
        return;
    uint64_t data = rd64(address(list));
    if (!data || size_of(rd64(rd64(list.type) + 0x30)) != MENU_STACK_STRIDE)
        return fail("pause tab stride differs");
    char line[512];
    size_t n = (size_t)snprintf(line, sizeof(line), "pause tabs: n=%u selected=%d |", count,
                                (int)rd32(address(PATH(core, MENU_CONTENT, MENU_TARGET_INDEX))));
    for (uint32_t i = 0; i < count && n + 64 < sizeof(line) && !g_err; i++) {
        char label[40];
        tab_label(list, i, label, sizeof(label));
        n += (size_t)snprintf(line + n, sizeof(line) - n, " [%u]%s key=%08x", i, label,
                              tab_key(data, i));
    }
    if (!g_err) {
        g_tabs_logged = 1;
        rs_log("OrbiSkate: [+%lu ms] %s", elapsed_ms(), line);
    }
}

// ---- UI texture registry (native_menu_data.cpp with_texture_assets), notes/re/ui_texture_registry.md ----
// Image assets are told by their name (pointer at +0x18). ponytail: read-only walk without the registry's lock (the 1.29 lock
// function is not ported) and without the asset type check; every read is a safe read. Add the lock if a crash shows in it.
#if defined(ADDR_TEXTURE_REGISTRY)
static int name_is(uint64_t text, const char *want) {
    char got[160];
    read_cstr(text, got, sizeof(got));
    return strcasecmp(got, want) == 0;
}

// Fills out[i] with the asset named names[i] (0: not loaded); returns how many were found. *nodes: assets walked.
static int texture_find(const char *const *names, int n, uint64_t *out, unsigned *nodes) {
    int found = 0;
    unsigned walked = 0;
    for (int k = 0; k < n; k++)
        out[k] = 0;
    uint64_t mgr = stall_u64(g_base + ADDR_TEXTURE_REGISTRY);
    uint64_t table = mgr && mgr != ~0ull ? stall_u64(mgr + 0x98) : 0;
    uint64_t buckets = table && table != ~0ull ? stall_u32(mgr + 0xa0) : 0;
    if (!buckets || buckets > 65536)
        return 0;
    for (uint64_t i = 0; i < buckets && walked < 40000 && found < n; i++)
        for (uint64_t node = stall_u64(table + i * 8); node && node != ~0ull && walked < 40000; node = stall_u64(node + 16)) {
            walked++;
            uint64_t asset = stall_u64(node + 8), name = asset && asset != ~0ull ? stall_u64(asset + 0x18) : 0;
            if (!name || name == ~0ull)
                continue;
            for (int k = 0; k < n; k++)
                if (!out[k] && name_is(name, names[k])) {
                    out[k] = asset;
                    found++;
                }
        }
    if (nodes)
        *nodes = walked;
    return found;
}

// The art ReSkate gives its tabs (native_menu.cpp idle_icons / focused_icons).
static const char *const TAB_ICON_SOCIAL[2] = {"UI/Textures/Icons/HUB/img_Icon_SocialDefault_512",
                                               "UI/Textures/Icons/HUB/img_Icon_SocialFocused_512"};
static const char *const TAB_ICON_TRICKS[2] = {"UI/Textures/Skatepedia/img_Skatepedia_SkateTricks_Idle_1024",
                                               "UI/Textures/Skatepedia/img_Skatepedia_SkateTricks_Focused_1024"};

static int g_textures_logged; // 1: all four found, stop
static unsigned g_textures_nodes, g_textures_runs;

// texture_probe: logs the registry's state while the tab art is not all loaded yet (it loads with the pause menu).
static void probe_textures(void) {
    const char *const names[4] = {TAB_ICON_SOCIAL[0], TAB_ICON_SOCIAL[1], TAB_ICON_TRICKS[0], TAB_ICON_TRICKS[1]};
    uint64_t asset[4];
    unsigned nodes = 0;
    int found = texture_find(names, 4, asset, &nodes);
    g_textures_runs++;
    if (found == 4)
        g_textures_logged = 1;
    else if (!nodes || nodes == g_textures_nodes || g_textures_runs > 40) // nothing new loaded since the last run: stay quiet
        return;
    g_textures_nodes = nodes;
    rs_log("OrbiSkate: [+%lu ms] textures: nodes=%u | social %s/%s, tricks %s/%s, vtable(base+)=%llx", elapsed_ms(), nodes,
           asset[0] ? "yes" : "no", asset[1] ? "yes" : "no", asset[2] ? "yes" : "no", asset[3] ? "yes" : "no",
           asset[0] ? (unsigned long long)(stall_u64(asset[0]) - g_base) : 0ull);
}
#endif

// ---- Store tab -> Multiplayer, Mod Options, Mod Manager (native_menu.cpp insert), hide_shop_tab ----
// ReSkate has no store: the Store item is taken out and ReSkate's three tabs are appended last (the pause menu needs >= 5
// items). ponytail: each new item is a copy of Social's, so its page is Social's until an owned page exists.

// The engine deep-copies the elements synchronously: {u32 count, u32 capacity} then the items.
static void set_items(Value list, const uint8_t *items, uint32_t n) {
    static uint64_t storage[1 + (MENU_MAX_TABS * MENU_STACK_STRIDE) / 8];
    uint32_t header[2] = {n, n};
    memcpy(storage, header, 8);
    memcpy(storage + 1, items, (size_t)n * MENU_STACK_STRIDE);
    uint64_t pointer = (uint64_t)(storage + 1);
    set(list, &pointer, 8);
}

// ---- Owned pages (native_menu.cpp, the Page_Widget built for each tab), own_pages ----
// ReSkate builds a page from nothing and draws its body with its overlay. Here the page is a copy of the game's Social page in a
// model of our own: its title is ours and its body widgets are cleared, so nothing of Social's shows (a widget with no
// blueprint draws nothing, as for the hidden Hub tiles). The frame, backdrop and Back of Social's page stay.
// ponytail: the models are never destroyed (ReSkate's models.destroy is not ported): a few KB leak per pause menu opened.

#define PAGE_SCHEMA 0x5844be65u
#define PAGE_SIZE 1968
#define PAGE_TITLE 0x3781b603u
#define PAGE_ID 0x52534d5050470000ull // "RSMPPG", plus a serial

// native_menu_data.cpp initialize_text. The typed read of a text field calls strlen even on an optional empty one.
static void init_text(Value v, unsigned depth) {
    if (g_err || depth > 8)
        return;
    unsigned k = kind(v.type);
    if (k == 7) {
        if (!rd64(address(v))) {
            uint64_t empty = g_base + ADDR_EMPTY_STRING; // the publish copies it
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

// ---- Page tree probe (page_probe): what the game's Social page is made of, to build native rows from the same parts ----
static unsigned g_dump_lines;
static uint32_t g_dump_skip; // a field hash not walked (0 = none)

// Brief tree: only the widgets (Presenters with their blueprint), arrays, named assets and filled texts are printed; `shown` is the
// indent, `rec` the real depth. Scalars and styles are walked but not printed.
static void dump_value(Value v, unsigned shown, unsigned rec, const char *label) {
    if (g_err || rec > 18 || g_dump_lines > 700)
        return;
    unsigned k = kind(v.type), sz = size_of(v.type);
    uint64_t at = address(v), meta = rd64(v.type);
    int presenter = k == 2 && rd32(meta) == 0x395d20a4u;
    char extra[140] = "";
    int show = 0;
    if (k == 7 && at) {
        read_cstr(rd64(at), extra, sizeof(extra));
        show = extra[0] != 0;
    } else if (k == 3 && at && rd64(at)) {
        char name[110];
        read_cstr(rd64(rd64(at) + 0x18), name, sizeof(name));
        snprintf(extra, sizeof(extra), "asset '%s'", name);
        show = 1;
    } else if (presenter) {
        char name[110] = "";
        if (at && rd64(at))
            read_cstr(rd64(rd64(at) + 0x18), name, sizeof(name));
        snprintf(extra, sizeof(extra), "blueprint '%s'", name);
        show = 1;
    } else if (k == 4) {
        snprintf(extra, sizeof(extra), "[%u]", array_count(v));
        show = 1;
    }
    unsigned ind = shown < 11 ? shown * 2 : 22;
    char pad[24];
    memset(pad, ' ', ind), pad[ind] = 0;
    if (show) {
        g_dump_lines++;
        rs_log("OrbiSkate: tree %s%s %08x %s", pad, label, rd32(meta), extra);
    }
    unsigned next = shown + (show ? 1 : 0);
    if (presenter) { // {blueprint, Ref{record, handle}}: follow the model it points at
        uint64_t handle = at ? rd64(at + 16) : 0, t = handle ? type_of(handle) : 0;
        if (t) {
            Value d = {handle, t};
            dump_value(d, next, rec + 1, "->data");
        }
    } else if (k == 2) {
        uint64_t fields = rd64(meta + 0x60);
        unsigned count = rd16(meta + 0x2a);
        for (unsigned i = 0; i < count && i < 128 && !g_err; i++) {
            uint64_t entry = fields + i * 24ull, child = rd64(entry + 16);
            if (kind(child) == 2 && size_of(child) == 16) // a Ref: not walked
                continue;
            if (g_dump_skip && rd32(entry) == g_dump_skip)
                continue;
            char l[24];
            snprintf(l, sizeof(l), "f%08x", rd32(entry));
            dump_value(field(v, rd32(entry)), next, rec + 1, l);
        }
    } else if (k == 4) {
        uint32_t n = array_count(v);
        for (uint32_t i = 0; i < n && i < 8 && !g_err; i++) {
            char l[24];
            snprintf(l, sizeof(l), "[%u]", i);
            dump_value(element(v, i), next, rec + 1, l);
        }
    }
}

static uint32_t page_namespace(void) {
    uint32_t ns = 5381;
    for (const char *c = "OrbiSkate.Pages"; *c; c++)
        ns = ns * 33 ^ (uint8_t)*c;
    return ns;
}

// The model a Presenter ({blueprint, Ref{record, handle}}) points at.
static Value presenter_data(Value presenter) {
    Value none = {0, 0};
    uint64_t at = address(presenter), handle = at ? rd64(at + 16) : 0, type = handle ? type_of(handle) : 0;
    if (g_err || !type)
        return fail("presenter has no data"), none;
    Value data = {handle, type};
    return data;
}

// A model of our own of `type`, holding `bytes` (the engine copies them the typed way, as for the Hub's style).
static Value make_model(uint64_t type, const void *bytes) {
    static uint64_t serial;
    Value none = {0, 0};
    Value model = {g_create(g_mgr, type, PAGE_ID + 0x1000 + ++serial, page_namespace(), 0, 2), type};
    if (!address(model))
        return fail("model create failed"), none;
    g_publish(g_mgr, model.handle, model.type, bytes);
    init_text(model, 0);
    return model;
}

static Value clone_model(Value source) {
    Value none = {0, 0};
    uint64_t at = address(source), size = size_of(source.type);
    if (g_err || !at || size > 2048)
        return fail("model clone differs"), none;
    uint8_t bytes[2048];
    memcpy(bytes, (const void *)at, size);
    return make_model(source.type, bytes);
}

// ---- Page backdrop (native_menu.cpp initialize): ReSkate puts a Background_Widget in the page's backdrop stack (0x2d393a3a), its style a
// copy of BackgroundStyle.Black.Opaque made translucent (Opaque off, opacity 0.75). 1.29 has no named asset lookup (find_asset), so the
// blueprint and the style come from the game's own Background_Widget, found once in the registry (find_backdrops; root d80a7da6 in the
// backdrop probe log of 2026-10-29, data {int 11, Ref style, pointer}, style 64 bytes with Opaque on and opacity 1.0, as ReSkate's source).
#define BG_DATA_SCHEMA 0x4d7e89f7u
#define BG_DATA_SIZE 32
#define BG_STYLE_SCHEMA 0x9f5f4db5u
#define BG_STYLE_SIZE 64
#define PAGE_BACKDROP_STACK 0x2d393a3au
#define BG_ROOT 0xd80a7da6u
static unsigned g_bg_nodes, g_bg_found, g_bg_styles;
static int g_bg_quiet; // 1: the walk only looks for the source and stops at it
static uint64_t g_bg_bp;                   // the Background_Widget blueprint (an asset: lives as long as the game)
static uint8_t g_bg_style[BG_STYLE_SIZE]; // the game's style, read when found
static void find_backdrops(Value v, unsigned rec, uint32_t root);

// 1 when a value of `type` can hold a counted reference (an object pointer, an array, a Ref's record): such bytes copied from the
// game's own models are not ours to publish (native_body did, and the game crashed in rs_object_release when the level unloaded).
static int holds_refs(uint64_t type, unsigned depth) {
    unsigned k = kind(type);
    if (k == 3 || k == 4 || k == 7 || depth > 8)
        return 1;
    if (k != 2)
        return 0;
    uint64_t meta = rd64(type), fields = rd64(meta + 0x60);
    unsigned count = rd16(meta + 0x2a);
    for (unsigned i = 0; i < count && i < 128; i++)
        if (holds_refs(rd64(fields + i * 24ull + 16), depth + 1))
            return 1;
    return 0;
}

// `src` into `dst` (values of `type`) except the fields that hold references: those keep `dst`'s. Each skipped field is logged once.
static void copy_plain(uint64_t type, uint8_t *dst, const uint8_t *src, unsigned depth) {
    static int logged;
    if (kind(type) == 3) { // an object pointer rs_object_release never releases (weak: bit 2; static: [obj+0x15] & 0x20) is safe to copy
        uint64_t p, obj;
        memcpy(&p, src, 8);
        obj = p & ~4ull;
        int safe = !p || (p & 4) || (rd16(obj + 0x14) >> 8 & 0x20);
        if (safe)
            memcpy(dst, src, 8);
        if (logged++ < 8)
            rs_log("OrbiSkate: pause tabs: backdrop style object 0x%llx %s", (unsigned long long)p, safe ? "copied (never released)" : "kept as created (counted)");
        return;
    }
    if (!holds_refs(type, depth)) {
        memcpy(dst, src, size_of(type));
        return;
    }
    if (kind(type) != 2 || depth > 8)
        return;
    uint64_t meta = rd64(type), fields = rd64(meta + 0x60);
    unsigned count = rd16(meta + 0x2a), size = size_of(type);
    for (unsigned i = 0; i < count && i < 128; i++) {
        uint64_t entry = fields + i * 24ull, child = rd64(entry + 16);
        unsigned off = rd16(entry + 8);
        if (off + size_of(child) > size)
            continue;
        if (holds_refs(child, depth + 1) && kind(child) != 2 && kind(child) != 3 && logged++ < 8)
            rs_log("OrbiSkate: pause tabs: backdrop style field %08x (kind %u, offset %u) kept as created", rd32(entry), kind(child), off);
        copy_plain(child, dst + off, src + off, depth + 1);
    }
}

// A model of our own with the type's defaults (nothing copied from the game's models).
static Value new_model(uint64_t type) {
    static uint64_t serial;
    Value none = {0, 0};
    Value model = {g_create(g_mgr, type, PAGE_ID + 0x2000 + ++serial, page_namespace(), 0, 2), type};
    if (!address(model))
        return fail("model create failed"), none;
    init_text(model, 0);
    return model;
}

static void page_backdrop(Value page, uint32_t key) {
    uint64_t data_type = schema_type(BG_DATA_SCHEMA, BG_DATA_SIZE), style_type = schema_type(BG_STYLE_SCHEMA, BG_STYLE_SIZE);
    if (g_err || !g_bg_bp || !data_type || !style_type)
        return fail("no backdrop source");
    // The game's style values, its references left out (copied raw they were not counted: native_body's crash).
    Value style = new_model(style_type);
    uint64_t style_at = address(style);
    if (!style_at)
        return;
    uint8_t bytes_style[BG_STYLE_SIZE];
    memcpy(bytes_style, (const void *)style_at, BG_STYLE_SIZE);
    copy_plain(style_type, bytes_style, g_bg_style, 0);
    // The resident style is a white one (its fill at +16 reads 1.0 1.0 1.0 0.0 in the backdrop probe, and the copy showed a white veil):
    // ReSkate's is BackgroundStyle.Black.Opaque, so the fill's red, green and blue go to 0.
    static const float black[3] = {0.f, 0.f, 0.f};
    memcpy(bytes_style + 16, black, sizeof(black));
    g_publish(g_mgr, style.handle, style.type, bytes_style);
    uint8_t off = 0;
    float opacity = 0.75f;
    set(field(style, 0x87638719u), &off, 1); // Opaque: off, so the opacity applies
    set(field(style, 0x22092eaeu), &opacity, 4);
    Value data = new_model(data_type);
    int32_t eleven = 11; // as ReSkate and the game's own
    Ref ref = {0, style.handle};
    set(field(data, 0xff242844u), &eleven, 4);
    set(field(data, 0xccf9c3c6u), &ref, sizeof(ref));
    Value stack = field(page, PAGE_BACKDROP_STACK), items = field(stack, MENU_ITEMS);
    if (g_err || size_of(rd64(rd64(items.type) + 0x30)) != MENU_STACK_STRIDE)
        return fail("backdrop stack differs");
    // The item: a new stack item (the type's defaults) with the backdrop in it; its Transition comes from our own page's stack.
    Value item = new_model(rd64(rd64(items.type) + 0x30));
    Widget w = {g_bg_bp, {0, data.handle}};
    set(field(item, MENU_CONTENT), &w, sizeof(w));
    Value from = field(stack, 0x54c9abeeu), to = field(item, 0xd78d240bu); // Transition, from the stack, as ReSkate
    uint64_t at = address(from);
    if (g_err || !at || from.type != to.type || size_of(from.type) > 512)
        return fail("backdrop transition differs");
    uint8_t transition[512];
    memcpy(transition, (const void *)at, size_of(from.type));
    set(to, transition, size_of(from.type));
    at = address(item);
    if (g_err || !at)
        return;
    static uint8_t bytes[MENU_STACK_STRIDE];
    memcpy(bytes, (const void *)at, MENU_STACK_STRIDE);
    memcpy(bytes + MENU_KEY_OFFSET, &key, 4);
    set_items(items, bytes, 1);
    int32_t target = 0;
    uint8_t on = 1;
    set(field(stack, MENU_TARGET_INDEX), &target, 4);
    set(field(stack, 0x369babfeu), &on, 1);
    set(field(stack, 0x3b14d43cu), &off, 1);
    set(field(stack, 0x2a98baa3u), &off, 1);
}

static void find_backdrop_root(Value root) {
    find_backdrops(root, 0, rd32(rd64(root.type)));
    g_err = NULL; // an unreadable root ends its own walk, not the search
}

// The page's body: the first sub-tab of Social's tab list is a HorizontalPartition whose left column is a VerticalPartition
// holding a Label_Widget and a list. Three models of our own mirror it: the label says `text`, the list is dropped.
// Shared child models of Social are only read, never written.
static void native_body(Value page, Value social_page, const char *text) {
    Value social_items = PATH(social_page, MENU_CONTENT, MENU_ITEMS);
    Value tab_list = presenter_data(PATH(element(social_items, 0), MENU_CONTENT));
    Value sub = PATH(tab_list, 0x7c220060u, MENU_ITEMS);
    Value sub_widget = PATH(element(sub, 0), MENU_CONTENT);
    Value h_src = presenter_data(sub_widget);
    Value left = PATH(h_src, PARTITION_LEFT);
    Value v_src = presenter_data(left);
    Value label = PATH(v_src, 0xd7b53526u);
    Value l_src = presenter_data(label);
    if (g_err)
        return;
    uint64_t bp_h = rd64(address(sub_widget)), bp_v = rd64(address(left)), bp_l = rd64(address(label));
    if (!bp_h || !bp_v || !bp_l)
        return fail("Social body blueprints differ");
    Value l = clone_model(l_src), v = clone_model(v_src), h = clone_model(h_src);
    if (g_err)
        return;
    uint64_t name = (uint64_t)text; // the publish copies it
    set(PATH(l, TEXT_FIELD), &name, 8);
    uint8_t plain = 1; // user text, not a localization key
    set(PATH(l, 0x042924a4u), &plain, 1);
    Widget none = {0, {0, 0}};
    Widget wl = {bp_l, {0, l.handle}}, wv = {bp_v, {0, v.handle}}, wh = {bp_h, {0, h.handle}};
    set(PATH(v, 0xd7b53526u), &wl, sizeof(wl));
    set(PATH(v, 0xcb57674fu), &none, sizeof(none));
    set(PATH(h, PARTITION_LEFT), &wv, sizeof(wv));
    set(PATH(h, PARTITION_RIGHT), &none, sizeof(none));
    set(PATH(element(PATH(page, MENU_CONTENT, MENU_ITEMS), 0), MENU_CONTENT), &wh, sizeof(wh));
}

// The native label of a tab page stays empty: the page itself is drawn by the overlay.
static void tab_body(const char *title, char *out, size_t n) {
    (void)title;
    snprintf(out, n, " "); // the pages' content is drawn by the overlay (overlay_page_set), the native label stays empty
}

static void own_page(Value tab_item, Value social_item, const char *title) {
    static uint64_t serial;
    uint64_t page_type = schema_type(PAGE_SCHEMA, PAGE_SIZE);
    uint64_t at = address(PATH(social_item, MENU_CONTENT));
    uint64_t blueprint = rd64(at), handle = rd64(at + 16);
    if (g_err || !page_type || !blueprint || !handle || type_of(handle) != page_type)
        return fail("Social page differs");
    Value social = {handle, page_type};
    Value page = {g_create(g_mgr, page_type, PAGE_ID + ++serial, page_namespace(), 0, 2), page_type};
    uint64_t source = address(social);
    if (!address(page) || !source)
        return fail("page create failed");
    // A fresh page, as ReSkate builds it: only the fields we need come from Social's (its Ref, the Back action, the title,
    // the body stack and two flags); the rest (tab navigation, the cross-play footer, ...) keeps the model's defaults.
    static const uint32_t kept[] = {0x22705a14u, 0x10810f0bu, 0x3781b603u, MENU_CONTENT, 0xe1d821a3u, 0x616cb924u};
    uint8_t bytes[PAGE_SIZE];
    memcpy(bytes, (const void *)address(page), sizeof(bytes)); // the created model's own defaults, not zeros
    for (unsigned i = 0; i < sizeof(kept) / sizeof(kept[0]) && !g_err; i++) {
        Value f = field(social, kept[i]);
        uint64_t fat = address(f), off = fat - source, sz = size_of(f.type);
        if (fat < source || off + sz > PAGE_SIZE)
            return fail("page field out of range");
        memcpy(bytes + off, (const void *)fat, sz);
    }
    if (g_err)
        return;
    g_publish(g_mgr, page.handle, page.type, bytes);
    init_text(page, 0);
    uint64_t name = (uint64_t)title; // the publish copies it
    set(PATH(page, PAGE_TITLE, TEXT_FIELD), &name, 8);
    Value body = PATH(page, MENU_CONTENT, MENU_ITEMS);
    uint32_t n = array_count(body);
    int native = 0;
    if (cfg_enabled("native_body") && !g_err) {
        static char lines[4][400]; // the label keeps the pointer's text? the publish copies it; kept anyway
        static unsigned slot;
        char *buf = lines[slot++ % 4];
        tab_body(title, buf, sizeof(lines[0]));
        native_body(page, social, buf);
        if (g_err) { // the page keeps Social's body, cleared below
            rs_log("OrbiSkate: pause tabs: native body of '%s' failed: %s", title, g_err);
            g_err = NULL;
        } else {
            native = 1;
            rs_log("OrbiSkate: pause tabs: page '%s' has a native label body", title);
        }
    }
    // Social's body items are not kept, not even emptied: they carry Social's stack keys, and the game's widgets for those keys
    // (the replay editor's Keyframe and Effects settings among them, console 2026-10-31) then lost their content. As ReSkate's
    // insert, the page holds only a body of its own (the native one when built), keyed after the tab (tab key + 1).
    uint64_t body_data = rd64(address(body));
    if (!g_err && (!body_data || size_of(rd64(rd64(body.type) + 0x30)) != MENU_STACK_STRIDE))
        return fail("page body stride differs");
    static uint8_t own_body[MENU_STACK_STRIDE];
    if (native) {
        memcpy(own_body, (const void *)body_data, MENU_STACK_STRIDE);
        uint32_t key = rd32(address(tab_item) + MENU_KEY_OFFSET) + 1;
        memcpy(own_body + MENU_KEY_OFFSET, &key, 4);
    }
    set_items(body, own_body, native ? 1 : 0);
    if (g_err)
        return;
    if (g_bg_bp) {
        page_backdrop(page, rd32(address(tab_item) + MENU_KEY_OFFSET) + 16);
        overlay_page_native_backdrop(!g_err);
        if (g_err) {
            rs_log("OrbiSkate: pause tabs: backdrop of '%s' failed: %s", title, g_err);
            g_err = NULL;
        }
    }
    Widget w = {blueprint, {0, page.handle}};
    set(PATH(tab_item, MENU_CONTENT), &w, sizeof(w));
    rs_log("OrbiSkate: pause tabs: page '%s' = Social's page copied (%u body items replaced by %d of its own)", title, n, native);
}

static void replace_store(Value core) {
    if (size_of(core.type) != MENU_CORE_SIZE)
        return fail("menu core schema differs");
    Value list = PATH(core, MENU_CONTENT, MENU_ITEMS);
    uint32_t count = array_count(list);
    if (g_err || count < 5 || count >= MENU_MAX_TABS)
        return;
    uint64_t data = rd64(address(list));
    if (!data || size_of(rd64(rd64(list.type) + 0x30)) != MENU_STACK_STRIDE)
        return fail("pause tab stride differs");
    const uint8_t *items = (const uint8_t *)data;

    int store = -1, social = -1, hub = -1;
    for (uint32_t i = 0; i < count && !g_err; i++) {
        char label[40];
        if (tab_key(data, i) == MENU_KEY_TABS)
            return; // already in
        tab_label(list, i, label, sizeof(label));
        if (strcmp(label, "ID_MENU_STORE") == 0)
            store = (int)i;
        else if (strcmp(label, "ID_MENU_SOCIAL") == 0)
            social = (int)i;
        else if (strcmp(label, "ID_MENU_HUB") == 0)
            hub = (int)i;
    }
    if (g_err || store < 0 || social < 0)
        return;

    // The Store's art, read before the Store item leaves the stack: the Mod Manager takes it (ReSkate's removed_store).
    static const uint32_t icon3[3] = {0xd4f0f044, 0xbc92d1fa, 0xa3c18619};
    static uint8_t store_art[3][256];
    unsigned store_art_size[3] = {0, 0, 0};
    Value store_item = element(list, (uint32_t)store);
    for (int k = 0; k < 3 && !g_err; k++) {
        Value src = PATH(store_item, MENU_TAB_DATA, icon3[k]);
        uint64_t at = address(src);
        if (at && size_of(src.type) <= 256) {
            store_art_size[k] = size_of(src.type);
            memcpy(store_art[k], (const void *)at, store_art_size[k]);
        }
    }

    static uint8_t out[MENU_MAX_TABS * MENU_STACK_STRIDE];
    uint32_t n = 0;
    for (uint32_t i = 0; i < count; i++)
        if ((int)i != store)
            memcpy(out + (size_t)n++ * MENU_STACK_STRIDE, items + (size_t)i * MENU_STACK_STRIDE, MENU_STACK_STRIDE);
    // ReSkate's three tabs, in its order (native_menu_view.h missing_tabs): each a copy of Social's item with its own key.
    // The stack goes from 5 to 7 items, so its length changes and it shows the new tab's page by itself: no Store copy last.
    static const char *const title[MENU_OWN_TABS] = {"MULTIPLAYER", "MOD OPTIONS", "MOD MANAGER"};
    uint32_t first = n;
    for (uint32_t slot = 0; slot < MENU_OWN_TABS; slot++) {
        memcpy(out + (size_t)n * MENU_STACK_STRIDE, items + (size_t)social * MENU_STACK_STRIDE, MENU_STACK_STRIDE);
        uint32_t key = MENU_KEY_TABS + slot * 0x100;
        memcpy(out + (size_t)n++ * MENU_STACK_STRIDE + MENU_KEY_OFFSET, &key, 4);
    }
    set_items(list, out, n);
    if (g_err)
        return;

    // Titles and icons, read back from the stack the engine now holds.
    Value tab[MENU_OWN_TABS];
    for (uint32_t slot = 0; slot < MENU_OWN_TABS && !g_err; slot++) {
        tab[slot] = element(list, first + slot);
        uint64_t text = (uint64_t)title[slot]; // the publish copies it
        set(PATH(tab[slot], MENU_TAB_DATA, MENU_TAB_LABEL, TEXT_FIELD), &text, 8);
    }
    // Multiplayer keeps the Social item's own icons; Mod Options starts from the Hub's, Mod Manager from the Store's.
    if (hub >= 0) {
        Value from = element(list, (uint32_t)(hub < store ? hub : hub - 1));
        for (int k = 0; k < 3 && !g_err; k++) {
            Value src = PATH(from, MENU_TAB_DATA, icon3[k]), dst = PATH(tab[1], MENU_TAB_DATA, icon3[k]);
            uint64_t at = address(src);
            if (at && src.type == dst.type && size_of(src.type) <= 256) {
                uint8_t bytes[256];
                memcpy(bytes, (const void *)at, size_of(src.type));
                set(dst, bytes, size_of(src.type));
            }
        }
    }
    for (int k = 0; k < 3 && !g_err; k++) {
        Value dst = PATH(tab[2], MENU_TAB_DATA, icon3[k]);
        if (store_art_size[k] && size_of(dst.type) == store_art_size[k])
            set(dst, store_art[k], store_art_size[k]);
    }
#if defined(ADDR_TEXTURE_REGISTRY)
    // ReSkate's art (native_menu.cpp idle_icons / focused_icons), when both images are loaded; else the above stays.
    static const char *const *const tab_art[2] = {TAB_ICON_SOCIAL, TAB_ICON_TRICKS}; // Multiplayer, Mod Options
    for (int slot = 0; slot < 2 && !g_err; slot++) {
        uint64_t art[2];
        if (texture_find(tab_art[slot], 2, art, NULL) != 2)
            continue;
        for (int k = 0; k < 2 && !g_err; k++) {
            Value dst = PATH(tab[slot], MENU_TAB_DATA, icon3[k]);
            if (dst.type && size_of(dst.type) == 8)
                set(dst, &art[k], 8);
        }
        rs_log("OrbiSkate: pause tabs: %s icons = ReSkate's", title[slot]);
    }
#endif
    if (cfg_enabled("page_probe") && !g_err) {
        static int dumped;
        if (!dumped++) {
            Value social_item = element(list, (uint32_t)(social < store ? social : social - 1));
            Value item = social_item;
            g_dump_lines = 0;
            dump_value(PATH(item, MENU_CONTENT), 0, 0, "social.content");
            if (g_err)
                rs_log("OrbiSkate: tree stopped: %s", g_err);
            g_err = NULL; // the dump is best effort
            // The tab item itself, without its page: the footer prompts of Social may live here.
            g_dump_lines = 0;
            g_dump_skip = MENU_CONTENT;
            rs_log("OrbiSkate: tree of Social's tab item (no content):");
            dump_value(item, 0, 0, "item");
            g_dump_skip = 0;
            if (g_err)
                rs_log("OrbiSkate: tree stopped: %s", g_err);
            g_err = NULL;
            // Social's page fields, Refs included (the dump skips them): the footer prompts may hang off one.
            {
                Value page = presenter_data(PATH(item, MENU_CONTENT));
                if (!g_err) {
                    uint64_t meta = rd64(page.type), fields = rd64(meta + 0x60);
                    unsigned count = rd16(meta + 0x2a);
                    rs_log("OrbiSkate: social page: %u fields", count);
                    for (unsigned i = 0; i < count && i < 128; i++) {
                        uint64_t entry = fields + i * 24ull, child = rd64(entry + 16);
                        Value f = field(page, rd32(entry));
                        uint64_t at = address(f), h = at && size_of(child) == 16 ? rd64(at + 8) : 0, t = h ? type_of(h) : 0;
                        rs_log("OrbiSkate:   f%08x kind %u size %u%s type %08x", rd32(entry), kind(child), size_of(child),
                               t ? " ref ->" : "", t ? rd32(rd64(t)) : 0);
                        if (t) {
                            Value d = {h, t};
                            g_dump_lines = 0;
                            dump_value(d, 0, 0, "refmodel");
                        } else if (kind(child) == 2 && rd32(entry) != MENU_CONTENT && rd32(entry) != 0x3781b603u) {
                            char l[24];
                            snprintf(l, sizeof(l), "pf%08x", rd32(entry));
                            g_dump_lines = 0;
                            dump_value(f, 0, 0, l);
                        }
                        g_err = NULL;
                    }
                }
                g_err = NULL;
            }
            // The other native pages (Hub, the third tab): looking for a LabelButton_Widget to borrow as a button blueprint.
            for (uint32_t i = 1; i <= 2 && !g_err; i++) {
                g_dump_lines = 0;
                rs_log("OrbiSkate: tree of tab %u:", i);
                dump_value(PATH(element(list, i), MENU_CONTENT), 0, 0, "tab.content");
                if (g_err)
                    rs_log("OrbiSkate: tree stopped: %s", g_err);
                g_err = NULL;
            }
        }
    }
    if (cfg_enabled("own_pages") && !g_err && !g_bg_bp) {
        uint64_t t0 = sceKernelGetProcessTime();
        g_bg_nodes = 0;
        g_bg_quiet = 1;
        for_roots(BG_ROOT, find_backdrop_root);
        g_bg_quiet = 0;
        rs_log("OrbiSkate: pause tabs: backdrop source %s (%u nodes in %lu ms)", g_bg_bp ? "found" : "not found yet", g_bg_nodes,
               (unsigned long)((sceKernelGetProcessTime() - t0) / 1000));
        g_err = NULL;
    }
    if (cfg_enabled("own_pages") && !g_err) {
        Value social_item = element(list, (uint32_t)(social < store ? social : social - 1));
        for (uint32_t slot = 0; slot < MENU_OWN_TABS && !g_err; slot++)
            own_page(tab[slot], social_item, title[slot]);
    }
    if (!g_err)
        rs_log("OrbiSkate: [+%lu ms] pause tabs: Store (index %d) replaced by Multiplayer, Mod Options, Mod Manager, %u items",
               elapsed_ms(), store, n);
}

// The page each of our tabs opens in the overlay menu (ReSkate draws these pages with its overlay): the tab being selected
// opens it, Circle closes it back onto the pause menu. Edge triggered, so closing it does not open it again.

// The pause menu's selected tab: when it is one of ours, the overlay draws that page under the game's title.
// The pause menu's top bar shows two wallets through one presenter on the menu core; their icons live on the retired CDN, so they draw as
// empty boxes. ReSkate publishes an empty presenter instead (Extension/UI/NativeMenu/native_menu.cpp hide_top_bar_currency).
#define MENU_TOP_BAR_CURRENCY 0x75320e5fu
static void hide_top_bar_currency(Value core) {
    Value wallet = field(core, MENU_TOP_BAR_CURRENCY);
    uint64_t at = g_err ? 0 : address(wallet);
    if (at && size_of(wallet.type) == sizeof(Widget) && (rd64(at) | rd64(at + 8) | rd64(at + 16))) {
        Widget none = {0, {0, 0}};
        set(wallet, &none, sizeof(none));
    }
    g_err = NULL; // best effort: a missing field must not stop the tab watch
}

static int g_last_slot = -1; // our tab last shown by the pause menu (watch_tabs), -1: none
static volatile int g_pause_core_seen; // read by the overlay thread to gate the HUD/nametags/chat over the pause menu
// Every menu core of the registry comes here, and other menus share the schema: the replay editor's lost its Keyframe and
// Effects settings while its field 0x75320e5f was cleared (console 2026-10-31). Only the pause menu, the one holding our tabs,
// is touched.
static void watch_tabs(Value core) {
    if (size_of(core.type) != MENU_CORE_SIZE)
        return;
    Value list = PATH(core, MENU_CONTENT, MENU_ITEMS);
    uint32_t count = array_count(list), selected = rd32(address(PATH(core, MENU_CONTENT, MENU_TARGET_INDEX)));
    uint64_t data = g_err ? 0 : rd64(address(list));
    if (!data || count > MENU_MAX_TABS)
        return;
    int ours = 0;
    for (uint32_t i = 0; i < count && !ours; i++)
        ours = tab_key(data, i) == MENU_KEY_TABS;
    if (!ours)
        return;
    g_pause_core_seen = 1;
    hide_top_bar_currency(core);
    if (selected >= count)
        return;
    uint32_t key = tab_key(data, selected);
    int slot = -1;
    for (uint32_t i = 0; i < MENU_OWN_TABS; i++)
        if (key == MENU_KEY_TABS + i * 0x100)
            slot = (int)i;
    g_last_slot = slot;
    // The game's side menu (Options) and the profile (L1), with what opens from them, go over the page without closing the pause
    // menu: the page's focused index is -1 for that long, 0 or more while the page has the player (ReSkate native_menu.cpp,
    // tab navigation -> screen record -> index). The overlay must not draw over them (PS4 Pro 4K report, 2026-10-31).
    if (slot >= 0) {
        static int s_said = -1, s_covered;
        uint64_t at = address(PATH(element(list, selected), MENU_CONTENT));
        uint64_t handle = at && !g_err ? rd64(at + 16) : 0, t = handle ? type_of(handle) : 0;
        int known = 0, covered = 0;
        if (t) {
            Value page = {handle, t};
            Value focus = PATH(page, 0xfafda1a6u, 0x20a39d92u, 0x6b01fd01u);
            uint64_t fa = address(focus);
            if (!g_err && fa && size_of(focus.type) == 4)
                known = 1, covered = (int32_t)rd32(fa) < 0;
        }
        g_err = NULL;
        if (s_said != known) {
            s_said = known;
            rs_log("OrbiSkate: pause tabs: page focus %s", known ? "read: hidden under the side menu and the profile"
                                                                 : "NOT readable: the page follows the buttons (Options) as before");
        }
        overlay_page_focus_known(known);
        if (known && covered != s_covered) {
            s_covered = covered;
            rs_log("OrbiSkate: [+%lu ms] pause tabs: page %s", elapsed_ms(), covered ? "covered by another menu" : "has the focus again");
        }
        overlay_page_covered(covered);
    } else
        overlay_page_covered(0);
    overlay_page_set(slot);
}

// ---- Backdrop probe (backdrop_probe): ReSkate puts a native Background_Widget (BackgroundStyle.Black.Opaque, 0.75) behind its pages
// (native_menu.cpp). Is one resident in 1.29, to clone as native_body clones Social's Label_Widget? Once, with one of our tabs shown:
// every registry root is walked, Presenters whose blueprint names a Background and assets named BackgroundStyle are logged.
static uint64_t g_bg_seen[24];

static int bg_seen(uint64_t p) {
    for (unsigned i = 0; i < g_bg_styles + g_bg_found && i < 24; i++)
        if (g_bg_seen[i] == p)
            return 1;
    if (g_bg_styles + g_bg_found < 24)
        g_bg_seen[g_bg_styles + g_bg_found] = p;
    return 0;
}

// Every field of `v`: hash, kind, size and first bytes; an asset's name; a Ref (16 bytes {record, handle}) followed `depth` more levels.
static void log_fields(Value v, unsigned depth, const char *pad) {
    uint64_t meta = rd64(v.type), fields = rd64(meta + 0x60);
    unsigned count = rd16(meta + 0x2a);
    for (unsigned i = 0; i < count && i < 32 && !g_err; i++) {
        uint64_t entry = fields + i * 24ull, child = rd64(entry + 16);
        Value f = field(v, rd32(entry));
        uint64_t at = address(f);
        unsigned k = kind(child), sz = size_of(child);
        char extra[120] = "";
        if (k == 3 && at && rd64(at))
            read_cstr(rd64(rd64(at) + 0x18), extra, sizeof(extra));
        rs_log("OrbiSkate: backdrop probe: %sf%08x kind %u size %u type %08x at 0x%llx: %016llx %016llx %s", pad, rd32(entry), k, sz,
               rd32(rd64(child)), (unsigned long long)at, (unsigned long long)rd64(at), (unsigned long long)(sz > 8 ? rd64(at + 8) : 0), extra);
        if (k == 2 && sz == 16 && depth && at) { // a Ref
            uint64_t h = rd64(at + 8), t = h ? type_of(h) : 0;
            if (t) {
                Value r = {h, t};
                rs_log("OrbiSkate: backdrop probe: %s  -> model type %08x size %u", pad, rd32(rd64(t)), size_of(t));
                log_fields(r, depth - 1, "      ");
            }
        } else if (k == 2 && depth && at)
            log_fields(f, depth - 1, "      ");
        g_err = NULL;
    }
}

static void find_backdrops(Value v, unsigned rec, uint32_t root) {
    if (g_err || rec > 16 || ++g_bg_nodes > 400000 || g_bg_found >= 8 || (g_bg_quiet && g_bg_bp))
        return;
    unsigned k = kind(v.type);
    uint64_t at = address(v), meta = rd64(v.type);
    if (k == 3 && at && rd64(at)) {
        char name[110];
        read_cstr(rd64(rd64(at) + 0x18), name, sizeof(name));
        if (strstr(name, "BackgroundStyle") && !bg_seen(rd64(at)) && g_bg_styles < 12) {
            g_bg_styles++;
            rs_log("OrbiSkate: backdrop probe: style asset 0x%llx '%s' (root %08x)", (unsigned long long)rd64(at), name, root);
        }
    } else if (k == 2 && rd32(meta) == 0x395d20a4u) { // a Presenter {blueprint, Ref{record, handle}}
        char name[110] = "";
        uint64_t bp = at ? rd64(at) : 0;
        if (bp)
            read_cstr(rd64(bp + 0x18), name, sizeof(name));
        uint64_t handle = at ? rd64(at + 16) : 0, t = handle ? type_of(handle) : 0;
        if (!g_bg_bp && !strcmp(name, "UI/Foundations/Layers/Backgrounds/Background_Widget") && t &&
            t == schema_type(BG_DATA_SCHEMA, BG_DATA_SIZE)) { // the source of our pages' backdrop: its blueprint and style
            Value d = {handle, t};
            Value style_ref = field(d, 0xccf9c3c6u);
            uint64_t ra = address(style_ref), sh = ra && size_of(style_ref.type) == 16 ? rd64(ra + 8) : 0, st = sh ? type_of(sh) : 0;
            uint64_t sa = st && st == schema_type(BG_STYLE_SCHEMA, BG_STYLE_SIZE) ? g_value(g_mgr, sh, 0, 1) : 0;
            if (sa) {
                memcpy(g_bg_style, (const void *)sa, BG_STYLE_SIZE);
                g_bg_bp = bp;
            }
            g_err = NULL;
        }
        if (!g_bg_quiet && strstr(name, "Background") && !bg_seen(bp)) {
            g_bg_found++;
            rs_log("OrbiSkate: backdrop probe: presenter blueprint 0x%llx '%s' data type %08x size %u (root %08x)", (unsigned long long)bp, name,
                   t ? rd32(rd64(t)) : 0, t ? size_of(t) : 0, root);
            if (t) {
                Value d = {handle, t};
                uint64_t a = address(d);
                rs_log("OrbiSkate: backdrop probe: data at 0x%llx: %016llx %016llx %016llx %016llx", (unsigned long long)a, (unsigned long long)rd64(a),
                       (unsigned long long)rd64(a + 8), (unsigned long long)rd64(a + 16), (unsigned long long)rd64(a + 24));
                log_fields(d, 2, "  ");
            }
        }
        if (t) {
            Value d = {handle, t};
            find_backdrops(d, rec + 1, root);
        }
    } else if (k == 2) {
        uint64_t fields = rd64(meta + 0x60);
        unsigned count = rd16(meta + 0x2a);
        for (unsigned i = 0; i < count && i < 128 && !g_err; i++) {
            uint64_t entry = fields + i * 24ull, child = rd64(entry + 16);
            if (kind(child) == 2 && size_of(child) == 16) // a Ref: not walked
                continue;
            find_backdrops(field(v, rd32(entry)), rec + 1, root);
        }
    } else if (k == 4) {
        uint32_t n = array_count(v);
        for (uint32_t i = 0; i < n && i < 64 && !g_err; i++)
            find_backdrops(element(v, i), rec + 1, root);
    }
}

static void probe_backdrop_root(Value root) {
    find_backdrops(root, 0, rd32(rd64(root.type)));
    g_err = NULL; // an unreadable root ends its own walk, not the scan
}

void hook_hub(void) {
    if (!cfg_enabled("local_hub")) {
        rs_log("OrbiSkate: local_hub disabled (local_hub=0)");
        return;
    }
    g_record = (model_record_fn)checked_function("model_record");
    g_create = (model_create_fn)checked_site(&ADDR_CHALLENGE_SITES[0], "model_create");
    g_value = (model_value_fn)checked_function("model_value");
    g_field = (model_field_fn)checked_function("model_field");
    g_publish = (model_publish_fn)checked_site(&ADDR_CHALLENGE_SITES[1], "model_publish_value");
    if (!g_record || !g_create || !g_value || !g_field || !g_publish)
        g_record = NULL;
}

// Every client tick (not with the 0.5 s maintenance): the page must show as soon as the tab is selected.
void update_hub_page(void) {
    if (!g_record || !cfg_enabled("hide_shop_tab") || !cfg_enabled("hub_pages"))
        return;
    uint64_t ui = stall_u64(g_base + ADDR_UI_MANAGER);
    g_mgr = ui && ui != ~0ull ? stall_u64(ui + ADDR_UI_MODEL) : 0;
    if (!g_mgr || g_mgr == ~0ull)
        return;
    g_err = NULL;
    g_pause_core_seen = 0;
    for_roots(MENU_CORE, watch_tabs);
    if (!g_pause_core_seen && g_last_slot >= 0) { // the pause menu is gone: so is our page
        overlay_page_set(-1);
        overlay_page_covered(0);
        g_last_slot = -1;
    }
}

// The game's pause menu is up this tick (the MENU_CORE root holding our tabs is present). The overlay thread gates the HUD,
// nametags and chat on it so they do not draw over the pause menu (ReSkate native_menu.cpp native_pause_menu_open).
// ponytail: reuses hub's per-tick scan, so it only tracks while local_hub && hub_pages && hide_shop_tab (all default ON).
int rs_hub_pause_menu_open(void) { return g_pause_core_seen; }

// Client tick (maintenance). ponytail: no model write lock (ReSkate holds it), as neighborhoods.c; a full registry scan
// each time, about every 0.5 s: a hub rebuilt by the game shows its tiles until the next scan.
void update_hub(void) {
    static const char *s_last_err;
    if (!g_record)
        return;
    uint64_t ui = stall_u64(g_base + ADDR_UI_MANAGER);
    g_mgr = ui && ui != ~0ull ? stall_u64(ui + ADDR_UI_MODEL) : 0;
    if (!g_mgr || g_mgr == ~0ull)
        return;
    g_err = NULL;
    if (cfg_enabled("pause_tabs_probe") && !g_tabs_logged)
        for_roots(MENU_CORE, log_pause_tabs);
    if (cfg_enabled("hide_shop_tab"))
        for_roots(MENU_CORE, replace_store);
    static int s_backdrop_done;
    if (cfg_enabled("backdrop_probe") && !s_backdrop_done && g_last_slot >= 0) {
        s_backdrop_done = 1;
        uint64_t t0 = sceKernelGetProcessTime();
        for_roots(0, probe_backdrop_root);
        rs_log("OrbiSkate: backdrop probe: %u presenters, %u style assets, %u nodes walked in %lu ms", g_bg_found, g_bg_styles, g_bg_nodes,
               (unsigned long)((sceKernelGetProcessTime() - t0) / 1000));
        g_err = NULL;
    }
#if defined(ADDR_TEXTURE_REGISTRY)
    if (cfg_enabled("texture_probe") && !g_textures_logged)
        probe_textures();
#endif
    g_list_type = schema_type(TILE_LIST_SCHEMA, TILE_LIST_SIZE);
    if (!g_list_type)
        return; // the Hub has not loaded yet
    for_roots(TILE_LIST_SCHEMA, remove_tiles);
    for_roots(PARTITION_SCHEMA, move_column);
    for_roots(PARTITION_SCHEMA, align_column);
    if (g_err != s_last_err) {
        s_last_err = g_err;
        if (g_err)
            rs_log("OrbiSkate: [+%lu ms] hub tiles: %s", elapsed_ms(), g_err);
    }
}
#else
void hook_hub(void) { rs_log("OrbiSkate: local_hub: no address for this game version"); }
void update_hub(void) {}
void update_hub_page(void) {}
int rs_hub_pause_menu_open(void) { return 0; }
#endif
