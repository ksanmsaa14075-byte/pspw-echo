# Modpacks and mod variants: ReSkate vs OrbiSkate

## What ReSkate calls a modpack

Two separate things.

### (a) Mod packs (Thunderstore collections)

- Format: a Thunderstore package whose zip holds only `manifest.json` (+ `icon.png`, `README.md`). Its
  `dependencies` list (`Team-Name-1.2.3`) is what it brings. Nothing of its own loads.
- Store: the `Modpacks` category is left off the store's home shelves (`Extension/Assets/mod_store_view.cpp`,
  `unshelved`); you still find a pack by search. Installing it installs its dependencies first (`plan` /
  `ts::with_dependencies`).
- Launcher: `brought-in.json` records which dependencies a pack's install downloaded. Uninstalling the pack offers to
  remove the ones nothing else needs (`Launcher/gui_mods.cpp`, "Uninstall N modpack dependencies?",
  `launcher_mods::orphaned_dependencies`). Test: `Launcher/Test/mod_manager_tests.cpp` ("modpack.zip").

**OrbiSkate: already supported**, no change needed.
- `Launcher/src/mods.cpp` `mods::install`: installs dependencies first, then the pack. A pack with only a
  manifest extracts to a folder with nothing to merge, and the merge leaves it out: "no layout.toc with a Win32
  folder, left out".
- `Launcher/src/mod_manager.cpp`: `brought-in.json`, `brought_in`, `orphaned_dependencies`, `remove_all`. New mods
  go to the end of the load order (lowest priority), as in ReSkate.
- `Launcher/src/mods_panel.cpp`: the uninstall prompt offers the orphaned dependencies.
- Not ported: the store home's "unshelved" categories (ReSkate's home-page shelves; OrbiSkate's GET MODS page has no
  category shelves).

### (b) Mods with variants

- `reskate-plugin.json`:
  `"variants": {"folder": "decks", "order": ["standard", "wide"], "displaces": ["win32/..._bundlereftable"]}`.
  Each `<folder>/<name>/` that holds a `layout.toc` is a variant, laid out like a mod folder.
  Sources: `Engine/Vfs/mod_list.h` (`Variants`), `mod_list.cpp` (`read_variants`), `mod_catalog.cpp`.
- Choice file: `%LOCALAPPDATA%/ReSkate/variants.json`, `{"<mod folder lower>": "<variant>"}`.
- Catalogue: each variant becomes a load entry `<mod>#<variant>`. The chosen one (else the first of `order`, else
  any) goes to the very top of the load order. Set aside for the run: the mod's other variants, plus every
  enabled mod whose `layout.toc` / `Win32/*.toc` contains a `displaces` bundle name (the owner's own layout
  included). Matching is a lower-case byte substring.
- Luau `reskate.package.variants()` returns `{list, chosen, in_play}` or nil. `reskate.package.choose(name[, {now}])`
  saves the choice and, with `now` (default), runs the live merge and reloads the level. Permission `variants`.
- A `reskate-plugin.json` without `entry` (only `variants` / `resident`) is not a plugin.
- Also in ReSkate, **not ported**:
  - `variant_additions` (accept / contribute: a native admission check of private additions);
  - the disabled-mod archive placement that switches variants without a restart;
  - `items-left-out.json` (cosmetic items left out per mod), a separate feature;
  - the launcher's VRAM and items pages listing variants.

## What this branch adds (plugin)

- `src/modmerge/vfs/variants.{h,cpp}`: `declared_variants`, `variants_inside`, `chosen_variant`, `save_variant`,
  `variant_in_play`, and `with_variants(mods, enabled)`, the load-list expansion. Choices are saved in
  `/data/OrbiSkate/variants.json`. A variant's load entry is the path `<mod>/<folder>/<variant>` under the mods
  folder, so the merge's `mods + "/" + name` reaches it unchanged. Folder names are matched case-insensitively,
  because the console's file system is case-sensitive and ReSkate's is not.
- `src/features/plugins/api_data.cpp`: `reskate.package.variants` and `reskate.package.choose`. These replace the
  stubs. `now` goes through `mods_busy` / `mods_request_apply(true)`.
- `src/features/plugins/plugins.cpp`: a manifest without `entry` is skipped quietly, as in ReSkate. Before, it
  logged "not loaded".
- Host test: `make plugins-test` (Decks / Skins / Other / Plain mods).

## Hook point left for the orchestrator (merge.cpp, not touched here)

`src/modmerge/vfs/merge.cpp` has two call sites to wrap. Add `#include "modmerge/vfs/variants.h"`, then:

```cpp
// stamp():
for (const auto &name : with_variants(mods, enabled_mods(read_text(mods + "/mods.json")))) {
// merge():
for (const auto &name : with_variants(mods, enabled_mods(read_text(mods + "/mods.json")))) {
```

Until this is wired, the choice is saved, but every variant folder is ignored by the merge. A variant folder is
not a top-level mod. The stamp changes with the choice because the listed paths change, so a new choice
re-merges at the next boot.

## Status

| Item | State |
|---|---|
| Modpack install / dependencies / orphan uninstall (launcher) | already there |
| variants.json, expansion, displaces | code + host test, **à tester console** (after the merge.cpp hook) |
| `reskate.package.variants` / `choose` | code + host test, **à tester console** |
| variant_additions, live switch without restart, items-left-out | not ported |
