// SPDX-License-Identifier: GPL-3.0-or-later
// System on-screen keyboard (sceImeDialog), for text fields.
#pragma once
#include <string>

namespace ime {
// Called every ~16 ms while the keyboard is open: must draw and present one full frame (the keyboard is a system
// overlay, but the app has to keep flipping or the console shows a frozen picture). main.cpp sets it once:
//   ime::set_idle(draw_frame);
void set_idle(void (*fn)());
// Blocks the calling (UI) thread, pumping the idle callback. true = OK pressed, `out` holds the UTF-8 text.
// false = cancelled or the dialog is unavailable (`out` untouched). `max_len` is in characters (clamped to 1..512).
bool prompt(const char *title, const std::string &initial, std::string &out, int max_len);
} // namespace ime
