// ReSkate's full screen menu (Extension/UI/Overlay/skate_menu.cpp, draw_fullscreen and the console controls), the layout a
// controller gets on PC, drawn into the overlay's RS_UI_W x RS_UI_H image: the pages across the top (L1 / R1), a brushed title,
// the page in a column, what the buttons do along the bottom. Pages, tabs and cards follow ReSkate's; a row the PS4 does not have
// yet is shown as ReSkate shows an unavailable one (greyed, "NOT YET").
#include "menu.h"
#include "controller.h"
#include "debug_ui.h"
#include "skate_theme.h"
#include "features/overlay/ui.h"

extern "C" {
#include "core/config.h"
#include "features/discord/discord.h"
#include "features/console/console.h"
#include "features/profile/cosmetics.h"
#include "features/profile/save_db.h"
#include "features/profile/placements.h"
#include "features/profile/park_editor.h"
#include "features/profile/worn_items.h"
#include "features/progression/bus_stops.h"
#include "features/progression/challenges.h"
#include "features/progression/quests.h"
#include "features/progression/travel.h"
#include "features/skater/noclip.h"
#include "features/skater/no_bail.h"
#include "features/skater/dark_pop.h"
#include "features/skater/freecam.h"
#include "features/multiplayer/spectate.h"
#include "features/update/update.h"
#include "features/multiplayer/voice.h"
#include "features/music/music.h"
#include "features/mods/live.h"
#include "features/plugins/plugins.h"
#include "features/multiplayer/remote_collision.h"
#include "features/skater/first_person.h"
#include "features/skater/skater_api.h"
#include "features/skater/score_hud.h"
#include "features/skater/speed_hud.h"
#include "features/render/fps60.h"
#include "features/overlay/overlay.h"
#include "features/replay/video_export.h"
#include "features/replay/key_smooth.h"
#include "features/world/time_of_day.h"
#include "features/world/fog.h"
#include "features/world/post_process.h"
#include "features/render/stretch.h"
#include "features/world/park_rotation.h"
float overlay_flip_rate(void); // features/overlay/overlay.c
#include <stddef.h>
#include <stdint.h>
#include "features/online/online.h"
#include "features/online/ime.h"
#include "features/online/session_map.h"
#include "features/multiplayer/pose_sync.h"
// features/debug_ui/fonts.c
extern const unsigned char rs_font_heading[], rs_font_heading_end[];
extern const unsigned char rs_font_body[], rs_font_body_end[];
extern const unsigned char rs_font_brush[], rs_font_brush_end[];
}

#include "imgui.h"
#include "imgui_internal.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <type_traits>

using Controller::Input::BUTTON_L1;
using Controller::Input::BUTTON_R1;
using Controller::Input::g_pad;
using namespace orbiskate::skate_theme;

enum Page {
    PAGE_HOME = 0,
    PAGE_MAP,
    PAGE_BUILD,
    PAGE_SKATER,
    PAGE_SANDBOX,
    PAGE_ADDONS,
    PAGE_ONLINE,
    PAGE_PROGRESS,
    PAGE_MODS,
    PAGE_SETTINGS,
    PAGE_COUNT
};

// ReSkate's page_names / page_subtitles (its PLUGINS and DEVELOPER pages are hidden without a plugin page).
static const char *const k_page_names[PAGE_COUNT] = {
    "HOME", "MAP", "BUILD", "SKATER", "SANDBOX", "ADDONS", "ONLINE", "PROGRESS", "MODS", "SETTINGS"};

static const char *const k_page_subtitles[PAGE_COUNT] = {
    "Everything, a button away.",
    "Pick your spot. Set the vibe.",
    "Make the park yours.",
    "Ride it your way.",
    "Tune it. Drill it.",
    "What OrbiSkate adds to skate.",
    "Bring your crew.",
    "Pick up where you want.",
    "Bring your own.",
    "Your controls, your screen.",
};

static const ImU32 paper = white;
static const ImU32 muted = grey_text;
static const ImU32 warning = IM_COL32(255, 177, 11, 255);
static const char *const k_not_yet = "NOT YET";
// ReSkate skate_menu_world.cpp time_of_day_page, in rs_time_of_day order.
// Slots 6 and 7 load the bundles TOD_6_WeatherDay / TOD_7_WeatherNight, whose content is the other way round in the game: named by
// what they show (user report, Discord 2026-11-12).
static const char *const k_times[8] = {"Default", "Morning", "Noon", "Afternoon", "Evening", "Night", "Weather night", "Weather day"};

static int s_want_close;
static int s_page;
static int s_tabs[PAGE_COUNT];
static int s_shoulders_armed; // L1 / R1 step pages only once both were let go (held when the menu opens: no page jump)
static int s_focus_pending;   // a page or tab changed: the controller's focus goes to its first control
static int s_tabbed;          // this frame's page drew category tabs (their body scrolls, not the page)
static int s_tab_focus;       // the open tab takes the focus when drawn (page or tab change)
static float s_menu_scale = 1.0f;
static float s_ui = 1.0f;
static const char *s_hint, *s_pending_hint; // what the focused control does, shown in the bottom bar
static ImFont *s_body, *s_bold, *s_title;

extern "C" int debug_ui_menu_consume_close(void) {
    int v = s_want_close;
    s_want_close = 0;
    return v;
}

extern "C" void debug_ui_menu_load_fonts(void) {
    ImFontAtlas *atlas = ImGui::GetIO().Fonts;
    ImFontConfig config;
    config.FontDataOwnedByAtlas = false; // the fonts live in the plugin's rodata
    s_body = atlas->AddFontFromMemoryTTF((void *)rs_font_body, (int)(rs_font_body_end - rs_font_body), 17.0f, &config);
    s_bold = atlas->AddFontFromMemoryTTF((void *)rs_font_heading, (int)(rs_font_heading_end - rs_font_heading), 17.0f, &config);
    s_title = atlas->AddFontFromMemoryTTF((void *)rs_font_brush, (int)(rs_font_brush_end - rs_font_brush), 44.0f, &config);
}

ImFont *debug_ui_menu_font_bold() { return s_bold; }
ImFont *debug_ui_menu_font_body() { return s_body; }
ImFont *debug_ui_menu_font_title() { return s_title; }

// ReSkate's full screen grows everything with the screen (x1.3 at 1080 lines); this image is RS_UI_H lines tall.
static float px(float value) { return value * s_ui; }

static const char *group_of(int page) {
    switch (page) {
    case PAGE_MAP:
        return "PLAY";
    case PAGE_SKATER:
        return "RIDE";
    case PAGE_ADDONS:
        return "EXTRAS";
    case PAGE_ONLINE:
        return "CREW";
    case PAGE_MODS:
        return "SYSTEM";
    default:
        return nullptr;
    }
}

static void open_page(int page) {
    if (page != s_page)
        s_focus_pending = 1;
    s_page = page;
}

// ---------------------------------------------------------------- the look (Extension/UI/skate_theme.h)

static float noise(unsigned n) {
    n = (n << 13) ^ n;
    return (float)((n * (n * n * 15731u + 789221u) + 1376312589u) & 0x7fffffffu) / 2147483647.0f;
}

// Tiles in skate.'s menus have slightly rough, hand-cut edges.
static void rough_rect(ImDrawList *draw, ImVec2 a, ImVec2 b, ImU32 colour, unsigned seed) {
    static ImVector<ImVec2> points;
    points.resize(0);
    const float step = px(10), wobble = px(1.4f);
    unsigned n = seed * 977u;
    for (float x = a.x; x < b.x; x += step)
        points.push_back(ImVec2(x, a.y + (noise(++n) - 0.5f) * wobble));
    for (float y = a.y; y < b.y; y += step)
        points.push_back(ImVec2(b.x + (noise(++n) - 0.5f) * wobble, y));
    for (float x = b.x; x > a.x; x -= step)
        points.push_back(ImVec2(x, b.y + (noise(++n) - 0.5f) * wobble));
    for (float y = b.y; y > a.y; y -= step)
        points.push_back(ImVec2(a.x + (noise(++n) - 0.5f) * wobble, y));
    draw->AddConvexPolyFilled(points.Data, points.Size, colour);
}

// A white keycap followed by what it does, like the game's prompts. Returns the width drawn.
static float keycap(ImDrawList *draw, float scale, ImVec2 at, const char *key, const char *label) {
    const ImVec2 cap = s_bold->CalcTextSizeA(12 * scale, FLT_MAX, 0, key);
    draw->AddRectFilled(at, ImVec2(at.x + cap.x + 12 * scale, at.y + 20 * scale), paper, 3 * scale);
    draw->AddText(s_bold, 12 * scale, ImVec2(at.x + 6 * scale, at.y + (20 * scale - cap.y) * .5f), black, key);
    const ImVec2 text = s_bold->CalcTextSizeA(14 * scale, FLT_MAX, 0, label);
    draw->AddText(s_bold, 14 * scale, ImVec2(at.x + cap.x + 20 * scale, at.y + 2 * scale), paper, label);
    return cap.x + 20 * scale + text.x;
}

// ---------------------------------------------------------------- full screen controls (skate_menu.cpp)
// Tall rows, on/off at the right end, a number as "< value >" with a bar, changed with left / right (which then never moves the
// focus). What the focused control does shows in the bottom bar: a controller has no hover tooltips.

static bool sideways_pressed(ImGuiKey a, ImGuiKey b, bool repeat) {
    if (repeat)
        return ImGui::GetKeyPressedAmount(a, 0.5f, 0.07f) > 0 || ImGui::GetKeyPressedAmount(b, 0.5f, 0.07f) > 0;
    return ImGui::IsKeyPressed(a, false) || ImGui::IsKeyPressed(b, false);
}
static bool left_pressed(bool repeat = false) { return sideways_pressed(ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadLStickLeft, repeat); }
static bool right_pressed(bool repeat = false) { return sideways_pressed(ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickRight, repeat); }
static bool sideways_held(void) {
    return ImGui::IsKeyDown(ImGuiKey_GamepadDpadLeft) || ImGui::IsKeyDown(ImGuiKey_GamepadDpadRight) ||
           ImGui::IsKeyDown(ImGuiKey_GamepadLStickLeft) || ImGui::IsKeyDown(ImGuiKey_GamepadLStickRight);
}
static float held_for(void) {
    float longest = 0;
    const ImGuiKey keys[] = {ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickLeft, ImGuiKey_GamepadLStickRight};
    for (ImGuiKey key : keys)
        longest = ImGui::GetKeyData(key)->DownDuration > longest ? ImGui::GetKeyData(key)->DownDuration : longest;
    return longest;
}
static bool item_disabled(void) { return (GImGui->CurrentItemFlags & ImGuiItemFlags_Disabled) != 0; }
static bool item_focused(void) { return ImGui::IsItemFocused() && ImGui::GetIO().NavVisible; }

// The row a control sits on: as the pause menu's tiles, rough-cut, blue under the focus.
static void console_frame(ImDrawList *draw, ImVec2 at, ImVec2 end, bool focused, bool disabled) {
    rough_rect(draw, at, end, disabled ? IM_COL32(26, 26, 26, 160) : focused ? blue : IM_COL32(26, 26, 26, 235),
               (unsigned)ImGui::GetItemID() & 0xfff);
}
static void arrows(ImDrawList *draw, ImVec2 at, ImVec2 end, bool lit) {
    const float h = end.y - at.y, s = px(7), mid = at.y + h * .5f;
    const ImU32 colour = lit ? paper : muted;
    draw->AddTriangleFilled(ImVec2(at.x + px(16), mid), ImVec2(at.x + px(16) + s, mid - s), ImVec2(at.x + px(16) + s, mid + s), colour);
    draw->AddTriangleFilled(ImVec2(end.x - px(16), mid), ImVec2(end.x - px(16) - s, mid - s), ImVec2(end.x - px(16) - s, mid + s), colour);
}

// A tall row, its switch at the right end. Returns true when pressed (value flipped).
static bool toggle_row(const char *label, const char *hint, bool &value, bool available = true, const char *unavailable = k_not_yet) {
    ImGui::PushID(label);
    ImGui::BeginDisabled(!available);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x, height = px(54);
    const bool clicked = ImGui::Selectable("##toggle", false, ImGuiSelectableFlags_None, ImVec2(width, height));
    const bool focused = item_focused();
    const bool shown = available && !item_disabled();
    if (clicked)
        value = !value;
    if (focused)
        s_hint = hint;
    ImDrawList *draw = ImGui::GetWindowDrawList();
    const ImVec2 end(at.x + width, at.y + height);
    console_frame(draw, at, end, focused, !shown);
    const ImVec2 text = s_bold->CalcTextSizeA(px(17), FLT_MAX, 0, label);
    draw->PushClipRect(at, ImVec2(end.x - px(110), end.y), true);
    draw->AddText(s_bold, px(17), ImVec2(at.x + px(18), at.y + (height - text.y) * .5f), shown ? paper : muted, label);
    draw->PopClipRect();
    // What it is now on the right, as the pause menu's settings show it: blue, white under the focus.
    const char *state = available ? (value ? "ON" : "OFF") : unavailable;
    const ImVec2 size = s_bold->CalcTextSizeA(px(17), FLT_MAX, 0, state);
    const ImU32 state_ink = !shown ? muted : focused ? paper : value ? blue : muted;
    draw->AddText(s_bold, px(17), ImVec2(end.x - px(24) - size.x, at.y + (height - size.y) * .5f), state_ink, state);
    ImGui::EndDisabled();
    ImGui::PopID();
    return clicked;
}

// A tall row that cycles through `count` named options when pressed. Returns true when it changed `index`.
static bool choice_row(const char *label, const char *hint, int &index, const char *const *names, int count) {
    ImGui::PushID(label);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x, height = px(54);
    const bool clicked = ImGui::Selectable("##choice", false, ImGuiSelectableFlags_None, ImVec2(width, height));
    const bool focused = item_focused();
    if (clicked)
        index = (index + 1) % count;
    if (focused)
        s_hint = hint;
    ImDrawList *draw = ImGui::GetWindowDrawList();
    const ImVec2 end(at.x + width, at.y + height);
    console_frame(draw, at, end, focused, false);
    const ImVec2 text = s_bold->CalcTextSizeA(px(17), FLT_MAX, 0, label);
    draw->AddText(s_bold, px(17), ImVec2(at.x + px(18), at.y + (height - text.y) * .5f), paper, label);
    const char *state = names[index];
    const ImVec2 size = s_bold->CalcTextSizeA(px(17), FLT_MAX, 0, state);
    draw->AddText(s_bold, px(17), ImVec2(end.x - px(24) - size.x, at.y + (height - size.y) * .5f), focused ? paper : blue, state);
    ImGui::PopID();
    return clicked;
}

// A row ReSkate has and the PS4 not yet: greyed, "NOT YET" at its end.
static void not_yet(const char *label, const char *hint) {
    bool off = false;
    toggle_row(label, hint, off, false);
}

// The stepper behind a full screen slider: "< value >", left / right step it (held, it runs on after half a second and goes
// four times faster after 1.2 s), the bar under it shows where the value sits in its range.
template <class Value> static bool stepper(const char *id, Value *value, Value low, Value high, const char *format, double unit) {
    const float width = ImGui::CalcItemWidth(), height = px(46);
    ImGui::PushID(id);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##stepper", ImVec2(width, height), ImGuiButtonFlags_EnableNav);
    const bool focused = item_focused(), disabled = item_disabled();
    if (focused && s_pending_hint)
        s_hint = s_pending_hint;
    int direction = 0;
    if (focused && !disabled) {
        if (left_pressed(true))
            direction = -1;
        if (right_pressed(true))
            direction = 1;
        if (direction || sideways_held())
            ImGui::NavMoveRequestCancel();
    }
    bool changed = false;
    if (direction) {
        const double speed = held_for() > 1.2f ? 4.0 : 1.0, range = (double)high - (double)low;
        double next = (double)*value;
        if (unit > 0)
            next += direction * speed * unit;
        else if (std::is_integral<Value>::value)
            next += direction * speed * (range / 40.0 > 1.0 ? (double)(long long)(range / 40.0 + 0.5) : 1.0);
        else
            next += direction * speed * range / 40.0;
        next = next < (double)low ? (double)low : next > (double)high ? (double)high : next;
        const Value stepped = std::is_integral<Value>::value ? (Value)(next + (next >= 0 ? 0.5 : -0.5)) : (Value)next;
        if (stepped != *value) {
            *value = stepped;
            changed = true;
        }
    }
    ImDrawList *draw = ImGui::GetWindowDrawList();
    const ImVec2 end(at.x + width, at.y + height);
    console_frame(draw, at, end, focused, disabled);
    arrows(draw, at, end, focused);
    char text[96];
    snprintf(text, sizeof(text), format && *format ? format : (std::is_integral<Value>::value ? "%d" : "%.2f"), *value);
    const ImVec2 size = s_bold->CalcTextSizeA(px(17), FLT_MAX, 0, text);
    draw->AddText(s_bold, px(17), ImVec2(at.x + (width - size.x) * .5f, at.y + (height - size.y) * .5f - px(4)), disabled ? muted : paper, text);
    const float bar_left = at.x + px(48), bar_width = width - px(96);
    const double fraction = high > low ? ((double)*value - (double)low) / ((double)high - (double)low) : 0.0;
    const int ticks = 20;
    const float tick = bar_width / ticks;
    for (int i = 0; i < ticks; ++i) {
        const bool lit = (i + 0.5) / ticks <= fraction;
        draw->AddRectFilled(ImVec2(bar_left + tick * i + px(1), end.y - px(10)), ImVec2(bar_left + tick * (i + 1) - px(1), end.y - px(6)),
                            lit ? (focused ? paper : blue) : IM_COL32(255, 255, 255, 40));
    }
    ImGui::PopID();
    return changed;
}
static bool slider_float(const char *id, float *value, float low, float high, const char *format, double unit = 0) {
    return stepper(id, value, low, high, format, unit);
}
static bool slider_int(const char *id, int *value, int low, int high, const char *format) { return stepper(id, value, low, high, format, 1); }

// A label in its column, then the control beside it (ReSkate's field()).
static void field(const char *label, const char *hint = nullptr) {
    s_pending_hint = hint;
    const float start = ImGui::GetCursorPosX(), y = ImGui::GetCursorPosY();
    ImGui::SetCursorPosY(y + px(13));
    ImGui::TextUnformatted(label);
    ImGui::SameLine(start + px(300));
    ImGui::SetCursorPosY(y);
    ImGui::SetNextItemWidth(-FLT_MIN);
}

static void info_row(const char *label, const char *value) {
    const float start = ImGui::GetCursorPosX();
    ImGui::PushStyleColor(ImGuiCol_Text, muted);
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
    ImGui::SameLine(start + px(300));
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(value);
    ImGui::PopTextWrapPos();
}

static void note(const char *text) {
    ImGui::PushStyleColor(ImGuiCol_Text, muted);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

static void warn(const char *text) {
    ImGui::PushStyleColor(ImGuiCol_Text, warning);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

// One row of equal tiles as the pause menu's buttons, blue under the focus, white for the one that is on. Returns the one pressed.
struct RowButton {
    const char *label;
    bool enabled;
    bool on;
    const char *hint;
};
static int button_row(const char *id, const RowButton *buttons, int count) {
    int pressed = -1;
    ImGui::PushID(id);
    const float gap = px(10), height = px(50);
    const float width = (ImGui::GetContentRegionAvail().x - gap * (float)(count - 1)) / (float)count;
    ImDrawList *draw = ImGui::GetWindowDrawList();
    for (int i = 0; i < count; i++) {
        const RowButton &button = buttons[i];
        if (i)
            ImGui::SameLine(0, gap);
        ImGui::PushID(i);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::BeginDisabled(!button.enabled);
        if (ImGui::InvisibleButton("##button", ImVec2(width, height), ImGuiButtonFlags_EnableNav))
            pressed = i;
        const bool enabled = button.enabled && !item_disabled();
        ImGui::EndDisabled();
        const bool lit = enabled && item_focused();
        if (lit && button.hint)
            s_hint = button.hint;
        const ImVec2 end(at.x + width, at.y + height);
        const ImU32 fill = lit ? blue : button.on ? paper : enabled ? IM_COL32(26, 26, 26, 235) : IM_COL32(26, 26, 26, 140);
        rough_rect(draw, at, end, fill, (unsigned)ImGui::GetItemID() & 0xfff);
        const char *shown_end = ImGui::FindRenderedTextEnd(button.label);
        const ImVec2 size = s_bold->CalcTextSizeA(px(16), FLT_MAX, 0, button.label, shown_end);
        draw->PushClipRect(at, end, true);
        const float x = (width - size.x) * .5f > px(10) ? (width - size.x) * .5f : px(10);
        draw->AddText(s_bold, px(16), ImVec2(at.x + x, at.y + (height - size.y) * .5f), !enabled ? muted : button.on && !lit ? black : paper,
                      button.label, shown_end);
        draw->PopClipRect();
        ImGui::PopID();
    }
    ImGui::PopID();
    return pressed;
}
static bool primary_button(const char *label, bool enabled = true, const char *hint = nullptr) {
    const RowButton button = {label, enabled, false, hint};
    return button_row(label, &button, 1) == 0;
}

// A row of a list (a map, a challenge): its name, something about it at the right end.
static bool list_row(const char *id, const char *text, const char *side, bool current, bool enabled) {
    ImGui::PushID(id);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x, height = px(48);
    ImGui::BeginDisabled(!enabled);
    const bool clicked = ImGui::InvisibleButton("##row", ImVec2(width, height), ImGuiButtonFlags_EnableNav);
    ImGui::EndDisabled();
    // Off screen: the button stays (D-pad reaches it), nothing is drawn. Drawing every row of the full challenge list
    // ran the draw list's allocation out and crashed the plugin (console 2026-11-01).
    if (!ImGui::IsItemVisible()) {
        ImGui::PopID();
        return clicked && enabled;
    }
    const bool lit = enabled && item_focused();
    ImDrawList *draw = ImGui::GetWindowDrawList();
    const ImVec2 end(at.x + width, at.y + height);
    rough_rect(draw, at, end, lit ? blue : current ? paper : IM_COL32(26, 26, 26, 200), (unsigned)ImGui::GetItemID() & 0xfff);
    const ImU32 text_ink = lit ? paper : current ? black : enabled ? paper : muted;
    const ImVec2 side_size = s_body->CalcTextSizeA(px(15), FLT_MAX, 0, side);
    draw->PushClipRect(at, ImVec2(end.x - side_size.x - px(36), end.y), true);
    draw->AddText(s_bold, px(17), ImVec2(at.x + px(18), at.y + (height - px(17)) * .5f), text_ink, text);
    draw->PopClipRect();
    draw->AddText(s_body, px(15), ImVec2(end.x - side_size.x - px(18), at.y + (height - side_size.y) * .5f),
                  lit ? paper : current ? IM_COL32(40, 40, 40, 255) : muted, side);
    ImGui::PopID();
    return clicked && enabled;
}

// Full screen a card is a group, not a child window: its controls can always be reached by the D-pad.
static void begin_card(const char *title, const char *subtitle) {
    ImGui::PushID(title);
    ImGui::BeginGroup();
    ImGui::Dummy(ImVec2(0, px(2)));
    if (title) {
        ImGui::PushFont(s_bold, px(22));
        ImGui::TextUnformatted(title);
        ImGui::PopFont();
        if (subtitle && subtitle[0]) {
            ImGui::SameLine(0, px(10));
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + px(4));
            ImGui::PushStyleColor(ImGuiCol_Text, muted);
            ImGui::TextUnformatted(subtitle);
            ImGui::PopStyleColor();
        }
        ImGui::Dummy(ImVec2(0, px(4)));
    }
}

static void end_card(void) {
    ImGui::Dummy(ImVec2(0, px(10)));
    ImGui::EndGroup();
    ImGui::PopID();
    ImGui::Dummy(ImVec2(0, px(8)));
}

// A switch kept in RS_CONFIG (saved to menu.ini by cfg_set).
static bool cfg_toggle(const char *label, const char *hint, const char *key) {
    bool on = cfg_enabled(key) != 0;
    if (!toggle_row(label, hint, on))
        return false;
    cfg_set(key, on ? 1 : 0);
    return true;
}

// The right stick scrolls the window it is called in, and so does an up / down press that had nowhere to go (above the first
// control or below the last: a card's title, an info line, a greyed row the focus cannot land on). ReSkate's pad_scroll.
static void pad_scroll(void) {
    static ImGuiID pressed_on;
    static int pressed_frame = -10, pressed_dir;
    const int frame = ImGui::GetFrameCount();
    if (pressed_frame == frame - 1 && pressed_dir && GImGui->NavId == pressed_on && !ImGui::IsAnyItemActive())
        ImGui::SetScrollY(ImGui::GetScrollY() + pressed_dir * px(220));
    pressed_dir = 0;
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadDown, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadLStickDown, false))
        pressed_dir = 1;
    else if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadUp, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadLStickUp, false))
        pressed_dir = -1;
    pressed_on = GImGui->NavId, pressed_frame = frame;
    const float stick = g_pad.getRightStickY(0);
    // Gentle near the middle, about a page a second at full tilt, and the same at any frame rate.
    if (stick > 0.05f || stick < -0.05f)
        ImGui::SetScrollY(ImGui::GetScrollY() + stick * (stick < 0.f ? -stick : stick) * px(650) * ImGui::GetIO().DeltaTime);
}

// The page's row of tabs as the pause menu's: rough tiles, the open one white with the game's blue line under it, L2 and R2 at the
// ends (they step through them). The tab's body follows in its own scrolling region, closed by end_tabs().
static int s_forced_tab = -1; // the pause-menu page picks the section itself (debug_ui_pause_page): no tab row is drawn

static int category_tabs(const char *const *labels, int count) {
    if (s_forced_tab >= 0) {
        const int forced = s_forced_tab < count ? s_forced_tab : 0;
        s_tabbed = 1;
        ImGui::PushID(forced);
        ImGui::BeginChild("tab", ImVec2(0, ImGui::GetContentRegionAvail().y), ImGuiChildFlags_NavFlattened);
        return forced;
    }
    int &sel = s_tabs[s_page];
    if (sel < 0 || sel >= count)
        sel = 0;
    const int was = sel;
    if (!ImGui::IsAnyItemActive()) {
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadL2, false))
            sel = (sel + count - 1) % count;
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadR2, false))
            sel = (sel + 1) % count;
    }
    if (sel != was)
        s_tab_focus = 1;
    ImDrawList *draw = ImGui::GetWindowDrawList();
    // In the pause menu's own units (hub_page.cpp: 4K pixels), as ReSkate draws them on a 1080-line screen.
    const float u = s_ui / 2.6f;
    const float height = 84 * u, size = 44 * u;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    float x = start.x;
    x += keycap(draw, u * 2.2f, ImVec2(x, start.y + 20 * u), "L2", "") + 4 * u;
    for (int i = 0; i < count; i++) {
        const float width = s_bold->CalcTextSizeA(size, FLT_MAX, 0, labels[i]).x + 56 * u;
        ImGui::SetCursorScreenPos(ImVec2(x, start.y));
        ImGui::PushID(i);
        // No ImGuiButtonFlags_EnableNav: the D-pad never leaves the body for this row (up from the body's first control used
        // to land here, which read as being thrown back into the section). L2 / R2 step the sections, as the footer says.
        if (ImGui::InvisibleButton("##section", ImVec2(width, height)))
            sel = i;
        const bool lit = ImGui::IsItemHovered() || item_focused(); // a mouse pointer is the only hover there is
        const unsigned seed = (unsigned)ImGui::GetItemID();
        ImGui::PopID();
        const bool on = sel == i;
        const ImVec2 p(x, start.y), q(x + width, start.y + height);
        rough_rect(draw, p, q, lit && !on ? blue : on ? paper : IM_COL32(26, 26, 26, 200), seed & 0xfff);
        draw->AddText(s_bold, size, ImVec2(p.x + 28 * u, p.y + (height - size) * .5f), on ? black : paper, labels[i]);
        if (on)
            draw->AddRectFilled(ImVec2(p.x + 6 * u, q.y + 4 * u), ImVec2(q.x - 6 * u, q.y + 14 * u), blue, 5 * u);
        x = q.x + 20 * u;
    }
    keycap(draw, u * 2.2f, ImVec2(x, start.y + 20 * u), "R2", "");
    ImGui::SetCursorScreenPos(ImVec2(start.x, start.y + (84 + 64) * u));
    s_tabbed = 1;
    ImGui::PushID(sel);
    ImGui::BeginChild("tab", ImVec2(0, ImGui::GetContentRegionAvail().y), ImGuiChildFlags_NavFlattened);
    return sel;
}

static void end_tabs(void) {
    pad_scroll();
    ImGui::EndChild();
    ImGui::PopID();
}

// ---------------------------------------------------------------- pages

// A HOME tile in the pause menu's look: its name at the top, what it is now (ON, OFF) or the page it opens under it.
static bool home_tile(const char *id, const char *name, const char *value, ImVec2 size, bool enabled, bool on, const char *hint,
                      bool big_value = true) {
    ImGui::BeginDisabled(!enabled);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, size, ImGuiButtonFlags_EnableNav);
    const bool focused = item_focused();
    const unsigned seed = (unsigned)ImGui::GetItemID() & 0xfff;
    ImGui::EndDisabled();
    if (focused)
        s_hint = hint;
    ImDrawList *draw = ImGui::GetWindowDrawList();
    const ImVec2 end(at.x + size.x, at.y + size.y);
    const bool lit = enabled && focused;
    rough_rect(draw, at, end, lit ? blue : enabled ? IM_COL32(26, 26, 26, 235) : IM_COL32(26, 26, 26, 140), seed);
    draw->PushClipRect(at, end, true);
    draw->AddText(s_bold, px(14), ImVec2(at.x + px(18), at.y + px(14)), lit ? paper : muted, name);
    const float value_size = big_value ? px(24) : px(15);
    const ImU32 value_ink = !enabled ? muted : lit ? paper : on ? blue : paper;
    draw->AddText(big_value ? s_bold : s_body, value_size, ImVec2(at.x + px(18), end.y - px(16) - value_size), value_ink, value, nullptr,
                  size.x - px(36));
    draw->PopClipRect();
    return enabled && pressed;
}

static void heading(const char *text) {
    ImGui::PushFont(s_bold, px(22));
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, px(2)));
}

static void draw_home_page(void) {
    const float gap = px(12);
    const int columns = 5;
    const float width = (ImGui::GetContentRegionAvail().x - gap * (columns - 1)) / columns;
    const float left = ImGui::GetCursorPosX();
    auto place = [&](int column) { ImGui::SameLine(left + (width + gap) * (float)column); };
    const ImVec2 size(width, px(96));

    // ---- the switches people reach for while skating
    heading("QUICK");
    const int tod = rs_time_of_day();
    if (home_tile("##time", "TIME OF DAY", k_times[tod], size, rs_time_of_day_available() != 0, tod != 0,
                  "Press Cross to change the time of day. Default follows the level's own."))
        rs_time_of_day_set((tod + 1) % 8);
    place(1);
    const bool noclip = rs_skater_noclip() != 0;
    if (home_tile("##noclip", "NOCLIP", noclip ? "ON" : "OFF", size, true, noclip, "Fly with the normal player camera, through anything."))
        rs_skater_set_noclip(noclip ? 0 : 1);
    place(2);
    const bool no_bail = rs_skater_no_bail() != 0;
    if (home_tile("##no-bail", "NO BAIL", no_bail ? "ON" : "OFF", size, rs_skater_no_bail_ready() != 0, no_bail, "Never wipe out."))
        rs_skater_set_no_bail(no_bail ? 0 : 1);
    place(3);
    const bool hud_hidden = rs_skater_hud_hidden() != 0;
    if (home_tile("##hide-hud", "HIDE HUD", hud_hidden ? "ON" : "OFF", size, true, hud_hidden, "Hide the game's interface. The menu stays."))
        rs_skater_set_hud_hidden(hud_hidden ? 0 : 1);
    place(4);
    RsFirstPersonStatus fp = {};
    rs_first_person_fill_status(&fp);
    const bool first_person = rs_first_person() != 0;
    if (home_tile("##first-person", "FIRST PERSON", first_person ? "ON" : "OFF", size, fp.allowed != 0, first_person,
                  "See it through your skater's eyes."))
        rs_first_person_set(first_person ? 0 : 1);
    ImGui::Dummy(ImVec2(0, gap - ImGui::GetStyle().ItemSpacing.y));
    const bool freecam = rs_freecam_requested() != 0;
    if (home_tile("##freecam", "FREECAM", freecam ? "ON" : "OFF", size, true, freecam, "Leave your skater and fly the camera."))
        rs_freecam_request(freecam ? 0 : 1);
    ImGui::Dummy(ImVec2(0, px(18)));

    // ---- the rest of the menu
    heading("GO TO");
    const int state = online_state();
    // Kept enabled while offline (ReSkate greys it): the Online switch that brings it back is on that page.
    const char *session = !cfg_enabled("online")        ? "Offline: no multiplayer"
                          : state == ONLINE_IN_SESSION ? "In a session"
                                                       : "Sessions on OrbiSkateBackend";
    if (home_tile("##go-online", "ONLINE", session, ImVec2(width * 2 + gap, size.y), true, state == ONLINE_IN_SESSION,
                  "Go online or offline, create or leave a session.", false))
        open_page(PAGE_ONLINE);
    place(2);
    if (home_tile("##go-map", "MAP", "Travel, parks, time and weather", size, true, false, "Pick a map and load it.", false))
        open_page(PAGE_MAP);
    place(3);
    if (home_tile("##go-addons", "ADDONS", "Music", size, true, false, "What OrbiSkate adds to skate.", false))
        open_page(PAGE_ADDONS), s_tabs[PAGE_ADDONS] = 0;
    place(4);
    if (home_tile("##go-music", "MUSIC", "Now playing, queue, sources", size, true, false, "Your music in the game's player.", false))
        open_page(PAGE_ADDONS), s_tabs[PAGE_ADDONS] = 1;
    ImGui::Dummy(ImVec2(0, gap - ImGui::GetStyle().ItemSpacing.y));
    if (home_tile("##go-skater", "SKATER", "Freecam, first person, cheats", size, true, false,
                  "The free camera, first person, noclip and the boosts.", false))
        open_page(PAGE_SKATER);
    place(1);
    if (home_tile("##go-sandbox", "SANDBOX", "Tuning, practice, HUD", size, true, false, "Tune the game's feel and drill your lines.", false))
        open_page(PAGE_SANDBOX);
    place(2);
    if (home_tile("##go-build", "BUILD", "Park editor, park mods", size, true, false, "Make the park yours.", false))
        open_page(PAGE_BUILD);
    place(3);
    if (home_tile("##go-mods", "MODS", "Yours and the official ones", size, true, false, "The mods the game has loaded.", false))
        open_page(PAGE_MODS);
    place(4);
    if (home_tile("##go-settings", "SETTINGS", "Controls, screen, performance", size, true, false,
                  "How the menu looks, the frame rate, the game's switches.", false))
        open_page(PAGE_SETTINGS);
    ImGui::Dummy(ImVec2(0, px(18)));

    // The build and its update state: the plugin checks dist/updates.txt of the main repository at start and downloads a
    // newer .prx in the background (features/update/), which the next start of the game runs.
    heading("VERSION");
    const int update_st = update_state();
    char version[96];
    // A newer build has a number worth reading: "v0.1.0 - v0.2.0 available" tells more than "update available".
    if ((update_st == UPDATE_AVAILABLE || update_st == UPDATE_STAGED) && update_latest()[0])
        snprintf(version, sizeof(version), "v%s - v%s %s", update_version(), update_latest(),
                 update_st == UPDATE_STAGED ? "downloaded" : "available");
    else
        snprintf(version, sizeof(version), "v%s - %s", update_version(), update_state_text());
    if (home_tile("##update", "ORBISKATE", version, ImVec2(width * 2 + gap, size.y), true,
                  update_st == UPDATE_AVAILABLE || update_st == UPDATE_STAGED,
                  "Cross checks for a new build now. One that is downloaded is in place for the next start of the game; the "
                  "previous build is kept as orbiskate.prx.bak.",
                  false))
        update_request_check();
    // Quitting from here clears the Discord status first (features/discord/); the PS button's Close leaves it up 20 min.
    // Two presses: the first one only arms it, for 3 s.
    place(2);
    static double s_quit_armed = -10;
    const bool armed = ImGui::GetTime() - s_quit_armed < 3;
    if (home_tile("##quit", "QUIT GAME", armed ? "Press Cross again to quit" : "Clears the Discord status, then closes skate.",
                  ImVec2(width * 3 + gap * 2, size.y), true, armed, "Closes the game. Unsaved progress is lost.", false)) {
        if (armed)
            discord_quit();
        else
            s_quit_armed = ImGui::GetTime();
    }
}

// ReSkate's multiplayer pages (Extension/UI/Overlay/multiplayer_lobbies.cpp, multiplayer_menu.cpp host_page,
// multiplayer_session.cpp session_page) on one page: the session we are in and its players, or the host form and the browser.
// Text (name, passwords) comes from the system keyboard (features/online/ime.c).
enum ImeTarget { IME_FOR_NONE, IME_FOR_NAME, IME_FOR_PASSWORD, IME_FOR_JOIN, IME_FOR_CODE, IME_FOR_CODE_PASSWORD,
                 IME_FOR_CONSOLE, IME_FOR_ITEMS,
                 IME_FOR_RIP, // IME_FOR_RIP + i: s_rip_edit[i]
                 IME_FOR_CHALLENGE_SEARCH = IME_FOR_RIP + 3, IME_FOR_MISSION_SEARCH, IME_FOR_SET_NAME,
                 IME_FOR_MODS_SEARCH };
static float s_set_radius;                  // BUILD > PARK EDITOR: the radius SAVE SET asked with, kept while the keyboard is up
static char s_challenge_search[65], s_mission_search[65]; // PROGRESS search fields (system keyboard)
static char s_mods_search[65];                            // MODS > GET MODS search field
static int s_rip_edit[3], s_rip_loaded; // RIP score card: score, cap, level; seeded once from the save
static bool s_console_busy;              // the last typed command was refused: one is still waiting for the game thread
static char s_item_search[65];           // SKATER > OUTFIT > ITEM BROWSER
static int s_ime_for;
static char s_host_name[49] = "OrbiSkate", s_host_pass[65];
static int s_host_capacity = 8;
static bool s_host_locked;
static bool s_host_name_typed; // the player typed a name: the account's default stops following
static uint32_t s_join_id; // the locked session the password is for
static bool s_hide_full, s_hide_locked;
static int s_map_filter, s_sort; // 0 every map; sort: most players, name, map
static int s_kick_armed = -1;    // slot whose kick waits for a second press
static int s_ban_armed = -1;     // same for the ban (Square)
static bool s_fav_only, s_my_map_only;
static char s_join_code[8];      // typed on "JOIN WITH A CODE"
static int s_invite_join;        // the follow-up below is for an invite JOIN (session id in s_join_id), not a code
static int s_code_join;          // 0 idle, 1 code join sent, 2 seen joining: a wrong_password answer then asks for the password

static void wipe(char *text, size_t size) {
    volatile char *p = text;
    while (size--)
        *p++ = 0;
}

static void open_keyboard(int target, const char *title, const char *text, int max_len) {
    if (ime_open(title, text, max_len))
        s_ime_for = target;
    else
        s_ime_for = -1; // shown once as a warning, see draw_online_page
}

// 1 while a menu page waits on the system keyboard (its Circle cancels the keyboard, not the pause menu).
extern "C" int debug_ui_typing(void) { return s_ime_for > IME_FOR_NONE; }

// The keyboard's result goes where it was opened for. Returns true while the keyboard is up.
static bool keyboard_running(void) {
    if (s_ime_for <= IME_FOR_NONE)
        return false;
    char text[65];
    const int r = ime_poll(text, sizeof(text));
    if (r == IME_RUNNING)
        return true;
    if (r == IME_DONE) {
        if (s_ime_for == IME_FOR_NAME && text[0])
            snprintf(s_host_name, sizeof(s_host_name), "%s", text), s_host_name_typed = true;
        else if (s_ime_for == IME_FOR_PASSWORD)
            snprintf(s_host_pass, sizeof(s_host_pass), "%s", text);
        else if (s_ime_for == IME_FOR_JOIN && text[0])
            online_request_join(s_join_id, text);
        else if (s_ime_for == IME_FOR_CODE) {
            snprintf(s_join_code, sizeof(s_join_code), "%.6s", text);
            for (char *c = s_join_code; *c; c++)
                if (*c >= 'a' && *c <= 'z')
                    *c = (char)(*c - 'a' + 'A');
        } else if (s_ime_for == IME_FOR_CODE_PASSWORD && text[0])
            s_code_join = online_request_join_code(s_join_code, text) ? 1 : 0;
        else if (s_ime_for == IME_FOR_CONSOLE)
            s_console_busy = text[0] && !console_submit(text);
        else if (s_ime_for == IME_FOR_ITEMS)
            snprintf(s_item_search, sizeof(s_item_search), "%s", text);
        else if (s_ime_for >= IME_FOR_RIP && s_ime_for < IME_FOR_RIP + 3 && text[0] >= '0' && text[0] <= '9') {
            static const long k_low[3] = {0, 1, 1}, k_high[3] = {1000000000, 1000000000, 10000}; // the rip_score table's bounds
            const int i = s_ime_for - IME_FOR_RIP;
            const long v = strtol(text, nullptr, 10);
            s_rip_edit[i] = (int)(v < k_low[i] ? k_low[i] : v > k_high[i] ? k_high[i] : v);
        } else if (s_ime_for == IME_FOR_CHALLENGE_SEARCH)
            snprintf(s_challenge_search, sizeof(s_challenge_search), "%s", text);
        else if (s_ime_for == IME_FOR_MISSION_SEARCH)
            snprintf(s_mission_search, sizeof(s_mission_search), "%s", text);
        else if (s_ime_for == IME_FOR_MODS_SEARCH)
            snprintf(s_mods_search, sizeof(s_mods_search), "%s", text);
        else if (s_ime_for == IME_FOR_SET_NAME && text[0])
            park_editor_request_set(PARK_EDIT_SET_SAVE, text, s_set_radius);
    }
    wipe(text, sizeof(text));
    s_ime_for = IME_FOR_NONE;
    return false;
}

static const char *error_text(const char *code) {
    if (!code)
        return nullptr;
    if (!strcmp(code, "wrong_password"))
        return "Wrong password.";
    if (!strcmp(code, "session_full"))
        return "That session is full.";
    if (!strcmp(code, "kicked"))
        return "The host removed you from that session.";
    if (!strcmp(code, "banned_from_session"))
        return "The host banned you from that session.";
    if (!strcmp(code, "no_session"))
        return "No open session has that code, or it is no longer open.";
    if (!strcmp(code, "bad_session"))
        return "The server refused the session settings.";
    if (!strcmp(code, "name_not_allowed"))
        return "That name is not allowed. Pick another one.";
    if (!strcmp(code, "server_full"))
        return "The server has no room for another session.";
    if (!strcmp(code, "not_host"))
        return "Only the host can do that.";
    if (!strcmp(code, "not_member"))
        return "Join a session first.";
    if (!strcmp(code, "not_friend"))
        return "You can only invite your friends.";
    if (!strcmp(code, "already_in"))
        return "That player is already in your session.";
    if (!strcmp(code, "rate_limited"))
        return "Too many invites, wait a moment.";
    return code;
}

// FRIENDS list, refreshed while a page that shows it is open.
static void friends_poll(void) {
    static double s_friends_at = -100.0;
    if (ImGui::GetTime() - s_friends_at > 10.0) {
        online_request_friends();
        s_friends_at = ImGui::GetTime();
    }
}

// STATUS > FRIENDS (linked only): friends with REMOVE, incoming requests with ACCEPT / DECLINE, sent ones with CANCEL.
static void draw_friends_card(void) {
    friends_poll();
    OnlineFriend list[ONLINE_FRIENDS_MAX];
    const int n = online_friends(list, ONLINE_FRIENDS_MAX);
    begin_card("FRIENDS", "Add players from SESSION > PLAYERS");
    if (n == 0)
        note("No friend yet.");
    if (online_state() == ONLINE_IN_SESSION)
        if (const char *e = error_text(online_last_error()))
            warn(e);
    for (int i = 0; i < n; i++) {
        const OnlineFriend &f = list[i];
        char id[24];
        snprintf(id, sizeof(id), "friend%u", f.id);
        const char *who = f.name[0] ? f.name : "Player";
        if (f.status == ONLINE_FRIEND_INCOMING) {
            info_row(who, "wants to be your friend");
            const RowButton b[2] = {{"ACCEPT", true, false, "Become friends."}, {"DECLINE", true, false, "Refuse the request."}};
            const int p = button_row(id, b, 2);
            if (p == 0)
                online_request_friend_add(f.id);
            if (p == 1)
                online_request_friend_remove(f.id);
        } else {
            info_row(who, f.status == ONLINE_FRIEND_YES ? "friend" : "request sent");
            const bool invitable = f.status == ONLINE_FRIEND_YES && online_state() == ONLINE_IN_SESSION;
            const RowButton b[2] = {{f.status == ONLINE_FRIEND_YES ? "REMOVE" : "CANCEL REQUEST", true, false, nullptr},
                                    {"INVITE", true, false, "Invite this friend to your session."}};
            const int p = button_row(id, b, invitable ? 2 : 1);
            if (p == 0)
                online_request_friend_remove(f.id);
            if (p == 1)
                online_request_invite(f.id);
        }
    }
    end_card();
}

// STATUS > YOUR TAG: only for a content creator's account. Colour stepper over presets, hide switch.
static void draw_tag_card(void) {
    char tag[16], color[8];
    int hidden = 0;
    if (!online_my_tag(tag, color, &hidden))
        return;
    static const struct { const char *name, *rgb; } k_presets[] = {
        {"Default", ""},       {"Gold", "FFC83C"},  {"Red", "FF6464"},  {"Orange", "FF9A3C"},
        {"Green", "7BE08A"},   {"Blue", "5EC8FF"},  {"Violet", "B478FF"}, {"Pink", "FF74C6"}};
    const int count = (int)(sizeof(k_presets) / sizeof(k_presets[0]));
    int cur = 0;
    for (int i = 0; i < count; i++)
        if (!strcasecmp(k_presets[i].rgb, color))
            cur = i;
    begin_card("YOUR TAG", "Content creator badge");
    info_row("Colour", k_presets[cur].name);
    const RowButton b[2] = {{"< PREVIOUS", true, false, "Previous colour."}, {"NEXT >", true, false, "Next colour."}};
    const int p = button_row("tag-colour", b, 2);
    if (p >= 0)
        online_request_my_tag(k_presets[(cur + (p ? 1 : count - 1)) % count].rgb, hidden);
    bool hide = hidden != 0;
    if (toggle_row("Hide my badge", "Other players see you without the content creator badge.", hide))
        online_request_my_tag(color, hide);
    end_card();
}

static void draw_session_card(int state) {
    OnlineSession cur;
    const bool in = online_current(&cur) != 0;
    OnlineMember members[ONLINE_MEMBERS_MAX];
    const int count = in ? online_members(members, ONLINE_MEMBERS_MAX) : 0;
    const int me = online_slot();
    bool hosting = false;
    for (int i = 0; i < count; i++)
        if (members[i].slot == me && members[i].host)
            hosting = true;
    begin_card("SESSION", in && cur.name[0] ? cur.name : "OrbiSkateBackend");
    if (state == ONLINE_JOINING) {
        note("Joining...");
        end_card();
        return;
    }
    char text[64];
    info_row("You are", hosting ? "Host" : "Guest");
    info_row("Map", cur.map[0] ? cur.map : "Any map");
    snprintf(text, sizeof(text), "%d / %d", count, cur.capacity);
    info_row("Players", text);
    info_row("Password", cur.locked ? "Required" : "None");
    if (hosting && cur.code[0])
        info_row("Join code", cur.code);
    if (const char *e = error_text(online_last_error()))
        warn(e);
    const RowButton buttons[2] = {{"LEAVE SESSION", true, false, hosting ? "Leave; the next player becomes the host." : "Leave the session."},
                                  {"CLOSE SESSION", hosting, false, "End the session for everyone."}};
    const int pressed = button_row("session-actions", buttons, hosting ? 2 : 1);
    if (pressed == 0)
        online_request_leave();
    if (pressed == 1)
        online_request_close();
    end_card();

    // ReSkate's PLAYERS list (session_page): the host first, then by slot; the host kicks with Cross, twice.
    static double s_members_at = -100.0;
    if (ImGui::GetTime() - s_members_at > 5.0) {
        online_request_members();
        s_members_at = ImGui::GetTime();
    }
    friends_poll();
    OnlineFriend friends[ONLINE_FRIENDS_MAX];
    const int friend_count = online_friends(friends, ONLINE_FRIENDS_MAX);
    begin_card("SESSION PLAYERS", text);
    if (count == 0)
        note("Loading the players...");
    for (int i = 0; i < count; i++) {
        const OnlineMember &m = members[i];
        const bool self = m.slot == me, can_kick = hosting && !self && !m.host;
        char id[24], side[80];
        snprintf(id, sizeof(id), "member%d", m.slot);
        snprintf(side, sizeof(side), "%s%s%s", m.host ? "HOST" : "", self ? (m.host ? "  YOU" : "YOU") : "",
                 !m.connected ? "  connecting"
                 : can_kick   ? (s_kick_armed == m.slot ? "  Cross again: kick" : s_ban_armed == m.slot ? "  Square again: ban" : "  Cross: kick  Square: ban")
                              : "");
        if (list_row(id, m.name[0] ? m.name : "Player", side, self, can_kick)) {
            s_ban_armed = -1;
            if (s_kick_armed == m.slot) {
                online_request_kick(m.slot);
                s_kick_armed = -1;
            } else {
                s_kick_armed = m.slot;
            }
        }
        if (can_kick && item_focused() && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false)) {
            s_kick_armed = -1;
            if (s_ban_armed == m.slot) {
                online_request_ban(m.slot);
                s_ban_armed = -1;
            } else {
                s_ban_armed = m.slot;
            }
        }
        if (!self && m.account_id) { // friend button: ADD / ACCEPT / CANCEL REQUEST / REMOVE by the cached status
            int status = -1;
            for (int j = 0; j < friend_count; j++)
                if (friends[j].id == m.account_id)
                    status = friends[j].status;
            const char *label = status < 0 ? "ADD FRIEND" : status == ONLINE_FRIEND_INCOMING ? "ACCEPT FRIEND"
                                : status == ONLINE_FRIEND_OUTGOING ? "CANCEL FRIEND REQUEST" : "REMOVE FRIEND";
            const RowButton b = {label, true, false, nullptr};
            char bid[24];
            snprintf(bid, sizeof(bid), "fr%d", m.slot);
            if (button_row(bid, &b, 1) == 0) {
                if (status < 0 || status == ONLINE_FRIEND_INCOMING)
                    online_request_friend_add(m.account_id);
                else
                    online_request_friend_remove(m.account_id);
            }
        }
    }
    if (hosting)
        note("A kicked player cannot join this session again. A banned one is listed below and can be allowed back.");
    end_card();

    if (hosting) { // the host's BANS list: Cross lifts a ban
        static double s_bans_at = -100.0;
        if (ImGui::GetTime() - s_bans_at > 10.0) {
            online_request_bans();
            s_bans_at = ImGui::GetTime();
        }
        OnlineBan bans[ONLINE_BANS_MAX];
        const int ban_count = online_bans(bans, ONLINE_BANS_MAX);
        begin_card("BANS", nullptr);
        if (ban_count == 0)
            note("No banned player.");
        for (int i = 0; i < ban_count; i++) {
            char id[24];
            snprintf(id, sizeof(id), "ban%u", bans[i].account_id);
            if (list_row(id, bans[i].name[0] ? bans[i].name : "Player", "Cross: unban", false, true))
                online_request_unban(bans[i].account_id);
        }
        end_card();
    }
}

static void draw_host_card(int state) {
    begin_card("HOST A SESSION", nullptr);
    if (!s_host_name_typed && online_account_name()[0])
        snprintf(s_host_name, sizeof(s_host_name), "%s's session", online_account_name());
    const bool editable = state != ONLINE_JOINING && state != ONLINE_CONNECTING;
    field("Name", "Cross opens the keyboard.");
    if (list_row("host-name", s_host_name, "Cross: edit", false, editable))
        open_keyboard(IME_FOR_NAME, "Session name", s_host_name, 48);
    field("Player limit", "Includes you.");
    slider_int("##host-capacity", &s_host_capacity, 2, ONLINE_MEMBERS_MAX, "%d players");
    // The session's map is the one we are on (published again by session_map.c whenever the host changes map).
    const int here = session_map_here();
    const char *map = here >= 0 ? travel_destination_name(here) : "";
    info_row("Map", here >= 0 ? map : "Unknown (not on a travel map)");
    toggle_row("Require password", "Players must enter a password to join.", s_host_locked, editable);
    if (s_host_locked) {
        char stars[65];
        const size_t len = strlen(s_host_pass);
        memset(stars, '*', len);
        stars[len] = 0;
        field("Password", "Cross opens the keyboard.");
        if (list_row("host-pass", len ? stars : "(none)", "Cross: edit", false, editable))
            open_keyboard(IME_FOR_PASSWORD, "Session password", "", 64);
    }
    end_card();
    const bool custom = here >= travel_custom_first(); // not playable online yet (session_map_allows_travel)
    const bool ready = editable && !custom && s_host_name[0] && (!s_host_locked || s_host_pass[0]);
    if (primary_button("CREATE SESSION", ready, "Host this session on OrbiSkateBackend.")) {
        online_request_create(s_host_name, s_host_capacity, map, s_host_locked ? s_host_pass : "");
        s_kick_armed = s_ban_armed = -1;
    }
    if (custom)
        note("Custom maps are not available online. Travel to a game map to host.");
    else if (s_host_locked && !s_host_pass[0])
        note("Enter a password or turn off Require password.");
}

static void draw_browser_card(int state) {
    // The catalog, as ReSkate's lobby list: refreshed on opening and every 5 s; filters and sort as its toolbar.
    static double s_listed_at = -100.0;
    if (ImGui::GetTime() - s_listed_at > 5.0) {
        online_request_list();
        s_listed_at = ImGui::GetTime();
    }
    OnlineSession list[ONLINE_LIST_MAX];
    int refreshing = 0;
    const int count = online_sessions(list, ONLINE_LIST_MAX, &refreshing);
    // The maps the listed sessions are on, for the map filter (first seen first).
    const char *maps[ONLINE_LIST_MAX];
    int map_count = 0;
    for (int i = 0; i < count; i++) {
        if (!list[i].map[0])
            continue;
        int seen = 0;
        for (int j = 0; j < map_count && !seen; j++)
            seen = !strcmp(maps[j], list[i].map);
        if (!seen)
            maps[map_count++] = list[i].map;
    }
    s_map_filter = s_map_filter > map_count ? 0 : s_map_filter;
    int rows[ONLINE_LIST_MAX], shown = 0;
    const int here = session_map_here(); // MY MAP: the sessions on the map we are on
    for (int i = 0; i < count; i++) {
        const OnlineSession &s = list[i];
        const bool on_my_map = here >= 0 && (s.destination[0] ? !strcmp(s.destination, travel_destination_id(here))
                                                              : !strcmp(s.map, travel_destination_name(here)));
        if ((s_hide_full && s.players >= s.capacity) || (s_hide_locked && s.locked) ||
            (s_map_filter && strcmp(s.map, maps[s_map_filter - 1])) || (s_fav_only && !online_favorite(s.host_id)) ||
            (s_my_map_only && !on_my_map))
            continue;
        rows[shown++] = i;
    }
    for (int i = 1; i < shown; i++) // insertion sort, 16 rows at most
        for (int j = i; j > 0; j--) {
            const OnlineSession &a = list[rows[j - 1]], &b = list[rows[j]];
            const int by_name = strcmp(a.name, b.name), by_map = strcmp(a.map, b.map);
            const int order = s_sort == 0 ? (b.players - a.players ? b.players - a.players : by_name) : s_sort == 1 ? by_name : (by_map ? by_map : by_name);
            if (order <= 0)
                break;
            const int t = rows[j];
            rows[j] = rows[j - 1], rows[j - 1] = t;
        }

    char subtitle[48];
    snprintf(subtitle, sizeof(subtitle), "%d of %d%s", shown, count, refreshing ? ", refreshing" : "");
    begin_card("SESSIONS", subtitle);
    static const char *const k_sorts[3] = {"Most players", "Name", "Map"};
    field("Sort");
    slider_int("##session-sort", &s_sort, 0, 2, k_sorts[s_sort < 0 || s_sort > 2 ? 0 : s_sort]);
    char map_label[80];
    snprintf(map_label, sizeof(map_label), "%s", s_map_filter ? maps[s_map_filter - 1] : "Every map");
    for (char *p = map_label; *p; p++) // the stepper's format
        if (*p == '%')
            *p = ' ';
    field("Map", "Only sessions on this map.");
    slider_int("##session-map", &s_map_filter, 0, map_count, map_label);
    toggle_row("Hide full", "Leave out the sessions with no free place.", s_hide_full);
    toggle_row("Hide locked", "Leave out the sessions that need a password.", s_hide_locked);
    toggle_row("Favorites only", "Only the sessions of the hosts you starred (Square on a session).", s_fav_only);
    toggle_row("My map only", "Only the sessions on the map you are on now.", s_my_map_only, here >= 0, "Not on a travel map.");
    if (primary_button("REFRESH##sessions", !refreshing, "Ask OrbiSkateBackend for the open sessions again.")) {
        online_request_list();
        s_listed_at = ImGui::GetTime();
    }
    if (const char *e = error_text(online_last_error()))
        warn(e);
    if (shown == 0)
        note(refreshing ? "Looking for sessions..."
             : count  ? "Nothing matches the filters."
                      : "No session yet: host one, the others will see it here.");
    for (int r = 0; r < shown; r++) {
        const OnlineSession &s = list[rows[r]];
        char id[24], side[120];
        snprintf(id, sizeof(id), "session%u", s.id);
        const bool full = s.players >= s.capacity;
        snprintf(side, sizeof(side), "%s%s%s%s  %d / %d%s", online_favorite(s.host_id) ? "* " : "", s.host, s.map[0] ? "  " : "", s.map,
                 s.players, s.capacity, full ? "  FULL" : s.locked ? "  PASSWORD" : "");
        const bool pressed = list_row(id, s.name[0] ? s.name : "Session", side, false, !full && state != ONLINE_JOINING);
        if (s.names[0]) {
            char who[270];
            snprintf(who, sizeof(who), "Players: %s", s.names);
            note(who);
        }
        if (item_focused() && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false))
            online_request_favorite(s.host_id, !online_favorite(s.host_id));
        if (pressed) {
            if (s.locked) {
                s_join_id = s.id;
                open_keyboard(IME_FOR_JOIN, "Session password", "", 64);
            } else {
                online_request_join(s.id, "");
            }
        }
    }
    if (shown)
        note("Square on a session stars its host (*).");
    end_card();
}

// JOIN WITH A CODE: the 6-character code of a session (its host reads it on their SESSION page). The password is asked
// only when the server answers wrong_password.
static void draw_code_card(int state) {
    begin_card("JOIN WITH A CODE", nullptr);
    const bool editable = state != ONLINE_JOINING && state != ONLINE_CONNECTING;
    field("Code", "Cross opens the keyboard.");
    if (list_row("join-code", s_join_code[0] ? s_join_code : "(none)", "Cross: edit", false, editable))
        open_keyboard(IME_FOR_CODE, "Session code", s_join_code, 8);
    if (primary_button("JOIN##code", editable && strlen(s_join_code) == 6, "Join the session with that code."))
        s_invite_join = 0, s_code_join = online_request_join_code(s_join_code, "") ? 1 : 0;
    end_card();
}

// SESSION > INVITES (not in a session): the invites received this boot, newest first. JOIN uses the password flow below.
static void draw_invites_card(int state) {
    OnlineInvite inv[ONLINE_INVITES_MAX];
    const int n = online_recent_invites(inv, ONLINE_INVITES_MAX);
    if (n == 0)
        return;
    begin_card("INVITES", "From your friends");
    for (int i = 0; i < n; i++) {
        char id[24], text[100];
        snprintf(id, sizeof(id), "invite%u", inv[i].id);
        snprintf(text, sizeof(text), "%s", inv[i].session[0] ? inv[i].session : "Session");
        info_row(inv[i].from[0] ? inv[i].from : "Player", text);
        const RowButton b = {"JOIN", state != ONLINE_JOINING, false, "Join the session you were invited to."};
        if (button_row(id, &b, 1) == 0) {
            s_join_id = inv[i].session_id;
            s_invite_join = online_request_join(s_join_id, "") ? 1 : 0;
            s_code_join = s_invite_join;
        }
    }
    end_card();
}

// After a code join: a wrong_password answer opens the password keyboard once; anything else ends the follow-up.
// ponytail: if the join fails faster than one menu frame, JOINING is never seen and no prompt comes; press JOIN again.
static void code_join_followup(int state) {
    if (!s_code_join)
        return;
    if (state == ONLINE_JOINING) {
        s_code_join = 2;
        return;
    }
    if (s_code_join == 2) {
        s_code_join = 0;
        const char *e = online_last_error();
        if (e && !strcmp(e, "wrong_password"))
            open_keyboard(s_invite_join ? IME_FOR_JOIN : IME_FOR_CODE_PASSWORD, "Session password", "", 64);
    }
}

static void draw_players_card(void);
// The pause menu's Multiplayer page splits the SESSION section in two tabs: 1 HOST SESSION (hosting, or the session you are in),
// 2 SESSION BROWSER (invites, join with a code, the sessions list). 0: the whole section (the OrbiSkate menu).
static int s_session_part;
static int s_bind_capturing = -1; // SETTINGS > CONTROLS: the bind waiting for its buttons, -1 none

// ReSkate splits its multiplayer menu the same way: the connection on one side, the sessions on the other.
static void draw_online_page(void) {
    static const char *const k_tabs[] = {"STATUS", "SESSION", "VOICE"};
    const bool on = cfg_enabled("online") != 0;
    const bool typing = on && keyboard_running();
    const int state = online_state();
    // SESSION and VOICE exist only once the console is linked (paired, or already in or joining a session).
    const bool linked = on && (state == ONLINE_LOGGED_IN || state == ONLINE_JOINING || state == ONLINE_IN_SESSION);
    // The pause menu's Multiplayer page shows its tabs whatever the state: each section says what it needs (Online on, the link).
    const int tab = category_tabs(k_tabs, linked || s_forced_tab >= 0 ? 3 : 1);
    const char *code = on ? online_pairing_code() : nullptr;
    if (tab == 0) {
        begin_card("CONNECTION", "OrbiSkateBackend");
        // The net thread does the disconnect / reconnect; online_start() only starts it (no socket on the game thread).
        if (cfg_toggle("Online", "Off: no connection to OrbiSkateBackend, no sessions, the game plays offline.", "online") &&
            cfg_enabled("online"))
            online_start();
        static const char *const k_states[] = {"Not connected", "Linked", "Joining a session", "In a session", "Pairing", "Connecting"};
        info_row("Status", !on ? "Offline" : k_states[state >= 0 && state <= ONLINE_CONNECTING ? state : 0]);
        if (on) {
            info_row("Backend", RS_ONLINE_RELAY_HOST);
            if (online_account_name()[0])
                info_row("Account", online_account_name());
            if (code) {
                info_row("Link code", code);
                note("Type it on api.orbiskate.interverti.fr while logged in. Waiting...");
            }
        } else
            note("The game keeps playing offline. Turn Online on to create or join a session.");
        end_card();
        // Not tied to Online: the status goes to Discord, not to OrbiSkateBackend.
        begin_card("DISCORD", "Your status on your Discord profile");
        cfg_toggle("Discord status", "Shows the map and your session on your Discord profile, like ReSkate. Needs internet.", "discord");
        info_row("Status", discord_status_text());
        if (const char *discord_code = discord_link_code()) {
            info_row("Link code", discord_code);
            note("Type it on discord.com/activate while logged in to Discord. Waiting...");
        } else if (discord_state() == DISCORD_LINKED) {
            if (primary_button("Unlink Discord"))
                discord_request_unlink();
        } else if (primary_button("Link Discord", cfg_enabled("discord") != 0, "Shows a code to type on discord.com/activate."))
            discord_request_link();
        end_card();
        if (!on)
            return end_tabs();
        begin_card("OPTIONS", "Seen by the players around you");
        cfg_toggle("Nametags", "Each player's name and distance over their skater, with the menu closed.", "nametags");
        cfg_toggle("Text chat", "The session's log and the players' messages in the bottom-right corner; the touchpad opens the system keyboard.",
                   "chat");
        cfg_toggle("Nametag dots", "Players too far for a name, or off screen, show as a dot (at the screen's edge when off screen).",
                   "nametag_dots");
        {
            static const char *const k_sizes[] = {"100%", "125%", "150%"};
            int size = (int)cfg_value("overlay_text_size", 0);
            size = size < 0 || size > 2 ? 0 : size;
            if (choice_row("Text size", "Nametags and chat: bigger text for a big screen seen from close, or a small one seen from afar.", size,
                           k_sizes, 3))
                cfg_value_set("overlay_text_size", (float)size);
        }
        info_row("Player collision", remote_collision_status());
        end_card();
        if (linked) {
            draw_friends_card();
            draw_tag_card();
        }
    } else if (tab == 2) {
        // ReSkate's VOICE SETTINGS, minus the lobby switch. Untested on console.
        begin_card("VOICE SETTINGS", "Untested on console");
        if (!on) {
            note("Turn Online on (STATUS) to use voice chat.");
        } else {
            bool voice = voice_enabled() != 0;
            if (toggle_row("Voice chat", "Talk to the players near you through the headset microphone (this boot). Untested on console.", voice))
                voice_set_enabled(voice);
            info_row("Status", voice_status());
            bool ptt = voice_setting(VOICE_PTT) != 0;
            if (toggle_row("Push to talk", "On: the microphone is open only while the Push to talk bind is held. Off: it opens when you speak. Untested on console.", ptt))
                voice_setting_set(VOICE_PTT, ptt);
            if (ptt) {
                char bind[48];
                overlay_pad_mask_name(overlay_pad_bind_mask(OVERLAY_BIND_PTT), bind, sizeof(bind));
                info_row("Talk bind", bind);
                if (!overlay_pad_bind_mask(OVERLAY_BIND_PTT))
                    warn("No bind yet: set Push to talk in SETTINGS > CONTROLS, or nobody will hear you.");
            }
            bool muted = voice_self_muted() != 0;
            if (toggle_row("Mute microphone", "Nothing you say is sent. Can also be toggled with a bind (SETTINGS > CONTROLS), this boot only.", muted))
                voice_self_mute_set(muted);
            bool prox = voice_setting(VOICE_PROXIMITY) != 0;
            if (toggle_row("Proximity voice", "On: players fade out with distance. Off: you hear everyone at the same volume.", prox))
                voice_setting_set(VOICE_PROXIMITY, prox);
            int v;
            if (prox) {
                v = voice_setting(VOICE_DISTANCE);
                field("Voice distance", "Silent past this distance; full volume within 10 m.");
                if (stepper("##voice-distance", &v, 10, 100, "%d m", 5.0))
                    voice_setting_set(VOICE_DISTANCE, v);
            }
            v = voice_setting(VOICE_OUT_VOL);
            field("Listening volume", "How loud the other players are.");
            if (stepper("##voice-out", &v, 0, 200, "%d%%", 5.0))
                voice_setting_set(VOICE_OUT_VOL, v);
            v = voice_setting(VOICE_MIC_VOL);
            field("Microphone volume", "Gain on your microphone before it is sent (also moves the speaking threshold).");
            if (stepper("##voice-mic", &v, 0, 200, "%d%%", 5.0))
                voice_setting_set(VOICE_MIC_VOL, v);
            note("Voice is untested on console. Who is talking shows on SESSION > PLAYERS.");
        }
        end_card();
        if (on && online_state() == ONLINE_IN_SESSION) {
            begin_card("PLAYERS", "Mute and volume, until the session ends");
            bool any = false;
            for (int slot = 0; slot < 8; slot++) {
                if (slot == online_slot() || !pose_sync_slot_status(slot)[0])
                    continue;
                any = true;
                char who[33], label[64], id[24];
                if (online_slot_name(slot, who, sizeof(who)) <= 0)
                    snprintf(who, sizeof(who), "Slot %d", slot);
                snprintf(label, sizeof(label), "Mute %.30s", who);
                bool mute = voice_peer_muted(slot) != 0;
                if (toggle_row(label, "Silence this player for you only.", mute))
                    voice_peer_mute_set(slot, mute);
                int pct = voice_peer_volume(slot);
                snprintf(label, sizeof(label), "%.30s", who);
                snprintf(id, sizeof(id), "##voice-peer-%d", slot);
                field(label, "This player's volume, on top of the listening volume.");
                if (stepper(id, &pct, 0, 200, "%d%%", 5.0))
                    voice_peer_volume_set(slot, pct);
            }
            if (!any)
                note("Nobody else is in the session.");
            end_card();
        }
    } else {
        if (!on) {
            note("Turn Online on (STATUS) to create or join a session.");
        } else if (typing) {
            note("Type on the system keyboard, then confirm.");
        } else if (code) {
            note("Link this console first: the code is on STATUS.");
        } else if (!linked) {
            note("Connecting to OrbiSkateBackend: see STATUS.");
        } else {
            if (s_ime_for < 0)
                warn("The system keyboard did not open (see the log).");
            code_join_followup(state);
            if (state == ONLINE_IN_SESSION || state == ONLINE_JOINING) {
                if (s_session_part == 2) {
                    note("You are in a session: it shows on HOST SESSION. Leave it to join another.");
                } else {
                    draw_session_card(state);
                    draw_players_card();
                }
            } else {
                if (const char *ended = online_ended())
                    warn(ended);
                if (s_session_part != 2)
                    draw_host_card(state);
                if (s_session_part != 1) {
                    draw_invites_card(state);
                    draw_code_card(state);
                    draw_browser_card(state);
                }
            }
        }
    }
    end_tabs();
}

// In a session: one row a slot of the 8 the pose sync follows (no names: the relay only gives slots).
static void draw_players_card(void) {
    if (!cfg_enabled("online") || online_state() != ONLINE_IN_SESSION)
        return;
    begin_card("PLAYERS", "Session slots");
    for (int s = 0; s < 8; s++) {
        char label[16];
        const char *status = pose_sync_slot_status(s);
        char who[33];
        if (online_slot_name(s, who, sizeof(who)) > 0)
            snprintf(label, sizeof(label), "%.15s", who);
        else
            snprintf(label, sizeof(label), "Slot %d", s);
        info_row(label, !status[0] ? "absent" : voice_peer_talking(s) ? "talking" : status);
        if (status[0] && s != online_slot()) {
            const bool on = spectate_slot() == s;
            char id[24];
            snprintf(id, sizeof(id), "spectate-%d", s);
            const RowButton button = {on ? "STOP SPECTATING" : "SPECTATE", true, on,
                                      "Follow this player with the camera (the Freecam's). Untested on console."};
            if (button_row(id, &button, 1) == 0)
                spectate_request(on ? -1 : s);
        }
    }
    end_card();
}

static void draw_map_page(void) {
    static const char *const k_tabs[] = {"TRAVEL", "PARKS", "TIME AND WEATHER", "LAYERS AND CROWDS"};
    const int tab = category_tabs(k_tabs, 4);
    if (tab == 0) {
        begin_card("TRAVEL", "Ferry maps and the dump's extras");
        if (!cfg_enabled("local_travel")) {
            warn("local_travel is off.");
        } else if (travel_destination_count() <= 0) {
            note("No destinations for this game version.");
        } else {
            note("Use it in the world, after the splash screen. Maps past San Van Open are experimental.");
            if (session_map_guest())
                warn("In a session, only the host changes maps: you follow the host.");
            static int s_failed = -1;
            for (int i = 0; i < travel_destination_count(); i++) {
                char id[16];
                snprintf(id, sizeof(id), "dest%d", i);
                if (list_row(id, travel_destination_name(i), s_failed == i ? (session_map_guest() ? "host only" : "not queued (hook off)") : travel_destination_id(i), false, true))
                    s_failed = travel_queue_destination(i) ? -1 : i;
            }
        }
        end_card();
    }
    if (tab == 1) {
        begin_card("ROTATING PARKS", "San Vansterdam");
        cfg_toggle("Randomize on launch", "A random layout in every slot once each time the game starts. Untested on console.",
                   "park_randomize");
        info_row("Status", rs_park_rotation_status());
        end_card();
    }
    if (tab == 2) {
        // ReSkate time_of_day_page: two rows of four, the one chosen lit.
        begin_card("TIME OF DAY", nullptr);
        const bool available = rs_time_of_day_available() != 0;
        const int current = rs_time_of_day();
        const char *const hint = "Default follows the level's own time.";
        for (int row = 0; row < 2; row++) {
            RowButton times[4];
            for (int i = 0; i < 4; i++)
                times[i] = {k_times[row * 4 + i], available, current == row * 4 + i, hint};
            const int pressed = button_row(row ? "tod-bottom" : "tod-top", times, 4);
            if (pressed >= 0)
                rs_time_of_day_set(row * 4 + pressed);
        }
        info_row("Status", rs_time_of_day_status());
        note(available ? "Default follows the level's own time. Your choice is kept after a restart."
                       : "Time of day is not available on this map right now.");
        end_card();
        begin_card("POST PROCESSING", nullptr);
        {
            static const char *const k_pp[] = {"LEVEL'S OWN", "OFF", "ON"};
            static const struct {
                const char *label, *hint, *key;
            } k_rows[] = {{"Film grain", "The grain over the image (most visible at night).", "pp_grain"},
                          {"Vignette", "The darker edges of the image.", "pp_vignette"}};
            const bool ready = rs_post_process_ready() != 0;
            for (const auto &r : k_rows) {
                int mode = (int)cfg_value(r.key, 0);
                if (ready && choice_row(r.label, r.hint, mode, k_pp, 3))
                    cfg_value_set(r.key, (float)mode);
                else if (!ready)
                    not_yet(r.label, "Waiting for the game's post process settings.");
            }
            // Chromatic aberration lives in the Filmic component (notes/re/world_filmic.md), not in the post process settings.
            RsFogStatus filmic = {};
            rs_fog_fill_status(RS_ENV_FILMIC, &filmic);
            if (!cfg_enabled("filmic"))
                not_yet("Chromatic aberration", "Filmic tracking is off (filmic=0).");
            else if (!filmic.hooked)
                not_yet("Chromatic aberration", "Filmic components not hooked, see the log.");
            else {
                volatile int *chromatic = rs_chromatic_mode();
                int mode = *chromatic;
                if (choice_row("Chromatic aberration", "The colour fringing at the edges of the image. Load a map after the first boot. Untested on console.",
                               mode, k_pp, 3))
                    *chromatic = mode;
            }
        }
        end_card();
        // The fog part of ReSkate's atmosphere menu: its fog and fog_distance controls, and the fog colour.
        begin_card("FOG", "Changes apply at once");
        cfg_toggle("Fog controls", "Track the level's fog components (fog=1). Load a map after turning it on. Untested on console.", "fog");
        RsFogSettings *fog = rs_fog_settings();
        RsFogStatus fog_status = {};
        rs_fog_fill_status(RS_ENV_FOG, &fog_status);
        static const char *const k_fog_modes[3] = {"Level's own", "Off", "On"};
        field("Fog", "The level's fog, or forced off or on.");
        slider_int("##fog-mode", &fog->mode, 0, 2, k_fog_modes[fog->mode < 0 || fog->mode > 2 ? 0 : fog->mode]);
        field("Fog distance", "Fog visibility multiplier: start, end and height fog distances, times this. x1 is the level's.");
        slider_float("##fog-distance", &fog->distance, 0.1f, 5.0f, "x%.2f", 0.05);
        bool fog_color = fog->color != 0;
        if (toggle_row("Fog colour", "Replace the level's fog colour with the one below.", fog_color))
            fog->color = fog_color ? 1 : 0;
        static const char *const k_channels[3] = {"Fog colour red", "Fog colour green", "Fog colour blue"};
        for (int i = 0; i < 3; i++) {
            ImGui::PushID(i);
            field(k_channels[i]);
            slider_float("##fog-lane", &fog->rgb[i], 0.0f, 1.0f, "%.2f", 0.02);
            ImGui::PopID();
        }
        if (primary_button("RESTORE DEFAULTS##fog", fog->mode != 0 || fog->distance != 1.0f || fog->color,
                           "Fog back to the level's own settings."))
            fog->mode = 0, fog->distance = 1.0f, fog->color = 0;
        char fog_line[96];
        if (!cfg_enabled("fog"))
            snprintf(fog_line, sizeof(fog_line), "off (fog=0)");
        else if (!fog_status.hooked)
            snprintf(fog_line, sizeof(fog_line), "not hooked, see the log");
        else
            snprintf(fog_line, sizeof(fog_line), "%u components, %u live, %u refused", fog_status.tracked, fog_status.live,
                     fog_status.failed);
        info_row("Status", fog_line);
        end_card();
        // A few of the Sky and Wind rows of ReSkate's atmosphere menu, as multipliers of the level's values.
        begin_card("SKY AND WIND", "Changes apply at once");
        cfg_toggle("Sky and wind controls",
                   "Track the level's sky and wind components (atmosphere=1). Load a map after turning it on. Untested on console.",
                   "atmosphere");
        RsAtmosphereSettings *atm = rs_atmosphere_settings();
        static const struct {
            const char *label, *hint, *id;
            size_t at;
        } k_atm_rows[] = {
            {"Sky brightness", "Sky luminance scale.", "##sky-brightness", offsetof(RsAtmosphereSettings, sky_brightness)},
            {"Sun size", "Size of the sun disc.", "##sun-size", offsetof(RsAtmosphereSettings, sun_size)},
            {"Cloud speed", "Speed of both cloud layers.", "##cloud-speed", offsetof(RsAtmosphereSettings, cloud_speed)},
            {"Cloud opacity", "Opacity of both cloud layers.", "##cloud-opacity", offsetof(RsAtmosphereSettings, cloud_opacity)},
            {"Wind strength", "Wind strength (trees, flags, particles).", "##wind-strength", offsetof(RsAtmosphereSettings, wind_strength)},
            {"Wind turbulence", "Wind turbulence multiplier.", "##wind-turbulence", offsetof(RsAtmosphereSettings, wind_turbulence)},
            {"Sun scale", "Scale of the sun's light.", "##sun-scale", offsetof(RsAtmosphereSettings, sun_scale)},
            {"Cloud altitude", "Height of both cloud layers.", "##cloud-altitude", offsetof(RsAtmosphereSettings, cloud_altitude)},
            {"Cloud thickness", "Thickness of both cloud layers.", "##cloud-thickness", offsetof(RsAtmosphereSettings, cloud_thickness)},
            {"Cloud tiling", "Texture tiling of both cloud layers.", "##cloud-tile", offsetof(RsAtmosphereSettings, cloud_tile)},
            {"Cloud sun light", "Sunlight on both cloud layers.", "##cloud-light", offsetof(RsAtmosphereSettings, cloud_light)},
            {"Cloud ambient light", "Ambient light on both cloud layers.", "##cloud-ambient", offsetof(RsAtmosphereSettings, cloud_ambient)},
            {"Wind variation", "Wind variation multiplier.", "##wind-variation", offsetof(RsAtmosphereSettings, wind_variation)},
            {"Wind variation rate", "How fast the wind varies.", "##wind-variation-rate", offsetof(RsAtmosphereSettings, wind_variation_rate)},
            {"Wind micro variation", "Small, quick wind variations.", "##wind-micro", offsetof(RsAtmosphereSettings, wind_micro_variation)},
            {"Wind oscillation amplitude", "Amplitude of the wind oscillation.", "##wind-osc-amplitude", offsetof(RsAtmosphereSettings, wind_oscillation_amplitude)},
            {"Wind oscillation frequency", "Frequency of the wind oscillation.", "##wind-osc-frequency", offsetof(RsAtmosphereSettings, wind_oscillation_frequency)},
            {"Wind turbulence scale", "Size of the wind turbulence.", "##wind-turb-scale", offsetof(RsAtmosphereSettings, wind_turbulence_scale)},
            {"Wind direction variation", "How much the wind direction wanders.", "##wind-dir-variation", offsetof(RsAtmosphereSettings, wind_dir_variation)},
        };
        bool atm_changed = false;
        for (const auto &r : k_atm_rows) {
            float *v = (float *)((char *)atm + r.at);
            field(r.label, r.hint);
            slider_float(r.id, v, 0.0f, 5.0f, "x%.2f", 0.05);
            atm_changed |= *v != 1.0f;
        }
        field("Wind direction", "Wind direction in degrees, 0 to 360. -1 is the level's own.");
        slider_float("##wind-direction", &atm->wind_direction, -1.0f, 360.0f, "%.0f deg", 1.0);
        atm_changed |= atm->wind_direction >= 0.0f;
        if (primary_button("RESTORE DEFAULTS##atmosphere", atm_changed, "Sky and wind back to the level's own values."))
            *atm = RsAtmosphereSettings RS_ATMOSPHERE_DEFAULTS;
        char atm_line[128];
        if (!cfg_enabled("atmosphere"))
            snprintf(atm_line, sizeof(atm_line), "off (atmosphere=0)");
        else {
            RsFogStatus sky = {}, wind = {};
            rs_fog_fill_status(RS_ENV_SKY, &sky);
            rs_fog_fill_status(RS_ENV_WIND, &wind);
            snprintf(atm_line, sizeof(atm_line), "sky %s%u live, %u refused; wind %s%u live, %u refused",
                     sky.hooked ? "" : "not hooked, ", sky.live, sky.failed, wind.hooked ? "" : "not hooked, ", wind.live, wind.failed);
        }
        info_row("Status", atm_line);
        rs_fog_save(); // writes menu.ini only for a value that changed
        end_card();
    }
    if (tab == 3) {
        begin_card("WORLD LAYERS", nullptr);
        cfg_toggle("World layers", "Turn the level's layers on and off. Load a map after turning it on. Untested on console.",
                   "world_layers");
        if (cfg_enabled("world_layers")) {
            static const char *const k_layer_modes[3] = {"DEFAULT", "ON", "OFF"};
            int rows = 0;
            for (int i = 0; i < RS_WORLD_LAYER_ROWS; i++) {
                char name[64];
                int mode = 0, loaded = 0;
                if (!rs_world_layer_get(i, name, sizeof(name), &mode, &loaded))
                    continue;
                rows++;
                ImGui::PushID(i);
                if (choice_row(name, loaded ? "Loaded now." : "Not loaded now.", mode, k_layer_modes, 3))
                    rs_world_layer_set(i, mode);
                ImGui::PopID();
            }
            if (!rows)
                note("No layer seen yet: load a map.");
        }
        end_card();
        begin_card("POPULATION", nullptr);
        not_yet("Crowds", "EA turned moving cars and pedestrians off on PS4: they cannot be shown (notes/re/world_population.md).");
        end_card();
    }
    end_tabs();
}

// BUILD > PARK EDITOR (features/profile/park_editor.c): the saved objects of this map, nearest first, edited from the pad.
static void draw_park_editor(void) {
    static ParkEditorView view;
    static float s_step = 0.5f, s_angle = 15.0f;
    char buf[160];
    static int s_delete_armed;
    keyboard_running(); // a typed set name goes to park_editor_request_set
    begin_card("PARK EDITOR", "Untested on console");
    cfg_toggle("Park editor", "Move, turn, copy and delete the objects you placed (park_editor). Offline only.", "park_editor");
    if (!cfg_enabled("park_editor") || !cfg_enabled("local_placements")) {
        if (!cfg_enabled("local_placements"))
            note("Needs \"Save and restore placed objects\" (SAVED OBJECTS).");
        end_card();
        return;
    }
    park_editor_view(&view);
    if (!view.available) {
        note("Go to a map with saved objects (bam, grom, mpr...).");
        end_card();
        return;
    }
    snprintf(buf, sizeof(buf), "%s, %d object(s)%s", view.map, view.total, view.busy ? ", editing..." : "");
    info_row("Map", buf);
    if (view.selected) {
        const ParkEditorRow &r = view.selection;
        info_row("Selected", r.item);
        snprintf(buf, sizeof(buf), "%.2f  %.2f  %.2f   %.0f deg   %.1f m away%s", (double)r.position[0], (double)r.position[1],
                 (double)r.position[2], (double)r.yaw, (double)r.distance, r.spawned ? "" : "   (not in the world)");
        info_row("Pose", buf);
    } else
        info_row("Selected", "nothing");
    if (view.status[0])
        info_row("Last", view.status);
    const bool on = view.selected != 0 && !view.busy;
    {
        const RowButton b[4] = {{"< PREVIOUS", view.total > 0, false, "Select the next object closer to your skater."},
                                {"NEAREST", view.total > 0, false, "Select the object nearest your skater."},
                                {"NEXT >", view.total > 0, false, "Select the next object farther from your skater."},
                                {"AT VIEW", view.total > 0, false,
                                 "Select the object whose origin is under the centre of the camera (move the camera with the Freecam, then open the menu)."}};
        const int hit = button_row("pe-select", b, 4);
        if (hit == 0 || hit == 2)
            park_editor_request(PARK_EDIT_CYCLE, 0, hit ? 1.0f : -1.0f, 0, 0);
        if (hit == 1)
            park_editor_request(PARK_EDIT_NEAREST, 0, 0, 0, 0);
        if (hit == 3)
            park_editor_request(PARK_EDIT_PICK, 0, 0, 0, 0);
    }
    field("Step", "How far one move goes, and the snap grid.");
    slider_float("##pe-step", &s_step, 0.05f, 5.0f, "%.2f m", 0.05);
    field("Angle", "How far one turn goes, and the snap angle.");
    slider_float("##pe-angle", &s_angle, 5.0f, 90.0f, "%.0f deg", 5.0);
    {
        const RowButton b[4] = {{"FORWARD", on, false, "Move it the way your skater faces."},
                                {"BACK", on, false, "Move it toward your skater's back."},
                                {"LEFT", on, false, "Move it to your skater's left."},
                                {"RIGHT", on, false, "Move it to your skater's right."}};
        const int hit = button_row("pe-move", b, 4);
        if (hit >= 0)
            park_editor_request(PARK_EDIT_MOVE, 0, hit == 0 ? s_step : hit == 1 ? -s_step : 0,
                                hit == 2 ? -s_step : hit == 3 ? s_step : 0, 0);
    }
    {
        const RowButton b[4] = {{"UP", on, false, "Raise it one step."},
                                {"DOWN", on, false, "Lower it one step."},
                                {"TURN LEFT", on, false, "Turn it one angle step."},
                                {"TURN RIGHT", on, false, "Turn it one angle step the other way."}};
        const int hit = button_row("pe-lift", b, 4);
        if (hit == 0 || hit == 1)
            park_editor_request(PARK_EDIT_MOVE, 0, 0, 0, hit ? -s_step : s_step);
        if (hit == 2 || hit == 3)
            park_editor_request(PARK_EDIT_ROTATE, 0, hit == 2 ? s_angle : -s_angle, 0, 0);
    }
    {
        const RowButton b[4] = {{"SNAP", on, false, "Round its position to the step grid and its heading to the angle."},
                                {"COPY HERE", on, false, "Place a copy of it where your skater stands."},
                                {"DELETE", on, false, "Remove it from the world and the save."},
                                {"UNDO", view.undo_count > 0 && !view.busy, false, "Undo the last edit."}};
        const int hit = button_row("pe-edit", b, 4);
        if (hit == 0)
            park_editor_request(PARK_EDIT_SNAP, 0, s_step, s_angle, 0);
        if (hit == 1)
            park_editor_request(PARK_EDIT_DUPLICATE, 0, 0, 0, 0);
        if (hit == 2)
            park_editor_request(PARK_EDIT_DELETE, 0, 0, 0, 0);
        if (hit == 3)
            park_editor_request(PARK_EDIT_UNDO, 0, 0, 0, 0);
    }
    {
        char label[48];
        snprintf(label, sizeof(label), "PLACE SET (%d)", view.set_count);
        const RowButton b[3] = {{"SAVE SET", on, false, "Save the selected object and the ones within four steps as a named set (a file in /data/OrbiSkate/object_sets)."},
                                {"KEEP IN MEMORY", on, false, "The same, without a name or a file: lost at restart."},
                                {label, view.set_count > 0 && !view.busy, false, "Place the set in memory where your skater stands."}};
        const int hit = button_row("pe-set", b, 3);
        if (hit == 0) {
            s_set_radius = s_step * 4.0f;
            open_keyboard(IME_FOR_SET_NAME, "Set name", view.set_name, PARK_EDITOR_SET_NAME - 1);
        }
        if (hit == 1)
            park_editor_request(PARK_EDIT_SET_SAVE, 0, s_step * 4.0f, 0, 0);
        if (hit == 2)
            park_editor_request(PARK_EDIT_SET_PLACE, 0, 0, 0, 0);
    }
    note("Each edit removes the object and places it again: it can take a moment to show.");
    end_card();
    begin_card("SAVED SETS", "/data/OrbiSkate/object_sets");
    if (!view.set_names)
        note("No saved set yet: select an object and press SAVE SET.");
    for (int i = 0; i < view.set_names; i++) {
        char id[64];
        snprintf(id, sizeof(id), "pe-set-%s", view.sets[i]);
        const bool loaded = !strcmp(view.sets[i], view.set_name);
        if (list_row(id, view.sets[i], loaded ? "in memory" : "", loaded, !view.busy)) {
            park_editor_request_set(PARK_EDIT_SET_LOAD, view.sets[i], 0);
            s_delete_armed = 0;
        }
    }
    if (view.set_name[0]) {
        const RowButton b[1] = {{s_delete_armed ? "DELETE: PRESS AGAIN" : "DELETE SET", true, false,
                                 "Delete the file of the set in memory (it stays in memory)."}};
        if (button_row("pe-set-delete", b, 1) == 0) {
            if (s_delete_armed)
                park_editor_request_set(PARK_EDIT_SET_DELETE, view.set_name, 0);
            s_delete_armed = !s_delete_armed;
        }
    } else
        s_delete_armed = 0;
    note("Pick a set to load it, then PLACE SET puts it where your skater stands, on any map.");
    end_card();
    begin_card("OBJECTS", "nearest first");
    if (!view.count)
        note("No saved object on this map. Place some with the game's Build Kit.");
    for (int i = 0; i < view.count; i++) {
        const ParkEditorRow &r = view.rows[i];
        char id[24], side[32];
        snprintf(id, sizeof(id), "pe-%llu", (unsigned long long)r.id);
        snprintf(side, sizeof(side), "%.1f m", (double)r.distance);
        if (list_row(id, r.item, side, r.id == view.selected, true))
            park_editor_request(PARK_EDIT_SELECT, r.id, 0, 0, 0);
    }
    end_card();
}

static void draw_build_page(void) {
    static const char *const k_tabs[] = {"PARK EDITOR", "PARK MODS", "SAVED OBJECTS"};
    const int tab = category_tabs(k_tabs, 3);
    if (tab == 0) {
        draw_park_editor();
    }
    if (tab == 1) {
        begin_card("PARK MODS", nullptr);
        not_yet("Park mods", "Parks made by others.");
        end_card();
    }
    if (tab == 2) {
        begin_card("OBJECT PERSISTENCE", "objects.sqlite3");
        cfg_toggle("Save and restore placed objects", "Placed objects come back after a map load (local_placements).", "local_placements");
        cfg_toggle("Log placement events", "Verbose placement hooks in the log (log_placements).", "log_placements");
        end_card();
        // ReSkate skate_menu_world.cpp saved_objects: the current level's saved objects, each placed again or deleted.
        begin_card("SAVED OBJECTS", "Untested on console");
        static PlacementRow s_rows[PLACEMENTS_MAX_ROWS];
        static uint64_t s_selected;
        const int count = placements_rows(s_rows, PLACEMENTS_MAX_ROWS);
        const char *map = placements_map();
        if (!cfg_enabled("local_placements"))
            note("Turn on Save and restore placed objects (takes effect at the next start).");
        else if (!*map)
            note("Load a level to manage its saved objects.");
        else if (!count)
            note("No saved objects in this level.");
        for (int i = 0; i < count; i++) {
            const PlacementRow &row = s_rows[i];
            // ReSkate's label: the item key without "own_", underscores as spaces.
            char label[96], id[24];
            snprintf(label, sizeof(label), "%s", strncmp(row.item, "own_", 4) == 0 ? row.item + 4 : row.item);
            for (char *c = label; *c; c++)
                if (*c == '_')
                    *c = ' ';
            snprintf(id, sizeof(id), "object-%llu", (unsigned long long)row.id);
            if (list_row(id, label, row.state == 2 ? "Placing..." : row.state ? "In the level" : "Saved", row.id == s_selected, true))
                s_selected = row.id == s_selected ? 0 : row.id;
            if (row.id != s_selected)
                continue;
            const RowButton buttons[2] = {
                {"PLACE AGAIN", row.state == 0, false, "Spawn this saved object at its saved position."},
                {"DELETE", row.state != 2, false, "Remove this object from the level and its saved layout."}};
            const int pressed = button_row(id, buttons, 2);
            if (pressed >= 0 && placements_request(row.id, pressed ? PLACEMENTS_DELETE : PLACEMENTS_PLACE_AGAIN) && pressed)
                s_selected = 0;
        }
        end_card();
    }
    end_tabs();
}

// ReSkate progression_menu readable(): '_' as a space.
static void readable(const char *id, char *out, size_t size) {
    size_t n = 0;
    for (; *id && n + 1 < size; id++)
        out[n++] = *id == '_' ? ' ' : *id;
    out[n] = 0;
}

// Case-insensitive substring; an empty query matches everything.
static bool contains(const char *text, const char *query) {
    if (!query[0])
        return true;
    for (; text && *text; text++) {
        size_t i = 0;
        while (query[i] && text[i] && tolower((unsigned char)text[i]) == tolower((unsigned char)query[i]))
            i++;
        if (!query[i])
            return true;
    }
    return false;
}

// Cross opens the system keyboard, Square clears the search.
static void search_row(const char *id, char *query, int target, const char *title) {
    if (list_row(id, query[0] ? query : "Search...", "Cross: type, Square: clear", false, true))
        open_keyboard(target, title, query, 64);
    if (item_focused()) {
        s_hint = "Filter by name or id. Untested on console.";
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false))
            query[0] = 0;
    }
}

static void draw_missions_card(void) {
    begin_card("MISSIONS", nullptr);
    cfg_toggle("Local missions", "Save and restore the main missions on the console (local_quests).", "local_quests");
    static const char *const k_groups[] = {"All missions", "Story", "Districts", "Onboarding"};
    static int group;
    choice_row("Group", "Which missions are listed.", group, k_groups, 4);
    search_row("mission-search", s_mission_search, IME_FOR_MISSION_SEARCH, "Search missions");
    const char *const *ids = nullptr;
    const int total = quest_ids(&ids);
    const bool usable = cfg_enabled("local_quests") && save_db_ready();
    if (!usable)
        note(save_db_ready() ? "Turn on Local missions to change them." : "Save not ready.");
    note("Cross switches a mission between done and not done (played again). Reload the level to refresh it.");
    int shown = 0;
    for (int i = 0; i < total; i++) {
        const int g = !strncmp(ids[i], "Base_", 5) ? 1 : !strncmp(ids[i], "Neighborhood_", 13) ? 2 : 3;
        char name[96];
        readable(ids[i], name, sizeof(name));
        if ((group && g != group) || !contains(name, s_mission_search))
            continue;
        shown++;
        const int saved = usable ? save_db_quest(ids[i]) : -1; // -1: nothing saved, the game's own progress
        if (list_row(ids[i], name, saved < 0 ? "Game progress" : saved == 5 ? "Done" : "Not done", saved == 5, usable))
            quest_set_saved(ids[i], saved == 5 ? 0 : 5);
        if (item_focused())
            s_hint = "Not done resets the mission once, to play it again. Untested on console.";
    }
    if (!shown)
        note("No matching missions.");
    not_yet("Start a mission", "Starting goes through the server's activateQuests (notes/re/progression_mission_start.md).");
    end_card();
}

static void draw_challenges_card(void) {
    begin_card("CHALLENGES", nullptr);
    cfg_toggle("Local challenges", "Catalog and saved progress on the console (local_challenges).", "local_challenges");
    {
        bool shown = !cfg_enabled("hide_challenges");
        if (toggle_row("Show challenges", "Challenges in the world, on the compass and on the map; saved progress is kept. Markers refresh when the level loads. Untested on console.",
                       shown))
            cfg_set("hide_challenges", shown ? 0 : 1);
    }
    cfg_toggle("Start every goal completed", "Marks every criterion done in-game, all districts. Takes effect next tick.",
               "complete_challenges");
    const bool usable = cfg_enabled("local_challenges") && save_db_ready();
    const SaveDbChallenge *list = nullptr;
    const int total = usable ? save_db_challenges(&list) : 0;
    if (total <= 0) {
        if (usable)
            note(total < 0 ? "Catalog still loading..." : "No challenges.json on the console.");
        end_card();
        return;
    }
    static const char *const k_types[] = {"All types", "OTS", "Slam", "Line", "Session", "Stunt", "OTL", "Speedline"};
    static int type;
    static bool hide_done;
    choice_row("Type", "Which challenge type is listed. Untested on console.", type, k_types, 8);
    toggle_row("Hide completed", "Leave fully completed challenges out of the list. Untested on console.", hide_done);
    search_row("challenge-search", s_challenge_search, IME_FOR_CHALLENGE_SEARCH, "Search challenges");
    const int force = cfg_enabled("complete_challenges") != 0;
    auto done_goals = [&](const SaveDbChallenge &c) {
        int done = 0;
        for (int g = 0; g < c.goal_count; g++)
            if (force || save_db_challenge_goal_done(c.id, c.goals[g].id))
                done++;
        return done;
    };
    auto listed = [&](int i, bool complete) {
        const SaveDbChallenge &c = list[i];
        return (!type || (c.type && !strcmp(c.type, k_types[type]))) && !(hide_done && complete) &&
               (contains(c.id, s_challenge_search) || contains(challenge_text(i, 0), s_challenge_search));
    };
    int fully = 0, shown = 0;
    for (int i = 0; i < total; i++) {
        const bool complete = list[i].goal_count > 0 && done_goals(list[i]) >= list[i].goal_count;
        fully += complete;
        shown += listed(i, complete);
    }
    char summary[160];
    snprintf(summary, sizeof(summary), "%d of %d listed, %d fully complete (%s). Names come from the game's text once loaded.",
             shown, total, fully, force ? "forced" : "saved");
    note(summary);
    for (int i = 0; i < total; i++) {
        const SaveDbChallenge &c = list[i];
        const int done = done_goals(c);
        const bool complete = c.goal_count > 0 && done >= c.goal_count;
        if (!listed(i, complete))
            continue;
        const char *name = challenge_text(i, 0);
        char side[48];
        snprintf(side, sizeof(side), "%s  %d / %d", c.type ? c.type : "", done, c.goal_count);
        list_row(c.id, name ? name : c.id, side, complete, true);
        if (item_focused()) {
            const char *description = challenge_text(i, 1);
            s_hint = description ? description : c.id;
        }
    }
    if (!shown)
        note("No matching challenges.");
    not_yet("Rewards", "The challenge catalog (challenges.json) carries no reward.");
    end_card();
}

static void draw_progress_page(void) {
    static const char *const k_tabs[] = {"MISSIONS", "CHALLENGES", "BUS STOPS", "PROFILE"};
    const int tab = category_tabs(k_tabs, 4);
    keyboard_running(); // a typed search lands in s_challenge_search / s_mission_search
    if (tab == 0)
        draw_missions_card();
    if (tab == 1)
        draw_challenges_card();
    if (tab == 2) {
        begin_card("BUS STOPS", nullptr);
        bool bus = cfg_enabled("unlock_bus_stops") != 0;
        if (toggle_row("Unlock all bus stops", "Unlocks every stop now and at each start. Untested on console.", bus)) {
            cfg_set("unlock_bus_stops", bus ? 1 : 0);
            if (bus && save_db_ready())
                unlock_all_bus_stops();
        }
        // ReSkate progression_menu.cpp bus_stops: one row per stop, filtered by map.
        static int s_bus_map;
        static const char *const k_maps[] = {"All maps", "San Vansterdam", "Isle of Grom", "Mega Resort"};
        static const char *const k_states[] = {"Hidden", "Locked", "Unlocked"};
        choice_row("Map", "Which map's stops are listed.", s_bus_map, k_maps, 4);
        if (!save_db_ready()) {
            note("Save not ready.");
        } else {
            note("Saved locally. Reload the level after edits to refresh their icons. Untested on console.");
            for (int number = 1; number <= 68; number++) {
                const int world = bus_stop_world(number);
                if (world < 0 || (s_bus_map && world + 1 != s_bus_map))
                    continue;
                char label[48];
                snprintf(label, sizeof(label), "Bus stop %03d (%s)", number, k_maps[world + 1]);
                int state = bus_stop_state(number);
                if (choice_row(label, "Cross cycles Hidden, Locked, Unlocked.", state, k_states, 3)) {
                    if (state < 2 && bus)
                        cfg_set("unlock_bus_stops", 0); // else the next start unlocks it again
                    set_bus_stop_state(number, state);
                }
            }
        }
        end_card();
    }
    if (tab == 3) {
        begin_card("DISTRICT LEVELS", nullptr);
        cfg_toggle("Keep all districts maxed", "Hold every district at its top level (unlock_neighborhoods).", "unlock_neighborhoods");
        end_card();
        begin_card("RIP SCORE", "Applied to the game within a second; saved locally");
        if (!save_db_ready()) {
            note("Save not ready.");
        } else {
            SaveDbRipScore rip = {};
            int rc = save_db_rip_score(&rip);
            if (rc < 0)
                note("Loading...");
            else if (rc == 0)
                note("No saved RIP score.");
            else {
                int *const s_edit = s_rip_edit;
                keyboard_running(); // a typed value lands in s_rip_edit
                if (!s_rip_loaded) {
                    s_rip_loaded = 1;
                    s_edit[0] = (int)rip.score, s_edit[1] = (int)rip.cap, s_edit[2] = rip.level;
                }
                // Typed like the session name (HOST A SESSION): a slider took minutes to step 10,000 levels back to 1.
                static const char *const k_titles[3] = {"RIP score", "RIP score cap", "RIP level"};
                static const char *const k_ids[3] = {"rip-score", "rip-cap", "rip-level"};
                for (int i = 0; i < 3; i++) {
                    char now[16];
                    snprintf(now, sizeof(now), "%d", s_edit[i]);
                    field(i == 0 ? "Score" : i == 1 ? "Cap" : "Level", "Cross opens the keyboard.");
                    if (list_row(k_ids[i], now, "Cross: edit", false, true))
                        open_keyboard(IME_FOR_RIP + i, k_titles[i], now, 10);
                }
                if (s_edit[0] > s_edit[1])
                    s_edit[0] = s_edit[1];
                if (primary_button("APPLY##rip", true, "Save this RIP score and publish it to the game.") &&
                    !save_db_set_rip_score(s_edit[0], s_edit[1], s_edit[2]))
                    s_rip_loaded = 0; // refused: reseed from the saved value
            }
        }
        end_card();
    }
    end_tabs();
}

// ReSkate's item browser (Extension/Customization/item_browser.cpp) with item_origins.cpp's origin, read-only over the
// catalogue (cosmetics.json): search on the system keyboard, filter by origin. ReSkate filters and reorders the game's own
// item grids; here it is a list in the menu. Without mods on the PS4 the origin is the game or the store (cosmetics_origin).
static void draw_item_browser_card(void) {
    begin_card("ITEM BROWSER", "The cosmetic catalogue and where each item comes from");
    keyboard_running(); // a typed search lands in s_item_search
    const SaveDbCosmetic *items = nullptr;
    const int total = save_db_cosmetics(&items);
    if (total < 0) {
        note("Catalog still loading...");
        end_card();
        return;
    }
    if (total == 0) {
        note("No cosmetics.json on the console.");
        end_card();
        return;
    }
    static int origin;
    static const char *const k_origins[] = {"ALL", "GAME", "STORE"};
    choice_row("Origin", "Game: owned by every profile. Store: bought or granted live, never owned offline.", origin, k_origins, 3);
    char label[96];
    snprintf(label, sizeof(label), "Search: %s", s_item_search[0] ? s_item_search : "(none)");
    const RowButton search[2] = {{"SEARCH", s_ime_for <= IME_FOR_NONE, false, "Key or title, any case."},
                                 {"CLEAR", s_item_search[0] != 0, false, "Show every item."}};
    note(label);
    const int hit = button_row("item-search", search, 2);
    if (hit == 0)
        open_keyboard(IME_FOR_ITEMS, "Search items", s_item_search, 64);
    else if (hit == 1)
        s_item_search[0] = 0;
    const size_t len = strlen(s_item_search);
    auto has = [len](const char *text) {
        for (; text && *text; text++)
            if (!strncasecmp(text, s_item_search, len))
                return true;
        return false;
    };
    int found = 0;
    for (int i = 0; i < total; i++) {
        const SaveDbCosmetic &it = items[i];
        if ((origin == 1 && it.reserved) || (origin == 2 && !it.reserved) || (len && !has(it.key) && !has(it.title)))
            continue;
        if (found++ >= 60)
            continue;
        snprintf(label, sizeof(label), "%s  %s", it.browser_category ? it.browser_category : it.group ? it.group : "-",
                 cosmetics_origin(&it));
        list_row(it.key, it.title ? it.title : it.key, label, false, true);
    }
    snprintf(label, sizeof(label), found > 60 ? "%d items, the first 60 shown." : "%d items.", found);
    note(label);
    end_card();
}

static void draw_skater_page(void) {
    RsNoclipStatus nc = {};
    rs_noclip_fill_status(&nc);
    char buf[96];

    static const char *const k_tabs[] = {"FREECAM", "FIRST PERSON", "CHEATS", "OUTFIT"};
    const int tab = category_tabs(k_tabs, 4);
    if (tab == 0) {
        begin_card("FREECAM", nullptr);
        bool flight = rs_freecam_requested() != 0;
        if (toggle_row("Freecam", "Detach the camera and explore. Untested on console.", flight))
            rs_freecam_request(flight ? 1 : 0);
        bool block = rs_freecam_block_input() != 0;
        if (toggle_row("Block Input (Enable Controller Support)", "Block player input and use the controller for the Freecam.", block))
            rs_freecam_set_block_input(block ? 1 : 0);
        {
            const bool can = rs_skater_teleport_ready() && rs_freecam_active() && !rs_skater_teleport_pending();
            const RowButton tp[1] = {{"TELEPORT TO FREECAM", can, false, "Move the skater to the camera and give the camera back. Untested on console."}};
            if (button_row("tp-freecam", tp, 1) == 0)
                rs_skater_teleport_to_freecam();
        }
        cfg_toggle("Low camera", "The camera sits on the ground behind your skater and follows where you skate. First person, Freecam and spectate take over while on. No wall avoidance. Untested on console.", "low_camera");
        cfg_toggle("Low camera only on the board", "The low camera is only taken while the board is equipped; on foot the game's camera stays.", "low_camera_board");
        {
            float distance = cfg_value("lc_distance", 1.5f), height = cfg_value("lc_height", 0.1f);
            field("Low camera distance");
            if (slider_float("##lc-distance", &distance, 0.6f, 8.0f, "%.1f m", 0.1))
                cfg_value_set("lc_distance", distance);
            field("Low camera height");
            if (slider_float("##lc-height", &height, 0.05f, 2.0f, "%.2f m", 0.05))
                cfg_value_set("lc_height", height);
            float pitch = cfg_value("lc_pitch", 0.0f);
            field("Low camera tilt");
            if (slider_float("##lc-pitch", &pitch, -45.0f, 45.0f, "%.0f deg", 1.0))
                cfg_value_set("lc_pitch", pitch);
        }
        const float custom = rs_freecam_fov();
        int fov = (int)((custom > 0 ? custom : rs_freecam_game_fov() > 0 ? rs_freecam_game_fov() : 55.0f) + 0.5f);
        field("Field of view");
        if (slider_int("##free-camera-fov", &fov, 40, 120, custom > 0 ? "%d degrees" : "%d degrees (game)"))
            rs_freecam_set_fov((float)fov);
        if (primary_button("DEFAULT##fov", custom > 0, "Back to the game's field of view."))
            rs_freecam_set_fov(0.0f);
        // ReSkate's seven flight speeds (skate_menu_skater.cpp).
        static const float k_speeds[7] = {0.6f, 3, 5, 15, 60, 300, 1500};
        static const char *const k_speed_names[7] = {"Precise", "Slow", "Cruise", "Default", "Fast", "Travel", "Maximum"};
        int selected = 3;
        for (int i = 0; i < 7; i++)
            if (rs_freecam_speed() > k_speeds[i] - .01f && rs_freecam_speed() < k_speeds[i] + .01f)
                selected = i;
        field("Flight speed", "Also used by Noclip.");
        if (slider_int("##flight-speed", &selected, 0, 6, k_speed_names[selected]))
            rs_freecam_set_speed(k_speeds[selected]);
        info_row("Status", rs_freecam_status());
        if (rs_freecam_requested())
            note("Close the menu to fly. Left stick moves, right stick looks, R2 / L2 up / down, L3 boost.");
        end_card();
        begin_card("REPLAY EDITOR", nullptr);
        cfg_toggle("Keyframe smoothing",
                   "The free camera glides through its keys instead of changing speed at each one. Hooks at boot: restart the game"
                   " after turning it on; applies at the next key edit. Untested on console.",
                   "key_smooth");
        float key_smooth = cfg_value("key_smooth_amount", 1.0f);
        field("Smoothness", "0 is the game's own curve, 1 the smoothest.");
        if (slider_float("##key-smooth", &key_smooth, 0.0f, 1.0f, "%.2f", 0.05))
            cfg_value_set("key_smooth_amount", key_smooth);
        unsigned smoothed = 0, stock = 0, mismatch = 0;
        rs_key_smooth_counts(&smoothed, &stock, &mismatch);
        char smooth_line[96];
        if (!rs_key_smooth_hooked())
            snprintf(smooth_line, sizeof(smooth_line), cfg_enabled("key_smooth") ? "not hooked: restart the game, or see the log"
                                                                                 : "off (key_smooth=0)");
        else
            snprintf(smooth_line, sizeof(smooth_line), "%u segments smoothed, %u left, %u not matching", smoothed, stock, mismatch);
        info_row("Status", smooth_line);
        end_card();
    }
    if (tab == 1) {
        RsFirstPersonStatus fp = {};
        rs_first_person_fill_status(&fp);
        RsFirstPersonSettings *set = rs_first_person_settings();
        begin_card("FIRST PERSON", nullptr);
        bool on = rs_first_person() != 0;
        if (toggle_row("First person", "See the world through the skater's eyes. Waits while Freecam holds the camera. Untested on console.",
                       on, fp.allowed != 0, "OFF IN CONFIG"))
            rs_first_person_set(on ? 1 : 0);
        int fov = (int)((set->fov > 0 ? set->fov : fp.game_fov > 0 ? fp.game_fov : 55.0f) + 0.5f);
        field("Field of view");
        if (slider_int("##first-person-fov", &fov, 40, 120, "%d degrees"))
            set->fov = (float)fov;
        int look_down = (int)(-set->rotation[0] + (set->rotation[0] <= 0 ? 0.5f : -0.5f));
        field("Look down", "Tilts the view down to see more of the board (Spring arm > Pitch, as ReSkate's note says).");
        if (slider_int("##fp-look-down", &look_down, -45, 90, "%d degrees"))
            set->rotation[0] = (float)-look_down;
        bool stabilize = set->stabilize != 0, flips = set->follow_flips != 0, hide = set->hide_head != 0;
        if (toggle_row("True first person", "Keep the horizon level and the view steady; the head's heading is still followed.", stabilize))
            set->stabilize = stabilize;
        ImGui::BeginDisabled(!stabilize);
        field("Smoothing");
        slider_float("##fp-smoothing", &set->smoothing, 0, 100, "%.0f%%", 5);
        field("Head nod (up / down)");
        slider_float("##fp-head-pitch", &set->head_pitch, 0, 100, "%.0f%%", 5);
        field("Head tilt (horizon roll)");
        slider_float("##fp-head-roll", &set->head_roll, 0, 100, "%.0f%%", 5);
        field("Head bob");
        slider_float("##fp-bob", &set->bob, 0, 100, "%.0f%%", 5);
        if (toggle_row("Follow flips", "Turn the view with the skater during flips and bails.", flips))
            set->follow_flips = flips;
        ImGui::EndDisabled();
        if (toggle_row("Hide head", "Shrink the skater's head so it does not fill the view.", hide))
            set->hide_head = hide;
        bool board_only = set->board_only != 0;
        if (toggle_row("Third person on foot", "Use the game's camera while walking; first person comes back when you get on the board.", board_only))
            set->board_only = board_only;
        cfg_toggle("First person in the camera cycle", "R3 on the board: high camera, low camera, first person, then high again. Untested on console.", "first_person_cycle");
        note("Nod, tilt and bob are the share of the head's own movement kept.");
        end_card();
        begin_card("SPRING ARM", nullptr);
        bool spring = set->spring != 0;
        if (toggle_row("Spring", "Let the camera lag behind and soften animated head movement. Untested on console.", spring))
            set->spring = spring;
        note("Position offset, metres from the head");
        static const char *const k_offset[] = {"Right", "Up", "Forward"}, *const k_rotation[] = {"Pitch", "Yaw", "Roll"};
        for (int i = 0; i < 3; i++) {
            field(k_offset[i]);
            ImGui::PushID(i);
            slider_float("##offset", &set->offset[i], -3, 3, "%.3f", 0.025);
            ImGui::PopID();
        }
        note("Rotation offset, degrees");
        for (int i = 0; i < 3; i++) {
            field(k_rotation[i]);
            ImGui::PushID(i);
            slider_float("##rotation", &set->rotation[i], -180, 180, "%.1f", 2.5);
            ImGui::PopID();
        }
        note("Smoothing strength");
        float *const k_strength[] = {&set->up, &set->down, &set->left, &set->right};
        static const char *const k_moving[] = {"Moving up", "Moving down", "Moving left", "Moving right"};
        for (int i = 0; i < 4; i++) {
            field(k_moving[i]);
            ImGui::PushID(i);
            slider_float("##strength", k_strength[i], 0, 100, "%.0f%%", 5);
            ImGui::PopID();
        }
        if (primary_button("RESET ARM SETTINGS"))
            rs_first_person_reset_settings();
        note("Higher smoothing follows more slowly; 0% follows directly. Offsets work with Spring off. Depth and roll use the average strength.");
        rs_first_person_save();
        info_row("Camera", fp.active ? "ours (FreeCamera)" : "game");
        info_row("Local skater", fp.skater ? "seen" : "not seen");
        snprintf(buf, sizeof(buf), "%u", fp.mode);
        info_row("Camera mode", buf);
        info_row("Status", fp.status[0] ? fp.status : "-");
        end_card();
    }
    if (tab == 2) {
        begin_card("NOCLIP AND NO BAIL", nullptr);
        bool fly = rs_skater_noclip() != 0;
        if (toggle_row("Noclip",
                       "Fly off the board, through anything. Close the menu: left stick moves where the camera looks, R2 / L2 up / down, "
                       "L3 boost. Wipeouts are refused while flying. Untested on console.",
                       fly, rs_skater_noclip_ready() != 0, "NO HOOK"))
            rs_skater_set_noclip(fly ? 1 : 0);
        bool nobail = rs_skater_no_bail() != 0;
        if (toggle_row("No Bail", "Prevent new wipeouts: the physics state selector never picks wipeout. Recover from a bail first.", nobail,
                       rs_skater_no_bail_ready() != 0, "WAITING"))
            rs_skater_set_no_bail(nobail ? 1 : 0);
        float speed = rs_skater_fly_speed();
        field("Flight speed", "Noclip's speed in m/s.");
        if (slider_float("##noclip-speed", &speed, 0.6f, 150.0f, "%.0f m/s"))
            rs_skater_set_fly_speed(speed);
        info_row("Noclip hook", nc.hooked && nc.layout_ok ? "ready" : "missing");
        snprintf(buf, sizeof(buf), "%llu / %llu", (unsigned long long)nc.physics_calls, (unsigned long long)nc.flight_steps);
        info_row("Physics ticks / flight steps", buf);
        static const char *const k_substates[] = {"-", "ground", "slide", "falling", "other"};
        info_row("Off-board state", k_substates[nc.substate < 5 ? nc.substate : 0]);
        info_row("Noclip status", nc.status[0] ? nc.status : "-");
        snprintf(buf, sizeof(buf), "%llu", rs_no_bail_filtered());
        info_row("Wipeouts refused", buf);
        info_row("No Bail hook", rs_no_bail_hooked() ? "ready" : "missing");
        end_card();
    }
    if (tab == 2) {
        begin_card("BOOSTS", "Off the board only for now. Untested on console.");
        float boost_forward = cfg_value("boost_forward", 15.0f), boost_up = cfg_value("boost_up", 8.0f); // the binds use the same amounts
        field("Forward boost");
        if (slider_float("##forward-velocity", &boost_forward, 1.0f, 100.0f, "+%.0f", 1))
            cfg_value_set("boost_forward", boost_forward);
        field("Up boost");
        if (slider_float("##up-velocity", &boost_up, 1.0f, 60.0f, "+%.0f", 1))
            cfg_value_set("boost_up", boost_up);
        const RowButton buttons[2] = {{"FORWARD BOOST", true, false, "Adds the forward speed once."},
                                      {"UP BOOST", true, false, "Adds the up speed once."}};
        const int pressed = button_row("boosts", buttons, 2);
        if (pressed == 0)
            rs_skater_boost(boost_forward, 0.0f);
        if (pressed == 1)
            rs_skater_boost(0.0f, boost_up);
        cfg_toggle("Revert Boost",
                   "Speed boost when you land an auto revert (+1.5 m/s) or a board bend (+2 to +2.6 m/s). Needs the noclip and "
                   "No Bail hooks. Untested on console.",
                   "revert_boost");
        note("Dark Pop is on SANDBOX > TUNE > TRICKLINING EXTRAS.");
        end_card();
    }
    if (tab == 3) {
        static WornItem worn[RS_WORN_MAX];
        int preset = -1;
        const int n = worn_items_copy(worn, RS_WORN_MAX, &preset);
        snprintf(buf, sizeof(buf), "Preset %d", preset + 1);
        begin_card("WORN ITEMS", n >= 0 ? buf : nullptr);
        if (n < 0)
            note("Not read yet: the skater presets are not loaded. Untested on console.");
        else if (!n)
            note("The selected preset has no item.");
        for (int i = 0; i < n; i++)
            info_row(worn[i].slot, worn[i].name);
        end_card();
        draw_item_browser_card();
    }
    end_tabs();
}

static void draw_sandbox_page(void) {
    static const char *const k_tabs[] = {"TUNE", "PRACTICE", "MAP & HUD"};
    const int tab = category_tabs(k_tabs, 3);
    char buf[96];
    if (tab == 0) {
        begin_card("PHYSICS TUNING", nullptr);
        not_yet("Presets and dials", "Tune the game's feel: presets, dials and switches.");
        end_card();
        begin_card("TRICKLINING EXTRAS", "What Skate 3's tricklining had");
        cfg_toggle("Dark Pop",
                   "Catch a flip dark, press D-pad Left, Down or Right in the air and land it dark: the skater is thrown back up. "
                   "Turn the board back over to land normally. Needs the No Bail hook. Untested on console.",
                   "dark_pop");
        RsDarkPopStatus dp = {};
        rs_dark_pop_status(&dp);
        info_row("Hook", rs_no_bail_hooked() ? "ready" : "missing");
        if (dp.board_ok)
            snprintf(buf, sizeof(buf), "%.2f", (double)dp.board_up);
        else
            snprintf(buf, sizeof(buf), "-");
        info_row("Board up (in the air)", buf);
        info_row("Armed", dp.armed ? "yes" : "no");
        snprintf(buf, sizeof(buf), "%llu / %llu", (unsigned long long)dp.routes, (unsigned long long)dp.pops);
        info_row("Dark landings / pops", buf);
        end_card();
    }
    if (tab == 1) {
        begin_card("GAME SPEED", "Slow motion for learning a line");
        float game_speed = rs_skater_game_speed();
        field("Speed", "How fast the whole game runs: 1x is normal. Never in an online session. Untested on console.");
        if (slider_float("##game-speed", &game_speed, 0.1f, 1.0f, "x%.2f", 0.05))
            rs_skater_set_game_speed(game_speed);
        if (primary_button("NORMAL SPEED", game_speed < 0.999f))
            rs_skater_set_game_speed(1.0f);
        RsSimTime sim = {};
        rs_skater_sim_time(&sim);
        if (sim.ready) {
            snprintf(buf, sizeof(buf), "%.3f", (double)sim.time_scale);
            info_row("TimeScale", buf);
            snprintf(buf, sizeof(buf), "%u / s", sim.sim_rate);
            info_row("Sim rate", buf);
            snprintf(buf, sizeof(buf), "%.0f", (double)sim.max_sim_fps);
            info_row("Max sim fps", buf);
        } else {
            info_row("Settings", "not found yet");
        }
        end_card();
        begin_card("MARKERS", "Five spots per map, kept between sessions");
        cfg_toggle("Return after a bail", "1.5 s after a wipeout, back to the selected marker. Does nothing while that slot is empty. Untested on console.",
                   "return_after_bail");
        {
            // ReSkate trainer markers (trainer.cpp marker save / go / clear / slot), per map. The waypoint of the pause map is not located.
            const char *map = rs_skater_map();
            info_row("Map", *map ? map : "no level");
            int slot = rs_skater_marker_slot() + 1;
            field("Slot", "The marker the buttons and the return after a bail use.");
            if (stepper("##marker-slot", &slot, 1, RS_MARKER_SLOTS, "%d", 1.0))
                rs_skater_marker_select(slot - 1);
            float at[3], here[3];
            for (int i = 0; i < RS_MARKER_SLOTS; i++) {
                char name[16];
                snprintf(name, sizeof(name), "Marker %d%s", i + 1, i == rs_skater_marker_slot() ? " *" : "");
                if (rs_skater_marker(i, at))
                    snprintf(buf, sizeof(buf), "%.1f  %.1f  %.1f", (double)at[0], (double)at[1], (double)at[2]);
                info_row(name, rs_skater_marker(i, nullptr) ? buf : "empty");
            }
            const int sel = rs_skater_marker_slot();
            const bool there = rs_skater_position(here) != 0 && *map;
            const bool idle = rs_skater_teleport_ready() && !rs_skater_teleport_pending();
            const RowButton b[3] = {{"SAVE HERE", there, false, "Keep where your skater stands now in the selected slot."},
                                    {"GO THERE", idle && rs_skater_marker(sel, nullptr), false, "Put your skater on the selected marker, same heading."},
                                    {"CLEAR", rs_skater_marker(sel, nullptr) != 0, false, "Empty the selected slot."}};
            const int hit = button_row("tp-marker", b, 3);
            if (hit == 0)
                rs_skater_marker_set(sel, here);
            else if (hit == 1)
                rs_skater_go_to_spot();
            else if (hit == 2)
                rs_skater_marker_clear(sel);
        }
        end_card();
    }
    if (tab == 2) {
        begin_card("HUD AND LAST JUMP", "Measured from the skater's position each tick. Untested on console.");
        cfg_toggle("Speed and air HUD", "Speed, and the last jump's air time and height, in the top-left corner while you skate (menu closed).",
                   "speed_hud");
        cfg_toggle("Imperial units", "Speed in mph and height in feet instead of km/h and metres.", "speed_hud_imperial");
        {
            // ReSkate Trainer jump read-out, measured from the skater's position each tick (speed_hud.c); needs the HUD switch above.
            RsJump j = {};
            const bool imperial = cfg_enabled("speed_hud_imperial");
            const double sp = imperial ? 2.23694 : 3.6, ln = imperial ? 3.28084 : 1.0;
            const char *su = imperial ? "mph" : "km/h", *lu = imperial ? "ft" : "m";
            if (rs_speed_hud_jump(&j)) {
                snprintf(buf, sizeof(buf), "%.1f %s at %.0f deg", (double)j.takeoff_speed * sp, su, (double)j.takeoff_angle);
                info_row("Takeoff", buf);
                snprintf(buf, sizeof(buf), "%.2f s, %.2f %s high", (double)j.air, (double)j.height * ln, lu);
                info_row("Air", buf);
                snprintf(buf, sizeof(buf), "%.1f %s (best %.1f), drop %.1f %s", (double)j.distance * ln, lu, (double)j.best_distance * ln,
                         (double)j.drop * ln, lu);
                info_row("Distance", buf);
                snprintf(buf, sizeof(buf), "%.1f %s", (double)j.landing_speed * sp, su);
                info_row("Landing", buf);
                snprintf(buf, sizeof(buf), "spin %.0f deg, flip %.0f deg", (double)j.spin, (double)j.flip);
                info_row("Turned", buf);
            } else {
                note(cfg_enabled("speed_hud") ? "No jump yet (0.25 s in the air or more)." : "Turn on the Speed and air HUD to measure jumps.");
            }
        }
        end_card();
        begin_card("SCORE HUD", "The game's line score as it is written");
        RsScoreHud hud = {};
        rs_score_hud(&hud);
        if (hud.ready) {
            snprintf(buf, sizeof(buf), "%.0f x%.1f%s%s", (double)hud.line_score, (double)hud.multiplier, hud.action ? " live" : "",
                     hud.slam ? " SLAM" : "");
            info_row("Line", buf);
            snprintf(buf, sizeof(buf), "%s %s", hud.header[0] ? hud.header : "-", hud.descriptor);
            info_row("Sequence", buf);
            snprintf(buf, sizeof(buf), "%u / %u", hud.landed, hud.broken);
            info_row("Tricks ok / broken", buf);
            snprintf(buf, sizeof(buf), "%.0f (x%.1f)", (double)hud.last_points, (double)hud.last_multiplier);
            info_row("Last trick", buf);
        } else {
            info_row("Score HUD", cfg_enabled("score_hud") ? "not found yet" : "off");
        }
        end_card();
        begin_card("TRICK FEED", "The score HUD's trick list");
        cfg_toggle("Trick feed", "Reads each trick the game writes to its trick list (newest first). Untested on console.", "trick_feed");
        info_row("Hook", rs_trick_feed_hooked() ? "ready" : "missing");
        RsTrickNote notes[8];
        int note_count = rs_trick_feed(notes, 8);
        for (int i = 0; i < note_count; i++) {
            const char *what = notes[i].kind == 'n' ? "trick" : notes[i].kind == 's' ? "side" : notes[i].kind == 'l' ? "landing"
                             : notes[i].kind == 'b' ? "body spin" : notes[i].kind == 'r' ? "board spin" : notes[i].kind == 'k' ? "stance"
                             : "modifier";
            info_row(what, notes[i].text);
        }
        end_card();
    }
    end_tabs();
}

static void draw_addons_page(void) {
    static const char *const k_tabs[] = {"ALL ADDONS", "MUSIC"};
    const int tab = category_tabs(k_tabs, 2);
    if (tab == 0) {
        begin_card("MUSIC", "Your own files and radio through the game's music player.");
        if (primary_button("OPEN MUSIC", true, "Open MUSIC."))
            s_tabs[PAGE_ADDONS] = 1, s_tab_focus = 1;
        end_card();
    }
    if (tab == 1) {
        begin_card("NOW PLAYING", "Untested on console");
        bool on = music_enabled() != 0;
        if (toggle_row("Music player", "Plays your .ogg and .wav files from /data/OrbiSkate/music/ (16-bit WAV). Untested on console.", on))
            music_set_enabled(on);
        if (on) {
            const int count = music_track_count(), current = music_current();
            char buf[128];
            int pos, len;
            music_position(&pos, &len);
            info_row("Track", current >= 0 ? music_track_name(current) : "-");
            snprintf(buf, sizeof(buf), "%d:%02d / %d:%02d", pos / 60, pos % 60, len / 60, len % 60);
            info_row("Time", current >= 0 ? buf : "-");
            info_row("Status", music_status());
            const RowButton controls[] = {{"PREVIOUS", count > 0, false, "Start of the track, or the one before in its first 3 s."},
                                          {music_paused() ? "RESUME" : "PAUSE", current >= 0, music_paused() != 0, nullptr},
                                          {"NEXT", count > 0, false, nullptr},
                                          {"STOP", current >= 0, false, nullptr}};
            switch (button_row("##music-controls", controls, 4)) {
            case 0: music_previous(); break;
            case 1: music_pause_toggle(); break;
            case 2: music_next(); break;
            case 3: music_stop(); break;
            }
            int v = music_volume();
            field("Volume", "On top of the console volume.");
            if (stepper("##music-volume", &v, 0, 100, "%d%%", 5.0))
                music_volume_set(v);
            bool shuffle = music_shuffle() != 0;
            if (toggle_row("Shuffle", "The next track is picked at random (this boot).", shuffle))
                music_shuffle_set(shuffle);
            note("The game's own music keeps playing: turn it down in the game's audio options.");
        }
        end_card();
        if (on) {
            begin_card("QUEUE", "/data/OrbiSkate/music/, in name order");
            const int count = music_track_count(), current = music_current();
            for (int i = 0; i < count; i++) {
                char id[16];
                snprintf(id, sizeof(id), "##track-%d", i);
                if (list_row(id, music_track_name(i), i == current ? (music_paused() ? "paused" : "playing") : "", i == current, true))
                    music_play(i);
            }
            if (!count)
                note("No .ogg or .wav file in /data/OrbiSkate/music/ (copy them by FTP).");
            if (primary_button("RESCAN FOLDER", true, "Read the folder again (stops the music)."))
                music_rescan();
            end_card();
        }
    }
    end_tabs();
}

// The launcher's mod manager in game (features/mods/live.h): the mods in /data/OrbiSkate/mods/ in mods.json's order, the
// catalog it installs from, and the live merge. Disk and network run on the mods' own threads; the page keeps copies.
// A plugin's page (reskate.menu.page): its widgets as its function last made them, the ones before its first card in a
// card of the page's title. A toggle switched or a button pressed goes back to the plugin's next run.
static void draw_plugin_page(int plugin, const char *title) {
    static RsPageWidget w[RS_PAGE_WIDGETS]; // ~40 KB: not on the overlay thread's stack; s_hint points into it
    const int count = plugins_page(plugin, w, RS_PAGE_WIDGETS);
    ImGui::PushID(plugin);
    bool open = false;
    for (int i = 0; i < count; i++) {
        const RsPageWidget &x = w[i];
        if (open && x.kind == RS_PW_CARD)
            end_card();
        if (x.kind == RS_PW_CARD || !open)
            begin_card(x.kind == RS_PW_CARD ? x.text : title, x.kind == RS_PW_CARD ? x.help : nullptr), open = true;
        ImGui::PushID(i);
        switch (x.kind) {
        case RS_PW_HEADING: heading(x.text); break;
        case RS_PW_LABEL:
            ImGui::PushTextWrapPos(0);
            ImGui::TextUnformatted(x.text);
            ImGui::PopTextWrapPos();
            break;
        case RS_PW_SEPARATOR: ImGui::Separator(); break;
        case RS_PW_NOTE: note(x.text); break;
        case RS_PW_WARN: warn(x.text); break;
        case RS_PW_INFO: info_row(x.text, x.help); break;
        case RS_PW_TOGGLE: {
            bool on = x.on;
            if (toggle_row(x.text, x.help, on))
                plugins_page_act(x.id, on);
            break;
        }
        case RS_PW_BUTTON:
            if (primary_button(x.text))
                plugins_page_act(x.id, 1);
            break;
        case RS_PW_SLIDER: {
            float v = x.value;
            field(x.text, x.help[0] ? x.help : nullptr);
            if (slider_float("##slider", &v, x.low, x.high, x.format, x.step))
                plugins_page_set(x.id, v);
            break;
        }
        }
        ImGui::PopID();
    }
    if (!open) {
        begin_card(title, nullptr);
        note(count < 0 ? "Building the page..." : "The page is empty.");
    }
    end_card();
    ImGui::PopID();
}

static void draw_mods_page(void) {
    static ModsRow rows[64];
    static int row_count = -1, row_sel;
    static unsigned rows_serial = ~0u;
    static ModsPackage *catalog; // libc heap: ~6000 entries (2.6 MB) on Thunderstore
    static int catalog_count, catalog_cap, catalog_sel = -1, catalog_seen;
    static unsigned catalog_serial = ~0u;
    char buf[160];
    const unsigned serial = mods_serial();
    if (serial != rows_serial || row_count < 0) {
        const int n = mods_installed(rows, 64);
        if (n >= 0) // -1: an install or a merge holds the folder, the last copy stays
            row_count = n, rows_serial = serial, row_sel = row_sel < n ? row_sel : 0;
    }
    const bool busy = mods_busy(), jobs = mods_job_running() != 0;
    char message[200];
    mods_message(message, sizeof(message));

    static const char *const k_tabs[] = {"INSTALLED", "GET MODS", "PLUGINS"};
    const int tab = category_tabs(k_tabs, 3);
    if (tab == 0) {
        begin_card("INSTALLED MODS", "Top of the list wins when two mods change the same file");
        if (row_count <= 0)
            note(row_count < 0 ? "Reading /data/OrbiSkate/mods/..." : "No mod in /data/OrbiSkate/mods/: get one in GET MODS.");
        for (int i = 0; i < row_count; i++) {
            char id[16];
            snprintf(id, sizeof(id), "##mod-%d", i);
            snprintf(buf, sizeof(buf), "%s%s%s", rows[i].enabled ? "on" : "off", rows[i].version[0] ? "   v" : "", rows[i].version);
            if (list_row(id, rows[i].name, buf, i == row_sel, true))
                row_sel = i;
        }
        if (row_count > 0) {
            const ModsRow &m = rows[row_sel];
            const RowButton edit[] = {{m.enabled ? "DISABLE" : "ENABLE", !busy, false, "Takes effect on the next apply or boot."},
                                      {"MOVE UP", !busy && row_sel > 0, false, "Higher priority."},
                                      {"MOVE DOWN", !busy && row_sel + 1 < row_count, false, "Lower priority."}};
            switch (button_row("##mod-edit", edit, 3)) {
            case 0: mods_set_enabled(m.name, !m.enabled); break;
            case 1:
                if (mods_move(m.name, -1) == 0)
                    row_sel--;
                break;
            case 2:
                if (mods_move(m.name, +1) == 0)
                    row_sel++;
                break;
            }
        }
        end_card();
        begin_card("APPLY", "Merges the enabled mods into the patch the game loads. Untested on console.");
        const RowButton apply[] = {{"APPLY NOW", !busy, false, "Merge now; the levels loaded after it use the result."},
                                   {"APPLY + RELOAD", !busy, false, "Merge now, then load the current level again."}};
        switch (button_row("##mods-apply", apply, 2)) {
        case 0: mods_request_apply(false); break;
        case 1: mods_request_apply(true); break;
        }
        char status[96];
        info_row("Status", mods_status(status, sizeof(status)) ? status : busy ? "Waiting to merge" : "Idle");
        if (message[0])
            note(message);
        end_card();
    }
    if (tab == 1) {
        const int state = mods_catalog_state();
        if (state == 2 && (catalog_seen != 2 || serial != catalog_serial)) { // a new listing, or a mod installed since
            const int n = mods_catalog_count();
            if (n > catalog_cap) {
                ModsPackage *grown = (ModsPackage *)realloc(catalog, (size_t)n * sizeof(ModsPackage));
                if (grown)
                    catalog = grown, catalog_cap = n;
            }
            catalog_count = 0;
            for (int i = 0; i < n && i < catalog_cap; i++)
                if (mods_catalog_get(i, &catalog[catalog_count]) == 0)
                    catalog_count++;
            catalog_serial = serial;
            catalog_sel = catalog_sel < catalog_count ? catalog_sel : -1;
        }
        catalog_seen = state;
        begin_card("CATALOG", "Thunderstore, ReSkate community (the launcher's list)");
        keyboard_running(); // a typed search lands in s_mods_search
        if (message[0])
            note(message);
        if (state == 0 || state == 3) {
            if (state == 3)
                note("The catalog could not be fetched.");
            if (primary_button(state == 3 ? "TRY AGAIN" : "LOAD CATALOG", !jobs, "Downloads the list of mods (a few MB)."))
                mods_catalog_request();
        } else if (state == 1) {
            note("Loading the catalog...");
        } else {
            if (!catalog_count)
                note("The catalog is empty.");
            // One page drawn per frame: all ~6000 rows filled ImGui's draw list until an allocation failed (crash of
            // 2026-11-22, memcpy to NULL under the menu draw).
            enum { kPage = 30 };
            static int page;
            static char last_search[65];
            if (strcmp(last_search, s_mods_search))
                snprintf(last_search, sizeof(last_search), "%s", s_mods_search), page = 0, catalog_sel = -1;
            search_row("mods-search", s_mods_search, IME_FOR_MODS_SEARCH, "Search mods");
            const size_t len = strlen(s_mods_search);
            auto has = [len](const char *text) {
                for (; *text; text++)
                    if (!strncasecmp(text, s_mods_search, len))
                        return true;
                return false;
            };
            int found = 0;
            for (int i = 0; i < catalog_count; i++) {
                const ModsPackage &k = catalog[i];
                if (len && !has(k.title) && !has(k.owner) && !has(k.id))
                    continue;
                const int at = found++;
                if (at < page * kPage || at >= (page + 1) * kPage)
                    continue;
                // The chosen mod opens under its row.
                snprintf(buf, sizeof(buf), "%s, %.1f MB, %llu downloads", k.owner, (double)k.size / (1024.0 * 1024.0), k.downloads);
                info_row("By", buf);
                if (k.description[0])
                    note(k.description);
                if (primary_button(k.installed ? "INSTALL AGAIN" : "INSTALL", !jobs && !busy,
                                   "Downloads it and its dependencies into /data/OrbiSkate/mods/, then enables it."))
                    mods_install_async(k.id);
            }
            const int pages = found ? (found + kPage - 1) / kPage : 1;
            page = page < pages ? page : pages - 1;
            snprintf(buf, sizeof(buf), "%d mods, page %d of %d.", found, page + 1, pages);
            note(buf);
            const RowButton nav[2] = {{"PREVIOUS PAGE", page > 0, false, nullptr}, {"NEXT PAGE", page + 1 < pages, false, nullptr}};
            switch (button_row("##mods-pages", nav, 2)) {
            case 0: page--, catalog_sel = -1; break;
            case 1: page++, catalog_sel = -1; break;
            }
        }
        end_card();
    }
    if (tab == 2) {
        static int shown = -1;
        int plugin[16], at = -1;
        char titles[16][32];
        const int pages = plugins_pages(plugin, titles, 16);
        begin_card("PLUGIN PAGES", "Settings of the running Luau plugins");
        if (!pages)
            note("No running plugin has a page.");
        for (int i = 0; i < pages; i++) {
            char id[16];
            snprintf(id, sizeof(id), "##page-%d", i);
            if (list_row(id, titles[i], "", plugin[i] == shown, true))
                shown = plugin[i];
            if (plugin[i] == shown)
                at = i;
        }
        end_card();
        if (at < 0 && pages)
            shown = plugin[0], at = 0;
        if (at >= 0)
            draw_plugin_page(shown, titles[at]);
    }
    end_tabs();
}

// ReSkate's developer console (Extension/Console/commands.cpp, overlay_console.cpp): the command line comes from the system
// keyboard, runs on the next client tick (features/console), and its output stays here. Untested on console.
static void draw_console_card(void) {
    begin_card("CONSOLE", "Commands run on the game thread");
    keyboard_running(); // a typed line goes to console_submit
    if (primary_button("TYPE A COMMAND", s_ime_for <= IME_FOR_NONE, "Opens the keyboard. Try: commands, help tp, noclip 1."))
        open_keyboard(IME_FOR_CONSOLE, "Console command", "", 64);
    if (s_console_busy)
        warn("The previous command has not run yet: is a level loaded?");
    char rows[8][RS_CONSOLE_TEXT];
    const int recent = console_history(rows, 8);
    for (int i = 0; i < recent; i++) {
        char id[16];
        snprintf(id, sizeof(id), "hist%d", i);
        if (list_row(id, rows[i], "Cross: run again", false, true))
            s_console_busy = !console_submit(rows[i]);
    }
    end_card();
    begin_card("OUTPUT", nullptr);
    static char lines[RS_CONSOLE_LINES][RS_CONSOLE_TEXT];
    const int n = console_lines(lines, RS_CONSOLE_LINES);
    if (!n)
        note("Nothing yet.");
    for (int i = n - 1; i >= 0; i--) // newest first: no scrolling to see what a command printed
        (strncmp(lines[i], "error:", 6) ? note : warn)(lines[i]);
    end_card();
}

static void draw_settings_page(void) {
    static const char *const k_tabs[] = {"CONTROLS", "SCREEN", "PERFORMANCE", "CONSOLE"};
    const int tab = category_tabs(k_tabs, 4);
    char buf[96];
    if (tab == 0) {
        begin_card("MENU", nullptr);
        static const char *const k_combo_names[] = {"L3 + R3", "L2 + RIGHT", "CUSTOM: choose your keybind"};
        static int combo_mode = -1, combo_before = 0;
        static bool combo_capturing = false;
        if (combo_mode < 0)
            combo_mode = (int)cfg_value("menu_combo_mode", 0);
        uint32_t cap_mask = 0;
        const int cap = s_bind_capturing >= 0 ? 0 : overlay_pad_combo_capture_poll(&cap_mask); // a bind capture owns the poll
        if (cap == 2) { // pressed together, released: kept
            cfg_value_set("menu_combo_custom", (float)cap_mask);
            cfg_value_set("menu_combo_mode", 2.0f);
            overlay_pad_combo_set(2, cap_mask);
            combo_capturing = false;
        } else if (cap == 3) { // timeout or Circle: back to what it was
            combo_mode = combo_before;
            combo_capturing = false;
        }
        if (!combo_capturing && s_bind_capturing < 0 && choice_row("Open the menu with", "Press to change. Closing the menu uses the same buttons.", combo_mode, k_combo_names, 3)) {
            if (combo_mode == 2) {
                combo_before = (int)cfg_value("menu_combo_mode", 0); // the saved mode, restored on cancel
                combo_capturing = true;
                overlay_pad_combo_capture_start();
            } else {
                cfg_value_set("menu_combo_mode", (float)combo_mode);
                overlay_pad_combo_set(combo_mode, 0);
            }
        } else if (combo_capturing) {
            ImGui::TextUnformatted("Press two or more buttons together, then release them (5 s, Circle alone cancels).");
        }
        {
            char combo[48];
            overlay_pad_combo_name(combo, sizeof(combo));
            info_row(combo, "Open and close the menu");
        }
        info_row("L1 / R1", "Pages");
        info_row("L2 / R2", "Sections");
        info_row("Circle", "Back to HOME, then close");
        info_row("Right stick", "Scroll");
        end_card();
        begin_card("BINDS", "Two buttons or more, pressed together");
        static const struct {
            int id;
            const char *label, *hint;
        } k_binds[] = {{OVERLAY_BIND_PTT, "Push to talk", "Open the microphone while held (VOICE > Push to talk). Untested on console."},
                       {OVERLAY_BIND_VOICE_MUTE, "Toggle voice mute", "Mute or unmute your microphone."},
                       {OVERLAY_BIND_NAMETAGS, "Toggle nametags", "Nametags on or off."},
                       {OVERLAY_BIND_NAMETAG_DOTS, "Toggle nametag dots", "Nametag dots on or off."},
                       {OVERLAY_BIND_FREECAM, "Toggle freecam", "Leave your skater and fly the camera, or give it back."},
                       {OVERLAY_BIND_NOCLIP, "Toggle noclip", "Fly through anything (SKATER > NOCLIP)."},
                       {OVERLAY_BIND_HIDE_HUD, "Hide HUD", "Hide or show the game's interface. Untested as a bind."},
                       {OVERLAY_BIND_CHALLENGES, "Show / hide challenges", "Challenges on or off in the world (PROGRESS > CHALLENGES). Saved progress is kept. Untested."},
                       {OVERLAY_BIND_TIME_OF_DAY, "Next time of day", "Next of the eight times of day (needs a level)."},
                       {OVERLAY_BIND_FIRST_PERSON, "First person", "See through your skater's eyes, or give the camera back."},
                       {OVERLAY_BIND_NO_BAIL, "No Bail", "Never wipe out, on or off."},
                       {OVERLAY_BIND_BOOST_FORWARD, "Forward Boost", "SKATER > CHEATS > BOOSTS forward amount, once. Off the board only. Untested."},
                       {OVERLAY_BIND_BOOST_UP, "Up Boost", "SKATER > CHEATS > BOOSTS up amount, once. Off the board only. Untested."}};
        static const char *const k_clash[] = {"", "That is the menu combo.", "That is the chat scroll (L1 + R1).", "Another bind uses it."};
        static int clash = 0;
        uint32_t bind_mask = 0;
        const int bcap = s_bind_capturing >= 0 ? overlay_pad_combo_capture_poll(&bind_mask) : 0;
        if (bcap == 2) {
            clash = overlay_pad_bind_set(s_bind_capturing, bind_mask);
            s_bind_capturing = -1;
        } else if (bcap == 3) {
            s_bind_capturing = -1;
        }
        for (const auto &b : k_binds) {
            char name[48];
            overlay_pad_mask_name(overlay_pad_bind_mask(b.id), name, sizeof(name));
            const char *names[1] = {s_bind_capturing == b.id ? "Press the buttons..." : name};
            int index = 0;
            if (choice_row(b.label, b.hint, index, names, 1) && s_bind_capturing < 0 && !combo_capturing) {
                s_bind_capturing = b.id;
                clash = 0;
                overlay_pad_combo_capture_start();
            }
        }
        if (s_bind_capturing >= 0)
            ImGui::TextUnformatted("Press two or more buttons together, then release them (5 s, Circle alone cancels).");
        else if (clash)
            warn(k_clash[clash]);
        const RowButton clear = {"CLEAR ALL BINDS", s_bind_capturing < 0, false, "Unbind every bind above."};
        if (button_row("binds-clear", &clear, 1) == 0)
            for (const auto &b : k_binds)
                overlay_pad_bind_set(b.id, 0);
        note("Binds do nothing while the menu is open. Defaults: none.");
        end_card();
    }
    if (tab == 1) {
        begin_card("ON SCREEN", nullptr);
        bool hud_hidden = rs_skater_hud_hidden() != 0;
        if (toggle_row("Hide game UI", "Keep the view clear for riding and captures. The menu stays.", hud_hidden,
                       rs_skater_hud_ready() != 0, "WAITING"))
            rs_skater_set_hud_hidden(hud_hidden ? 1 : 0);
        end_card();
        begin_card("STRETCHED RESOLUTION", "3D picture only, the HUD keeps its shape");
        {
            static const char *const k_ratio[RS_STRETCH_MODES] = {"OFF (16:9)", "4:3", "5:4", "16:10"};
            int mode = rs_stretch_mode();
            if (!rs_stretch_hooked())
                not_yet("Aspect ratio", cfg_enabled("stretch_hooks") ? "Not hooked, see the log." : "Off (stretch_hooks=0).");
            else if (choice_row("Aspect ratio", "The 3D picture is drawn for this ratio and stretched to fill the screen."
                                " Applies at once (refresh forced), else at the next map load.", mode, k_ratio, RS_STRETCH_MODES))
                rs_stretch_set(mode);
        }
        end_card();
        begin_card("MENU SIZE", "This session");
        field("Menu size");
        slider_float("##menu-scale", &s_menu_scale, 0.75f, 1.35f, "x%.2f", 0.05);
        end_card();
        begin_card("REPLAY VIDEO", "Records the screen to /data/OrbiSkate/replays as a Motion JPEG AVI (960x540, no audio).");
        bool recording = video_export_active();
        if (toggle_row("Record the screen", "Start or stop a capture. Frames the encoder cannot keep up with are dropped.", recording))
            video_export_toggle();
        RsVideoExportStatus ve = {};
        video_export_status(&ve);
        buf[0] = 0;
        if (ve.active)
            snprintf(buf, sizeof(buf), "%u frames, %.1f fps", (unsigned)ve.frames, ve.fps);
        else if (ve.path[0])
            snprintf(buf, sizeof(buf), "%u frames, %.1f MB", (unsigned)ve.frames, ve.mb);
        if (buf[0])
            info_row(ve.active ? "Recording" : "Last capture", buf);
        if (ve.path[0]) {
            const char *rel = strstr(ve.path, "/replays/");
            info_row("File", rel ? rel + 1 : ve.path); // "replays/replay-....avi"
        }
        if (ve.dropped || ve.errors || ve.grab_failed) {
            snprintf(buf, sizeof(buf), "%u dropped, %u errors, %u no grab", (unsigned)ve.dropped, (unsigned)ve.errors,
                     (unsigned)ve.grab_failed);
            info_row("Missed", buf);
        }
        if (ve.grab_ms > 0.0 || ve.encode_ms > 0.0) {
            snprintf(buf, sizeof(buf), "grab %.2f ms, encode %.2f ms", ve.grab_ms, ve.encode_ms);
            info_row("Per frame", buf);
        }
        if (!overlay_grab_supported())
            info_row("Overlay", "no display buffer seen yet");
        end_card();
    }
    if (tab == 2) {
        begin_card("FRAME RATE", nullptr);
        info_row("60 fps (replay editor disabled)", "Pooka's optimized initfs, through the AFR plugin.");
        static float s_render_scale = 1.0f;
        static bool s_scale_on;
        if (toggle_row("Lower render scale (session)", "Render below the screen's resolution.", s_scale_on))
            fps60_set_render_scale(s_scale_on ? s_render_scale : 0);
        ImGui::BeginDisabled(!s_scale_on);
        field("Render scale");
        if (slider_float("##render-scale", &s_render_scale, 0.5f, 1.0f, "%.2f", 0.05) && s_scale_on)
            fps60_set_render_scale(s_render_scale);
        ImGui::EndDisabled();
        snprintf(buf, sizeof(buf), "%.2f", (double)fps60_render_scale());
        info_row("Render scale", buf);
        snprintf(buf, sizeof(buf), "%.1f", (double)overlay_flip_rate());
        info_row("Frame rate", buf);
        end_card();
        begin_card("GAMEPLAY", "The game's own switches");
        cfg_toggle("Activities", "The game's dev activity switches: also turns on unfinished prototype challenges.", "gameplay_activities");
        cfg_toggle("Throwdown modes", "S.K.A.T.E., Spot Battle and the host's parameter panel; 1 s join countdown.", "throwdown_modes");
        cfg_toggle("No idle kick", "Turns off the in-game timeouts and the inactivity kick to the title screen.", "local_timeouts");
        cfg_toggle("Skater collision", "Players collide with each other.", "party_collision");
        cfg_toggle("Player progression", "The game's progression graphs and competitive rank.", "gameplay_progression");
        cfg_toggle("Developer menus", "Dev-only menu, content browser, legacy progression menu, new map, old Build Kit browser.",
                   "gameplay_dev_menus");
        end_card();
        begin_card("PERFORMANCE", nullptr);
        cfg_toggle("Performance HUD",
                   "Client updates a second and their time (the game's, then OrbiSkate's), and the frame rate, top left with the menu "
                   "closed. Untested on console.",
                   "perf_hud");
        RsDebugUiStatus st = {};
        rs_debug_ui_fill_status(&st);
        snprintf(buf, sizeof(buf), "%llu ms", (unsigned long long)st.elapsed_ms);
        info_row("Uptime", buf);
        info_row("client_tick", st.client_tick_hooked ? "hooked" : "no");
        info_row("menu_execute", st.exec_hook_installed ? "hooked" : "no");
        info_row("menu_expression", st.menu_hook_installed ? "hooked" : "no");
        end_card();
    }
    if (tab == 3)
        draw_console_card();
    end_tabs();
}

static void draw_page_body(void) {
    switch (s_page) {
    case PAGE_HOME:
        draw_home_page();
        break;
    case PAGE_MAP:
        draw_map_page();
        break;
    case PAGE_BUILD:
        draw_build_page();
        break;
    case PAGE_SKATER:
        draw_skater_page();
        break;
    case PAGE_SANDBOX:
        draw_sandbox_page();
        break;
    case PAGE_ADDONS:
        draw_addons_page();
        break;
    case PAGE_ONLINE:
        draw_online_page();
        break;
    case PAGE_PROGRESS:
        draw_progress_page();
        break;
    case PAGE_MODS:
        draw_mods_page();
        break;
    case PAGE_SETTINGS:
        draw_settings_page();
        break;
    default:
        break;
    }
}

// ---------------------------------------------------------------- the frame around the page (draw_fullscreen)

static void wordmark(ImDrawList *draw, ImVec2 at, float size) {
    const int start = draw->VtxBuffer.Size;
    draw->AddText(s_title, size, ImVec2(at.x + px(2), at.y + px(3)), IM_COL32(0, 0, 0, 160), "ORBISKATE");
    draw->AddText(s_title, size, at, paper, "ORBISKATE");
    const ImVec2 extent = s_title->CalcTextSizeA(size, FLT_MAX, 0, "ORBISKATE");
    rotate_since(draw, start, -4.0f, ImVec2(at.x + extent.x * .5f, at.y + extent.y * .5f));
}

// The brushed title, tilted like the HUB's, with its subtitle beside it.
static void brushed_title(ImDrawList *draw, ImVec2 at, const char *text, const char *subtitle, float size) {
    const int start = draw->VtxBuffer.Size;
    draw->AddText(s_title, size, ImVec2(at.x + px(2), at.y + px(3)), IM_COL32(0, 0, 0, 160), text);
    draw->AddText(s_title, size, at, paper, text);
    const ImVec2 extent = s_title->CalcTextSizeA(size, FLT_MAX, 0, text);
    rotate_since(draw, start, -3.0f, ImVec2(at.x + extent.x * .5f, at.y + extent.y * .5f));
    if (subtitle)
        draw->AddText(s_body, px(14), ImVec2(at.x + extent.x + px(18), at.y + size * 0.5f), muted, subtitle);
}

// A PlayStation button as ReSkate draws it (the menu font has no cross, circle, square), the shoulders and triggers by name.
enum Glyph { GLYPH_CROSS, GLYPH_CIRCLE, GLYPH_SQUARE, GLYPH_TRIANGLE, GLYPH_L1, GLYPH_R1, GLYPH_L2, GLYPH_R2, GLYPH_R };
static float glyph(ImDrawList *draw, ImVec2 at, Glyph which) {
    const float size = px(22);
    const ImVec2 centre(at.x + size * .5f, at.y + size * .5f);
    if (which <= GLYPH_TRIANGLE) {
        static const ImU32 k_shape[4] = {IM_COL32(159, 185, 255, 255), IM_COL32(255, 154, 168, 255), IM_COL32(240, 166, 224, 255),
                                         IM_COL32(127, 224, 200, 255)};
        const ImU32 shape = k_shape[which];
        const float r = size * .24f, w = px(2);
        draw->AddCircleFilled(centre, size * .5f, IM_COL32(32, 32, 34, 255));
        if (which == GLYPH_CROSS) {
            draw->AddLine(ImVec2(centre.x - r, centre.y - r), ImVec2(centre.x + r, centre.y + r), shape, w);
            draw->AddLine(ImVec2(centre.x - r, centre.y + r), ImVec2(centre.x + r, centre.y - r), shape, w);
        } else if (which == GLYPH_CIRCLE) {
            draw->AddCircle(centre, r, shape, 0, w);
        } else if (which == GLYPH_SQUARE) {
            draw->AddRect(ImVec2(centre.x - r, centre.y - r), ImVec2(centre.x + r, centre.y + r), shape, 0, 0, w);
        } else {
            draw->AddTriangle(ImVec2(centre.x, centre.y - r * 1.1f), ImVec2(centre.x - r * 1.1f, centre.y + r * .8f),
                              ImVec2(centre.x + r * 1.1f, centre.y + r * .8f), shape, w);
        }
        return size;
    }
    static const char *const k_names[5] = {"L1", "R1", "L2", "R2", "R"};
    const char *name = k_names[which - GLYPH_L1];
    const ImVec2 text = s_bold->CalcTextSizeA(px(12), FLT_MAX, 0, name);
    const float width = text.x + px(14);
    draw->AddRectFilled(at, ImVec2(at.x + width, at.y + size), IM_COL32(45, 45, 47, 255), px(4));
    draw->AddText(s_bold, px(12), ImVec2(at.x + px(7), at.y + (size - text.y) * .5f), paper, name);
    return width;
}
// Buttons, then what they do, as one prompt (second glyph < 0: none). Returns the width drawn.
static float prompt(ImDrawList *draw, ImVec2 at, Glyph a, int b, const char *label) {
    float x = at.x + glyph(draw, at, a) + px(4);
    if (b >= 0)
        x += glyph(draw, ImVec2(x, at.y), (Glyph)b) + px(4);
    draw->AddText(s_bold, px(14), ImVec2(x + px(4), at.y + px(3)), paper, label);
    return x + px(4) + s_bold->CalcTextSizeA(px(14), FLT_MAX, 0, label).x - at.x;
}

static volatile int s_requested_page = -1;

extern "C" void debug_ui_menu_request_page(const char *name) {
    for (int i = 0; i < PAGE_COUNT; i++)
        if (!strcmp(k_page_names[i], name))
            s_requested_page = i;
}

extern "C" void debug_ui_menu_draw(int just_opened) {
    s_want_close = 0;
    if (just_opened) {
        s_page = s_requested_page >= 0 ? s_requested_page : PAGE_HOME;
        s_requested_page = -1;
        s_shoulders_armed = 0;
        s_focus_pending = 1;
    }
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    s_ui = 1.3f * (float)RS_UI_H / 1080.0f * s_menu_scale;
    s_hint = s_pending_hint = nullptr;
    s_tabbed = 0;

    // L1 / R1 step the pages, Circle goes back to HOME and then closes (ReSkate's draw_skate_menu).
    const bool l1 = g_pad.isButtonDown(0, BUTTON_L1), r1 = g_pad.isButtonDown(0, BUTTON_R1);
    if (!l1 && !r1)
        s_shoulders_armed = 1;
    const bool idle = !ImGui::IsAnyItemActive();
    if (idle && s_shoulders_armed && !(l1 && r1)) {
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false))
            open_page((s_page + PAGE_COUNT - 1) % PAGE_COUNT);
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false))
            open_page((s_page + 1) % PAGE_COUNT);
    }
    if (idle && !just_opened && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) {
        if (s_page != PAGE_HOME)
            open_page(PAGE_HOME);
        else
            s_want_close = 1;
    }

    ImGui::PushFont(s_body, px(17));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(px(10), px(7)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(8), px(8)));
    // A controller's focus in white: the theme's blue vanishes on blue tiles.
    ImGui::PushStyleColor(ImGuiCol_NavCursor, paper);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(8, 9, 11, 238));
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    if (just_opened)
        ImGui::SetNextWindowFocus();
    const bool began = ImGui::Begin("OrbiSkate###orbiskate-menu", nullptr,
                                    ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings);
    if (began) {
        if (s_focus_pending || s_tab_focus) { // a page or section change: the focus goes to the first control of the page body
            ImGui::FocusWindow(ImGui::GetCurrentWindow());
            ImGui::NavInitWindow(ImGui::GetCurrentWindow(), true);
            s_focus_pending = 0, s_tab_focus = 0;
        }
        const ImVec2 size = ImGui::GetWindowSize();
        const ImVec2 origin = ImGui::GetWindowPos();
        ImDrawList *draw = ImGui::GetWindowDrawList();
        const float bar = px(68), footer = px(56);
        draw->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + bar), IM_COL32(10, 10, 11, 255));
        draw->AddRectFilled(ImVec2(origin.x, origin.y + bar - px(1)), ImVec2(origin.x + size.x, origin.y + bar), tile_grey);
        wordmark(draw, ImVec2(origin.x + px(26), origin.y + px(16)), px(34));

        // The pages across the top, L1 and R1 at their ends; narrowed to fit beside the wordmark.
        const float wordmark_end = origin.x + px(26) + s_title->CalcTextSizeA(px(34), FLT_MAX, 0, "ORBISKATE").x + px(24);
        float text_size = px(16), tab_pad = px(16), tabs_width = 0;
        for (int i = 0; i < PAGE_COUNT; i++)
            tabs_width += s_bold->CalcTextSizeA(text_size, FLT_MAX, 0, k_page_names[i]).x + tab_pad * 2 + px(2);
        const float glyphs = px(36) * 2, room = origin.x + size.x - px(20) - wordmark_end;
        if (tabs_width + glyphs > room) {
            const float k = (room - glyphs) / tabs_width;
            text_size *= k, tab_pad *= k, tabs_width *= k;
        }
        const float tab_height = px(42), tab_y = origin.y + (bar - tab_height) * .5f;
        float x = origin.x + (size.x - tabs_width - glyphs) * .5f;
        x = x > wordmark_end ? x : wordmark_end;
        x += glyph(draw, ImVec2(x, tab_y + (tab_height - px(22)) * .5f), GLYPH_L1) + px(12);
        for (int i = 0; i < PAGE_COUNT; i++) {
            const ImVec2 text = s_bold->CalcTextSizeA(text_size, FLT_MAX, 0, k_page_names[i]);
            const float width = text.x + tab_pad * 2;
            const bool on = s_page == i;
            if (on)
                draw->AddRectFilled(ImVec2(x, tab_y), ImVec2(x + width, tab_y + tab_height), blue);
            draw->AddText(s_bold, text_size, ImVec2(x + tab_pad, tab_y + (tab_height - text.y) * .5f), on ? black : paper, k_page_names[i]);
            x += width + px(2);
        }
        glyph(draw, ImVec2(x + px(10), tab_y + (tab_height - px(22)) * .5f), GLYPH_R1);

        // The page, in a column; the rail's group of the page (PLAY, RIDE...) at its right.
        const float width = size.x - px(80) < px(1360) ? size.x - px(80) : px(1360);
        const float left = (size.x - width) * .5f;
        if (s_page != PAGE_HOME)
            brushed_title(draw, ImVec2(origin.x + left, origin.y + bar + px(16)), k_page_names[s_page], k_page_subtitles[s_page], px(44));
        if (const char *group = group_of(s_page))
            draw->AddText(s_bold, px(12), ImVec2(origin.x + size.x - left - s_bold->CalcTextSizeA(px(12), FLT_MAX, 0, group).x, origin.y + bar + px(20)),
                          IM_COL32(100, 102, 108, 255), group);
        const float top = bar + (s_page == PAGE_HOME ? px(24) : px(84));
        ImGui::SetCursorPos(ImVec2(left, top));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(px(16), px(13)));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(12), px(12)));
        ImGui::BeginChild("page", ImVec2(width, size.y - top - footer - px(12)), ImGuiChildFlags_NavFlattened);
        draw_page_body();
        if (!s_tabbed)
            pad_scroll();
        ImGui::EndChild();
        ImGui::PopStyleVar(2);

        // What the buttons do, then what the focused control does.
        const float foot = origin.y + size.y - footer;
        draw->AddRectFilled(ImVec2(origin.x, foot), ImVec2(origin.x + size.x, origin.y + size.y), IM_COL32(10, 10, 11, 255));
        draw->AddRectFilled(ImVec2(origin.x, foot), ImVec2(origin.x + size.x, foot + px(1)), tile_grey);
        const ImVec2 at(origin.x + left, foot + (footer - px(22)) * .5f);
        float across = 0;
        across += prompt(draw, ImVec2(at.x + across, at.y), GLYPH_CROSS, -1, "Select") + px(26);
        across += prompt(draw, ImVec2(at.x + across, at.y), GLYPH_CIRCLE, -1, s_page == PAGE_HOME ? "Close" : "Back") + px(26);
        across += prompt(draw, ImVec2(at.x + across, at.y), GLYPH_L1, GLYPH_R1, "Pages") + px(26);
        across += prompt(draw, ImVec2(at.x + across, at.y), GLYPH_L2, GLYPH_R2, "Sections") + px(26);
        across += prompt(draw, ImVec2(at.x + across, at.y), GLYPH_R, -1, "Scroll") + px(40);
        if (s_hint && s_hint[0]) {
            // Wrapped (two lines fit): a controller has no tooltip to read the rest in.
            const float hint_x = at.x + across, hint_w = origin.x + size.x - px(20) - hint_x;
            const ImVec2 hint_size = s_body->CalcTextSizeA(px(13), FLT_MAX, hint_w, s_hint);
            const float hint_y = foot + (footer - (hint_size.y < footer ? hint_size.y : footer)) * .5f;
            draw->PushClipRect(ImVec2(hint_x, foot), ImVec2(origin.x + size.x - px(20), origin.y + size.y), true);
            draw->AddText(s_body, px(13), ImVec2(hint_x, hint_y), muted, s_hint, nullptr, hint_w);
            draw->PopClipRect();
        }
    }
    ImGui::End();

    // A merge running (features/mods/live.h): the overlay's toast, here above the footer at the bottom right.
    char merging[96];
    if (mods_status(merging, sizeof(merging))) {
        ImDrawList *fg = ImGui::GetForegroundDrawList();
        const ImVec2 text = s_bold->CalcTextSizeA(px(16), FLT_MAX, 0, merging);
        const float right = io.DisplaySize.x - px(20), bottom = io.DisplaySize.y - px(56) - px(12);
        const ImVec2 a(right - text.x - px(24), bottom - text.y - px(16));
        fg->AddRectFilled(a, ImVec2(right, bottom), blue);
        fg->AddText(s_bold, px(16), ImVec2(a.x + px(12), a.y + px(8)), paper, merging);
    }
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(6);
    ImGui::PopFont();
}

// The Multiplayer page of the pause menu (ui.cpp rs_ui_page): the ONLINE page's own body, a section per tab (0 STATUS, 1 SESSION BROWSER
// and 2 HOST SESSION = halves of SESSION (s_session_part), 3 VOICE), under the game's title at 1080 lines. Returns 1 when it drew. The controller moves the focus as in the menu.
extern "C" int debug_ui_pause_page(int slot, int tab, int fresh) {
    int page, forced;
    if (slot == 0 && tab >= 0 && tab <= 3) { // STATUS, SESSION BROWSER and HOST SESSION (both from SESSION), VOICE
        page = PAGE_ONLINE;
        forced = tab == 0 ? 0 : tab == 3 ? 2 : 1;
        s_session_part = tab == 1 ? 2 : tab == 2 ? 1 : 0;
    } else if (slot == 1 && tab >= 1 && tab <= 4) { // Mod Options: WORLD, PARKS, PLAYER, ONLINE; MAPS is drawn by ui.cpp
        static const int k_pages[] = {PAGE_MAP, PAGE_MAP, PAGE_SKATER, PAGE_ONLINE};
        static const int k_forced[] = {2, 1, 0, 0}; // TIME AND WEATHER, ROTATING PARKS
        page = k_pages[tab - 1], forced = k_forced[tab - 1];
    } else {
        return 0;
    }
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    s_ui = 1.3f * s_menu_scale;
    s_hint = s_pending_hint = nullptr;
    s_tabbed = 0;
    s_page = page;
    s_forced_tab = forced;
    ImGui::PushFont(s_body, px(17));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(px(16), px(13)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(12), px(12)));
    ImGui::PushStyleColor(ImGuiCol_NavCursor, paper);
    ImGui::SetNextWindowPos(ImVec2(40, 115));
    ImGui::SetNextWindowSize(ImVec2(1840, 690 - 115 - 10)); // ends above page row 690, the bottom of the page's backdrop (overlay.c RS_BAND_Y1)
    if (fresh)
        ImGui::SetNextWindowFocus();
    if (ImGui::Begin("##pause-page", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                         ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground)) {
        if (fresh) {
            ImGui::FocusWindow(ImGui::GetCurrentWindow());
            ImGui::NavInitWindow(ImGui::GetCurrentWindow(), true);
        }
        ImGui::BeginChild("page", ImGui::GetContentRegionAvail(), ImGuiChildFlags_NavFlattened);
        draw_page_body();
        if (!s_tabbed)
            pad_scroll();
        ImGui::EndChild();
    }
    ImGui::End();
    ImGui::PopStyleColor(1);
    ImGui::PopStyleVar(6);
    ImGui::PopFont();
    s_forced_tab = -1;
    s_session_part = 0;
    return 1;
}

/* Pause Multiplayer / Mod Options use native Page_Widget in hub.c — not ImGui. */
void debug_ui_pause_pages_draw(void) {}
