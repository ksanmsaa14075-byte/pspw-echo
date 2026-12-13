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
/* Pause-menu Multiplayer page, tab 0, 2, 3 (STATUS, HOST SESSION, VOICE; 1 is the session browser) as ImGui windows in the current frame; 1 when drawn. */
int debug_ui_pause_page(int slot, int tab, int fresh);

#ifdef __cplusplus
}
struct ImFont;
// The menu's fonts (NULL before debug_ui_menu_load_fonts): ReSkate's s.menu.bold / s.menu.body.
ImFont *debug_ui_menu_font_bold();
ImFont *debug_ui_menu_font_body();
ImFont *debug_ui_menu_font_title(); // the brush font (s.menu.title)
#endif
