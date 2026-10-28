#pragma once

#ifdef __cplusplus
extern "C" {
#endif

void debug_ui_menu_draw(int just_opened);
/* The page the menu opens on the next time (k_page_names: "ONLINE", "ADDONS", "MODS"…); HOME when none is asked. */
void debug_ui_menu_request_page(const char *name);
int debug_ui_menu_consume_close(void);
/* Adds ReSkate's menu fonts to the ImGui atlas (features/debug_ui/fonts.c); once, before the first frame. */
void debug_ui_menu_load_fonts(void);
/* No-op: Multiplayer / Mod Options are native hub Page_Widget pages, not ImGui. */
void debug_ui_pause_pages_draw(void);

#ifdef __cplusplus
}
struct ImFont;
// The menu's fonts (NULL before debug_ui_menu_load_fonts): ReSkate's s.menu.bold / s.menu.body.
ImFont *debug_ui_menu_font_bold();
ImFont *debug_ui_menu_font_body();
#endif
