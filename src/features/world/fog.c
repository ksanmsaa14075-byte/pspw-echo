// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "features/world/fog.h"

// fog=1 / atmosphere=1 / filmic=1: ReSkate Extension/World/local_world_controls.cpp (environment_construct / environment_destroy /
// environment_choice), local_atmosphere_controls.cpp (apply_atmosphere_controls, submit) and local_graphics_controls.cpp
// (graphics_filmic_update), for the fog (kind 0), sky (kind 1), wind (kind 2) and Filmic (kind 3, chromatic aberration) components. The live components of each kind are tracked through three RELRO slot swaps (factory create,
// the two destructors), then on the client tick each chosen field is set through the component's own property setter
// ({hash, value}) and its override mask bit through the mask property, as ReSkate does. A value the game rewrites is taken as
// the new original (ReSkate's ownership). notes/re/world_fog.md, notes/re/world_atmosphere.md, notes/re/world_filmic.md

#if defined(ADDR_FOG_VTABLE)
#define RS_ENV_MAX 64
#define RS_ENV_FIELDS 20 // the sky has 17
#define RS_FOG_COLOR_SCALE 2500.0f // ReSkate atmosphere_color_scale

typedef struct {
    uint32_t hash;
    uint16_t offset;
    uint8_t size, group;
    uint32_t bit;
} EnvField;

typedef struct {
    uint32_t id, padding;
    const void *value;
} EnvChange; // ReSkate EnvironmentChange

typedef struct {
    uint64_t component;
    uint32_t owned, original_flag; // bit per field
    uint8_t original[RS_ENV_FIELDS][16], applied[RS_ENV_FIELDS][16];
} EnvNode;

typedef uint64_t (*create_fn)(uint64_t factory, uint64_t info, uint64_t a3, uint64_t a4);
typedef uint64_t (*dtor_fn)(uint64_t component);
typedef void (*property_fn)(uint64_t component, const EnvChange *change);

typedef struct {
    const char *name, *cfg, *site_create, *site_dtor, *site_deleting_dtor, *site_property;
    uint64_t vtable, factory_slot;
    uint16_t mask[2], mask_size;
    const EnvField *fields;
    int count;
    int (*choice)(int f, uint8_t *v);
    // runtime
    create_fn create;
    dtor_fn dtor, deleting_dtor;
    property_fn property;
    EnvNode nodes[RS_ENV_MAX];
    volatile int lock, hooked;
    volatile unsigned failed, full;
    unsigned tracked, live, said_tracked, said_full;
    int tried;
} EnvKind;

enum { FOG_ENABLE, FOG_START, FOG_END, FOG_HEIGHT_VISIBILITY, FOG_HEIGHT_START, FOG_HEIGHT_END, FOG_COLOR_ENABLE, FOG_COLOR, FOG_COUNT };
static const EnvField k_fog[FOG_COUNT] = {
    {ADDR_FOG_ENABLE},       {ADDR_FOG_START},      {ADDR_FOG_END},          {ADDR_FOG_HEIGHT_VISIBILITY},
    {ADDR_FOG_HEIGHT_START}, {ADDR_FOG_HEIGHT_END}, {ADDR_FOG_COLOR_ENABLE}, {ADDR_FOG_COLOR},
};
enum {
    SKY_LUMINANCE, SKY_SUN_SIZE, SKY_CLOUD1_SPEED, SKY_CLOUD2_SPEED, SKY_CLOUD1_ALPHA, SKY_CLOUD2_ALPHA, SKY_SUN_SCALE,
    SKY_CLOUD1_ALTITUDE, SKY_CLOUD2_ALTITUDE, SKY_CLOUD1_THICKNESS, SKY_CLOUD2_THICKNESS, SKY_CLOUD1_TILE, SKY_CLOUD2_TILE,
    SKY_CLOUD1_LIGHT, SKY_CLOUD2_LIGHT, SKY_CLOUD1_AMBIENT, SKY_CLOUD2_AMBIENT, SKY_COUNT
};
static const EnvField k_sky[SKY_COUNT] = {
    {ADDR_SKY_LUMINANCE_SCALE},   {ADDR_SKY_SUN_SIZE},         {ADDR_SKY_CLOUD1_SPEED},     {ADDR_SKY_CLOUD2_SPEED},
    {ADDR_SKY_CLOUD1_ALPHA},      {ADDR_SKY_CLOUD2_ALPHA},     {ADDR_SKY_SUN_SCALE},        {ADDR_SKY_CLOUD1_ALTITUDE},
    {ADDR_SKY_CLOUD2_ALTITUDE},   {ADDR_SKY_CLOUD1_THICKNESS}, {ADDR_SKY_CLOUD2_THICKNESS}, {ADDR_SKY_CLOUD1_TILE},
    {ADDR_SKY_CLOUD2_TILE},       {ADDR_SKY_CLOUD1_LIGHT},     {ADDR_SKY_CLOUD2_LIGHT},     {ADDR_SKY_CLOUD1_AMBIENT},
    {ADDR_SKY_CLOUD2_AMBIENT},
};
enum {
    WIND_STRENGTH, WIND_TURBULENCE, WIND_DIRECTION, WIND_DIR_VARIATION, WIND_VARIATION, WIND_VARIATION_RATE, WIND_MICRO_VARIATION,
    WIND_OSC_AMPLITUDE, WIND_OSC_FREQUENCY, WIND_TURBULENCE_SCALE, WIND_COUNT
};
static const EnvField k_wind[WIND_COUNT] = {
    {ADDR_WIND_STRENGTH},      {ADDR_WIND_TURBULENCE},      {ADDR_WIND_DIRECTION},     {ADDR_WIND_DIR_VARIATION},
    {ADDR_WIND_VARIATION},     {ADDR_WIND_VARIATION_RATE},  {ADDR_WIND_MICRO_VARIATION}, {ADDR_WIND_OSC_AMPLITUDE},
    {ADDR_WIND_OSC_FREQUENCY}, {ADDR_WIND_TURBULENCE_SCALE},
};
enum { FILMIC_CHROMATIC, FILMIC_COUNT };
static const EnvField k_filmic[FILMIC_COUNT] = {{ADDR_FILMIC_CHROMATIC}};

static RsFogSettings g_set = {0, 1.0f, 0, {0.5f, 0.5f, 0.5f}};
static RsAtmosphereSettings g_atm = RS_ATMOSPHERE_DEFAULTS;
static volatile int g_chromatic; // 0 the level's own, 1 off, 2 on (menu.ini pp_chromatic)
static RsFogSettings s_fog;        // game thread: this tick's copy (the menu edits g_set on its own thread)
static RsAtmosphereSettings s_atm; // same for g_atm
static int s_chromatic;            // same for g_chromatic

// Multiplies the float at `v` by `m` (0..5); 0 = x1, nothing requested.
static int scale(uint8_t *v, float m) {
    m = m < 0.0f ? 0.0f : m > 5.0f ? 5.0f : m;
    if (m > 0.999f && m < 1.001f)
        return 0;
    float x;
    memcpy(&x, v, 4);
    x *= m;
    memcpy(v, &x, 4);
    return 1;
}

// ReSkate environment_choice: writes the wanted value over `v` (the original), 0 = not requested.
static int fog_choice(int f, uint8_t *v) {
    const RsFogSettings *s = &s_fog;
    float x[4];
    switch (f) {
    case FOG_ENABLE:
        if (!s->mode)
            return 0;
        v[0] = s->mode == 2;
        return 1;
    case FOG_START: case FOG_END: case FOG_HEIGHT_VISIBILITY: case FOG_HEIGHT_START: case FOG_HEIGHT_END:
        return scale(v, s->distance < 0.1f ? 0.1f : s->distance);
    case FOG_COLOR_ENABLE:
        if (!s->color)
            return 0;
        v[0] = 1;
        return 1;
    case FOG_COLOR:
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
static int sky_choice(int f, uint8_t *v) {
    switch (f) {
    case SKY_LUMINANCE: return scale(v, s_atm.sky_brightness);
    case SKY_SUN_SIZE: return scale(v, s_atm.sun_size);
    case SKY_SUN_SCALE: return scale(v, s_atm.sun_scale);
    case SKY_CLOUD1_SPEED: case SKY_CLOUD2_SPEED: return scale(v, s_atm.cloud_speed);
    case SKY_CLOUD1_ALPHA: case SKY_CLOUD2_ALPHA: return scale(v, s_atm.cloud_opacity);
    case SKY_CLOUD1_ALTITUDE: case SKY_CLOUD2_ALTITUDE: return scale(v, s_atm.cloud_altitude);
    case SKY_CLOUD1_THICKNESS: case SKY_CLOUD2_THICKNESS: return scale(v, s_atm.cloud_thickness);
    case SKY_CLOUD1_TILE: case SKY_CLOUD2_TILE: return scale(v, s_atm.cloud_tile);
    case SKY_CLOUD1_LIGHT: case SKY_CLOUD2_LIGHT: return scale(v, s_atm.cloud_light);
    case SKY_CLOUD1_AMBIENT: case SKY_CLOUD2_AMBIENT: return scale(v, s_atm.cloud_ambient);
    }
    return 0;
}
static int wind_choice(int f, uint8_t *v) {
    switch (f) {
    case WIND_STRENGTH: return scale(v, s_atm.wind_strength);
    case WIND_TURBULENCE: return scale(v, s_atm.wind_turbulence);
    case WIND_DIR_VARIATION: return scale(v, s_atm.wind_dir_variation);
    case WIND_VARIATION: return scale(v, s_atm.wind_variation);
    case WIND_VARIATION_RATE: return scale(v, s_atm.wind_variation_rate);
    case WIND_MICRO_VARIATION: return scale(v, s_atm.wind_micro_variation);
    case WIND_OSC_AMPLITUDE: return scale(v, s_atm.wind_oscillation_amplitude);
    case WIND_OSC_FREQUENCY: return scale(v, s_atm.wind_oscillation_frequency);
    case WIND_TURBULENCE_SCALE: return scale(v, s_atm.wind_turbulence_scale);
    case WIND_DIRECTION: { // ReSkate wind_direction: degrees as is (0..360), < 0 = the level's own
        float d = s_atm.wind_direction;
        if (d < 0.0f)
            return 0;
        d = d > 360.0f ? 360.0f : d;
        memcpy(v, &d, 4);
        return 1;
    }
    }
    return 0;
}
// ReSkate graphics_filmic_update: pp_chromatic in menu.ini, 0 the level's own, 1 off, 2 on.
static int filmic_choice(int f, uint8_t *v) {
    int mode = (int)s_chromatic;
    if (f != FILMIC_CHROMATIC || (mode != 1 && mode != 2))
        return 0;
    v[0] = mode == 2;
    return 1;
}

enum { K_FOG, K_SKY, K_WIND, K_FILMIC, K_COUNT };
static EnvKind g_kinds[K_COUNT] = {
    {"fog", "fog", "fog_create", "fog_dtor", "fog_deleting_dtor", "fog_property", ADDR_FOG_VTABLE, ADDR_FOG_FACTORY_CREATE_SLOT,
     {ADDR_FOG_MASK0, ADDR_FOG_MASK1}, 4, k_fog, FOG_COUNT, .choice = fog_choice},
    {"sky", "atmosphere", "sky_create", "sky_dtor", "sky_deleting_dtor", "sky_property", ADDR_SKY_VTABLE,
     ADDR_SKY_FACTORY_CREATE_SLOT, {ADDR_SKY_MASK0, ADDR_SKY_MASK1}, 4, k_sky, SKY_COUNT, .choice = sky_choice},
    {"wind", "atmosphere", "wind_create", "wind_dtor", "wind_deleting_dtor", "wind_property", ADDR_WIND_VTABLE,
     ADDR_WIND_FACTORY_CREATE_SLOT, {ADDR_WIND_MASK0, ADDR_WIND_MASK0}, 2, k_wind, WIND_COUNT, .choice = wind_choice},
    {"filmic", "filmic", "filmic_create", "filmic_dtor", "filmic_deleting_dtor", "filmic_property", ADDR_FILMIC_VTABLE,
     ADDR_FILMIC_FACTORY_CREATE_SLOT, {ADDR_FILMIC_MASK0, ADDR_FILMIC_MASK0}, 4, k_filmic, FILMIC_COUNT, .choice = filmic_choice},
};

static void lock(EnvKind *k) {
    while (__sync_lock_test_and_set(&k->lock, 1))
        ;
}
static void unlock(EnvKind *k) { __sync_lock_release(&k->lock); }

static uint32_t mask_get(const EnvKind *k, uint64_t c, int group) {
    uint64_t a = c + k->mask[group];
    return k->mask_size == 2 ? *(const volatile uint16_t *)a : *(const volatile uint32_t *)a;
}

static uint64_t track(EnvKind *k, uint64_t c) {
    if (!c)
        return c;
    lock(k);
    int i = 0;
    while (i < RS_ENV_MAX && k->nodes[i].component)
        i++;
    if (i < RS_ENV_MAX) {
        memset(&k->nodes[i], 0, sizeof(k->nodes[i]));
        k->nodes[i].component = c;
    }
    unlock(k);
    if (i == RS_ENV_MAX)
        __sync_add_and_fetch(&k->full, 1);
    return c;
}
static void forget(EnvKind *k, uint64_t component) {
    lock(k);
    for (int i = 0; i < RS_ENV_MAX; i++)
        if (k->nodes[i].component == component)
            k->nodes[i].component = 0;
    unlock(k);
}

// Hooks: called by the game on whatever thread creates or destroys a component.
#define ENV_HOOKS(K)                                                                                                         \
    static uint64_t create_##K(uint64_t f, uint64_t i, uint64_t a3, uint64_t a4) {                                           \
        return track(&g_kinds[K], g_kinds[K].create(f, i, a3, a4));                                                          \
    }                                                                                                                        \
    static uint64_t dtor_##K(uint64_t c) {                                                                                   \
        forget(&g_kinds[K], c);                                                                                              \
        return g_kinds[K].dtor(c);                                                                                           \
    }                                                                                                                        \
    static uint64_t deleting_dtor_##K(uint64_t c) {                                                                          \
        forget(&g_kinds[K], c);                                                                                              \
        return g_kinds[K].deleting_dtor(c);                                                                                  \
    }
ENV_HOOKS(K_FOG)
ENV_HOOKS(K_SKY)
ENV_HOOKS(K_WIND)
ENV_HOOKS(K_FILMIC)
static void *const k_hooks[K_COUNT][3] = {
    {(void *)create_K_FOG, (void *)dtor_K_FOG, (void *)deleting_dtor_K_FOG},
    {(void *)create_K_SKY, (void *)dtor_K_SKY, (void *)deleting_dtor_K_SKY},
    {(void *)create_K_WIND, (void *)dtor_K_WIND, (void *)deleting_dtor_K_WIND},
    {(void *)create_K_FILMIC, (void *)dtor_K_FILMIC, (void *)deleting_dtor_K_FILMIC},
};

// Points the RELRO slot at `hook` if it holds `site`'s function (bytes checked first). `*orig` is set before the swap.
static int swap_slot(const char *name, uintptr_t slot, const char *site, void *hook, uint64_t *orig) {
    uint64_t fn = checked_function(site), want = (uint64_t)hook;
    if (!fn)
        return 0;
    *orig = fn;
    apply_patch(name, NULL, slot, (const uint8_t *)&fn, 8, slot, (const uint8_t *)&want, 8);
    return *(const volatile uint64_t *)slot == want;
}

static void install(int ki) {
    EnvKind *k = &g_kinds[ki];
    uint64_t vt = g_base + k->vtable, property = checked_function(k->site_property);
    if (!property || stall_u64(vt + ADDR_FOG_SLOT_PROPERTY) != property) {
        rs_log("OrbiSkate: %s: property setter or vtable MISMATCH, nothing hooked", k->name);
        return;
    }
    k->property = (property_fn)property;
    char dtor[40], deleting[40], create[40];
    snprintf(dtor, sizeof(dtor), "%s dtor slot", k->name);
    snprintf(deleting, sizeof(deleting), "%s deleting dtor slot", k->name);
    snprintf(create, sizeof(create), "%s create slot", k->name);
    // Destructors first: a tracked component must always be forgotten when it goes.
    if (!swap_slot(dtor, vt + ADDR_FOG_SLOT_DTOR, k->site_dtor, k_hooks[ki][1], (uint64_t *)&k->dtor) ||
        !swap_slot(deleting, vt + ADDR_FOG_SLOT_DELETING_DTOR, k->site_deleting_dtor, k_hooks[ki][2],
                   (uint64_t *)&k->deleting_dtor) ||
        !swap_slot(create, g_base + k->factory_slot, k->site_create, k_hooks[ki][0], (uint64_t *)&k->create)) {
        rs_log("OrbiSkate: %s: slot swap failed, %s controls off (destructor slots stay hooked, pass-through)", k->name, k->name);
        return;
    }
    k->hooked = 1;
    rs_log("OrbiSkate: [+%lu ms] %s: hooked; components created from now on are tracked (load a map)", elapsed_ms(), k->name);
}

// ReSkate submit: the value through the property setter, then the override bit through the mask property; read back.
static int submit(const EnvKind *k, uint64_t c, const EnvField *d, const uint8_t *value, int enabled) {
    const EnvChange change = {d->hash, 0, value};
    k->property(c, &change);
    uint32_t mask = mask_get(k, c, d->group);
    uint32_t want = enabled ? mask | d->bit : mask & ~d->bit;
    if (want != mask) {
        const EnvChange flag = {ADDR_FOG_MASK_ID - d->group, 0, &want};
        k->property(c, &flag);
    }
    return !memcmp((const void *)(c + d->offset), value, d->size) && ((mask_get(k, c, d->group) & d->bit) != 0) == enabled;
}

static void apply(EnvKind *k, EnvNode *n, int on) {
    uint64_t c = n->component;
    for (int f = 0; f < k->count; f++) {
        const EnvField *d = &k->fields[f];
        const uint32_t b = 1u << f;
        uint8_t cur[16], want[16];
        memcpy(cur, (const void *)(c + d->offset), d->size);
        int flag = (mask_get(k, c, d->group) & d->bit) != 0;
        if ((n->owned & b) && (memcmp(cur, n->applied[f], d->size) || !flag))
            n->owned &= ~b; // the game changed it: its value is the new original
        if (!(n->owned & b)) {
            memcpy(n->original[f], cur, d->size);
            n->original_flag = flag ? n->original_flag | b : n->original_flag & ~b;
        }
        memcpy(want, n->original[f], d->size);
        int requested = on && k->choice(f, want);
        if (!requested && !(n->owned & b))
            continue;
        int enabled = requested || (n->original_flag & b);
        if ((memcmp(cur, want, d->size) || flag != enabled) && !submit(k, c, d, want, enabled)) {
            submit(k, c, d, cur, flag); // a rejected change must not leave half a change behind
            if (__sync_add_and_fetch(&k->failed, 1) <= 8)
                rs_log("OrbiSkate: %s: component 0x%lx field 0x%08x not taken", k->name, (unsigned long)c, d->hash);
            continue;
        }
        if (requested) {
            memcpy(n->applied[f], want, d->size);
            n->owned |= b;
        } else
            n->owned &= ~b;
    }
}

static void kind_tick(int ki) {
    EnvKind *k = &g_kinds[ki];
    int on = cfg_enabled(k->cfg);
    if (on && !k->tried) {
        k->tried = 1;
        install(ki);
    }
    if (!k->hooked)
        return;
    unsigned tracked = 0, live = 0;
    lock(k);
    for (int i = 0; i < RS_ENV_MAX; i++) {
        EnvNode *n = &k->nodes[i];
        if (!n->component)
            continue;
        if (stall_u64(n->component) != g_base + k->vtable) { // create returns it built: gone without our destructors
            n->component = 0;
            continue;
        }
        tracked++;
        if (!*(const volatile uint64_t *)(n->component + ADDR_FOG_DATA) || !*(const volatile uint16_t *)(n->component + ADDR_FOG_HANDLE))
            continue; // not registered with the renderer (no level view, or a server-side copy)
        live++;
        apply(k, n, on);
    }
    unlock(k);
    k->tracked = tracked, k->live = live;
    if (tracked != k->said_tracked) {
        k->said_tracked = tracked;
        rs_log("OrbiSkate: [+%lu ms] %s: %u components tracked, %u with a render handle", elapsed_ms(), k->name, tracked, live);
    }
    if (k->full && !k->said_full) {
        k->said_full = 1;
        rs_log("OrbiSkate: %s: more than %d components, the others are not changed", k->name, RS_ENV_MAX);
    }
}

// The settings kept in menu.ini, read once (first tick) and written back when the menu changes them (rs_fog_save).
static const char *const k_atm_keys[RS_ATM_MULTIPLIERS] = {
    "sky_brightness", "sun_size", "cloud_speed", "cloud_opacity", "wind_strength", "wind_turbulence", "sun_scale", "cloud_altitude",
    "cloud_thickness", "cloud_tile", "cloud_light", "cloud_ambient", "wind_variation", "wind_variation_rate", "wind_micro",
    "wind_osc_amplitude", "wind_osc_frequency", "wind_turb_scale", "wind_dir_variation"};
static float *atm_value(RsAtmosphereSettings *a, int i) { return &(&a->sky_brightness)[i]; }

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
    for (int i = 0; i < RS_ATM_MULTIPLIERS; i++) {
        float m = cfg_value(k_atm_keys[i], 1.0f);
        *atm_value(&g_atm, i) = m >= 0.0f && m <= 5.0f ? m : 1.0f;
    }
    float d = cfg_value("wind_direction", -1.0f);
    g_atm.wind_direction = d >= 0.0f && d <= 360.0f ? d : -1.0f;
    int c = (int)cfg_value("pp_chromatic", 0.0f);
    g_chromatic = c >= 0 && c <= 2 ? c : 0;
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
    for (int i = 0; i < RS_ATM_MULTIPLIERS; i++)
        cfg_value_set(k_atm_keys[i], *atm_value(&g_atm, i));
    cfg_value_set("wind_direction", g_atm.wind_direction);
    cfg_value_set("pp_chromatic", (float)g_chromatic);
}

void fog_tick(void) {
    if (!g_loaded)
        load_saved(), g_loaded = 1;
    s_fog = g_set, s_atm = g_atm, s_chromatic = g_chromatic; // one coherent copy per tick
    for (int k = 0; k < K_COUNT; k++)
        kind_tick(k);
}

RsFogSettings *rs_fog_settings(void) { return &g_set; }
RsAtmosphereSettings *rs_atmosphere_settings(void) { return &g_atm; }
volatile int *rs_chromatic_mode(void) { return &g_chromatic; }

void rs_fog_fill_status(int kind, RsFogStatus *out) {
    const EnvKind *k = &g_kinds[kind < 0 || kind >= K_COUNT ? 0 : kind];
    out->hooked = k->hooked;
    out->tracked = k->tracked;
    out->live = k->live;
    out->failed = k->failed;
}
#else
static RsFogSettings g_set = {0, 1.0f, 0, {0.5f, 0.5f, 0.5f}};
static RsAtmosphereSettings g_atm = RS_ATMOSPHERE_DEFAULTS;
static volatile int g_chromatic;
RsFogSettings *rs_fog_settings(void) { return &g_set; }
RsAtmosphereSettings *rs_atmosphere_settings(void) { return &g_atm; }
volatile int *rs_chromatic_mode(void) { return &g_chromatic; }
void rs_fog_fill_status(int kind, RsFogStatus *out) { (void)kind, memset(out, 0, sizeof(*out)); }
void fog_tick(void) {}
void rs_fog_save(void) {}
#endif
