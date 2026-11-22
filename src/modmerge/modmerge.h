// SPDX-License-Identifier: GPL-3.0-or-later
// Mod merge in the plugin (port of ReSkate Engine/Vfs + Engine/Resource), C++20 with exceptions. No exception
// leaves these functions: the unwinder only knows the plugin's own frames.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
void modmerge_init(void);     // plugin_load, first: runs the C++ global constructors if the loader did not
void modmerge_selftest(void); // logs whether exceptions and std::filesystem work in the plugin
// Layout bootstrap, on the game's thread before the Patch layer is looked for: merges the mods of
// /data/OrbiSkate/mods/mods.json into mods/patch/ when they changed since the last merge, on a thread of its own the
// caller waits for. `oodle` is the eboot's decoder, already byte-checked.
void modmerge_run(void *oodle);
// Merges again on a thread of its own the caller waits for (off the game thread), after modmerge_run. `mounted`: the
// game has /mods/patch/ mounted, so the result goes into it live; otherwise the boot merge runs and its patch is
// mounted at the next boot. 0 applied live, 1 restart needed, 2 nothing changed, -1 failed.
int modmerge_live(int mounted);
// 1 while a merge runs (boot or live), with its step in `out` ("Merging <mod>..."); 0 otherwise. Any thread.
int modmerge_status(char *out, unsigned n);
#ifdef __cplusplus
}
#endif
