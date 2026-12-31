/* SPDX-License-Identifier: MIT */
#include "vstage_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    bool           initialized;
    bool           recording;
    VstageConfig   cfg;
    VstageCadence  cadence;
    VstageStepSlot slots[VSTAGE_STEP_SLOTS];
    uint32_t       write_slot;
    int32_t        last_completed_slot;
    uint64_t       frame_counter;
    VstageStats    last_stats;
} VstageState;

static VstageState g_vstage;

static size_t align_up(size_t val, size_t align) {
    if (align < 4u) align = 4u;
    return (val + (align - 1u)) & ~(align - 1u);
}

static void *slot_alloc(VstageStepSlot *slot, size_t bytes, size_t align) {
    if (!slot || bytes == 0u) return NULL;
    size_t off = align_up(slot->arena_used, align);
    if (off > slot->arena_cap || bytes > slot->arena_cap - off) {
        return NULL;
    }
    void *ptr = slot->arena + off;
    slot->arena_used = off + bytes;
    return ptr;
}

static VstageEntry *slot_push_entry(VstageStepSlot *slot, VstageEntryType type) {
    if (!slot || slot->entry_count >= slot->entry_cap) return NULL;
    VstageEntry *e = &slot->entries[slot->entry_count++];
    memset(e, 0, sizeof(*e));
    e->type = type;
    return e;
}

const VstageStepSlot *vstage_get_last_completed_slot(void) {
    if (!g_vstage.initialized || g_vstage.last_completed_slot < 0) return NULL;
    return &g_vstage.slots[g_vstage.last_completed_slot];
}

void vstage_config_defaults(VstageConfig *cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->width               = VSTAGE_DEFAULT_WIDTH;
    cfg->height              = VSTAGE_DEFAULT_HEIGHT;
    cfg->step_arena_bytes    = 1024u * 1024u;
    cfg->cadence             = VSTAGE_CADENCE_60_NATIVE;
    cfg->enable_worker       = true;
    cfg->enable_post_targets = true;
    cfg->init_vitagxm        = true;
    cfg->init_vitacore       = true;
    cfg->vsync               = true;
}

void vstage_material_defaults(VstageMaterial *mat) {
    if (!mat) return;
    memset(mat, 0, sizeof(*mat));
    mat->shader        = VSTAGE_SHADER_UNLIT_COLOR;
    mat->blend         = VSTAGE_BLEND_OPAQUE;
    mat->depth         = VSTAGE_DEPTH_LESS_WRITE;
    mat->cull          = VSTAGE_CULL_BACK;
    mat->alpha_ref     = 128u;
    mat->flags         = 0u;
    mat->tint[0]       = 1.0f;
    mat->tint[1]       = 1.0f;
    mat->tint[2]       = 1.0f;
    mat->tint[3]       = 1.0f;
    mat->tex0          = NULL;
    mat->toon_steps    = 3.0f;
    mat->spec_power    = 24.0f;
    mat->spec_strength = 0.75f;
    mat->rim_strength  = 0.35f;
    mat->scroll_u      = 0.04f;
    mat->scroll_v      = 0.02f;
}

VstageResult vstage_init(const VstageConfig *cfg) {
    if (g_vstage.initialized) return VSTAGE_ERR_ALREADY_INIT;

    memset(&g_vstage, 0, sizeof(g_vstage));
    vstage_config_defaults(&g_vstage.cfg);
    if (cfg) {
        g_vstage.cfg = *cfg;
        if (g_vstage.cfg.width == 0u) g_vstage.cfg.width = VSTAGE_DEFAULT_WIDTH;
        if (g_vstage.cfg.height == 0u) g_vstage.cfg.height = VSTAGE_DEFAULT_HEIGHT;
        if (g_vstage.cfg.step_arena_bytes < 64u * 1024u) {
            g_vstage.cfg.step_arena_bytes = 64u * 1024u;
        }
    }

    for (uint32_t i = 0; i < VSTAGE_STEP_SLOTS; ++i) {
        g_vstage.slots[i].arena = (uint8_t *)malloc(g_vstage.cfg.step_arena_bytes);
        g_vstage.slots[i].entries = (VstageEntry *)malloc(sizeof(VstageEntry) * VSTAGE_MAX_ENTRIES);
        if (!g_vstage.slots[i].arena || !g_vstage.slots[i].entries) {
            vstage_shutdown();
            return VSTAGE_ERR_OOM;
        }
        g_vstage.slots[i].arena_cap = g_vstage.cfg.step_arena_bytes;
        g_vstage.slots[i].entry_cap = VSTAGE_MAX_ENTRIES;
    }

    VstageResult br = vstage_backend_init(&g_vstage.cfg);
    if (br != VSTAGE_OK) {
        for (uint32_t i = 0; i < VSTAGE_STEP_SLOTS; ++i) {
            free(g_vstage.slots[i].arena);
            free(g_vstage.slots[i].entries);
        }
        memset(&g_vstage, 0, sizeof(g_vstage));
        return br;
    }

    vstage_cadence_init(&g_vstage.cadence, g_vstage.cfg.cadence);
    g_vstage.last_completed_slot = -1;
    g_vstage.initialized = true;
    return VSTAGE_OK;
}

void vstage_shutdown(void) {
    if (g_vstage.initialized) {
        vstage_backend_shutdown();
    }
    for (uint32_t i = 0; i < VSTAGE_STEP_SLOTS; ++i) {
        free(g_vstage.slots[i].arena);
        free(g_vstage.slots[i].entries);
    }
    memset(&g_vstage, 0, sizeof(g_vstage));
}

bool vstage_is_initialized(void) {
    return g_vstage.initialized;
}

void vstage_set_cadence(VstageCadenceMode mode) {
    if (!g_vstage.initialized) return;
    vstage_cadence_set_mode(&g_vstage.cadence, mode);
}

void vstage_get_stats(VstageStats *out_stats) {
    if (!out_stats) return;
    *out_stats = g_vstage.last_stats;
}

VstageTexture *vstage_texture_create_rgba8(uint32_t width, uint32_t height,
                                           const void *rgba8_pixels,
                                           VstageFilter filter, VstageWrap wrap) {
    if (!g_vstage.initialized || width == 0u || height == 0u || !rgba8_pixels) return NULL;
    return vstage_backend_tex_create_rgba8(width, height, rgba8_pixels, filter, wrap);
}

VstageTexture *vstage_texture_load_vgxt(const char *vgxt_path, const char *entry_name,
                                        VstageFilter filter, VstageWrap wrap) {
    if (!g_vstage.initialized || !vgxt_path || !entry_name) return NULL;
    return vstage_backend_tex_load_vgxt(vgxt_path, entry_name, filter, wrap);
}

void vstage_texture_destroy(VstageTexture *tex) {
    if (!g_vstage.initialized || !tex) return;
    vstage_backend_tex_destroy(tex);
}

VstageResult vstage_begin_step(uint64_t step_id) {
    if (!g_vstage.initialized) return VSTAGE_ERR_NOT_INIT;
    if (g_vstage.recording) return VSTAGE_ERR_STATE;

    VstageStepSlot *slot = &g_vstage.slots[g_vstage.write_slot];
    slot->arena_used     = 0u;
    slot->entry_count    = 0u;
    slot->draws_recorded = 0u;
    slot->step_id        = step_id;
    g_vstage.recording   = true;
    return VSTAGE_OK;
}

void *vstage_step_alloc(size_t bytes, size_t align) {
    if (!g_vstage.initialized || !g_vstage.recording) return NULL;
    return slot_alloc(&g_vstage.slots[g_vstage.write_slot], bytes, align);
}

void vstage_viewport(int32_t x, int32_t y, int32_t w, int32_t h) {
    if (!g_vstage.initialized || !g_vstage.recording) return;
    VstageEntry *e = slot_push_entry(&g_vstage.slots[g_vstage.write_slot], VSTAGE_ENT_VIEWPORT);
    if (!e) return;
    e->u.rect.x = x; e->u.rect.y = y; e->u.rect.w = w; e->u.rect.h = h;
}

void vstage_scissor(int32_t x, int32_t y, int32_t w, int32_t h) {
    if (!g_vstage.initialized || !g_vstage.recording) return;
    VstageEntry *e = slot_push_entry(&g_vstage.slots[g_vstage.write_slot], VSTAGE_ENT_SCISSOR);
    if (!e) return;
    e->u.rect.x = x; e->u.rect.y = y; e->u.rect.w = w; e->u.rect.h = h;
}

void vstage_clear(uint32_t rgba8, float depth, uint8_t stencil) {
    if (!g_vstage.initialized || !g_vstage.recording) return;
    VstageEntry *e = slot_push_entry(&g_vstage.slots[g_vstage.write_slot], VSTAGE_ENT_CLEAR);
    if (!e) return;
    e->u.clear.rgba8   = rgba8;
    e->u.clear.depth   = depth;
    e->u.clear.stencil = stencil;
}

void vstage_time(float seconds) {
    if (!g_vstage.initialized || !g_vstage.recording) return;
    VstageEntry *e = slot_push_entry(&g_vstage.slots[g_vstage.write_slot], VSTAGE_ENT_TIME);
    if (!e) return;
    e->u.time.seconds = seconds;
}

void vstage_camera(const VstageMat44 *proj,
                   const VstageMat34 *view_now,
                   const VstageMat34 *view_before) {
    if (!g_vstage.initialized || !g_vstage.recording || !proj) return;
    VstageEntry *e = slot_push_entry(&g_vstage.slots[g_vstage.write_slot], VSTAGE_ENT_CAMERA);
    if (!e) return;
    e->u.camera.proj        = *proj;
    e->u.camera.view_now    = view_now ? *view_now : vstage_mat34_identity();
    e->u.camera.has_before  = (view_before != NULL);
    e->u.camera.view_before = view_before ? *view_before : e->u.camera.view_now;
}

void vstage_flat(const VstageMat44 *proj) {
    VstageMat34 id = vstage_mat34_identity();
    vstage_camera(proj, &id, NULL);
}

void vstage_light(const VstageLight *light) {
    if (!g_vstage.initialized || !g_vstage.recording || !light) return;
    VstageEntry *e = slot_push_entry(&g_vstage.slots[g_vstage.write_slot], VSTAGE_ENT_LIGHT);
    if (!e) return;
    e->u.light.light = *light;
}

void vstage_fog(const VstageFog *fog) {
    if (!g_vstage.initialized || !g_vstage.recording) return;
    VstageEntry *e = slot_push_entry(&g_vstage.slots[g_vstage.write_slot], VSTAGE_ENT_FOG);
    if (!e) return;
    if (fog) {
        e->u.fog.fog = *fog;
    } else {
        vstage_fog_defaults(&e->u.fog.fog);
    }
}

void vstage_shadow(const VstageShadowConfig *shadow) {
    if (!g_vstage.initialized || !g_vstage.recording) return;
    VstageEntry *e = slot_push_entry(&g_vstage.slots[g_vstage.write_slot], VSTAGE_ENT_SHADOW);
    if (!e) return;
    if (shadow) {
        e->u.shadow.shadow = *shadow;
    } else {
        vstage_shadow_defaults(&e->u.shadow.shadow);
    }
}

void vstage_post(const VstagePostParams *post) {
    if (!g_vstage.initialized || !g_vstage.recording) return;
    VstageEntry *e = slot_push_entry(&g_vstage.slots[g_vstage.write_slot], VSTAGE_ENT_POST);
    if (!e) return;
    if (post) {
        e->u.post.post = *post;
    } else {
        vstage_post_defaults(&e->u.post.post);
    }
}

VstageResult vstage_draw_batch(const VstageMaterial *mat,
                               const VstagePose *pose,
                               VstagePrimitive prim,
                               VstageVertexLayout layout,
                               const void *vertices,
                               uint32_t vertex_count,
                               const uint16_t *indices,
                               uint32_t index_count,
                               const VstageBounds *bounds) {
    if (!g_vstage.initialized) return VSTAGE_ERR_NOT_INIT;
    if (!g_vstage.recording) return VSTAGE_ERR_STATE;
    if (!mat || !pose || !pose->now || pose->count == 0u || !vertices || vertex_count == 0u) {
        return VSTAGE_ERR_INVALID_ARG;
    }
    if (indices && index_count == 0u) return VSTAGE_ERR_INVALID_ARG;

    VstageStepSlot *slot = &g_vstage.slots[g_vstage.write_slot];

    size_t mtx_bytes = sizeof(VstageMat34) * (size_t)pose->count;
    VstageMat34 *now_copy = (VstageMat34 *)slot_alloc(slot, mtx_bytes, 16u);
    if (!now_copy) return VSTAGE_ERR_ARENA_FULL;
    memcpy(now_copy, pose->now, mtx_bytes);

    VstageMat34 *before_copy = NULL;
    if (pose->before) {
        before_copy = (VstageMat34 *)slot_alloc(slot, mtx_bytes, 16u);
        if (!before_copy) return VSTAGE_ERR_ARENA_FULL;
        memcpy(before_copy, pose->before, mtx_bytes);
    }

    VstageEntry *e = slot_push_entry(slot, VSTAGE_ENT_DRAW);
    if (!e) return VSTAGE_ERR_ARENA_FULL;

    e->u.draw.mat          = *mat;
    e->u.draw.pose_now     = now_copy;
    e->u.draw.pose_before  = before_copy;
    e->u.draw.pose_count   = pose->count;
    e->u.draw.pose_flags   = pose->flags;
    e->u.draw.prim         = prim;
    e->u.draw.layout       = layout;
    e->u.draw.vertices     = vertices;
    e->u.draw.vertex_count = vertex_count;
    e->u.draw.indices      = indices;
    e->u.draw.index_count  = indices ? index_count : 0u;
    e->u.draw.has_bounds   = (bounds != NULL);
    if (bounds) {
        e->u.draw.bounds = *bounds;
    }

    slot->draws_recorded++;
    return VSTAGE_OK;
}

VstageResult vstage_draw_mesh(const VstageMesh *mesh,
                              const VstagePose *pose,
                              const VstageMaterial *materials,
                              uint32_t material_count) {
    if (!g_vstage.initialized) return VSTAGE_ERR_NOT_INIT;
    if (!g_vstage.recording) return VSTAGE_ERR_STATE;
    if (!mesh || !pose || !pose->now || pose->count == 0u || !materials || material_count == 0u) {
        return VSTAGE_ERR_INVALID_ARG;
    }

    VstageStepSlot *slot = &g_vstage.slots[g_vstage.write_slot];

    size_t mtx_bytes = sizeof(VstageMat34) * (size_t)pose->count;
    VstageMat34 *now_copy = (VstageMat34 *)slot_alloc(slot, mtx_bytes, 16u);
    if (!now_copy) return VSTAGE_ERR_ARENA_FULL;
    memcpy(now_copy, pose->now, mtx_bytes);

    VstageMat34 *before_copy = NULL;
    if (pose->before) {
        before_copy = (VstageMat34 *)slot_alloc(slot, mtx_bytes, 16u);
        if (!before_copy) return VSTAGE_ERR_ARENA_FULL;
        memcpy(before_copy, pose->before, mtx_bytes);
    }

    size_t mat_bytes = sizeof(VstageMaterial) * (size_t)material_count;
    VstageMaterial *mat_copy = (VstageMaterial *)slot_alloc(slot, mat_bytes, 8u);
    if (!mat_copy) return VSTAGE_ERR_ARENA_FULL;
    memcpy(mat_copy, materials, mat_bytes);

    VstageEntry *e = slot_push_entry(slot, VSTAGE_ENT_MESH);
    if (!e) return VSTAGE_ERR_ARENA_FULL;

    e->u.mesh.mesh           = mesh;
    e->u.mesh.pose_now       = now_copy;
    e->u.mesh.pose_before    = before_copy;
    e->u.mesh.pose_count     = pose->count;
    e->u.mesh.pose_flags     = pose->flags;
    e->u.mesh.materials      = mat_copy;
    e->u.mesh.material_count = material_count;

    slot->draws_recorded += mesh->submesh_count;
    return VSTAGE_OK;
}

static VstageResult submit_slot_at_alpha(uint32_t slot_idx, float alpha) {
    const VstageStepSlot *slot = &g_vstage.slots[slot_idx];
    VstageStats stats;
    memset(&stats, 0, sizeof(stats));
    stats.step_id              = slot->step_id;
    stats.frame_id             = ++g_vstage.frame_counter;
    stats.draws_recorded       = slot->draws_recorded;
    stats.arena_used_bytes     = (uint32_t)slot->arena_used;
    stats.arena_capacity_bytes = (uint32_t)slot->arena_cap;
    stats.interp_alpha         = alpha;

    VstageResult r = vstage_backend_submit_step(slot, alpha, &stats);
    g_vstage.last_stats = stats;
    if (r == VSTAGE_OK) {
        vstage_cadence_record_frame(&g_vstage.cadence, stats.worker_build_ms, alpha < 0.999f);
    }
    return r;
}

VstageResult vstage_end_step(void) {
    if (!g_vstage.initialized) return VSTAGE_ERR_NOT_INIT;
    if (!g_vstage.recording) return VSTAGE_ERR_STATE;

    uint32_t completed = g_vstage.write_slot;
    g_vstage.recording = false;
    g_vstage.last_completed_slot = (int32_t)completed;
    g_vstage.write_slot = (g_vstage.write_slot + 1u) % VSTAGE_STEP_SLOTS;

    float alphas[2] = {1.0f, 1.0f};
    uint32_t subframes = vstage_cadence_subframes(&g_vstage.cadence, alphas);
    for (uint32_t i = 0; i < subframes; ++i) {
        VstageResult r = submit_slot_at_alpha(completed, alphas[i]);
        if (r != VSTAGE_OK) return r;
    }
    return VSTAGE_OK;
}

VstageResult vstage_render_subframe(float alpha) {
    if (!g_vstage.initialized) return VSTAGE_ERR_NOT_INIT;
    if (g_vstage.recording || g_vstage.last_completed_slot < 0) return VSTAGE_ERR_STATE;
    if (alpha < 0.0f) alpha = 0.0f;
    if (alpha > 1.0f) alpha = 1.0f;
    return submit_slot_at_alpha((uint32_t)g_vstage.last_completed_slot, alpha);
}

VstageResult vstage_host_save_png(const char *path) {
    if (!g_vstage.initialized || !path) return VSTAGE_ERR_INVALID_ARG;
    return vstage_backend_save_png(path);
}

const uint8_t *vstage_host_get_rgba8(uint32_t *out_w, uint32_t *out_h) {
    if (!g_vstage.initialized) return NULL;
    return vstage_backend_get_rgba8(out_w, out_h);
}
