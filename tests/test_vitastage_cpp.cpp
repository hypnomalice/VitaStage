/* SPDX-License-Identifier: MIT */
#include "vitastage/hand.hpp"

#include <cstdio>

using namespace vstage::hand;

static constexpr auto kPlainMat = surface(
    VSTAGE_SHADER_UNLIT_COLOR,
    pixels(VSTAGE_BLEND_OPAQUE, VSTAGE_DEPTH_NONE, VSTAGE_CULL_NONE)
);

int main() {
    vstage::Config cfg{};
    vstage_config_defaults(&cfg);
    cfg.width = 160u;
    cfg.height = 90u;
    if (vstage_init(&cfg) != VSTAGE_OK) return 1;

    {
        StepGuard step(1u);
        if (!step) return 2;
        vstage_clear(0x101526FFu, 1.0f, 0u);
        auto proj = vstage_mat44_identity();
        vstage_flat(&proj);
        auto *v = step_vertices<vstage::PlainVertex>(3u);
        if (!v) return 3;
        v[0] = {  0.00f,  0.75f, 0.5f, 255,  40,  40, 255 };
        v[1] = { -0.50f, -0.50f, 0.5f,  40, 255,  40, 255 };
        v[2] = {  0.50f, -0.50f, 0.5f,  40,  80, 255, 255 };
        auto id = identity();
        if (batch(kPlainMat, pose(id), VSTAGE_PRIM_TRIANGLES, std::span(v, 3u)) != VSTAGE_OK) {
            return 4;
        }
    }

    uint32_t w = 0u, h = 0u;
    const uint8_t *px = vstage_host_get_rgba8(&w, &h);
    if (!px || w != 160u || h != 90u) return 5;
    const uint8_t *mid = px + ((h / 2u) * w + (w / 2u)) * 4u;
    if (mid[0] == 0x10u && mid[1] == 0x15u && mid[2] == 0x26u) {
        std::fprintf(stderr, "Center pixel was not rasterized!\n");
        return 6;
    }

    vstage_shutdown();
    std::printf("VitaStage C++20 hand.hpp test: PASSED\n");
    return 0;
}
