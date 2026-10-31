// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

int throwdown_probe_first(volatile uint32_t *seen, uint32_t n, uint32_t key);
uint32_t throwdown_probe_realm(void);
void throwdown_probe_expression(uint64_t vm);
void throwdown_probe_graph(const char *native);
void hook_throwdown_probe(void);
