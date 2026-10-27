// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Dark Pop (cfg dark_pop, needs no_bail_hooks): called by the choose_physics_state hook (no_bail.c), on the game thread,
 * around the game's own choice. after() returns the state to use. notes/re/skater_dark_pop.md */
void rs_dark_pop_before(uint64_t selector, uint32_t current);
uint32_t rs_dark_pop_after(uint64_t selector, uint32_t current, uint32_t chosen);

/* No Bail: clears the bail and animation requests in the selector's context before the original runs (ReSkate filter_requests). */
void rs_no_bail_clear_requests(uint64_t selector, uint32_t current);
void rs_no_bail_clear_context(uint64_t ctx);
int rs_no_bail_dismounting(uint64_t selector);

/* For the menu. */
typedef struct {
    int armed;
    int board_ok;
    float board_up; /* board up axis, height part: below -0.3 the board is dark */
    uint64_t routes, pops;
} RsDarkPopStatus;
void rs_dark_pop_status(RsDarkPopStatus *out);

#ifdef __cplusplus
}
#endif
