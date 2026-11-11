// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Fog controls (ReSkate Extension/World/local_world_controls + local_atmosphere_controls, the fog part; notes/re/world_fog.md).
 * Config key `fog` (default 0) allows the three vtable slot swaps that track the live FogComponents. */

/* Edited directly by the menu (any thread); read on the game thread. Kept for the session only. */
typedef struct {
    int mode;       /* 0 the level's fog, 1 off, 2 on (ReSkate `fog` -1 / 0 / 1) */
    float distance; /* fog distances times this, 1 = the level's (ReSkate `fog_distance`, 0.1..5) */
    int color;      /* override the fog colour (Fog.FogColorEnable + Fog.FogColor) */
    float rgb[3];   /* 0..1, times 2500 in game units as ReSkate's colour picker */
} RsFogSettings;

typedef struct {
    int hooked;              /* the slot swaps are in place */
    unsigned tracked, live;  /* components seen / registered with the renderer */
    unsigned failed;         /* changes the game did not take, since boot */
} RsFogStatus;

/* Sky and wind (ReSkate's atmosphere menu, a few of its Sky / Wind rows): multipliers of the level's values, 1 = the level's,
 * 0..5. Config key `atmosphere` (default 0) allows the slot swaps that track the SkyComponents and WindComponents.
 * notes/re/world_atmosphere.md. Same threads as RsFogSettings; kept in menu.ini with the fog settings. */
typedef struct {
    float sky_brightness; /* Sky.LuminanceScale */
    float sun_size;       /* Sky.SunSize */
    float cloud_speed;    /* Sky.CloudLayer1Speed and CloudLayer2Speed */
    float cloud_opacity;  /* Sky.CloudLayer1AlphaMul and CloudLayer2AlphaMul */
    float wind_strength;  /* Wind.WindStrength */
    float wind_turbulence; /* Wind.TurbulenceMultiplier */
    /* More multipliers (same order as k_atm_keys in fog.c, RS_ATM_MULTIPLIERS in all, 1 = the level's). */
    float sun_scale;                  /* Sky.SunScale */
    float cloud_altitude;             /* Sky.CloudLayer1Altitude and CloudLayer2Altitude */
    float cloud_thickness;            /* Sky.CloudLayer1Thickness and CloudLayer2Thickness */
    float cloud_tile;                 /* Sky.CloudLayer1TileFactor and CloudLayer2TileFactor */
    float cloud_light;                /* Sky.CloudLayer1SunLightIntensity and CloudLayer2SunLightIntensity */
    float cloud_ambient;              /* Sky.CloudLayer1AmbientLightIntensity and CloudLayer2AmbientLightIntensity */
    float wind_variation;             /* Wind.WindVariationMultiplier */
    float wind_variation_rate;        /* Wind.WindVariationRateMultiplier */
    float wind_micro_variation;       /* Wind.WindMicroVariationMultiplier */
    float wind_oscillation_amplitude; /* Wind.WindOscillationAmplitude */
    float wind_oscillation_frequency; /* Wind.WindOscillationFrequency */
    float wind_turbulence_scale;      /* Wind.TurbulenceScale */
    float wind_dir_variation;         /* Wind.WindDirectionVariationMultiplier */
    float wind_direction;             /* Wind.WindDirection in degrees (ReSkate wind_direction, 0..360), -1 = the level's own */
} RsAtmosphereSettings;
#define RS_ATM_MULTIPLIERS 19
#define RS_ATMOSPHERE_DEFAULTS                                                                                               \
    {1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, -1.0f}

/* RS_ENV_FILMIC: the Filmic components, config key `filmic` (default 1). rs_chromatic_mode() is the chromatic aberration choice
 * (ReSkate pp_chromatic): 0 the level's own, 1 off, 2 on; notes/re/world_filmic.md. */
enum { RS_ENV_FOG, RS_ENV_SKY, RS_ENV_WIND, RS_ENV_FILMIC };

RsFogSettings *rs_fog_settings(void);
RsAtmosphereSettings *rs_atmosphere_settings(void);
volatile int *rs_chromatic_mode(void); /* menu thread: 0 the level's own, 1 off, 2 on */
void rs_fog_save(void); /* menu thread: keeps the fog and atmosphere settings in menu.ini (only the changed ones are written) */
void rs_fog_fill_status(int kind, RsFogStatus *out); /* kind: RS_ENV_* */
/* Client tick, game thread, every tick. */
void fog_tick(void);

#ifdef __cplusplus
}
#endif
