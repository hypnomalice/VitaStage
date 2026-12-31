/* SPDX-License-Identifier: MIT */
/* Example 03: Six materials on a baked .vmsh robot figure (Image, Lit, Tex+Lit, Toon, Metal, Ghost). */
#include <vitastage/hand.hpp>
#include "shapes.h"

#include <cmath>
#include <cstdio>

#ifndef VITASTAGE_HOST_ONLY
#include <psp2/ctrl.h>
#include <psp2/kernel/processmgr.h>
#endif

using namespace vstage::hand;

static VstageMesh *build_robot_mesh() {
    vstage_shapes::MeshBuilder b;
    uint32_t s = b.begin_submesh(0u);
    /* Legs */
    b.add_cylinder(-0.22f, 0.0f, 0.55f, 0.0f, 0.11f, 0.10f, 12, 235, 240, 248);
    b.add_cylinder( 0.22f, 0.0f, 0.55f, 0.0f, 0.11f, 0.10f, 12, 235, 240, 248);
    /* Torso */
    b.add_cylinder( 0.00f, 0.52f, 1.30f, 0.0f, 0.40f, 0.34f, 16, 245, 245, 250);
    /* Shoulders & Arms */
    b.add_sphere(-0.52f, 1.15f, 0.0f, 0.14f, 10, 12, 240, 240, 245);
    b.add_sphere( 0.52f, 1.15f, 0.0f, 0.14f, 10, 12, 240, 240, 245);
    b.add_cylinder(-0.52f, 0.62f, 1.12f, 0.0f, 0.09f, 0.10f, 10, 230, 235, 245);
    b.add_cylinder( 0.52f, 0.62f, 1.12f, 0.0f, 0.09f, 0.10f, 10, 230, 235, 245);
    /* Dome Head + Antenna */
    b.add_sphere(0.0f, 1.56f, 0.0f, 0.30f, 12, 16, 250, 250, 255);
    b.add_cylinder(0.0f, 1.82f, 2.05f, 0.0f, 0.03f, 0.02f, 8, 250, 220, 120);
    b.add_sphere(0.0f, 2.08f, 0.0f, 0.06f, 8, 10, 255, 230, 140);
    b.end_submesh(s);
    return b.build_mesh();
}

static VstageMesh *build_floor_mesh() {
    vstage_shapes::MeshBuilder b;
    uint32_t s = b.begin_submesh(0u);
    b.add_plane_y(0.0f, 0.0f, 0.0f, 7.0f, 5.0f, 10, 8.0f, 210, 216, 228, 255);
    b.end_submesh(s);
    return b.build_mesh();
}

static void render_gallery(uint64_t step_id, float angle, float prev_angle,
                           const VstageMesh *robot, const VstageMesh *floor_mesh,
                           const VstageTexture *checker, const VstageTexture *floor_tex,
                           uint32_t width, uint32_t height) {
    constexpr uint8_t kCastRecv = VSTAGE_MAT_FLAG_CAST_SHADOW | VSTAGE_MAT_FLAG_RECEIVE_SHADOW;

    /* Six distinct materials arranged in two rows of 3 */
    const vstage::Material mats[6] = {
        /* 0: Unlit textured */
        surface(VSTAGE_SHADER_UNLIT_TEX, pixels(VSTAGE_BLEND_OPAQUE, VSTAGE_DEPTH_LESS_WRITE, VSTAGE_CULL_BACK, 128u, VSTAGE_MAT_FLAG_CAST_SHADOW), checker, 0.95f, 0.95f, 1.0f, 1.0f),
        /* 1: Smooth diffuse lit (no texture) */
        surface(VSTAGE_SHADER_LIT_TEX, pixels(VSTAGE_BLEND_OPAQUE, VSTAGE_DEPTH_LESS_WRITE, VSTAGE_CULL_BACK, 128u, kCastRecv), nullptr, 0.94f, 0.45f, 0.32f, 1.0f),
        /* 2: Textured + Lit */
        surface(VSTAGE_SHADER_LIT_TEX, pixels(VSTAGE_BLEND_OPAQUE, VSTAGE_DEPTH_LESS_WRITE, VSTAGE_CULL_BACK, 128u, kCastRecv), checker, 0.95f, 0.95f, 0.95f, 1.0f),
        /* 3: Stepped Toon + Rim */
        with_toon(surface(VSTAGE_SHADER_TOON_TEX, pixels(VSTAGE_BLEND_OPAQUE, VSTAGE_DEPTH_LESS_WRITE, VSTAGE_CULL_BACK, 128u, kCastRecv), nullptr, 0.38f, 0.85f, 0.56f, 1.0f), 3.0f, 0.55f),
        /* 4: Metallic Blinn-Phong Gold */
        with_metal(surface(VSTAGE_SHADER_METAL_TEX, pixels(VSTAGE_BLEND_OPAQUE, VSTAGE_DEPTH_LESS_WRITE, VSTAGE_CULL_BACK, 128u, kCastRecv), nullptr, 0.98f, 0.78f, 0.28f, 1.0f), 32.0f, 1.15f),
        /* 5: Translucent Fresnel Ghost */
        with_ghost(surface(VSTAGE_SHADER_GHOST, pixels(VSTAGE_BLEND_ADDITIVE, VSTAGE_DEPTH_LESS_READ, VSTAGE_CULL_BACK), nullptr, 0.42f, 0.86f, 1.0f, 0.90f), 1.25f)
    };

    const vstage::Material floor_mat = surface(
        VSTAGE_SHADER_LIT_TEX,
        pixels(VSTAGE_BLEND_OPAQUE, VSTAGE_DEPTH_LESS_WRITE, VSTAGE_CULL_BACK, 128u, VSTAGE_MAT_FLAG_RECEIVE_SHADOW),
        floor_tex, 0.86f, 0.88f, 0.94f, 1.0f
    );

    const float pos_x[6] = { -2.4f,  0.0f,  2.4f, -2.4f,  0.0f,  2.4f };
    const float pos_z[6] = { -1.1f, -1.1f, -1.1f,  1.2f,  1.2f,  1.2f };

    vstage::Mat44 proj = vstage_mat44_perspective(
        46.0f * (3.14159265f / 180.0f),
        static_cast<float>(width) / static_cast<float>(height),
        0.2f, 60.0f
    );
    vstage::Mat34 view = vstage_mat34_look_at(
        { 0.0f, 3.6f, 6.2f },
        { 0.0f, 0.9f, 0.0f },
        { 0.0f, 1.0f, 0.0f }
    );
    vstage::Light light = {
        { 0.50f, 0.76f, 0.42f },
        { 0.98f, 0.94f, 0.86f },
        { 0.22f, 0.25f, 0.34f }
    };
    vstage::ShadowConfig shd{};
    vstage_shadow_defaults(&shd);
    shd.enabled      = true;
    shd.light_dir[0] = light.dir[0];
    shd.light_dir[1] = light.dir[1];
    shd.light_dir[2] = light.dir[2];
    shd.ortho_extent = 5.5f;
    shd.strength     = 0.52f;

    vstage::PostParams post{};
    vstage_post_defaults(&post);
    post.bloom_enabled   = true;
    post.bloom_threshold = 0.78f;
    post.bloom_intensity = 0.55f;
    post.ao_enabled      = true;
    post.ao_strength     = 0.42f;

    StepGuard step(step_id);
    if (!step) return;

    vstage_clear(0x141A2EFFu, 1.0f, 0u);
    vstage_camera(&proj, &view, nullptr);
    vstage_light(&light);
    vstage_shadow(&shd);
    vstage_post(&post);

    auto fid = identity();
    (void)draw_mesh(floor_mesh, pose(fid), std::span(&floor_mat, 1u));

    /* Draw opaque robots first (0..4), then translucent ghost (5) last */
    for (int i = 0; i < 6; ++i) {
        auto t = vstage_mat34_translate(pos_x[i], 0.0f, pos_z[i]);
        auto r_now = vstage_mat34_rotate_y(angle + static_cast<float>(i) * 0.35f);
        auto r_prv = vstage_mat34_rotate_y(prev_angle + static_cast<float>(i) * 0.35f);
        auto m_now = vstage_mat34_mul(&t, &r_now);
        auto m_prv = vstage_mat34_mul(&t, &r_prv);
        (void)draw_mesh(robot, pose(m_now, m_prv), std::span(&mats[i], 1u));
    }
}

int main(int argc, char **argv) {
    vstage::Config cfg{};
    vstage_config_defaults(&cfg);
    cfg.cadence = VSTAGE_CADENCE_30_TO_60;
    if (vstage_init(&cfg) != VSTAGE_OK) return 1;

    VstageMesh *robot = build_robot_mesh();
    VstageMesh *floor_mesh = build_floor_mesh();
    VstageTexture *checker   = vstage_shapes::make_checker_tex(238, 242, 248, 66, 138, 214);
    VstageTexture *floor_tex = vstage_shapes::make_checker_tex(54, 62, 82, 74, 84, 108);
    if (!robot || !floor_mesh || !checker || !floor_tex) {
        vstage_shutdown();
        return 2;
    }

#ifdef VITASTAGE_HOST_ONLY
    const char *out_path = (argc > 1) ? argv[1] : "03_materials.png";
    render_gallery(1u, 0.45f, 0.38f, robot, floor_mesh, checker, floor_tex, cfg.width, cfg.height);
    vstage_render_subframe(1.0f);
    vstage_host_save_png(out_path);
    vstage::Stats st{};
    vstage_get_stats(&st);
    std::printf("Saved %s (draws=%u shadow=%u tris=%u build=%.2f ms)\n",
                out_path, st.draws_submitted, st.shadow_draws, st.triangles, st.worker_build_ms);
#else
    SceCtrlData pad{};
    uint32_t prev_btn = 0u;
    bool paused = false;
    float angle = 0.3f, prev_angle = 0.3f;
    uint64_t step_id = 1u;
    for (;;) {
        sceCtrlPeekBufferPositive(0, &pad, 1);
        if (pad.buttons & SCE_CTRL_START) break;
        if ((pad.buttons & SCE_CTRL_CROSS) && !(prev_btn & SCE_CTRL_CROSS)) paused = !paused;
        prev_btn = pad.buttons;

        render_gallery(step_id++, angle, paused ? angle : prev_angle,
                       robot, floor_mesh, checker, floor_tex, cfg.width, cfg.height);
        prev_angle = angle;
        if (!paused) angle += 0.045f;
    }
#endif

    vstage_texture_destroy(floor_tex);
    vstage_texture_destroy(checker);
    vstage_mesh_destroy(floor_mesh);
    vstage_mesh_destroy(robot);
    vstage_shutdown();
#ifndef VITASTAGE_HOST_ONLY
    sceKernelExitProcess(0);
#endif
    return 0;
}
