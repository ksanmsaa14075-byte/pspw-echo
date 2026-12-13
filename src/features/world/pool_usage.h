// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/* Hooks the EntityBus snapshot page allocator (cfg pool_usage, pass-through: it records the snapshots). Plugin load. */
void hook_pool_usage(void);
/* Client tick: reads one recorded snapshot per tick and logs the level's entity-slot high. Read-only. */
void pool_usage_tick(void);
