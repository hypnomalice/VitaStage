/* SPDX-License-Identifier: MIT */
#include "vstage_internal.h"
#include "vstage_shader_bank_data.h"

#include <vitagxm/vitagxm.h>
#include <vitacore/vitacore.h>
#include <vitabake/vitabake.h>
#include <vitabake/vitabake_vgxm.h>

#include <psp2/kernel/processmgr.h>

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

struct VstageTexture {
    VgxmTexture *vgxm_tex;
    uint32_t     width;
    uint32_t     height;
};

enum {
    VSH_PLAIN = 0,
    VSH_TEX,
    VSH_MOVING,
    VSH_LIT,
    VSH_TOON,
    VSH_METAL,
    VSH_GHOST,
    VSH_WATER,
    VSH_SHADOW,
    VSH_SHADOW_MOVING,
    VSH_FS,
    VSH_COUNT
};

enum {
    FSH_COLOR = 0,
    FSH_TEX,
    FSH_CUTOUT,
    FSH_SURFACE,
    FSH_WATER,
    FSH_SHADOW,
    FSH_BLOOM_EXT,
    FSH_BLUR,
    FSH_AO,
    FSH_COMPOSITE,
    FSH_COUNT
};

#define VSTAGE_BLEND_COUNT    4u
#define VSTAGE_SEQ_IBO_VERTS  16384u
#define VSTAGE_MAX_SORT_ITEMS 4096u

typedef struct {
    float x, y, u, v;
} FsQuadVert;

typedef struct {
    const VstageMaterial *mat;
    const void           *gpu_vb;
    const uint16_t       *gpu_ib;
    uint32_t              idx_count;
    VstageMat34           model;
    VstageMat44           smvp;
    uint8_t               layout;
    uint8_t               prim;
    uint8_t               pose_flags;
    uint8_t               has_smvp;
} VstageDrawItem;

typedef struct {
    uint64_t key;
    uint32_t idx;
} VstageSortKey;

typedef struct {
    const VgxmPipeline *pipe;
    uint32_t            fi;
    float               tint[4];
    float               fog_col[3];
    float               extra0;
    float               extra1;
    bool                valid;
} DctxFragCache;

typedef struct {
    VgxmShader *vsh[VSH_COUNT];
    VgxmShader *fsh[FSH_COUNT];

    /* Pre-resolved fast uniform handles */
    VgxmUniform v_mvp[VSH_COUNT];
    VgxmUniform v_shd_mvp[VSH_COUNT];
    VgxmUniform v_light_dir[VSH_COUNT];
    VgxmUniform v_eye_obj[VSH_COUNT];
    VgxmUniform v_light_col[VSH_COUNT];
    VgxmUniform v_light_amb[VSH_COUNT];
    VgxmUniform v_mat_cfg[VSH_COUNT];
    VgxmUniform v_interp;
    VgxmUniform v_shd_interp;
    VgxmUniform v_water_cfg;

    VgxmUniform f_tint[FSH_COUNT];
    VgxmUniform f_fog_col[FSH_COUNT];
    VgxmUniform f_shd_cfg;
    VgxmUniform f_alpha;
    VgxmUniform f_bloom_params;
    VgxmUniform f_blur_step;
    VgxmUniform f_ao_cfg;
    VgxmUniform f_comp_a;
    VgxmUniform f_comp_b;
    VgxmUniform f_comp_mist;

    /* Lazy-cached 3D pipelines: [vsh 0..7][fsh 0..4][blend 0..3] */
    VgxmPipeline *pipes[8][5][VSTAGE_BLEND_COUNT];
    VgxmPipeline *shadow_pipe[4]; /* Per vertex layout (0..3) */

    /* Fixed post-FX pipelines */
    VgxmPipeline *pipe_bloom_ext;
    VgxmPipeline *pipe_blur;
    VgxmPipeline *pipe_ao;
    VgxmPipeline *pipe_composite;

    VgxmBank            *bank;
    VgxmTexture         *white_tex;
    VgxmTexture         *black_tex;
    VgxmBuffer          *fs_quad_vb;
    VgxmBuffer          *seq_ibo;
    VgxmDeferredContext *main_dctx;
    VgxmDeferredContext *shadow_dctx;

    /* Persistent zero-alloc TBDR draw-sort buffers (used exclusively by Core-1 worker) */
    VstageDrawItem *sort_items;
    VstageSortKey  *sort_keys;

    /* Lazily-allocated offscreen TBDR targets (created on-demand per active feature) */
    VgxmTarget *shadow_target;  /* 512x512 depth-only sampleable */
    VgxmTarget *scene_target;   /* WxH RGBA8 (+ depth_sampleable only when AO/DoF/mist used) */
    VgxmTarget *bloom_a;        /* W/4 x H/4 RGB565 */
    VgxmTarget *post_scratch;   /* W/4 x H/4 RGB565 (shared by Bloom & DoF horizontal blur) */
    VgxmTarget *dof_b;          /* W/4 x H/4 RGB565 */
    VgxmTarget *ao_target;      /* W/4 x H/4 RGBA8 */

    uint32_t width;
    uint32_t height;
    bool     enable_worker;
    bool     enable_post_targets;
    bool     scene_has_depth_sampleable;
    bool     owns_vgxm;
    bool     owns_vcore;
    bool     initialized;
} VstageVita;

static VstageVita g_vita;

static uint32_t select_vsh_index(VstageVertexLayout layout, VstageShaderMode mode) {
    if (layout == VSTAGE_VTX_PLAIN)  return VSH_PLAIN;
    if (layout == VSTAGE_VTX_TEX)    return VSH_TEX;
    if (layout == VSTAGE_VTX_MOVING) return VSH_MOVING;
    switch (mode) {
        case VSTAGE_SHADER_TOON_TEX:  return VSH_TOON;
        case VSTAGE_SHADER_METAL_TEX: return VSH_METAL;
        case VSTAGE_SHADER_GHOST:     return VSH_GHOST;
        case VSTAGE_SHADER_WATER:     return VSH_WATER;
        case VSTAGE_SHADER_LIT_TEX:
        default:                      return VSH_LIT;
    }
}

static uint32_t select_fsh_index(VstageVertexLayout layout, VstageShaderMode mode) {
    if (layout == VSTAGE_VTX_PLAIN)          return FSH_COLOR;
    if (mode == VSTAGE_SHADER_ALPHATEST_TEX) return FSH_CUTOUT;
    if (layout == VSTAGE_VTX_LIT) {
        if (mode == VSTAGE_SHADER_WATER) return FSH_WATER;
        return FSH_SURFACE;
    }
    return FSH_TEX;
}

static VgxmBlendPreset map_blend(VstageBlendMode b) {
    switch (b) {
        case VSTAGE_BLEND_ALPHA:    return VGXM_BLEND_ALPHA;
        case VSTAGE_BLEND_ADDITIVE: return VGXM_BLEND_ADDITIVE;
        case VSTAGE_BLEND_MULTIPLY: return VGXM_BLEND_MULTIPLY;
        case VSTAGE_BLEND_OPAQUE:
        default:                    return VGXM_BLEND_NONE;
    }
}

static VgxmCullMode map_cull(VstageCullMode c) {
    switch (c) {
        case VSTAGE_CULL_BACK:  return VGXM_CULL_CW;
        case VSTAGE_CULL_FRONT: return VGXM_CULL_CCW;
        case VSTAGE_CULL_NONE:
        default:                return VGXM_CULL_NONE;
    }
}

static void map_depth(VstageDepthMode d, bool *test, bool *write, VgxmDepthFunc *func) {
    switch (d) {
        case VSTAGE_DEPTH_LESS_WRITE:   *test = true;  *write = true;  *func = VGXM_DEPTH_LESS;   break;
        case VSTAGE_DEPTH_LESS_READ:    *test = true;  *write = false; *func = VGXM_DEPTH_LESS;   break;
        case VSTAGE_DEPTH_LEQUAL_WRITE: *test = true;  *write = true;  *func = VGXM_DEPTH_LEQUAL; break;
        case VSTAGE_DEPTH_LEQUAL_READ:  *test = true;  *write = false; *func = VGXM_DEPTH_LEQUAL; break;
        case VSTAGE_DEPTH_NONE:
        default:                        *test = false; *write = false; *func = VGXM_DEPTH_ALWAYS; break;
    }
}

static void fill_vertex_layout(VgxmPipelineDesc *pd, VstageVertexLayout layout, bool shadow_only) {
    pd->stream_count = 1u;
    pd->streams[0].index_source = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
    switch (layout) {
        case VSTAGE_VTX_PLAIN:
            pd->streams[0].stride = (uint16_t)sizeof(VstagePlainVertex);
            pd->attribs[0] = (VgxmVertexAttrib){ "a_pos", 0u, (uint16_t)offsetof(VstagePlainVertex, x), SCE_GXM_ATTRIBUTE_FORMAT_F32, 3u };
            if (shadow_only) { pd->attrib_count = 1u; return; }
            pd->attribs[1] = (VgxmVertexAttrib){ "a_col", 0u, (uint16_t)offsetof(VstagePlainVertex, r), SCE_GXM_ATTRIBUTE_FORMAT_U8N, 4u };
            pd->attrib_count = 2u;
            break;
        case VSTAGE_VTX_TEX:
            pd->streams[0].stride = (uint16_t)sizeof(VstageVertex);
            pd->attribs[0] = (VgxmVertexAttrib){ "a_pos", 0u, (uint16_t)offsetof(VstageVertex, x), SCE_GXM_ATTRIBUTE_FORMAT_F32, 3u };
            if (shadow_only) { pd->attrib_count = 1u; return; }
            pd->attribs[1] = (VgxmVertexAttrib){ "a_uv",  0u, (uint16_t)offsetof(VstageVertex, u), SCE_GXM_ATTRIBUTE_FORMAT_F32, 2u };
            pd->attribs[2] = (VgxmVertexAttrib){ "a_col", 0u, (uint16_t)offsetof(VstageVertex, r), SCE_GXM_ATTRIBUTE_FORMAT_U8N, 4u };
            pd->attrib_count = 3u;
            break;
        case VSTAGE_VTX_MOVING:
            pd->streams[0].stride = (uint16_t)sizeof(VstageMovingVertex);
            pd->attribs[0] = (VgxmVertexAttrib){ "a_pos",   0u, (uint16_t)offsetof(VstageMovingVertex, x),       SCE_GXM_ATTRIBUTE_FORMAT_F32, 3u };
            pd->attribs[1] = (VgxmVertexAttrib){ "a_delta", 0u, (uint16_t)offsetof(VstageMovingVertex, delta.x), SCE_GXM_ATTRIBUTE_FORMAT_S16, 4u };
            if (shadow_only) { pd->attrib_count = 2u; return; }
            pd->attribs[2] = (VgxmVertexAttrib){ "a_uv",    0u, (uint16_t)offsetof(VstageMovingVertex, u),       SCE_GXM_ATTRIBUTE_FORMAT_F32, 2u };
            pd->attribs[3] = (VgxmVertexAttrib){ "a_col",   0u, (uint16_t)offsetof(VstageMovingVertex, r),       SCE_GXM_ATTRIBUTE_FORMAT_U8N, 4u };
            pd->attrib_count = 4u;
            break;
        case VSTAGE_VTX_LIT:
        default:
            pd->streams[0].stride = (uint16_t)sizeof(VstageLitVertex);
            pd->attribs[0] = (VgxmVertexAttrib){ "a_pos", 0u, (uint16_t)offsetof(VstageLitVertex, x),  SCE_GXM_ATTRIBUTE_FORMAT_F32, 3u };
            if (shadow_only) { pd->attrib_count = 1u; return; }
            pd->attribs[1] = (VgxmVertexAttrib){ "a_nrm", 0u, (uint16_t)offsetof(VstageLitVertex, nx), SCE_GXM_ATTRIBUTE_FORMAT_F32, 3u };
            pd->attribs[2] = (VgxmVertexAttrib){ "a_uv",  0u, (uint16_t)offsetof(VstageLitVertex, u),  SCE_GXM_ATTRIBUTE_FORMAT_F32, 2u };
            pd->attribs[3] = (VgxmVertexAttrib){ "a_col", 0u, (uint16_t)offsetof(VstageLitVertex, r),  SCE_GXM_ATTRIBUTE_FORMAT_U8N, 4u };
            pd->attrib_count = 4u;
            break;
    }
}

static VgxmPipeline *ensure_pipeline_main_thread(VstageVertexLayout layout,
                                                 VstageShaderMode mode,
                                                 VstageBlendMode blend) {
    uint32_t vi = select_vsh_index(layout, mode);
    uint32_t fi = select_fsh_index(layout, mode);
    uint32_t bi = (uint32_t)blend;
    if (vi >= 8u || fi >= 5u || bi >= VSTAGE_BLEND_COUNT) return NULL;
    if (g_vita.pipes[vi][fi][bi]) return g_vita.pipes[vi][fi][bi];

    VgxmPipelineDesc pd;
    vgxm_pipeline_desc_defaults(&pd);
    pd.vertex_shader   = g_vita.vsh[vi];
    pd.fragment_shader = g_vita.fsh[fi];
    pd.blend           = map_blend(blend);
    pd.depth_test      = true;
    pd.depth_write     = true;
    pd.depth_func      = VGXM_DEPTH_LESS;
    pd.cull            = VGXM_CULL_NONE;
    pd.output_format   = SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4;
    fill_vertex_layout(&pd, layout, false);

    g_vita.pipes[vi][fi][bi] = vgxm_pipeline_create(&pd);
    return g_vita.pipes[vi][fi][bi];
}

static VgxmPipeline *ensure_shadow_pipeline(VstageVertexLayout layout) {
    uint32_t li = (uint32_t)layout;
    if (li >= 4u) return NULL;
    if (g_vita.shadow_pipe[li]) return g_vita.shadow_pipe[li];

    VgxmPipelineDesc pd;
    vgxm_pipeline_desc_defaults(&pd);
    pd.vertex_shader       = (layout == VSTAGE_VTX_MOVING)
                             ? g_vita.vsh[VSH_SHADOW_MOVING]
                             : g_vita.vsh[VSH_SHADOW];
    pd.fragment_shader     = g_vita.fsh[FSH_SHADOW];
    pd.blend               = VGXM_BLEND_NONE;
    pd.color_write_disable = true;
    pd.depth_test          = true;
    pd.depth_write         = true;
    pd.depth_func          = VGXM_DEPTH_LESS;
    pd.cull                = VGXM_CULL_CCW; /* Front-face cull in shadow pass eliminates self-shadow acne */
    pd.depth_bias_factor   = 2;
    pd.depth_bias_units    = 6;
    pd.output_format       = SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4;
    fill_vertex_layout(&pd, layout, true);

    g_vita.shadow_pipe[li] = vgxm_pipeline_create(&pd);
    return g_vita.shadow_pipe[li];
}

static VgxmPipeline *create_fs_pipeline(VgxmShader *frag) {
    VgxmPipelineDesc pd;
    vgxm_pipeline_desc_defaults(&pd);
    pd.vertex_shader   = g_vita.vsh[VSH_FS];
    pd.fragment_shader = frag;
    pd.blend           = VGXM_BLEND_NONE;
    pd.depth_test      = false;
    pd.depth_write     = false;
    pd.cull            = VGXM_CULL_NONE;
    pd.output_format   = SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4;
    pd.stream_count    = 1u;
    pd.streams[0].stride       = (uint16_t)sizeof(FsQuadVert);
    pd.streams[0].index_source = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
    pd.attrib_count = 2u;
    pd.attribs[0] = (VgxmVertexAttrib){ "a_pos", 0u, (uint16_t)offsetof(FsQuadVert, x), SCE_GXM_ATTRIBUTE_FORMAT_F32, 2u };
    pd.attribs[1] = (VgxmVertexAttrib){ "a_uv",  0u, (uint16_t)offsetof(FsQuadVert, u), SCE_GXM_ATTRIBUTE_FORMAT_F32, 2u };
    return vgxm_pipeline_create(&pd);
}

static VgxmTexture *make_solid_tex(uint32_t abgr) {
    uint32_t pixels[64];
    for (uint32_t i = 0u; i < 64u; ++i) pixels[i] = abgr;
    VgxmTextureDesc td;
    memset(&td, 0, sizeof(td));
    td.width        = 8u;
    td.height       = 8u;
    td.mip_levels   = 1u;
    td.format       = VGXM_TEX_RGBA8;
    td.domain       = VGXM_MEM_CDRAM;
    td.swizzled     = false;
    td.min_filter   = VGXM_FILTER_NEAREST;
    td.mag_filter   = VGXM_FILTER_NEAREST;
    td.wrap_u       = VGXM_WRAP_CLAMP;
    td.wrap_v       = VGXM_WRAP_CLAMP;
    td.initial_data = pixels;
    return vgxm_texture_create(&td);
}

static void quarter_dims(uint32_t *out_qw, uint32_t *out_qh) {
    uint32_t qw = (g_vita.width  / 4u) & ~1u; if (qw < 32u) qw = 32u;
    uint32_t qh = (g_vita.height / 4u) & ~1u; if (qh < 32u) qh = 32u;
    *out_qw = qw;
    *out_qh = qh;
}

static bool ensure_shadow_target(void) {
    if (!g_vita.enable_post_targets) return false;
    if (g_vita.shadow_target) return true;

    VgxmTargetDesc sd;
    vgxm_target_desc_defaults(&sd, 512u, 512u);
    sd.depth_only       = true;
    sd.depth_sampleable = true;
    sd.with_depth       = true;
    sd.scenes_per_frame = 2u;
    g_vita.shadow_target = vgxm_target_create(&sd);
    return g_vita.shadow_target != NULL;
}

static bool ensure_post_targets(const VstagePostParams *pp) {
    if (!g_vita.enable_post_targets || !pp) return false;

    const bool need_depth = pp->ao_enabled || pp->dof_enabled || pp->mist_enabled;

    if (!g_vita.scene_target || (need_depth && !g_vita.scene_has_depth_sampleable)) {
        if (g_vita.scene_target) {
            vgxm_target_destroy(g_vita.scene_target);
            g_vita.scene_target = NULL;
            g_vita.scene_has_depth_sampleable = false;
        }
        VgxmTargetDesc sc;
        vgxm_target_desc_defaults(&sc, g_vita.width, g_vita.height);
        sc.with_depth       = true;
        sc.depth_sampleable = need_depth; /* Avoid DF32M depth force-store when only Bloom/Tonemap runs */
        sc.swizzled         = false;
        sc.scenes_per_frame = 2u;
        g_vita.scene_target = vgxm_target_create(&sc);
        if (!g_vita.scene_target) return false;
        g_vita.scene_has_depth_sampleable = need_depth;
    }

    uint32_t qw = 0u, qh = 0u;
    quarter_dims(&qw, &qh);

    VgxmTargetDesc qt565;
    vgxm_target_desc_defaults(&qt565, qw, qh);
    qt565.with_depth       = false;
    qt565.swizzled         = false;
    qt565.color_format     = VGXM_COLOR_RGB565; /* Half CDRAM & half PBE/texture bandwidth */
    qt565.scenes_per_frame = 2u;

    if (pp->bloom_enabled && !g_vita.bloom_a) {
        g_vita.bloom_a = vgxm_target_create(&qt565);
        if (!g_vita.bloom_a) return false;
    }
    if ((pp->bloom_enabled || pp->dof_enabled) && !g_vita.post_scratch) {
        g_vita.post_scratch = vgxm_target_create(&qt565);
        if (!g_vita.post_scratch) return false;
    }
    if (pp->dof_enabled && !g_vita.dof_b) {
        g_vita.dof_b = vgxm_target_create(&qt565);
        if (!g_vita.dof_b) return false;
    }
    if (pp->ao_enabled && !g_vita.ao_target) {
        VgxmTargetDesc qao;
        vgxm_target_desc_defaults(&qao, qw, qh);
        qao.with_depth       = false;
        qao.swizzled         = false;
        qao.color_format     = VGXM_COLOR_RGBA8;
        qao.scenes_per_frame = 2u;
        g_vita.ao_target = vgxm_target_create(&qao);
        if (!g_vita.ao_target) return false;
    }
    return true;
}

VstageResult vstage_backend_init(const VstageConfig *cfg) {
    memset(&g_vita, 0, sizeof(g_vita));
    g_vita.width               = cfg->width;
    g_vita.height              = cfg->height;
    g_vita.enable_worker       = cfg->enable_worker;
    g_vita.enable_post_targets = cfg->enable_post_targets;

    if (cfg->init_vitacore) {
        VcoreConfig vc;
        vcore_config_defaults(&vc);
        vc.enable_jobs     = true;
        vc.enable_async_io = false;
        vc.enable_power_cb = true;
        if (vcore_init(&vc) == VCORE_OK) {
            g_vita.owns_vcore = true;
        }
    }

    if (cfg->init_vitagxm) {
        VgxmDesc gd;
        vgxm_desc_defaults(&gd);
        gd.vsync = cfg->vsync;
        if (cfg->width != VGXM_DISPLAY_WIDTH || cfg->height != VGXM_DISPLAY_HEIGHT) {
            gd.render_width  = cfg->width;
            gd.render_height = cfg->height;
        }
        VgxmResult gr = vgxm_init(&gd);
        if (gr != VGXM_OK && gr != VGXM_ERR_ALREADY_INIT) {
            vstage_backend_shutdown();
            return VSTAGE_ERR_BACKEND;
        }
        g_vita.owns_vgxm = (gr == VGXM_OK);
    }

    g_vita.bank = vgxm_bank_load_mem(g_vstage_shader_bank, g_vstage_shader_bank_size);
    if (!g_vita.bank) {
        vstage_backend_shutdown();
        return VSTAGE_ERR_BACKEND;
    }

    static const char *kVshNames[VSH_COUNT] = {
        "vstage_plain_v", "vstage_tex_v", "vstage_moving_v", "vstage_lit_v",
        "vstage_toon_v", "vstage_metal_v", "vstage_ghost_v", "vstage_water_v",
        "vstage_shadow_v", "vstage_shadow_moving_v", "vstage_fs_v"
    };
    static const char *kFshNames[FSH_COUNT] = {
        "vstage_color_f", "vstage_tex_f", "vstage_tex_cutout_f", "vstage_surface_f",
        "vstage_water_f", "vstage_shadow_f", "vstage_bloom_extract_f",
        "vstage_blur_f", "vstage_ao_f", "vstage_composite_f"
    };

    for (uint32_t i = 0; i < VSH_COUNT; ++i) {
        g_vita.vsh[i] = vgxm_bank_get_shader(g_vita.bank, kVshNames[i], VGXM_STAGE_VERTEX);
        if (!g_vita.vsh[i]) { vstage_backend_shutdown(); return VSTAGE_ERR_BACKEND; }
        g_vita.v_mvp[i]       = vgxm_shader_uniform(g_vita.vsh[i], "u_mvp");
        g_vita.v_shd_mvp[i]   = vgxm_shader_uniform(g_vita.vsh[i], "u_shd_mvp");
        g_vita.v_light_dir[i] = vgxm_shader_uniform(g_vita.vsh[i], "u_light_dir");
        g_vita.v_eye_obj[i]   = vgxm_shader_uniform(g_vita.vsh[i], "u_eye_obj");
        g_vita.v_light_col[i] = vgxm_shader_uniform(g_vita.vsh[i], "u_light_col");
        g_vita.v_light_amb[i] = vgxm_shader_uniform(g_vita.vsh[i], "u_light_amb");
        g_vita.v_mat_cfg[i]   = vgxm_shader_uniform(g_vita.vsh[i], "u_mat_cfg");
    }
    g_vita.v_interp     = vgxm_shader_uniform(g_vita.vsh[VSH_MOVING],        "u_interp");
    g_vita.v_shd_interp = vgxm_shader_uniform(g_vita.vsh[VSH_SHADOW_MOVING], "u_interp");
    g_vita.v_water_cfg  = vgxm_shader_uniform(g_vita.vsh[VSH_WATER],         "u_water_cfg");

    for (uint32_t i = 0; i < FSH_COUNT; ++i) {
        g_vita.fsh[i] = vgxm_bank_get_shader(g_vita.bank, kFshNames[i], VGXM_STAGE_FRAGMENT);
        if (!g_vita.fsh[i]) { vstage_backend_shutdown(); return VSTAGE_ERR_BACKEND; }
        g_vita.f_tint[i]    = vgxm_shader_uniform(g_vita.fsh[i], "u_tint");
        g_vita.f_fog_col[i] = vgxm_shader_uniform(g_vita.fsh[i], "u_fog_col");
    }
    g_vita.f_alpha        = vgxm_shader_uniform(g_vita.fsh[FSH_CUTOUT],    "u_alpha");
    g_vita.f_shd_cfg      = vgxm_shader_uniform(g_vita.fsh[FSH_SURFACE],   "u_shd_cfg");
    g_vita.f_bloom_params = vgxm_shader_uniform(g_vita.fsh[FSH_BLOOM_EXT], "u_params");
    g_vita.f_blur_step    = vgxm_shader_uniform(g_vita.fsh[FSH_BLUR],      "u_step");
    g_vita.f_ao_cfg       = vgxm_shader_uniform(g_vita.fsh[FSH_AO],        "u_ao_cfg");
    g_vita.f_comp_a       = vgxm_shader_uniform(g_vita.fsh[FSH_COMPOSITE], "u_post_a");
    g_vita.f_comp_b       = vgxm_shader_uniform(g_vita.fsh[FSH_COMPOSITE], "u_post_b");
    g_vita.f_comp_mist    = vgxm_shader_uniform(g_vita.fsh[FSH_COMPOSITE], "u_mist_col");

    g_vita.white_tex = make_solid_tex(0xFFFFFFFFu);
    g_vita.black_tex = make_solid_tex(0xFF000000u);
    if (!g_vita.white_tex || !g_vita.black_tex) {
        vstage_backend_shutdown();
        return VSTAGE_ERR_OOM;
    }

    static const FsQuadVert kFsQuad[4] = {
        { -1.0f,  1.0f, 0.0f, 0.0f },
        { -1.0f, -1.0f, 0.0f, 1.0f },
        {  1.0f,  1.0f, 1.0f, 0.0f },
        {  1.0f, -1.0f, 1.0f, 1.0f }
    };
    VgxmBufferDesc qbd = { sizeof(kFsQuad), 16u, VGXM_MEM_CDRAM, kFsQuad };
    g_vita.fs_quad_vb = vgxm_buffer_create(&qbd);

    /* Shared static sequential 16-bit IBO in CDRAM for non-indexed VSTAGE_ENT_DRAW batches */
    uint16_t *seq_tmp = (uint16_t *)malloc(VSTAGE_SEQ_IBO_VERTS * sizeof(uint16_t));
    if (seq_tmp) {
        for (uint32_t k = 0u; k < VSTAGE_SEQ_IBO_VERTS; ++k) seq_tmp[k] = (uint16_t)k;
        VgxmBufferDesc sbd = { VSTAGE_SEQ_IBO_VERTS * sizeof(uint16_t), 16u, VGXM_MEM_CDRAM, seq_tmp };
        g_vita.seq_ibo = vgxm_buffer_create(&sbd);
        free(seq_tmp);
    }

    g_vita.pipe_bloom_ext = create_fs_pipeline(g_vita.fsh[FSH_BLOOM_EXT]);
    g_vita.pipe_blur      = create_fs_pipeline(g_vita.fsh[FSH_BLUR]);
    g_vita.pipe_ao        = create_fs_pipeline(g_vita.fsh[FSH_AO]);
    g_vita.pipe_composite = create_fs_pipeline(g_vita.fsh[FSH_COMPOSITE]);

    VgxmDeferredDesc dd;
    vgxm_deferred_desc_defaults(&dd);
    dd.vdm_bytes       = 128u * 1024u;
    dd.vertex_bytes    = 512u * 1024u;
    dd.fragment_bytes  = 256u * 1024u;
    dd.transient_bytes = 2u * 1024u * 1024u;
    g_vita.main_dctx   = vgxm_deferred_create(&dd);

    VgxmDeferredDesc sdd;
    vgxm_deferred_desc_defaults(&sdd);
    sdd.vdm_bytes       = 32u * 1024u;
    sdd.vertex_bytes    = 128u * 1024u;
    sdd.fragment_bytes  = 32u * 1024u;
    sdd.transient_bytes = 512u * 1024u;
    g_vita.shadow_dctx  = vgxm_deferred_create(&sdd);

    g_vita.sort_items = (VstageDrawItem *)malloc(sizeof(VstageDrawItem) * VSTAGE_MAX_SORT_ITEMS);
    g_vita.sort_keys  = (VstageSortKey *)malloc(sizeof(VstageSortKey) * VSTAGE_MAX_SORT_ITEMS);

    if (!g_vita.main_dctx || !g_vita.shadow_dctx || !g_vita.sort_items || !g_vita.sort_keys) {
        vstage_backend_shutdown();
        return VSTAGE_ERR_OOM;
    }

    g_vita.initialized = true;
    return VSTAGE_OK;
}

void vstage_backend_shutdown(void) {
    if (g_vita.initialized) vgxm_wait_idle();

    if (g_vita.shadow_target)  vgxm_target_destroy(g_vita.shadow_target);
    if (g_vita.scene_target)   vgxm_target_destroy(g_vita.scene_target);
    if (g_vita.bloom_a)        vgxm_target_destroy(g_vita.bloom_a);
    if (g_vita.post_scratch)   vgxm_target_destroy(g_vita.post_scratch);
    if (g_vita.dof_b)          vgxm_target_destroy(g_vita.dof_b);
    if (g_vita.ao_target)      vgxm_target_destroy(g_vita.ao_target);

    if (g_vita.main_dctx)      vgxm_deferred_destroy(g_vita.main_dctx);
    if (g_vita.shadow_dctx)    vgxm_deferred_destroy(g_vita.shadow_dctx);
    if (g_vita.fs_quad_vb)     vgxm_buffer_destroy(g_vita.fs_quad_vb);
    if (g_vita.seq_ibo)        vgxm_buffer_destroy(g_vita.seq_ibo);

    free(g_vita.sort_items);
    free(g_vita.sort_keys);

    if (g_vita.pipe_bloom_ext) vgxm_pipeline_destroy(g_vita.pipe_bloom_ext);
    if (g_vita.pipe_blur)      vgxm_pipeline_destroy(g_vita.pipe_blur);
    if (g_vita.pipe_ao)        vgxm_pipeline_destroy(g_vita.pipe_ao);
    if (g_vita.pipe_composite) vgxm_pipeline_destroy(g_vita.pipe_composite);

    for (uint32_t i = 0; i < 4u; ++i) {
        if (g_vita.shadow_pipe[i]) vgxm_pipeline_destroy(g_vita.shadow_pipe[i]);
    }
    for (uint32_t v = 0; v < 8u; ++v) {
        for (uint32_t f = 0; f < 5u; ++f) {
            for (uint32_t b = 0; b < VSTAGE_BLEND_COUNT; ++b) {
                if (g_vita.pipes[v][f][b]) vgxm_pipeline_destroy(g_vita.pipes[v][f][b]);
            }
        }
    }
    for (uint32_t i = 0; i < VSH_COUNT; ++i) {
        if (g_vita.vsh[i]) vgxm_shader_destroy(g_vita.vsh[i]);
    }
    for (uint32_t i = 0; i < FSH_COUNT; ++i) {
        if (g_vita.fsh[i]) vgxm_shader_destroy(g_vita.fsh[i]);
    }
    if (g_vita.bank)      vgxm_bank_destroy(g_vita.bank);
    if (g_vita.white_tex) vgxm_texture_destroy(g_vita.white_tex);
    if (g_vita.black_tex) vgxm_texture_destroy(g_vita.black_tex);
    if (g_vita.owns_vgxm) vgxm_shutdown();
    if (g_vita.owns_vcore) vcore_shutdown();

    memset(&g_vita, 0, sizeof(g_vita));
}

VstageTexture *vstage_backend_tex_create_rgba8(uint32_t width, uint32_t height,
                                               const void *rgba8_pixels,
                                               VstageFilter filter, VstageWrap wrap) {
    VstageTexture *t = (VstageTexture *)calloc(1u, sizeof(VstageTexture));
    if (!t) return NULL;

    VgxmTextureDesc td;
    memset(&td, 0, sizeof(td));
    td.width        = width;
    td.height       = height;
    td.mip_levels   = 1u;
    td.format       = VGXM_TEX_RGBA8;
    td.domain       = VGXM_MEM_CDRAM;
    td.swizzled     = ((width & (width - 1u)) == 0u) && ((height & (height - 1u)) == 0u) &&
                      width >= 16u && height >= 16u;
    td.min_filter   = (filter == VSTAGE_FILTER_NEAREST) ? VGXM_FILTER_NEAREST : VGXM_FILTER_LINEAR;
    td.mag_filter   = td.min_filter;
    td.wrap_u       = (wrap == VSTAGE_WRAP_REPEAT) ? VGXM_WRAP_REPEAT : VGXM_WRAP_CLAMP;
    td.wrap_v       = td.wrap_u;
    td.initial_data = rgba8_pixels;

    t->vgxm_tex = vgxm_texture_create(&td);
    if (!t->vgxm_tex) { free(t); return NULL; }
    t->width  = width;
    t->height = height;
    return t;
}

VstageTexture *vstage_backend_tex_load_vgxt(const char *vgxt_path, const char *entry_name,
                                            VstageFilter filter, VstageWrap wrap) {
    VbakeTexBank *tb = vbake_tbank_open_file(vgxt_path);
    if (!tb) return NULL;

    VbakeTexEntry ent;
    if (vbake_tbank_find_name(tb, entry_name, &ent) != VBAKE_OK) {
        vbake_tbank_close(tb);
        return NULL;
    }

    VgxmTextureFormat gfmt;
    if (!vbake_to_vgxm_tex_format(ent.format, &gfmt)) {
        vbake_tbank_close(tb);
        return NULL;
    }

    void *blob = malloc(ent.data_size);
    if (!blob) { vbake_tbank_close(tb); return NULL; }
    if (vbake_tbank_read_data(tb, &ent, blob, ent.data_size) != VBAKE_OK) {
        free(blob); vbake_tbank_close(tb); return NULL;
    }

    uint32_t pal[256];
    const uint32_t *pal_ptr = NULL;
    if (ent.palette_size > 0u && ent.palette_size <= sizeof(pal)) {
        if (vbake_tbank_read_palette(tb, &ent, pal, sizeof(pal)) == VBAKE_OK) {
            pal_ptr = pal;
        }
    }
    vbake_tbank_close(tb);

    VgxmTextureDesc td;
    memset(&td, 0, sizeof(td));
    td.width         = ent.width;
    td.height        = ent.height;
    td.mip_levels    = (ent.mip_count > 0u) ? ent.mip_count : 1u;
    td.format        = gfmt;
    td.domain        = VGXM_MEM_CDRAM;
    td.swizzled      = (ent.flags & VBAKE_TEX_FLAG_SWIZZLED) != 0u;
    td.pre_swizzled  = td.swizzled;
    td.srgb          = (ent.flags & VBAKE_TEX_FLAG_SRGB) != 0u;
    td.min_filter    = (filter == VSTAGE_FILTER_NEAREST) ? VGXM_FILTER_NEAREST : VGXM_FILTER_LINEAR;
    td.mag_filter    = td.min_filter;
    td.wrap_u        = (wrap == VSTAGE_WRAP_REPEAT) ? VGXM_WRAP_REPEAT : VGXM_WRAP_CLAMP;
    td.wrap_v        = td.wrap_u;
    td.initial_data  = blob;
    td.initial_bytes = ent.data_size;
    td.palette_rgba  = pal_ptr;

    VstageTexture *t = (VstageTexture *)calloc(1u, sizeof(VstageTexture));
    if (t) {
        t->vgxm_tex = vgxm_texture_create(&td);
        if (!t->vgxm_tex) { free(t); t = NULL; }
        else { t->width = ent.width; t->height = ent.height; }
    }
    free(blob);
    return t;
}

void vstage_backend_tex_destroy(VstageTexture *tex) {
    if (!tex) return;
    if (tex->vgxm_tex) vgxm_texture_destroy(tex->vgxm_tex);
    free(tex);
}

VstageResult vstage_backend_mesh_upload(VstageMesh *mesh,
                                        const VstageLitVertex *verts, uint32_t vcount,
                                        const uint16_t *indices, uint32_t icount) {
    VgxmBufferDesc vbd = { (size_t)vcount * sizeof(VstageLitVertex), 16u, VGXM_MEM_CDRAM, verts };
    VgxmBufferDesc ibd = { (size_t)icount * sizeof(uint16_t),        16u, VGXM_MEM_CDRAM, indices };
    mesh->gpu_vbo = vgxm_buffer_create(&vbd);
    mesh->gpu_ibo = vgxm_buffer_create(&ibd);
    if (!mesh->gpu_vbo || !mesh->gpu_ibo) {
        vstage_backend_mesh_release(mesh);
        return VSTAGE_ERR_OOM;
    }
    return VSTAGE_OK;
}

void vstage_backend_mesh_release(VstageMesh *mesh) {
    if (!mesh) return;
    if (mesh->gpu_vbo) { vgxm_buffer_destroy((VgxmBuffer *)mesh->gpu_vbo); mesh->gpu_vbo = NULL; }
    if (mesh->gpu_ibo) { vgxm_buffer_destroy((VgxmBuffer *)mesh->gpu_ibo); mesh->gpu_ibo = NULL; }
}

typedef struct {
    const VstageStepSlot *slot;
    float                 alpha;
    bool                  want_shadows;
    VstageShadowConfig    shadow_cfg;
    VstageMat44           shadow_vp;
    VgxmCommandList       main_cl;
    VgxmCommandList       shadow_cl;
    VstageResult          result;
    uint32_t              draws_submitted;
    uint32_t              draws_culled;
    uint32_t              shadow_draws;
    uint32_t              triangles;
    float                 build_ms;
} VstageWorkerJob;

static uint64_t make_draw_sort_key(const VstageMaterial *mat,
                                   VstageVertexLayout layout,
                                   const void *gpu_vb,
                                   uint32_t seq_idx) {
    uint32_t bucket;
    if (mat->blend != VSTAGE_BLEND_OPAQUE) {
        /* Preserve exact submission order for alpha/additive/multiply transparents */
        return (3ULL << 62) | (uint64_t)seq_idx;
    }
    if (mat->shader == VSTAGE_SHADER_WATER)              bucket = 2u;
    else if (mat->shader == VSTAGE_SHADER_ALPHATEST_TEX) bucket = 1u;
    else                                                 bucket = 0u;

    uint32_t vi = select_vsh_index(layout, mat->shader);
    uint32_t fi = select_fsh_index(layout, mat->shader);
    uint32_t bi = (uint32_t)mat->blend;
    uint64_t pipe_bits = ((uint64_t)vi << 5) | ((uint64_t)fi << 2) | (uint64_t)bi;

    const void *tex_ptr = (mat->shader != VSTAGE_SHADER_UNLIT_COLOR && mat->tex0)
                        ? (const void *)mat->tex0->vgxm_tex
                        : (const void *)g_vita.white_tex;
    uint64_t tex_bits = ((uintptr_t)tex_ptr >> 4) & 0xFFFFFULL;
    uint64_t vbo_bits = ((uintptr_t)gpu_vb >> 4) & 0xFFFFFULL;

    return ((uint64_t)bucket << 62)
         | (pipe_bits << 52)
         | (tex_bits << 32)
         | (vbo_bits << 12)
         | (uint64_t)(seq_idx & 0xFFFu);
}

static void sort_draw_keys(VstageSortKey *arr, uint32_t n) {
    static const uint32_t kGaps[] = { 701u, 301u, 132u, 57u, 23u, 10u, 4u, 1u };
    for (uint32_t g = 0u; g < sizeof(kGaps) / sizeof(kGaps[0]); ++g) {
        uint32_t gap = kGaps[g];
        if (gap >= n) continue;
        for (uint32_t i = gap; i < n; ++i) {
            VstageSortKey tmp = arr[i];
            uint32_t j = i;
            while (j >= gap && arr[j - gap].key > tmp.key) {
                arr[j] = arr[j - gap];
                j -= gap;
            }
            arr[j] = tmp;
        }
    }
}

static void record_one_draw(VgxmDeferredContext *dctx,
                            DctxFragCache *fcache,
                            const VstageDrawItem *it,
                            const VstageMat44 *vp,
                            const VstageMat44 *proj,
                            const VstageMat44 *shadow_vp,
                            const VstageShadowConfig *shd_cfg,
                            const VstageLight *light,
                            const VstageFog *fog,
                            VstageVec3 cam_world,
                            float alpha,
                            float time_sec,
                            VstageWorkerJob *job) {
    const VstageMaterial *mat = it->mat;
    const VstageVertexLayout layout = (VstageVertexLayout)it->layout;
    const VstagePrimitive prim = (VstagePrimitive)it->prim;

    uint32_t vi = select_vsh_index(layout, mat->shader);
    uint32_t fi = select_fsh_index(layout, mat->shader);
    uint32_t bi = (uint32_t)mat->blend;
    VgxmPipeline *pipe = g_vita.pipes[vi][fi][bi];
    if (!pipe) return;

    bool dtest = false, dwrite = false;
    VgxmDepthFunc dfunc = VGXM_DEPTH_LESS;
    map_depth(mat->depth, &dtest, &dwrite, &dfunc);

    const VgxmTexture *tex =
        (mat->shader != VSTAGE_SHADER_UNLIT_COLOR && mat->tex0)
        ? mat->tex0->vgxm_tex
        : g_vita.white_tex;

    /* Single matrix multiply: proj*model for eye-space, or pre-multiplied vp*model for world-space */
    const VstageMat44 *vp_or_proj = (it->pose_flags & VSTAGE_POSE_FLAG_EYE_SPACE) ? proj : vp;
    VstageMat44 mvp = vstage_mat44_mul_mat34(vp_or_proj, &it->model);

    if (fcache->pipe != pipe) {
        vgxm_dctx_bind_pipeline(dctx, pipe);
        fcache->pipe  = pipe;
        fcache->valid = false; /* New fragment program requires fresh default uniform buffer */
    }
    vgxm_dctx_set_depth_state(dctx, dtest, dwrite, dfunc);
    vgxm_dctx_set_cull(dctx, map_cull(mat->cull));
    vgxm_dctx_bind_vertex_stream(dctx, 0u, it->gpu_vb);
    if (fi != FSH_COLOR) {
        vgxm_dctx_bind_texture(dctx, 0u, tex);
    }
    if (fi == FSH_SURFACE) {
        const VgxmTexture *stex = (job->want_shadows && g_vita.shadow_target)
                                ? vgxm_target_depth_texture(g_vita.shadow_target)
                                : g_vita.white_tex;
        vgxm_dctx_bind_texture(dctx, 1u, stex ? stex : g_vita.white_tex);
    }

    bool fog_on = fog->enabled && !(mat->flags & VSTAGE_MAT_FLAG_NO_FOG) && (fog->end > fog->start);
    float fog_start = fog_on ? fog->start : 0.0f;
    float fog_inv   = fog_on ? (1.0f / (fog->end - fog->start)) : 0.0f;

    void *vub = vgxm_dctx_reserve_vertex_uniforms(dctx);
    if (vub) {
        vgxm_uniform_write_fast(vub, g_vita.v_mvp[vi], &mvp.m[0][0], 16u);

        if (vi == VSH_MOVING) {
            float interp[4] = { (1.0f - alpha) / VSTAGE_MOVEMENT_SCALE, 0.0f, 0.0f, 0.0f };
            vgxm_uniform_write_fast(vub, g_vita.v_interp, interp, 4u);
        } else if (vi >= VSH_LIT && vi <= VSH_WATER) {
            const VstageMat34 *model = &it->model;
            if (g_vita.v_light_dir[vi].param) {
                float lx = model->m[0][0]*light->dir[0] + model->m[1][0]*light->dir[1] + model->m[2][0]*light->dir[2];
                float ly = model->m[0][1]*light->dir[0] + model->m[1][1]*light->dir[1] + model->m[2][1]*light->dir[2];
                float lz = model->m[0][2]*light->dir[0] + model->m[1][2]*light->dir[1] + model->m[2][2]*light->dir[2];
                float ll = sqrtf(lx*lx + ly*ly + lz*lz);
                if (ll > 1e-6f) {
                    float inv_l = 1.0f / ll;
                    lx *= inv_l; ly *= inv_l; lz *= inv_l;
                }
                float ld[4] = { lx, ly, lz, 0.0f };
                vgxm_uniform_write_fast(vub, g_vita.v_light_dir[vi], ld, 4u);
            }
            if (g_vita.v_eye_obj[vi].param) {
                VstageVec3 eye_obj = vstage_world_to_object_pos(model, cam_world);
                float eo[4] = { eye_obj.x, eye_obj.y, eye_obj.z, 1.0f };
                vgxm_uniform_write_fast(vub, g_vita.v_eye_obj[vi], eo, 4u);
            }
            if (g_vita.v_shd_mvp[vi].param) {
                if (it->has_smvp) {
                    vgxm_uniform_write_fast(vub, g_vita.v_shd_mvp[vi], &it->smvp.m[0][0], 12u);
                } else if (job->want_shadows && (mat->flags & VSTAGE_MAT_FLAG_RECEIVE_SHADOW)) {
                    VstageMat44 smvp = vstage_mat44_mul_mat34(shadow_vp, model);
                    vgxm_uniform_write_fast(vub, g_vita.v_shd_mvp[vi], &smvp.m[0][0], 12u);
                } else {
                    static const float kZeroMat[12] = {0};
                    vgxm_uniform_write_fast(vub, g_vita.v_shd_mvp[vi], kZeroMat, 12u);
                }
            }
            if (g_vita.v_light_col[vi].param) {
                float lc[4] = { light->color[0], light->color[1], light->color[2], 1.0f };
                vgxm_uniform_write_fast(vub, g_vita.v_light_col[vi], lc, 4u);
            }
            if (g_vita.v_light_amb[vi].param) {
                float la[4] = { light->ambient[0], light->ambient[1], light->ambient[2], 1.0f };
                vgxm_uniform_write_fast(vub, g_vita.v_light_amb[vi], la, 4u);
            }
            if (g_vita.v_mat_cfg[vi].param) {
                float mc[4] = { 0.0f, 0.0f, fog_start, fog_inv };
                if (vi == VSH_TOON)       { mc[0] = mat->toon_steps;   mc[1] = mat->rim_strength; }
                else if (vi == VSH_METAL) { mc[0] = mat->spec_power;   mc[1] = mat->spec_strength; }
                else if (vi == VSH_GHOST) { mc[0] = mat->rim_strength; mc[1] = 0.0f; }
                else if (vi == VSH_WATER) { mc[0] = mat->rim_strength; mc[1] = 0.0f; }
                vgxm_uniform_write_fast(vub, g_vita.v_mat_cfg[vi], mc, 4u);
            }
            if (vi == VSH_WATER && g_vita.v_water_cfg.param) {
                float wc[4] = {
                    time_sec * mat->scroll_u,
                    time_sec * mat->scroll_v,
                    -time_sec * mat->scroll_u * 0.7f,
                    time_sec * mat->scroll_v * 1.25f
                };
                vgxm_uniform_write_fast(vub, g_vita.v_water_cfg, wc, 4u);
            }
        }
    }

    /* Fragment uniform deduplication: reuse bound fragment uniform block when unchanged */
    float ex0 = 0.0f, ex1 = 0.0f;
    if (fi == FSH_SURFACE) {
        bool recv = job->want_shadows && ((mat->flags & VSTAGE_MAT_FLAG_RECEIVE_SHADOW) != 0u);
        ex0 = recv ? shd_cfg->strength : 0.0f;
        ex1 = shd_cfg->bias;
    } else if (fi == FSH_CUTOUT) {
        ex0 = (float)mat->alpha_ref / 255.0f;
    }

    bool fub_same = fcache->valid && fcache->fi == fi &&
                    fcache->tint[0] == mat->tint[0] && fcache->tint[1] == mat->tint[1] &&
                    fcache->tint[2] == mat->tint[2] && fcache->tint[3] == mat->tint[3] &&
                    fcache->extra0 == ex0 && fcache->extra1 == ex1 &&
                    (!g_vita.f_fog_col[fi].param ||
                     (fcache->fog_col[0] == fog->color[0] &&
                      fcache->fog_col[1] == fog->color[1] &&
                      fcache->fog_col[2] == fog->color[2]));

    if (!fub_same) {
        void *fub = vgxm_dctx_reserve_fragment_uniforms(dctx);
        if (fub) {
            vgxm_uniform_write_fast(fub, g_vita.f_tint[fi], mat->tint, 4u);
            if (g_vita.f_fog_col[fi].param) {
                float fc[4] = { fog->color[0], fog->color[1], fog->color[2], 1.0f };
                vgxm_uniform_write_fast(fub, g_vita.f_fog_col[fi], fc, 4u);
            }
            if (fi == FSH_SURFACE) {
                float sc[4] = { ex0, ex1, 0.0f, 0.0f };
                vgxm_uniform_write_fast(fub, g_vita.f_shd_cfg, sc, 4u);
            } else if (fi == FSH_CUTOUT) {
                float ac[4] = { ex0, 0.0f, 0.0f, 0.0f };
                vgxm_uniform_write_fast(fub, g_vita.f_alpha, ac, 4u);
            }
            fcache->fi         = fi;
            fcache->tint[0]    = mat->tint[0];
            fcache->tint[1]    = mat->tint[1];
            fcache->tint[2]    = mat->tint[2];
            fcache->tint[3]    = mat->tint[3];
            fcache->fog_col[0] = fog->color[0];
            fcache->fog_col[1] = fog->color[1];
            fcache->fog_col[2] = fog->color[2];
            fcache->extra0     = ex0;
            fcache->extra1     = ex1;
            fcache->valid      = true;
        }
    }

    VgxmPrimitive gprim = (prim == VSTAGE_PRIM_TRIANGLE_STRIP)
                        ? VGXM_PRIM_TRIANGLE_STRIP
                        : VGXM_PRIM_TRIANGLES;
    vgxm_dctx_draw_indexed(dctx, gprim, VGXM_INDEX_U16, it->gpu_ib, it->idx_count);
    job->draws_submitted++;
    job->triangles += (prim == VSTAGE_PRIM_TRIANGLE_STRIP)
                    ? ((it->idx_count >= 3u) ? (it->idx_count - 2u) : 0u)
                    : (it->idx_count / 3u);
}

static void flush_draw_bucket(VgxmDeferredContext *dctx,
                              DctxFragCache *fcache,
                              uint32_t *io_count,
                              const VstageMat44 *vp,
                              const VstageMat44 *proj,
                              const VstageMat44 *shadow_vp,
                              const VstageShadowConfig *shd_cfg,
                              const VstageLight *light,
                              const VstageFog *fog,
                              VstageVec3 cam_world,
                              float alpha,
                              float time_sec,
                              VstageWorkerJob *job) {
    uint32_t n = *io_count;
    if (n == 0u) return;
    if (n > 1u) {
        sort_draw_keys(g_vita.sort_keys, n);
    }
    for (uint32_t i = 0u; i < n; ++i) {
        record_one_draw(dctx, fcache, &g_vita.sort_items[g_vita.sort_keys[i].idx],
                        vp, proj, shadow_vp, shd_cfg, light, fog, cam_world,
                        alpha, time_sec, job);
    }
    *io_count = 0u;
}

static void record_shadow_draw(VgxmDeferredContext *sdctx,
                               const VgxmPipeline **io_sbound,
                               VstageVertexLayout layout,
                               VstagePrimitive prim,
                               const void *gpu_vb,
                               const uint16_t *gpu_ib,
                               uint32_t idx_count,
                               const VstageMat44 *smvp,
                               float alpha,
                               VstageWorkerJob *job) {
    VgxmPipeline *sp = g_vita.shadow_pipe[(uint32_t)layout];
    if (!sp) return;
    if (*io_sbound != sp) {
        vgxm_dctx_bind_pipeline(sdctx, sp);
        *io_sbound = sp;
    }
    vgxm_dctx_bind_vertex_stream(sdctx, 0u, gpu_vb);
    void *vub = vgxm_dctx_reserve_vertex_uniforms(sdctx);
    if (vub) {
        uint32_t svi = (layout == VSTAGE_VTX_MOVING) ? VSH_SHADOW_MOVING : VSH_SHADOW;
        vgxm_uniform_write_fast(vub, g_vita.v_mvp[svi], &smvp->m[0][0], 12u);
        if (layout == VSTAGE_VTX_MOVING) {
            float interp[4] = { (1.0f - alpha) / VSTAGE_MOVEMENT_SCALE, 0.0f, 0.0f, 0.0f };
            vgxm_uniform_write_fast(vub, g_vita.v_shd_interp, interp, 4u);
        }
    }
    VgxmPrimitive gprim = (prim == VSTAGE_PRIM_TRIANGLE_STRIP)
                        ? VGXM_PRIM_TRIANGLE_STRIP
                        : VGXM_PRIM_TRIANGLES;
    vgxm_dctx_draw_indexed(sdctx, gprim, VGXM_INDEX_U16, gpu_ib, idx_count);
    job->shadow_draws++;
}

static void vita_worker_build_cmdlists(void *user_data, uint32_t worker_index) {
    (void)worker_index;
    VstageWorkerJob *job = (VstageWorkerJob *)user_data;
    const VstageStepSlot *slot = job->slot;
    VgxmDeferredContext *dctx  = g_vita.main_dctx;
    VgxmDeferredContext *sdctx = g_vita.shadow_dctx;

    uint64_t t0 = sceKernelGetProcessTimeWide();

    if (vgxm_deferred_begin(dctx) != VGXM_OK) {
        job->result = VSTAGE_ERR_BACKEND;
        return;
    }
    vgxm_dctx_set_viewport(dctx, 0.0f, 0.0f, (float)g_vita.width, (float)g_vita.height, 0.0f, 1.0f);
    vgxm_dctx_set_scissor(dctx, 0u, 0u, g_vita.width, g_vita.height);

    bool shadow_open = false;
    float shadow_frustum[6][4];
    if (job->want_shadows) {
        if (vgxm_deferred_begin(sdctx) == VGXM_OK) {
            vgxm_dctx_set_viewport(sdctx, 0.0f, 0.0f, 512.0f, 512.0f, 0.0f, 1.0f);
            vgxm_dctx_set_scissor(sdctx, 0u, 0u, 512u, 512u);
            vstage_frustum_from_mat44(&job->shadow_vp, shadow_frustum);
            shadow_open = true;
        }
    }

    VstageMat44 proj = vstage_mat44_identity();
    VstageMat34 view = vstage_mat34_identity();
    VstageMat44 vp   = vstage_mat44_identity();
    VstageVec3  cam_world = { 0.0f, 0.0f, 0.0f };
    float frustum[6][4];
    vstage_frustum_from_mat44(&vp, frustum);

    VstageLight light = {
        { 0.40825f, 0.81650f, 0.40825f },
        { 0.85f, 0.85f, 0.85f },
        { 0.25f, 0.25f, 0.25f }
    };
    VstageFog fog;
    vstage_fog_defaults(&fog);
    float time_sec = 0.0f;

    DctxFragCache fcache;
    memset(&fcache, 0, sizeof(fcache));
    const VgxmPipeline *bound_spipe = NULL;
    uint32_t pending = 0u;

    for (uint32_t i = 0; i < slot->entry_count; ++i) {
        const VstageEntry *e = &slot->entries[i];
        switch (e->type) {
            case VSTAGE_ENT_VIEWPORT:
                flush_draw_bucket(dctx, &fcache, &pending, &vp, &proj,
                                  &job->shadow_vp, &job->shadow_cfg, &light, &fog,
                                  cam_world, job->alpha, time_sec, job);
                vgxm_dctx_set_viewport(dctx, (float)e->u.rect.x, (float)e->u.rect.y,
                                       (float)e->u.rect.w, (float)e->u.rect.h, 0.0f, 1.0f);
                break;
            case VSTAGE_ENT_SCISSOR:
                flush_draw_bucket(dctx, &fcache, &pending, &vp, &proj,
                                  &job->shadow_vp, &job->shadow_cfg, &light, &fog,
                                  cam_world, job->alpha, time_sec, job);
                vgxm_dctx_set_scissor(dctx,
                    (uint32_t)(e->u.rect.x < 0 ? 0 : e->u.rect.x),
                    (uint32_t)(e->u.rect.y < 0 ? 0 : e->u.rect.y),
                    (uint32_t)(e->u.rect.w < 0 ? 0 : e->u.rect.w),
                    (uint32_t)(e->u.rect.h < 0 ? 0 : e->u.rect.h));
                break;
            case VSTAGE_ENT_CLEAR:
            case VSTAGE_ENT_SHADOW:
            case VSTAGE_ENT_POST:
                break;
            case VSTAGE_ENT_TIME:
                time_sec = e->u.time.seconds;
                break;
            case VSTAGE_ENT_CAMERA:
                flush_draw_bucket(dctx, &fcache, &pending, &vp, &proj,
                                  &job->shadow_vp, &job->shadow_cfg, &light, &fog,
                                  cam_world, job->alpha, time_sec, job);
                proj = e->u.camera.proj;
                view = e->u.camera.has_before
                     ? vstage_mat34_lerp_safe(&e->u.camera.view_before, &e->u.camera.view_now, job->alpha)
                     : e->u.camera.view_now;
                cam_world = vstage_camera_world_pos(&view);
                vp = vstage_mat44_mul_mat34(&proj, &view);
                vstage_frustum_from_mat44(&vp, frustum);
                break;
            case VSTAGE_ENT_LIGHT:
                flush_draw_bucket(dctx, &fcache, &pending, &vp, &proj,
                                  &job->shadow_vp, &job->shadow_cfg, &light, &fog,
                                  cam_world, job->alpha, time_sec, job);
                light = e->u.light.light;
                break;
            case VSTAGE_ENT_FOG:
                flush_draw_bucket(dctx, &fcache, &pending, &vp, &proj,
                                  &job->shadow_vp, &job->shadow_cfg, &light, &fog,
                                  cam_world, job->alpha, time_sec, job);
                fog = e->u.fog.fog;
                break;
            case VSTAGE_ENT_DRAW: {
                const bool eye_space = (e->u.draw.pose_flags & VSTAGE_POSE_FLAG_EYE_SPACE) != 0u;
                const bool casts_shd = shadow_open && ((e->u.draw.mat.flags & VSTAGE_MAT_FLAG_CAST_SHADOW) != 0u);
                const bool use_bounds = e->u.draw.has_bounds && !eye_space;

                /* Lazily upload transient VBO/IBO only after at least one pose survives culling */
                void *gpu_vb = NULL;
                const uint16_t *gpu_ib = NULL;
                uint32_t idx_count = e->u.draw.indices ? e->u.draw.index_count : e->u.draw.vertex_count;

                for (uint16_t p = 0; p < e->u.draw.pose_count; ++p) {
                    const VstageMat34 *mb = e->u.draw.pose_before ? &e->u.draw.pose_before[p] : NULL;
                    VstageMat34 model = vstage_mat34_lerp_safe(mb, &e->u.draw.pose_now[p], job->alpha);

                    bool vis_main = true;
                    bool vis_shd  = casts_shd;
                    if (use_bounds) {
                        float wx, wy, wz;
                        vstage_mat34_transform_point(&model,
                            e->u.draw.bounds.cx, e->u.draw.bounds.cy, e->u.draw.bounds.cz,
                            &wx, &wy, &wz);
                        float wr = e->u.draw.bounds.radius * vstage_mat34_max_scale(&model);
                        vis_main = vstage_frustum_test_sphere((const float (*)[4])frustum, wx, wy, wz, wr);
                        if (vis_shd) {
                            vis_shd = vstage_frustum_test_sphere((const float (*)[4])shadow_frustum, wx, wy, wz, wr);
                        }
                    }

                    if (!vis_main) job->draws_culled++;
                    if (!vis_main && !vis_shd) continue;

                    if (!gpu_vb) {
                        size_t stride = vstage_vertex_stride(e->u.draw.layout);
                        size_t vbytes = stride * (size_t)e->u.draw.vertex_count;
                        gpu_vb = vgxm_dctx_alloc_transient(dctx, vbytes, 16u);
                        if (!gpu_vb) break;
                        memcpy(gpu_vb, e->u.draw.vertices, vbytes);

                        if (e->u.draw.indices) {
                            uint16_t *ib_tmp = (uint16_t *)vgxm_dctx_alloc_transient(dctx, sizeof(uint16_t) * (size_t)idx_count, 4u);
                            if (!ib_tmp) break;
                            memcpy(ib_tmp, e->u.draw.indices, sizeof(uint16_t) * (size_t)idx_count);
                            gpu_ib = ib_tmp;
                        } else if (g_vita.seq_ibo && idx_count <= VSTAGE_SEQ_IBO_VERTS) {
                            gpu_ib = (const uint16_t *)vgxm_buffer_ptr(g_vita.seq_ibo);
                        } else {
                            uint16_t *ib_tmp = (uint16_t *)vgxm_dctx_alloc_transient(dctx, sizeof(uint16_t) * (size_t)idx_count, 4u);
                            if (!ib_tmp) break;
                            for (uint32_t k = 0; k < idx_count; ++k) ib_tmp[k] = (uint16_t)k;
                            gpu_ib = ib_tmp;
                        }
                    }

                    VstageMat44 smvp;
                    bool has_smvp = false;
                    if (vis_shd) {
                        smvp = vstage_mat44_mul_mat34(&job->shadow_vp, &model);
                        has_smvp = true;
                        record_shadow_draw(sdctx, &bound_spipe, e->u.draw.layout, e->u.draw.prim,
                                           gpu_vb, gpu_ib, idx_count, &smvp, job->alpha, job);
                    }

                    if (vis_main) {
                        if (pending >= VSTAGE_MAX_SORT_ITEMS) {
                            flush_draw_bucket(dctx, &fcache, &pending, &vp, &proj,
                                              &job->shadow_vp, &job->shadow_cfg, &light, &fog,
                                              cam_world, job->alpha, time_sec, job);
                        }
                        VstageDrawItem *it = &g_vita.sort_items[pending];
                        it->mat        = &e->u.draw.mat;
                        it->gpu_vb     = gpu_vb;
                        it->gpu_ib     = gpu_ib;
                        it->idx_count  = idx_count;
                        it->model      = model;
                        if (has_smvp) it->smvp = smvp;
                        it->layout     = (uint8_t)e->u.draw.layout;
                        it->prim       = (uint8_t)e->u.draw.prim;
                        it->pose_flags = e->u.draw.pose_flags;
                        it->has_smvp   = has_smvp ? 1u : 0u;

                        g_vita.sort_keys[pending].key = make_draw_sort_key(
                            &e->u.draw.mat, e->u.draw.layout, gpu_vb, pending);
                        g_vita.sort_keys[pending].idx = pending;
                        pending++;
                    }
                }
                break;
            }
            case VSTAGE_ENT_MESH: {
                const VstageMesh *m = e->u.mesh.mesh;
                if (!m || !m->gpu_vbo || !m->gpu_ibo) break;
                const void *gpu_vb = vgxm_buffer_ptr((const VgxmBuffer *)m->gpu_vbo);
                const uint16_t *gpu_ib_base = (const uint16_t *)vgxm_buffer_ptr((const VgxmBuffer *)m->gpu_ibo);
                const bool eye_space = (e->u.mesh.pose_flags & VSTAGE_POSE_FLAG_EYE_SPACE) != 0u;

                for (uint16_t p = 0; p < e->u.mesh.pose_count; ++p) {
                    const VstageMat34 *mb = e->u.mesh.pose_before ? &e->u.mesh.pose_before[p] : NULL;
                    VstageMat34 model = vstage_mat34_lerp_safe(mb, &e->u.mesh.pose_now[p], job->alpha);
                    float max_sc = eye_space ? 1.0f : vstage_mat34_max_scale(&model);

                    /* Pose-level shadow VP computed at most once across all submeshes */
                    VstageMat44 pose_smvp;
                    bool has_pose_smvp = false;

                    for (uint32_t s = 0; s < m->submesh_count; ++s) {
                        const VstageMeshSubmesh *sm = &m->submeshes[s];
                        uint32_t ms = sm->material_slot;
                        if (ms >= e->u.mesh.material_count) ms = e->u.mesh.material_count - 1u;
                        const VstageMaterial *mat = &e->u.mesh.materials[ms];
                        const uint16_t *gpu_ib = gpu_ib_base + sm->index_start;

                        bool vis_main = true;
                        bool vis_shd  = shadow_open && ((mat->flags & VSTAGE_MAT_FLAG_CAST_SHADOW) != 0u);
                        if (!eye_space) {
                            float wx, wy, wz;
                            vstage_mat34_transform_point(&model, sm->bounds_cx, sm->bounds_cy, sm->bounds_cz,
                                                         &wx, &wy, &wz);
                            float wr = sm->bounds_radius * max_sc;
                            vis_main = vstage_frustum_test_sphere((const float (*)[4])frustum, wx, wy, wz, wr);
                            if (vis_shd) {
                                vis_shd = vstage_frustum_test_sphere((const float (*)[4])shadow_frustum, wx, wy, wz, wr);
                            }
                        }

                        if (vis_shd) {
                            if (!has_pose_smvp) {
                                pose_smvp = vstage_mat44_mul_mat34(&job->shadow_vp, &model);
                                has_pose_smvp = true;
                            }
                            record_shadow_draw(sdctx, &bound_spipe, VSTAGE_VTX_LIT, VSTAGE_PRIM_TRIANGLES,
                                               gpu_vb, gpu_ib, sm->index_count, &pose_smvp, job->alpha, job);
                        }

                        if (!vis_main) {
                            job->draws_culled++;
                            continue;
                        }

                        if (pending >= VSTAGE_MAX_SORT_ITEMS) {
                            flush_draw_bucket(dctx, &fcache, &pending, &vp, &proj,
                                              &job->shadow_vp, &job->shadow_cfg, &light, &fog,
                                              cam_world, job->alpha, time_sec, job);
                        }
                        VstageDrawItem *it = &g_vita.sort_items[pending];
                        it->mat        = mat;
                        it->gpu_vb     = gpu_vb;
                        it->gpu_ib     = gpu_ib;
                        it->idx_count  = sm->index_count;
                        it->model      = model;
                        if (has_pose_smvp) it->smvp = pose_smvp;
                        it->layout     = (uint8_t)VSTAGE_VTX_LIT;
                        it->prim       = (uint8_t)VSTAGE_PRIM_TRIANGLES;
                        it->pose_flags = e->u.mesh.pose_flags;
                        it->has_smvp   = has_pose_smvp ? 1u : 0u;

                        g_vita.sort_keys[pending].key = make_draw_sort_key(
                            mat, VSTAGE_VTX_LIT, gpu_vb, pending);
                        g_vita.sort_keys[pending].idx = pending;
                        pending++;
                    }
                }
                break;
            }
        }
    }

    flush_draw_bucket(dctx, &fcache, &pending, &vp, &proj,
                      &job->shadow_vp, &job->shadow_cfg, &light, &fog,
                      cam_world, job->alpha, time_sec, job);

    if (vgxm_deferred_end(dctx, &job->main_cl) != VGXM_OK) {
        job->result = VSTAGE_ERR_BACKEND;
        return;
    }
    if (shadow_open) {
        (void)vgxm_deferred_end(sdctx, &job->shadow_cl);
    }

    uint64_t t1 = sceKernelGetProcessTimeWide();
    job->build_ms = (float)(t1 - t0) * 0.001f;
    job->result   = VSTAGE_OK;
}

static bool post_is_active(const VstagePostParams *pp) {
    if (!pp) return false;
    return pp->bloom_enabled || pp->ao_enabled || pp->dof_enabled ||
           pp->mist_enabled || pp->tonemap || fabsf(pp->exposure - 1.0f) > 0.005f;
}

static void run_fs_blur(VgxmTarget *src, VgxmTarget *tmp, VgxmTarget *dst) {
    uint32_t w = 0u, h = 0u;
    vgxm_target_size(dst, &w, &h);
    VgxmClear no_clear;
    memset(&no_clear, 0, sizeof(no_clear));

    /* Horizontal */
    if (vgxm_begin_pass(tmp, &no_clear) == VGXM_OK) {
        vgxm_set_viewport(0.0f, 0.0f, (float)w, (float)h, 0.0f, 1.0f);
        vgxm_set_scissor(0u, 0u, w, h);
        vgxm_bind_pipeline(g_vita.pipe_blur);
        vgxm_bind_vertex_stream(0u, vgxm_buffer_ptr(g_vita.fs_quad_vb));
        vgxm_bind_texture(0u, vgxm_target_texture(src));
        void *fub = vgxm_reserve_fragment_uniforms();
        if (fub) {
            float st[4] = { 1.0f / (float)w, 0.0f, 0.0f, 0.0f };
            vgxm_uniform_write_fast(fub, g_vita.f_blur_step, st, 4u);
        }
        vgxm_draw(VGXM_PRIM_TRIANGLE_STRIP, 0u, 4u);
        vgxm_end_pass();
    }
    /* Vertical */
    if (vgxm_begin_pass(dst, &no_clear) == VGXM_OK) {
        vgxm_set_viewport(0.0f, 0.0f, (float)w, (float)h, 0.0f, 1.0f);
        vgxm_set_scissor(0u, 0u, w, h);
        vgxm_bind_pipeline(g_vita.pipe_blur);
        vgxm_bind_vertex_stream(0u, vgxm_buffer_ptr(g_vita.fs_quad_vb));
        vgxm_bind_texture(0u, vgxm_target_texture(tmp));
        void *fub = vgxm_reserve_fragment_uniforms();
        if (fub) {
            float st[4] = { 0.0f, 1.0f / (float)h, 0.0f, 0.0f };
            vgxm_uniform_write_fast(fub, g_vita.f_blur_step, st, 4u);
        }
        vgxm_draw(VGXM_PRIM_TRIANGLE_STRIP, 0u, 4u);
        vgxm_end_pass();
    }
}

static void execute_post_chain(const VstagePostParams *pp) {
    uint32_t qw = 0u, qh = 0u;
    quarter_dims(&qw, &qh);
    VgxmClear no_clear;
    memset(&no_clear, 0, sizeof(no_clear));

    const VgxmTexture *scene_tex = vgxm_target_texture(g_vita.scene_target);
    const VgxmTexture *depth_tex = g_vita.scene_has_depth_sampleable
                                 ? vgxm_target_depth_texture(g_vita.scene_target)
                                 : g_vita.white_tex;
    if (!depth_tex) depth_tex = g_vita.white_tex;

    const VgxmTexture *bloom_tex = g_vita.black_tex;
    if (pp->bloom_enabled && g_vita.bloom_a && g_vita.post_scratch) {
        if (vgxm_begin_pass(g_vita.bloom_a, &no_clear) == VGXM_OK) {
            vgxm_set_viewport(0.0f, 0.0f, (float)qw, (float)qh, 0.0f, 1.0f);
            vgxm_set_scissor(0u, 0u, qw, qh);
            vgxm_bind_pipeline(g_vita.pipe_bloom_ext);
            vgxm_bind_vertex_stream(0u, vgxm_buffer_ptr(g_vita.fs_quad_vb));
            vgxm_bind_texture(0u, scene_tex);
            void *fub = vgxm_reserve_fragment_uniforms();
            if (fub) {
                float bp[4] = { pp->bloom_threshold, pp->bloom_intensity, 0.0f, 0.0f };
                vgxm_uniform_write_fast(fub, g_vita.f_bloom_params, bp, 4u);
            }
            vgxm_draw(VGXM_PRIM_TRIANGLE_STRIP, 0u, 4u);
            vgxm_end_pass();
        }
        run_fs_blur(g_vita.bloom_a, g_vita.post_scratch, g_vita.bloom_a);
        bloom_tex = vgxm_target_texture(g_vita.bloom_a);
    }

    const VgxmTexture *dof_tex = scene_tex;
    if (pp->dof_enabled && g_vita.post_scratch && g_vita.dof_b) {
        run_fs_blur(g_vita.scene_target, g_vita.post_scratch, g_vita.dof_b);
        dof_tex = vgxm_target_texture(g_vita.dof_b);
    }

    const VgxmTexture *ao_tex = g_vita.white_tex;
    if (pp->ao_enabled && g_vita.ao_target && g_vita.scene_has_depth_sampleable) {
        if (vgxm_begin_pass(g_vita.ao_target, &no_clear) == VGXM_OK) {
            vgxm_set_viewport(0.0f, 0.0f, (float)qw, (float)qh, 0.0f, 1.0f);
            vgxm_set_scissor(0u, 0u, qw, qh);
            vgxm_bind_pipeline(g_vita.pipe_ao);
            vgxm_bind_vertex_stream(0u, vgxm_buffer_ptr(g_vita.fs_quad_vb));
            vgxm_bind_texture(0u, depth_tex);
            void *fub = vgxm_reserve_fragment_uniforms();
            if (fub) {
                float ac[4] = {
                    pp->ao_radius / (float)g_vita.width,
                    pp->ao_radius / (float)g_vita.height,
                    pp->ao_bias,
                    pp->ao_strength
                };
                vgxm_uniform_write_fast(fub, g_vita.f_ao_cfg, ac, 4u);
            }
            vgxm_draw(VGXM_PRIM_TRIANGLE_STRIP, 0u, 4u);
            vgxm_end_pass();
        }
        ao_tex = vgxm_target_texture(g_vita.ao_target);
    }

    /* Final fullscreen TBDR composite directly into the 960x544 swapchain */
    if (vgxm_begin_pass(NULL, &no_clear) == VGXM_OK) {
        vgxm_set_viewport(0.0f, 0.0f, (float)g_vita.width, (float)g_vita.height, 0.0f, 1.0f);
        vgxm_set_scissor(0u, 0u, g_vita.width, g_vita.height);
        vgxm_bind_pipeline(g_vita.pipe_composite);
        vgxm_bind_vertex_stream(0u, vgxm_buffer_ptr(g_vita.fs_quad_vb));
        vgxm_bind_texture(0u, scene_tex);
        vgxm_bind_texture(1u, bloom_tex);
        vgxm_bind_texture(2u, ao_tex);
        vgxm_bind_texture(3u, dof_tex);
        vgxm_bind_texture(4u, depth_tex);
        void *fub = vgxm_reserve_fragment_uniforms();
        if (fub) {
            float pa[4] = {
                (pp->exposure > 0.01f) ? pp->exposure : 1.0f,
                pp->tonemap ? 1.0f : 0.0f,
                pp->dof_focus_depth,
                (pp->dof_range > 1e-4f) ? (1.0f / pp->dof_range) : 0.0f
            };
            float pb[4] = {
                pp->dof_enabled ? pp->dof_strength : 0.0f,
                pp->mist_enabled ? pp->mist_density : 0.0f,
                pp->mist_height_bias,
                pp->ao_enabled ? 1.0f : 0.0f
            };
            float mc[4] = { pp->mist_color[0], pp->mist_color[1], pp->mist_color[2], 1.0f };
            vgxm_uniform_write_fast(fub, g_vita.f_comp_a,    pa, 4u);
            vgxm_uniform_write_fast(fub, g_vita.f_comp_b,    pb, 4u);
            vgxm_uniform_write_fast(fub, g_vita.f_comp_mist, mc, 4u);
        }
        vgxm_draw(VGXM_PRIM_TRIANGLE_STRIP, 0u, 4u);
        vgxm_end_pass();
    }
}

VstageResult vstage_backend_submit_step(const VstageStepSlot *slot,
                                        float alpha,
                                        VstageStats *io_stats) {
    if (!g_vita.initialized) return VSTAGE_ERR_NOT_INIT;

    VgxmClear clear;
    memset(&clear, 0, sizeof(clear));
    clear.clear_color = true; clear.a = 1.0f;
    clear.clear_depth = true; clear.depth = 1.0f;
    clear.clear_stencil = true; clear.stencil = 0u;

    VstageShadowConfig shd;
    vstage_shadow_defaults(&shd);
    VstagePostParams post;
    vstage_post_defaults(&post);
    bool has_caster = false;

    for (uint32_t i = 0; i < slot->entry_count; ++i) {
        const VstageEntry *e = &slot->entries[i];
        if (e->type == VSTAGE_ENT_CLEAR) {
            uint32_t c = e->u.clear.rgba8;
            clear.r = (float)((c >> 24) & 0xFFu) / 255.0f;
            clear.g = (float)((c >> 16) & 0xFFu) / 255.0f;
            clear.b = (float)((c >>  8) & 0xFFu) / 255.0f;
            clear.a = (float)((c >>  0) & 0xFFu) / 255.0f;
            clear.depth   = e->u.clear.depth;
            clear.stencil = e->u.clear.stencil;
        } else if (e->type == VSTAGE_ENT_SHADOW) {
            shd = e->u.shadow.shadow;
        } else if (e->type == VSTAGE_ENT_POST) {
            post = e->u.post.post;
        } else if (e->type == VSTAGE_ENT_DRAW) {
            (void)ensure_pipeline_main_thread(e->u.draw.layout, e->u.draw.mat.shader, e->u.draw.mat.blend);
            if (e->u.draw.mat.flags & VSTAGE_MAT_FLAG_CAST_SHADOW) {
                (void)ensure_shadow_pipeline(e->u.draw.layout);
                has_caster = true;
            }
        } else if (e->type == VSTAGE_ENT_MESH && e->u.mesh.mesh) {
            for (uint32_t m = 0; m < e->u.mesh.material_count; ++m) {
                (void)ensure_pipeline_main_thread(VSTAGE_VTX_LIT, e->u.mesh.materials[m].shader, e->u.mesh.materials[m].blend);
                if (e->u.mesh.materials[m].flags & VSTAGE_MAT_FLAG_CAST_SHADOW) {
                    (void)ensure_shadow_pipeline(VSTAGE_VTX_LIT);
                    has_caster = true;
                }
            }
        }
    }

    const bool want_shadows = shd.enabled && has_caster && ensure_shadow_target();
    const bool do_post      = post_is_active(&post) && ensure_post_targets(&post);

    VstageWorkerJob job;
    memset(&job, 0, sizeof(job));
    job.slot         = slot;
    job.alpha        = alpha;
    job.shadow_cfg   = shd;
    job.want_shadows = want_shadows;
    job.shadow_vp    = want_shadows ? vstage_shadow_calc_vp(&shd) : vstage_mat44_identity();
    job.result       = VSTAGE_ERR_BACKEND;

    /* Overlap Core-1 deferred command list building with Core-0 vgxm_begin_frame() */
    VcoreCounter cnt = {0};
    bool async_kicked = false;
    if (g_vita.enable_worker && vcore_jobs_worker_count() > 0u) {
        if (vcore_jobs_submit(VCORE_LANE_COMPUTE, vita_worker_build_cmdlists, &job, &cnt) == VCORE_OK) {
            async_kicked = true;
        }
    }

    VgxmResult fr = vgxm_begin_frame();

    if (async_kicked) {
        vcore_jobs_wait(&cnt);
    } else {
        vita_worker_build_cmdlists(&job, 0u);
    }

    if (fr != VGXM_OK) return VSTAGE_ERR_BACKEND;
    if (job.result != VSTAGE_OK) {
        (void)vgxm_end_frame();
        return job.result;
    }

    /* Pass 1 (Pre-Main): Depth-only Shadow Atlas (always clear when shadows active to avoid stale depth) */
    if (job.want_shadows && job.shadow_cl.valid) {
        VgxmClear sclear;
        memset(&sclear, 0, sizeof(sclear));
        sclear.clear_depth = true;
        sclear.depth       = 1.0f;
        if (vgxm_begin_pass(g_vita.shadow_target, &sclear) == VGXM_OK) {
            if (job.shadow_draws > 0u) {
                (void)vgxm_execute_command_list(&job.shadow_cl);
            }
            (void)vgxm_end_pass();
        }
    }

    /* Pass 2 (Main Scene): Direct to swapchain if no post-FX, else into scene_target */
    VgxmTarget *main_dst = do_post ? g_vita.scene_target : NULL;
    if (vgxm_begin_pass(main_dst, &clear) != VGXM_OK) {
        (void)vgxm_end_frame();
        return VSTAGE_ERR_BACKEND;
    }
    if (job.main_cl.valid) {
        (void)vgxm_execute_command_list(&job.main_cl);
    }
    (void)vgxm_end_pass();

    /* Pass 3 (Post-Main TBDR Chain): RGB565 bloom/DoF + AO -> single composite */
    if (do_post) {
        execute_post_chain(&post);
    }

    (void)vgxm_end_frame();

    if (io_stats) {
        io_stats->draws_submitted = job.draws_submitted;
        io_stats->draws_culled    = job.draws_culled;
        io_stats->shadow_draws    = job.shadow_draws;
        io_stats->triangles       = job.triangles;
        io_stats->worker_build_ms = job.build_ms;
    }
    return VSTAGE_OK;
}

VstageResult vstage_backend_save_png(const char *path) {
    (void)path;
    return VSTAGE_OK;
}

const uint8_t *vstage_backend_get_rgba8(uint32_t *out_w, uint32_t *out_h) {
    if (out_w) *out_w = g_vita.width;
    if (out_h) *out_h = g_vita.height;
    return NULL;
}
