/* SPDX-License-Identifier: MIT */
#include "vstage_internal.h"
#include "vstage_shader_bank_data.h"

#include <vitagxm/vitagxm.h>
#include <vitacore/vitacore.h>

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

#define VSTAGE_VSH_COUNT 4u
#define VSTAGE_FSH_COUNT 3u
#define VSTAGE_BLEND_COUNT 4u

typedef struct {
    VgxmShader *vsh[VSTAGE_VSH_COUNT]; /* 0:plain, 1:tex, 2:moving, 3:lit */
    VgxmShader *fsh[VSTAGE_FSH_COUNT]; /* 0:color, 1:tex, 2:cutout */

    VgxmUniform v_mvp[VSTAGE_VSH_COUNT];
    VgxmUniform v_interp;
    VgxmUniform v_light_dir;
    VgxmUniform v_light_col;
    VgxmUniform v_light_amb;

    VgxmUniform f_tint[VSTAGE_FSH_COUNT];
    VgxmUniform f_alpha;

    VgxmPipeline *pipes[VSTAGE_VSH_COUNT][VSTAGE_FSH_COUNT][VSTAGE_BLEND_COUNT];

    VgxmBank            *bank;
    VgxmTexture         *white_tex;
    VgxmDeferredContext *dctx;

    uint32_t width;
    uint32_t height;
    bool     enable_worker;
    bool     owns_vgxm;
    bool     owns_vcore;
    bool     initialized;
} VstageVita;

static VstageVita g_vita;

static uint32_t select_fsh_index(VstageVertexLayout layout, VstageShaderMode mode) {
    if (layout == VSTAGE_VTX_PLAIN) {
        return 0u; /* vstage_color_f (TEXCOORD0 = col) */
    }
    if (mode == VSTAGE_SHADER_ALPHATEST_TEX) {
        return 2u; /* vstage_tex_cutout_f */
    }
    return 1u; /* vstage_tex_f (TEXCOORD0 = uv, TEXCOORD1 = col; uses white_tex for UNLIT_COLOR) */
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
        case VSTAGE_DEPTH_LESS_WRITE:
            *test = true; *write = true; *func = VGXM_DEPTH_LESS; break;
        case VSTAGE_DEPTH_LESS_READ:
            *test = true; *write = false; *func = VGXM_DEPTH_LESS; break;
        case VSTAGE_DEPTH_LEQUAL_WRITE:
            *test = true; *write = true; *func = VGXM_DEPTH_LEQUAL; break;
        case VSTAGE_DEPTH_LEQUAL_READ:
            *test = true; *write = false; *func = VGXM_DEPTH_LEQUAL; break;
        case VSTAGE_DEPTH_NONE:
        default:
            *test = false; *write = false; *func = VGXM_DEPTH_ALWAYS; break;
    }
}

static VgxmPipeline *ensure_pipeline_main_thread(VstageVertexLayout layout,
                                                 VstageShaderMode mode,
                                                 VstageBlendMode blend) {
    uint32_t vi = (uint32_t)layout;
    uint32_t fi = select_fsh_index(layout, mode);
    uint32_t bi = (uint32_t)blend;
    if (vi >= VSTAGE_VSH_COUNT || fi >= VSTAGE_FSH_COUNT || bi >= VSTAGE_BLEND_COUNT) {
        return NULL;
    }
    if (g_vita.pipes[vi][fi][bi]) {
        return g_vita.pipes[vi][fi][bi];
    }

    VgxmPipelineDesc pd;
    vgxm_pipeline_desc_defaults(&pd);
    pd.vertex_shader   = g_vita.vsh[vi];
    pd.fragment_shader = g_vita.fsh[fi];
    pd.blend           = map_blend(blend);
    pd.depth_test      = true;
    pd.depth_write     = true;
    pd.depth_func      = VGXM_DEPTH_LESS;
    pd.cull            = VGXM_CULL_NONE;
    pd.output_format   = SCE_GXM_OUTPUT_REGISTER_FORMAT_HALF4;

    pd.stream_count = 1u;
    pd.streams[0].index_source = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;

    switch (layout) {
        case VSTAGE_VTX_PLAIN:
            pd.streams[0].stride = (uint16_t)sizeof(VstagePlainVertex);
            pd.attrib_count = 2u;
            pd.attribs[0] = (VgxmVertexAttrib){ "a_pos", 0u, (uint16_t)offsetof(VstagePlainVertex, x), SCE_GXM_ATTRIBUTE_FORMAT_F32, 3u };
            pd.attribs[1] = (VgxmVertexAttrib){ "a_col", 0u, (uint16_t)offsetof(VstagePlainVertex, r), SCE_GXM_ATTRIBUTE_FORMAT_U8N, 4u };
            break;
        case VSTAGE_VTX_TEX:
            pd.streams[0].stride = (uint16_t)sizeof(VstageVertex);
            pd.attrib_count = 3u;
            pd.attribs[0] = (VgxmVertexAttrib){ "a_pos", 0u, (uint16_t)offsetof(VstageVertex, x), SCE_GXM_ATTRIBUTE_FORMAT_F32, 3u };
            pd.attribs[1] = (VgxmVertexAttrib){ "a_uv",  0u, (uint16_t)offsetof(VstageVertex, u), SCE_GXM_ATTRIBUTE_FORMAT_F32, 2u };
            pd.attribs[2] = (VgxmVertexAttrib){ "a_col", 0u, (uint16_t)offsetof(VstageVertex, r), SCE_GXM_ATTRIBUTE_FORMAT_U8N, 4u };
            break;
        case VSTAGE_VTX_MOVING:
            pd.streams[0].stride = (uint16_t)sizeof(VstageMovingVertex);
            pd.attrib_count = 4u;
            pd.attribs[0] = (VgxmVertexAttrib){ "a_pos",   0u, (uint16_t)offsetof(VstageMovingVertex, x),       SCE_GXM_ATTRIBUTE_FORMAT_F32, 3u };
            pd.attribs[1] = (VgxmVertexAttrib){ "a_delta", 0u, (uint16_t)offsetof(VstageMovingVertex, delta.x), SCE_GXM_ATTRIBUTE_FORMAT_S16, 4u };
            pd.attribs[2] = (VgxmVertexAttrib){ "a_uv",    0u, (uint16_t)offsetof(VstageMovingVertex, u),       SCE_GXM_ATTRIBUTE_FORMAT_F32, 2u };
            pd.attribs[3] = (VgxmVertexAttrib){ "a_col",   0u, (uint16_t)offsetof(VstageMovingVertex, r),       SCE_GXM_ATTRIBUTE_FORMAT_U8N, 4u };
            break;
        case VSTAGE_VTX_LIT:
            pd.streams[0].stride = (uint16_t)sizeof(VstageLitVertex);
            pd.attrib_count = 4u;
            pd.attribs[0] = (VgxmVertexAttrib){ "a_pos", 0u, (uint16_t)offsetof(VstageLitVertex, x),  SCE_GXM_ATTRIBUTE_FORMAT_F32, 3u };
            pd.attribs[1] = (VgxmVertexAttrib){ "a_nrm", 0u, (uint16_t)offsetof(VstageLitVertex, nx), SCE_GXM_ATTRIBUTE_FORMAT_F32, 3u };
            pd.attribs[2] = (VgxmVertexAttrib){ "a_uv",  0u, (uint16_t)offsetof(VstageLitVertex, u),  SCE_GXM_ATTRIBUTE_FORMAT_F32, 2u };
            pd.attribs[3] = (VgxmVertexAttrib){ "a_col", 0u, (uint16_t)offsetof(VstageLitVertex, r),  SCE_GXM_ATTRIBUTE_FORMAT_U8N, 4u };
            break;
        default:
            return NULL;
    }

    g_vita.pipes[vi][fi][bi] = vgxm_pipeline_create(&pd);
    return g_vita.pipes[vi][fi][bi];
}

VstageResult vstage_backend_init(const VstageConfig *cfg) {
    memset(&g_vita, 0, sizeof(g_vita));
    g_vita.width         = cfg->width;
    g_vita.height        = cfg->height;
    g_vita.enable_worker = cfg->enable_worker;

    if (cfg->init_vitacore) {
        VcoreConfig vc;
        vcore_config_defaults(&vc);
        vc.enable_jobs      = true;
        vc.enable_async_io  = false;
        vc.enable_power_cb  = true;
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

    static const char *kVshNames[VSTAGE_VSH_COUNT] = {
        "vstage_plain_v", "vstage_tex_v", "vstage_moving_v", "vstage_lit_v"
    };
    static const char *kFshNames[VSTAGE_FSH_COUNT] = {
        "vstage_color_f", "vstage_tex_f", "vstage_tex_cutout_f"
    };

    for (uint32_t i = 0; i < VSTAGE_VSH_COUNT; ++i) {
        g_vita.vsh[i] = vgxm_bank_get_shader(g_vita.bank, kVshNames[i], VGXM_STAGE_VERTEX);
        if (!g_vita.vsh[i]) { vstage_backend_shutdown(); return VSTAGE_ERR_BACKEND; }
        g_vita.v_mvp[i] = vgxm_shader_uniform(g_vita.vsh[i], "u_mvp");
    }
    g_vita.v_interp    = vgxm_shader_uniform(g_vita.vsh[VSTAGE_VTX_MOVING], "u_interp");
    g_vita.v_light_dir = vgxm_shader_uniform(g_vita.vsh[VSTAGE_VTX_LIT],    "u_light_dir");
    g_vita.v_light_col = vgxm_shader_uniform(g_vita.vsh[VSTAGE_VTX_LIT],    "u_light_col");
    g_vita.v_light_amb = vgxm_shader_uniform(g_vita.vsh[VSTAGE_VTX_LIT],    "u_light_amb");

    for (uint32_t i = 0; i < VSTAGE_FSH_COUNT; ++i) {
        g_vita.fsh[i] = vgxm_bank_get_shader(g_vita.bank, kFshNames[i], VGXM_STAGE_FRAGMENT);
        if (!g_vita.fsh[i]) { vstage_backend_shutdown(); return VSTAGE_ERR_BACKEND; }
        g_vita.f_tint[i] = vgxm_shader_uniform(g_vita.fsh[i], "u_tint");
    }
    g_vita.f_alpha = vgxm_shader_uniform(g_vita.fsh[2], "u_alpha");

    uint32_t white_px = 0xFFFFFFFFu;
    VgxmTextureDesc td;
    memset(&td, 0, sizeof(td));
    td.width        = 1u;
    td.height       = 1u;
    td.mip_levels   = 1u;
    td.format       = VGXM_TEX_RGBA8;
    td.domain       = VGXM_MEM_CDRAM;
    td.swizzled     = false;
    td.min_filter   = VGXM_FILTER_NEAREST;
    td.mag_filter   = VGXM_FILTER_NEAREST;
    td.wrap_u       = VGXM_WRAP_CLAMP;
    td.wrap_v       = VGXM_WRAP_CLAMP;
    td.initial_data = &white_px;
    g_vita.white_tex = vgxm_texture_create(&td);
    if (!g_vita.white_tex) {
        vstage_backend_shutdown();
        return VSTAGE_ERR_OOM;
    }

    VgxmDeferredDesc dd;
    vgxm_deferred_desc_defaults(&dd);
    dd.vdm_bytes       = 128u * 1024u;
    dd.vertex_bytes    = 512u * 1024u;
    dd.fragment_bytes  = 256u * 1024u;
    dd.transient_bytes = 2u * 1024u * 1024u;
    g_vita.dctx = vgxm_deferred_create(&dd);
    if (!g_vita.dctx) {
        vstage_backend_shutdown();
        return VSTAGE_ERR_OOM;
    }

    g_vita.initialized = true;
    return VSTAGE_OK;
}

void vstage_backend_shutdown(void) {
    if (g_vita.initialized) {
        vgxm_wait_idle();
    }
    if (g_vita.dctx) {
        vgxm_deferred_destroy(g_vita.dctx);
        g_vita.dctx = NULL;
    }
    for (uint32_t v = 0; v < VSTAGE_VSH_COUNT; ++v) {
        for (uint32_t f = 0; f < VSTAGE_FSH_COUNT; ++f) {
            for (uint32_t b = 0; b < VSTAGE_BLEND_COUNT; ++b) {
                if (g_vita.pipes[v][f][b]) {
                    vgxm_pipeline_destroy(g_vita.pipes[v][f][b]);
                    g_vita.pipes[v][f][b] = NULL;
                }
            }
        }
    }
    for (uint32_t i = 0; i < VSTAGE_VSH_COUNT; ++i) {
        if (g_vita.vsh[i]) { vgxm_shader_destroy(g_vita.vsh[i]); g_vita.vsh[i] = NULL; }
    }
    for (uint32_t i = 0; i < VSTAGE_FSH_COUNT; ++i) {
        if (g_vita.fsh[i]) { vgxm_shader_destroy(g_vita.fsh[i]); g_vita.fsh[i] = NULL; }
    }
    if (g_vita.bank) {
        vgxm_bank_destroy(g_vita.bank);
        g_vita.bank = NULL;
    }
    if (g_vita.white_tex) {
        vgxm_texture_destroy(g_vita.white_tex);
        g_vita.white_tex = NULL;
    }
    if (g_vita.owns_vgxm) {
        vgxm_shutdown();
        g_vita.owns_vgxm = false;
    }
    if (g_vita.owns_vcore) {
        vcore_shutdown();
        g_vita.owns_vcore = false;
    }
    g_vita.initialized = false;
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
    if (!t->vgxm_tex) {
        free(t);
        return NULL;
    }
    t->width  = width;
    t->height = height;
    return t;
}

void vstage_backend_tex_destroy(VstageTexture *tex) {
    if (!tex) return;
    if (tex->vgxm_tex) {
        vgxm_texture_destroy(tex->vgxm_tex);
    }
    free(tex);
}

typedef struct {
    const VstageStepSlot *slot;
    float                 alpha;
    VgxmCommandList       cmdlist;
    VstageResult          result;
    uint32_t              draws_submitted;
    uint32_t              draws_culled;
    uint32_t              triangles;
    float                 build_ms;
} VstageWorkerJob;

static void vita_worker_build_cmdlist(void *user_data, uint32_t worker_index) {
    (void)worker_index;
    VstageWorkerJob *job = (VstageWorkerJob *)user_data;
    const VstageStepSlot *slot = job->slot;
    VgxmDeferredContext *dctx = g_vita.dctx;

    uint64_t t0 = sceKernelGetProcessTimeWide();

    if (vgxm_deferred_begin(dctx) != VGXM_OK) {
        job->result = VSTAGE_ERR_BACKEND;
        return;
    }

    vgxm_dctx_set_viewport(dctx, 0.0f, 0.0f, (float)g_vita.width, (float)g_vita.height, 0.0f, 1.0f);
    vgxm_dctx_set_scissor(dctx, 0u, 0u, g_vita.width, g_vita.height);

    VstageMat44 proj = vstage_mat44_identity();
    VstageMat34 view = vstage_mat34_identity();
    VstageMat44 vp   = vstage_mat44_identity();
    float frustum[6][4];
    vstage_frustum_from_mat44(&vp, frustum);

    VstageLight light;
    light.dir[0] = 0.40825f; light.dir[1] = 0.81650f; light.dir[2] = 0.40825f;
    light.color[0] = 0.85f;  light.color[1] = 0.85f;  light.color[2] = 0.85f;
    light.ambient[0] = 0.25f; light.ambient[1] = 0.25f; light.ambient[2] = 0.25f;

    const VgxmPipeline *bound_pipe = NULL;

    for (uint32_t i = 0; i < slot->entry_count; ++i) {
        const VstageEntry *e = &slot->entries[i];
        switch (e->type) {
            case VSTAGE_ENT_VIEWPORT:
                vgxm_dctx_set_viewport(dctx,
                    (float)e->u.rect.x, (float)e->u.rect.y,
                    (float)e->u.rect.w, (float)e->u.rect.h,
                    0.0f, 1.0f);
                break;

            case VSTAGE_ENT_SCISSOR:
                vgxm_dctx_set_scissor(dctx,
                    (uint32_t)(e->u.rect.x < 0 ? 0 : e->u.rect.x),
                    (uint32_t)(e->u.rect.y < 0 ? 0 : e->u.rect.y),
                    (uint32_t)(e->u.rect.w < 0 ? 0 : e->u.rect.w),
                    (uint32_t)(e->u.rect.h < 0 ? 0 : e->u.rect.h));
                break;

            case VSTAGE_ENT_CLEAR:
                /* Handled cleanly by Core 0 via vgxm_begin_pass() tile clear */
                break;

            case VSTAGE_ENT_CAMERA:
                proj = e->u.camera.proj;
                view = e->u.camera.has_before
                     ? vstage_mat34_lerp_safe(&e->u.camera.view_before, &e->u.camera.view_now, job->alpha)
                     : e->u.camera.view_now;
                vp = vstage_mat44_mul_mat34(&proj, &view);
                vstage_frustum_from_mat44(&vp, frustum);
                break;

            case VSTAGE_ENT_LIGHT:
                light = e->u.light.light;
                break;

            case VSTAGE_ENT_DRAW: {
                uint32_t vi = (uint32_t)e->u.draw.layout;
                uint32_t fi = select_fsh_index(e->u.draw.layout, e->u.draw.mat.shader);
                uint32_t bi = (uint32_t)e->u.draw.mat.blend;
                VgxmPipeline *pipe = g_vita.pipes[vi][fi][bi];
                if (!pipe) break;

                size_t stride = vstage_vertex_stride(e->u.draw.layout);
                size_t vbytes = stride * (size_t)e->u.draw.vertex_count;
                void *gpu_vb = vgxm_dctx_alloc_transient(dctx, vbytes, 16u);
                if (!gpu_vb) break;
                memcpy(gpu_vb, e->u.draw.vertices, vbytes);

                uint32_t idx_count = e->u.draw.indices ? e->u.draw.index_count : e->u.draw.vertex_count;
                uint16_t *gpu_ib = (uint16_t *)vgxm_dctx_alloc_transient(
                    dctx, sizeof(uint16_t) * (size_t)idx_count, 4u);
                if (!gpu_ib) break;
                if (e->u.draw.indices) {
                    memcpy(gpu_ib, e->u.draw.indices, sizeof(uint16_t) * (size_t)idx_count);
                } else {
                    for (uint32_t k = 0; k < idx_count; ++k) {
                        gpu_ib[k] = (uint16_t)k;
                    }
                }

                bool dtest = false, dwrite = false;
                VgxmDepthFunc dfunc = VGXM_DEPTH_LESS;
                map_depth(e->u.draw.mat.depth, &dtest, &dwrite, &dfunc);

                const VgxmTexture *tex =
                    (e->u.draw.mat.shader != VSTAGE_SHADER_UNLIT_COLOR && e->u.draw.mat.tex0)
                    ? e->u.draw.mat.tex0->vgxm_tex
                    : g_vita.white_tex;

                VgxmPrimitive gprim = (e->u.draw.prim == VSTAGE_PRIM_TRIANGLE_STRIP)
                                    ? VGXM_PRIM_TRIANGLE_STRIP
                                    : VGXM_PRIM_TRIANGLES;

                for (uint16_t p = 0; p < e->u.draw.pose_count; ++p) {
                    const VstageMat34 *mb = e->u.draw.pose_before ? &e->u.draw.pose_before[p] : NULL;
                    VstageMat34 model = vstage_mat34_lerp_safe(mb, &e->u.draw.pose_now[p], job->alpha);

                    if (e->u.draw.has_bounds && !(e->u.draw.pose_flags & VSTAGE_POSE_FLAG_EYE_SPACE)) {
                        float wx, wy, wz;
                        vstage_mat34_transform_point(&model,
                            e->u.draw.bounds.cx, e->u.draw.bounds.cy, e->u.draw.bounds.cz,
                            &wx, &wy, &wz);
                        float wr = e->u.draw.bounds.radius * vstage_mat34_max_scale(&model);
                        if (!vstage_frustum_test_sphere((const float (*)[4])frustum, wx, wy, wz, wr)) {
                            job->draws_culled++;
                            continue;
                        }
                    }

                    VstageMat34 mv = (e->u.draw.pose_flags & VSTAGE_POSE_FLAG_EYE_SPACE)
                                   ? model
                                   : vstage_mat34_mul(&view, &model);
                    VstageMat44 mvp = vstage_mat44_mul_mat34(&proj, &mv);

                    if (bound_pipe != pipe) {
                        vgxm_dctx_bind_pipeline(dctx, pipe);
                        bound_pipe = pipe;
                    }
                    vgxm_dctx_set_depth_state(dctx, dtest, dwrite, dfunc);
                    vgxm_dctx_set_cull(dctx, map_cull(e->u.draw.mat.cull));
                    vgxm_dctx_bind_vertex_stream(dctx, 0u, gpu_vb);
                    if (fi != 0u) {
                        vgxm_dctx_bind_texture(dctx, 0u, tex);
                    }

                    void *vub = vgxm_dctx_reserve_vertex_uniforms(dctx);
                    if (vub) {
                        vgxm_uniform_write_fast(vub, g_vita.v_mvp[vi], &mvp.m[0][0], 16u);
                        if (vi == VSTAGE_VTX_MOVING) {
                            float interp[4] = { (1.0f - job->alpha) / VSTAGE_MOVEMENT_SCALE, 0.0f, 0.0f, 0.0f };
                            vgxm_uniform_write_fast(vub, g_vita.v_interp, interp, 4u);
                        } else if (vi == VSTAGE_VTX_LIT) {
                            /* Transform directional light into object space once per draw (M^T * L) */
                            float lx = model.m[0][0] * light.dir[0] + model.m[1][0] * light.dir[1] + model.m[2][0] * light.dir[2];
                            float ly = model.m[0][1] * light.dir[0] + model.m[1][1] * light.dir[1] + model.m[2][1] * light.dir[2];
                            float lz = model.m[0][2] * light.dir[0] + model.m[1][2] * light.dir[1] + model.m[2][2] * light.dir[2];
                            float ll = sqrtf(lx * lx + ly * ly + lz * lz);
                            if (ll > 1e-6f) { lx /= ll; ly /= ll; lz /= ll; }
                            float ld[4] = { lx, ly, lz, 0.0f };
                            float lc[4] = { light.color[0], light.color[1], light.color[2], 1.0f };
                            float la[4] = { light.ambient[0], light.ambient[1], light.ambient[2], 1.0f };
                            vgxm_uniform_write_fast(vub, g_vita.v_light_dir, ld, 4u);
                            vgxm_uniform_write_fast(vub, g_vita.v_light_col, lc, 4u);
                            vgxm_uniform_write_fast(vub, g_vita.v_light_amb, la, 4u);
                        }
                    }

                    void *fub = vgxm_dctx_reserve_fragment_uniforms(dctx);
                    if (fub) {
                        vgxm_uniform_write_fast(fub, g_vita.f_tint[fi], e->u.draw.mat.tint, 4u);
                        if (fi == 2u) {
                            float ac[4] = { (float)e->u.draw.mat.alpha_ref / 255.0f, 0.0f, 0.0f, 0.0f };
                            vgxm_uniform_write_fast(fub, g_vita.f_alpha, ac, 4u);
                        }
                    }

                    vgxm_dctx_draw_indexed(dctx, gprim, VGXM_INDEX_U16, gpu_ib, idx_count);
                    job->draws_submitted++;
                    if (e->u.draw.prim == VSTAGE_PRIM_TRIANGLE_STRIP) {
                        job->triangles += (idx_count >= 3u) ? (idx_count - 2u) : 0u;
                    } else {
                        job->triangles += idx_count / 3u;
                    }
                }
                break;
            }
        }
    }

    if (vgxm_deferred_end(dctx, &job->cmdlist) != VGXM_OK) {
        job->result = VSTAGE_ERR_BACKEND;
        return;
    }

    uint64_t t1 = sceKernelGetProcessTimeWide();
    job->build_ms = (float)(t1 - t0) * 0.001f;
    job->result   = VSTAGE_OK;
}

VstageResult vstage_backend_submit_step(const VstageStepSlot *slot,
                                        float alpha,
                                        VstageStats *io_stats) {
    if (!g_vita.initialized) return VSTAGE_ERR_NOT_INIT;

    /* Pre-warm any missing pipelines and extract pass clear on Core 0 (thread-safe patcher access) */
    VgxmClear clear;
    memset(&clear, 0, sizeof(clear));
    clear.clear_color   = true;
    clear.r = 0.0f; clear.g = 0.0f; clear.b = 0.0f; clear.a = 1.0f;
    clear.clear_depth   = true;
    clear.depth         = 1.0f;
    clear.clear_stencil = true;
    clear.stencil       = 0u;

    for (uint32_t i = 0; i < slot->entry_count; ++i) {
        const VstageEntry *e = &slot->entries[i];
        if (e->type == VSTAGE_ENT_CLEAR) {
            uint32_t c = e->u.clear.rgba8;
            clear.clear_color   = true;
            clear.r = (float)((c >> 24) & 0xFFu) / 255.0f;
            clear.g = (float)((c >> 16) & 0xFFu) / 255.0f;
            clear.b = (float)((c >>  8) & 0xFFu) / 255.0f;
            clear.a = (float)((c >>  0) & 0xFFu) / 255.0f;
            clear.clear_depth   = true;
            clear.depth         = e->u.clear.depth;
            clear.clear_stencil = true;
            clear.stencil       = e->u.clear.stencil;
        } else if (e->type == VSTAGE_ENT_DRAW) {
            (void)ensure_pipeline_main_thread(e->u.draw.layout,
                                              e->u.draw.mat.shader,
                                              e->u.draw.mat.blend);
        }
    }

    VstageWorkerJob job;
    memset(&job, 0, sizeof(job));
    job.slot   = slot;
    job.alpha  = alpha;
    job.result = VSTAGE_ERR_BACKEND;

    if (g_vita.enable_worker && vcore_jobs_worker_count() > 0u) {
        VcoreCounter cnt = {0};
        if (vcore_jobs_submit(VCORE_LANE_COMPUTE, vita_worker_build_cmdlist, &job, &cnt) == VCORE_OK) {
            vcore_jobs_wait(&cnt);
        } else {
            vita_worker_build_cmdlist(&job, 0u);
        }
    } else {
        vita_worker_build_cmdlist(&job, 0u);
    }

    if (job.result != VSTAGE_OK) return job.result;

    if (vgxm_begin_frame() != VGXM_OK) return VSTAGE_ERR_BACKEND;
    if (vgxm_begin_pass(NULL, &clear) != VGXM_OK) {
        (void)vgxm_end_frame();
        return VSTAGE_ERR_BACKEND;
    }
    if (job.cmdlist.valid) {
        (void)vgxm_execute_command_list(&job.cmdlist);
    }
    (void)vgxm_end_pass();
    (void)vgxm_end_frame();

    if (io_stats) {
        io_stats->draws_submitted = job.draws_submitted;
        io_stats->draws_culled    = job.draws_culled;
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
