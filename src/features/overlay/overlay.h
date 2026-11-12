// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// On-screen overlay without the official SDK (OpenOrbis only). Stage 1: find out how the game's display buffers look and whether
// the CPU can draw into them (notes/re/overlay_00_plan.md).
void hook_overlay(void);
float overlay_flip_rate(void); // the game's flips a second (0 until measured)

// Frame grab (features/replay/video_export.c): the displayed buffer `buf` box-downscaled to a BGRA8 image of dw x dh pixels
// (multiples of 8, up to 1024x576): each output pixel is the 2x2 average of the display pixels at twice its coordinates.
// 1 on success, 0 when the layout, the pixel format or the size does not fit.
int overlay_grab_supported(void);
int overlay_grab_frame(const void *buf, uint8_t *dst, int dw, int dh);

// Controller (pad.c): the chosen combo (L3+R3 by default) opens and closes the overlay menu. While it is open the game gets an idle pad.
int overlay_menu_open(void);
uint64_t overlay_menu_toggled_ms(void); // elapsed_ms of the last open or close by the combo, 0 never
// Opens the menu on the page `name` (debug_ui k_page_names) as the combo would; ignored when it is open or no level is up.
void overlay_menu_open_page(const char *name);
uint32_t overlay_pad_page_buttons(void); // buttons seen down since the last call, menu open or not
int overlay_page_captures(void);
void overlay_page_set(int slot); // the pause menu page to draw (0 Multiplayer, 1 Mod Options, 2 Mod Manager), -1: none
int overlay_page_backdrop(void); // 0: the overlay draws no backdrop (the game's own is there, or PS4 Pro 4K display: too slow to write)
void overlay_page_covered(int on);         // 1: hub.c reads that a menu covers the page (the slot stays set)
void overlay_page_focus_known(int on);     // 1: hub.c reads whether a menu covers the page; the Options button guess is off
void overlay_page_native_backdrop(int on);// 1: our pages have the game's Background_Widget (hub.c)
const uint32_t *overlay_page_scene(void); // the scene behind the page when it opened: 120x68 RGBA, darkened and blurred; NULL: none
void overlay_pad_state(uint32_t *buttons, int *lx, int *ly); // the real pad, sticks -1000..1000
uint32_t overlay_pad_raw(void); // the real pad's buttons as last read by the game, menu open or not
void hook_overlay_pad(void);
void overlay_pad_right(int *rx, int *ry);                                  // right stick, -1000..1000
void overlay_menu_close(void);
void overlay_pad_press_back(void); // the game gets a Circle press (closes the pause menu)
// The open / close combo (SETTINGS > CONTROLS). mode 0 L3+R3, 1 L2+D-pad right, 2 custom `custom` (>= 2 buttons, else L3+R3).
void overlay_pad_combo_set(int mode, uint32_t custom);
uint32_t overlay_pad_combo_mask(void);
void overlay_pad_combo_name(char *out, size_t size); // "L3 + R3"
void overlay_pad_combo_capture_start(void);          // 5 s, the buttons go neither to the game nor to the menu
int overlay_pad_combo_capture_poll(uint32_t *mask);  // 0 idle, 1 capturing, 2 done (*mask), 3 cancelled (timeout, Circle alone)
// Raw pad for the freecam, read whether or not the menu is open: sticks -1000..1000, triggers 0..255.
typedef struct {
    uint32_t buttons;
    int lx, ly, rx, ry, l2, r2;
} OverlayPadFlight;
void overlay_pad_flight(OverlayPadFlight *out);
void overlay_pad_capture(int on); // 1: the game gets an idle pad (freecam flying with the menu closed)
// Chat (features/online/chat.c): 1 once per touchpad press (the keyboard was asked for), and 1 while the keyboard is up so the game
// gets an idle pad.
int overlay_pad_chat_press(void);
void overlay_pad_chat_capture(int on);
// Scrolling of the chat history: L1+R1 held, D-pad up (+1, older) / down (-1, newer) pressed; returns the steps since the last call.
int overlay_pad_chat_scroll(void);
// Named binds (two buttons or more each, saved as bind_<name> in menu.ini, 0 = unbound). Set with the combo capture above.
// Held / pressed are false while the menu is open. bind_set: 0 kept, 1 clashes with the menu combo, 2 with L1+R1 (chat scroll),
// 3 with another bind; mask 0 clears.
enum { OVERLAY_BIND_PTT, OVERLAY_BIND_VOICE_MUTE, OVERLAY_BIND_NAMETAGS, OVERLAY_BIND_NAMETAG_DOTS, OVERLAY_BIND_FREECAM, OVERLAY_BIND_NOCLIP,
       OVERLAY_BIND_HIDE_HUD, OVERLAY_BIND_CHALLENGES, OVERLAY_BIND_TIME_OF_DAY, OVERLAY_BIND_FIRST_PERSON, OVERLAY_BIND_NO_BAIL,
       OVERLAY_BIND_BOOST_FORWARD, OVERLAY_BIND_BOOST_UP, OVERLAY_BIND_COUNT };
uint32_t overlay_pad_bind_mask(int id);
int overlay_pad_bind_set(int id, uint32_t mask);
int overlay_pad_bind_held(int id);    // any thread
int overlay_pad_bind_pressed(int id); // 1 once per press; one consumer per id
void overlay_pad_mask_name(uint32_t mask, char *out, size_t size); // "L1 + CIRCLE", "Not set" for 0
