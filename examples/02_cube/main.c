/* SPDX-License-Identifier: MIT */
/* Example 02: Lit textured cube with 30->60 FPS pose interpolation and frustum culling. */
#include <vitastage/vitastage.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#ifndef VITASTAGE_HOST_ONLY
#include <psp2/ctrl.h>
#include <psp2/kernel/processmgr.h>
#endif

static const VstageLitVertex kCubeVerts[24] = {
    /* +Z front */
    { -1.0f,  1.0f,  1.0f,  0.0f,  0.0f,  1.0f, 0.0f, 0.0f, 255, 255, 255, 255 },
    { -1.0f, -1.0f,  1.0f,  0.0f,  0.0f,  1.0f, 0.0f, 1.0f, 255, 255, 255, 255 },
    {  1.0f, -1.0f,  1.0f,  0.0f,  0.0f,  1.0f, 1.0f, 1.0f, 255, 255, 255, 255 },
    {  1.0f,  1.0f,  1.0f,  0.0f,  0.0f,  1.0f, 1.0f, 0.0f, 255, 255, 255, 255 },
    /* -Z back */
    {  1.0f,  1.0f, -1.0f,  0.0f,  0.0f, -1.0f, 0.0f, 0.0f, 255, 255, 255, 255 },
    {  1.0f, -1.0f, -1.0f,  0.0f,  0.0f, -1.0f, 0.0f, 1.0f, 255, 255, 255, 255 },
    { -1.0f, -1.0f, -1.0f,  0.0f,  0.0f, -1.0f, 1.0f, 1.0f, 255, 255, 255, 255 },
    { -1.0f,  1.0f, -1.0f,  0.0f,  0.0f, -1.0f, 1.0f, 0.0f, 255, 255, 255, 255 },
    /* +X right */
    {  1.0f,  1.0f,  1.0f,  1.0f,  0.0f,  0.0f, 0.0f, 0.0f, 255, 255, 255, 255 },
    {  1.0f, -1.0f,  1.0f,  1.0f,  0.0f,  0.0f, 0.0f, 1.0f, 255, 255, 255, 255 },
    {  1.0f, -1.0f, -1.0f,  1.0f,  0.0f,  0.0f, 1.0f, 1.0f, 255, 255, 255, 255 },
    {  1.0f,  1.0f, -1.0f,  1.0f,  0.0f,  0.0f, 1.0f, 0.0f, 255, 255, 255, 255 },
    /* -X left */
    { -1.0f,  1.0f, -1.0f, -1.0f,  0.0f,  0.0f, 0.0f, 0.0f, 255, 255, 255, 255 },
    { -1.0f, -1.0f, -1.0f, -1.0f,  0.0f,  0.0f, 0.0f, 1.0f, 255, 255, 255, 255 },
    { -1.0f, -1.0f,  1.0f, -1.0f,  0.0f,  0.0f, 1.0f, 1.0f, 255, 255, 255, 255 },
    { -1.0f,  1.0f,  1.0f, -1.0f,  0.0f,  0.0f, 1.0f, 0.0f, 255, 255, 255, 255 },
    /* +Y top */
    { -1.0f,  1.0f, -1.0f,  0.0f,  1.0f,  0.0f, 0.0f, 0.0f, 255, 255, 255, 255 },
    { -1.0f,  1.0f,  1.0f,  0.0f,  1.0f,  0.0f, 0.0f, 1.0f, 255, 255, 255, 255 },
    {  1.0f,  1.0f,  1.0f,  0.0f,  1.0f,  0.0f, 1.0f, 1.0f, 255, 255, 255, 255 },
    {  1.0f,  1.0f, -1.0f,  0.0f,  1.0f,  0.0f, 1.0f, 0.0f, 255, 255, 255, 255 },
    /* -Y bottom */
    { -1.0f, -1.0f,  1.0f,  0.0f, -1.0f,  0.0f, 0.0f, 0.0f, 255, 255, 255, 255 },
    { -1.0f, -1.0f, -1.0f,  0.0f, -1.0f,  0.0f, 0.0f, 1.0f, 255, 255, 255, 255 },
    {  1.0f, -1.0f, -1.0f,  0.0f, -1.0f,  0.0f, 1.0f, 1.0f, 255, 255, 255, 255 },
    {  1.0f, -1.0f,  1.0f,  0.0f, -1.0f,  0.0f, 1.0f, 0.0f, 255, 255, 255, 255 },
};

static const uint16_t kCubeIndices[36] = {
     0,  1,  2,   0,  2,  3,
     4,  5,  6,   4,  6,  7,
     8,  9, 10,   8, 10, 11,
    12, 13, 14,  12, 14, 15,
    16, 17, 18,  16, 18, 19,
    20, 21, 22,  20, 22, 23
};

static VstageTexture *make_checker_texture(void) {
    uint8_t pixels[64 * 64 * 4];
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            int cx = x / 8;
            int cy = y / 8;
            int border = (x < 2 || x >= 62 || y < 2 || y >= 62);
            int odd = (cx + cy) & 1;
            uint8_t *p = &pixels[(y * 64 + x) * 4];
            if (border) {
                p[0] = 242; p[1] = 196; p[2] = 92;  p[3] = 255;
            } else if (odd) {
                p[0] = 64;  p[1] = 156; p[2] = 232; p[3] = 255;
            } else {
                p[0] = 236; p[1] = 242; p[2] = 250; p[3] = 255;
            }
        }
    }
    return vstage_texture_create_rgba8(64u, 64u, pixels, VSTAGE_FILTER_LINEAR, VSTAGE_WRAP_REPEAT);
}

static VstageMat34 cube_pose_at(uint32_t tick) {
    float ay = (float)tick * 0.08f;
    float ax = (float)tick * 0.045f;
    VstageMat34 ry = vstage_mat34_rotate_y(ay);
    VstageMat34 rx = vstage_mat34_rotate_x(ax);
    return vstage_mat34_mul(&ry, &rx);
}

int main(int argc, char **argv) {
    VstageConfig cfg;
    vstage_config_defaults(&cfg);
    cfg.cadence = VSTAGE_CADENCE_30_TO_60;
    if (vstage_init(&cfg) != VSTAGE_OK) {
        return 1;
    }

    VstageTexture *tex = make_checker_texture();
    if (!tex) {
        vstage_shutdown();
        return 2;
    }

    VstageMaterial mat;
    vstage_material_defaults(&mat);
    mat.shader = VSTAGE_SHADER_LIT_TEX;
    mat.blend  = VSTAGE_BLEND_OPAQUE;
    mat.depth  = VSTAGE_DEPTH_LESS_WRITE;
    mat.cull   = VSTAGE_CULL_BACK;
    mat.tex0   = tex;

    VstageMat44 proj = vstage_mat44_perspective(
        50.0f * (3.14159265f / 180.0f),
        (float)cfg.width / (float)cfg.height,
        0.2f, 50.0f
    );
    VstageMat34 view = vstage_mat34_look_at(
        (VstageVec3){ 0.0f, 1.4f, 4.4f },
        (VstageVec3){ 0.0f, 0.0f, 0.0f },
        (VstageVec3){ 0.0f, 1.0f, 0.0f }
    );
    VstageLight light = {
        { 0.45f, 0.78f, 0.43f },
        { 0.92f, 0.90f, 0.85f },
        { 0.22f, 0.26f, 0.34f }
    };
    VstageBounds cube_bounds = { 0.0f, 0.0f, 0.0f, 1.75f };

#ifdef VITASTAGE_HOST_ONLY
    const char *out_mid = (argc > 1) ? argv[1] : "cube_mid.png";
    const char *out_now = (argc > 2) ? argv[2] : "cube_now.png";

    VstageMat34 prev = cube_pose_at(11u);
    VstageMat34 curr = cube_pose_at(12u);
    VstagePose p = { &curr, &prev, 1u, 0u };

    vstage_begin_step(12u);
    vstage_clear(0x13192BFFu, 1.0f, 0u);
    vstage_camera(&proj, &view, NULL);
    vstage_light(&light);
    vstage_draw_batch(&mat, &p, VSTAGE_PRIM_TRIANGLES, VSTAGE_VTX_LIT,
                      kCubeVerts, 24u, kCubeIndices, 36u, &cube_bounds);
    vstage_end_step();

    vstage_render_subframe(0.5f);
    vstage_host_save_png(out_mid);
    vstage_render_subframe(1.0f);
    vstage_host_save_png(out_now);

    VstageStats st;
    vstage_get_stats(&st);
    printf("Saved %s & %s (draws=%u culled=%u tris=%u build=%.2f ms)\n",
           out_mid, out_now, st.draws_submitted, st.draws_culled, st.triangles, st.worker_build_ms);
#else
    SceCtrlData pad;
    uint32_t prev_buttons = 0u;
    bool paused = false;
    uint32_t tick = 1u;
    VstageMat34 prev_pose = cube_pose_at(0u);

    for (;;) {
        sceCtrlPeekBufferPositive(0, &pad, 1);
        if (pad.buttons & SCE_CTRL_START) break;
        if ((pad.buttons & SCE_CTRL_CROSS) && !(prev_buttons & SCE_CTRL_CROSS)) {
            paused = !paused;
        }
        prev_buttons = pad.buttons;

        VstageMat34 now_pose = cube_pose_at(tick);
        VstagePose p = { &now_pose, paused ? NULL : &prev_pose, 1u, 0u };

        vstage_begin_step((uint64_t)tick);
        vstage_clear(0x13192BFFu, 1.0f, 0u);
        vstage_camera(&proj, &view, NULL);
        vstage_light(&light);
        vstage_draw_batch(&mat, &p, VSTAGE_PRIM_TRIANGLES, VSTAGE_VTX_LIT,
                          kCubeVerts, 24u, kCubeIndices, 36u, &cube_bounds);
        vstage_end_step();

        prev_pose = now_pose;
        if (!paused) tick++;
    }
#endif

    vstage_texture_destroy(tex);
    vstage_shutdown();
#ifndef VITASTAGE_HOST_ONLY
    sceKernelExitProcess(0);
#endif
    return 0;
}
