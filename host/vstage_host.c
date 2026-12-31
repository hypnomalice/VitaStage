/* SPDX-License-Identifier: MIT */
/* Deterministic pure-C11 host software renderer for VitaStage step records. */
#include "vstage_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

extern VstageResult vstage_png_write_rgba8(const char *path, uint32_t width, uint32_t height,
                                           const uint8_t *rgba8);

struct VstageTexture {
    uint32_t     width;
    uint32_t     height;
    VstageFilter filter;
    VstageWrap   wrap;
    uint8_t     *rgba;
};

typedef struct {
    bool      initialized;
    uint32_t  width;
    uint32_t  height;
    uint8_t  *color_buf;
    float    *depth_buf;
} VstageHost;

static VstageHost g_host;

typedef struct {
    float cx, cy, cz, cw; /* Clip space */
    float u, v;
    float r, g, b, a;     /* [0, 1] */
} SoftVert;

static float clampf(float x, float lo, float hi) {
    return (x < lo) ? lo : ((x > hi) ? hi : x);
}

static uint8_t f_to_u8(float x) {
    float c = clampf(x, 0.0f, 1.0f) * 255.0f + 0.5f;
    return (uint8_t)c;
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec * 1e-6;
}

VstageResult vstage_backend_init(const VstageConfig *cfg) {
    memset(&g_host, 0, sizeof(g_host));
    g_host.width  = cfg->width;
    g_host.height = cfg->height;
    size_t npix = (size_t)g_host.width * (size_t)g_host.height;
    g_host.color_buf = (uint8_t *)calloc(npix, 4u);
    g_host.depth_buf = (float *)malloc(npix * sizeof(float));
    if (!g_host.color_buf || !g_host.depth_buf) {
        vstage_backend_shutdown();
        return VSTAGE_ERR_OOM;
    }
    for (size_t i = 0; i < npix; ++i) g_host.depth_buf[i] = 1.0f;
    g_host.initialized = true;
    return VSTAGE_OK;
}

void vstage_backend_shutdown(void) {
    free(g_host.color_buf);
    free(g_host.depth_buf);
    memset(&g_host, 0, sizeof(g_host));
}

VstageTexture *vstage_backend_tex_create_rgba8(uint32_t width, uint32_t height,
                                               const void *rgba8_pixels,
                                               VstageFilter filter, VstageWrap wrap) {
    VstageTexture *t = (VstageTexture *)calloc(1u, sizeof(VstageTexture));
    if (!t) return NULL;
    size_t bytes = (size_t)width * (size_t)height * 4u;
    t->rgba = (uint8_t *)malloc(bytes);
    if (!t->rgba) {
        free(t);
        return NULL;
    }
    memcpy(t->rgba, rgba8_pixels, bytes);
    t->width  = width;
    t->height = height;
    t->filter = filter;
    t->wrap   = wrap;
    return t;
}

void vstage_backend_tex_destroy(VstageTexture *tex) {
    if (!tex) return;
    free(tex->rgba);
    free(tex);
}

static int wrap_coord(int c, int size, VstageWrap wrap) {
    if (wrap == VSTAGE_WRAP_REPEAT) {
        int m = c % size;
        return (m < 0) ? (m + size) : m;
    }
    if (c < 0) return 0;
    if (c >= size) return size - 1;
    return c;
}

static void sample_tex(const VstageTexture *t, float u, float v, float out[4]) {
    if (!t || !t->rgba) {
        out[0] = out[1] = out[2] = out[3] = 1.0f;
        return;
    }
    int w = (int)t->width;
    int h = (int)t->height;
    if (t->filter == VSTAGE_FILTER_NEAREST) {
        int x = wrap_coord((int)floorf(u * (float)w), w, t->wrap);
        int y = wrap_coord((int)floorf(v * (float)h), h, t->wrap);
        const uint8_t *p = t->rgba + ((size_t)y * (size_t)w + (size_t)x) * 4u;
        out[0] = (float)p[0] / 255.0f;
        out[1] = (float)p[1] / 255.0f;
        out[2] = (float)p[2] / 255.0f;
        out[3] = (float)p[3] / 255.0f;
        return;
    }

    float fx = u * (float)w - 0.5f;
    float fy = v * (float)h - 0.5f;
    int x0 = (int)floorf(fx);
    int y0 = (int)floorf(fy);
    float tx = fx - (float)x0;
    float ty = fy - (float)y0;
    int ix0 = wrap_coord(x0,     w, t->wrap);
    int ix1 = wrap_coord(x0 + 1, w, t->wrap);
    int iy0 = wrap_coord(y0,     h, t->wrap);
    int iy1 = wrap_coord(y0 + 1, h, t->wrap);

    const uint8_t *p00 = t->rgba + ((size_t)iy0 * (size_t)w + (size_t)ix0) * 4u;
    const uint8_t *p10 = t->rgba + ((size_t)iy0 * (size_t)w + (size_t)ix1) * 4u;
    const uint8_t *p01 = t->rgba + ((size_t)iy1 * (size_t)w + (size_t)ix0) * 4u;
    const uint8_t *p11 = t->rgba + ((size_t)iy1 * (size_t)w + (size_t)ix1) * 4u;

    for (int c = 0; c < 4; ++c) {
        float top = (float)p00[c] * (1.0f - tx) + (float)p10[c] * tx;
        float bot = (float)p01[c] * (1.0f - tx) + (float)p11[c] * tx;
        out[c] = (top * (1.0f - ty) + bot * ty) / 255.0f;
    }
}

static SoftVert lerp_vert(const SoftVert *a, const SoftVert *b, float t) {
    SoftVert o;
    o.cx = a->cx + (b->cx - a->cx) * t;
    o.cy = a->cy + (b->cy - a->cy) * t;
    o.cz = a->cz + (b->cz - a->cz) * t;
    o.cw = a->cw + (b->cw - a->cw) * t;
    o.u  = a->u  + (b->u  - a->u)  * t;
    o.v  = a->v  + (b->v  - a->v)  * t;
    o.r  = a->r  + (b->r  - a->r)  * t;
    o.g  = a->g  + (b->g  - a->g)  * t;
    o.b  = a->b  + (b->b  - a->b)  * t;
    o.a  = a->a  + (b->a  - a->a)  * t;
    return o;
}

/* Clip triangle against near plane (cz >= 0 and cw >= 1e-4) -> 0, 1, or 2 triangles */
static int clip_near(const SoftVert in[3], SoftVert out_tris[6]) {
    SoftVert poly[6];
    int count = 0;
    for (int i = 0; i < 3; ++i) {
        const SoftVert *a = &in[i];
        const SoftVert *b = &in[(i + 1) % 3];
        float da = a->cz;
        float db = b->cz;
        bool ina = (da >= 0.0f && a->cw > 1e-4f);
        bool inb = (db >= 0.0f && b->cw > 1e-4f);
        if (ina) {
            poly[count++] = *a;
        }
        if (ina != inb) {
            float denom = da - db;
            float t = (fabsf(denom) > 1e-6f) ? (da / denom) : 0.0f;
            poly[count++] = lerp_vert(a, b, clampf(t, 0.0f, 1.0f));
        }
    }
    if (count < 3) return 0;
    int ntris = count - 2;
    for (int t = 0; t < ntris; ++t) {
        out_tris[t * 3 + 0] = poly[0];
        out_tris[t * 3 + 1] = poly[t + 1];
        out_tris[t * 3 + 2] = poly[t + 2];
    }
    return ntris;
}

static bool depth_pass(VstageDepthMode mode, float z, float cur) {
    switch (mode) {
        case VSTAGE_DEPTH_LESS_WRITE:
        case VSTAGE_DEPTH_LESS_READ:   return z < cur;
        case VSTAGE_DEPTH_LEQUAL_WRITE:
        case VSTAGE_DEPTH_LEQUAL_READ: return z <= cur;
        case VSTAGE_DEPTH_NONE:
        default:                       return true;
    }
}

static bool depth_writes(VstageDepthMode mode) {
    return (mode == VSTAGE_DEPTH_LESS_WRITE || mode == VSTAGE_DEPTH_LEQUAL_WRITE);
}

static void raster_tri(const SoftVert tri[3],
                       const VstageMaterial *mat,
                       int32_t vx, int32_t vy, int32_t vw, int32_t vh,
                       int32_t sx0, int32_t sy0, int32_t sx1, int32_t sy1) {
    float sx[3], sy[3], sz[3], invw[3];
    for (int i = 0; i < 3; ++i) {
        if (tri[i].cw <= 1e-5f) return;
        invw[i] = 1.0f / tri[i].cw;
        float nx = tri[i].cx * invw[i];
        float ny = tri[i].cy * invw[i];
        sz[i]    = tri[i].cz * invw[i];
        sx[i] = (float)vx + (nx * 0.5f + 0.5f) * (float)vw;
        sy[i] = (float)vy + (0.5f - ny * 0.5f) * (float)vh;
    }

    /* Top-left screen space (X right, Y down): CCW front face has negative area */
    float area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sy[1] - sy[0]) * (sx[2] - sx[0]);
    if (fabsf(area) < 1e-4f) return;
    if (mat->cull == VSTAGE_CULL_BACK  && area > 0.0f) return;
    if (mat->cull == VSTAGE_CULL_FRONT && area < 0.0f) return;

    float min_xf = fminf(sx[0], fminf(sx[1], sx[2]));
    float max_xf = fmaxf(sx[0], fmaxf(sx[1], sx[2]));
    float min_yf = fminf(sy[0], fminf(sy[1], sy[2]));
    float max_yf = fmaxf(sy[0], fmaxf(sy[1], sy[2]));

    int32_t min_x = (int32_t)floorf(min_xf);
    int32_t max_x = (int32_t)ceilf(max_xf);
    int32_t min_y = (int32_t)floorf(min_yf);
    int32_t max_y = (int32_t)ceilf(max_yf);

    if (min_x < sx0) min_x = sx0;
    if (min_y < sy0) min_y = sy0;
    if (max_x > sx1) max_x = sx1;
    if (max_y > sy1) max_y = sy1;
    if (min_x >= max_x || min_y >= max_y) return;

    float inv_area = 1.0f / area;
    bool use_tex = (mat->shader != VSTAGE_SHADER_UNLIT_COLOR && mat->tex0 != NULL);
    bool alpha_test = (mat->shader == VSTAGE_SHADER_ALPHATEST_TEX);
    float alpha_ref = (float)mat->alpha_ref / 255.0f;
    bool do_dwrite = depth_writes(mat->depth);

    for (int32_t py = min_y; py < max_y; ++py) {
        float fy = (float)py + 0.5f;
        for (int32_t px = min_x; px < max_x; ++px) {
            float fx = (float)px + 0.5f;

            float w0 = ((sx[1] - fx) * (sy[2] - fy) - (sy[1] - fy) * (sx[2] - fx)) * inv_area;
            float w1 = ((sx[2] - fx) * (sy[0] - fy) - (sy[2] - fy) * (sx[0] - fx)) * inv_area;
            float w2 = 1.0f - w0 - w1;
            if (w0 < -1e-5f || w1 < -1e-5f || w2 < -1e-5f) continue;

            float z = sz[0] * w0 + sz[1] * w1 + sz[2] * w2;
            if (z < 0.0f || z > 1.0f) continue;

            size_t pidx = (size_t)py * (size_t)g_host.width + (size_t)px;
            if (!depth_pass(mat->depth, z, g_host.depth_buf[pidx])) continue;

            float iw = invw[0] * w0 + invw[1] * w1 + invw[2] * w2;
            float w_corr = (iw > 1e-8f) ? (1.0f / iw) : 1.0f;

            float cr = (tri[0].r * invw[0] * w0 + tri[1].r * invw[1] * w1 + tri[2].r * invw[2] * w2) * w_corr;
            float cg = (tri[0].g * invw[0] * w0 + tri[1].g * invw[1] * w1 + tri[2].g * invw[2] * w2) * w_corr;
            float cb = (tri[0].b * invw[0] * w0 + tri[1].b * invw[1] * w1 + tri[2].b * invw[2] * w2) * w_corr;
            float ca = (tri[0].a * invw[0] * w0 + tri[1].a * invw[1] * w1 + tri[2].a * invw[2] * w2) * w_corr;

            if (use_tex) {
                float u = (tri[0].u * invw[0] * w0 + tri[1].u * invw[1] * w1 + tri[2].u * invw[2] * w2) * w_corr;
                float v = (tri[0].v * invw[0] * w0 + tri[1].v * invw[1] * w1 + tri[2].v * invw[2] * w2) * w_corr;
                float tc[4];
                sample_tex(mat->tex0, u, v, tc);
                cr *= tc[0]; cg *= tc[1]; cb *= tc[2]; ca *= tc[3];
            }

            cr *= mat->tint[0];
            cg *= mat->tint[1];
            cb *= mat->tint[2];
            ca *= mat->tint[3];

            if (alpha_test && ca < alpha_ref) continue;
            if (do_dwrite) g_host.depth_buf[pidx] = z;

            uint8_t *dst = g_host.color_buf + pidx * 4u;
            if (mat->blend == VSTAGE_BLEND_OPAQUE) {
                dst[0] = f_to_u8(cr);
                dst[1] = f_to_u8(cg);
                dst[2] = f_to_u8(cb);
                dst[3] = f_to_u8(ca);
            } else {
                float dr = (float)dst[0] / 255.0f;
                float dg = (float)dst[1] / 255.0f;
                float db = (float)dst[2] / 255.0f;
                float or_, og_, ob_;
                if (mat->blend == VSTAGE_BLEND_ALPHA) {
                    or_ = cr * ca + dr * (1.0f - ca);
                    og_ = cg * ca + dg * (1.0f - ca);
                    ob_ = cb * ca + db * (1.0f - ca);
                } else if (mat->blend == VSTAGE_BLEND_ADDITIVE) {
                    or_ = cr * ca + dr;
                    og_ = cg * ca + dg;
                    ob_ = cb * ca + db;
                } else { /* MULTIPLY */
                    or_ = cr * dr;
                    og_ = cg * dg;
                    ob_ = cb * db;
                }
                dst[0] = f_to_u8(or_);
                dst[1] = f_to_u8(og_);
                dst[2] = f_to_u8(ob_);
                dst[3] = 255u;
            }
        }
    }
}

static SoftVert fetch_vert(VstageVertexLayout layout, const void *verts, uint32_t idx,
                           const VstageMat44 *mvp, float alpha,
                           const float obj_light_dir[3], const VstageLight *light) {
    SoftVert sv;
    memset(&sv, 0, sizeof(sv));
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
    float u = 0.0f, v = 0.0f;

    switch (layout) {
        case VSTAGE_VTX_PLAIN: {
            const VstagePlainVertex *p = &((const VstagePlainVertex *)verts)[idx];
            px = p->x; py = p->y; pz = p->z;
            r = p->r / 255.0f; g = p->g / 255.0f; b = p->b / 255.0f; a = p->a / 255.0f;
            break;
        }
        case VSTAGE_VTX_TEX: {
            const VstageVertex *p = &((const VstageVertex *)verts)[idx];
            px = p->x; py = p->y; pz = p->z;
            u = p->u; v = p->v;
            r = p->r / 255.0f; g = p->g / 255.0f; b = p->b / 255.0f; a = p->a / 255.0f;
            break;
        }
        case VSTAGE_VTX_MOVING: {
            const VstageMovingVertex *p = &((const VstageMovingVertex *)verts)[idx];
            float k = (1.0f - alpha) / VSTAGE_MOVEMENT_SCALE;
            px = p->x - (float)p->delta.x * k;
            py = p->y - (float)p->delta.y * k;
            pz = p->z - (float)p->delta.z * k;
            u = p->u; v = p->v;
            r = p->r / 255.0f; g = p->g / 255.0f; b = p->b / 255.0f; a = p->a / 255.0f;
            break;
        }
        case VSTAGE_VTX_LIT: {
            const VstageLitVertex *p = &((const VstageLitVertex *)verts)[idx];
            px = p->x; py = p->y; pz = p->z;
            u = p->u; v = p->v;
            float nlen = sqrtf(p->nx * p->nx + p->ny * p->ny + p->nz * p->nz + 1e-8f);
            float nx = p->nx / nlen, ny = p->ny / nlen, nz = p->nz / nlen;
            float ndl = nx * obj_light_dir[0] + ny * obj_light_dir[1] + nz * obj_light_dir[2];
            if (ndl < 0.0f) ndl = 0.0f;
            float lr = light->ambient[0] + light->color[0] * ndl;
            float lg = light->ambient[1] + light->color[1] * ndl;
            float lb = light->ambient[2] + light->color[2] * ndl;
            r = (p->r / 255.0f) * lr;
            g = (p->g / 255.0f) * lg;
            b = (p->b / 255.0f) * lb;
            a = p->a / 255.0f;
            break;
        }
    }

    sv.cx = mvp->m[0][0] * px + mvp->m[0][1] * py + mvp->m[0][2] * pz + mvp->m[0][3];
    sv.cy = mvp->m[1][0] * px + mvp->m[1][1] * py + mvp->m[1][2] * pz + mvp->m[1][3];
    sv.cz = mvp->m[2][0] * px + mvp->m[2][1] * py + mvp->m[2][2] * pz + mvp->m[2][3];
    sv.cw = mvp->m[3][0] * px + mvp->m[3][1] * py + mvp->m[3][2] * pz + mvp->m[3][3];
    sv.u = u; sv.v = v;
    sv.r = r; sv.g = g; sv.b = b; sv.a = a;
    return sv;
}

VstageResult vstage_backend_submit_step(const VstageStepSlot *slot,
                                        float alpha,
                                        VstageStats *io_stats) {
    if (!g_host.initialized) return VSTAGE_ERR_NOT_INIT;

    double t0 = now_ms();

    int32_t vx = 0, vy = 0, vw = (int32_t)g_host.width, vh = (int32_t)g_host.height;
    int32_t sx0 = 0, sy0 = 0, sx1 = (int32_t)g_host.width, sy1 = (int32_t)g_host.height;

    VstageMat44 proj = vstage_mat44_identity();
    VstageMat34 view = vstage_mat34_identity();
    VstageMat44 vp   = vstage_mat44_identity();
    float frustum[6][4];
    vstage_frustum_from_mat44(&vp, frustum);

    VstageLight light;
    light.dir[0] = 0.40825f; light.dir[1] = 0.81650f; light.dir[2] = 0.40825f;
    light.color[0] = 0.85f;  light.color[1] = 0.85f;  light.color[2] = 0.85f;
    light.ambient[0] = 0.25f; light.ambient[1] = 0.25f; light.ambient[2] = 0.25f;

    uint32_t submitted = 0u, culled = 0u, triangles = 0u;

    for (uint32_t i = 0; i < slot->entry_count; ++i) {
        const VstageEntry *e = &slot->entries[i];
        switch (e->type) {
            case VSTAGE_ENT_VIEWPORT:
                vx = e->u.rect.x; vy = e->u.rect.y;
                vw = e->u.rect.w; vh = e->u.rect.h;
                break;

            case VSTAGE_ENT_SCISSOR:
                sx0 = e->u.rect.x; sy0 = e->u.rect.y;
                sx1 = e->u.rect.x + e->u.rect.w;
                sy1 = e->u.rect.y + e->u.rect.h;
                if (sx0 < 0) sx0 = 0;
                if (sy0 < 0) sy0 = 0;
                if (sx1 > (int32_t)g_host.width)  sx1 = (int32_t)g_host.width;
                if (sy1 > (int32_t)g_host.height) sy1 = (int32_t)g_host.height;
                break;

            case VSTAGE_ENT_CLEAR: {
                uint8_t cr = (uint8_t)((e->u.clear.rgba8 >> 24) & 0xFFu);
                uint8_t cg = (uint8_t)((e->u.clear.rgba8 >> 16) & 0xFFu);
                uint8_t cb = (uint8_t)((e->u.clear.rgba8 >>  8) & 0xFFu);
                uint8_t ca = (uint8_t)((e->u.clear.rgba8 >>  0) & 0xFFu);
                float cd   = e->u.clear.depth;
                for (int32_t y = sy0; y < sy1; ++y) {
                    for (int32_t x = sx0; x < sx1; ++x) {
                        size_t pidx = (size_t)y * (size_t)g_host.width + (size_t)x;
                        g_host.color_buf[pidx * 4u + 0u] = cr;
                        g_host.color_buf[pidx * 4u + 1u] = cg;
                        g_host.color_buf[pidx * 4u + 2u] = cb;
                        g_host.color_buf[pidx * 4u + 3u] = ca;
                        g_host.depth_buf[pidx] = cd;
                    }
                }
                break;
            }

            case VSTAGE_ENT_CAMERA:
                proj = e->u.camera.proj;
                view = e->u.camera.has_before
                     ? vstage_mat34_lerp_safe(&e->u.camera.view_before, &e->u.camera.view_now, alpha)
                     : e->u.camera.view_now;
                vp = vstage_mat44_mul_mat34(&proj, &view);
                vstage_frustum_from_mat44(&vp, frustum);
                break;

            case VSTAGE_ENT_LIGHT:
                light = e->u.light.light;
                break;

            case VSTAGE_ENT_DRAW: {
                uint32_t idx_count = e->u.draw.indices ? e->u.draw.index_count : e->u.draw.vertex_count;
                for (uint16_t p = 0; p < e->u.draw.pose_count; ++p) {
                    const VstageMat34 *mb = e->u.draw.pose_before ? &e->u.draw.pose_before[p] : NULL;
                    VstageMat34 model = vstage_mat34_lerp_safe(mb, &e->u.draw.pose_now[p], alpha);

                    if (e->u.draw.has_bounds && !(e->u.draw.pose_flags & VSTAGE_POSE_FLAG_EYE_SPACE)) {
                        float wx, wy, wz;
                        vstage_mat34_transform_point(&model,
                            e->u.draw.bounds.cx, e->u.draw.bounds.cy, e->u.draw.bounds.cz,
                            &wx, &wy, &wz);
                        float wr = e->u.draw.bounds.radius * vstage_mat34_max_scale(&model);
                        if (!vstage_frustum_test_sphere((const float (*)[4])frustum, wx, wy, wz, wr)) {
                            culled++;
                            continue;
                        }
                    }

                    VstageMat34 mv = (e->u.draw.pose_flags & VSTAGE_POSE_FLAG_EYE_SPACE)
                                   ? model
                                   : vstage_mat34_mul(&view, &model);
                    VstageMat44 mvp = vstage_mat44_mul_mat34(&proj, &mv);

                    float obj_ld[3] = {
                        model.m[0][0] * light.dir[0] + model.m[1][0] * light.dir[1] + model.m[2][0] * light.dir[2],
                        model.m[0][1] * light.dir[0] + model.m[1][1] * light.dir[1] + model.m[2][1] * light.dir[2],
                        model.m[0][2] * light.dir[0] + model.m[1][2] * light.dir[1] + model.m[2][2] * light.dir[2]
                    };
                    float oll = sqrtf(obj_ld[0]*obj_ld[0] + obj_ld[1]*obj_ld[1] + obj_ld[2]*obj_ld[2]);
                    if (oll > 1e-6f) { obj_ld[0] /= oll; obj_ld[1] /= oll; obj_ld[2] /= oll; }

                    submitted++;

                    if (e->u.draw.prim == VSTAGE_PRIM_TRIANGLE_STRIP) {
                        for (uint32_t k = 0; k + 2u < idx_count; ++k) {
                            uint32_t i0 = e->u.draw.indices ? e->u.draw.indices[k]     : k;
                            uint32_t i1 = e->u.draw.indices ? e->u.draw.indices[k + 1] : (k + 1u);
                            uint32_t i2 = e->u.draw.indices ? e->u.draw.indices[k + 2] : (k + 2u);
                            if (k & 1u) { uint32_t tmp = i1; i1 = i2; i2 = tmp; }
                            SoftVert in_tri[3] = {
                                fetch_vert(e->u.draw.layout, e->u.draw.vertices, i0, &mvp, alpha, obj_ld, &light),
                                fetch_vert(e->u.draw.layout, e->u.draw.vertices, i1, &mvp, alpha, obj_ld, &light),
                                fetch_vert(e->u.draw.layout, e->u.draw.vertices, i2, &mvp, alpha, obj_ld, &light)
                            };
                            SoftVert clipped[6];
                            int nt = clip_near(in_tri, clipped);
                            for (int t = 0; t < nt; ++t) {
                                raster_tri(&clipped[t * 3], &e->u.draw.mat, vx, vy, vw, vh, sx0, sy0, sx1, sy1);
                            }
                            triangles++;
                        }
                    } else {
                        for (uint32_t k = 0; k + 2u < idx_count; k += 3u) {
                            uint32_t i0 = e->u.draw.indices ? e->u.draw.indices[k]     : k;
                            uint32_t i1 = e->u.draw.indices ? e->u.draw.indices[k + 1] : (k + 1u);
                            uint32_t i2 = e->u.draw.indices ? e->u.draw.indices[k + 2] : (k + 2u);
                            SoftVert in_tri[3] = {
                                fetch_vert(e->u.draw.layout, e->u.draw.vertices, i0, &mvp, alpha, obj_ld, &light),
                                fetch_vert(e->u.draw.layout, e->u.draw.vertices, i1, &mvp, alpha, obj_ld, &light),
                                fetch_vert(e->u.draw.layout, e->u.draw.vertices, i2, &mvp, alpha, obj_ld, &light)
                            };
                            SoftVert clipped[6];
                            int nt = clip_near(in_tri, clipped);
                            for (int t = 0; t < nt; ++t) {
                                raster_tri(&clipped[t * 3], &e->u.draw.mat, vx, vy, vw, vh, sx0, sy0, sx1, sy1);
                            }
                            triangles++;
                        }
                    }
                }
                break;
            }
        }
    }

    if (io_stats) {
        io_stats->draws_submitted = submitted;
        io_stats->draws_culled    = culled;
        io_stats->triangles       = triangles;
        io_stats->worker_build_ms = (float)(now_ms() - t0);
    }
    return VSTAGE_OK;
}

VstageResult vstage_backend_save_png(const char *path) {
    if (!g_host.initialized) return VSTAGE_ERR_NOT_INIT;
    return vstage_png_write_rgba8(path, g_host.width, g_host.height, g_host.color_buf);
}

const uint8_t *vstage_backend_get_rgba8(uint32_t *out_w, uint32_t *out_h) {
    if (!g_host.initialized) return NULL;
    if (out_w) *out_w = g_host.width;
    if (out_h) *out_h = g_host.height;
    return g_host.color_buf;
}
