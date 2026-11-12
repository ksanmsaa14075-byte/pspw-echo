// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

void hook_hub(void);
void update_hub(void);
void update_hub_page(void); // every tick: which of our pause tabs is selected
int rs_hub_pause_menu_open(void); // the game's pause menu is up this tick (gates the HUD/nametags/chat)
