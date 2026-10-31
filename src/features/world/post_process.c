// SPDX-License-Identifier: GPL-3.0-or-later
//
// Film grain and vignette: ReSkate graphics_settings_update writes the two bools of GlobalPostProcessSettings, then bumps its
// DdcDirtyVersion so the renderer copies the settings again. The game's own values are kept and given back on "Level's own".
// notes/re/world_post_processing.md

#include "core/common.h"
#include "features/world/post_process.h"

#if defined(ADDR_POST_PROCESS_SETTINGS_TYPE)
static volatile int g_ready;
int rs_post_process_ready(void) { return g_ready; }

typedef struct {
    const char *site, *key, *name;
    uint32_t off;
    int owned;
    uint8_t original;
} pp_field;
static pp_field g_fields[2] = {{"setting_film_grain", "pp_grain", "FilmGrainEnable"}, {"setting_vignette", "pp_vignette", "VignetteEnable"}};

static uint32_t field_offset(const char *site) {
    uint64_t rec = checked_function(site); // the record's bytes (hash, offset) were checked against addr.h
    uint32_t off = rec ? stall_u32(rec + 8) : 0;
    return off && off < 0x360 ? off : 0;
}

void post_process_tick(void) {
    static uint64_t cache;
    static uint32_t ddc;
    if (!ddc) {
        ddc = field_offset("setting_ddc_dirty_version");
        for (int i = 0; i < 2; i++)
            g_fields[i].off = field_offset(g_fields[i].site);
        if (!ddc || !g_fields[0].off || !g_fields[1].off) {
            ddc = 0;
            return;
        }
    }
    uint64_t o = settings_object(g_base + ADDR_POST_PROCESS_SETTINGS_TYPE, &cache);
    if (!o || !readable(o, 0x360, NULL, NULL))
        return;
    g_ready = 1;
    int changed = 0;
    for (int i = 0; i < 2; i++) {
        pp_field *f = &g_fields[i];
        volatile uint8_t *b = (volatile uint8_t *)(o + f->off);
        int mode = (int)cfg_value(f->key, 0);
        if (mode == 1 || mode == 2) {
            if (!f->owned)
                f->original = *b ? 1 : 0, f->owned = 1;
            uint8_t want = mode == 2;
            if (*b != want) {
                *b = want, changed = 1;
                rs_log("OrbiSkate: [+%lu ms] post process: %s %u (level's %u), settings 0x%lx", elapsed_ms(), f->name, (unsigned)want,
                       (unsigned)f->original, (unsigned long)o);
            }
        } else if (f->owned) {
            *b = f->original, f->owned = 0, changed = 1;
            rs_log("OrbiSkate: [+%lu ms] post process: %s back to the level's %u", elapsed_ms(), f->name, (unsigned)f->original);
        }
    }
    if (changed) {
        volatile uint32_t *v = (volatile uint32_t *)(o + ddc);
        *v = *v + 1;
        rs_log("OrbiSkate: post process: DdcDirtyVersion now %u", (unsigned)*v); // ponytail: diagnostic, drop once the renderer is seen to re-read
    }
}
#else
int rs_post_process_ready(void) { return 0; }
void post_process_tick(void) {}
#endif
