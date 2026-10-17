// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"

// enable_chunks=1: PlayGo reports locus 0 for every chunk on this install (run 434), so the game's enable pass
// rs_playgo_enable_local_chunks skipped the defaultinstallpackage chunks (sub-level superbundles). Redo that pass for the
// entries it skipped, without the locus test, with the same arguments (notes/re/runtime_playgo_chunks.md). Game thread only.
typedef void (*enable_chunk_fn)(uint64_t, const char *, uint32_t, const char *);
void enable_install_chunks(void) {
    uint64_t mgr = stall_u64(g_base + ADDR_SUPERBUNDLE_MANAGER_PTR);
    const AddrSite *site = find_site("superbundle_enable_chunk");
    uint64_t fn = g_base + site->offset;
    if (stall_u64(mgr) != g_base + ADDR_SUPERBUNDLE_VTABLE || stall_u64(stall_u64(mgr) + 0x128) != fn ||
        memcmp((const void *)fn, site->bytes, site->length) != 0 || stall_u8(g_base + ADDR_CHUNK_NAME_SUFFIX) != 0) {
        rs_log("OrbiSkate: enable_chunks: manager 0x%lx vtable Ghidra 0x%lx or slot +0x128 or bytes MISMATCH, nothing enabled",
               (unsigned long)mgr, (unsigned long)ghidra(stall_u64(mgr)));
        return;
    }
    uint64_t it = stall_u64(mgr + 0x148), it_end = stall_u64(mgr + 0x150);
    unsigned count = 0;
    for (unsigned h = 0; it < it_end && h < 16; it += 8, h++) {
        uint64_t holder = stall_u64(stall_u64(stall_u64(it) + 0x58) + 0x28);
        uint64_t c = stall_u64(holder + 0x28), c_end = stall_u64(holder + 0x30);
        for (unsigned k = 0; c < c_end && k < 64; c += 8, k++) {
            uint64_t chunk = stall_u64(c);
            char name[160];
            read_sso(chunk + 0x100, name, sizeof(name));
            uint32_t type = (uint32_t)stall_u32(chunk + 0x118);
            if (stall_u8(chunk + 0x168) == 0) {
                char base_name[160];
                strncpy(base_name, name, sizeof(base_name) - 1);
                base_name[sizeof(base_name) - 1] = 0;
                char *cut = strrchr(base_name, '_');
                if (type != 0x19 && cut)
                    *cut = 0;
                rs_log("OrbiSkate: [+%lu ms] enable_chunks: chunk %u.%u '%s' (base '%s') type 0x%x, calling vtable[+0x128]",
                       elapsed_ms(), h, k, name, base_name, type);
                ((enable_chunk_fn)fn)(mgr, base_name, type, (const char *)(g_base + ADDR_CHUNK_NAME_SUFFIX));
                *(volatile uint8_t *)(chunk + 0x168) = 1;
                count++;
            }
        }
    }
    rs_log("OrbiSkate: [+%lu ms] enable_chunks: %u chunk(s) enabled", elapsed_ms(), count);
    probe_playgo();
}
