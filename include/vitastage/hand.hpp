/* SPDX-License-Identifier: MIT */
#ifndef VITASTAGE_HAND_HPP
#define VITASTAGE_HAND_HPP

#include "vitastage.h"

#include <cstdint>
#include <span>

namespace vstage {

using Mat34        = VstageMat34;
using Mat44        = VstageMat44;
using Vec3         = VstageVec3;
using Color        = VstageColor;
using Bounds       = VstageBounds;
using PlainVertex  = VstagePlainVertex;
using Vertex       = VstageVertex;
using MovingVertex = VstageMovingVertex;
using LitVertex    = VstageLitVertex;
using Material     = VstageMaterial;
using Pose         = VstagePose;
using Light        = VstageLight;
using Fog          = VstageFog;
using ShadowConfig = VstageShadowConfig;
using PostParams   = VstagePostParams;
using Texture      = VstageTexture;
using Mesh         = VstageMesh;
using Config       = VstageConfig;
using Stats        = VstageStats;

namespace hand {

struct PixelPreset {
    VstageBlendMode blend;
    VstageDepthMode depth;
    VstageCullMode  cull;
    uint8_t         alpha_ref;
    uint8_t         flags;
};

constexpr PixelPreset pixels(VstageBlendMode blend,
                             VstageDepthMode depth = VSTAGE_DEPTH_LESS_WRITE,
                             VstageCullMode  cull  = VSTAGE_CULL_BACK,
                             uint8_t         alpha_ref = 128u,
                             uint8_t         flags = 0u) noexcept {
    return PixelPreset{blend, depth, cull, alpha_ref, flags};
}

constexpr Material surface(VstageShaderMode shader,
                           PixelPreset px,
                           const Texture *tex0 = nullptr,
                           float r = 1.0f, float g = 1.0f, float b = 1.0f, float a = 1.0f) noexcept {
    return Material{
        shader,
        px.blend,
        px.depth,
        px.cull,
        px.alpha_ref,
        px.flags,
        {r, g, b, a},
        tex0,
        3.0f,   /* toon_steps */
        24.0f,  /* spec_power */
        0.75f,  /* spec_strength */
        0.35f,  /* rim_strength */
        0.04f,  /* scroll_u */
        0.02f   /* scroll_v */
    };
}

constexpr Material with_toon(Material m, float steps, float rim = 0.35f) noexcept {
    m.shader = VSTAGE_SHADER_TOON_TEX;
    m.toon_steps = steps;
    m.rim_strength = rim;
    return m;
}

constexpr Material with_metal(Material m, float spec_power, float spec_strength = 0.85f) noexcept {
    m.shader = VSTAGE_SHADER_METAL_TEX;
    m.spec_power = spec_power;
    m.spec_strength = spec_strength;
    return m;
}

constexpr Material with_ghost(Material m, float rim = 0.9f) noexcept {
    m.shader = VSTAGE_SHADER_GHOST;
    m.blend  = VSTAGE_BLEND_ADDITIVE;
    m.depth  = VSTAGE_DEPTH_LESS_READ;
    m.rim_strength = rim;
    return m;
}

constexpr Material with_water(Material m, float su, float sv, float rim = 0.55f) noexcept {
    m.shader = VSTAGE_SHADER_WATER;
    m.blend  = VSTAGE_BLEND_ALPHA;
    m.scroll_u = su;
    m.scroll_v = sv;
    m.rim_strength = rim;
    return m;
}

constexpr Pose pose(const Mat34 &now) noexcept {
    return Pose{&now, nullptr, 1u, 0u};
}

constexpr Pose pose(const Mat34 &now, const Mat34 &before) noexcept {
    return Pose{&now, &before, 1u, 0u};
}

constexpr Pose eye_pose(const Mat34 &now) noexcept {
    return Pose{&now, nullptr, 1u, VSTAGE_POSE_FLAG_EYE_SPACE};
}

inline Mat34 identity() noexcept { return vstage_mat34_identity(); }

template <typename T>
inline T *step_vertices(uint32_t count) noexcept {
    return static_cast<T *>(vstage_step_alloc(sizeof(T) * static_cast<size_t>(count), alignof(T)));
}

inline VstageResult batch(const Material &mat, const Pose &p, VstagePrimitive prim,
                          std::span<const PlainVertex> verts,
                          std::span<const uint16_t> indices = {},
                          const Bounds *bounds = nullptr) noexcept {
    return vstage_draw_batch(&mat, &p, prim, VSTAGE_VTX_PLAIN,
                             verts.data(), static_cast<uint32_t>(verts.size()),
                             indices.empty() ? nullptr : indices.data(),
                             static_cast<uint32_t>(indices.size()), bounds);
}

inline VstageResult batch(const Material &mat, const Pose &p, VstagePrimitive prim,
                          std::span<const Vertex> verts,
                          std::span<const uint16_t> indices = {},
                          const Bounds *bounds = nullptr) noexcept {
    return vstage_draw_batch(&mat, &p, prim, VSTAGE_VTX_TEX,
                             verts.data(), static_cast<uint32_t>(verts.size()),
                             indices.empty() ? nullptr : indices.data(),
                             static_cast<uint32_t>(indices.size()), bounds);
}

inline VstageResult batch(const Material &mat, const Pose &p, VstagePrimitive prim,
                          std::span<const MovingVertex> verts,
                          std::span<const uint16_t> indices = {},
                          const Bounds *bounds = nullptr) noexcept {
    return vstage_draw_batch(&mat, &p, prim, VSTAGE_VTX_MOVING,
                             verts.data(), static_cast<uint32_t>(verts.size()),
                             indices.empty() ? nullptr : indices.data(),
                             static_cast<uint32_t>(indices.size()), bounds);
}

inline VstageResult batch(const Material &mat, const Pose &p, VstagePrimitive prim,
                          std::span<const LitVertex> verts,
                          std::span<const uint16_t> indices = {},
                          const Bounds *bounds = nullptr) noexcept {
    return vstage_draw_batch(&mat, &p, prim, VSTAGE_VTX_LIT,
                             verts.data(), static_cast<uint32_t>(verts.size()),
                             indices.empty() ? nullptr : indices.data(),
                             static_cast<uint32_t>(indices.size()), bounds);
}

inline VstageResult draw_mesh(const Mesh *m, const Pose &p,
                              std::span<const Material> mats) noexcept {
    return vstage_draw_mesh(m, &p, mats.data(), static_cast<uint32_t>(mats.size()));
}

class StepGuard {
public:
    explicit StepGuard(uint64_t step_id) noexcept : ok_(vstage_begin_step(step_id) == VSTAGE_OK) {}
    ~StepGuard() noexcept {
        if (ok_) {
            (void)vstage_end_step();
        }
    }
    StepGuard(const StepGuard &) = delete;
    StepGuard &operator=(const StepGuard &) = delete;
    explicit operator bool() const noexcept { return ok_; }
private:
    bool ok_;
};

} // namespace hand
} // namespace vstage

#endif /* VITASTAGE_HAND_HPP */
