// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

extern uintptr_t g_base;
extern uintptr_t g_seg_end;
extern uint64_t g_t0_us;
int find_main_module(void);
int readable(uintptr_t addr, size_t len, void **start, void **end);
int read_u64(uintptr_t addr, uint64_t *out);
unsigned long elapsed_ms(void);
void dump_bytes(const char *label, uintptr_t addr, size_t n);
void read_cstr(uint64_t p, char *out, size_t n);
uint64_t stall_u8(uint64_t addr);
uint64_t stall_u32(uint64_t addr);
uint64_t stall_u64(uint64_t addr);
int64_t native_count(uint64_t p, uint32_t elem, uint32_t limit);
uint64_t ghidra(uint64_t p);
