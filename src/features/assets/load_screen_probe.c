// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// Diagnostic for notes/re/assets_loading_screen_select.md: logs what the game's loading screen object looks like when it picks its
// screen (the update function calls select through vtable+0x68; the row finder is the one reading the level overrides). Nothing is
// changed: each hook logs a few calls and runs the original.

typedef uint64_t (*update_fn)(uint64_t);
typedef uint64_t (*find_row_fn)(uint64_t);

static Detour g_update, g_find_row;
static volatile int g_update_on, g_find_row_on;

static void log_slot(uint64_t vt, unsigned slot) {
    uint64_t v = 0;
    read_u64(vt + slot * 8, &v);
    rs_log("OrbiSkate:   vtable slot +0x%x = 0x%lx (addr.h 0x%lx)", slot * 8, (unsigned long)v, (unsigned long)(v - g_base));
}

static uint64_t update_hook(uint64_t self) {
    static int logged;
    if (logged < 12) {
        logged++;
        uint64_t vt = 0, config = 0, level = 0;
        read_u64(self, &vt);
        read_u64(self + 0x40, &config);
        rs_log("OrbiSkate: [+%lu ms] load screen update: this 0x%lx vtable 0x%lx (addr.h 0x%lx) config 0x%lx boot byte %lu", elapsed_ms(),
               (unsigned long)self, (unsigned long)vt, (unsigned long)(vt - g_base), (unsigned long)config, (unsigned long)stall_u8(self + 0x9a));
        (void)level;
        if (logged == 1) {
            for (unsigned s = 8; s <= 14; s++)
                log_slot(vt, s);
            // the config's level override rows: stride 0x30, level name at +0x18, info at +0x20, flags +0x13..0x16
            uint64_t rows = stall_u64(config + 0x20);
            unsigned count = (unsigned)(stall_u32(rows - 4) & 0x7fffffff);
            rs_log("OrbiSkate:   config rows at 0x%lx: %u; defaults +0x28 0x%lx +0x30 0x%lx", (unsigned long)rows, count,
                   (unsigned long)stall_u64(config + 0x28), (unsigned long)stall_u64(config + 0x30));
            for (unsigned i = 0; i < count && i < 40; i++) {
                char n[96] = "", bundle[96] = "";
                uint64_t row = rows + i * 0x30ull, info = stall_u64(row + 0x20) & ~4ull;
                read_cstr(stall_u64(row + 0x18), n, sizeof(n));
                read_cstr(info ? stall_u64(info + 0x20) : 0, bundle, sizeof(bundle));
                rs_log("OrbiSkate:   row %u '%s' info 0x%lx bundle '%s' flags %02x %02x %02x %02x custom 0x%lx", i, n, (unsigned long)info, bundle,
                       (unsigned)stall_u8(row + 0x13), (unsigned)stall_u8(row + 0x14), (unsigned)stall_u8(row + 0x15),
                       (unsigned)stall_u8(row + 0x16), (unsigned long)stall_u64(row));
            }
        }
    }
    return ((update_fn)g_update.StubPtr)(self);
}

static int same_level(const char *a, const char *b) {
    for (;; a++, b++) {
        unsigned char x = (unsigned char)*a, y = (unsigned char)*b;
        x = x == '\\' ? '/' : (x >= 'A' && x <= 'Z') ? x + 32 : x;
        y = y == '\\' ? '/' : (y >= 'A' && y <= 'Z') ? y + 32 : y;
        if (x != y)
            return 0;
        if (!x)
            return 1;
    }
}

// ReSkate's select hook (Extension/World/loading_screen.cpp) picks the destination's authored row by name when the game's own finder
// has none: here the finder is the hook point, and the names to match are the ones the game puts in the screen object (+0x58 / +0x60).
// Only an unconditional row is taken (the 15 condition bytes at row+8 all 1, no custom inclusion criteria), as ReSkate does.
static uint64_t authored_row(uint64_t self) {
    char names[2][160] = {"", ""};
    read_cstr(stall_u64(self + 0x58), names[0], sizeof(names[0]));
    read_cstr(stall_u64(self + 0x60), names[1], sizeof(names[1]));
    const uint64_t config = stall_u64(self + 0x40), rows = config ? stall_u64(config + 0x20) : 0;
    if (!rows || rows == ~0ull)
        return 0;
    const unsigned count = (unsigned)(stall_u32(rows - 4) & 0x7fffffff);
    for (unsigned i = 0; i < count && i < 128; i++) {
        const uint64_t row = rows + i * 0x30ull;
        char name[160] = "";
        read_cstr(stall_u64(row + 0x18), name, sizeof(name));
        if (!name[0] || (!same_level(name, names[0]) && !same_level(name, names[1])))
            continue;
        const uint64_t custom = stall_u64(row);
        if (custom && (stall_u32(custom - 4) & 0x7fffffff))
            return 0;
        for (unsigned k = 8; k < 23; k++)
            if (stall_u8(row + k) != 1)
                return 0;
        return row;
    }
    return 0;
}

static uint64_t find_row_hook(uint64_t self) {
    uint64_t row = ((find_row_fn)g_find_row.StubPtr)(self);
    if (!row)
        row = authored_row(self);
    static int logged;
    if (logged < 12) {
        logged++;
        char a[96] = "", b[96] = "";
        read_cstr(stall_u64(self + 0x58), a, sizeof(a));
        read_cstr(stall_u64(self + 0x60), b, sizeof(b));
        uint64_t name = row ? stall_u64(row + 24) : 0;
        char n[96] = "";
        read_cstr(name, n, sizeof(n));
        rs_log("OrbiSkate: [+%lu ms] load screen row finder: this 0x%lx names '%s' / '%s' -> row 0x%lx '%s'", elapsed_ms(), (unsigned long)self, a, b,
               (unsigned long)row, n);
    }
    return row;
}

void load_screen_probe_start(void) {
    static const uint8_t update[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xc8, 0x00, 0x00, 0x00};
    static const uint8_t find_row[14] = {0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x8b, 0x47, 0x40};
    install_logging_hook("load_screen_probe", "load_screen_update", &g_update, (void *)update_hook, update, sizeof(update), &g_update_on);
    install_logging_hook("load_screen_probe", "load_screen_find_row", &g_find_row, (void *)find_row_hook, find_row, sizeof(find_row),
                         &g_find_row_on);
}
