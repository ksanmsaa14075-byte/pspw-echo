# debug_ui

Ex's ImGui debug menu (`menu.cpp`, `controller.cpp`, `skate_theme.h`), built into the plugin and drawn by the overlay of
`src/features/overlay/` (CPU rasterizer into the displayed buffer, no official SDK). L3+R3 (or L2+D-pad right, or a custom combo: SETTINGS > CONTROLS, `menu_combo_mode` / `menu_combo_custom` in menu.ini) opens it; the game gets an idle pad while it is open.

- `controller.h`: the pad as the menu sees it, filled by `overlay/ui.cpp` from the pad hooks (same bit layout as the Orbis pad).
- Switches the menu changes (`cfg_set`) are saved to `/data/OrbiSkate/menu.ini` and read back at boot, after the defaults of `RS_CONFIG` (`src/core/config.c`). Sliders are not saved. The menu combo is two numbers kept the same way (`cfg_value_set`).
- ONLINE page: create/leave a session and the pairing code (`features/online`).
- Ex's Gnm renderer, shaders and `sce_shim.h` are not part of the tree (they used the official Sony SDK).
