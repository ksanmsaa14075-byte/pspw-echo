// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Luau plugins (plugins.cpp): the enabled mods with a reskate-plugin.json, port of the base of ReSkate's
// Extension/Plugins (plugin_vm, plugin_manifest, plugin_api's base set). Config key `plugins`.
#ifdef __cplusplus
extern "C" {
#endif
void plugins_tick(void); // client tick (game thread): loads the plugins on the first call, then their tick handlers
// api_camera.cpp, for the camera height write (native_settings.c, any thread): a plugin's camera in the button's cycle,
// 0 none, 1 in it and off, 2 in it and on; and the step the button asks of it.
int rs_plugin_camera_cycle(void);
void rs_plugin_camera_cycle_step(int enter);
int plugins_console(int argc, char **argv); // console_tick (game thread): runs a plugin's command, 0 if none matched
// api_menu.cpp, the menu's MODS > PLUGINS tab (any thread). A page's widgets as its function last made them; those not
// listed here are not shown (their function gives back the value it was given).
enum { RS_PW_CARD, RS_PW_HEADING, RS_PW_LABEL, RS_PW_SEPARATOR, RS_PW_NOTE, RS_PW_WARN, RS_PW_INFO, RS_PW_TOGGLE, RS_PW_BUTTON };
#define RS_PAGE_WIDGETS 64
typedef struct {
    int kind, on;      // on: a toggle's state
    char id[33];       // toggle, button
    char text[304];    // the title, label or text
    char help[304];    // a card's subtitle, an info line's value, a toggle's help
} RsPageWidget;
int plugins_pages(int *plugin, char (*titles)[32], int most);   // the running plugins' pages: plugin number, title
int plugins_page(int plugin, RsPageWidget *out, int most);      // that page, built from now while asked: -1 not yet
void plugins_page_act(const char *id, int on);                  // a toggle switched (its new state) or a button pressed
int plugins_score_rows(char rows[][48], int most); // any thread: a plugin's score line as overlay pills (api_hud.cpp)
#ifdef __cplusplus
}
#endif
