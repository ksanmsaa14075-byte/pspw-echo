// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// local_cosmetics=1: ReSkate Extension/Customization/local_cosmetic_catalog.cpp (refresh_cosmetic_catalog,
// publish_cosmetic_catalog, publish_cosmetic_inventory). Offline the OwnableData (UI ownable) manager is never created,
// so CAS and the Object Browser have no catalog and no owned item. From the client tick: read the installed cosmetic
// assets, create the manager without a service, hand it one OwnableData message per item through the game's own
// catalog completion, then give the inventory manager the owned ids through its default-owned consumer. Ownership:
// every installed item the content catalog (cosmetics.json) does not reserve, while ReSkate.UnlockCosmetics /
// ReSkate.UnlockObjects are on. notes/re/customization_cosmetic_catalog.md

#if defined(ADDR_COSMETICS_MANAGER)
#define RS_MAX_ITEMS 8192
#define RS_KEY_MAX 96
#define RS_BLOCK_SIZE 0x1e8

typedef struct {
    uint32_t hash, category_hash;
    int32_t sort;
    uint8_t build_kit;
    char key[RS_KEY_MAX], category[48];
} Item;

typedef struct {
    uint64_t body, control;
} Shared;

typedef struct Node {
    uint32_t hash, padding;
    Shared item;
    struct Node *next;
} Node;

// Catalog map handed to the manager as a shared pointer {map, owner}: the owner is a control block (strong +8, weak
// +0xc) whose vtable the game calls with the last strong (+0x10, destroy) and weak (+0x18, free) reference.
typedef struct {
    const void *const *vtable;
    volatile int32_t strong, weak;
    struct {
        Node **buckets;
        uint32_t bucket_count, count;
    } map;
    Node *nodes;
    Node **bucket_array;
    Node sentinel;
} Owner;

static Item *g_items;
static int g_item_count;
static uint64_t g_item_manager, g_published_manager, g_published_inventory, g_inventory_model;
static uint32_t g_published_inventory_count;

static uint32_t djb2(const char *s) {
    uint32_t h = 5381;
    while (*s)
        h = h * 33 ^ (uint8_t)*s++;
    return h;
}

static void lower(char *dst, const char *src, size_t cap) {
    size_t i = 0;
    for (; src[i] && i + 1 < cap; i++)
        dst[i] = src[i] >= 'A' && src[i] <= 'Z' ? src[i] + 32 : src[i];
    dst[i] = 0;
}

// Printable text of at most `cap - 1` bytes (ReSkate cosmetic_text), 0 if unreadable or too long.
static int item_text(uint64_t p, char *out, size_t cap) {
    for (size_t i = 0; i < cap; i++) {
        if (!readable(p + i, 1, NULL, NULL))
            return 0;
        uint8_t c = *(const volatile uint8_t *)(p + i);
        out[i] = (char)c;
        if (!c)
            return 1;
        if (c < 32 || c == 127)
            return 0;
    }
    return 0;
}

// Native array: data pointer with the u32 count at -4 (bit 31 a flag).
static int native_array(uint64_t p, uint32_t limit, uint32_t *count) {
    if (!p || !readable(p - 4, 4, NULL, NULL))
        return 0;
    *count = stall_u32(p - 4) & 0x7fffffff;
    return *count <= limit && (!*count || readable(p, *count * 8, NULL, NULL));
}

static const SaveDbCosmetic *catalog_entry(const char *key) {
    const SaveDbCosmetic *list;
    int n = save_db_cosmetics(&list), lo = 0, hi = n - 1;
    char folded[RS_KEY_MAX];
    lower(folded, key, sizeof(folded));
    while (lo <= hi) {
        int mid = (lo + hi) / 2, c = strcmp(list[mid].key, folded);
        if (!c)
            return &list[mid];
        if (c < 0)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

// ReSkate refresh_cosmetic_catalog: every installed item of the cosmetics manager's first map, validated (the node
// hash, the asset hash and djb2 of the key agree; each category's hash is djb2 of its name).
static int refresh_items(void) {
    uint64_t manager = stall_u64(g_base + ADDR_COSMETICS_MANAGER);
    if (!manager || manager == ~0ull || !readable(manager, 0xb0, NULL, NULL) ||
        stall_u64(manager) != g_base + ADDR_COSMETICS_MANAGER_VTABLE || stall_u8(manager + 0xa8) != 1)
        return 0;
    uint64_t buckets = stall_u64(manager + 0x30);
    uint32_t bucket_count = stall_u32(manager + 0x38), count = stall_u32(manager + 0x3c);
    if (!count || count > RS_MAX_ITEMS || !bucket_count || bucket_count > 2 * RS_MAX_ITEMS ||
        !readable(buckets, bucket_count * 8ull, NULL, NULL))
        return 0;
    if (manager == g_item_manager && count == (uint32_t)g_item_count)
        return 1;
    Item *items = calloc(count, sizeof(Item));
    int n = 0;
    for (uint32_t b = 0; items && b < bucket_count; b++) {
        for (uint64_t node = stall_u64(buckets + b * 8ull); node; node = stall_u64(node + 0x10)) {
            if (n == (int)count || !readable(node, 0x18, NULL, NULL))
                goto fail;
            Item *it = &items[n++];
            uint64_t asset = stall_u64(node + 8) & ~4ull, categories;
            uint32_t category_count;
            it->hash = stall_u32(node);
            if (!asset || !readable(asset, 0x50, NULL, NULL) || !item_text(stall_u64(asset + 0x38), it->key, RS_KEY_MAX) ||
                !it->key[0] || stall_u32(asset + 0x48) != it->hash || djb2(it->key) != it->hash ||
                !native_array(categories = stall_u64(asset + 0x20), 32, &category_count))
                goto fail;
            it->sort = (int32_t)stall_u32(asset + 0x4c);
            for (uint32_t c = 0; c < category_count; c++) {
                uint64_t category = stall_u64(categories + c * 8ull) & ~4ull;
                char name[48];
                if (!category || !readable(category, 0x3c, NULL, NULL) ||
                    !item_text(stall_u64(category + 0x28), name, sizeof(name)) || djb2(name) != stall_u32(category + 0x38))
                    goto fail;
                it->build_kit |= strcmp(name, "bkobjects") == 0;
                if (!c) {
                    strcpy(it->category, name);
                    it->category_hash = stall_u32(category + 0x38);
                }
            }
            if (it->build_kit) { // the key's family: Own_<family>_...
                const char *start = strchr(it->key, '_'), *end = start ? strchr(start + 1, '_') : NULL;
                if (end && end > start + 1 && (size_t)(end - start - 1) < sizeof(it->category)) {
                    memcpy(it->category, start + 1, (size_t)(end - start - 1));
                    it->category[end - start - 1] = 0;
                }
            }
            for (int i = 0; i < n - 1; i++)
                if (items[i].hash == it->hash)
                    goto fail; // ambiguous identity
        }
    }
    if (n != (int)count)
        goto fail;
    free(g_items);
    g_items = items;
    g_item_count = n;
    g_item_manager = manager;
    rs_log("OrbiSkate: [+%lu ms] cosmetics: %d installed item(s) read from manager 0x%lx", elapsed_ms(), n,
           (unsigned long)manager);
    return 1;
fail:
    free(items);
    static int logged;
    if (!logged++)
        rs_log("OrbiSkate: cosmetics: installed item layout not as expected (item %d of %u), feature off", n, count);
    return -1;
}

static int unlock_option(const char *key) {
    static SaveDbUserValue values[SAVE_DB_MAX_USER_VALUES];
    int n = save_db_user_values(values, SAVE_DB_MAX_USER_VALUES);
    for (int i = 0; i < n; i++)
        if (values[i].service == 0 && values[i].type == 4 && strcmp(values[i].key, key) == 0)
            return values[i].integer != 0;
    return 0;
}

static int owned(const Item *it, const SaveDbCosmetic *entry, int catalog, int cosmetics_on, int objects_on) {
    return catalog > 0 && (it->build_kit ? objects_on : cosmetics_on) && !(entry && entry->reserved);
}

const char *cosmetics_origin(const SaveDbCosmetic *entry) { return entry->reserved ? "store" : "game"; }

// ---- OwnableData wire (ReSkate cosmetic_ownable_message) ----
typedef struct {
    uint8_t *p;
    size_t len, cap;
    int ok;
} Buf;

static void put(Buf *b, const void *d, size_t n) {
    if (!b->ok || b->len + n > b->cap) {
        b->ok = 0;
        return;
    }
    memcpy(b->p + b->len, d, n);
    b->len += n;
}
static void varint(Buf *b, uint64_t v) {
    do {
        uint8_t c = (uint8_t)(v & 0x7f) | (v > 0x7f ? 0x80 : 0);
        put(b, &c, 1);
        v >>= 7;
    } while (v);
}
static void wire_number(Buf *b, unsigned field, uint64_t v) {
    varint(b, field << 3);
    varint(b, v);
}
static void wire_bytes(Buf *b, unsigned field, const void *d, size_t n) {
    varint(b, field << 3 | 2);
    varint(b, n);
    put(b, d, n);
}
static void wire_string(Buf *b, unsigned field, const char *s) { wire_bytes(b, field, s, strlen(s)); }

static size_t ownable_message(uint8_t *out, size_t cap, const Item *it, const SaveDbCosmetic *entry, int is_owned,
                              int catalog) {
    uint8_t pres_data[1024];
    Buf pres = {pres_data, 0, sizeof(pres_data), 1}, body = {out, 0, cap, 1};
    char title[RS_KEY_MAX];
    const char *from = (!strncmp(it->key, "Own_", 4) || !strncmp(it->key, "own_", 4)) ? it->key + 4 : it->key;
    size_t i = 0;
    for (; from[i] && i + 1 < sizeof(title); i++)
        title[i] = from[i] == '_' ? ' ' : from[i];
    title[i] = 0;
    wire_string(&pres, 2, entry && entry->title ? entry->title : title);
    if (entry && entry->description)
        wire_string(&pres, 3, entry->description);
    wire_string(&pres, 5, it->build_kit ? (entry && entry->group ? entry->group : it->key) : it->category);
    if (it->build_kit && entry && entry->object_type)
        wire_string(&pres, 6, entry->object_type);
    wire_number(&pres, 7, (uint64_t)(int64_t)it->sort);
    wire_number(&pres, 9, it->build_kit && entry && entry->browser_category ? djb2(entry->browser_category)
                                                                          : it->category_hash);
    wire_string(&pres, 10, it->key);
    wire_number(&pres, 11, it->hash);
    wire_string(&body, 1, it->key);
    wire_bytes(&body, 6, pres.p, pres.len);
    wire_number(&body, 10, is_owned ? 1 : 0);
    if (entry && entry->rarity_id)
        wire_string(&body, 23, entry->rarity_id);
    else if (!it->build_kit && catalog > 0 && !(entry && entry->reserved))
        wire_string(&body, 23, "collector"); // ReSkate: a mod's cosmetic has no retail rarity
    return pres.ok && body.ok ? body.len : 0;
}

// The OwnableData shared block the game builds inline in sub_32DB100 (0x32db9a9..0x32dbbb2): control block, body
// constructed with a {allocator, allocator, 0} context, then decoded from `wire` with the body's own decoder.
static int make_message(const uint8_t *wire, size_t len, Shared *out) {
    typedef void *(*alloc_fn)(uint64_t *, uint64_t, uint32_t);
    typedef uint8_t (*decode_fn)(uint64_t, uint64_t *);
    uint64_t heap = 0, strings = stall_u64(g_base + ADDR_STRING_ALLOCATOR);
    uint8_t *b = ((alloc_fn)stall_u64(g_base + ADDR_GAME_ALLOC_DEFAULT))(&heap, RS_BLOCK_SIZE, 0);
    if (!b)
        return 0;
    memset(b, 0, RS_BLOCK_SIZE);
#define Q(o) (*(uint64_t *)(b + (o)))
#define D(o) (*(uint32_t *)(b + (o)))
    Q(0) = g_base + ADDR_OWNABLE_CONTROL_VTABLE;
    Q(8) = 0x100000001ull; // strong 1, weak 1
    Q(0x1e0) = heap;
    Q(0x10) = g_base + ADDR_OWNABLE_DATA_VTABLE;
    b[0x27] = 0x0f;
    Q(0x28) = strings;
    Q(0x38) = g_base + ADDR_OWNABLE_DATA_NAME;
    Q(0x40) = strings;
    Q(0x48) = strings;
    Q(0x68) = strings; // context {allocator, allocator, 0}
    Q(0x70) = strings;
    static const uint16_t strings_at[][2] = {{0x98, 0x97}, {0x100, 0xff}, {0x120, 0x11f}, {0x148, 0}, {0x180, 0x17f},
                                             {0x1a0, 0x19f}};
    for (size_t i = 0; i < sizeof(strings_at) / sizeof(strings_at[0]); i++) {
        Q(strings_at[i][0]) = strings;
        if (strings_at[i][1])
            b[strings_at[i][1]] = 0x0f;
    }
#undef Q
#undef D
    uint64_t body = (uint64_t)(b + 0x10), reader[4] = {(uint64_t)wire, len, 0, 0};
    decode_fn decode = (decode_fn)stall_u64(stall_u64(body) + 0x18);
    out->body = body;
    out->control = (uint64_t)b;
    return decode == (decode_fn)(g_base + ADDR_OWNABLE_DATA_DECODE) && decode(body, reader) && reader[2] == len;
}

// PS4 shared control blocks: +0x10 destroys the object with the last strong reference, +0x18 frees the block with the
// last weak one.
static void release(Shared *s) {
    uint64_t c = s->control;
    s->body = s->control = 0;
    if (!c)
        return;
    const uint64_t *table = *(const uint64_t *const *)c;
    if (__sync_sub_and_fetch((volatile int32_t *)(c + 8), 1) == 0)
        ((void (*)(uint64_t))table[2])(c);
    if (__sync_sub_and_fetch((volatile int32_t *)(c + 12), 1) == 0)
        ((void (*)(uint64_t))table[3])(c);
}

static void owner_destroy(Owner *o) {
    for (uint32_t i = 0; o->nodes && i < o->map.count; i++)
        release(&o->nodes[i].item);
    free(o->nodes);
    free(o->bucket_array);
    o->nodes = NULL;
    o->bucket_array = NULL;
    o->map.count = 0;
}
static void owner_free(Owner *o) { free(o); }
static void owner_destructor(Owner *o) { owner_destroy(o); }
static void owner_deleting(Owner *o) {
    owner_destroy(o);
    free(o);
}
static void *owner_deleter(Owner *o, void *type) { return NULL; }
static const void *const RS_OWNER_VTABLE[5] = {(void *)owner_destructor, (void *)owner_deleting, (void *)owner_destroy,
                                               (void *)owner_free, (void *)owner_deleter};

static Owner *make_catalog(int catalog, int cosmetics_on, int objects_on) {
    Owner *o = calloc(1, sizeof(Owner));
    uint32_t bucket_count = (uint32_t)g_item_count * 2 + 1;
    if (!o || !(o->nodes = calloc((size_t)g_item_count, sizeof(Node))) ||
        !(o->bucket_array = calloc(bucket_count + 1, sizeof(Node *)))) {
        if (o)
            free(o->nodes);
        free(o);
        return NULL;
    }
    o->vtable = RS_OWNER_VTABLE;
    o->strong = o->weak = 1;
    o->bucket_array[bucket_count] = &o->sentinel; // EASTL iteration stops at this non-null sentinel
    o->map.buckets = o->bucket_array;
    o->map.bucket_count = bucket_count;
    static uint8_t wire[2048];
    for (int i = 0; i < g_item_count; i++) {
        const Item *it = &g_items[i];
        const SaveDbCosmetic *entry = catalog > 0 ? catalog_entry(it->key) : NULL;
        size_t len = ownable_message(wire, sizeof(wire), it, entry, owned(it, entry, catalog, cosmetics_on, objects_on),
                                     catalog);
        Node *node = &o->nodes[i];
        if (!len || !make_message(wire, len, &node->item)) {
            rs_log("OrbiSkate: cosmetics: OwnableData for '%s' not built (wire %zu byte(s)), catalog dropped", it->key,
                   len);
            o->map.count = (uint32_t)i + (node->item.control != 0);
            owner_deleting(o);
            return NULL;
        }
        node->hash = it->hash;
        node->next = o->bucket_array[it->hash % bucket_count];
        o->bucket_array[it->hash % bucket_count] = node;
        o->map.count = (uint32_t)i + 1;
    }
    return o;
}

static int ui_ready(void) {
    uint64_t ui = stall_u64(g_base + ADDR_UI_MANAGER);
    uint64_t model = ui && ui != ~0ull ? stall_u64(ui + ADDR_UI_MODEL) : 0;
    return model && model != ~0ull;
}

// ReSkate publish_cosmetic_catalog: create the manager with no service (its constructor then skips every
// subscription) and complete it with the local catalog.
static void publish_catalog(int catalog, int cosmetics_on, int objects_on) {
    typedef uint64_t (*ui_alloc_fn)(uint64_t, uint64_t, uint64_t, uint32_t);
    typedef void (*ctor_fn)(uint64_t, uint64_t, uint64_t);
    typedef void (*complete_fn)(Shared *, uint64_t *);
    uint64_t manager = stall_u64(g_base + ADDR_OWNABLE_MANAGER);
    if (manager && manager == g_published_manager)
        return; // published; ReSkate republishes only after a live mod change
    const char *how = "created";
    if (manager) {
        // On PS4 the ownable service exists offline, so the game creates the manager itself, but the service never
        // answers: complete that manager while it has no catalog installed (+0x28); a filled one keeps its own.
        static uint64_t logged;
        if (!readable(manager, 368, NULL, NULL) || stall_u64(manager) != g_base + ADDR_OWNABLE_MANAGER_VTABLE ||
            stall_u64(manager + 0x28)) {
            if (logged != manager) {
                logged = manager;
                rs_log("OrbiSkate: [+%lu ms] cosmetics: OwnableData manager 0x%lx already has a catalog, left alone",
                       elapsed_ms(), (unsigned long)manager);
            }
            return;
        }
        how = "completed (the game's own, no catalog)";
    }
    uint64_t allocator = stall_u64(g_base + ADDR_UI_ALLOCATOR);
    if (!manager && (!allocator || allocator == ~0ull))
        return;
    Owner *o = make_catalog(catalog, cosmetics_on, objects_on);
    if (!o)
        return;
    if (!manager) {
        manager = ((ui_alloc_fn)checked_function("ui_alloc"))(allocator, 368, 16, stall_u32(g_base + ADDR_UI_ALLOC_FLAGS));
        if (!manager) {
            owner_deleting(o);
            return;
        }
        ((ctor_fn)checked_function("ownable_manager_ctor"))(manager, allocator, 0);
        *(volatile uint64_t *)(g_base + ADDR_OWNABLE_MANAGER) = manager;
    }
    Shared shared = {(uint64_t)&o->map, (uint64_t)o};
    uint64_t m = manager;
    ((complete_fn)checked_function("cosmetic_complete_catalog"))(&shared, &m); // takes the shared pointer
    uint64_t installed = stall_u64(manager + 0x28);
    g_published_manager = manager;
    g_published_inventory = 0;
    rs_log("OrbiSkate: [+%lu ms] cosmetics: OwnableData manager 0x%lx %s, catalog of %u item(s) %s", elapsed_ms(),
           (unsigned long)manager, how, installed ? (unsigned)stall_u32(installed + 12) : 0u,
           installed && stall_u32(installed + 12) == (uint32_t)g_item_count ? "published" : "NOT published");
}

// ReSkate publish_cosmetic_inventory, through the native default-owned consumer (sub_2245920).
static void publish_inventory(int catalog, int cosmetics_on, int objects_on) {
    typedef void (*populate_fn)(Shared *, uint64_t *);
    uint64_t ownables = stall_u64(g_base + ADDR_OWNABLE_MANAGER), inventory = stall_u64(g_base + ADDR_INVENTORY_MANAGER);
    if (!g_published_manager || ownables != g_published_manager || !inventory || inventory == ~0ull ||
        !readable(inventory, 0x1d8, NULL, NULL) || stall_u64(inventory) != g_base + ADDR_INVENTORY_MANAGER_VTABLE)
        return; // on PS4 its two services exist offline but never answer: no service test, as for the catalog
    uint64_t bound = stall_u64(inventory + 0x1c8), model = stall_u64(inventory + 0x1c0);
    uint32_t count = stall_u32(inventory + 0x104);
    static uint64_t skipped;
    if ((bound && bound != ownables) || !model || count > RS_MAX_ITEMS || (!bound && count)) {
        if (skipped != inventory) {
            skipped = inventory;
            rs_log("OrbiSkate: [+%lu ms] cosmetics: inventory 0x%lx skipped (catalog 0x%lx, model 0x%lx, %u item(s))",
                   elapsed_ms(), (unsigned long)inventory, (unsigned long)bound, (unsigned long)model, (unsigned)count);
        }
        return;
    }
    // built before the catalog existed: bind only an empty inventory to it
    if (!bound && !__sync_bool_compare_and_swap((volatile uint64_t *)(inventory + 0x1c8), 0, ownables))
        return;
    if (inventory == g_published_inventory && model == g_inventory_model && count == g_published_inventory_count)
        return;
    uint32_t *ids = malloc(((size_t)g_item_count + 1) * 4);
    uint32_t n = 0;
    for (int i = 0; ids && i < g_item_count; i++)
        if (owned(&g_items[i], catalog > 0 ? catalog_entry(g_items[i].key) : NULL, catalog, cosmetics_on, objects_on))
            ids[n++] = g_items[i].hash;
    if (!ids)
        return;
    uint64_t vector[4] = {(uint64_t)ids, (uint64_t)(ids + n), (uint64_t)(ids + n), 0};
    Shared borrowed = {(uint64_t)vector, 0}; // no control block: the consumer releases nothing
    uint64_t inv = inventory;
    ((populate_fn)checked_function("inventory_populate"))(&borrowed, &inv);
    free(ids);
    g_published_inventory = inventory;
    g_inventory_model = model;
    g_published_inventory_count = stall_u32(inventory + 0x104);
    rs_log("OrbiSkate: [+%lu ms] cosmetics: inventory 0x%lx given %u owned item(s), now %u", elapsed_ms(),
           (unsigned long)inventory, n, g_published_inventory_count);
}

// For the placements (placements.c), game thread: the key of the installed build-kit item `hash` (game case,
// e.g. Own_bk_...), NULL when unknown or ambiguous.
const char *cosmetics_build_kit_key(uint32_t hash) {
    for (int i = 0; i < g_item_count; i++)
        if (g_items[i].hash == hash)
            return g_items[i].build_kit ? g_items[i].key : NULL;
    return NULL;
}

// For the placements, game thread: the hash of the installed build-kit item `key` (any case), 0 when unknown.
uint32_t cosmetics_build_kit_hash(const char *key) {
    for (int i = 0; i < g_item_count; i++)
        if (g_items[i].build_kit && ieq(g_items[i].key, key))
            return g_items[i].hash;
    return 0;
}

// For worn_items.c, game thread: the installed item `hash` (djb2 of its key, the recipe item hash): its key (game case),
// first category and catalog title (NULL when absent). 0 when unknown.
int cosmetics_item(uint32_t hash, const char **key, const char **category, const char **title) {
    for (int i = 0; i < g_item_count; i++)
        if (g_items[i].hash == hash) {
            const SaveDbCosmetic *entry = catalog_entry(g_items[i].key);
            *key = g_items[i].key, *category = g_items[i].category, *title = entry ? entry->title : NULL;
            return 1;
        }
    return 0;
}

// For the Object Browser categories (objects.c), game thread: the owned build-kit objects once the inventory is
// published, with their key, family and catalog entry (NULL when absent). Returns the count, 0 before publication.
int cosmetics_owned_objects(const char **keys, const char **families, const SaveDbCosmetic **entries, int max) {
    const SaveDbCosmetic *list;
    int catalog = save_db_cosmetics(&list), n = 0;
    if (!g_published_inventory || catalog <= 0 || !unlock_option("ReSkate.UnlockObjects"))
        return 0;
    for (int i = 0; i < g_item_count && n < max; i++) {
        const SaveDbCosmetic *entry = catalog_entry(g_items[i].key);
        if (!g_items[i].build_kit || !owned(&g_items[i], entry, catalog, 1, 1))
            continue;
        keys[n] = g_items[i].key;
        families[n] = g_items[i].category;
        entries[n++] = entry;
    }
    return n;
}

// Game thread (client tick).
void update_cosmetics(void) {
    static int state; // 0 unchecked, 1 ready, -1 off
    if (state < 0 || !cfg_enabled("local_cosmetics"))
        return;
    if (!state) {
        state = checked_function("ui_alloc") && checked_function("ownable_manager_ctor") &&
                        checked_function("cosmetic_complete_catalog") && checked_function("inventory_populate") &&
                        checked_function("ownable_data_decode")
                    ? 1
                    : -1;
        if (state < 0) {
            rs_log("OrbiSkate: local_cosmetics: a function MISMATCH, feature off");
            return;
        }
    }
    const SaveDbCosmetic *list;
    int catalog = save_db_cosmetics(&list);
    if (catalog < 0 || !save_db_ready() || !ui_ready())
        return; // catalog or save still loading
    int r = refresh_items();
    if (r < 0) {
        state = -1;
        return;
    }
    if (!r)
        return;
    int cosmetics_on = unlock_option("ReSkate.UnlockCosmetics"), objects_on = unlock_option("ReSkate.UnlockObjects");
    if (stall_u64(g_base + ADDR_OWNABLE_MANAGER) != g_published_manager)
        g_published_manager = 0; // torn down with the UI: create it again
    publish_catalog(catalog, cosmetics_on, objects_on);
    publish_inventory(catalog, cosmetics_on, objects_on);
}
#else
void update_cosmetics(void) {}
int cosmetics_owned_objects(const char **keys, const char **families, const SaveDbCosmetic **entries, int max) {
    return 0;
}
const char *cosmetics_build_kit_key(uint32_t hash) { return NULL; }
uint32_t cosmetics_build_kit_hash(const char *key) { return 0; }
int cosmetics_item(uint32_t hash, const char **key, const char **category, const char **title) { return 0; }
#endif
