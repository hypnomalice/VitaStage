/* SPDX-License-Identifier: MIT */
#ifndef VITASTAGE_POST_H
#define VITASTAGE_POST_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Global distance fog parameters (evaluated smoothly per-vertex / per-fragment). */
typedef struct {
    bool     enabled;
    float    start;    /* Eye distance where fog starts */
    float    end;      /* Eye distance where fog reaches full density */
    float    color[3]; /* Fog RGB in [0, 1] */
    bool     radial;   /* True: radial eye-distance fog (matches GC/CitroGX fogRound) */
} VstageFog;

/** Pre-main directional shadow atlas configuration (depth-only FBO on SGX543). */
typedef struct {
    bool  enabled;
    float light_dir[3]; /* Normalized world-space direction TOWARD light */
    float target[3];    /* World-space shadow frustum center */
    float ortho_extent; /* Half-width/height of orthographic shadow box (e.g. 8.0f) */
    float near_z;
    float far_z;
    float bias;         /* Depth compare bias (default: 0.004f) */
    float strength;     /* Shadow darkening intensity in [0, 1] (default: 0.55f) */
} VstageShadowConfig;

/** TBDR post-processing pass configuration (quarter-res bloom, depth AO, DoF, exposure). */
typedef struct {
    /* Quarter-res bloom (uses SGX543 2D vgxm_transfer_downscale on Vita) */
    bool  bloom_enabled;
    float bloom_threshold;  /* Luminance cutoff (default: 0.72f) */
    float bloom_intensity;  /* Additive bloom weight (default: 0.65f) */

    /* Quarter-res depth-buffer ambient occlusion */
    bool  ao_enabled;
    float ao_radius;        /* Screen-space sample radius in pixels (default: 6.0f) */
    float ao_strength;      /* Corner darkening intensity in [0, 1] (default: 0.55f) */
    float ao_bias;          /* Depth threshold to avoid self-occlusion (default: 0.002f) */

    /* Quarter-res depth of field */
    bool  dof_enabled;
    float dof_focus_depth;  /* Normalized depth [0, 1] in sharp focus */
    float dof_range;        /* Depth half-range before full blur */
    float dof_strength;     /* Max blur blend in [0, 1] */

    /* Half-res soft mist / fog plane overlay */
    bool  mist_enabled;
    float mist_color[3];
    float mist_density;     /* [0, 1] */
    float mist_height_bias; /* Screen Y bias (0 = full screen, 0.5 = lower half) */

    /* Highlight boost ("stronger sun" / ACES-like gentle shoulder) */
    float exposure;         /* Default: 1.0f */
    bool  tonemap;          /* Gentle Reinhard highlight roll-off (default: false) */
} VstagePostParams;

/** Populate VstageFog with disabled neutral defaults. */
void vstage_fog_defaults(VstageFog *fog);

/** Populate VstageShadowConfig with balanced outdoor sunlight defaults. */
void vstage_shadow_defaults(VstageShadowConfig *sc);

/** Populate VstagePostParams with all effects off and exposure = 1.0. */
void vstage_post_defaults(VstagePostParams *pp);

#ifdef __cplusplus
}
#endif

#endif /* VITASTAGE_POST_H */
