// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Nametags (ReSkate Extension/UI/Overlay/nametag_overlay.cpp, Hud/custom_nametags.cpp): each remote player's name and distance above
// their skater. The client tick projects the heads with the local view (notes/re/multiplayer_nametags.md); the overlay renders the
// labels with ImGui (ui thread) and writes them into the displayed buffer after each flip (overlay.c). Config key `nametags`.
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NAMETAG_SLOTS 8 // the pose sync's peers
typedef struct {
    // Label anchor (its bottom centre) in screen heights from the centre: x right (-aspect..aspect), y up (-1..1).
    float x[NAMETAG_SLOTS], y[NAMETAG_SLOTS];
    char label[NAMETAG_SLOTS][64]; // "" = not shown; "ROLE\x1fname\tdistance" (ui.cpp rs_ui_labels draws ROLE as a coloured badge)
    // nametag_dots: 1 = a dot on the head (too far for a name), x/y as above; 2 = off screen, x/y only give the direction from the
    // centre (the overlay pushes the dot out to the edge). 0 = none.
    uint8_t dot[NAMETAG_SLOTS];
    uint64_t at_us;                // when the tick made it
} NametagFrame;

// Client tick (game thread), after the camera code: reads the view and the peers' roots.
void nametags_tick(uint64_t client);
// Any thread: the last frame, 0 if none in the last 250 ms (outside a session, nametags off, loading).
int nametags_frame(NametagFrame *out);

#ifdef __cplusplus
}
#endif
