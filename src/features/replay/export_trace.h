// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Replay video export investigation (notes/re/replay_video_export.md): records which files the game opens for writing,
// how many bytes each receives, and what it unlinks or renames, so the native export can be followed to the exact
// file it produces (or to the point where it gives up). Observe-only, off with trace_export=0.
void hook_export_trace(void);
void update_export_trace(void);
