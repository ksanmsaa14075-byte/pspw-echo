// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// On-screen overlay without the official SDK (OpenOrbis only). Stage 1: find out how the game's display buffers look and whether
// the CPU can draw into them (notes/re/overlay_00_plan.md).
void hook_overlay(void);
