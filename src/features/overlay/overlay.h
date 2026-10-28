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
void overlay_pad_state(uint32_t *buttons, int *lx, int *ly); // the real pad, sticks -1000..1000
uint32_t overlay_pad_raw(void); // the real pad's buttons as last read by the game, menu open or not
void hook_overlay_pad(void);
void overlay_pad_right(int *rx, int *ry);                                  // right stick, -1000..1000
void overlay_menu_close(void);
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
