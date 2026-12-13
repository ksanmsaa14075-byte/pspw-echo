// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Developer console (ReSkate Extension/Console/commands.cpp, overlay_console.cpp): one command line typed on the system
// keyboard (SETTINGS > CONSOLE), run on the game thread by console_tick, its output kept as scrollback. The commands drive
// the features the menu already has (skater_api.h, freecam.h, save_db.h, online.h); none touches the game by itself.
#ifdef __cplusplus
extern "C" {
#endif

#define RS_CONSOLE_LINES 64 // scrollback kept
#define RS_CONSOLE_TEXT 96  // characters kept of a line

// Any thread: queues one command line for the next client tick. 0 if one is still waiting or the line is empty.
int console_submit(const char *line);
// Any thread: one line into the scrollback and the on-screen feed, as a command's output (a plugin's console.print).
void console_print(const char *line);
// Any thread: 1 if `word` is one of the console's own commands (a plugin's command may not take it).
int console_builtin(const char *word);
// Game thread, every client tick: runs the waiting command, else a plugin's (plugins_console).
void console_tick(void);
// Any thread: the scrollback, oldest first. Returns how many lines were copied (at most `max`).
int console_lines(char (*out)[RS_CONSOLE_TEXT], int max);
// Any thread: the last commands submitted, newest first (at most `max`).
int console_history(char (*out)[RS_CONSOLE_TEXT], int max);

#ifdef __cplusplus
}
#endif
