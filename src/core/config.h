// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

extern char g_lm_level[160];
int cfg_enabled(const char *key);
void cfg_set(const char *key, int on); // saved to RS_MENU_FILE
void load_config(void);
