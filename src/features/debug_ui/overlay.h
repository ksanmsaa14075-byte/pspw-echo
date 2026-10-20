#pragma once

#include "debug_ui.h"

#ifdef __cplusplus
extern "C" {
#endif

int debug_ui_menu_is_open(void);

/* Call from client_tick (game thread): flush pending UI file logs; retry VO hook once. */
void debug_ui_on_tick(void);

#ifdef __cplusplus
}
#endif
