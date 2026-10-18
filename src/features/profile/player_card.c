// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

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

// Client tick: creates and fills our UIPlayerInfo once per UI model. ReSkate does this in publish_player_card.
void update_player_card(void) {
    static uint64_t s_done_model;
    static int s_checked; // 1 type record OK, -1 off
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
#else
void hook_player_card(void) { rs_log("OrbiSkate: local_player_card: no address for this game version"); }
void update_player_card(void) {}
#endif
