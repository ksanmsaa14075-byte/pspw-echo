// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Client tick (game thread): applies cfg "fps60" when it changed (patch + live flip rate). */
void fps60_tick(void);
/* 1: 60 Hz flip rate applied, 0: the game's own, -1: refused (bytes or swap chain mismatch, see the log). */
int fps60_state(void);

#ifdef __cplusplus
}
#endif
