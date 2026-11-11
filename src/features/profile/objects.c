// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// local_objects=1: ReSkate Extension/Objects/local_object_runtime.cpp. The Object Browser subscribes to the build-kit
// categories ("qdbuildkit") of a category service that does not exist offline, and its graph only opens while Flow's
// getIsOnlineEnabled is true. The subscription is answered from the client tick with the owned objects laid out as
// ReSkate's objects::browser_layout (one tile per object group), through the game's own result parser; the two Flow
// getIsOnlineEnabled records answer true to the Object Browser graph alone. notes/re/objects_categories.md

#if defined(ADDR_OBJECT_RESULT_VTABLE)
#define RS_MAX_OBJECTS 4096
#define RS_MAX_CATEGORIES 64
#define RS_CATEGORY_SIZE 0xb0
#define RS_TILE_SIZE 0x70
#define RS_PENDING 4
#define RS_BROWSER_GRAPH 0x7f3a3f0bu

static Detour g_subscribe_detour;
static volatile int g_subscribe_installed;
static struct {
    uint64_t object[2];
} g_pending[RS_PENDING];
static volatile int g_pending_count, g_pending_lock;

typedef uint64_t *(*subscribe_fn)(uint64_t *, const uint64_t *, const char *const *);

static uint64_t *object_subscribe_hook(uint64_t *dest, const uint64_t *delegate, const char *const *group) {
    const char *id = group ? *group : NULL;
    uint64_t object = delegate ? *delegate & ~1ull : 0;
    if (!id || !readable((uint64_t)id, 11, NULL, NULL) || strcmp(id, "qdbuildkit") != 0)
        return ((subscribe_fn)g_subscribe_detour.StubPtr)(dest, delegate, group);
    int queued = 0;
    if (object && readable(object, 16, NULL, NULL)) {
        while (__sync_lock_test_and_set(&g_pending_lock, 1))
            ;
        if (g_pending_count < RS_PENDING) {
            memcpy(g_pending[g_pending_count++].object, (const void *)object, 16);
            queued = 1;
        }
        __sync_lock_release(&g_pending_lock);
    }
    rs_log("OrbiSkate: [+%lu ms] objects: category subscription %s", elapsed_ms(), queued ? "queued" : "dropped");
    *dest = 0; // the game's own result without a category service
    return dest;
}

// ---- Browser layout (ReSkate objects::browser_layout) ----
typedef struct {
    const char *id, *title, *icon_key;
    uint32_t priority;
} Tile;
typedef struct {
    const char *id, *title;
    uint32_t priority;
    int rank, first, count; // tiles [first, first + count) of g_tiles
} Category;
static Tile g_tiles[RS_MAX_OBJECTS];
static Category g_categories[RS_MAX_CATEGORIES];

static const SaveDbObjectCategory *find_category(const char *id, const SaveDbObjectGroup **group, const char *group_id) {
    const SaveDbObjectCategory *cats;
    int n = save_db_object_categories(&cats);
    for (int i = 0; i < n; i++) {
        if (strcmp(cats[i].id, id) != 0)
            continue;
        for (int g = 0; g < cats[i].group_count; g++)
            if (strcmp(cats[i].groups[g].id, group_id) == 0) {
                *group = &cats[i].groups[g];
                return &cats[i];
            }
    }
    return NULL;
}

static int category_less(const Category *a, const Category *b) {
    if (a->rank != b->rank)
        return a->rank < b->rank;
    if (a->priority != b->priority)
        return a->priority < b->priority;
    return strcmp(a->title, b->title) < 0;
}
static int tile_less(const Tile *a, const Tile *b) {
    return a->priority != b->priority ? a->priority < b->priority : strcmp(a->title, b->title) < 0;
}

// Returns the number of categories; tiles of a category are contiguous after the final sort.
static int browser_layout(char titles[][96]) {
    static const char *keys[RS_MAX_OBJECTS], *families[RS_MAX_OBJECTS];
    static const SaveDbCosmetic *entries[RS_MAX_OBJECTS];
    static Tile tiles[RS_MAX_OBJECTS];
    static int tile_category[RS_MAX_OBJECTS];
    int objects = cosmetics_owned_objects(keys, families, entries, RS_MAX_OBJECTS), nc = 0, nt = 0;
    for (int i = 0; i < objects; i++) {
        const SaveDbObjectGroup *group = NULL;
        const SaveDbObjectCategory *placed = entries[i] && entries[i]->group && entries[i]->browser_category
                                                 ? find_category(entries[i]->browser_category, &group, entries[i]->group)
                                                 : NULL;
        Category c = {families[i], families[i], 0, 2, 0, 0};
        Tile t = {keys[i], NULL, keys[i], 0};
        if (placed) {
            c = (Category){placed->id, placed->title ? placed->title : placed->id, placed->priority,
                           placed->quick_drop ? 0 : 1, 0, 0};
            t = (Tile){group->id, group->title ? group->title : group->id, keys[i], group->priority};
        } else if (entries[i] && entries[i]->title) {
            t.title = entries[i]->title;
        } else { // ReSkate object_title: the key without own_, '_' as spaces
            const char *from = !strncmp(keys[i], "own_", 4) || !strncmp(keys[i], "Own_", 4) ? keys[i] + 4 : keys[i];
            size_t k = 0;
            for (; from[k] && k + 1 < 96; k++)
                titles[i][k] = from[k] == '_' ? ' ' : from[k];
            titles[i][k] = 0;
            t.title = titles[i];
        }
        int ci = 0;
        while (ci < nc && strcmp(g_categories[ci].id, c.id) != 0)
            ci++;
        if (ci == nc) {
            if (nc == RS_MAX_CATEGORIES)
                continue;
            g_categories[nc++] = c;
        }
        int ti = 0;
        while (ti < nt && (tile_category[ti] != ci || strcmp(tiles[ti].id, t.id) != 0))
            ti++;
        if (ti == nt) { // first object of a tile gives its thumbnail
            tile_category[nt] = ci;
            tiles[nt++] = t;
        }
    }
    // ReSkate iterates a std::map by category id, then stable-sorts: insertion sorts keep that order.
    int order[RS_MAX_CATEGORIES];
    for (int i = 0; i < nc; i++) {
        int j = i;
        while (j > 0 && strcmp(g_categories[order[j - 1]].id, g_categories[i].id) > 0) {
            order[j] = order[j - 1];
            j--;
        }
        order[j] = i;
    }
    for (int i = 1; i < nc; i++)
        for (int j = i; j > 0 && category_less(&g_categories[order[j]], &g_categories[order[j - 1]]); j--) {
            int x = order[j];
            order[j] = order[j - 1];
            order[j - 1] = x;
        }
    static Category sorted[RS_MAX_CATEGORIES];
    int at = 0;
    for (int k = 0; k < nc; k++) {
        sorted[k] = g_categories[order[k]];
        sorted[k].first = at;
        for (int t = 0; t < nt; t++)
            if (tile_category[t] == order[k]) {
                int j = at++;
                g_tiles[j] = tiles[t];
                while (j > sorted[k].first && tile_less(&g_tiles[j], &g_tiles[j - 1])) {
                    Tile x = g_tiles[j];
                    g_tiles[j] = g_tiles[j - 1];
                    g_tiles[--j] = x;
                }
            }
        sorted[k].count = at - sorted[k].first;
    }
    memcpy(g_categories, sorted, sizeof(Category) * (size_t)nc);
    return nc;
}

// ---- Service DTOs read by the native parser (rs_object_parse 0x2499480): category 0xb0, subcategory 0x70,
// strings {data, u32 size, u32 capacity | 1 << 31, allocator} (heap form), an empty one as an empty short string.
// The game has no localised title for the bk* asset categories: show a readable one instead of the raw id.
static const char *pretty_title(const char *id, const char *fallback) {
    static const char *const k[][2] = {
        {"bkinteractive", "Interactive"}, {"bkledges", "Ledges"},       {"bkpads", "Pads"},
        {"bkprops", "Props"},             {"bkpropsfurniture", "Furniture"}, {"bkpropshome", "Home"},
        {"bkpropsindustrial", "Industrial"}, {"bkrails", "Rails"},       {"bkramps", "Ramps"},
        {"bkstairs", "Stairs"},           {"bkvert", "Vert"},
    };
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++)
        if (!strcmp(id, k[i][0]))
            return k[i][1];
    return fallback;
}

static void set_string(uint8_t *p, const char *s) {
    size_t n = s ? strlen(s) : 0;
    memset(p, 0, 0x18);
    if (!n) {
        p[15] = 0x0f;
        return;
    }
    *(const char **)p = s;
    *(uint32_t *)(p + 8) = (uint32_t)n;
    *(uint32_t *)(p + 12) = (uint32_t)n | 0x80000000u;
}

static uint32_t djb2(const char *s) {
    uint32_t h = 5381;
    while (*s)
        h = h * 33 ^ (uint8_t)*s++;
    return h;
}

typedef uint64_t (*ui_alloc_fn)(uint64_t, uint64_t, uint64_t, uint32_t);
typedef void (*parse_fn)(uint8_t *, uint8_t *, uint64_t *, const uint64_t *, const uint64_t *);
typedef void (*release_fn)(uint64_t *);
typedef void (*fast_fn)(void *);
typedef void (*slow_fn)(void *, void *, void *);

static int deliver_one(const uint64_t delegate[2]) {
    static char titles[RS_MAX_OBJECTS][96];
    uint64_t desc = delegate[0], allocator = stall_u64(g_base + ADDR_UI_ALLOCATOR);
    if (!desc || !readable(desc, 0x70, NULL, NULL) || !allocator || allocator == ~0ull)
        return 0;
    int nc = browser_layout(titles);
    uint8_t *cats = calloc((size_t)nc + 1, RS_CATEGORY_SIZE);
    uint8_t *subs = calloc((size_t)(nc ? g_categories[nc - 1].first + g_categories[nc - 1].count : 0) + 1, RS_TILE_SIZE);
    char (*icons)[112] = calloc((size_t)(nc ? g_categories[nc - 1].first + g_categories[nc - 1].count : 0) + 1, 112);
    char (*cat_icons)[112] = calloc((size_t)nc + 1, 112); // borrowed by the DTOs until the parse has copied them
    if (!cats || !subs || !icons || !cat_icons) {
        free(cats);
        free(subs);
        free(icons);
        free(cat_icons);
        return 0;
    }
    for (int c = 0; c < nc; c++) {
        uint8_t *p = cats + (size_t)c * RS_CATEGORY_SIZE;
        set_string(p, g_categories[c].id);
        *(uint32_t *)(p + 0x18) = djb2(g_categories[c].id);
        set_string(p + 0x20, pretty_title(g_categories[c].id, g_categories[c].title));
        set_string(p + 0x38, NULL);
        // The cache's icons are cdn:/ links (text offline): the tab shows its first tile's thumbnail instead (ReSkate does the same),
        // else every tab draws the game's empty-icon placeholder.
        if (g_categories[c].count > 0) {
            // These two categories' first tile has no thumbnail in the game data (black tile with its name, tab shows the missing-icon
            // cross on console 2026-11-11): borrow one that has.
            const char *key = g_tiles[g_categories[c].first].icon_key;
            if (!strcmp(g_categories[c].id, "bkinteractive"))
                key = "own_bkinteractive_generic_fasttravelflag_00001";
            else if (!strcmp(g_categories[c].id, "bkprops"))
                key = "own_bkpropsfurniture_generic_benchpark01_long_00002";
            snprintf(cat_icons[c], sizeof(cat_icons[c]), "baseitem:%s", key);
            set_string(p + 0x50, cat_icons[c]);
            rs_log("OrbiSkate: objects: tab %d '%s' (%s) icon %s, %d tile(s)", c, g_categories[c].title, g_categories[c].id, cat_icons[c],
                   g_categories[c].count);
        } else
            set_string(p + 0x50, NULL);
        for (int t = 0; t < g_categories[c].count; t++) {
            int i = g_categories[c].first + t;
            uint8_t *s = subs + (size_t)i * RS_TILE_SIZE;
            snprintf(icons[i], sizeof(icons[i]), "baseitem:%s", g_tiles[i].icon_key); // the object's own thumbnail
            set_string(s, g_tiles[i].id);
            *(uint32_t *)(s + 0x18) = djb2(g_tiles[i].id); // matches the OwnableData presentation category (field 5)
            set_string(s + 0x20, g_tiles[i].title);
            set_string(s + 0x38, NULL);
            set_string(s + 0x50, icons[i]);
            *(uint32_t *)(s + 0x68) = (uint32_t)t;
        }
        uint64_t begin = (uint64_t)(subs + (size_t)g_categories[c].first * RS_TILE_SIZE);
        *(uint64_t *)(p + 0x88) = begin;
        *(uint64_t *)(p + 0x90) = *(uint64_t *)(p + 0x98) = begin + (uint64_t)g_categories[c].count * RS_TILE_SIZE;
        *(uint32_t *)(p + 0xa8) = (uint32_t)c;
    }
    // The result the game's response lambda (0x2499240) builds: a reflected Build Kit category result.
    uint64_t result = ((ui_alloc_fn)checked_function("ui_alloc"))(allocator, 32, 8, stall_u32(g_base + ADDR_UI_ALLOC_FLAGS));
    if (!result) {
        free(cats);
        free(subs);
        free(icons);
        free(cat_icons);
        return 0;
    }
    *(uint64_t *)result = g_base + ADDR_OBJECT_RESULT_VTABLE;
    *(uint64_t *)(result + 8) = g_base + ADDR_OBJECT_RESULT_TYPE;
    *(uint64_t *)(result + 16) = 0x0bbf000000000000ull;
    *(uint64_t *)(result + 24) = g_base + ADDR_EMPTY_ARRAY;
    __sync_add_and_fetch((volatile int32_t *)(result + 16), 1); // our reference
    // Both filters are the lambda's always-true one: a std::function {function, 0, manager, invoker}.
    const uint64_t accept[4] = {g_base + ADDR_OBJECT_ACCEPT, 0, g_base + ADDR_OBJECT_ACCEPT_MANAGER,
                                g_base + ADDR_OBJECT_ACCEPT_INVOKER};
    release_fn release = (release_fn)checked_function("object_release");
    uint64_t ref = result;
    __sync_add_and_fetch((volatile int32_t *)(result + 16), 1);
    ((parse_fn)checked_function("object_parse"))(cats, cats + (size_t)nc * RS_CATEGORY_SIZE, &ref, accept, accept);
    release(&ref);
    free(cats);
    free(subs);
    free(icons);
    free(cat_icons);
    uint64_t value = result;
    __sync_add_and_fetch((volatile int32_t *)(result + 16), 1);
    uint64_t fast = *(const uint64_t *)(desc + 0x40);
    if (fast && !*(const uint8_t *)(desc + 0x68)) {
        ((fast_fn)fast)(&value);
    } else {
        uint64_t data = *(const uint64_t *)(desc + 0x38), zero = 0;
        void *data_ref = &data, *value_ref = &value;
        ((slow_fn) * (const uint64_t *)(desc + 0x30))(&data_ref, &zero, &value_ref);
    }
    release(&value);
    release(&result);
    rs_log("OrbiSkate: [+%lu ms] objects: category subscription answered, %d categor%s, %d tile(s)", elapsed_ms(), nc,
           nc == 1 ? "y" : "ies", nc ? g_categories[nc - 1].first + g_categories[nc - 1].count : 0);
    return 1;
}

// Client tick, once the cosmetics inventory is published (ReSkate update_object_categories).
void deliver_object_categories(void) {
    static const char *keys[1], *families[1];
    static const SaveDbCosmetic *entries[1];
    if (!g_pending_count || !cosmetics_owned_objects(keys, families, entries, 1))
        return;
    while (__sync_lock_test_and_set(&g_pending_lock, 1))
        ;
    int n = g_pending_count;
    uint64_t objects[RS_PENDING][2];
    memcpy(objects, g_pending, sizeof(objects));
    g_pending_count = 0;
    __sync_lock_release(&g_pending_lock);
    for (int i = 0; i < n; i++)
        if (!deliver_one(objects[i]))
            rs_log("OrbiSkate: objects: category subscription not answered (delegate or allocator unavailable)");
}

// ---- Flow getIsOnlineEnabled for the Object Browser graph (ReSkate local_object_browser_ready) ----
static int in_browser_graph(void) {
    static const uint32_t layout[10] = {80, 360, 127, 304, 5, 0, 1, 327704, 1441814, 16910336};
    volatile uint64_t *slot = expression_slot();
    uint64_t vm = slot ? *slot : 0, resource = vm ? stall_u64(vm + ADDR_VM_RESOURCE) : 0;
    if (!resource || stall_u32(resource + ADDR_EXPRESSION_KEY) != RS_BROWSER_GRAPH ||
        stall_u64(stall_u64(vm + ADDR_VM_INSTANCE)) != resource ||
        !readable(resource + ADDR_EXPRESSION_LAYOUT, 40, NULL, NULL) ||
        memcmp((const void *)(resource + ADDR_EXPRESSION_LAYOUT), layout, 40) != 0)
        return 0;
    static volatile int logged;
    if (!__sync_lock_test_and_set(&logged, 1))
        rs_log("OrbiSkate: [+%lu ms] objects: online answered for the Object Browser graph", elapsed_ms());
    return 1;
}
static void flow_online(uint8_t *out) { *out = (uint8_t)in_browser_graph(); }
static void flow_online_args(uint64_t context, uint8_t **args) { **args = (uint8_t)in_browser_graph(); }

void hook_objects(void) {
    // push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0xe8  (20 bytes, no RIP use)
    static const uint8_t subscribe[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xe8, 0x00, 0x00, 0x00};
    if (!cfg_enabled("local_objects") || !cfg_enabled("local_cosmetics")) {
        rs_log("OrbiSkate: local_objects disabled (local_objects=0 or local_cosmetics=0)");
        return;
    }
    if (!checked_function("object_parse") || !checked_function("object_release") || !checked_function("ui_alloc"))
        return;
    install_logging_hook("local_objects", "object_subscribe", &g_subscribe_detour, (void *)object_subscribe_hook,
                         subscribe, sizeof(subscribe), &g_subscribe_installed);
    if (!g_subscribe_installed || !g_expr_hook_installed || !g_expr_profiled_hook_installed) {
        rs_log("OrbiSkate: local_objects: Flow records left alone (subscription or expression hooks not installed)");
        return;
    }
    // The two getIsOnlineEnabled reflection records: adapter_args at +0x50, adapter at +0x68 (data, checked first).
    static const uint64_t records[2][3] = {{ADDR_FLOW_ONLINE_RECORD_A, ADDR_FLOW_ONLINE_ARGS_A, ADDR_FLOW_ONLINE_A},
                                           {ADDR_FLOW_ONLINE_RECORD_B, ADDR_FLOW_ONLINE_ARGS_B, ADDR_FLOW_ONLINE_B}};
    for (int i = 0; i < 2; i++) {
        uint64_t at = g_base + records[i][0];
        if (!readable(at, 0x70, NULL, NULL) || stall_u64(at + 0x50) != g_base + records[i][1] ||
            stall_u64(at + 0x68) != g_base + records[i][2]) {
            rs_log("OrbiSkate: local_objects: Flow record %d not as expected, nothing replaced", i);
            return;
        }
    }
    g_track_expressions = 1;
    __sync_synchronize();
    for (int i = 0; i < 2; i++) {
        uint64_t at = g_base + records[i][0];
        *(volatile uint64_t *)(at + 0x50) = (uint64_t)flow_online_args;
        *(volatile uint64_t *)(at + 0x68) = (uint64_t)flow_online;
    }
    rs_log("OrbiSkate: local_objects: 2 Flow getIsOnlineEnabled records answer the Object Browser graph");
}
#else
void hook_objects(void) { rs_log("OrbiSkate: local_objects: no address for this game version"); }
void deliver_object_categories(void) {}
#endif
