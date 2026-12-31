/* SPDX-License-Identifier: MIT */
#include "vstage_internal.h"

#include <math.h>
#include <string.h>

#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#define VSTAGE_HAS_NEON 1
#else
#define VSTAGE_HAS_NEON 0
#endif

size_t vstage_vertex_stride(VstageVertexLayout layout) {
    switch (layout) {
        case VSTAGE_VTX_PLAIN:  return sizeof(VstagePlainVertex);
        case VSTAGE_VTX_TEX:    return sizeof(VstageVertex);
        case VSTAGE_VTX_MOVING: return sizeof(VstageMovingVertex);
        case VSTAGE_VTX_LIT:    return sizeof(VstageLitVertex);
        default:                return 0u;
    }
}

VstageMat34 vstage_mat34_identity(void) {
    VstageMat34 r;
    memset(&r, 0, sizeof(r));
    r.m[0][0] = 1.0f;
    r.m[1][1] = 1.0f;
    r.m[2][2] = 1.0f;
    return r;
}

VstageMat34 vstage_mat34_translate(float x, float y, float z) {
    VstageMat34 r = vstage_mat34_identity();
    r.m[0][3] = x;
    r.m[1][3] = y;
    r.m[2][3] = z;
    return r;
}

VstageMat34 vstage_mat34_rotate_x(float rad) {
    VstageMat34 r = vstage_mat34_identity();
    float c = cosf(rad);
    float s = sinf(rad);
    r.m[1][1] = c;  r.m[1][2] = -s;
    r.m[2][1] = s;  r.m[2][2] =  c;
    return r;
}

VstageMat34 vstage_mat34_rotate_y(float rad) {
    VstageMat34 r = vstage_mat34_identity();
    float c = cosf(rad);
    float s = sinf(rad);
    r.m[0][0] =  c; r.m[0][2] = s;
    r.m[2][0] = -s; r.m[2][2] = c;
    return r;
}

VstageMat34 vstage_mat34_rotate_z(float rad) {
    VstageMat34 r = vstage_mat34_identity();
    float c = cosf(rad);
    float s = sinf(rad);
    r.m[0][0] = c; r.m[0][1] = -s;
    r.m[1][0] = s; r.m[1][1] =  c;
    return r;
}

VstageMat34 vstage_mat34_scale(float sx, float sy, float sz) {
    VstageMat34 r;
    memset(&r, 0, sizeof(r));
    r.m[0][0] = sx;
    r.m[1][1] = sy;
    r.m[2][2] = sz;
    return r;
}

VstageMat34 vstage_mat34_mul(const VstageMat34 *a, const VstageMat34 *b) {
    VstageMat34 r;
#if VSTAGE_HAS_NEON
    float32x4_t b0 = vld1q_f32(&b->m[0][0]);
    float32x4_t b1 = vld1q_f32(&b->m[1][0]);
    float32x4_t b2 = vld1q_f32(&b->m[2][0]);
    for (int i = 0; i < 3; ++i) {
        float32x4_t row = vmulq_n_f32(b0, a->m[i][0]);
        row = vmlaq_n_f32(row, b1, a->m[i][1]);
        row = vmlaq_n_f32(row, b2, a->m[i][2]);
        float32x4_t tr = { 0.0f, 0.0f, 0.0f, a->m[i][3] };
        row = vaddq_f32(row, tr);
        vst1q_f32(&r.m[i][0], row);
    }
#else
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            r.m[i][j] = a->m[i][0] * b->m[0][j]
                      + a->m[i][1] * b->m[1][j]
                      + a->m[i][2] * b->m[2][j];
        }
        r.m[i][3] = a->m[i][0] * b->m[0][3]
                  + a->m[i][1] * b->m[1][3]
                  + a->m[i][2] * b->m[2][3]
                  + a->m[i][3];
    }
#endif
    return r;
}

VstageMat34 vstage_mat34_look_at(VstageVec3 eye, VstageVec3 target, VstageVec3 up) {
    float fx = target.x - eye.x;
    float fy = target.y - eye.y;
    float fz = target.z - eye.z;
    float fl = sqrtf(fx * fx + fy * fy + fz * fz);
    if (fl > 1e-6f) { fx /= fl; fy /= fl; fz /= fl; }
    else { fx = 0.0f; fy = 0.0f; fz = -1.0f; }

    /* right = normalize(cross(f, up)) */
    float rx = fy * up.z - fz * up.y;
    float ry = fz * up.x - fx * up.z;
    float rz = fx * up.y - fy * up.x;
    float rl = sqrtf(rx * rx + ry * ry + rz * rz);
    if (rl > 1e-6f) { rx /= rl; ry /= rl; rz /= rl; }
    else { rx = 1.0f; ry = 0.0f; rz = 0.0f; }

    /* true up = cross(r, f) */
    float ux = ry * fz - rz * fy;
    float uy = rz * fx - rx * fz;
    float uz = rx * fy - ry * fx;

    VstageMat34 m;
    m.m[0][0] =  rx; m.m[0][1] =  ry; m.m[0][2] =  rz; m.m[0][3] = -(rx * eye.x + ry * eye.y + rz * eye.z);
    m.m[1][0] =  ux; m.m[1][1] =  uy; m.m[1][2] =  uz; m.m[1][3] = -(ux * eye.x + uy * eye.y + uz * eye.z);
    m.m[2][0] = -fx; m.m[2][1] = -fy; m.m[2][2] = -fz; m.m[2][3] =  (fx * eye.x + fy * eye.y + fz * eye.z);
    return m;
}

VstageMat34 vstage_mat34_lerp_safe(const VstageMat34 *before,
                                   const VstageMat34 *now,
                                   float alpha) {
    if (!now) return vstage_mat34_identity();
    if (!before || alpha >= 0.999f) return *now;
    if (alpha <= 0.001f) return *before;

    float inv_a = 1.0f - alpha;
    VstageMat34 out;

    /* Interpolate each basis column with rotation-cut guard & scale preservation */
    for (int col = 0; col < 3; ++col) {
        float bx = before->m[0][col], by = before->m[1][col], bz = before->m[2][col];
        float nx = now->m[0][col],    ny = now->m[1][col],    nz = now->m[2][col];
        float bl2 = bx * bx + by * by + bz * bz;
        float nl2 = nx * nx + ny * ny + nz * nz;
        if (bl2 < 1e-8f || nl2 < 1e-8f) {
            return *now;
        }
        float bl = sqrtf(bl2);
        float nl = sqrtf(nl2);
        float dot = (bx * nx + by * ny + bz * nz) / (bl * nl);
        /* Snap cleanly on camera cuts / fast flips (> ~60 degrees per step) */
        if (dot < 0.5f) {
            return *now;
        }
        float ix = bx * inv_a + nx * alpha;
        float iy = by * inv_a + ny * alpha;
        float iz = bz * inv_a + nz * alpha;
        float il = sqrtf(ix * ix + iy * iy + iz * iz);
        float target_len = bl * inv_a + nl * alpha;
        if (il > 1e-6f) {
            float k = target_len / il;
            ix *= k; iy *= k; iz *= k;
        }
        out.m[0][col] = ix;
        out.m[1][col] = iy;
        out.m[2][col] = iz;
    }

    for (int row = 0; row < 3; ++row) {
        out.m[row][3] = before->m[row][3] * inv_a + now->m[row][3] * alpha;
    }
    return out;
}

VstageMat44 vstage_mat44_identity(void) {
    VstageMat44 r;
    memset(&r, 0, sizeof(r));
    r.m[0][0] = 1.0f;
    r.m[1][1] = 1.0f;
    r.m[2][2] = 1.0f;
    r.m[3][3] = 1.0f;
    return r;
}

VstageMat44 vstage_mat44_perspective(float fov_y_rad, float aspect, float near_z, float far_z) {
    VstageMat44 r;
    memset(&r, 0, sizeof(r));
    float f = 1.0f / tanf(fov_y_rad * 0.5f);
    float inv_span = 1.0f / (far_z - near_z);
    r.m[0][0] = f / aspect;
    r.m[1][1] = f;
    r.m[2][2] = -far_z * inv_span;
    r.m[2][3] = -(far_z * near_z) * inv_span;
    r.m[3][2] = -1.0f;
    return r;
}

VstageMat44 vstage_mat44_ortho(float left, float right, float bottom, float top,
                               float near_z, float far_z) {
    VstageMat44 r;
    memset(&r, 0, sizeof(r));
    float rl = right - left;
    float tb = top - bottom;
    float fn = far_z - near_z;
    r.m[0][0] =  2.0f / rl;
    r.m[0][3] = -(right + left) / rl;
    r.m[1][1] =  2.0f / tb;
    r.m[1][3] = -(top + bottom) / tb;
    r.m[2][2] = -1.0f / fn;
    r.m[2][3] = -near_z / fn;
    r.m[3][3] =  1.0f;
    return r;
}

VstageMat44 vstage_mat44_mul_mat34(const VstageMat44 *proj, const VstageMat34 *mv) {
    VstageMat44 r;
#if VSTAGE_HAS_NEON
    float32x4_t m0 = vld1q_f32(&mv->m[0][0]);
    float32x4_t m1 = vld1q_f32(&mv->m[1][0]);
    float32x4_t m2 = vld1q_f32(&mv->m[2][0]);
    for (int i = 0; i < 4; ++i) {
        float32x4_t row = vmulq_n_f32(m0, proj->m[i][0]);
        row = vmlaq_n_f32(row, m1, proj->m[i][1]);
        row = vmlaq_n_f32(row, m2, proj->m[i][2]);
        float32x4_t tr = { 0.0f, 0.0f, 0.0f, proj->m[i][3] };
        row = vaddq_f32(row, tr);
        vst1q_f32(&r.m[i][0], row);
    }
#else
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 3; ++j) {
            r.m[i][j] = proj->m[i][0] * mv->m[0][j]
                      + proj->m[i][1] * mv->m[1][j]
                      + proj->m[i][2] * mv->m[2][j];
        }
        r.m[i][3] = proj->m[i][0] * mv->m[0][3]
                  + proj->m[i][1] * mv->m[1][3]
                  + proj->m[i][2] * mv->m[2][3]
                  + proj->m[i][3];
    }
#endif
    return r;
}

VstageMovement vstage_movement(float dx, float dy, float dz) {
    VstageMovement m = {0, 0, 0, 0};
    if (fabsf(dx) >= VSTAGE_MAX_MOVEMENT ||
        fabsf(dy) >= VSTAGE_MAX_MOVEMENT ||
        fabsf(dz) >= VSTAGE_MAX_MOVEMENT) {
        return m;
    }
    m.x = (int16_t)lrintf(dx * VSTAGE_MOVEMENT_SCALE);
    m.y = (int16_t)lrintf(dy * VSTAGE_MOVEMENT_SCALE);
    m.z = (int16_t)lrintf(dz * VSTAGE_MOVEMENT_SCALE);
    return m;
}

static void normalize_plane(float p[4]) {
    float len = sqrtf(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
    if (len > 1e-6f) {
        float inv = 1.0f / len;
        p[0] *= inv; p[1] *= inv; p[2] *= inv; p[3] *= inv;
    }
}

void vstage_frustum_from_mat44(const VstageMat44 *vp, float out_planes[6][4]) {
    for (int i = 0; i < 4; ++i) {
        out_planes[0][i] = vp->m[3][i] + vp->m[0][i]; /* Left */
        out_planes[1][i] = vp->m[3][i] - vp->m[0][i]; /* Right */
        out_planes[2][i] = vp->m[3][i] + vp->m[1][i]; /* Bottom */
        out_planes[3][i] = vp->m[3][i] - vp->m[1][i]; /* Top */
        out_planes[4][i] = vp->m[2][i];               /* Near (z_clip >= 0) */
        out_planes[5][i] = vp->m[3][i] - vp->m[2][i]; /* Far  (z_clip <= w_clip) */
    }
    for (int p = 0; p < 6; ++p) {
        normalize_plane(out_planes[p]);
    }
}

bool vstage_frustum_test_sphere(const float planes[6][4],
                                float cx, float cy, float cz, float radius) {
#if VSTAGE_HAS_NEON
    /* Test planes 0..3 (Left/Right/Bottom/Top) simultaneously in one SIMD pass */
    float32x4x4_t p03 = vld4q_f32(&planes[0][0]);
    float32x4_t d = vmlaq_n_f32(p03.val[3], p03.val[0], cx);
    d = vmlaq_n_f32(d, p03.val[1], cy);
    d = vmlaq_n_f32(d, p03.val[2], cz);
    uint32x4_t out = vcltq_f32(d, vdupq_n_f32(-radius));
    uint64x2_t out64 = vreinterpretq_u64_u32(out);
    if ((vgetq_lane_u64(out64, 0) | vgetq_lane_u64(out64, 1)) != 0u) {
        return false;
    }
    for (int p = 4; p < 6; ++p) {
        float dist = planes[p][0] * cx + planes[p][1] * cy + planes[p][2] * cz + planes[p][3];
        if (dist < -radius) return false;
    }
    return true;
#else
    for (int p = 0; p < 6; ++p) {
        float dist = planes[p][0] * cx + planes[p][1] * cy + planes[p][2] * cz + planes[p][3];
        if (dist < -radius) {
            return false;
        }
    }
    return true;
#endif
}

float vstage_mat34_max_scale(const VstageMat34 *m) {
    float max_s2 = 0.0f;
    for (int c = 0; c < 3; ++c) {
        float s2 = m->m[0][c] * m->m[0][c] + m->m[1][c] * m->m[1][c] + m->m[2][c] * m->m[2][c];
        if (s2 > max_s2) max_s2 = s2;
    }
    return sqrtf(max_s2);
}

void vstage_mat34_transform_point(const VstageMat34 *m,
                                  float x, float y, float z,
                                  float *ox, float *oy, float *oz) {
    *ox = m->m[0][0] * x + m->m[0][1] * y + m->m[0][2] * z + m->m[0][3];
    *oy = m->m[1][0] * x + m->m[1][1] * y + m->m[1][2] * z + m->m[1][3];
    *oz = m->m[2][0] * x + m->m[2][1] * y + m->m[2][2] * z + m->m[2][3];
}

void vstage_mat34_transform_dir(const VstageMat34 *m,
                                float x, float y, float z,
                                float *ox, float *oy, float *oz) {
    *ox = m->m[0][0] * x + m->m[0][1] * y + m->m[0][2] * z;
    *oy = m->m[1][0] * x + m->m[1][1] * y + m->m[1][2] * z;
    *oz = m->m[2][0] * x + m->m[2][1] * y + m->m[2][2] * z;
}
