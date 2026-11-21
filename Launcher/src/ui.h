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

// The ReSkate launcher's design unit (its S()) at 1080p: its layouts are written for g_scale 1.
inline int S(float v) { return (int)(v * 1.3f + 0.5f); }
// Its colours with their alpha (gui_internal.h color::): tiles are translucent over the photo, pages are opaque.
const Color CARD = {26, 26, 26}, CARD_GREY = {61, 62, 66}, PAGE = {14, 15, 18}, LINE = {255, 255, 255};
constexpr int CARD_A = 240, LINE_A = 31; // color::outline = white @ 0.12

// Pill with caption text; its height is badge_height().
int badge_width(const std::string &label);
int badge_height();
void badge(int x, int y, const std::string &label, Color fill, Color ink, int fill_alpha = 255);
// The controller's cursor: a white ring just outside x,y,w,h (the PC launcher's hovered outline).
void focus_ring(int x, int y, int w, int h);
// "It opens": an arrow pointing right whose tip is at (x, y).
void arrow(int x, int y, Color c);
enum Icon { ICON_CHECK, ICON_BUSY, ICON_FAIL, ICON_WARNING };
void status_icon(int cx, int cy, Icon icon);
// On/off switch, S(42) x S(22).
constexpr int SWITCH_W = 55, SWITCH_H = 29;
void draw_switch(int x, int y, bool on, bool focused);
// Tick box, S(18) square.
constexpr int TICK = 23;
void tick_box(int x, int y, bool ticked, bool focused);
// Joined segmented control part: place 0 = alone, 1 = first, 2 = middle, 3 = last. Returns its width.
int segment_width(const std::string &label, const std::string &count);
int segment(int x, int y, int tall, const std::string &label, const std::string &count, bool chosen, bool focused, int place);
// A page tile (MY MODS, GET MODS ...): S(54) tall, blue when it is the page shown, with an optional count pill.
constexpr int NAV_H = 70;
void nav_tile(int x, int y, int w, const std::string &label, bool selected, bool focused, const std::string &count = "",
              bool accent = false);
// Three dots, for a row's menu.
void more_dots(int x, int y, int size, bool focused);
// A page that covers the home screen (settings_window / mods_window): opaque, its title top left, the page tiles
// along the top from rail_x, content from content_top down to foot_y, the foot line above the hint bar.
struct Page { int edge, top, right, rail_x, content_top, foot_y; };
Page page(const std::string &title, int title_w);
// Muted text at the right end of the foot (what build this is, the mod totals).
void page_foot(const Page &p, const std::string &right);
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
// SQUARE / OPTIONS / TOUCHPAD / L1 / L2 / R1 / R2 / UP/DOWN / LEFT/RIGHT (case-insensitive), the rest as text. Returns the width.
// Use it for any hint or inline "CROSS: ..." label; gfx::text() cannot render these (the font is ASCII-only).
int hint_text(gfx::Font &f, int x, int y, const std::string &s, Color fg, Color bg, int max_w = 0);
int hint_width(gfx::Font &f, const std::string &s);
// A button with its pad glyph in the label ("TRIANGLE  UPDATE"): PRIMARY blue, PLAIN outlined, DANGER outlined red.
enum ButtonStyle { PRIMARY, PLAIN, DANGER_OUTLINE };
void button(int x, int y, int w, int h, const std::string &label, ButtonStyle style, bool focused = false);
} // namespace ui
