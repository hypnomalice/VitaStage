/* SPDX-License-Identifier: MIT */
#ifndef VSTAGE_INTERNAL_H
#define VSTAGE_INTERNAL_H

#include "vitastage/vitastage.h"

#include <stddef.h>
#include <stdint.h>

#define VSTAGE_STEP_SLOTS      2u
#define VSTAGE_MAX_ENTRIES     4096u

typedef enum {
    VSTAGE_ENT_VIEWPORT = 1,
    VSTAGE_ENT_SCISSOR  = 2,
    VSTAGE_ENT_CLEAR    = 3,
    VSTAGE_ENT_CAMERA   = 4,
    VSTAGE_ENT_LIGHT    = 5,
    VSTAGE_ENT_DRAW     = 6
} VstageEntryType;

typedef struct {
    VstageEntryType type;
    union {
        struct {
            int32_t x, y, w, h;
        } rect;
        struct {
            uint32_t rgba8;
            float    depth;
            uint8_t  stencil;
        } clear;
        struct {
            VstageMat44 proj;
            VstageMat34 view_now;
            VstageMat34 view_before;
            bool        has_before;
        } camera;
        struct {
            VstageLight light;
        } light;
        struct {
            VstageMaterial      mat;
            const VstageMat34  *pose_now;    /* Copied into step arena */
            const VstageMat34  *pose_before; /* Optional, copied into step arena */
            uint16_t            pose_count;
            uint8_t             pose_flags;
            VstagePrimitive     prim;
            VstageVertexLayout  layout;
            const void         *vertices;
            uint32_t            vertex_count;
            const uint16_t     *indices;
            uint32_t            index_count;
            bool                has_bounds;
            VstageBounds        bounds;
        } draw;
    } u;
} VstageEntry;

typedef struct {
    uint8_t     *arena;
    size_t       arena_cap;
    size_t       arena_used;
    VstageEntry *entries;
    uint32_t     entry_cap;
    uint32_t     entry_count;
    uint64_t     step_id;
    uint32_t     draws_recorded;
} VstageStepSlot;

/* Backend hooks implemented by src/vstage_vita.c (Vita) or host/vstage_host.c (PC host) */
VstageResult   vstage_backend_init(const VstageConfig *cfg);
void           vstage_backend_shutdown(void);
VstageTexture *vstage_backend_tex_create_rgba8(uint32_t width, uint32_t height,
                                               const void *rgba8_pixels,
                                               VstageFilter filter, VstageWrap wrap);
void           vstage_backend_tex_destroy(VstageTexture *tex);
VstageResult   vstage_backend_submit_step(const VstageStepSlot *slot,
                                          float alpha,
                                          VstageStats *io_stats);
VstageResult   vstage_backend_save_png(const char *path);
const uint8_t *vstage_backend_get_rgba8(uint32_t *out_w, uint32_t *out_h);

/* Shared helpers */
size_t vstage_vertex_stride(VstageVertexLayout layout);
float  vstage_mat34_max_scale(const VstageMat34 *m);
void   vstage_mat34_transform_point(const VstageMat34 *m,
                                    float x, float y, float z,
                                    float *ox, float *oy, float *oz);
void   vstage_mat34_transform_dir(const VstageMat34 *m,
                                  float x, float y, float z,
                                  float *ox, float *oy, float *oz);

#endif /* VSTAGE_INTERNAL_H */
