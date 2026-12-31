/* SPDX-License-Identifier: MIT */
#ifndef VITASTAGE_H
#define VITASTAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "vitastage_cadence.h"
#include "vitastage_format.h"
#include "vitastage_post.h"

#define VITASTAGE_VERSION_MAJOR 1
#define VITASTAGE_VERSION_MINOR 0
#define VITASTAGE_VERSION_PATCH 0

#define VSTAGE_DEFAULT_WIDTH    960u
#define VSTAGE_DEFAULT_HEIGHT   544u
#define VSTAGE_MOVEMENT_SCALE   32.0f
#define VSTAGE_MAX_MOVEMENT     1000.0f

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VSTAGE_OK              =  0,
    VSTAGE_ERR_INVALID_ARG = -1,
    VSTAGE_ERR_NOT_INIT    = -2,
    VSTAGE_ERR_ALREADY_INIT= -3,
    VSTAGE_ERR_OOM         = -4,
    VSTAGE_ERR_ARENA_FULL  = -5,
    VSTAGE_ERR_STATE       = -6,
    VSTAGE_ERR_BACKEND     = -7,
    VSTAGE_ERR_IO          = -8,
    VSTAGE_ERR_FORMAT      = -9
} VstageResult;

/* =========================================================================
 * Core Math & Vertex Types (Row-Major, Right-Handed Eye Space, -Z Forward)
 * ========================================================================= */

/** Row-major 3x4 affine transform (column 3 holds translation). */
typedef struct {
    float m[3][4];
} VstageMat34;

/** Row-major 4x4 projection or composite matrix (clip Z in [0, 1]). */
typedef struct {
    float m[4][4];
} VstageMat44;

typedef struct {
    float x, y, z;
} VstageVec3;

typedef struct {
    uint8_t r, g, b, a;
} VstageColor;

/** Local bounding sphere used by the Core-1 worker for 6-plane frustum culling. */
typedef struct {
    float cx, cy, cz;
    float radius;
} VstageBounds;

/** Unlit colored vertex (16 bytes). */
typedef struct {
    float   x, y, z;
    uint8_t r, g, b, a;
} VstagePlainVertex;

/** Textured + colored vertex (24 bytes). */
typedef struct {
    float   x, y, z;
    float   u, v;
    uint8_t r, g, b, a;
} VstageVertex;

/** Fixed-point 1/32 displacement from the previous step for 30->60 interpolation. */
typedef struct {
    int16_t x, y, z, pad;
} VstageMovement;

/** Textured + colored vertex with per-vertex displacement delta (32 bytes). */
typedef struct {
    float          x, y, z;
    VstageMovement delta;
    float          u, v;
    uint8_t        r, g, b, a;
} VstageMovingVertex;

/** Lit textured vertex with normal (36 bytes). */
typedef struct {
    float   x, y, z;
    float   nx, ny, nz;
    float   u, v;
    uint8_t r, g, b, a;
} VstageLitVertex;

typedef enum {
    VSTAGE_VTX_PLAIN  = 0, /* VstagePlainVertex  (16B) */
    VSTAGE_VTX_TEX    = 1, /* VstageVertex       (24B) */
    VSTAGE_VTX_MOVING = 2, /* VstageMovingVertex (32B) */
    VSTAGE_VTX_LIT    = 3  /* VstageLitVertex    (36B) */
} VstageVertexLayout;

typedef enum {
    VSTAGE_PRIM_TRIANGLES      = 0,
    VSTAGE_PRIM_TRIANGLE_STRIP = 1
} VstagePrimitive;

typedef enum {
    VSTAGE_SHADER_UNLIT_COLOR   = 0, /* Zero-discard FP16 vertex color (full SGX543 HSR) */
    VSTAGE_SHADER_UNLIT_TEX     = 1, /* Zero-discard FP16 texture * color (full SGX543 HSR) */
    VSTAGE_SHADER_ALPHATEST_TEX = 2, /* Alpha cutout texture * color (alpha < alpha_ref) */
    VSTAGE_SHADER_LIT_TEX       = 3, /* Zero-discard FP16 directional + ambient lit */
    VSTAGE_SHADER_TOON_TEX      = 4, /* Zero-discard FP16 stepped cel-shaded + rim light */
    VSTAGE_SHADER_METAL_TEX     = 5, /* Zero-discard FP16 Blinn-Phong metallic specular + Fresnel */
    VSTAGE_SHADER_GHOST         = 6, /* Translucent Fresnel rim-glow phantom shader */
    VSTAGE_SHADER_WATER         = 7  /* Dual-scroll animated caustics + Fresnel water surface */
} VstageShaderMode;

typedef enum {
    VSTAGE_BLEND_OPAQUE   = 0,
    VSTAGE_BLEND_ALPHA    = 1, /* src * srcA + dst * (1 - srcA) */
    VSTAGE_BLEND_ADDITIVE = 2, /* src * srcA + dst */
    VSTAGE_BLEND_MULTIPLY = 3  /* src * dst */
} VstageBlendMode;

typedef enum {
    VSTAGE_DEPTH_NONE         = 0, /* No depth test, no depth write */
    VSTAGE_DEPTH_LESS_WRITE   = 1,
    VSTAGE_DEPTH_LESS_READ    = 2,
    VSTAGE_DEPTH_LEQUAL_WRITE = 3,
    VSTAGE_DEPTH_LEQUAL_READ  = 4
} VstageDepthMode;

typedef enum {
    VSTAGE_CULL_NONE  = 0,
    VSTAGE_CULL_BACK  = 1, /* Cull clockwise screen-space triangles (standard CCW front) */
    VSTAGE_CULL_FRONT = 2
} VstageCullMode;

typedef enum {
    VSTAGE_FILTER_NEAREST = 0,
    VSTAGE_FILTER_LINEAR  = 1
} VstageFilter;

typedef enum {
    VSTAGE_WRAP_REPEAT = 0,
    VSTAGE_WRAP_CLAMP  = 1
} VstageWrap;

#define VSTAGE_MAT_FLAG_CAST_SHADOW    0x01u /* Include draw in pre-main depth-only shadow atlas */
#define VSTAGE_MAT_FLAG_RECEIVE_SHADOW 0x02u /* Sample directional shadow atlas in main pass */
#define VSTAGE_MAT_FLAG_NO_FOG         0x04u /* Bypass scene distance fog (e.g. skybox / HUD) */

typedef struct VstageTexture VstageTexture;
typedef struct VstageMesh    VstageMesh;

typedef struct {
    VstageShaderMode     shader;
    VstageBlendMode      blend;
    VstageDepthMode      depth;
    VstageCullMode       cull;
    uint8_t              alpha_ref;     /* Used only by VSTAGE_SHADER_ALPHATEST_TEX (0..255) */
    uint8_t              flags;         /* VSTAGE_MAT_FLAG_* bitmask */
    float                tint[4];       /* RGBA multiplier (default 1,1,1,1) */
    const VstageTexture *tex0;          /* Optional primary texture (NULL -> built-in white) */
    float                toon_steps;    /* Quantization steps for TOON_TEX (default: 3.0f) */
    float                spec_power;    /* Blinn-Phong shininess for METAL_TEX (default: 24.0f) */
    float                spec_strength; /* Specular / Fresnel highlight intensity (default: 0.75f) */
    float                rim_strength;  /* Fresnel rim intensity for TOON/GHOST/WATER (default: 0.35f) */
    float                scroll_u;      /* UV scroll speed U (WATER) */
    float                scroll_v;      /* UV scroll speed V (WATER) */
} VstageMaterial;

/** Pose matrices for one draw or instanced batch. Set `before = NULL` to disable interpolation. */
typedef struct {
    const VstageMat34 *now;
    const VstageMat34 *before; /* Optional previous-step pose for 30->60 interpolation */
    uint16_t           count;  /* Number of matrices (1 for single object, N for copies) */
    uint8_t            flags;  /* Bit 0: eye_space (skip view transform) */
} VstagePose;

#define VSTAGE_POSE_FLAG_EYE_SPACE 0x01u

typedef struct {
    float dir[3];     /* Normalized world-space direction TOWARD the light */
    float color[3];   /* Directional RGB intensity */
    float ambient[3]; /* Ambient RGB floor */
} VstageLight;

typedef struct {
    uint32_t          width;               /* Default: 960 (Vita native or host canvas width) */
    uint32_t          height;              /* Default: 544 (Vita native or host canvas height) */
    size_t            step_arena_bytes;    /* Per-slot step record arena (default: 1 MiB) */
    VstageCadenceMode cadence;             /* Default: VSTAGE_CADENCE_60_NATIVE */
    bool              enable_worker;       /* Core-1 deferred command builder (default: true on Vita) */
    bool              enable_post_targets; /* Allocate shadow/scene/post FBOs on Vita (default: true) */
    bool              init_vitagxm;        /* Let VitaStage initialize/shutdown VitaGXM (default: true) */
    bool              init_vitacore;       /* Let VitaStage initialize/shutdown VitaCore (default: true) */
    bool              vsync;               /* Default: true */
} VstageConfig;

typedef struct {
    uint64_t step_id;
    uint64_t frame_id;
    uint32_t draws_recorded;
    uint32_t draws_submitted;
    uint32_t draws_culled;
    uint32_t shadow_draws;
    uint32_t triangles;
    uint32_t arena_used_bytes;
    uint32_t arena_capacity_bytes;
    float    worker_build_ms;
    float    interp_alpha;
} VstageStats;

/* =========================================================================
 * Lifecycle & Configuration
 * ========================================================================= */

void vstage_config_defaults(VstageConfig *cfg);
VstageResult vstage_init(const VstageConfig *cfg);
void vstage_shutdown(void);
bool vstage_is_initialized(void);

void vstage_set_cadence(VstageCadenceMode mode);
void vstage_get_stats(VstageStats *out_stats);

/* =========================================================================
 * Textures, Pre-Baked .vmsh Meshes & Materials
 * ========================================================================= */

/** Create a resident RGBA8 texture (CDRAM swizzled on Vita; RAM on PC host). */
VstageTexture *vstage_texture_create_rgba8(uint32_t width, uint32_t height,
                                           const void *rgba8_pixels,
                                           VstageFilter filter, VstageWrap wrap);

/**
 * Load a named texture entry directly from a VitaBake `.vgxt` bank file
 * (zero-swizzle CDRAM upload on Vita; unswizzled RGBA8 decode on PC host).
 */
VstageTexture *vstage_texture_load_vgxt(const char *vgxt_path, const char *entry_name,
                                        VstageFilter filter, VstageWrap wrap);

/** Destroy a texture created with vstage_texture_create_rgba8() or vstage_texture_load_vgxt(). */
void vstage_texture_destroy(VstageTexture *tex);

/** Load a pre-baked `.vmsh` binary mesh from memory (CDRAM VBO/IBO on Vita; RAM on PC host). */
VstageMesh *vstage_mesh_create_mem(const void *vmsh_bytes, size_t size_bytes);

/** Load a pre-baked `.vmsh` binary mesh from disk. */
VstageMesh *vstage_mesh_load_file(const char *path);

/** Destroy a loaded `.vmsh` mesh. */
void vstage_mesh_destroy(VstageMesh *mesh);

/** Query overall local bounding sphere of a loaded mesh. */
VstageBounds vstage_mesh_bounds(const VstageMesh *mesh);

/** Query submesh count of a loaded mesh. */
uint32_t vstage_mesh_submesh_count(const VstageMesh *mesh);

/** Populate a VstageMaterial with opaque, depth-tested defaults. */
void vstage_material_defaults(VstageMaterial *mat);

/* =========================================================================
 * Step Recording API (Call on Core 0 between begin_step and end_step)
 * ========================================================================= */

VstageResult vstage_begin_step(uint64_t step_id);
VstageResult vstage_end_step(void);

/**
 * Render an explicit interpolated sub-frame at `alpha` in [0, 1] for the most
 * recently recorded step (deterministic PC host golden renders or manual cadence).
 */
VstageResult vstage_render_subframe(float alpha);

/** Allocate temporary step-scoped memory (vertices, matrices, indices) from the active arena. */
void *vstage_step_alloc(size_t bytes, size_t align);

void vstage_viewport(int32_t x, int32_t y, int32_t w, int32_t h);
void vstage_scissor(int32_t x, int32_t y, int32_t w, int32_t h);
void vstage_clear(uint32_t rgba8, float depth, uint8_t stencil);

/** Set elapsed scene time in seconds (drives animated water UV scroll & caustics). */
void vstage_time(float seconds);

/** Set perspective/ortho projection and view camera (with optional previous-step view). */
void vstage_camera(const VstageMat44 *proj,
                   const VstageMat34 *view_now,
                   const VstageMat34 *view_before);

/** Set 2D/clip-space projection with identity view. */
void vstage_flat(const VstageMat44 *proj);

/** Configure global directional + ambient light for lit/toon/metal/water draws. */
void vstage_light(const VstageLight *light);

/** Configure scene distance fog (pass NULL or fog->enabled=false to disable). */
void vstage_fog(const VstageFog *fog);

/** Configure pre-main directional shadow atlas pass (pass NULL to disable). */
void vstage_shadow(const VstageShadowConfig *shadow);

/** Configure post-main TBDR effects (bloom, depth AO, DoF, mist, exposure). */
void vstage_post(const VstagePostParams *post);

/**
 * Record a vertex batch draw. Vertex & index pointers may live in vstage_step_alloc()
 * or persistent memory; if `indices == NULL`, sequential drawing is used.
 * Pass `bounds != NULL` to enable Core-1 frustum culling.
 */
VstageResult vstage_draw_batch(const VstageMaterial *mat,
                               const VstagePose *pose,
                               VstagePrimitive prim,
                               VstageVertexLayout layout,
                               const void *vertices,
                               uint32_t vertex_count,
                               const uint16_t *indices,
                               uint32_t index_count,
                               const VstageBounds *bounds);

/**
 * Record a pre-baked `.vmsh` mesh draw (zero vertex copy on Vita — binds resident CDRAM VBO/IBO).
 * `materials[submesh.material_slot]` selects each submesh's material (clamped to material_count - 1).
 */
VstageResult vstage_draw_mesh(const VstageMesh *mesh,
                              const VstagePose *pose,
                              const VstageMaterial *materials,
                              uint32_t material_count);

/* =========================================================================
 * Math & Interpolation Helpers
 * ========================================================================= */

VstageMat34 vstage_mat34_identity(void);
VstageMat34 vstage_mat34_translate(float x, float y, float z);
VstageMat34 vstage_mat34_rotate_x(float radians);
VstageMat34 vstage_mat34_rotate_y(float radians);
VstageMat34 vstage_mat34_rotate_z(float radians);
VstageMat34 vstage_mat34_scale(float sx, float sy, float sz);
VstageMat34 vstage_mat34_mul(const VstageMat34 *a, const VstageMat34 *b);
VstageMat34 vstage_mat34_look_at(VstageVec3 eye, VstageVec3 target, VstageVec3 up);

VstageMat34 vstage_mat34_lerp_safe(const VstageMat34 *before,
                                   const VstageMat34 *now,
                                   float alpha);

VstageMat44 vstage_mat44_identity(void);
VstageMat44 vstage_mat44_perspective(float fov_y_rad, float aspect, float near_z, float far_z);
VstageMat44 vstage_mat44_ortho(float left, float right, float bottom, float top, float near_z, float far_z);
VstageMat44 vstage_mat44_mul_mat34(const VstageMat44 *proj, const VstageMat34 *mv);

VstageMovement vstage_movement(float dx, float dy, float dz);

void vstage_frustum_from_mat44(const VstageMat44 *vp, float out_planes[6][4]);
bool vstage_frustum_test_sphere(const float planes[6][4], float cx, float cy, float cz, float radius);

/* =========================================================================
 * Host Software Renderer Inspection Helpers (No-op / NULL on PS Vita)
 * ========================================================================= */

VstageResult vstage_host_save_png(const char *path);
const uint8_t *vstage_host_get_rgba8(uint32_t *out_w, uint32_t *out_h);

#ifdef __cplusplus
}
#endif

#endif /* VITASTAGE_H */
