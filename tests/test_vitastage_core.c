/* SPDX-License-Identifier: MIT */
#include "vitastage/vitastage.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fails = 0;
#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        g_fails++; \
    } \
} while (0)

static void test_cadence_hysteresis(void) {
    VstageCadence c;
    vstage_cadence_init(&c, VSTAGE_CADENCE_AUTO);
    float a[2];
    CHECK(vstage_cadence_subframes(&c, a) == 2u);
    CHECK(fabsf(a[0] - 0.5f) < 1e-5f && fabsf(a[1] - 1.0f) < 1e-5f);

    /* 6 overruns drop AUTO to 30-locked */
    for (int i = 0; i < 6; ++i) {
        vstage_cadence_record_frame(&c, 22.0f, (i % 2) == 0);
    }
    CHECK(c.active_mode == VSTAGE_CADENCE_30_LOCKED);
    CHECK(vstage_cadence_subframes(&c, a) == 1u);

    /* 45 fast frames recover back to 30->60 */
    for (int i = 0; i < 45; ++i) {
        vstage_cadence_record_frame(&c, 9.0f, false);
    }
    CHECK(c.active_mode == VSTAGE_CADENCE_30_TO_60);
    CHECK(vstage_cadence_subframes(&c, a) == 2u);
}

static void test_pose_lerp_and_cut_guard(void) {
    VstageMat34 a = vstage_mat34_translate(0.0f, 0.0f, 0.0f);
    VstageMat34 b = vstage_mat34_translate(10.0f, -4.0f, 2.0f);
    VstageMat34 mid = vstage_mat34_lerp_safe(&a, &b, 0.5f);
    CHECK(fabsf(mid.m[0][3] - 5.0f) < 1e-4f);
    CHECK(fabsf(mid.m[1][3] + 2.0f) < 1e-4f);
    CHECK(fabsf(mid.m[2][3] - 1.0f) < 1e-4f);

    /* 180-degree cut must snap cleanly to `now` instead of collapsing basis to 0 */
    VstageMat34 r0 = vstage_mat34_rotate_y(0.0f);
    VstageMat34 r1 = vstage_mat34_rotate_y(3.14159265f);
    VstageMat34 cut = vstage_mat34_lerp_safe(&r0, &r1, 0.5f);
    CHECK(fabsf(cut.m[0][0] - r1.m[0][0]) < 1e-4f);

    /* Fixed-point movement clamping */
    VstageMovement mv = vstage_movement(1.5f, -0.25f, 0.0f);
    CHECK(mv.x == 48 && mv.y == -8 && mv.z == 0);
    VstageMovement over = vstage_movement(1500.0f, 0.0f, 0.0f);
    CHECK(over.x == 0 && over.y == 0 && over.z == 0);
}

static void test_host_render_culling_and_interpolation(void) {
    VstageConfig cfg;
    vstage_config_defaults(&cfg);
    cfg.width  = 240u;
    cfg.height = 136u;
    cfg.cadence = VSTAGE_CADENCE_60_NATIVE;
    CHECK(vstage_init(&cfg) == VSTAGE_OK);

    /* Create 2x2 checker texture */
    const uint8_t tex_px[16] = {
        255, 255, 255, 255,   40,  40, 220, 255,
         40, 220,  40, 255,  255, 255, 255, 255
    };
    VstageTexture *tex = vstage_texture_create_rgba8(2u, 2u, tex_px, VSTAGE_FILTER_NEAREST, VSTAGE_WRAP_REPEAT);
    CHECK(tex != NULL);

    VstageMaterial mat;
    vstage_material_defaults(&mat);
    mat.shader = VSTAGE_SHADER_UNLIT_TEX;
    mat.depth  = VSTAGE_DEPTH_NONE;
    mat.cull   = VSTAGE_CULL_NONE;
    mat.tex0   = tex;

    VstageMat44 proj = vstage_mat44_perspective(1.0f, 240.0f / 136.0f, 0.1f, 50.0f);
    VstageMat34 view = vstage_mat34_identity();

    /* Step: one visible quad moving from x=-1 to x=+1, plus one off-screen culled quad */
    CHECK(vstage_begin_step(1u) == VSTAGE_OK);
    vstage_clear(0x101526FFu, 1.0f, 0u);
    vstage_camera(&proj, &view, NULL);

    VstageVertex *quad = (VstageVertex *)vstage_step_alloc(sizeof(VstageVertex) * 4u, 16u);
    CHECK(quad != NULL);
    quad[0] = (VstageVertex){ -0.4f,  0.4f, 0.0f, 0.0f, 0.0f, 255, 255, 255, 255 };
    quad[1] = (VstageVertex){ -0.4f, -0.4f, 0.0f, 0.0f, 1.0f, 255, 255, 255, 255 };
    quad[2] = (VstageVertex){  0.4f, -0.4f, 0.0f, 1.0f, 1.0f, 255, 255, 255, 255 };
    quad[3] = (VstageVertex){  0.4f,  0.4f, 0.0f, 1.0f, 0.0f, 255, 255, 255, 255 };
    const uint16_t idx[6] = { 0, 1, 2, 0, 2, 3 };

    VstageMat34 before = vstage_mat34_translate(-1.0f, 0.0f, -3.0f);
    VstageMat34 now    = vstage_mat34_translate( 1.0f, 0.0f, -3.0f);
    VstagePose p_vis = { &now, &before, 1u, 0u };
    VstageBounds b_vis = { 0.0f, 0.0f, 0.0f, 0.75f };
    CHECK(vstage_draw_batch(&mat, &p_vis, VSTAGE_PRIM_TRIANGLES, VSTAGE_VTX_TEX, quad, 4u, idx, 6u, &b_vis) == VSTAGE_OK);

    /* Behind camera -> must be frustum-culled */
    VstageMat34 behind = vstage_mat34_translate(0.0f, 0.0f, 10.0f);
    VstagePose p_culled = { &behind, NULL, 1u, 0u };
    CHECK(vstage_draw_batch(&mat, &p_culled, VSTAGE_PRIM_TRIANGLES, VSTAGE_VTX_TEX, quad, 4u, idx, 6u, &b_vis) == VSTAGE_OK);

    CHECK(vstage_end_step() == VSTAGE_OK);

    VstageStats st;
    vstage_get_stats(&st);
    CHECK(st.draws_recorded == 2u);
    CHECK(st.draws_submitted == 1u);
    CHECK(st.draws_culled == 1u);
    CHECK(st.triangles == 2u);

    /* Render midpoint alpha=0.5 -> quad must land right at screen center (x=0)! */
    CHECK(vstage_render_subframe(0.5f) == VSTAGE_OK);
    uint32_t w = 0u, h = 0u;
    const uint8_t *px = vstage_host_get_rgba8(&w, &h);
    CHECK(px != NULL && w == 240u && h == 136u);
    const uint8_t *center = px + ((h / 2u) * w + (w / 2u)) * 4u;
    /* Must NOT be background color (0x10, 0x15, 0x26) */
    CHECK(!(center[0] == 0x10u && center[1] == 0x15u && center[2] == 0x26u));

    /* Background corner must match clear color */
    CHECK(px[0] == 0x10u && px[1] == 0x15u && px[2] == 0x26u);

    CHECK(vstage_host_save_png("test_core_mid.png") == VSTAGE_OK);

    vstage_texture_destroy(tex);
    vstage_shutdown();
}

int main(void) {
    test_cadence_hysteresis();
    test_pose_lerp_and_cut_guard();
    test_host_render_culling_and_interpolation();
    if (g_fails == 0) {
        printf("VitaStage core host tests: ALL PASSED\n");
        return 0;
    }
    fprintf(stderr, "VitaStage core host tests: %d FAILED\n", g_fails);
    return 1;
}
