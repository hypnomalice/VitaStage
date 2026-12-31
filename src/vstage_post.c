/* SPDX-License-Identifier: MIT */
#include "vstage_internal.h"

#include <math.h>
#include <string.h>

void vstage_fog_defaults(VstageFog *fog) {
    if (!fog) return;
    memset(fog, 0, sizeof(*fog));
    fog->enabled  = false;
    fog->start    = 12.0f;
    fog->end      = 42.0f;
    fog->color[0] = 0.55f;
    fog->color[1] = 0.65f;
    fog->color[2] = 0.78f;
    fog->radial   = false;
}

void vstage_shadow_defaults(VstageShadowConfig *sc) {
    if (!sc) return;
    memset(sc, 0, sizeof(*sc));
    sc->enabled      = false;
    sc->light_dir[0] = 0.45f;
    sc->light_dir[1] = 0.78f;
    sc->light_dir[2] = 0.43f;
    sc->target[0]    = 0.0f;
    sc->target[1]    = 0.0f;
    sc->target[2]    = 0.0f;
    sc->ortho_extent = 7.0f;
    sc->near_z       = 1.0f;
    sc->far_z        = 30.0f;
    sc->bias         = 0.0045f;
    sc->strength     = 0.55f;
}

void vstage_post_defaults(VstagePostParams *pp) {
    if (!pp) return;
    memset(pp, 0, sizeof(*pp));
    pp->bloom_enabled    = false;
    pp->bloom_threshold  = 0.72f;
    pp->bloom_intensity  = 0.65f;
    pp->ao_enabled       = false;
    pp->ao_radius        = 6.0f;
    pp->ao_strength      = 0.55f;
    pp->ao_bias          = 0.002f;
    pp->dof_enabled      = false;
    pp->dof_focus_depth  = 0.78f;
    pp->dof_range        = 0.14f;
    pp->dof_strength     = 0.65f;
    pp->mist_enabled     = false;
    pp->mist_color[0]    = 0.72f;
    pp->mist_color[1]    = 0.80f;
    pp->mist_color[2]    = 0.90f;
    pp->mist_density     = 0.45f;
    pp->mist_height_bias = 0.45f;
    pp->exposure         = 1.0f;
    pp->tonemap          = false;
}

VstageMat44 vstage_shadow_calc_vp(const VstageShadowConfig *sc) {
    if (!sc || !sc->enabled) return vstage_mat44_identity();
    float lx = sc->light_dir[0], ly = sc->light_dir[1], lz = sc->light_dir[2];
    float ll = sqrtf(lx * lx + ly * ly + lz * lz);
    if (ll > 1e-6f) { lx /= ll; ly /= ll; lz /= ll; }
    else { lx = 0.0f; ly = 1.0f; lz = 0.0f; }

    float dist = (sc->far_z - sc->near_z) * 0.5f + sc->near_z;
    VstageVec3 eye = {
        sc->target[0] + lx * dist,
        sc->target[1] + ly * dist,
        sc->target[2] + lz * dist
    };
    VstageVec3 tgt = { sc->target[0], sc->target[1], sc->target[2] };
    VstageVec3 up  = (fabsf(ly) > 0.95f)
                   ? (VstageVec3){ 0.0f, 0.0f, 1.0f }
                   : (VstageVec3){ 0.0f, 1.0f, 0.0f };

    VstageMat34 lview = vstage_mat34_look_at(eye, tgt, up);
    float e = (sc->ortho_extent > 0.1f) ? sc->ortho_extent : 7.0f;
    VstageMat44 lproj = vstage_mat44_ortho(-e, e, -e, e, sc->near_z, sc->far_z);
    return vstage_mat44_mul_mat34(&lproj, &lview);
}

VstageVec3 vstage_camera_world_pos(const VstageMat34 *view) {
    /* For orthonormal view matrix V = [R | t], eye_world = -R^T * t */
    float tx = view->m[0][3], ty = view->m[1][3], tz = view->m[2][3];
    VstageVec3 eye;
    eye.x = -(view->m[0][0] * tx + view->m[1][0] * ty + view->m[2][0] * tz);
    eye.y = -(view->m[0][1] * tx + view->m[1][1] * ty + view->m[2][1] * tz);
    eye.z = -(view->m[0][2] * tx + view->m[1][2] * ty + view->m[2][2] * tz);
    return eye;
}

VstageVec3 vstage_world_to_object_pos(const VstageMat34 *model, VstageVec3 wpos) {
    /* Inverse of rigid/uniform-scale affine matrix M = [R*s | t] */
    float dx = wpos.x - model->m[0][3];
    float dy = wpos.y - model->m[1][3];
    float dz = wpos.z - model->m[2][3];
    float sx2 = model->m[0][0]*model->m[0][0] + model->m[1][0]*model->m[1][0] + model->m[2][0]*model->m[2][0];
    float sy2 = model->m[0][1]*model->m[0][1] + model->m[1][1]*model->m[1][1] + model->m[2][1]*model->m[2][1];
    float sz2 = model->m[0][2]*model->m[0][2] + model->m[1][2]*model->m[1][2] + model->m[2][2]*model->m[2][2];
    VstageVec3 obj;
    obj.x = (sx2 > 1e-8f) ? ((model->m[0][0]*dx + model->m[1][0]*dy + model->m[2][0]*dz) / sx2) : 0.0f;
    obj.y = (sy2 > 1e-8f) ? ((model->m[0][1]*dx + model->m[1][1]*dy + model->m[2][1]*dz) / sy2) : 0.0f;
    obj.z = (sz2 > 1e-8f) ? ((model->m[0][2]*dx + model->m[1][2]*dy + model->m[2][2]*dz) / sz2) : 0.0f;
    return obj;
}
