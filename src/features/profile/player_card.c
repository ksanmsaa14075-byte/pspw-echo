// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/online/online.h"

#include <orbis/UserService.h>

// local_player_card=1: ReSkate local_player_card_runtime.cpp (local_player_info_hook, publish_player_card), name only.
// Offline the game has no UIPlayerInfo for the local player, so the RIP card shows its layout placeholder. We create
// one in our own namespace, write the console's local user name into DisplayName/PersonaName, and return it from
// player_info_local when the game finds none (notes/re/profile_player_card.md).

#if defined(ADDR_PLAYER_INFO_TYPE)
typedef uint64_t (*player_info_local_fn)(uint64_t ui_manager);
typedef uint64_t (*model_create_fn)(uint64_t model, uint64_t type, uint64_t id, uint32_t ns, uint8_t, uint8_t);
typedef uint64_t (*model_value_fn)(uint64_t model, uint64_t handle, uint8_t, uint8_t);
typedef uint64_t (*model_field_fn)(uint64_t model, uint64_t handle, uint32_t index, uint32_t, uint8_t);
typedef uint8_t (*model_publish_fn)(uint64_t model, uint64_t handle, uint64_t type, const void *data);
typedef void (*cstring_assign_fn)(uint64_t *, const char *, uint32_t);

static player_info_local_fn g_info_local;
static model_create_fn g_create;
static model_value_fn g_value;
static model_field_fn g_field;
static model_publish_fn g_publish;
static cstring_assign_fn g_assign;
static volatile uint64_t g_card_model, g_card_handle; // read by the hook on the script threads

// Every caller of player_info_local comes here (the call sites are patched). No lock and no syscall: scripts call it
// many times a frame (ReSkate profiled the same native).
static uint64_t player_info_local_hook(uint64_t ui_manager) {
    uint64_t handle = g_info_local(ui_manager);
    if (handle || !ui_manager)
        return handle;
    uint64_t model = *(const volatile uint64_t *)(ui_manager + ADDR_UI_MODEL);
    return model && model == g_card_model ? g_card_handle : 0;
}

// Local UIPlayerInfo handle for the throwdown host lookup (features/throwdowns/probe.c), 0 when the card is off.
uint64_t local_player_info(void) {
    return g_info_local ? player_info_local_hook(*(const volatile uint64_t *)(g_base + ADDR_UI_MANAGER)) : 0;
}

void hook_player_card(void) {
    if (!cfg_enabled("local_player_card")) {
        rs_log("OrbiSkate: local_player_card disabled (local_player_card=0)");
        return;
    }
    g_info_local = (player_info_local_fn)checked_function("player_info_local");
    g_create = (model_create_fn)checked_site(&ADDR_CHALLENGE_SITES[0], "model_create");
    g_value = (model_value_fn)checked_function("model_value");
    g_field = (model_field_fn)checked_function("model_field");
    g_publish = (model_publish_fn)checked_site(&ADDR_CHALLENGE_SITES[1], "model_publish_value");
    g_assign = (cstring_assign_fn)checked_function("cstring_assign");
    uintptr_t cave = g_base + ADDR_PLAYER_INFO_CAVE;
    for (size_t i = 0; i < sizeof(ADDR_PLAYER_INFO_CALLS) / sizeof(ADDR_PLAYER_INFO_CALLS[0]); i++) {
        uintptr_t at = g_base + ADDR_PLAYER_INFO_CALLS[i].offset;
        uint8_t len = ADDR_PLAYER_INFO_CALLS[i].length;
        if (!readable(at, len, NULL, NULL) || memcmp((const void *)at, ADDR_PLAYER_INFO_CALLS[i].bytes, len) != 0)
            g_info_local = NULL;
    }
    if (!g_info_local || !g_create || !g_value || !g_field || !g_publish || !g_assign) {
        rs_log("OrbiSkate: local_player_card: a function or call site MISMATCH, nothing patched");
        g_info_local = NULL;
        return;
    }
    // jmp qword [rip+0]; dq hook  (14 bytes into 15 bytes of padding)
    static const uint8_t nops[15] = {0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90,
                                     0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
    uint8_t jump[14] = {0xff, 0x25, 0, 0, 0, 0};
    uint64_t hook = (uint64_t)player_info_local_hook;
    memcpy(jump + 6, &hook, 8);
    apply_patch("local_player_card cave", "local_player_card", cave, nops, sizeof(nops), cave, jump, sizeof(jump));
    if (memcmp((const void *)cave, jump, sizeof(jump)) != 0) {
        g_info_local = NULL;
        return;
    }
    for (size_t i = 0; i < sizeof(ADDR_PLAYER_INFO_CALLS) / sizeof(ADDR_PLAYER_INFO_CALLS[0]); i++) {
        uintptr_t at = g_base + ADDR_PLAYER_INFO_CALLS[i].offset;
        uint8_t len = ADDR_PLAYER_INFO_CALLS[i].length, patch[6];
        int32_t rel = (int32_t)(int64_t)(cave - (at + len));
        memcpy(patch, ADDR_PLAYER_INFO_CALLS[i].bytes, len - 4);
        memcpy(patch + len - 4, &rel, 4);
        apply_patch("local_player_card call", "local_player_card", at, ADDR_PLAYER_INFO_CALLS[i].bytes, len, at, patch,
                    len);
    }
}

static void update_card_recipe(void);

#if defined(ADDR_CONNECTION_STATE_TYPE)
// The dot beside the card's avatar: ReSkate publishes UIPlayerInfo field 7 (presence connection state) as 0 when online, 2 otherwise.
// Here "online" is a live link to the OrbiSkate server (paired and logged in, joining or in a session), with the menu's switch on.
// Published when it changes or the card is made again.
static void update_card_presence(void) {
    static uint64_t s_handle;
    static int s_last = -1;
    if (!g_card_model || !g_card_handle || !g_field || !g_publish)
        return;
    const int link = online_state();
    const int online = cfg_enabled("online") && (link == ONLINE_LOGGED_IN || link == ONLINE_JOINING || link == ONLINE_IN_SESSION);
    if (g_card_handle == s_handle && online == s_last)
        return;
    uint64_t field = g_field(g_card_model, g_card_handle, 7, ~0u, 0);
    uint32_t state = online ? 0u : 2u;
    if (field && g_publish(g_card_model, field, g_base + ADDR_CONNECTION_STATE_TYPE, &state)) {
        s_handle = g_card_handle, s_last = online;
        rs_log("OrbiSkate: [+%lu ms] player card: presence %s", elapsed_ms(), online ? "online" : "offline");
    }
}
#else
static void update_card_presence(void) {}
#endif

// Client tick: creates and fills our UIPlayerInfo once per UI model. ReSkate does this in publish_player_card.
void update_player_card(void) {
    static uint64_t s_done_model;
    static int s_checked; // 1 type record OK, -1 off
    update_card_recipe();
    update_card_presence();
    if (!g_info_local || s_checked < 0)
        return;
    uint64_t ui = stall_u64(g_base + ADDR_UI_MANAGER);
    uint64_t model = ui && ui != ~0ull ? stall_u64(ui + ADDR_UI_MODEL) : 0;
    if (!model || model == ~0ull || model == s_done_model)
        return;
    uint64_t type = g_base + ADDR_PLAYER_INFO_TYPE, data = stall_u64(type);
    if (!data || data == ~0ull)
        return;
    if (!s_checked) {
        s_checked = stall_u32(data) == 0x5c53e5e2u && (stall_u32(data + 4) >> 16) == 0x108 ? 1 : -1;
        if (s_checked < 0) { // the patched call sites still work: the hook only forwards
            rs_log("OrbiSkate: player card: UIPlayerInfo type record 0x%lx MISMATCH, feature off", (unsigned long)data);
            return;
        }
    }
    s_done_model = model;
    g_card_model = 0;
    uint64_t native = g_info_local(ui);
    if (native) {
        rs_log("OrbiSkate: [+%lu ms] player card: the game has its own local player info (0x%lx), left as is",
               elapsed_ms(), (unsigned long)native);
        return;
    }
    char name[ORBIS_USER_SERVICE_MAX_USER_NAME_LENGTH + 1] = "Skater";
    int32_t user = -1;
    if (sceUserServiceGetInitialUser(&user) != 0 || sceUserServiceGetUserName(user, name, sizeof(name)) != 0 || !name[0])
        strcpy(name, "Skater");
    // djb2 of "OrbiSkate.LocalPlayerInfo": our own namespace, as ReSkate ("ReSkate.LocalPlayerInfo").
    uint32_t ns = 5381;
    for (const char *c = "OrbiSkate.LocalPlayerInfo"; *c; c++)
        ns = ns * 33 ^ (uint8_t)*c;
    uint64_t handle = g_create(model, type, 0, ns, 0, 2);
    uint64_t value = handle ? g_value(model, handle, 0, 0) : 0;
    uint8_t info[0x108];
    if (!value || !readable(value, sizeof(info), NULL, NULL)) {
        rs_log("OrbiSkate: [+%lu ms] player card: create failed (handle 0x%lx)", elapsed_ms(), (unsigned long)handle);
        return;
    }
    memcpy(info, (const void *)value, sizeof(info));
    info[0x105] = 1;                      // IsLocal: the card's local progression subscriptions
    memcpy(info + 0xa0, &handle, 8);      // the record's own handle (widgets that copy the record bind through it)
    *(uint32_t *)(info + 0xf4) = 2;       // player network: PSN logo beside the name
    g_publish(model, handle, type, info);
    // DisplayName (0) and PersonaName (4) of the nested profile (field 1). ponytail: the CString is never freed (once
    // per UI model).
    uint64_t text = g_base + ADDR_EMPTY_STRING, profile = g_field(model, handle, 1, ~0u, 0);
    g_assign(&text, name, (uint32_t)strlen(name));
    int named = 0;
    for (uint32_t index = 0; profile && index <= 4; index += 4) {
        uint64_t field = g_field(model, profile, index, ~0u, 0);
        if (field && g_publish(model, field, g_base + ADDR_STRING_TYPE, &text))
            named++;
    }
    g_card_handle = handle;
    g_card_model = model;
    rs_log("OrbiSkate: [+%lu ms] player card: local info 0x%lx in model 0x%lx, name '%s' (%d/2 field(s) published)",
           elapsed_ms(), (unsigned long)handle, (unsigned long)model, name, named);
}
#if defined(ADDR_APPEARANCE_MANAGER)
// ---- RIP Card recipe (ReSkate read_player_card / apply_player_card / update_player_card) ----------------------------
// The card is the card template's recipe in the appearance manager (rs_customization_loadout_manager), committed mode 1.
// It is saved when it changes and put back once, through the game's recipe setter (notes/re/profile_player_card.md).
#define RS_CARD_TEMPLATE 0x814eb67au
#define RS_CARD_MAX_WORDS 1024
typedef void (*card_set_fn)(uint64_t manager, uint32_t template_key, uint32_t mode, const uint64_t *native);

// Mode 1 of the card template's node, 0 if the manager or the node is not there.
static uint64_t card_mode(uint64_t manager) {
    uint64_t buckets = stall_u64(manager + 0x108);
    uint32_t count = (uint32_t)stall_u32(manager + 0x110);
    if (!buckets || !count || count > 65536)
        return 0;
    uint64_t node = stall_u64(buckets + (RS_CARD_TEMPLATE % count) * 8ull), end = stall_u64(buckets + count * 8ull);
    for (int guard = 0; node && node != end && guard < 4096; guard++, node = stall_u64(node + 0x4c0))
        if ((uint32_t)stall_u32(node) == RS_CARD_TEMPLATE)
            return node + 8;
    return 0;
}

// The array a mode handle holds (the model keeps the array pointer), 0 if none.
static uint64_t mode_array(uint64_t model, uint64_t handle) {
    uint64_t value = handle ? g_value(model, handle, 0, 0) : 0;
    return value && readable(value, 8, NULL, NULL) ? stall_u64(value) : 0;
}

// The committed card as a one-recipe blob (save_db.h layout). Returns its word count, 0 if unreadable or an item has no
// asset name (ReSkate then looks the hash up in its catalog: not ported).
static uint32_t read_card(uint64_t model, uint64_t mode, uint32_t *b) {
    uint64_t items = mode_array(model, stall_u64(mode)), scalars = mode_array(model, stall_u64(mode + 8));
    int64_t ni = items ? native_count(items, 0x18, 8) : -1, ns = scalars ? native_count(scalars, 4, 64) : 0;
    if (ni <= 0 || ns < 0)
        return 0;
    uint32_t p = 0;
    b[p++] = 1;
    b[p++] = RS_CARD_TEMPLATE;
    b[p++] = 1; // template version, as ReSkate
    b[p++] = (uint32_t)ns;
    for (int64_t i = 0; i < ns; i++)
        b[p++] = (uint32_t)stall_u32(scalars + (uint64_t)i * 4);
    b[p++] = (uint32_t)ni;
    for (int64_t i = 0; i < ni; i++) {
        uint64_t item = items + (uint64_t)i * 0x18;
        char asset[128];
        read_cstr(stall_u64(item), asset, sizeof(asset));
        uint32_t hash = (uint32_t)stall_u32(item + 0x10), words = (uint32_t)(strlen(asset) + 4) / 4, h = 5381;
        for (const char *c = asset; *c; c++)
            h = h * 33 ^ (uint8_t)*c;
        if (!asset[0] || h != hash || p + 4 + words > RS_CARD_MAX_WORDS)
            return 0;
        b[p++] = (uint32_t)stall_u32(item + 0x14);
        b[p++] = hash;
        b[p++] = words;
        memset(b + p, 0, words * 4u);
        memcpy(b + p, asset, strlen(asset));
        p += words;
        b[p++] = 0; // card items have no parameters (ReSkate writes them empty)
    }
    return p;
}

// ReSkate apply_player_card: the saved items into mode 1 (the setter copies them, and mode 1 refreshes mode 2).
static int apply_card(card_set_fn set, uint64_t manager, const uint32_t *b, uint32_t n) {
    if (n < 6 || b[0] != 1 || b[1] != RS_CARD_TEMPLATE || 4 + b[3] >= n)
        return 0;
    uint32_t ns = b[3], ni = b[4 + ns], p = 5 + ns;
    if (ni == 0 || ni > 8)
        return 0;
    // Borrowed arrays, data after an 8-byte {capacity, count} header, as the game's.
    uint32_t *scalars = malloc(8 + ns * 4u), *empty = malloc(8);
    uint32_t *items = malloc(8 + ni * 0x18u);
    int ok = scalars && empty && items;
    if (ok) {
        scalars[0] = scalars[1] = ns;
        memcpy(scalars + 2, b + 4, ns * 4u);
        empty[0] = empty[1] = 0;
        items[0] = items[1] = ni;
        uint64_t *out = (uint64_t *)(items + 2);
        for (uint32_t i = 0; ok && i < ni; i++) {
            ok = p + 3 < n && p + 3 + b[p + 2] < n && b[p + 3 + b[p + 2]] == 0;
            if (!ok)
                break;
            out[i * 3] = (uint64_t)(b + p + 3); // NUL-padded asset name
            out[i * 3 + 1] = (uint64_t)(empty + 2);
            out[i * 3 + 2] = b[p + 1] | (uint64_t)b[p] << 32;
            p += 4 + b[p + 2];
        }
        ok = ok && p == n;
    }
    if (ok) {
        const uint64_t native[4] = {(uint64_t)(scalars + 2), (uint64_t)(items + 2), (uint64_t)(empty + 2), 0};
        set(manager, RS_CARD_TEMPLATE, 1, native);
    }
    free(scalars);
    free(empty);
    free(items);
    return ok;
}

// UIPlayerInfo card fields (ReSkate publish_player_card): 3 title, 25 banner, 26 picture, by item slot.
static void publish_card_fields(const uint32_t *b, uint32_t n) {
    uint64_t model = g_card_model, handle = g_card_handle;
    if (!model || !handle || n < 6)
        return;
    for (uint32_t p = 5 + b[3], i = 0; i < b[4 + b[3]] && p + 3 < n; i++, p += 4 + b[p + 2]) {
        uint32_t index = b[p] == 42677725u ? 3 : b[p] == 782673846u ? 25 : 26, hash = b[p + 1];
        uint64_t field = g_field(model, handle, index, ~0u, 0);
        if (field)
            g_publish(model, field, g_base + ADDR_UINT32_TYPE, &hash);
    }
}

static void update_card_recipe(void) {
    static int state; // 0 unchecked, 1 ready, -1 off
    static card_set_fn set;
    static uint64_t s_manager;
    static int restored;
    static uint32_t observed[RS_CARD_MAX_WORDS], current[RS_CARD_MAX_WORDS], saved[RS_CARD_MAX_WORDS];
    static uint32_t observed_n;
    static int unpublished;
    if (state < 0 || !g_value || !save_db_ready())
        return;
    if (!state) {
        set = (card_set_fn)checked_function("card_recipe_set");
        state = set ? 1 : -1;
        if (!set) {
            rs_log("OrbiSkate: player card: recipe setter MISMATCH, the card is not saved");
            return;
        }
    }
    uint64_t manager = stall_u64(g_base + ADDR_APPEARANCE_MANAGER);
    if (!manager || !readable(manager, 0x118, NULL, NULL) || stall_u64(manager) != g_base + ADDR_APPEARANCE_MANAGER_VTABLE ||
        !stall_u8(manager + 0x18))
        return;
    uint64_t model = stall_u64(manager + 0xf0), mode = model ? card_mode(manager) : 0;
    if (!mode)
        return;
    if (manager != s_manager) {
        s_manager = manager;
        restored = 0, observed_n = 0;
    }
    uint32_t n = read_card(model, mode, current);
    if (!n) {
        static int logged;
        if (!logged++)
            rs_log("OrbiSkate: [+%lu ms] player card: recipe unreadable (no item, or an item without its asset name)",
                   elapsed_ms());
        return;
    }
    if (!restored) {
        restored = 1;
        int words = save_db_loadout(SAVE_DB_PLAYER_CARD_ID, saved, RS_CARD_MAX_WORDS);
        if (words > 0 && ((uint32_t)words != n || memcmp(saved, current, n * 4u) != 0)) {
            int ok = apply_card(set, manager, saved, (uint32_t)words);
            n = read_card(model, mode, current);
            ok = ok && n == (uint32_t)words && memcmp(saved, current, n * 4u) == 0;
            rs_log("OrbiSkate: [+%lu ms] player card: saved card %s", elapsed_ms(), ok ? "restored" : "NOT restored");
            if (!n)
                return;
        }
        memcpy(observed, current, n * 4u);
        observed_n = n;
        unpublished = 1;
    }
    if (n != observed_n || memcmp(observed, current, n * 4u) != 0) {
        memcpy(observed, current, n * 4u);
        observed_n = n;
        rs_log("OrbiSkate: [+%lu ms] player card: changed (%u words), %s", elapsed_ms(), n,
               save_db_record_loadout(SAVE_DB_PLAYER_CARD_ID, current, n) ? "saved" : "NOT saved");
        unpublished = 1;
    }
    if (unpublished && g_card_model) {
        publish_card_fields(observed, observed_n);
        unpublished = 0;
    }
}
#else
static void update_card_recipe(void) {}
#endif
#else
void hook_player_card(void) { rs_log("OrbiSkate: local_player_card: no address for this game version"); }
void update_player_card(void) {}
uint64_t local_player_info(void) { return 0; }
#endif
