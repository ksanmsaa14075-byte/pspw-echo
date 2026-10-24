// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stddef.h>

// The system's on-screen keyboard (sceImeDialog), for the session name and password. One dialog at a time.
// libSceImeDialog is linked: the eboot imports it, so it is always in the game's process.
enum { IME_IDLE, IME_RUNNING, IME_DONE, IME_CANCELLED };
int ime_open(const char *title, const char *text, int max_len); // 1 if the keyboard is showing
// Poll once a frame while it runs. IME_DONE: the text (UTF-8, '"' and '\\' dropped) is in out; then back to IME_IDLE.
int ime_poll(char *out, size_t cap);
