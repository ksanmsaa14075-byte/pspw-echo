// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// The loading screen of the level being loaded (notes/re/assets_loading_screen_select.md): hooks the screen's override row finder and,
// when the destination has an authored row, returns it, so the game shows that map's own loading screen instead of the default one.

typedef uint64_t (*find_row_fn)(uint64_t);

static Detour g_find_row;
static volatile int g_find_row_on;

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

// The level being loaded, from the client's description (client_tick.c): the screen object's own names (+0x58 / +0x60) still hold the
// level being left when the finder runs, which showed the previous map's loading screen.
static char g_destination[160];

void load_screen_set_destination(const char *lm) {
    snprintf(g_destination, sizeof(g_destination), "%s", lm ? lm : "");
}

// ReSkate's select hook (Extension/World/loading_screen.cpp) picks the destination's authored row by name. Only an unconditional row is
// taken (the 15 condition bytes at row+8 all 1, no custom inclusion criteria), as ReSkate does. At boot (byte +0x9a of the screen) the
// destination is San Vansterdam, whose row is marked usable at boot.
static uint64_t authored_row(uint64_t self, int boot) {
    static const char k_boot_level[] = "levels/game/BAM_LevelRoot/BAM_LevelRoot";
    const char *want = boot ? k_boot_level : g_destination;
    if (!want[0])
        return 0;
    const uint64_t config = stall_u64(self + 0x40), rows = config ? stall_u64(config + 0x20) : 0;
    if (!rows || rows == ~0ull)
        return 0;
    const unsigned count = (unsigned)(stall_u32(rows - 4) & 0x7fffffff);
    for (unsigned i = 0; i < count && i < 128; i++) {
        const uint64_t row = rows + i * 0x30ull;
        char name[160] = "";
        read_cstr(stall_u64(row + 0x18), name, sizeof(name));
        if (!name[0] || !same_level(name, want))
            continue;
        const uint64_t custom = stall_u64(row);
        if (custom && (stall_u32(custom - 4) & 0x7fffffff))
            return 0;
        for (unsigned k = 8; k < 23; k++)
            if (stall_u8(row + k) != 1)
                return 0;
        if (boot && !stall_u8(row + 0x28))
            *(volatile uint8_t *)(row + 0x28) = 1; // select shows a row at boot only when this byte is set
        return row;
    }
    return 0;
}

static uint64_t find_row_hook(uint64_t self) {
    const int boot = stall_u8(self + 0x9a) != 0;
    uint64_t row = authored_row(self, boot);
    if (!row)
        row = ((find_row_fn)g_find_row.StubPtr)(self);
    static int logged;
    if (logged < 8) {
        logged++;
        char a[96] = "", b[96] = "";
        read_cstr(stall_u64(self + 0x58), a, sizeof(a));
        read_cstr(stall_u64(self + 0x60), b, sizeof(b));
        uint64_t name = row ? stall_u64(row + 24) : 0;
        char n[96] = "";
        read_cstr(name, n, sizeof(n));
        rs_log("OrbiSkate: [+%lu ms] load screen row finder: boot %d destination '%s' names '%s' / '%s' -> row 0x%lx '%s'", elapsed_ms(), boot,
               g_destination, a, b, (unsigned long)row, n);
    }
    return row;
}

void load_screen_probe_start(void) {
    static const uint8_t find_row[14] = {0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x8b, 0x47, 0x40};
    install_logging_hook("load_screen_probe", "load_screen_find_row", &g_find_row, (void *)find_row_hook, find_row, sizeof(find_row),
                         &g_find_row_on);
}
