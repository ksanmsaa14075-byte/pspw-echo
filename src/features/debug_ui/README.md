# debug_ui (not built)

ImGui debug menu by Ex, kept in case it is needed. **Not part of the build**: the Makefile only compiles `src/features/*/*.c`.

The renderer of the original (`overlay.cpp`, Gnm backend, shaders, `sce_shim.h`) used the official Sony SDK headers and libraries, which
this project does not use and must not ship: it was left out. What remains is the menu logic (`menu.cpp`, `controller.cpp`, `skate_theme.h`)
and Dear ImGui (MIT) in `third_party/imgui_orbis/`. Using it needs a new renderer written with OpenOrbis only, and `cfg_set` (rewrites
config.ini, removed from this tree: options live in `RS_CONFIG`).
