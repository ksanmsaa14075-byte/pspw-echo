// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// stream_probe (off by default): counts how often each texture streaming node is reprocessed in rs_stream_texture_node.
// At the hang watchdog trap, crash.c calls stream_probe_dump() to name the node reprocessed without end (the stream livelock).
void hook_stream_node_probe(void);
void stream_probe_dump(void);
