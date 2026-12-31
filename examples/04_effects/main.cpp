/* SPDX-License-Identifier: MIT */
/* Example 04: "Violet Cay" Interactive TBDR Effects Showcase
 * Demonstrates Shadows, Animated Caustics Water, Toon Lighting, Metallic Beacon,
 * Ghost Spirit, Fog, Quarter-Res Bloom, Depth AO, DoF, and Soft Mist on Vita & PC. */
#include <vitastage/hand.hpp>
#include "shapes.h"

#include <cmath>
#include <cstdio>

#ifndef VITASTAGE_HOST_ONLY
#include <psp2/ctrl.h>
#include <psp2/kernel/processmgr.h>
#endif

using namespace vstage::hand;

struct EffectToggles {
    int  mood; /* 0 = Day, 1 = Dusk, 2 = Moonlit Night */
    bool shadows;
    bool bloom;
    bool ao;
    bool mist_fog;
    bool dof;
};

struct IslandScene {
    VstageMesh    *island_mesh; /* slot 0: sand/grass, 1: cliff rock, 2: lighthouse tower, 3: roof, 4: lantern glow */
    VstageMesh    *sea_mesh;
    VstageMesh    *spirit_mesh;
    VstageTexture *grass_tex;
    VstageTexture *brick_tex;
    VstageTexture *caustics_tex;
};

static IslandScene create_scene() {
    IslandScene s{};
    {
        vstage_shapes::MeshBuilder b;

        /* Slot 0: Island mound & grass crown */
        uint32_t m0 = b.begin_submesh(0u);
        b.add_cylinder(0.0f, -0.3f, 0.35f, 0.0f, 3.6f, 2.7f, 20, 224, 204, 152); /* Sandy shore */
        b.add_cylinder(0.0f,  0.35f, 0.85f, 0.0f, 2.55f, 1.95f, 20, 120, 192, 108); /* Grass plateau */
        b.end_submesh(m0);

        /* Slot 1: Stylized cliff rocks & pier posts */
        uint32_t m1 = b.begin_submesh(1u);
        b.add_box(-1.65f, 0.72f,  0.85f, 0.45f, 0.42f, 0.40f, 146, 152, 164);
        b.add_box( 1.55f, 0.65f, -0.75f, 0.52f, 0.38f, 0.48f, 138, 144, 158);
        b.add_cylinder(-1.1f, 0.80f, 1.45f, -1.0f, 0.16f, 0.08f, 10, 140, 104, 72); /* Tree trunk */
        b.add_sphere(-1.1f, 1.65f, -1.0f, 0.52f, 10, 12, 86, 168, 92);              /* Tree canopy */
        b.end_submesh(m1);

        /* Slot 2: Lighthouse stone tower */
        uint32_t m2 = b.begin_submesh(2u);
        b.add_cylinder(0.25f, 0.80f, 2.85f, -0.15f, 0.62f, 0.42f, 16, 242, 238, 232);
        b.add_cylinder(0.25f, 2.80f, 2.95f, -0.15f, 0.52f, 0.52f, 16, 185, 68, 62); /* Gallery balcony */
        b.end_submesh(m2);

        /* Slot 3: Metallic red roof cap */
        uint32_t m3 = b.begin_submesh(3u);
        b.add_cylinder(0.25f, 3.38f, 3.92f, -0.15f, 0.48f, 0.04f, 16, 212, 58, 56);
        b.add_sphere(0.25f, 3.95f, -0.15f, 0.08f, 8, 10, 245, 206, 98);
        b.end_submesh(m3);

        /* Slot 4: Bright emissive lantern core (triggers quarter-res bloom!) */
        uint32_t m4 = b.begin_submesh(4u);
        b.add_cylinder(0.25f, 2.95f, 3.38f, -0.15f, 0.30f, 0.30f, 14, 255, 246, 188);
        b.end_submesh(m4);

        s.island_mesh = b.build_mesh();
    }

    {
        vstage_shapes::MeshBuilder b;
        uint32_t m = b.begin_submesh(0u);
        b.add_plane_y(0.0f, 0.0f, 0.0f, 26.0f, 26.0f, 16, 18.0f, 68, 152, 212, 224);
        b.end_submesh(m);
        s.sea_mesh = b.build_mesh();
    }

    {
        vstage_shapes::MeshBuilder b;
        uint32_t m = b.begin_submesh(0u);
        b.add_sphere(0.0f, 0.0f, 0.0f, 0.34f, 12, 16, 148, 228, 255);
        b.add_cylinder(0.0f, -0.45f, 0.0f, 0.0f, 0.06f, 0.28f, 12, 120, 210, 255);
        b.end_submesh(m);
        s.spirit_mesh = b.build_mesh();
    }

    s.grass_tex    = vstage_shapes::make_checker_tex(240, 244, 232, 216, 224, 208);
    s.brick_tex    = vstage_shapes::make_checker_tex(248, 244, 238, 224, 88, 78);
    s.caustics_tex = vstage_shapes::make_caustics_tex();
    return s;
}

static void destroy_scene(IslandScene &s) {
    vstage_texture_destroy(s.caustics_tex);
    vstage_texture_destroy(s.brick_tex);
    vstage_texture_destroy(s.grass_tex);
    vstage_mesh_destroy(s.spirit_mesh);
    vstage_mesh_destroy(s.sea_mesh);
    vstage_mesh_destroy(s.island_mesh);
}

static void render_scene(uint64_t step_id, float cam_yaw, float prev_yaw, float time_sec,
                         const IslandScene &sc, const EffectToggles &fx,
                         uint32_t width, uint32_t height) {
    /* Mood palettes: 0=Day, 1=Dusk, 2=Moonlit Night */
    const uint32_t sky_rgba[3] = { 0x5BA3E6FFu, 0xD97852FFu, 0x0E162EFFu };
    const vstage::Light lights[3] = {
        { { 0.52f, 0.76f, 0.39f }, { 1.00f, 0.96f, 0.88f }, { 0.28f, 0.34f, 0.44f } },
        { { 0.82f, 0.34f, 0.46f }, { 1.05f, 0.62f, 0.40f }, { 0.26f, 0.18f, 0.28f } },
        { {-0.45f, 0.72f, 0.52f }, { 0.44f, 0.58f, 0.86f }, { 0.10f, 0.14f, 0.24f } }
    };
    const float fog_cols[3][3] = {
        { 0.56f, 0.74f, 0.92f },
        { 0.82f, 0.48f, 0.38f },
        { 0.08f, 0.12f, 0.24f }
    };
    const float sea_tints[3][3] = {
        { 0.42f, 0.82f, 0.98f },
        { 0.68f, 0.52f, 0.58f },
        { 0.22f, 0.42f, 0.68f }
    };

    int m = fx.mood % 3;
    constexpr uint8_t kCR = VSTAGE_MAT_FLAG_CAST_SHADOW | VSTAGE_MAT_FLAG_RECEIVE_SHADOW;

    const vstage::Material island_mats[5] = {
        /* 0: Toon island grass/sand */
        with_toon(surface(VSTAGE_SHADER_TOON_TEX, pixels(VSTAGE_BLEND_OPAQUE, VSTAGE_DEPTH_LESS_WRITE, VSTAGE_CULL_BACK, 128u, kCR), sc.grass_tex, 1.0f, 1.0f, 1.0f, 1.0f), 3.0f, 0.22f),
        /* 1: Lit cliffs & tree */
        with_toon(surface(VSTAGE_SHADER_TOON_TEX, pixels(VSTAGE_BLEND_OPAQUE, VSTAGE_DEPTH_LESS_WRITE, VSTAGE_CULL_BACK, 128u, kCR), nullptr, 1.0f, 1.0f, 1.0f, 1.0f), 3.0f, 0.28f),
        /* 2: Striped lighthouse tower */
        surface(VSTAGE_SHADER_LIT_TEX, pixels(VSTAGE_BLEND_OPAQUE, VSTAGE_DEPTH_LESS_WRITE, VSTAGE_CULL_BACK, 128u, kCR), sc.brick_tex, 1.0f, 1.0f, 1.0f, 1.0f),
        /* 3: Metallic roof cap */
        with_metal(surface(VSTAGE_SHADER_METAL_TEX, pixels(VSTAGE_BLEND_OPAQUE, VSTAGE_DEPTH_LESS_WRITE, VSTAGE_CULL_BACK, 128u, kCR), nullptr, 1.0f, 1.0f, 1.0f, 1.0f), 28.0f, 0.95f),
        /* 4: Bright emissive lantern (unlit >1.0 tint -> blooms cleanly!) */
        surface(VSTAGE_SHADER_UNLIT_TEX, pixels(VSTAGE_BLEND_OPAQUE, VSTAGE_DEPTH_LESS_WRITE, VSTAGE_CULL_BACK, 128u, VSTAGE_MAT_FLAG_NO_FOG), nullptr, 1.35f, 1.24f, 0.82f, 1.0f)
    };

    const vstage::Material sea_mat = with_water(
        surface(VSTAGE_SHADER_WATER, pixels(VSTAGE_BLEND_ALPHA, VSTAGE_DEPTH_LESS_READ, VSTAGE_CULL_BACK),
                sc.caustics_tex, sea_tints[m][0], sea_tints[m][1], sea_tints[m][2], 0.86f),
        0.045f, 0.032f, 0.65f
    );

    const vstage::Material spirit_mat = with_ghost(
        surface(VSTAGE_SHADER_GHOST, pixels(VSTAGE_BLEND_ADDITIVE, VSTAGE_DEPTH_LESS_READ, VSTAGE_CULL_BACK),
                nullptr, 0.55f, 0.92f, 1.15f, 0.95f),
        1.35f
    );

    vstage::Mat44 proj = vstage_mat44_perspective(
        48.0f * (3.14159265f / 180.0f),
        static_cast<float>(width) / static_cast<float>(height),
        0.25f, 80.0f
    );
    auto make_view = [](float yaw) {
        float r = 7.4f;
        return vstage_mat34_look_at(
            { std::sin(yaw) * r, 3.1f, std::cos(yaw) * r },
            { 0.0f, 1.35f, 0.0f },
            { 0.0f, 1.0f, 0.0f }
        );
    };
    vstage::Mat34 view_now = make_view(cam_yaw);
    vstage::Mat34 view_prv = make_view(prev_yaw);

    vstage::Fog fog{};
    vstage_fog_defaults(&fog);
    fog.enabled  = fx.mist_fog;
    fog.start    = 6.5f;
    fog.end      = 28.0f;
    fog.color[0] = fog_cols[m][0];
    fog.color[1] = fog_cols[m][1];
    fog.color[2] = fog_cols[m][2];

    vstage::ShadowConfig shd{};
    vstage_shadow_defaults(&shd);
    shd.enabled      = fx.shadows;
    shd.light_dir[0] = lights[m].dir[0];
    shd.light_dir[1] = lights[m].dir[1];
    shd.light_dir[2] = lights[m].dir[2];
    shd.ortho_extent = 5.5f;
    shd.strength     = (m == 2) ? 0.35f : 0.56f;

    vstage::PostParams post{};
    vstage_post_defaults(&post);
    post.bloom_enabled    = fx.bloom;
    post.bloom_threshold  = (m == 2) ? 0.55f : 0.78f;
    post.bloom_intensity  = (m == 2) ? 0.95f : 0.60f;
    post.ao_enabled       = fx.ao;
    post.ao_radius        = 6.0f;
    post.ao_strength      = 0.50f;
    post.dof_enabled      = fx.dof;
    post.dof_focus_depth  = 0.96f;
    post.dof_range        = 0.03f;
    post.dof_strength     = 0.55f;
    post.mist_enabled     = fx.mist_fog;
    post.mist_color[0]    = fog_cols[m][0];
    post.mist_color[1]    = fog_cols[m][1];
    post.mist_color[2]    = fog_cols[m][2];
    post.mist_density     = (m == 2) ? 0.42f : 0.28f;
    post.mist_height_bias = 0.56f;
    post.exposure         = (m == 1) ? 1.08f : 1.02f;
    post.tonemap          = false;

    StepGuard step(step_id);
    if (!step) return;

    vstage_clear(sky_rgba[m], 1.0f, 0u);
    vstage_time(time_sec);
    vstage_camera(&proj, &view_now, &view_prv);
    vstage_light(&lights[m]);
    vstage_fog(&fog);
    vstage_shadow(&shd);
    vstage_post(&post);

    auto id = identity();
    (void)draw_mesh(sc.island_mesh, pose(id), std::span(island_mats, 5u));
    (void)draw_mesh(sc.sea_mesh, pose(id), std::span(&sea_mat, 1u));

    /* Floating ghost spirit orbiting the lighthouse */
    float sa = time_sec * 1.1f;
    float bob = 2.05f + 0.22f * std::sin(time_sec * 2.4f);
    auto sp_now = vstage_mat34_translate(std::cos(sa) * 1.65f, bob, std::sin(sa) * 1.65f);
    (void)draw_mesh(sc.spirit_mesh, pose(sp_now), std::span(&spirit_mat, 1u));

    /* Waving VSTAGE_VTX_MOVING pennant on the lighthouse casting an interpolated 30->60 shadow */
    float w_now = std::sin(time_sec * 4.5f) * 0.22f;
    float w_prv = std::sin((time_sec - (1.0f / 30.0f)) * 4.5f) * 0.22f;
    float dw    = w_now - w_prv;
    VstageMovingVertex flag_v[6] = {
        { 0.0f,  3.55f, 0.0f,         vstage_movement(0.0f, 0.0f, 0.0f), 0.0f, 0.0f, 245, 200,  55, 255 },
        { 0.0f,  3.22f, 0.0f,         vstage_movement(0.0f, 0.0f, 0.0f), 0.0f, 1.0f, 225,  60,  50, 255 },
        { 0.95f, 3.38f, w_now,        vstage_movement(0.0f, 0.0f, dw),   1.0f, 0.5f, 245, 200,  55, 255 },
        /* Back face so pennant is visible & casts shadow from any wind angle */
        { 0.0f,  3.55f, 0.0f,         vstage_movement(0.0f, 0.0f, 0.0f), 0.0f, 0.0f, 245, 200,  55, 255 },
        { 0.95f, 3.38f, w_now,        vstage_movement(0.0f, 0.0f, dw),   1.0f, 0.5f, 245, 200,  55, 255 },
        { 0.0f,  3.22f, 0.0f,         vstage_movement(0.0f, 0.0f, 0.0f), 0.0f, 1.0f, 225,  60,  50, 255 }
    };
    VstageMaterial flag_mat;
    vstage_material_defaults(&flag_mat);
    flag_mat.shader = VSTAGE_SHADER_UNLIT_TEX;
    flag_mat.cull   = VSTAGE_CULL_NONE;
    flag_mat.flags  = VSTAGE_MAT_FLAG_CAST_SHADOW;
    VstageBounds flag_b = { 0.45f, 3.38f, 0.0f, 0.75f };
    VstagePose flag_p = { &id, nullptr, 1u, 0u };
    (void)vstage_draw_batch(&flag_mat, &flag_p, VSTAGE_PRIM_TRIANGLES, VSTAGE_VTX_MOVING,
                            flag_v, 6u, nullptr, 0u, &flag_b);
}

int main(int argc, char **argv) {
    vstage::Config cfg{};
    vstage_config_defaults(&cfg);
    cfg.cadence = VSTAGE_CADENCE_30_TO_60;
    if (vstage_init(&cfg) != VSTAGE_OK) return 1;

    IslandScene sc = create_scene();

#ifdef VITASTAGE_HOST_ONLY
    const char *out_day   = (argc > 1) ? argv[1] : "04_effects_day.png";
    const char *out_night = (argc > 2) ? argv[2] : "04_effects_night.png";
    const char *out_raw   = (argc > 3) ? argv[3] : "04_effects_raw.png";

    EffectToggles day_fx   = { 0, true,  true,  true,  true,  false };
    EffectToggles night_fx = { 2, true,  true,  true,  true,  false };
    EffectToggles raw_fx   = { 0, false, false, false, false, false };

    render_scene(1u, 0.55f, 0.50f, 1.8f, sc, day_fx, cfg.width, cfg.height);
    vstage_render_subframe(1.0f);
    vstage_host_save_png(out_day);

    render_scene(2u, 0.55f, 0.50f, 2.4f, sc, night_fx, cfg.width, cfg.height);
    vstage_render_subframe(1.0f);
    vstage_host_save_png(out_night);

    render_scene(3u, 0.55f, 0.50f, 1.8f, sc, raw_fx, cfg.width, cfg.height);
    vstage_render_subframe(1.0f);
    vstage_host_save_png(out_raw);

    vstage::Stats st{};
    vstage_get_stats(&st);
    std::printf("Saved %s, %s, %s (tris=%u build=%.2f ms)\n",
                out_day, out_night, out_raw, st.triangles, st.worker_build_ms);
#else
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    SceCtrlData pad{};
    uint32_t prev_btn = 0u;
    EffectToggles fx = { 0, true, true, true, true, false };
    bool auto_orbit = true;
    float yaw = 0.55f, prev_yaw = 0.55f, tsec = 0.0f;
    uint64_t step_id = 1u;

    auto pressed = [&](uint32_t mask) {
        return ((pad.buttons & mask) != 0u) && ((prev_btn & mask) == 0u);
    };

    for (;;) {
        sceCtrlPeekBufferPositive(0, &pad, 1);
        if (pad.buttons & SCE_CTRL_START) break;
        if (pressed(SCE_CTRL_RTRIGGER)) fx.mood = (fx.mood + 1) % 3;
        if (pressed(SCE_CTRL_LTRIGGER)) fx.mood = (fx.mood + 2) % 3;
        if (pressed(SCE_CTRL_TRIANGLE)) fx.shadows  = !fx.shadows;
        if (pressed(SCE_CTRL_SQUARE))   fx.bloom    = !fx.bloom;
        if (pressed(SCE_CTRL_CIRCLE))   fx.ao       = !fx.ao;
        if (pressed(SCE_CTRL_CROSS))    fx.mist_fog = !fx.mist_fog;
        if (pressed(SCE_CTRL_UP))       fx.dof      = !fx.dof;
        if (pressed(SCE_CTRL_DOWN))     auto_orbit  = !auto_orbit;
        prev_btn = pad.buttons;

        float stick_x = (static_cast<float>(pad.lx) - 128.0f) / 128.0f;
        if (std::fabs(stick_x) > 0.18f) {
            yaw += stick_x * 0.06f;
        } else if (auto_orbit) {
            yaw += 0.025f;
        }

        render_scene(step_id++, yaw, prev_yaw, tsec, sc, fx, cfg.width, cfg.height);
        prev_yaw = yaw;
        tsec += 1.0f / 30.0f;
    }
#endif

    destroy_scene(sc);
    vstage_shutdown();
#ifndef VITASTAGE_HOST_ONLY
    sceKernelExitProcess(0);
#endif
    return 0;
}
