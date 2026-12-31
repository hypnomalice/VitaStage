/* SPDX-License-Identifier: MIT */
#include <vitastage/hand.hpp>

#include <cstdio>

#ifndef VITASTAGE_HOST_ONLY
#include <psp2/ctrl.h>
#include <psp2/kernel/processmgr.h>
#endif

using namespace vstage::hand;

static constexpr auto kMaterial = surface(
    VSTAGE_SHADER_UNLIT_COLOR,
    pixels(VSTAGE_BLEND_OPAQUE, VSTAGE_DEPTH_NONE, VSTAGE_CULL_NONE)
);

static void draw_triangle(uint64_t step_id) {
    StepGuard step(step_id);
    if (!step) return;

    vstage_clear(0x101526FFu, 1.0f, 0u);
    auto proj = vstage_mat44_identity();
    vstage_flat(&proj);

    if (auto *v = step_vertices<vstage::PlainVertex>(3u)) {
        v[0] = {  0.00f,  0.78f, 0.5f, 255,  48,  64, 255 };
        v[1] = { -0.52f, -0.52f, 0.5f,  48, 255,  96, 255 };
        v[2] = {  0.52f, -0.52f, 0.5f,  56, 128, 255, 255 };
        auto id = identity();
        (void)batch(kMaterial, pose(id), VSTAGE_PRIM_TRIANGLES, std::span(v, 3u));
    }
}

int main(int argc, char **argv) {
    vstage::Config cfg{};
    vstage_config_defaults(&cfg);
    if (vstage_init(&cfg) != VSTAGE_OK) {
        return 1;
    }

#ifdef VITASTAGE_HOST_ONLY
    const char *out_path = (argc > 1) ? argv[1] : "triangle.png";
    draw_triangle(1u);
    if (vstage_host_save_png(out_path) != VSTAGE_OK) {
        vstage_shutdown();
        return 2;
    }
    std::printf("Saved %s (%ux%u)\n", out_path, cfg.width, cfg.height);
#else
    SceCtrlData pad{};
    uint64_t step_id = 1u;
    for (;;) {
        sceCtrlPeekBufferPositive(0, &pad, 1);
        if (pad.buttons & SCE_CTRL_START) break;
        draw_triangle(step_id++);
    }
#endif

    vstage_shutdown();
#ifndef VITASTAGE_HOST_ONLY
    sceKernelExitProcess(0);
#endif
    return 0;
}
