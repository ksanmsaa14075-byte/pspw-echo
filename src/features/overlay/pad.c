// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

#if defined(ADDR_PAD_READ_STATE_PLT)

#include <orbis/Pad.h>

#include "features/online/chat.h"
#include "features/debug_ui/menu.h"
#include "features/skater/noclip.h"

// L3+R3 (both sticks pressed) toggles the overlay menu (BO2 parity of Ex's notes: notes/re/overlay_00_plan.md). Both pad reads of the game are hooked through their
// GOT slot; while the menu is open, and 350 ms after it closes, the game receives a pad with nothing pressed.
// The combo is chosen in SETTINGS > CONTROLS: mode 0 L3+R3, 1 L2+D-pad right, 2 a custom mask (two buttons or more), kept in menu.ini
// (menu_combo_mode, menu_combo_custom).
#define RS_PAD_CHAT ORBIS_PAD_BUTTON_TOUCH_PAD // the game leaves it alone: a press is for the chat's keyboard
#define RS_PAD_DEBOUNCE_US 350000u

typedef int32_t (*pad_read_fn)(int32_t, OrbisPadData *, int32_t);
typedef int32_t (*pad_state_fn)(int32_t, OrbisPadData *);
static pad_read_fn g_orig_read;
static pad_state_fn g_orig_state;
static volatile int g_open;
static volatile uint64_t g_toggle_ms; // elapsed_ms of the last open or close by the combo
static volatile uint64_t g_eat_until;
static volatile uint32_t g_page_pressed; // buttons seen down since the pause-menu page last asked (menu closed)
static volatile uint32_t g_buttons, g_pressed; // g_pressed: every button seen down since the menu last read the pad
static volatile int g_lx, g_ly, g_rx, g_ry;
// Freecam (features/skater/freecam.c): the raw pad, kept whether or not the menu is open; g_capture gives the game an idle pad.
static volatile uint32_t g_fl_buttons;
static volatile int g_fl_lx, g_fl_ly, g_fl_rx, g_fl_ry, g_fl_l2, g_fl_r2, g_capture;

void overlay_pad_capture(int on) { g_capture = on; }

void overlay_pad_flight(OverlayPadFlight *out) {
    out->buttons = g_fl_buttons, out->lx = g_fl_lx, out->ly = g_fl_ly, out->rx = g_fl_rx, out->ry = g_fl_ry;
    out->l2 = g_fl_l2, out->r2 = g_fl_r2;
}

static volatile uint32_t g_raw;

static volatile uint32_t g_combo; // 0: not resolved yet
static const struct {
    uint32_t bit;
    const char *name;
} k_pad_names[] = {{0x2, "L3"}, {0x4, "R3"}, {0x8, "OPTIONS"}, {0x10, "UP"}, {0x20, "RIGHT"}, {0x40, "DOWN"}, {0x80, "LEFT"},
                   {0x100, "L2"}, {0x200, "R2"}, {0x400, "L1"}, {0x800, "R1"}, {0x1000, "TRIANGLE"}, {0x2000, "CIRCLE"},
                   {0x4000, "CROSS"}, {0x8000, "SQUARE"}};
#define RS_PAD_CAPTURABLE 0xFFFEu // every button above (the touchpad is the chat's)

static uint32_t combo_resolve(int mode, uint32_t custom) {
    custom &= RS_PAD_CAPTURABLE;
    if (mode == 2 && __builtin_popcount(custom) >= 2)
        return custom;
    return mode == 1 ? 0x120u : 0x6u; // L2+D-pad right, else L3+R3 (also a custom mask that is not a combo)
}

static uint32_t combo_get(void) {
    if (!g_combo)
        g_combo = combo_resolve((int)cfg_value("menu_combo_mode", 0), (uint32_t)cfg_value("menu_combo_custom", 0));
    return g_combo;
}

// The menu changed the choice (it keeps the numbers in menu.ini itself).
void overlay_pad_combo_set(int mode, uint32_t custom) { g_combo = combo_resolve(mode, custom); }

uint32_t overlay_pad_combo_mask(void) { return combo_get(); }

// "L3 + R3" for the notification and the menu.
void overlay_pad_combo_name(char *out, size_t size) { overlay_pad_mask_name(combo_get(), out, size); }

// "L1 + CIRCLE"; "Not set" for 0.
void overlay_pad_mask_name(uint32_t m, char *out, size_t size) {
    size_t len = 0;
    out[0] = 0;
    for (size_t i = 0; i < sizeof(k_pad_names) / sizeof(k_pad_names[0]); i++)
        if ((m & k_pad_names[i].bit) && len < size)
            len += (size_t)snprintf(out + len, size - len, len ? " + %s" : "%s", k_pad_names[i].name);
    if (!m)
        snprintf(out, size, "Not set");
    else if (len >= size)
        out[size - 1] = 0;
}

// Named binds (SETTINGS > CONTROLS > BINDS): a mask of two buttons or more per id, kept in menu.ini as bind_<name>, 0 = unbound. Set with
// the capture above. Evaluated in the pad hook for every connected handle (the game reads two); ignored while the menu is open or a
// capture runs. Nothing is hidden from the game: the masks must not be contained in the menu combo or L1+R1 (see bind_set).
static const char *const k_bind_keys[OVERLAY_BIND_COUNT] = {"bind_ptt", "bind_voice_mute", "bind_nametags", "bind_nametag_dots", "bind_freecam", "bind_noclip",
                                                         "bind_hide_hud", "bind_challenges", "bind_time_of_day", "bind_first_person", "bind_no_bail",
                                                         "bind_boost_forward", "bind_boost_up"};
static volatile uint32_t g_bind_mask[OVERLAY_BIND_COUNT];
static volatile uint32_t g_bind_held, g_bind_pressed; // one bit per id
static int g_bind_loaded;

static void bind_load(void) {
    if (g_bind_loaded)
        return;
    g_bind_loaded = 1;
    for (int i = 0; i < OVERLAY_BIND_COUNT; i++) {
        const uint32_t m = (uint32_t)cfg_value(k_bind_keys[i], 0) & RS_PAD_CAPTURABLE;
        g_bind_mask[i] = __builtin_popcount(m) >= 2 ? m : 0;
    }
}

uint32_t overlay_pad_bind_mask(int id) {
    bind_load();
    return id >= 0 && id < OVERLAY_BIND_COUNT ? g_bind_mask[id] : 0;
}

// 0 kept; 1 clashes with the menu combo, 2 with the chat scroll (L1+R1), 3 with another bind or `id` is wrong. mask 0 clears.
int overlay_pad_bind_set(int id, uint32_t mask) {
    bind_load();
    if (id < 0 || id >= OVERLAY_BIND_COUNT)
        return 3;
    mask &= RS_PAD_CAPTURABLE;
    if (mask) {
        const uint32_t c = combo_get();
        if ((mask & c) == c || (mask & c) == mask)
            return 1;
        if ((mask & 0xC00u) == 0xC00u)
            return 2;
        for (int j = 0; j < OVERLAY_BIND_COUNT; j++)
            if (j != id && g_bind_mask[j] && ((mask & g_bind_mask[j]) == g_bind_mask[j] || (mask & g_bind_mask[j]) == mask))
                return 3;
    }
    g_bind_mask[id] = mask;
    cfg_value_set(k_bind_keys[id], (float)mask);
    return 0;
}

int overlay_pad_bind_held(int id) { return id >= 0 && id < OVERLAY_BIND_COUNT && (g_bind_held >> id & 1); }

// 1 once per press (any thread; one consumer per id).
int overlay_pad_bind_pressed(int id) {
    if (id < 0 || id >= OVERLAY_BIND_COUNT)
        return 0;
    return (__sync_fetch_and_and(&g_bind_pressed, ~(1u << id)) >> id & 1) != 0;
}

static void bind_step(int32_t handle, const OrbisPadData *d, int block) {
    static uint32_t cur[8]; // per handle: an idle one must not fake releases
    bind_load();
    uint32_t now = 0, all = 0;
    for (int i = 0; i < OVERLAY_BIND_COUNT && d->connected && !block; i++)
        if (g_bind_mask[i] && (d->buttons & g_bind_mask[i]) == g_bind_mask[i])
            now |= 1u << i;
    uint32_t *c = &cur[(uint32_t)handle & 7];
    __sync_fetch_and_or(&g_bind_pressed, now & ~*c);
    *c = now;
    for (int h = 0; h < 8; h++)
        all |= cur[h];
    g_bind_held = all;
}

// Capture of a custom combo: 0 idle, 1 waiting for every button to be released (the press that started it), 2 listening,
// 3 done (mask in g_cap_mask), 4 cancelled. The buttons are eaten for the game and the menu meanwhile.
#define RS_CAPTURE_MS 5000u
static volatile int g_cap_state;
static volatile uint32_t g_cap_mask;
static volatile uint64_t g_cap_start;

void overlay_pad_combo_capture_start(void) {
    __sync_fetch_and_and(&g_pressed, 0);
    g_cap_start = sceKernelGetProcessTime();
    g_cap_state = 1;
}

// 0 nothing, 1 capturing, 2 done (*mask set), 3 cancelled (timeout, or Circle alone). Done and cancelled are reported once.
int overlay_pad_combo_capture_poll(uint32_t *mask) {
    int st = g_cap_state;
    if (st == 1 || st == 2)
        return 1;
    if (st == 3 || st == 4) {
        *mask = g_cap_mask;
        g_cap_state = 0;
        return st == 3 ? 2 : 3;
    }
    return 0;
}

// Called for each pad read while capturing. `d->buttons` is still the real one.
static void capture_step(int32_t handle, const OrbisPadData *d, uint64_t now) {
    static int32_t cap_handle = -1;
    static uint32_t acc;
    static int state_seen;
    if (g_cap_state != state_seen) { // a new state: forget the previous handle
        state_seen = g_cap_state;
        cap_handle = -1, acc = 0;
    }
    if (now - g_cap_start > RS_CAPTURE_MS * 1000ull) {
        g_cap_mask = 0, g_cap_state = 4;
        return;
    }
    const uint32_t b = d->buttons & RS_PAD_CAPTURABLE;
    if (!d->connected)
        return;
    if (g_cap_state == 1) {
        if (b)
            cap_handle = handle;
        else if (handle == cap_handle || (cap_handle < 0 && now - g_cap_start > 300000u))
            g_cap_state = 2;
        return;
    }
    if (cap_handle < 0 && b)
        cap_handle = handle; // the other connected handle sits idle: only the one that is pressed counts
    if (handle != cap_handle)
        return;
    acc |= b;
    if (b)
        return;
    if (acc == 0x2000u) { // Circle alone cancels
        g_cap_mask = 0, g_cap_state = 4;
    } else if (__builtin_popcount(acc) >= 2) {
        g_cap_mask = acc, g_cap_state = 3;
    } else {
        acc = 0, cap_handle = -1; // a single button is not a combo: keep listening
    }
}

uint32_t overlay_pad_raw(void) { return g_raw; }

// Chat (features/online/chat.c): a press of the touchpad asks for the system keyboard, and while it is up the game gets an idle pad.
// g_chat_rearm: once the keyboard closes, a touchpad still down (or reported by an idle handle) counts only after it went up, so
// the press that closed the keyboard cannot open it again.
static volatile int g_chat_press, g_chat_capture, g_chat_rearm = 1;

int overlay_pad_chat_press(void) { return __sync_lock_test_and_set(&g_chat_press, 0); }

void overlay_pad_chat_capture(int on) {
    if (!on)
        g_chat_rearm = 0;
    g_chat_capture = on ? 1 : 0;
}

// Chat scroll: L1+R1 held and a D-pad up / down press; the game gets an idle pad from the handle that holds L1+R1 (while chat is on).
static volatile int g_chat_scroll;

int overlay_pad_chat_scroll(void) { return __sync_lock_test_and_set(&g_chat_scroll, 0); }

int overlay_menu_open(void) { return g_open; }
uint64_t overlay_menu_toggled_ms(void) { return g_toggle_ms; }

void overlay_menu_open_page(const char *name) {
    if (g_open || !g_world_ready)
        return;
    debug_ui_menu_request_page(name);
    g_open = 1;
    rs_log("OrbiSkate: [+%lu ms] overlay: menu OPEN on %s (pause tab)", elapsed_ms(), name);
}

uint32_t overlay_pad_page_buttons(void) { return __sync_fetch_and_and(&g_page_pressed, 0); }

void overlay_pad_right(int *rx, int *ry) { *rx = g_rx, *ry = g_ry; }

// The menu asked to close (Circle on its rail, the X button).
void overlay_menu_close(void) {
    if (!g_open)
        return;
    g_open = 0;
    g_eat_until = sceKernelGetProcessTime() + RS_PAD_DEBOUNCE_US;
    rs_log("OrbiSkate: [+%lu ms] overlay: menu CLOSED (menu)", elapsed_ms());
}

// A panel draw takes ~90 ms (run of 2026-10-23): a tap shorter than that was never seen by the menu. A press since the last read
// counts as held for that read; the next read sees its release.
void overlay_pad_state(uint32_t *buttons, int *lx, int *ly) {
    *buttons = g_buttons | __sync_fetch_and_and(&g_pressed, 0), *lx = g_lx, *ly = g_ly;
}

static volatile int g_back_reads;
static void process(int32_t handle, OrbisPadData *d) {
    static int32_t seen[8];
    static int seen_count;
    int known = 0;
    for (int i = 0; i < seen_count; i++)
        known |= seen[i] == handle;
    if (!known && seen_count < 8) { // ponytail: diagnostic for the flight input, drop once noclip / freecam fly on console
        seen[seen_count++] = handle;
        rs_log("OrbiSkate: overlay: pad handle %d read (connected %u, sticks %u %u %u %u)", (int)handle, (unsigned)d->connected,
               (unsigned)d->leftStick.x, (unsigned)d->leftStick.y, (unsigned)d->rightStick.x, (unsigned)d->rightStick.y);
    }
    static volatile int held;
    static volatile uint64_t last_toggle;
    static int chat_held;
    uint64_t now = sceKernelGetProcessTime();
    const int capturing = g_cap_state == 1 || g_cap_state == 2;
    if (capturing)
        capture_step(handle, d, now);
    const uint32_t want = combo_get();
    int combo = !capturing && (d->buttons & want) == want;
    g_raw = d->buttons;
    if (d->connected)
        __sync_fetch_and_or(&g_page_pressed, d->buttons);
    int chat_down = d->connected && (d->buttons & RS_PAD_CHAT) != 0; // a pad that is not connected must not open the keyboard
    if (chat_down && !chat_held && g_chat_rearm)
        g_chat_press = 1;
    if (!chat_down)
        g_chat_rearm = 1;
    chat_held = chat_down;
    static uint32_t dpad_prev[8]; // per handle: the game reads two, an idle one must not fake releases
    const int scroll_mod = d->connected && (d->buttons & (ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_R1)) == (ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_R1) &&
                           chat_enabled();
    bind_step(handle, d, g_open || capturing);
    uint32_t *prev = &dpad_prev[(uint32_t)handle & 7];
    const uint32_t dpad = scroll_mod ? d->buttons & (ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_DOWN) : 0;
    if (dpad & ~*prev & ORBIS_PAD_BUTTON_UP)
        __sync_fetch_and_add(&g_chat_scroll, 1);
    if (dpad & ~*prev & ORBIS_PAD_BUTTON_DOWN)
        __sync_fetch_and_sub(&g_chat_scroll, 1);
    *prev = dpad;
    // Only in a level: the menu pages call into the game (travel, noclip, save), which crashed it on the splash and while loading.
    if (g_open && !g_world_ready) {
        g_open = 0;
        g_eat_until = now + RS_PAD_DEBOUNCE_US;
        rs_log("OrbiSkate: [+%lu ms] overlay: menu CLOSED (the game left the level)", elapsed_ms());
    }
    if (combo && !held && !g_open && !g_world_ready && now - last_toggle > RS_PAD_DEBOUNCE_US) {
        last_toggle = now;
        rs_log("OrbiSkate: [+%lu ms] overlay: menu refused, the game is not in a level yet", elapsed_ms());
    } else if (combo && !held && now - last_toggle > RS_PAD_DEBOUNCE_US) {
        g_open = !g_open;
        last_toggle = now;
        g_toggle_ms = elapsed_ms();
        if (!g_open)
            g_eat_until = now + RS_PAD_DEBOUNCE_US;
        rs_log("OrbiSkate: [+%lu ms] overlay: menu %s", elapsed_ms(), g_open ? "OPEN" : "CLOSED");
    }
    held = combo;
    // The game reads two connected handles (log of 2026-10-24: one at rest overwrote the other): the flight input follows the
    // handle last seen in use (a button down or a stick off centre), idle reads of the other handles are ignored.
    static int32_t s_flight_handle = -1;
    const int busy = d->buttons || d->leftStick.x < 112 || d->leftStick.x > 144 || d->leftStick.y < 112 || d->leftStick.y > 144 ||
                     d->rightStick.x < 112 || d->rightStick.x > 144 || d->rightStick.y < 112 || d->rightStick.y > 144 ||
                     d->analogButtons.l2 > 30 || d->analogButtons.r2 > 30;
    if (d->connected && busy)
        s_flight_handle = handle;
    if (d->connected && (handle == s_flight_handle || s_flight_handle < 0)) {
        g_fl_buttons = d->buttons, g_fl_l2 = d->analogButtons.l2, g_fl_r2 = d->analogButtons.r2;
        g_fl_lx = ((int)d->leftStick.x - 128) * 1000 / 128, g_fl_ly = ((int)d->leftStick.y - 128) * 1000 / 128;
        g_fl_rx = ((int)d->rightStick.x - 128) * 1000 / 128, g_fl_ry = ((int)d->rightStick.y - 128) * 1000 / 128;
    }
    if (g_open && capturing)
        g_buttons = 0;
    else if (g_open) {
        g_buttons = d->buttons;
        __sync_fetch_and_or(&g_pressed, d->buttons);
        g_lx = ((int)d->leftStick.x - 128) * 1000 / 128, g_ly = ((int)d->leftStick.y - 128) * 1000 / 128;
        g_rx = ((int)d->rightStick.x - 128) * 1000 / 128, g_ry = ((int)d->rightStick.y - 128) * 1000 / 128;
    }
    if (!g_open && overlay_page_captures()) { // the Multiplayer page of the pause menu: Circle, L1, R1, Options stay the game's
        d->buttons &= ~(0xF0u | 0x4000u | 0x8000u | 0x1000u | 0x100u | 0x200u);
        d->leftStick.x = d->leftStick.y = d->rightStick.x = d->rightStick.y = 0x80;
        d->analogButtons.l2 = d->analogButtons.r2 = 0;
    }
    if (rs_noclip_armed()) { // R2 / L2 fly up / down (read above): the game must not flip on them
        d->buttons &= ~0x300u;
        d->analogButtons.l2 = d->analogButtons.r2 = 0;
    }
    if (g_back_reads > 0) { // overlay_pad_press_back(): the game sees Circle, which closes its pause menu
        d->buttons |= 0x2000u;
        g_back_reads--;
    }
    if (g_open || now < g_eat_until || g_capture || g_chat_capture || scroll_mod || capturing) {
        d->buttons = 0;
        d->leftStick.x = d->leftStick.y = d->rightStick.x = d->rightStick.y = 0x80;
        d->analogButtons.l2 = d->analogButtons.r2 = 0;
        d->touch.fingers = 0;
    }
}

void overlay_pad_press_back(void) { g_back_reads = 6; }

static int32_t pad_read_hook(int32_t handle, OrbisPadData *data, int32_t count) {
    int32_t n = g_orig_read(handle, data, count);
    for (int32_t i = 0; i < n && data; i++)
        process(handle, &data[i]);
    return n;
}

static int32_t pad_state_hook(int32_t handle, OrbisPadData *data) {
    int32_t rc = g_orig_state(handle, data);
    if (rc == 0 && data)
        process(handle, data);
    return rc;
}

void hook_overlay_pad(void) {
    int a = hook_got_import("overlay_pad_read", "overlay_probe", "pad_read_plt", (void *)pad_read_hook, (void **)&g_orig_read);
    int b = hook_got_import("overlay_pad_state", "overlay_probe", "pad_read_state_plt", (void *)pad_state_hook, (void **)&g_orig_state);
    rs_log("OrbiSkate: overlay: pad hooks read %d state %d", a, b);
}

#else
int overlay_menu_open(void) { return 0; }
uint64_t overlay_menu_toggled_ms(void) { return 0; }
void overlay_menu_open_page(const char *name) {}
uint32_t overlay_pad_raw(void) { return 0; }
void overlay_pad_right(int *rx, int *ry) { *rx = *ry = 0; }
uint32_t overlay_pad_page_buttons(void) { return 0; }
int overlay_page_captures(void) { return 0; }
void overlay_menu_close(void) {}
void overlay_pad_press_back(void) {}
void overlay_pad_state(uint32_t *buttons, int *lx, int *ly) { *buttons = 0, *lx = *ly = 0; }
void overlay_pad_capture(int on) {}
void overlay_pad_combo_set(int mode, uint32_t custom) {}
uint32_t overlay_pad_combo_mask(void) { return 0x6u; }
void overlay_pad_combo_name(char *out, size_t size) { snprintf(out, size, "L3 + R3"); }
void overlay_pad_mask_name(uint32_t m, char *out, size_t size) { snprintf(out, size, "Not set"); }
uint32_t overlay_pad_bind_mask(int id) { return 0; }
int overlay_pad_bind_set(int id, uint32_t mask) { return 3; }
int overlay_pad_bind_held(int id) { return 0; }
int overlay_pad_bind_pressed(int id) { return 0; }
void overlay_pad_combo_capture_start(void) {}
int overlay_pad_combo_capture_poll(uint32_t *mask) { return 0; }
int overlay_pad_chat_press(void) { return 0; }
void overlay_pad_chat_capture(int on) {}
int overlay_pad_chat_scroll(void) { return 0; }
void overlay_pad_flight(OverlayPadFlight *out) { memset(out, 0, sizeof(*out)); }
void hook_overlay_pad(void) {}
#endif
