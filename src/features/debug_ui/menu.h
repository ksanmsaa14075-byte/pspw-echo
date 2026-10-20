#pragma once

#ifdef __cplusplus
extern "C" {
#endif

void debug_ui_menu_draw(int just_opened);
int debug_ui_menu_consume_close(void);
/* No-op: Multiplayer / Mod Options are native hub Page_Widget pages, not ImGui. */
void debug_ui_pause_pages_draw(void);

#ifdef __cplusplus
}
#endif
