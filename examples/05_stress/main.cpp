// SPDX-License-Identifier: MIT
// Example 05: Multi-hundred-draw stress & telemetry benchmark for VitaStage.
// Exercises interleaved shaders/materials, 30->60 Hz pose interpolation,
// frustum + shadow culling, transient draw uploads, shadows, bloom, and AO.

#include <vitastage/hand.hpp>
#include <vitastage/vitastage.h>
#include "shapes.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#ifdef __vita__
#include <psp2/ctrl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#endif

static constexpr int kGridX = 16;
static constexpr int kGridZ = 16;          // 256 interleaved static-mesh poses
static constexpr int kBatchDrawCount = 128; // 128 interleaved immediate-batch draws (half offscreen)

int main(int argc, char **argv) {
#ifndef __vita__
    const char *out_png = (argc > 1) ? argv[1] : "05_stress.png";
#else
    (void)argc; (void)argv;
#endif

    VstageConfig cfg;
    vstage_config_defaults(&cfg);
    cfg.cadence             = VSTAGE_CADENCE_60_NATIVE;
    cfg.enable_worker       = true;
    cfg.enable_post_targets = true;
    cfg.step_arena_bytes    = 2u * 1024u * 1024u;
    if (vstage_init(&cfg) != VSTAGE_OK) return 1;

    vstage_shapes::MeshBuilder sp_mb;
    uint32_t sp_sm = sp_mb.begin_submesh(0u);
    sp_mb.add_sphere(0.0f, 0.0f, 0.0f, 0.45f, 10, 8, 255, 255, 255);
    sp_mb.end_submesh(sp_sm);
    VstageMesh *sphere_mesh = sp_mb.build_mesh();

    vstage_shapes::MeshBuilder bx_mb;
    uint32_t bx_sm = bx_mb.begin_submesh(0u);
    bx_mb.add_box(0.0f, 0.0f, 0.0f, 0.42f, 0.42f, 0.42f, 255, 255, 255);
    bx_mb.end_submesh(bx_sm);
    VstageMesh *box_mesh = bx_mb.build_mesh();

    vstage_shapes::MeshBuilder fl_mb;
    fl_mb.add_box(0.0f, 0.0f, 0.0f, 24.0f, 0.25f, 24.0f, 220, 230, 220, 8.0f);

    VstageTexture *tex0 = vstage_shapes::make_checker_tex(220, 90, 85, 245, 240, 235);
    VstageTexture *tex1 = vstage_shapes::make_checker_tex(70, 155, 230, 200, 225, 250);
    VstageTexture *tex2 = vstage_shapes::make_checker_tex(210, 175, 70, 140, 110, 50);

    VstageMaterial mat_floor; vstage_material_defaults(&mat_floor);
    mat_floor.shader = VSTAGE_SHADER_LIT_TEX;
    mat_floor.tex0   = tex1;
    mat_floor.flags  = VSTAGE_MAT_FLAG_RECEIVE_SHADOW;

    VstageMaterial mats[4];
    for (int i = 0; i < 4; ++i) vstage_material_defaults(&mats[i]);
    mats[0].shader = VSTAGE_SHADER_LIT_TEX;
    mats[0].tex0   = tex0;
    mats[0].flags  = VSTAGE_MAT_FLAG_CAST_SHADOW | VSTAGE_MAT_FLAG_RECEIVE_SHADOW;

    mats[1].shader       = VSTAGE_SHADER_TOON_TEX;
    mats[1].tex0         = tex1;
    mats[1].toon_steps   = 3.0f;
    mats[1].rim_strength = 0.35f;
    mats[1].flags        = VSTAGE_MAT_FLAG_CAST_SHADOW | VSTAGE_MAT_FLAG_RECEIVE_SHADOW;

    mats[2].shader        = VSTAGE_SHADER_METAL_TEX;
    mats[2].tex0          = tex2;
    mats[2].spec_power    = 28.0f;
    mats[2].spec_strength = 0.85f;
    mats[2].flags         = VSTAGE_MAT_FLAG_CAST_SHADOW | VSTAGE_MAT_FLAG_RECEIVE_SHADOW;

    mats[3].shader       = VSTAGE_SHADER_GHOST;
    mats[3].tex0         = tex1;
    mats[3].blend        = VSTAGE_BLEND_ADDITIVE;
    mats[3].depth        = VSTAGE_DEPTH_LESS_READ;
    mats[3].rim_strength = 0.9f;
    mats[3].tint[0] = 0.55f; mats[3].tint[1] = 0.85f; mats[3].tint[2] = 1.0f; mats[3].tint[3] = 0.65f;
    mats[3].flags        = 0u;

    VstageMat44 proj = vstage_mat44_perspective(0.95f, 960.0f / 544.0f, 0.25f, 120.0f);
    VstageBounds box_bounds = { 0.0f, 0.0f, 0.0f, 0.75f };
    VstageBounds fl_bounds  = { 0.0f, 0.0f, 0.0f, 34.0f };

    std::vector<VstageMat34> prev_grid(kGridX * kGridZ);
    std::vector<VstageMat34> prev_batch(kBatchDrawCount);
    bool have_prev = false;

    VstageMat34 prev_view = vstage_mat34_identity();
    uint64_t step_id = 0;

#ifdef __vita__
    double sum_worker_ms = 0.0;
    double sum_step_ms   = 0.0;
    uint32_t sample_count = 0;
    bool logged = false;
    sceIoMkdir("ux0:data/VitaStage", 0777);
    SceCtrlData pad;
    while (true) {
        sceCtrlPeekBufferPositive(0, &pad, 1);
        if (pad.buttons & SCE_CTRL_START) break;
        uint64_t t_step0 = sceKernelGetProcessTimeWide();
#else
    for (int f = 0; f < 4; ++f) {
#endif
        float t = (float)step_id * (1.0f / 30.0f);
        VstageVec3 eye = { std::sin(t * 0.35f) * 14.0f, 7.5f, std::cos(t * 0.35f) * 14.0f };
        VstageVec3 tgt = { 0.0f, 0.5f, 0.0f };
        VstageVec3 up  = { 0.0f, 1.0f, 0.0f };
        VstageMat34 view = vstage_mat34_look_at(eye, tgt, up);
        if (!have_prev) prev_view = view;

        vstage_begin_step(step_id);
        vstage_clear(0x203555FFu, 1.0f, 0u);
        vstage_time(t);
        vstage_camera(&proj, &view, have_prev ? &prev_view : nullptr);

        VstageLight light = {
            { 0.45f, 0.80f, 0.38f },
            { 0.95f, 0.92f, 0.86f },
            { 0.22f, 0.25f, 0.32f }
        };
        vstage_light(&light);

        VstageFog fog; vstage_fog_defaults(&fog);
        fog.enabled = true; fog.start = 18.0f; fog.end = 52.0f;
        fog.color[0] = 0.16f; fog.color[1] = 0.24f; fog.color[2] = 0.38f;
        vstage_fog(&fog);

        VstageShadowConfig shd; vstage_shadow_defaults(&shd);
        shd.enabled      = true;
        shd.ortho_extent = 11.0f;
        shd.near_z       = 1.0f;
        shd.far_z        = 38.0f;
        shd.strength     = 0.55f;
        vstage_shadow(&shd);

        VstagePostParams post; vstage_post_defaults(&post);
        post.bloom_enabled   = true;
        post.bloom_threshold = 0.78f;
        post.bloom_intensity = 0.45f;
        post.ao_enabled      = true;
        post.ao_radius       = 5.0f;
        post.ao_bias         = 0.0045f;
        post.ao_strength     = 0.45f;
        post.tonemap         = true;
        vstage_post(&post);

        VstageMat34 fl_m = vstage_mat34_translate(0.0f, -0.5f, 0.0f);
        VstagePose fl_p = { &fl_m, nullptr, 1u, 0u };
        vstage_draw_batch(&mat_floor, &fl_p, VSTAGE_PRIM_TRIANGLES, VSTAGE_VTX_LIT,
                          fl_mb.verts.data(), (uint32_t)fl_mb.verts.size(),
                          fl_mb.indices.data(), (uint32_t)fl_mb.indices.size(), &fl_bounds);

        // 256 interleaved static-mesh objects across a 38x38 world (mix of visible + offscreen)
        for (int gz = 0; gz < kGridZ; ++gz) {
            for (int gx = 0; gx < kGridX; ++gx) {
                int idx = gz * kGridX + gx;
                float x = ((float)gx - (float)(kGridX - 1) * 0.5f) * 2.5f;
                float z = ((float)gz - (float)(kGridZ - 1) * 0.5f) * 2.5f;
                float y = 0.65f + 0.35f * std::sin(t * 2.0f + (float)(gx + gz) * 0.5f);
                VstageMat34 tr = vstage_mat34_translate(x, y, z);
                VstageMat34 rt = vstage_mat34_rotate_y(t * 0.9f + (float)idx * 0.17f);
                VstageMat34 m  = vstage_mat34_mul(&tr, &rt);
                if (!have_prev) prev_grid[idx] = m;

                VstagePose p = { &m, &prev_grid[idx], 1u, 0u };
                VstageMesh *mesh = ((idx & 1) == 0) ? sphere_mesh : box_mesh;
                vstage_draw_mesh(mesh, &p, &mats[idx & 3], 1u);
                prev_grid[idx] = m;
            }
        }

        // 128 interleaved immediate VSTAGE_ENT_DRAW batches (half placed far away to stress pre-cull)
        for (int b = 0; b < kBatchDrawCount; ++b) {
            float angle = (float)b * (6.2831853f / (float)kBatchDrawCount);
            float rad   = (b < kBatchDrawCount / 2) ? 9.5f : 65.0f;
            float x     = std::cos(angle) * rad;
            float z     = std::sin(angle) * rad;
            float y     = 1.6f + 0.4f * std::cos(t * 1.7f + (float)b);
            VstageMat34 tr = vstage_mat34_translate(x, y, z);
            VstageMat34 rt = vstage_mat34_rotate_x(t + (float)b * 0.1f);
            VstageMat34 m  = vstage_mat34_mul(&tr, &rt);
            if (!have_prev) prev_batch[b] = m;

            VstagePose p = { &m, &prev_batch[b], 1u, 0u };
            vstage_draw_batch(&mats[b & 3], &p, VSTAGE_PRIM_TRIANGLES, VSTAGE_VTX_LIT,
                              bx_mb.verts.data(), (uint32_t)bx_mb.verts.size(),
                              bx_mb.indices.data(), (uint32_t)bx_mb.indices.size(), &box_bounds);
            prev_batch[b] = m;
        }

        vstage_end_step();
        prev_view = view;
        have_prev = true;

        VstageStats st;
        vstage_get_stats(&st);
#ifdef __vita__
        uint64_t t_step1 = sceKernelGetProcessTimeWide();
        double step_ms = (double)(t_step1 - t_step0) * 0.001;
        if (step_id >= 30 && step_id < 150) {
            sum_worker_ms += (double)st.worker_build_ms;
            sum_step_ms   += step_ms;
            sample_count++;
        }
        if (step_id == 150 && !logged && sample_count > 0) {
            FILE *bf = std::fopen("ux0:data/VitaStage/stress_bench.txt", "w");
            if (bf) {
                std::fprintf(bf,
                    "samples=%u\n"
                    "avg_worker_build_ms=%.3f\n"
                    "avg_step_total_ms=%.3f\n"
                    "draws_recorded=%u\n"
                    "draws_submitted=%u\n"
                    "draws_culled=%u\n"
                    "shadow_draws=%u\n"
                    "triangles=%u\n"
                    "arena_used=%u/%u\n",
                    sample_count,
                    sum_worker_ms / (double)sample_count,
                    sum_step_ms / (double)sample_count,
                    st.draws_recorded,
                    st.draws_submitted,
                    st.draws_culled,
                    st.shadow_draws,
                    st.triangles,
                    st.arena_used_bytes,
                    st.arena_capacity_bytes);
                std::fclose(bf);
            }
            logged = true;
        }
#else
        if (f == 3) {
            vstage_host_save_png(out_png);
            std::printf("stress host: draws_rec=%u sub=%u cull=%u shd=%u tris=%u\n",
                        st.draws_recorded, st.draws_submitted, st.draws_culled,
                        st.shadow_draws, st.triangles);
        }
#endif
        step_id++;
    }

    vstage_texture_destroy(tex0);
    vstage_texture_destroy(tex1);
    vstage_texture_destroy(tex2);
    vstage_mesh_destroy(sphere_mesh);
    vstage_mesh_destroy(box_mesh);
    vstage_shutdown();
    return 0;
}
