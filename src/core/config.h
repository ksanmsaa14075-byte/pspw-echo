// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

extern char g_lm_level[160];
int cfg_enabled(const char *key);
void cfg_set(const char *key, int on); // saved to RS_MENU_FILE
float cfg_value(const char *key, float fallback); // a number the menu kept in RS_MENU_FILE
void cfg_value_set(const char *key, float value);  // saved to RS_MENU_FILE when it changes
void load_config(void);
