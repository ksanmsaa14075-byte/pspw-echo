// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

#if defined(ADDR_PAD_READ_STATE_PLT)

#include <orbis/Pad.h>

// L3+R3 (both sticks pressed) toggles the overlay menu (BO2 parity of Ex's notes: notes/re/overlay_00_plan.md). Both pad reads of the game are hooked through their
// GOT slot; while the menu is open, and 350 ms after it closes, the game receives a pad with nothing pressed.
#define RS_PAD_COMBO (ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_R3)
#define RS_PAD_CHAT ORBIS_PAD_BUTTON_TOUCH_PAD // the game leaves it alone: a press is for the chat's keyboard
#define RS_PAD_DEBOUNCE_US 350000u

typedef int32_t (*pad_read_fn)(int32_t, OrbisPadData *, int32_t);
typedef int32_t (*pad_state_fn)(int32_t, OrbisPadData *);
static pad_read_fn g_orig_read;
static pad_state_fn g_orig_state;
static volatile int g_open;
static volatile uint64_t g_eat_until;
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

int overlay_menu_open(void) { return g_open; }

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
    int combo = (d->buttons & RS_PAD_COMBO) == RS_PAD_COMBO;
    g_raw = d->buttons;
    int chat_down = d->connected && (d->buttons & RS_PAD_CHAT) != 0; // a pad that is not connected must not open the keyboard
    if (chat_down && !chat_held && g_chat_rearm)
        g_chat_press = 1;
    if (!chat_down)
        g_chat_rearm = 1;
    chat_held = chat_down;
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
    if (g_open) {
        g_buttons = d->buttons;
        __sync_fetch_and_or(&g_pressed, d->buttons);
        g_lx = ((int)d->leftStick.x - 128) * 1000 / 128, g_ly = ((int)d->leftStick.y - 128) * 1000 / 128;
        g_rx = ((int)d->rightStick.x - 128) * 1000 / 128, g_ry = ((int)d->rightStick.y - 128) * 1000 / 128;
    }
    if (g_open || now < g_eat_until || g_capture || g_chat_capture) {
        d->buttons = 0;
        d->leftStick.x = d->leftStick.y = d->rightStick.x = d->rightStick.y = 0x80;
        d->analogButtons.l2 = d->analogButtons.r2 = 0;
        d->touch.fingers = 0;
    }
}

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
uint32_t overlay_pad_raw(void) { return 0; }
void overlay_pad_right(int *rx, int *ry) { *rx = *ry = 0; }
void overlay_menu_close(void) {}
void overlay_pad_state(uint32_t *buttons, int *lx, int *ly) { *buttons = 0, *lx = *ly = 0; }
void overlay_pad_capture(int on) {}
int overlay_pad_chat_press(void) { return 0; }
void overlay_pad_chat_capture(int on) {}
void overlay_pad_flight(OverlayPadFlight *out) { memset(out, 0, sizeof(*out)); }
void hook_overlay_pad(void) {}
#endif
