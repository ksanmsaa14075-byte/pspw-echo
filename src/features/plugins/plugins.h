// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

// Luau plugins (host_ps4.cpp, game_ps4.cpp): ReSkate's plugin host (Extension/Plugins, built from the submodule) over
// the enabled mods with a reskate-plugin.json. Config key `plugins`.
#ifdef __cplusplus
extern "C" {
#endif
void plugins_tick(void); // client tick (game thread): loads the plugins on the first call, then their tick handlers
// game_ps4.cpp, for the camera height write (native_settings.c, any thread): a plugin's camera in the button's cycle,
// 0 none, 1 in it and off, 2 in it and on; and the step the button asks of it.
int rs_plugin_camera_cycle(void);
void rs_plugin_camera_cycle_step(int enter);
int plugins_console(int argc, char **argv); // console_tick (game thread): runs a plugin's command, 0 if none matched
// host_ps4.cpp, the menu's MODS > PLUGINS tab (menu thread). A plugin's page and panels (plugin_ui.h) as the host last
// built them, in the menu's widgets.
enum { RS_PW_CARD, RS_PW_HEADING, RS_PW_LABEL, RS_PW_SEPARATOR, RS_PW_NOTE, RS_PW_WARN, RS_PW_INFO, RS_PW_TOGGLE, RS_PW_BUTTON,
       RS_PW_SLIDER };
#define RS_PAGE_WIDGETS 192 // a page's 160 (ReSkate's page_widgets) and some of its panels'
typedef struct {
    int kind, on;      // on: a toggle's state
    char id[33];       // toggle, button, slider
    char text[304];    // the title, label or text
    char help[304];    // a card's subtitle, an info line's value, a toggle's or slider's help
    float value, low, high, step; // slider
    char format[32];   // slider: printf of one float
} RsPageWidget;
int plugins_pages(int *plugin, char (*titles)[32], int most);   // the running plugins' pages: plugin number, title
int plugins_page(int plugin, RsPageWidget *out, int most);      // that page, built from now while asked: -1 not yet
void plugins_page_act(const char *id, int on);                  // a toggle switched (its new state) or a button pressed
void plugins_page_set(const char *id, float value);             // a slider moved
int plugins_score_rows(char rows[][48], int most); // any thread: a plugin's score line as overlay pills (game_ps4.cpp)
// host_ps4.cpp, any thread: the plugins' screen shapes (ReSkate's layers, plugin_ui.h) flattened for the overlay, in pixels at
// 1080 lines, in drawing order. The kinds the overlay cannot show are left out; a game_image the console has not read
// becomes a stand-in shape.
enum { RS_SH_RECT, RS_SH_LINE, RS_SH_CIRCLE, RS_SH_TEXT, RS_SH_GRADIENT, RS_SH_CLIP, RS_SH_UNCLIP, RS_SH_IMAGE };
typedef struct RsShape {
    int kind, fill, align, font, shadow; // align: 0 left, 1 centre, 2 right; font: plugin_ui's Style::font
    float x0, y0, x1, y1;                // rect, gradient, clip: corners; line: ends; circle: centre, x1 its radius; text: its point
    float thickness, rounding, size, wrap;
    uint32_t colour, colours[4];         // IM_COL32 order (0xAABBGGRR); gradient: top left, top right, bottom right, bottom left
    char text[64];
    // image: picture `image` (modmerge_ui_image) in the box x0, y0 to x1, y1, tinted by `colour`, by `fit` (game_images.cpp):
    // 0 contained, 1 its `body` (left, top, right, bottom fractions) stretched on the box, 2 nine-sliced, its corners (`slice`
    // of the picture) `edge` pixels
    int image, fit;
    float edge, slice, body[4];
} RsShape;
int plugins_shapes(RsShape *out, int most); // the count (0: nothing drawn)
#ifdef __cplusplus
}
#endif
