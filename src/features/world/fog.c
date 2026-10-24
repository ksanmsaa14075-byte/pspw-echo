// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/world/fog.h"

// fog=1: ReSkate Extension/World/local_world_controls.cpp (environment_construct / environment_destroy / environment_choice,
// kind 0) and local_atmosphere_controls.cpp (apply_atmosphere_controls, submit). The live FogComponents are tracked through
// three RELRO slot swaps (factory create, the two destructors), then on the client tick each chosen field is set through the
// component's own property setter ({hash, value}) and its override mask bit through the mask property, as ReSkate does. A value
// the game rewrites is taken as the new original (ReSkate's ownership). Session choices only. notes/re/world_fog.md

#if defined(ADDR_FOG_VTABLE)
#define RS_FOG_MAX 64
#define RS_FOG_COLOR_SCALE 2500.0f // ReSkate atmosphere_color_scale

typedef struct {
    uint32_t hash;
    uint16_t offset;
    uint8_t size, group;
    uint32_t bit;
} FogField;

enum { F_ENABLE, F_START, F_END, F_HEIGHT_VISIBILITY, F_HEIGHT_START, F_HEIGHT_END, F_COLOR_ENABLE, F_COLOR, F_COUNT };
static const FogField k_fields[F_COUNT] = {
    {ADDR_FOG_ENABLE},         {ADDR_FOG_START},        {ADDR_FOG_END},          {ADDR_FOG_HEIGHT_VISIBILITY},
    {ADDR_FOG_HEIGHT_START},   {ADDR_FOG_HEIGHT_END},   {ADDR_FOG_COLOR_ENABLE}, {ADDR_FOG_COLOR},
};

typedef struct {
    uint32_t id, padding;
    const void *value;
} FogChange; // ReSkate EnvironmentChange

typedef struct {
    uint64_t component;
    uint32_t owned, original_flag; // bit per field
    uint8_t original[F_COUNT][16], applied[F_COUNT][16];
} FogNode;

typedef uint64_t (*create_fn)(uint64_t factory, uint64_t info, uint64_t a3, uint64_t a4);
typedef uint64_t (*dtor_fn)(uint64_t component);
typedef void (*property_fn)(uint64_t component, const FogChange *change);

static RsFogSettings g_set = {0, 1.0f, 0, {0.5f, 0.5f, 0.5f}};
static FogNode g_nodes[RS_FOG_MAX];
static volatile int g_lock, g_hooked;
static volatile unsigned g_failed, g_full;
static unsigned g_tracked, g_live;
static create_fn g_create;
static dtor_fn g_dtor, g_deleting_dtor;
static property_fn g_property;

static void lock(void) {
    while (__sync_lock_test_and_set(&g_lock, 1))
        ;
}
static void unlock(void) { __sync_lock_release(&g_lock); }

static void forget(uint64_t component) {
    lock();
    for (int i = 0; i < RS_FOG_MAX; i++)
        if (g_nodes[i].component == component)
            g_nodes[i].component = 0;
    unlock();
}

// Hooks: called by the game on whatever thread creates or destroys a component.
static uint64_t create_hook(uint64_t factory, uint64_t info, uint64_t a3, uint64_t a4) {
    uint64_t c = g_create(factory, info, a3, a4);
    if (!c)
        return c;
    lock();
    int i = 0;
    while (i < RS_FOG_MAX && g_nodes[i].component)
        i++;
    if (i < RS_FOG_MAX) {
        memset(&g_nodes[i], 0, sizeof(g_nodes[i]));
        g_nodes[i].component = c;
    }
    unlock();
    if (i == RS_FOG_MAX)
        __sync_add_and_fetch(&g_full, 1);
    return c;
}
static uint64_t dtor_hook(uint64_t c) {
    forget(c);
    return g_dtor(c);
}
static uint64_t deleting_dtor_hook(uint64_t c) {
    forget(c);
    return g_deleting_dtor(c);
}

// Points the RELRO slot at `hook` if it holds `site`'s function (bytes checked first). `*orig` is set before the swap.
static int swap_slot(const char *name, uintptr_t slot, const char *site, void *hook, uint64_t *orig) {
    uint64_t fn = checked_function(site), want = (uint64_t)hook;
    if (!fn)
        return 0;
    *orig = fn;
    apply_patch(name, NULL, slot, (const uint8_t *)&fn, 8, slot, (const uint8_t *)&want, 8);
    return *(const volatile uint64_t *)slot == want;
}

static void install(void) {
    uint64_t vt = g_base + ADDR_FOG_VTABLE, property = checked_function("fog_property");
    if (!property || stall_u64(vt + ADDR_FOG_SLOT_PROPERTY) != property) {
        rs_log("OrbiSkate: fog: property setter or vtable MISMATCH, nothing hooked");
        return;
    }
    g_property = (property_fn)property;
    // Destructors first: a tracked component must always be forgotten when it goes.
    if (!swap_slot("fog dtor slot", vt + ADDR_FOG_SLOT_DTOR, "fog_dtor", (void *)dtor_hook, (uint64_t *)&g_dtor) ||
        !swap_slot("fog deleting dtor slot", vt + ADDR_FOG_SLOT_DELETING_DTOR, "fog_deleting_dtor", (void *)deleting_dtor_hook,
                   (uint64_t *)&g_deleting_dtor) ||
        !swap_slot("fog create slot", g_base + ADDR_FOG_FACTORY_CREATE_SLOT, "fog_create", (void *)create_hook,
                   (uint64_t *)&g_create)) {
        rs_log("OrbiSkate: fog: slot swap failed, fog controls off (destructor slots stay hooked, pass-through)");
        return;
    }
    g_hooked = 1;
    rs_log("OrbiSkate: [+%lu ms] fog: hooked; FogComponents created from now on are tracked (load a map)", elapsed_ms());
}

// ReSkate environment_choice for the fog fields: writes the wanted value over `v` (the original), 0 = not requested.
static int choice(int f, const RsFogSettings *s, uint8_t *v) {
    float x[4];
    switch (f) {
    case F_ENABLE:
        if (!s->mode)
            return 0;
        v[0] = s->mode == 2;
        return 1;
    case F_START: case F_END: case F_HEIGHT_VISIBILITY: case F_HEIGHT_START: case F_HEIGHT_END: {
        float d = s->distance < 0.1f ? 0.1f : s->distance > 5.0f ? 5.0f : s->distance;
        if (d > 0.999f && d < 1.001f)
            return 0;
        memcpy(x, v, 4);
        x[0] *= d;
        memcpy(v, x, 4);
        return 1;
    }
    case F_COLOR_ENABLE:
        if (!s->color)
            return 0;
        v[0] = 1;
        return 1;
    case F_COLOR:
        if (!s->color)
            return 0;
        memcpy(x, v, 16);
        for (int i = 0; i < 3; i++)
            x[i] = (s->rgb[i] < 0 ? 0 : s->rgb[i] > 1 ? 1 : s->rgb[i]) * RS_FOG_COLOR_SCALE;
        memcpy(v, x, 16);
        return 1;
    }
    return 0;
}

// ReSkate submit: the value through the property setter, then the override bit through the mask property; read back.
static int submit(uint64_t c, const FogField *d, const uint8_t *value, int enabled) {
    const FogChange change = {d->hash, 0, value};
    g_property(c, &change);
    volatile uint32_t *mask = (volatile uint32_t *)(c + (d->group ? ADDR_FOG_MASK1 : ADDR_FOG_MASK0));
    uint32_t want = enabled ? *mask | d->bit : *mask & ~d->bit;
    if (want != *mask) {
        const FogChange flag = {ADDR_FOG_MASK_ID - d->group, 0, &want};
        g_property(c, &flag);
    }
    return !memcmp((const void *)(c + d->offset), value, d->size) && ((*mask & d->bit) != 0) == enabled;
}

static void apply(FogNode *n, const RsFogSettings *s, int on) {
    uint64_t c = n->component;
    for (int f = 0; f < F_COUNT; f++) {
        const FogField *d = &k_fields[f];
        const uint32_t b = 1u << f;
        uint8_t cur[16], want[16];
        memcpy(cur, (const void *)(c + d->offset), d->size);
        int flag = (*(const volatile uint32_t *)(c + (d->group ? ADDR_FOG_MASK1 : ADDR_FOG_MASK0)) & d->bit) != 0;
        if ((n->owned & b) && (memcmp(cur, n->applied[f], d->size) || !flag))
            n->owned &= ~b; // the game changed it: its value is the new original
        if (!(n->owned & b)) {
            memcpy(n->original[f], cur, d->size);
            n->original_flag = flag ? n->original_flag | b : n->original_flag & ~b;
        }
        memcpy(want, n->original[f], d->size);
        int requested = on && choice(f, s, want);
        if (!requested && !(n->owned & b))
            continue;
        int enabled = requested || (n->original_flag & b);
        if ((memcmp(cur, want, d->size) || flag != enabled) && !submit(c, d, want, enabled)) {
            submit(c, d, cur, flag); // a rejected change must not leave half a change behind
            if (__sync_add_and_fetch(&g_failed, 1) <= 8)
                rs_log("OrbiSkate: fog: component 0x%lx field 0x%08x not taken", (unsigned long)c, d->hash);
            continue;
        }
        if (requested) {
            memcpy(n->applied[f], want, d->size);
            n->owned |= b;
        } else
            n->owned &= ~b;
    }
}

// The fog settings kept in menu.ini, read once (first tick) and written back when the menu changes them (rs_fog_save).
static void load_saved(void) {
    g_set.mode = (int)cfg_value("fog_mode", 0.0f);
    g_set.mode = g_set.mode < 0 || g_set.mode > 2 ? 0 : g_set.mode;
    g_set.distance = cfg_value("fog_distance", 1.0f);
    g_set.distance = g_set.distance >= 0.1f && g_set.distance <= 5.0f ? g_set.distance : 1.0f;
    g_set.color = cfg_value("fog_color", 0.0f) != 0.0f;
    static const char *const keys[3] = {"fog_r", "fog_g", "fog_b"};
    for (int i = 0; i < 3; i++) {
        float c = cfg_value(keys[i], 0.5f);
        g_set.rgb[i] = c >= 0.0f && c <= 1.0f ? c : 0.5f;
    }
}

static volatile int g_loaded;

void rs_fog_save(void) {
    if (!g_loaded) // before the first tick read them back: the defaults must not overwrite what was kept
        return;
    cfg_value_set("fog_mode", (float)g_set.mode);
    cfg_value_set("fog_distance", g_set.distance);
    cfg_value_set("fog_color", g_set.color ? 1.0f : 0.0f);
    cfg_value_set("fog_r", g_set.rgb[0]);
    cfg_value_set("fog_g", g_set.rgb[1]);
    cfg_value_set("fog_b", g_set.rgb[2]);
}

void fog_tick(void) {
    if (!g_loaded)
        load_saved(), g_loaded = 1;
    static int tried;
    static unsigned said_tracked = ~0u, said_full;
    int on = cfg_enabled("fog");
    if (on && !tried) {
        tried = 1;
        install();
    }
    if (!g_hooked)
        return;
    const RsFogSettings s = g_set; // one coherent copy: the menu edits it on its own thread
    unsigned tracked = 0, live = 0;
    lock();
    for (int i = 0; i < RS_FOG_MAX; i++) {
        FogNode *n = &g_nodes[i];
        if (!n->component)
            continue;
        if (stall_u64(n->component) != g_base + ADDR_FOG_VTABLE) { // create returns it built: gone without our destructors
            n->component = 0;
            continue;
        }
        tracked++;
        if (!*(const volatile uint64_t *)(n->component + ADDR_FOG_DATA) || !*(const volatile uint16_t *)(n->component + ADDR_FOG_HANDLE))
            continue; // not registered with the renderer (no level view, or a server-side copy)
        live++;
        apply(n, &s, on);
    }
    unlock();
    g_tracked = tracked, g_live = live;
    if (tracked != said_tracked) {
        said_tracked = tracked;
        rs_log("OrbiSkate: [+%lu ms] fog: %u FogComponents tracked, %u with a render handle", elapsed_ms(), tracked, live);
    }
    if (g_full && !said_full) {
        said_full = 1;
        rs_log("OrbiSkate: fog: more than %d FogComponents, the others are not changed", RS_FOG_MAX);
    }
}

RsFogSettings *rs_fog_settings(void) { return &g_set; }

void rs_fog_fill_status(RsFogStatus *out) {
    out->hooked = g_hooked;
    out->tracked = g_tracked;
    out->live = g_live;
    out->failed = g_failed;
}
#else
static RsFogSettings g_set = {0, 1.0f, 0, {0.5f, 0.5f, 0.5f}};
RsFogSettings *rs_fog_settings(void) { return &g_set; }
void rs_fog_fill_status(RsFogStatus *out) { memset(out, 0, sizeof(*out)); }
void fog_tick(void) {}
void rs_fog_save(void) {}
#endif
