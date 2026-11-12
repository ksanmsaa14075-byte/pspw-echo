// SPDX-License-Identifier: GPL-3.0-or-later
// Reusable UI helpers in the ReSkate launcher's look (skate. theme), on top of gfx.
#pragma once
#include "gfx.h"
#include <functional>
#include <string>

namespace ui {
// skate. theme (reference Extension/UI/skate_theme.h), pre-blended: Scene2D has no alpha.
const Color BG = {9, 11, 15}, PANEL = {26, 26, 26}, TILE = {45, 45, 47}, TILE_LIGHT = {61, 62, 66}, BLUE = {1, 131, 255},
            BLUE_DARK = {8, 44, 82}, TEXT = {236, 239, 244}, MUTED = {128, 137, 151}, GOOD = {46, 184, 92},
            WARN = {255, 177, 11}, DANGER = {255, 92, 92}, INK = {0, 0, 0};

// Overscan / safe-area margin in pixels (0..100), persisted in /data/OrbiSkate/launcher_ui.txt. Header, hint bar,
// toasts and dialogs use it; pages should position content from margin() instead of a literal 80.
int margin();
void set_margin(int px);
void load();

// Pad -> "pressed" bits (ORBIS_PAD_BUTTON_*), once per frame. The left stick is merged into the D-pad; D-pad and
// stick repeat while held. `pad` is the scePadOpen handle (<0: none). Frame-rate dependent (60 Hz).
unsigned poll_pad(int pad);

// Vertical scrollbar track at (x,y,h): thumb shows `first`/`visible` out of `total` rows. No-op when all fit.
void scrollbar(int x, int y, int h, int first, int visible, int total);
// Word-wrapped text from (x, baseline y); returns the height used. max_lines 0 = unlimited; the last line gets "...".
int wrapped_text(gfx::Font &f, int x, int y, int w, const std::string &s, Color fg, Color bg, int line_h, int max_lines = 0);
// frac in 0..1 fills; frac < 0 is an indeterminate sweep (advances one step per call).
void progress_bar(int x, int y, int w, int h, float frac);

// Modal confirm box. confirm() opens it; the page's frame calls draw_modal() last (before gfx::present) and its
// input handler calls modal_button(pressed) first, returning if it returns true. CROSS runs on_yes, CIRCLE closes.
void confirm(const std::string &title, const std::string &msg, std::function<void()> on_yes,
             const char *yes_label = "CROSS: confirm");
bool modal_open();
void draw_modal();
bool modal_button(unsigned pressed);

// Translucent dark panel / row over the background (the PC launcher's rgba(26,26,26,.94) tiles).
void tile(int x, int y, int w, int h, Color c);
// Dims everything drawn so far (modal / job overlays); the photo stays visible underneath.
void scrim(int alpha = 170);
// Sub-page header: translucent strip with the page title in the wordmark's brush face.
void page_header(const std::string &title);

// Tab pill (selected = blue with black text, like skate.'s selected tile); returns its width.
int tab_pill(int x, int y, int h, const std::string &label, bool selected);
// Bottom hint bar across the safe area.
void hint_bar(const std::string &hint);

// Draws `s` at baseline y, substituting drawn PlayStation button glyphs for the words CROSS / CIRCLE / TRIANGLE /
// SQUARE / OPTIONS / L1 / L2 / R1 / R2 / UP/DOWN / LEFT/RIGHT (case-insensitive), the rest as text. Returns the width.
// Use it for any hint or inline "CROSS: ..." label; gfx::text() cannot render these (the font is ASCII-only).
int hint_text(gfx::Font &f, int x, int y, const std::string &s, Color fg, Color bg, int max_w = 0);
} // namespace ui
