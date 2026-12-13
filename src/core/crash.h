// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

void crash_watch(void);
void hang_probe_start(void);
// Appends " e+0x…" for each return address of the frame-pointer chain from rbp (16 at most) to out at n; returns the new n.
int walk_frames(char *out, size_t cap, int n, uint64_t rbp);
