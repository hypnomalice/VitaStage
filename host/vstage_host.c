/* SPDX-License-Identifier: MIT */
/* Deterministic pure-C11 host software renderer with full Phase 2 & 3 parity. */
#include "vstage_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

extern VstageResult vstage_png_write_rgba8(const char *path, uint32_t width, uint32_t height,
                                           const uint8_t *rgba8);

#define HOST_SHADOW_SIZE 512u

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
    float    *shadow_buf; /* 512x512 depth buffer */
} VstageHost;

static VstageHost g_host;

typedef struct {
    float cx, cy, cz, cw; /* Clip space */
    float u0, v0;
    float u1, v1;         /* Dual-scroll water UV1 */
    float r, g, b, a;     /* [0, 1] */
    float sx, sy, sz;     /* Shadow UV + depth */
    float fog;            /* [0, 1] */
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
    g_host.color_buf  = (uint8_t *)calloc(npix, 4u);
    g_host.depth_buf  = (float *)malloc(npix * sizeof(float));
    g_host.shadow_buf = (float *)malloc((size_t)HOST_SHADOW_SIZE * HOST_SHADOW_SIZE * sizeof(float));
    if (!g_host.color_buf || !g_host.depth_buf || !g_host.shadow_buf) {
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
    free(g_host.shadow_buf);
    memset(&g_host, 0, sizeof(g_host));
}

VstageTexture *vstage_backend_tex_create_rgba8(uint32_t width, uint32_t height,
                                               const void *rgba8_pixels,
                                               VstageFilter filter, VstageWrap wrap) {
    VstageTexture *t = (VstageTexture *)calloc(1u, sizeof(VstageTexture));
    if (!t) return NULL;
    size_t bytes = (size_t)width * (size_t)height * 4u;
    t->rgba = (uint8_t *)malloc(bytes);
    if (!t->rgba) { free(t); return NULL; }
    memcpy(t->rgba, rgba8_pixels, bytes);
    t->width  = width;
    t->height = height;
    t->filter = filter;
    t->wrap   = wrap;
    return t;
}

/* Host reader for VitaBake .vgxt v1 banks (supports linear & Morton-swizzled RGBA8 entries) */
static uint32_t morton_index_sgx(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    uint32_t min_dim = (w < h) ? w : h;
    uint32_t idx = 0u, bit = 0u;
    uint32_t bx = x, by = y;
    for (uint32_t d = min_dim; d > 1u; d >>= 1u) {
        idx |= (by & 1u) << (bit++);
        idx |= (bx & 1u) << (bit++);
        bx >>= 1u;
        by >>= 1u;
    }
    if (w > h) idx |= bx << bit;
    else if (h > w) idx |= by << bit;
    return idx;
}

VstageTexture *vstage_backend_tex_load_vgxt(const char *vgxt_path, const char *entry_name,
                                            VstageFilter filter, VstageWrap wrap) {
    FILE *f = fopen(vgxt_path, "rb");
    if (!f) return NULL;
    uint8_t hdr[32];
    if (fread(hdr, 1u, 32u, f) != 32u) { fclose(f); return NULL; }
    if (memcmp(hdr, "VGXT", 4u) != 0) { fclose(f); return NULL; }

    uint32_t count = 0u, dir_off = 0u, str_off = 0u;
    memcpy(&count,   hdr + 8,  4u);
    memcpy(&dir_off, hdr + 12, 4u);
    memcpy(&str_off, hdr + 16, 4u);

    uint8_t *dir = (uint8_t *)malloc((size_t)count * 48u);
    if (!dir) { fclose(f); return NULL; }
    if (fseek(f, (long)dir_off, SEEK_SET) != 0 || fread(dir, 48u, count, f) != count) {
        free(dir); fclose(f); return NULL;
    }

    VstageTexture *result = NULL;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *e = dir + (size_t)i * 48u;
        uint32_t name_off = 0u, data_off = 0u, data_sz = 0u;
        uint16_t w = 0u, h = 0u;
        uint8_t fmt = 0u, flags = 0u;
        memcpy(&name_off, e + 8,  4u);
        memcpy(&data_off, e + 12, 4u);
        memcpy(&data_sz,  e + 16, 4u);
        memcpy(&w,        e + 28, 2u);
        memcpy(&h,        e + 30, 2u);
        fmt   = e[33];
        flags = e[34];

        char nbuf[128];
        memset(nbuf, 0, sizeof(nbuf));
        if (fseek(f, (long)(str_off + name_off), SEEK_SET) == 0) {
            size_t got = fread(nbuf, 1u, sizeof(nbuf) - 1u, f);
            nbuf[got] = '\0';
        }
        if (strcmp(nbuf, entry_name) != 0) continue;

        /* Format 0 = VBAKE_TEX_RGBA8 */
        if (fmt == 0u && w > 0u && h > 0u && data_sz >= (uint32_t)w * (uint32_t)h * 4u) {
            uint8_t *raw = (uint8_t *)malloc(data_sz);
            uint8_t *lin = (uint8_t *)malloc((size_t)w * (size_t)h * 4u);
            if (raw && lin && fseek(f, (long)data_off, SEEK_SET) == 0 &&
                fread(raw, 1u, data_sz, f) == data_sz) {
                if (flags & 0x01u) {
                    for (uint32_t y = 0; y < h; ++y) {
                        for (uint32_t x = 0; x < w; ++x) {
                            uint32_t mi = morton_index_sgx(x, y, w, h);
                            memcpy(lin + ((size_t)y * w + x) * 4u, raw + (size_t)mi * 4u, 4u);
                        }
                    }
                } else {
                    memcpy(lin, raw, (size_t)w * (size_t)h * 4u);
                }
                result = vstage_backend_tex_create_rgba8(w, h, lin, filter, wrap);
            }
            free(raw);
            free(lin);
        }
        break;
    }

    free(dir);
    fclose(f);
    return result;
}

void vstage_backend_tex_destroy(VstageTexture *tex) {
    if (!tex) return;
    free(tex->rgba);
    free(tex);
}

VstageResult vstage_backend_mesh_upload(VstageMesh *mesh,
                                        const VstageLitVertex *verts, uint32_t vcount,
                                        const uint16_t *indices, uint32_t icount) {
    mesh->cpu_verts   = (VstageLitVertex *)malloc((size_t)vcount * sizeof(VstageLitVertex));
    mesh->cpu_indices = (uint16_t *)malloc((size_t)icount * sizeof(uint16_t));
    if (!mesh->cpu_verts || !mesh->cpu_indices) {
        free(mesh->cpu_verts);   mesh->cpu_verts = NULL;
        free(mesh->cpu_indices); mesh->cpu_indices = NULL;
        return VSTAGE_ERR_OOM;
    }
    memcpy(mesh->cpu_verts,   verts,   (size_t)vcount * sizeof(VstageLitVertex));
    memcpy(mesh->cpu_indices, indices, (size_t)icount * sizeof(uint16_t));
    return VSTAGE_OK;
}

void vstage_backend_mesh_release(VstageMesh *mesh) {
    (void)mesh; /* cpu_verts/cpu_indices freed in vstage_mesh_destroy() */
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
    int w = (int)t->width, h = (int)t->height;
    if (t->filter == VSTAGE_FILTER_NEAREST) {
        int x = wrap_coord((int)floorf(u * (float)w), w, t->wrap);
        int y = wrap_coord((int)floorf(v * (float)h), h, t->wrap);
        const uint8_t *p = t->rgba + ((size_t)y * (size_t)w + (size_t)x) * 4u;
        out[0] = p[0] / 255.0f; out[1] = p[1] / 255.0f; out[2] = p[2] / 255.0f; out[3] = p[3] / 255.0f;
        return;
    }
    float fx = u * (float)w - 0.5f;
    float fy = v * (float)h - 0.5f;
    int x0 = (int)floorf(fx), y0 = (int)floorf(fy);
    float tx = fx - (float)x0, ty = fy - (float)y0;
    int ix0 = wrap_coord(x0, w, t->wrap), ix1 = wrap_coord(x0 + 1, w, t->wrap);
    int iy0 = wrap_coord(y0, h, t->wrap), iy1 = wrap_coord(y0 + 1, h, t->wrap);
    const uint8_t *p00 = t->rgba + ((size_t)iy0 * (size_t)w + (size_t)ix0) * 4u;
    const uint8_t *p10 = t->rgba + ((size_t)iy0 * (size_t)w + (size_t)ix1) * 4u;
    const uint8_t *p01 = t->rgba + ((size_t)iy1 * (size_t)w + (size_t)ix0) * 4u;
    const uint8_t *p11 = t->rgba + ((size_t)iy1 * (size_t)w + (size_t)ix1) * 4u;
    for (int c = 0; c < 4; ++c) {
        float top = p00[c] * (1.0f - tx) + p10[c] * tx;
        float bot = p01[c] * (1.0f - tx) + p11[c] * tx;
        out[c] = (top * (1.0f - ty) + bot * ty) / 255.0f;
    }
}

static SoftVert lerp_vert(const SoftVert *a, const SoftVert *b, float t) {
    SoftVert o;
    o.cx = a->cx + (b->cx - a->cx) * t;
    o.cy = a->cy + (b->cy - a->cy) * t;
    o.cz = a->cz + (b->cz - a->cz) * t;
    o.cw = a->cw + (b->cw - a->cw) * t;
    o.u0 = a->u0 + (b->u0 - a->u0) * t;
    o.v0 = a->v0 + (b->v0 - a->v0) * t;
    o.u1 = a->u1 + (b->u1 - a->u1) * t;
    o.v1 = a->v1 + (b->v1 - a->v1) * t;
    o.r  = a->r  + (b->r  - a->r)  * t;
    o.g  = a->g  + (b->g  - a->g)  * t;
    o.b  = a->b  + (b->b  - a->b)  * t;
    o.a  = a->a  + (b->a  - a->a)  * t;
    o.sx = a->sx + (b->sx - a->sx) * t;
    o.sy = a->sy + (b->sy - a->sy) * t;
    o.sz = a->sz + (b->sz - a->sz) * t;
    o.fog = a->fog + (b->fog - a->fog) * t;
    return o;
}

static int clip_near(const SoftVert in[3], SoftVert out_tris[6]) {
    SoftVert poly[6];
    int count = 0;
    for (int i = 0; i < 3; ++i) {
        const SoftVert *a = &in[i];
        const SoftVert *b = &in[(i + 1) % 3];
        bool ina = (a->cz >= 0.0f && a->cw > 1e-4f);
        bool inb = (b->cz >= 0.0f && b->cw > 1e-4f);
        if (ina) poly[count++] = *a;
        if (ina != inb) {
            float denom = a->cz - b->cz;
            float t = (fabsf(denom) > 1e-6f) ? (a->cz / denom) : 0.0f;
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

static void raster_shadow_tri(const float p0[3], const float p1[3], const float p2[3],
                              const VstageMat44 *smvp) {
    float sx[3], sy[3], sz[3];
    const float *pts[3] = { p0, p1, p2 };
    for (int i = 0; i < 3; ++i) {
        float x = pts[i][0], y = pts[i][1], z = pts[i][2];
        float cx = smvp->m[0][0]*x + smvp->m[0][1]*y + smvp->m[0][2]*z + smvp->m[0][3];
        float cy = smvp->m[1][0]*x + smvp->m[1][1]*y + smvp->m[1][2]*z + smvp->m[1][3];
        float cz = smvp->m[2][0]*x + smvp->m[2][1]*y + smvp->m[2][2]*z + smvp->m[2][3];
        sx[i] = (cx * 0.5f + 0.5f) * (float)HOST_SHADOW_SIZE;
        sy[i] = (0.5f - cy * 0.5f) * (float)HOST_SHADOW_SIZE;
        sz[i] = cz;
    }
    float area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sy[1] - sy[0]) * (sx[2] - sx[0]);
    if (fabsf(area) < 1e-4f) return;
    float inv_area = 1.0f / area;

    int32_t min_x = (int32_t)floorf(fminf(sx[0], fminf(sx[1], sx[2])));
    int32_t max_x = (int32_t)ceilf (fmaxf(sx[0], fmaxf(sx[1], sx[2])));
    int32_t min_y = (int32_t)floorf(fminf(sy[0], fminf(sy[1], sy[2])));
    int32_t max_y = (int32_t)ceilf (fmaxf(sy[0], fmaxf(sy[1], sy[2])));
    if (min_x < 0) min_x = 0;
    if (min_y < 0) min_y = 0;
    if (max_x > (int32_t)HOST_SHADOW_SIZE) max_x = (int32_t)HOST_SHADOW_SIZE;
    if (max_y > (int32_t)HOST_SHADOW_SIZE) max_y = (int32_t)HOST_SHADOW_SIZE;

    for (int32_t py = min_y; py < max_y; ++py) {
        float fy = (float)py + 0.5f;
        for (int32_t px = min_x; px < max_x; ++px) {
            float fx = (float)px + 0.5f;
            float w0 = ((sx[1] - fx) * (sy[2] - fy) - (sy[1] - fy) * (sx[2] - fx)) * inv_area;
            float w1 = ((sx[2] - fx) * (sy[0] - fy) - (sy[2] - fy) * (sx[0] - fx)) * inv_area;
            float w2 = 1.0f - w0 - w1;
            if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f) continue;
            float z = sz[0] * w0 + sz[1] * w1 + sz[2] * w2;
            if (z < 0.0f || z > 1.0f) continue;
            size_t idx = (size_t)py * HOST_SHADOW_SIZE + (size_t)px;
            if (z < g_host.shadow_buf[idx]) g_host.shadow_buf[idx] = z;
        }
    }
}

static float sample_shadow_pcf(float u, float v, float depth, float bias) {
    if (u < 0.002f || u > 0.998f || v < 0.002f || v > 0.998f || depth < 0.0f || depth > 1.0f) {
        return 0.0f;
    }
    int cx = (int)(u * (float)HOST_SHADOW_SIZE);
    int cy = (int)(v * (float)HOST_SHADOW_SIZE);
    float occ = 0.0f;
    for (int dy = -1; dy <= 1; ++dy) {
        int y = cy + dy;
        if (y < 0) y = 0; else if (y >= (int)HOST_SHADOW_SIZE) y = (int)HOST_SHADOW_SIZE - 1;
        for (int dx = -1; dx <= 1; ++dx) {
            int x = cx + dx;
            if (x < 0) x = 0; else if (x >= (int)HOST_SHADOW_SIZE) x = (int)HOST_SHADOW_SIZE - 1;
            if (depth - bias > g_host.shadow_buf[(size_t)y * HOST_SHADOW_SIZE + (size_t)x]) {
                occ += 1.0f;
            }
        }
    }
    return occ / 9.0f;
}

static void raster_tri(const SoftVert tri[3],
                       const VstageMaterial *mat,
                       const VstageFog *fog,
                       const VstageShadowConfig *shd,
                       bool has_shadow_map,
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

    float area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sy[1] - sy[0]) * (sx[2] - sx[0]);
    if (fabsf(area) < 1e-4f) return;
    if (mat->cull == VSTAGE_CULL_BACK  && area > 0.0f) return;
    if (mat->cull == VSTAGE_CULL_FRONT && area < 0.0f) return;

    int32_t min_x = (int32_t)floorf(fminf(sx[0], fminf(sx[1], sx[2])));
    int32_t max_x = (int32_t)ceilf (fmaxf(sx[0], fmaxf(sx[1], sx[2])));
    int32_t min_y = (int32_t)floorf(fminf(sy[0], fminf(sy[1], sy[2])));
    int32_t max_y = (int32_t)ceilf (fmaxf(sy[0], fmaxf(sy[1], sy[2])));
    if (min_x < sx0) min_x = sx0;
    if (min_y < sy0) min_y = sy0;
    if (max_x > sx1) max_x = sx1;
    if (max_y > sy1) max_y = sy1;
    if (min_x >= max_x || min_y >= max_y) return;

    float inv_area  = 1.0f / area;
    bool use_tex    = (mat->shader != VSTAGE_SHADER_UNLIT_COLOR && mat->tex0 != NULL);
    bool is_water   = (mat->shader == VSTAGE_SHADER_WATER);
    bool alpha_test = (mat->shader == VSTAGE_SHADER_ALPHATEST_TEX);
    bool recv_shd   = has_shadow_map && shd->enabled && ((mat->flags & VSTAGE_MAT_FLAG_RECEIVE_SHADOW) != 0u);
    bool use_fog    = fog->enabled && !(mat->flags & VSTAGE_MAT_FLAG_NO_FOG);
    float alpha_ref = (float)mat->alpha_ref / 255.0f;
    bool do_dwrite  = depth_writes(mat->depth);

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

            if (is_water) {
                float u0 = (tri[0].u0 * invw[0] * w0 + tri[1].u0 * invw[1] * w1 + tri[2].u0 * invw[2] * w2) * w_corr;
                float v0 = (tri[0].v0 * invw[0] * w0 + tri[1].v0 * invw[1] * w1 + tri[2].v0 * invw[2] * w2) * w_corr;
                float u1 = (tri[0].u1 * invw[0] * w0 + tri[1].u1 * invw[1] * w1 + tri[2].u1 * invw[2] * w2) * w_corr;
                float v1 = (tri[0].v1 * invw[0] * w0 + tri[1].v1 * invw[1] * w1 + tri[2].v1 * invw[2] * w2) * w_corr;
                float t0[4], t1[4];
                sample_tex(mat->tex0, u0, v0, t0);
                sample_tex(mat->tex0, u1, v1, t1);
                float caustic = clampf((t0[0] + t1[0]) * 0.65f, 0.0f, 1.0f);
                float boost = 0.75f + caustic * 0.55f;
                cr = cr * mat->tint[0] * boost;
                cg = cg * mat->tint[1] * boost;
                cb = cb * mat->tint[2] * boost;
                ca = ca * mat->tint[3];
            } else {
                if (use_tex) {
                    float u = (tri[0].u0 * invw[0] * w0 + tri[1].u0 * invw[1] * w1 + tri[2].u0 * invw[2] * w2) * w_corr;
                    float v = (tri[0].v0 * invw[0] * w0 + tri[1].v0 * invw[1] * w1 + tri[2].v0 * invw[2] * w2) * w_corr;
                    float tc[4];
                    sample_tex(mat->tex0, u, v, tc);
                    cr *= tc[0]; cg *= tc[1]; cb *= tc[2]; ca *= tc[3];
                }
                cr *= mat->tint[0];
                cg *= mat->tint[1];
                cb *= mat->tint[2];
                ca *= mat->tint[3];
            }

            if (alpha_test && ca < alpha_ref) continue;
            if (do_dwrite) g_host.depth_buf[pidx] = z;

            if (recv_shd) {
                float su = (tri[0].sx * invw[0] * w0 + tri[1].sx * invw[1] * w1 + tri[2].sx * invw[2] * w2) * w_corr;
                float sv = (tri[0].sy * invw[0] * w0 + tri[1].sy * invw[1] * w1 + tri[2].sy * invw[2] * w2) * w_corr;
                float sd = (tri[0].sz * invw[0] * w0 + tri[1].sz * invw[1] * w1 + tri[2].sz * invw[2] * w2) * w_corr;
                float occ = sample_shadow_pcf(su, sv, sd, shd->bias);
                float sf  = 1.0f - occ * shd->strength;
                cr *= sf; cg *= sf; cb *= sf;
            }

            if (use_fog) {
                float ff = clampf((tri[0].fog * invw[0] * w0 + tri[1].fog * invw[1] * w1 + tri[2].fog * invw[2] * w2) * w_corr, 0.0f, 1.0f);
                cr = cr + (fog->color[0] - cr) * ff;
                cg = cg + (fog->color[1] - cg) * ff;
                cb = cb + (fog->color[2] - cb) * ff;
            }

            uint8_t *dst = g_host.color_buf + pidx * 4u;
            if (mat->blend == VSTAGE_BLEND_OPAQUE) {
                dst[0] = f_to_u8(cr);
                dst[1] = f_to_u8(cg);
                dst[2] = f_to_u8(cb);
                dst[3] = f_to_u8(ca);
            } else {
                float dr = dst[0] / 255.0f, dg = dst[1] / 255.0f, db = dst[2] / 255.0f;
                float or_, og_, ob_;
                if (mat->blend == VSTAGE_BLEND_ALPHA) {
                    or_ = cr * ca + dr * (1.0f - ca);
                    og_ = cg * ca + dg * (1.0f - ca);
                    ob_ = cb * ca + db * (1.0f - ca);
                } else if (mat->blend == VSTAGE_BLEND_ADDITIVE) {
                    or_ = cr * ca + dr;
                    og_ = cg * ca + dg;
                    ob_ = cb * ca + db;
                } else {
                    or_ = cr * dr; og_ = cg * dg; ob_ = cb * db;
                }
                dst[0] = f_to_u8(or_);
                dst[1] = f_to_u8(og_);
                dst[2] = f_to_u8(ob_);
                dst[3] = 255u;
            }
        }
    }
}

static void fetch_pos(VstageVertexLayout layout, const void *verts, uint32_t idx, float alpha, float out[3]) {
    switch (layout) {
        case VSTAGE_VTX_PLAIN: {
            const VstagePlainVertex *p = &((const VstagePlainVertex *)verts)[idx];
            out[0] = p->x; out[1] = p->y; out[2] = p->z; break;
        }
        case VSTAGE_VTX_TEX: {
            const VstageVertex *p = &((const VstageVertex *)verts)[idx];
            out[0] = p->x; out[1] = p->y; out[2] = p->z; break;
        }
        case VSTAGE_VTX_MOVING: {
            const VstageMovingVertex *p = &((const VstageMovingVertex *)verts)[idx];
            float k = (1.0f - alpha) / VSTAGE_MOVEMENT_SCALE;
            out[0] = p->x - p->delta.x * k;
            out[1] = p->y - p->delta.y * k;
            out[2] = p->z - p->delta.z * k;
            break;
        }
        case VSTAGE_VTX_LIT:
        default: {
            const VstageLitVertex *p = &((const VstageLitVertex *)verts)[idx];
            out[0] = p->x; out[1] = p->y; out[2] = p->z; break;
        }
    }
}

static SoftVert fetch_vert(VstageVertexLayout layout, const void *verts, uint32_t idx,
                           const VstageMaterial *mat,
                           const VstageMat44 *mvp, const VstageMat44 *smvp,
                           float alpha, float time_sec,
                           const float obj_ld[3], VstageVec3 eye_obj,
                           const VstageLight *light, const VstageFog *fog) {
    SoftVert sv;
    memset(&sv, 0, sizeof(sv));
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    float nx = 0.0f, ny = 1.0f, nz = 0.0f;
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
            px = p->x; py = p->y; pz = p->z; u = p->u; v = p->v;
            r = p->r / 255.0f; g = p->g / 255.0f; b = p->b / 255.0f; a = p->a / 255.0f;
            break;
        }
        case VSTAGE_VTX_MOVING: {
            const VstageMovingVertex *p = &((const VstageMovingVertex *)verts)[idx];
            float k = (1.0f - alpha) / VSTAGE_MOVEMENT_SCALE;
            px = p->x - p->delta.x * k;
            py = p->y - p->delta.y * k;
            pz = p->z - p->delta.z * k;
            u = p->u; v = p->v;
            r = p->r / 255.0f; g = p->g / 255.0f; b = p->b / 255.0f; a = p->a / 255.0f;
            break;
        }
        case VSTAGE_VTX_LIT: {
            const VstageLitVertex *p = &((const VstageLitVertex *)verts)[idx];
            px = p->x; py = p->y; pz = p->z;
            nx = p->nx; ny = p->ny; nz = p->nz;
            u = p->u; v = p->v;
            r = p->r / 255.0f; g = p->g / 255.0f; b = p->b / 255.0f; a = p->a / 255.0f;

            float nl = sqrtf(nx*nx + ny*ny + nz*nz + 1e-8f);
            nx /= nl; ny /= nl; nz /= nl;

            float vx = eye_obj.x - px, vy = eye_obj.y - py, vz = eye_obj.z - pz;
            float vl = sqrtf(vx*vx + vy*vy + vz*vz + 1e-8f);
            vx /= vl; vy /= vl; vz /= vl;

            float ndl = nx*obj_ld[0] + ny*obj_ld[1] + nz*obj_ld[2];
            if (ndl < 0.0f) ndl = 0.0f;
            float ndv = nx*vx + ny*vy + nz*vz;

            if (mat->shader == VSTAGE_SHADER_LIT_TEX) {
                r *= (light->ambient[0] + light->color[0] * ndl);
                g *= (light->ambient[1] + light->color[1] * ndl);
                b *= (light->ambient[2] + light->color[2] * ndl);
            } else if (mat->shader == VSTAGE_SHADER_TOON_TEX) {
                float steps = (mat->toon_steps > 1.0f) ? mat->toon_steps : 1.0f;
                float toon = floorf(ndl * steps + 0.35f) / steps;
                float fres = 1.0f - clampf(ndv, 0.0f, 1.0f);
                float rim  = fres * fres * mat->rim_strength;
                r *= (light->ambient[0] + light->color[0] * (toon + rim));
                g *= (light->ambient[1] + light->color[1] * (toon + rim));
                b *= (light->ambient[2] + light->color[2] * (toon + rim));
            } else if (mat->shader == VSTAGE_SHADER_METAL_TEX) {
                float hx = obj_ld[0] + vx, hy = obj_ld[1] + vy, hz = obj_ld[2] + vz;
                float hl = sqrtf(hx*hx + hy*hy + hz*hz + 1e-8f);
                hx /= hl; hy /= hl; hz /= hl;
                float ndh  = clampf(nx*hx + ny*hy + nz*hz, 0.0f, 1.0f);
                float spec = powf(ndh, (mat->spec_power > 2.0f) ? mat->spec_power : 2.0f) * mat->spec_strength;
                float fres = 1.0f - clampf(ndv, 0.0f, 1.0f);
                float env  = fres * fres * 0.35f;
                float k    = ndl * 0.65f + spec + env;
                r *= (light->ambient[0] + light->color[0] * k);
                g *= (light->ambient[1] + light->color[1] * k);
                b *= (light->ambient[2] + light->color[2] * k);
            } else if (mat->shader == VSTAGE_SHADER_GHOST) {
                float fres = 1.0f - fabsf(ndv);
                float rim  = clampf(0.15f + fres * fres * mat->rim_strength, 0.0f, 1.0f);
                r *= (0.5f + rim); g *= (0.5f + rim); b *= (0.5f + rim);
                a *= rim;
            } else if (mat->shader == VSTAGE_SHADER_WATER) {
                float fres = 1.0f - clampf(ndv, 0.0f, 1.0f);
                a = clampf(a * (0.62f + fres * fres * mat->rim_strength), 0.0f, 1.0f);
            }
            break;
        }
    }

    sv.cx = mvp->m[0][0]*px + mvp->m[0][1]*py + mvp->m[0][2]*pz + mvp->m[0][3];
    sv.cy = mvp->m[1][0]*px + mvp->m[1][1]*py + mvp->m[1][2]*pz + mvp->m[1][3];
    sv.cz = mvp->m[2][0]*px + mvp->m[2][1]*py + mvp->m[2][2]*pz + mvp->m[2][3];
    sv.cw = mvp->m[3][0]*px + mvp->m[3][1]*py + mvp->m[3][2]*pz + mvp->m[3][3];

    if (mat->shader == VSTAGE_SHADER_WATER) {
        sv.u0 = u + time_sec * mat->scroll_u;
        sv.v0 = v + time_sec * mat->scroll_v;
        sv.u1 = u * 1.35f - time_sec * mat->scroll_u * 0.7f;
        sv.v1 = v * 1.35f + time_sec * mat->scroll_v * 1.25f;
    } else {
        sv.u0 = u; sv.v0 = v;
        sv.u1 = u; sv.v1 = v;
    }

    sv.sx = (smvp->m[0][0]*px + smvp->m[0][1]*py + smvp->m[0][2]*pz + smvp->m[0][3]) * 0.5f + 0.5f;
    sv.sy = 0.5f - (smvp->m[1][0]*px + smvp->m[1][1]*py + smvp->m[1][2]*pz + smvp->m[1][3]) * 0.5f;
    sv.sz = (smvp->m[2][0]*px + smvp->m[2][1]*py + smvp->m[2][2]*pz + smvp->m[2][3]);

    if (fog->enabled && !(mat->flags & VSTAGE_MAT_FLAG_NO_FOG) && fog->end > fog->start) {
        sv.fog = clampf((sv.cw - fog->start) / (fog->end - fog->start), 0.0f, 1.0f);
    } else {
        sv.fog = 0.0f;
    }

    sv.r = r; sv.g = g; sv.b = b; sv.a = a;
    return sv;
}

static void box_blur_rgb(const float *src, float *tmp, float *dst, uint32_t w, uint32_t h, int radius) {
    /* Separable horizontal + vertical blur */
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            float acc[3] = {0.0f, 0.0f, 0.0f};
            int cnt = 0;
            for (int dx = -radius; dx <= radius; ++dx) {
                int sx = (int)x + dx;
                if (sx < 0) sx = 0; else if (sx >= (int)w) sx = (int)w - 1;
                const float *p = src + ((size_t)y * w + (size_t)sx) * 3u;
                acc[0] += p[0]; acc[1] += p[1]; acc[2] += p[2]; cnt++;
            }
            float *o = tmp + ((size_t)y * w + x) * 3u;
            o[0] = acc[0] / cnt; o[1] = acc[1] / cnt; o[2] = acc[2] / cnt;
        }
    }
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            float acc[3] = {0.0f, 0.0f, 0.0f};
            int cnt = 0;
            for (int dy = -radius; dy <= radius; ++dy) {
                int sy = (int)y + dy;
                if (sy < 0) sy = 0; else if (sy >= (int)h) sy = (int)h - 1;
                const float *p = tmp + ((size_t)sy * w + x) * 3u;
                acc[0] += p[0]; acc[1] += p[1]; acc[2] += p[2]; cnt++;
            }
            float *o = dst + ((size_t)y * w + x) * 3u;
            o[0] = acc[0] / cnt; o[1] = acc[1] / cnt; o[2] = acc[2] / cnt;
        }
    }
}

static void sample_rgb_bilinear(const float *buf, uint32_t w, uint32_t h, float u, float v, float out[3]) {
    float fx = clampf(u * (float)w - 0.5f, 0.0f, (float)(w - 1u));
    float fy = clampf(v * (float)h - 0.5f, 0.0f, (float)(h - 1u));
    uint32_t x0 = (uint32_t)fx, y0 = (uint32_t)fy;
    uint32_t x1 = (x0 + 1u < w) ? (x0 + 1u) : x0;
    uint32_t y1 = (y0 + 1u < h) ? (y0 + 1u) : y0;
    float tx = fx - (float)x0, ty = fy - (float)y0;
    const float *p00 = buf + ((size_t)y0 * w + x0) * 3u;
    const float *p10 = buf + ((size_t)y0 * w + x1) * 3u;
    const float *p01 = buf + ((size_t)y1 * w + x0) * 3u;
    const float *p11 = buf + ((size_t)y1 * w + x1) * 3u;
    for (int c = 0; c < 3; ++c) {
        float t = p00[c] * (1.0f - tx) + p10[c] * tx;
        float b = p01[c] * (1.0f - tx) + p11[c] * tx;
        out[c] = t * (1.0f - ty) + b * ty;
    }
}

static void apply_host_post_fx(const VstagePostParams *pp) {
    bool active = pp->bloom_enabled || pp->ao_enabled || pp->dof_enabled ||
                  pp->mist_enabled || pp->tonemap || fabsf(pp->exposure - 1.0f) > 0.005f;
    if (!active) return;

    uint32_t W = g_host.width, H = g_host.height;
    uint32_t qw = (W / 4u > 16u) ? (W / 4u) : 16u;
    uint32_t qh = (H / 4u > 16u) ? (H / 4u) : 16u;

    float *q_scene = NULL, *q_tmp = NULL, *q_bloom = NULL, *q_dof = NULL, *q_ao = NULL;

    if (pp->bloom_enabled || pp->dof_enabled) {
        q_scene = (float *)calloc((size_t)qw * qh * 3u, sizeof(float));
        q_tmp   = (float *)calloc((size_t)qw * qh * 3u, sizeof(float));
        for (uint32_t y = 0; y < qh; ++y) {
            uint32_t sy = (y * H) / qh;
            for (uint32_t x = 0; x < qw; ++x) {
                uint32_t sx = (x * W) / qw;
                const uint8_t *p = g_host.color_buf + ((size_t)sy * W + sx) * 4u;
                float *dst = q_scene + ((size_t)y * qw + x) * 3u;
                dst[0] = p[0] / 255.0f; dst[1] = p[1] / 255.0f; dst[2] = p[2] / 255.0f;
            }
        }
    }

    if (pp->bloom_enabled && q_scene && q_tmp) {
        q_bloom = (float *)calloc((size_t)qw * qh * 3u, sizeof(float));
        float *b_in = (float *)calloc((size_t)qw * qh * 3u, sizeof(float));
        for (size_t i = 0; i < (size_t)qw * qh; ++i) {
            float r = q_scene[i*3+0], g = q_scene[i*3+1], b = q_scene[i*3+2];
            float lum = 0.299f*r + 0.587f*g + 0.114f*b;
            float w = (lum > pp->bloom_threshold) ? ((lum - pp->bloom_threshold) / (lum + 0.001f)) : 0.0f;
            b_in[i*3+0] = r * w * pp->bloom_intensity;
            b_in[i*3+1] = g * w * pp->bloom_intensity;
            b_in[i*3+2] = b * w * pp->bloom_intensity;
        }
        box_blur_rgb(b_in, q_tmp, q_bloom, qw, qh, 3);
        box_blur_rgb(q_bloom, q_tmp, b_in, qw, qh, 3);
        memcpy(q_bloom, b_in, (size_t)qw * qh * 3u * sizeof(float));
        free(b_in);
    }

    if (pp->dof_enabled && q_scene && q_tmp) {
        q_dof = (float *)calloc((size_t)qw * qh * 3u, sizeof(float));
        box_blur_rgb(q_scene, q_tmp, q_dof, qw, qh, 2);
    }

    if (pp->ao_enabled) {
        q_ao = (float *)malloc((size_t)qw * qh * sizeof(float));
        int rad = (int)fmaxf(1.0f, pp->ao_radius);
        for (uint32_t y = 0; y < qh; ++y) {
            int sy = (int)((y * H) / qh);
            for (uint32_t x = 0; x < qw; ++x) {
                int sx = (int)((x * W) / qw);
                float dc = g_host.depth_buf[(size_t)sy * W + (size_t)sx];
                int ox[4] = { rad, -rad, 0, 0 };
                int oy[4] = { 0, 0, rad, -rad };
                float occ = 0.0f;
                for (int k = 0; k < 4; ++k) {
                    int nx = sx + ox[k], ny = sy + oy[k];
                    if (nx < 0) nx = 0; else if (nx >= (int)W) nx = (int)W - 1;
                    if (ny < 0) ny = 0; else if (ny >= (int)H) ny = (int)H - 1;
                    float ds = g_host.depth_buf[(size_t)ny * W + (size_t)nx];
                    occ += clampf((dc - ds - pp->ao_bias) * 45.0f, 0.0f, 1.0f);
                }
                q_ao[(size_t)y * qw + x] = clampf(1.0f - (occ * 0.25f) * pp->ao_strength, 0.0f, 1.0f);
            }
        }
    }

    float exp_val = (pp->exposure > 0.01f) ? pp->exposure : 1.0f;
    float dof_inv = (pp->dof_range > 1e-4f) ? (1.0f / pp->dof_range) : 0.0f;

    for (uint32_t y = 0; y < H; ++y) {
        float v = ((float)y + 0.5f) / (float)H;
        for (uint32_t x = 0; x < W; ++x) {
            float u = ((float)x + 0.5f) / (float)W;
            size_t pidx = (size_t)y * W + x;
            uint8_t *px = g_host.color_buf + pidx * 4u;
            float col[3] = { px[0] / 255.0f, px[1] / 255.0f, px[2] / 255.0f };
            float d = g_host.depth_buf[pidx];

            if (pp->dof_enabled && q_dof) {
                float blur[3];
                sample_rgb_bilinear(q_dof, qw, qh, u, v, blur);
                float coc = clampf(fabsf(d - pp->dof_focus_depth) * dof_inv, 0.0f, 1.0f) * pp->dof_strength;
                for (int c = 0; c < 3; ++c) col[c] = col[c] + (blur[c] - col[c]) * coc;
            }

            if (pp->ao_enabled && q_ao) {
                float fx = clampf(u * (float)qw - 0.5f, 0.0f, (float)(qw - 1u));
                float fy = clampf(v * (float)qh - 0.5f, 0.0f, (float)(qh - 1u));
                uint32_t ax0 = (uint32_t)fx, ay0 = (uint32_t)fy;
                uint32_t ax1 = (ax0 + 1u < qw) ? (ax0 + 1u) : ax0;
                uint32_t ay1 = (ay0 + 1u < qh) ? (ay0 + 1u) : ay0;
                float tx = fx - (float)ax0, ty = fy - (float)ay0;
                float a0 = q_ao[(size_t)ay0 * qw + ax0] * (1.0f - tx) + q_ao[(size_t)ay0 * qw + ax1] * tx;
                float a1 = q_ao[(size_t)ay1 * qw + ax0] * (1.0f - tx) + q_ao[(size_t)ay1 * qw + ax1] * tx;
                float ao = a0 * (1.0f - ty) + a1 * ty;
                col[0] *= ao; col[1] *= ao; col[2] *= ao;
            }

            if (pp->bloom_enabled && q_bloom) {
                float bl[3];
                sample_rgb_bilinear(q_bloom, qw, qh, u, v, bl);
                col[0] += bl[0]; col[1] += bl[1]; col[2] += bl[2];
            }

            if (pp->mist_enabled) {
                float denom = (1.0f - pp->mist_height_bias > 0.05f) ? (1.0f - pp->mist_height_bias) : 0.05f;
                float my = clampf((v - pp->mist_height_bias) / denom, 0.0f, 1.0f);
                float mw = my * my * pp->mist_density * clampf(d * 1.15f, 0.0f, 1.0f);
                for (int c = 0; c < 3; ++c) col[c] = col[c] + (pp->mist_color[c] - col[c]) * mw;
            }

            for (int c = 0; c < 3; ++c) {
                col[c] *= exp_val;
                if (pp->tonemap) col[c] = col[c] / (1.0f + col[c]);
            }

            px[0] = f_to_u8(col[0]);
            px[1] = f_to_u8(col[1]);
            px[2] = f_to_u8(col[2]);
            px[3] = 255u;
        }
    }

    free(q_scene);
    free(q_tmp);
    free(q_bloom);
    free(q_dof);
    free(q_ao);
}

static void render_draw_common(VstageVertexLayout layout, VstagePrimitive prim,
                               const void *verts, uint32_t vcount,
                               const uint16_t *indices, uint32_t icount,
                               const VstageMaterial *mat, const VstageMat34 *model,
                               const VstageMat34 *view, const VstageMat44 *proj,
                               const VstageMat44 *shadow_vp, const VstageShadowConfig *shd,
                               bool has_shadow_map, const VstageLight *light, const VstageFog *fog,
                               VstageVec3 cam_world, float alpha, float time_sec, uint8_t pose_flags,
                               int32_t vx, int32_t vy, int32_t vw, int32_t vh,
                               int32_t sx0, int32_t sy0, int32_t sx1, int32_t sy1,
                               uint32_t *io_tris) {
    VstageMat34 mv = (pose_flags & VSTAGE_POSE_FLAG_EYE_SPACE) ? *model : vstage_mat34_mul(view, model);
    VstageMat44 mvp  = vstage_mat44_mul_mat34(proj, &mv);
    VstageMat44 smvp = vstage_mat44_mul_mat34(shadow_vp, model);
    VstageVec3 eye_obj = vstage_world_to_object_pos(model, cam_world);

    float obj_ld[3] = {
        model->m[0][0]*light->dir[0] + model->m[1][0]*light->dir[1] + model->m[2][0]*light->dir[2],
        model->m[0][1]*light->dir[0] + model->m[1][1]*light->dir[1] + model->m[2][1]*light->dir[2],
        model->m[0][2]*light->dir[0] + model->m[1][2]*light->dir[1] + model->m[2][2]*light->dir[2]
    };
    float oll = sqrtf(obj_ld[0]*obj_ld[0] + obj_ld[1]*obj_ld[1] + obj_ld[2]*obj_ld[2]);
    if (oll > 1e-6f) { obj_ld[0] /= oll; obj_ld[1] /= oll; obj_ld[2] /= oll; }

    uint32_t n = indices ? icount : vcount;
    if (prim == VSTAGE_PRIM_TRIANGLE_STRIP) {
        for (uint32_t k = 0; k + 2u < n; ++k) {
            uint32_t i0 = indices ? indices[k]     : k;
            uint32_t i1 = indices ? indices[k + 1] : (k + 1u);
            uint32_t i2 = indices ? indices[k + 2] : (k + 2u);
            if (k & 1u) { uint32_t tmp = i1; i1 = i2; i2 = tmp; }
            SoftVert in_tri[3] = {
                fetch_vert(layout, verts, i0, mat, &mvp, &smvp, alpha, time_sec, obj_ld, eye_obj, light, fog),
                fetch_vert(layout, verts, i1, mat, &mvp, &smvp, alpha, time_sec, obj_ld, eye_obj, light, fog),
                fetch_vert(layout, verts, i2, mat, &mvp, &smvp, alpha, time_sec, obj_ld, eye_obj, light, fog)
            };
            SoftVert clipped[6];
            int nt = clip_near(in_tri, clipped);
            for (int t = 0; t < nt; ++t) {
                raster_tri(&clipped[t * 3], mat, fog, shd, has_shadow_map, vx, vy, vw, vh, sx0, sy0, sx1, sy1);
            }
            (*io_tris)++;
        }
    } else {
        for (uint32_t k = 0; k + 2u < n; k += 3u) {
            uint32_t i0 = indices ? indices[k]     : k;
            uint32_t i1 = indices ? indices[k + 1] : (k + 1u);
            uint32_t i2 = indices ? indices[k + 2] : (k + 2u);
            SoftVert in_tri[3] = {
                fetch_vert(layout, verts, i0, mat, &mvp, &smvp, alpha, time_sec, obj_ld, eye_obj, light, fog),
                fetch_vert(layout, verts, i1, mat, &mvp, &smvp, alpha, time_sec, obj_ld, eye_obj, light, fog),
                fetch_vert(layout, verts, i2, mat, &mvp, &smvp, alpha, time_sec, obj_ld, eye_obj, light, fog)
            };
            SoftVert clipped[6];
            int nt = clip_near(in_tri, clipped);
            for (int t = 0; t < nt; ++t) {
                raster_tri(&clipped[t * 3], mat, fog, shd, has_shadow_map, vx, vy, vw, vh, sx0, sy0, sx1, sy1);
            }
            (*io_tris)++;
        }
    }
}

static void render_shadow_common(VstageVertexLayout layout, VstagePrimitive prim,
                                 const void *verts, uint32_t vcount,
                                 const uint16_t *indices, uint32_t icount,
                                 const VstageMat34 *model, const VstageMat44 *shadow_vp,
                                 float alpha) {
    VstageMat44 smvp = vstage_mat44_mul_mat34(shadow_vp, model);
    uint32_t n = indices ? icount : vcount;
    uint32_t step = (prim == VSTAGE_PRIM_TRIANGLE_STRIP) ? 1u : 3u;
    for (uint32_t k = 0; k + 2u < n; k += step) {
        uint32_t i0 = indices ? indices[k]     : k;
        uint32_t i1 = indices ? indices[k + 1] : (k + 1u);
        uint32_t i2 = indices ? indices[k + 2] : (k + 2u);
        float p0[3], p1[3], p2[3];
        fetch_pos(layout, verts, i0, alpha, p0);
        fetch_pos(layout, verts, i1, alpha, p1);
        fetch_pos(layout, verts, i2, alpha, p2);
        raster_shadow_tri(p0, p1, p2, &smvp);
    }
}

VstageResult vstage_backend_submit_step(const VstageStepSlot *slot,
                                        float alpha,
                                        VstageStats *io_stats) {
    if (!g_host.initialized) return VSTAGE_ERR_NOT_INIT;

    double t0 = now_ms();

    /* Pre-scan for shadow config and post config (TBDR pass scheduling) */
    VstageShadowConfig shd;
    vstage_shadow_defaults(&shd);
    VstagePostParams post;
    vstage_post_defaults(&post);
    bool has_caster = false;

    for (uint32_t i = 0; i < slot->entry_count; ++i) {
        const VstageEntry *e = &slot->entries[i];
        if (e->type == VSTAGE_ENT_SHADOW) shd = e->u.shadow.shadow;
        else if (e->type == VSTAGE_ENT_POST) post = e->u.post.post;
        else if (e->type == VSTAGE_ENT_DRAW && (e->u.draw.mat.flags & VSTAGE_MAT_FLAG_CAST_SHADOW)) {
            has_caster = true;
        } else if (e->type == VSTAGE_ENT_MESH && e->u.mesh.mesh) {
            for (uint32_t m = 0; m < e->u.mesh.material_count; ++m) {
                if (e->u.mesh.materials[m].flags & VSTAGE_MAT_FLAG_CAST_SHADOW) has_caster = true;
            }
        }
    }

    uint32_t shadow_draws = 0u;
    VstageMat44 shadow_vp = vstage_mat44_identity();
    bool has_shadow_map = shd.enabled && has_caster;

    /* Pass 1 (Pre-Main): Software 512x512 Depth Shadow Map */
    if (has_shadow_map) {
        shadow_vp = vstage_shadow_calc_vp(&shd);
        for (size_t k = 0; k < (size_t)HOST_SHADOW_SIZE * HOST_SHADOW_SIZE; ++k) {
            g_host.shadow_buf[k] = 1.0f;
        }
        for (uint32_t i = 0; i < slot->entry_count; ++i) {
            const VstageEntry *e = &slot->entries[i];
            if (e->type == VSTAGE_ENT_DRAW && (e->u.draw.mat.flags & VSTAGE_MAT_FLAG_CAST_SHADOW)) {
                for (uint16_t p = 0; p < e->u.draw.pose_count; ++p) {
                    const VstageMat34 *mb = e->u.draw.pose_before ? &e->u.draw.pose_before[p] : NULL;
                    VstageMat34 model = vstage_mat34_lerp_safe(mb, &e->u.draw.pose_now[p], alpha);
                    render_shadow_common(e->u.draw.layout, e->u.draw.prim,
                                         e->u.draw.vertices, e->u.draw.vertex_count,
                                         e->u.draw.indices, e->u.draw.index_count,
                                         &model, &shadow_vp, alpha);
                    shadow_draws++;
                }
            } else if (e->type == VSTAGE_ENT_MESH && e->u.mesh.mesh && e->u.mesh.mesh->cpu_verts) {
                const VstageMesh *m = e->u.mesh.mesh;
                for (uint16_t p = 0; p < e->u.mesh.pose_count; ++p) {
                    const VstageMat34 *mb = e->u.mesh.pose_before ? &e->u.mesh.pose_before[p] : NULL;
                    VstageMat34 model = vstage_mat34_lerp_safe(mb, &e->u.mesh.pose_now[p], alpha);
                    for (uint32_t s = 0; s < m->submesh_count; ++s) {
                        const VstageMeshSubmesh *sm = &m->submeshes[s];
                        uint32_t ms = sm->material_slot;
                        if (ms >= e->u.mesh.material_count) ms = e->u.mesh.material_count - 1u;
                        if (!(e->u.mesh.materials[ms].flags & VSTAGE_MAT_FLAG_CAST_SHADOW)) continue;
                        render_shadow_common(VSTAGE_VTX_LIT, VSTAGE_PRIM_TRIANGLES,
                                             m->cpu_verts, m->vertex_count,
                                             m->cpu_indices + sm->index_start, sm->index_count,
                                             &model, &shadow_vp, alpha);
                        shadow_draws++;
                    }
                }
            }
        }
    }

    /* Pass 2 (Main Scene) */
    int32_t vx = 0, vy = 0, vw = (int32_t)g_host.width, vh = (int32_t)g_host.height;
    int32_t sx0 = 0, sy0 = 0, sx1 = (int32_t)g_host.width, sy1 = (int32_t)g_host.height;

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

    uint32_t submitted = 0u, culled = 0u, triangles = 0u;

    for (uint32_t i = 0; i < slot->entry_count; ++i) {
        const VstageEntry *e = &slot->entries[i];
        switch (e->type) {
            case VSTAGE_ENT_VIEWPORT:
                vx = e->u.rect.x; vy = e->u.rect.y; vw = e->u.rect.w; vh = e->u.rect.h;
                break;
            case VSTAGE_ENT_SCISSOR:
                sx0 = e->u.rect.x; sy0 = e->u.rect.y;
                sx1 = e->u.rect.x + e->u.rect.w; sy1 = e->u.rect.y + e->u.rect.h;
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
                        size_t pidx = (size_t)y * g_host.width + (size_t)x;
                        g_host.color_buf[pidx * 4u + 0u] = cr;
                        g_host.color_buf[pidx * 4u + 1u] = cg;
                        g_host.color_buf[pidx * 4u + 2u] = cb;
                        g_host.color_buf[pidx * 4u + 3u] = ca;
                        g_host.depth_buf[pidx] = cd;
                    }
                }
                break;
            }
            case VSTAGE_ENT_TIME:
                time_sec = e->u.time.seconds;
                break;
            case VSTAGE_ENT_CAMERA:
                proj = e->u.camera.proj;
                view = e->u.camera.has_before
                     ? vstage_mat34_lerp_safe(&e->u.camera.view_before, &e->u.camera.view_now, alpha)
                     : e->u.camera.view_now;
                cam_world = vstage_camera_world_pos(&view);
                vp = vstage_mat44_mul_mat34(&proj, &view);
                vstage_frustum_from_mat44(&vp, frustum);
                break;
            case VSTAGE_ENT_LIGHT:
                light = e->u.light.light;
                break;
            case VSTAGE_ENT_FOG:
                fog = e->u.fog.fog;
                break;
            case VSTAGE_ENT_SHADOW:
            case VSTAGE_ENT_POST:
                break;
            case VSTAGE_ENT_DRAW:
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
                    submitted++;
                    render_draw_common(e->u.draw.layout, e->u.draw.prim,
                                       e->u.draw.vertices, e->u.draw.vertex_count,
                                       e->u.draw.indices, e->u.draw.index_count,
                                       &e->u.draw.mat, &model, &view, &proj,
                                       &shadow_vp, &shd, has_shadow_map, &light, &fog,
                                       cam_world, alpha, time_sec, e->u.draw.pose_flags,
                                       vx, vy, vw, vh, sx0, sy0, sx1, sy1, &triangles);
                }
                break;
            case VSTAGE_ENT_MESH: {
                const VstageMesh *m = e->u.mesh.mesh;
                if (!m || !m->cpu_verts || !m->cpu_indices) break;
                for (uint16_t p = 0; p < e->u.mesh.pose_count; ++p) {
                    const VstageMat34 *mb = e->u.mesh.pose_before ? &e->u.mesh.pose_before[p] : NULL;
                    VstageMat34 model = vstage_mat34_lerp_safe(mb, &e->u.mesh.pose_now[p], alpha);
                    float max_sc = vstage_mat34_max_scale(&model);
                    for (uint32_t s = 0; s < m->submesh_count; ++s) {
                        const VstageMeshSubmesh *sm = &m->submeshes[s];
                        uint32_t ms = sm->material_slot;
                        if (ms >= e->u.mesh.material_count) ms = e->u.mesh.material_count - 1u;
                        if (!(e->u.mesh.pose_flags & VSTAGE_POSE_FLAG_EYE_SPACE)) {
                            float wx, wy, wz;
                            vstage_mat34_transform_point(&model, sm->bounds_cx, sm->bounds_cy, sm->bounds_cz, &wx, &wy, &wz);
                            if (!vstage_frustum_test_sphere((const float (*)[4])frustum, wx, wy, wz, sm->bounds_radius * max_sc)) {
                                culled++;
                                continue;
                            }
                        }
                        submitted++;
                        render_draw_common(VSTAGE_VTX_LIT, VSTAGE_PRIM_TRIANGLES,
                                           m->cpu_verts, m->vertex_count,
                                           m->cpu_indices + sm->index_start, sm->index_count,
                                           &e->u.mesh.materials[ms], &model, &view, &proj,
                                           &shadow_vp, &shd, has_shadow_map, &light, &fog,
                                           cam_world, alpha, time_sec, e->u.mesh.pose_flags,
                                           vx, vy, vw, vh, sx0, sy0, sx1, sy1, &triangles);
                    }
                }
                break;
            }
        }
    }

    /* Pass 3 (Post-Main): Quarter-res Bloom, Depth AO, DoF, Mist, Exposure/Tonemap */
    apply_host_post_fx(&post);

    if (io_stats) {
        io_stats->draws_submitted = submitted;
        io_stats->draws_culled    = culled;
        io_stats->shadow_draws    = shadow_draws;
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
