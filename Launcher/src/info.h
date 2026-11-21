// SPDX-License-Identifier: GPL-3.0-or-later
// Full-screen information pages opened from HOME and SETTINGS: changelog, news, legal, account (stub), about.
#pragma once
namespace info {
enum Screen { NONE, CHANGELOG, LEGAL, ACCOUNT, ABOUT, NEWS };
void open(Screen s);
bool active();
void draw();                   // call after the tab content, before the job overlay
void on_button(unsigned pad);  // ORBIS_PAD_BUTTON_* mask of newly pressed buttons
} // namespace info
