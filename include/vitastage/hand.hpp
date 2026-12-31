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
using Texture      = VstageTexture;
using Config       = VstageConfig;
using Stats        = VstageStats;

namespace hand {

struct PixelPreset {
    VstageBlendMode blend;
    VstageDepthMode depth;
    VstageCullMode  cull;
    uint8_t         alpha_ref;
};

constexpr PixelPreset pixels(VstageBlendMode blend,
                             VstageDepthMode depth = VSTAGE_DEPTH_LESS_WRITE,
                             VstageCullMode  cull  = VSTAGE_CULL_BACK,
                             uint8_t         alpha_ref = 128u) noexcept {
    return PixelPreset{blend, depth, cull, alpha_ref};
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
        {r, g, b, a},
        tex0
    };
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
