// SPDX-License-Identifier: GPL-3.0-or-later
// Mod merge in the plugin (port of ReSkate Engine/Vfs + Engine/Resource), C++20 with exceptions. No exception
// leaves these functions: the unwinder only knows the plugin's own frames.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
void modmerge_init(void);     // plugin_load, first: runs the C++ global constructors if the loader did not
void modmerge_selftest(void); // logs whether exceptions and std::filesystem work in the plugin
// client_tick, once in a level: a thread reads and rewrites the EBX of the game's globals.toc, decoded with the
// eboot's Oodle (`oodle`, already byte-checked), with file reads and buffers of its own only.
void modmerge_cas_selftest_start(void *oodle);
#ifdef __cplusplus
}
#endif
