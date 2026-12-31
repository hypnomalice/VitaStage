/* SPDX-License-Identifier: MIT */
/* Procedural geometry builder emitting genuine VitaStage .vmsh v1 binary meshes. */
#ifndef VSTAGE_EXAMPLES_SHAPES_H
#define VSTAGE_EXAMPLES_SHAPES_H

#include <vitastage/vitastage.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace vstage_shapes {

struct MeshBuilder {
    std::vector<VstageLitVertex>   verts;
    std::vector<uint16_t>          indices;
    std::vector<VstageMeshSubmesh> submeshes;

    uint32_t begin_submesh(uint16_t material_slot) {
        VstageMeshSubmesh sm{};
        sm.index_start   = static_cast<uint32_t>(indices.size());
        sm.material_slot = material_slot;
        submeshes.push_back(sm);
        return static_cast<uint32_t>(submeshes.size() - 1u);
    }

    void end_submesh(uint32_t sm_idx) {
        auto &sm = submeshes[sm_idx];
        sm.index_count = static_cast<uint32_t>(indices.size()) - sm.index_start;
        compute_bounds_range(sm.index_start, sm.index_count,
                             sm.bounds_cx, sm.bounds_cy, sm.bounds_cz, sm.bounds_radius);
    }

    void compute_bounds_range(uint32_t start, uint32_t count,
                              float &cx, float &cy, float &cz, float &r) const {
        if (count == 0u) { cx = cy = cz = r = 0.0f; return; }
        float minx =  1e9f, miny =  1e9f, minz =  1e9f;
        float maxx = -1e9f, maxy = -1e9f, maxz = -1e9f;
        for (uint32_t i = 0; i < count; ++i) {
            const auto &v = verts[indices[start + i]];
            if (v.x < minx) minx = v.x;
            if (v.x > maxx) maxx = v.x;
            if (v.y < miny) miny = v.y;
            if (v.y > maxy) maxy = v.y;
            if (v.z < minz) minz = v.z;
            if (v.z > maxz) maxz = v.z;
        }
        cx = 0.5f * (minx + maxx);
        cy = 0.5f * (miny + maxy);
        cz = 0.5f * (minz + maxz);
        float r2 = 0.0f;
        for (uint32_t i = 0; i < count; ++i) {
            const auto &v = verts[indices[start + i]];
            float dx = v.x - cx, dy = v.y - cy, dz = v.z - cz;
            float d2 = dx*dx + dy*dy + dz*dz;
            if (d2 > r2) r2 = d2;
        }
        r = std::sqrt(r2);
    }

    void add_quad(const VstageLitVertex &a, const VstageLitVertex &b,
                  const VstageLitVertex &c, const VstageLitVertex &d) {
        uint16_t base = static_cast<uint16_t>(verts.size());
        verts.push_back(a); verts.push_back(b); verts.push_back(c); verts.push_back(d);
        indices.push_back(base + 0); indices.push_back(base + 1); indices.push_back(base + 2);
        indices.push_back(base + 0); indices.push_back(base + 2); indices.push_back(base + 3);
    }

    void add_box(float cx, float cy, float cz, float hx, float hy, float hz,
                 uint8_t r = 255, uint8_t g = 255, uint8_t b = 255, float uv_scale = 1.0f) {
        auto v = [&](float x, float y, float z, float nx, float ny, float nz, float u, float tv) {
            return VstageLitVertex{ cx + x, cy + y, cz + z, nx, ny, nz, u * uv_scale, tv * uv_scale, r, g, b, 255 };
        };
        add_quad(v(-hx, hy, hz, 0,0,1, 0,0), v(-hx,-hy, hz, 0,0,1, 0,1), v( hx,-hy, hz, 0,0,1, 1,1), v( hx, hy, hz, 0,0,1, 1,0));
        add_quad(v( hx, hy,-hz, 0,0,-1, 0,0), v( hx,-hy,-hz, 0,0,-1, 0,1), v(-hx,-hy,-hz, 0,0,-1, 1,1), v(-hx, hy,-hz, 0,0,-1, 1,0));
        add_quad(v( hx, hy, hz, 1,0,0, 0,0), v( hx,-hy, hz, 1,0,0, 0,1), v( hx,-hy,-hz, 1,0,0, 1,1), v( hx, hy,-hz, 1,0,0, 1,0));
        add_quad(v(-hx, hy,-hz,-1,0,0, 0,0), v(-hx,-hy,-hz,-1,0,0, 0,1), v(-hx,-hy, hz,-1,0,0, 1,1), v(-hx, hy, hz,-1,0,0, 1,0));
        add_quad(v(-hx, hy,-hz, 0,1,0, 0,0), v(-hx, hy, hz, 0,1,0, 0,1), v( hx, hy, hz, 0,1,0, 1,1), v( hx, hy,-hz, 0,1,0, 1,0));
        add_quad(v(-hx,-hy, hz, 0,-1,0, 0,0), v(-hx,-hy,-hz, 0,-1,0, 0,1), v( hx,-hy,-hz, 0,-1,0, 1,1), v( hx,-hy, hz, 0,-1,0, 1,0));
    }

    void add_sphere(float cx, float cy, float cz, float rad, int stacks, int slices,
                    uint8_t r = 255, uint8_t g = 255, uint8_t b = 255) {
        uint16_t base = static_cast<uint16_t>(verts.size());
        constexpr float kPi = 3.1415926535f;
        for (int i = 0; i <= stacks; ++i) {
            float v = static_cast<float>(i) / static_cast<float>(stacks);
            float phi = v * kPi;
            float sp = std::sin(phi), cp = std::cos(phi);
            for (int j = 0; j <= slices; ++j) {
                float u = static_cast<float>(j) / static_cast<float>(slices);
                float th = u * 2.0f * kPi;
                float nx = sp * std::cos(th);
                float ny = cp;
                float nz = sp * std::sin(th);
                verts.push_back(VstageLitVertex{
                    cx + nx * rad, cy + ny * rad, cz + nz * rad,
                    nx, ny, nz, u * 2.0f, v, r, g, b, 255
                });
            }
        }
        int stride = slices + 1;
        for (int i = 0; i < stacks; ++i) {
            for (int j = 0; j < slices; ++j) {
                uint16_t a = static_cast<uint16_t>(base + i * stride + j);
                uint16_t b0 = static_cast<uint16_t>(a + stride);
                uint16_t c = static_cast<uint16_t>(b0 + 1);
                uint16_t d = static_cast<uint16_t>(a + 1);
                indices.push_back(a); indices.push_back(d); indices.push_back(c);
                indices.push_back(a); indices.push_back(c); indices.push_back(b0);
            }
        }
    }

    void add_cylinder(float cx, float y0, float y1, float cz, float r0, float r1, int segs,
                      uint8_t r = 255, uint8_t g = 255, uint8_t b = 255) {
        constexpr float kPi = 3.1415926535f;
        float dy = y1 - y0;
        float dr = r0 - r1;
        float nl = std::sqrt(dy*dy + dr*dr);
        float ny = (nl > 1e-5f) ? (dr / nl) : 0.0f;
        float nr = (nl > 1e-5f) ? (dy / nl) : 1.0f;

        uint16_t base = static_cast<uint16_t>(verts.size());
        for (int i = 0; i <= segs; ++i) {
            float u = static_cast<float>(i) / static_cast<float>(segs);
            float th = u * 2.0f * kPi;
            float cs = std::cos(th), sn = std::sin(th);
            verts.push_back(VstageLitVertex{ cx + cs*r1, y1, cz + sn*r1, cs*nr, ny, sn*nr, u * 2.0f, 0.0f, r, g, b, 255 });
            verts.push_back(VstageLitVertex{ cx + cs*r0, y0, cz + sn*r0, cs*nr, ny, sn*nr, u * 2.0f, 1.0f, r, g, b, 255 });
        }
        for (int i = 0; i < segs; ++i) {
            uint16_t a = static_cast<uint16_t>(base + i * 2);
            uint16_t b0 = static_cast<uint16_t>(a + 1);
            uint16_t c = static_cast<uint16_t>(a + 3);
            uint16_t d = static_cast<uint16_t>(a + 2);
            indices.push_back(a); indices.push_back(d); indices.push_back(c);
            indices.push_back(a); indices.push_back(c); indices.push_back(b0);
        }
        /* Top cap */
        if (r1 > 1e-3f) {
            uint16_t tc = static_cast<uint16_t>(verts.size());
            verts.push_back(VstageLitVertex{ cx, y1, cz, 0.0f, 1.0f, 0.0f, 0.5f, 0.5f, r, g, b, 255 });
            for (int i = 0; i <= segs; ++i) {
                float th = (static_cast<float>(i) / static_cast<float>(segs)) * 2.0f * kPi;
                float cs = std::cos(th), sn = std::sin(th);
                verts.push_back(VstageLitVertex{ cx + cs*r1, y1, cz + sn*r1, 0.0f, 1.0f, 0.0f, 0.5f + cs*0.5f, 0.5f + sn*0.5f, r, g, b, 255 });
            }
            for (int i = 0; i < segs; ++i) {
                indices.push_back(tc);
                indices.push_back(static_cast<uint16_t>(tc + 1 + i + 1));
                indices.push_back(static_cast<uint16_t>(tc + 1 + i));
            }
        }
    }

    void add_plane_y(float cx, float y, float cz, float hx, float hz, int divs,
                     float uv_repeat, uint8_t r = 255, uint8_t g = 255, uint8_t b = 255, uint8_t a = 255) {
        uint16_t base = static_cast<uint16_t>(verts.size());
        for (int iz = 0; iz <= divs; ++iz) {
            float tz = static_cast<float>(iz) / static_cast<float>(divs);
            float pz = cz - hz + tz * 2.0f * hz;
            for (int ix = 0; ix <= divs; ++ix) {
                float tx = static_cast<float>(ix) / static_cast<float>(divs);
                float px = cx - hx + tx * 2.0f * hx;
                verts.push_back(VstageLitVertex{ px, y, pz, 0.0f, 1.0f, 0.0f, tx * uv_repeat, tz * uv_repeat, r, g, b, a });
            }
        }
        int stride = divs + 1;
        for (int iz = 0; iz < divs; ++iz) {
            for (int ix = 0; ix < divs; ++ix) {
                uint16_t v0 = static_cast<uint16_t>(base + iz * stride + ix);
                uint16_t v1 = static_cast<uint16_t>(v0 + stride);
                uint16_t v2 = static_cast<uint16_t>(v1 + 1);
                uint16_t v3 = static_cast<uint16_t>(v0 + 1);
                indices.push_back(v0); indices.push_back(v1); indices.push_back(v2);
                indices.push_back(v0); indices.push_back(v2); indices.push_back(v3);
            }
        }
    }

    VstageMesh *build_mesh() const {
        auto align16 = [](size_t n) { return (n + 15u) & ~size_t(15u); };
        size_t h_sz = sizeof(VstageMeshHeader);
        size_t s_sz = submeshes.size() * sizeof(VstageMeshSubmesh);
        size_t v_off = align16(h_sz + s_sz);
        size_t v_sz  = verts.size() * sizeof(VstageLitVertex);
        size_t i_off = align16(v_off + v_sz);
        size_t i_sz  = indices.size() * sizeof(uint16_t);
        size_t total = align16(i_off + i_sz);

        std::vector<uint8_t> buf(total, 0u);
        VstageMeshHeader hdr{};
        hdr.magic         = VSTAGE_MESH_MAGIC;
        hdr.version       = VSTAGE_MESH_VERSION;
        hdr.vertex_count  = static_cast<uint32_t>(verts.size());
        hdr.index_count   = static_cast<uint32_t>(indices.size());
        hdr.submesh_count = static_cast<uint32_t>(submeshes.size());
        hdr.vertex_offset = static_cast<uint32_t>(v_off);
        hdr.index_offset  = static_cast<uint32_t>(i_off);
        compute_bounds_range(0u, hdr.index_count, hdr.bounds_cx, hdr.bounds_cy, hdr.bounds_cz, hdr.bounds_radius);

        std::memcpy(buf.data(), &hdr, sizeof(hdr));
        std::memcpy(buf.data() + h_sz, submeshes.data(), s_sz);
        std::memcpy(buf.data() + v_off, verts.data(), v_sz);
        std::memcpy(buf.data() + i_off, indices.data(), i_sz);
        return vstage_mesh_create_mem(buf.data(), buf.size());
    }
};

/* Procedural textures (checkerboard, stone/grass, water caustics) */
inline VstageTexture *make_checker_tex(uint8_t r0, uint8_t g0, uint8_t b0,
                                       uint8_t r1, uint8_t g1, uint8_t b1) {
    uint8_t px[64 * 64 * 4];
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            bool odd = (((x / 8) + (y / 8)) & 1) != 0;
            uint8_t *p = &px[(y * 64 + x) * 4];
            p[0] = odd ? r1 : r0;
            p[1] = odd ? g1 : g0;
            p[2] = odd ? b1 : b0;
            p[3] = 255;
        }
    }
    return vstage_texture_create_rgba8(64u, 64u, px, VSTAGE_FILTER_LINEAR, VSTAGE_WRAP_REPEAT);
}

inline VstageTexture *make_caustics_tex() {
    uint8_t px[64 * 64 * 4];
    constexpr float kPi = 3.1415926535f;
    for (int y = 0; y < 64; ++y) {
        float fy = (static_cast<float>(y) / 64.0f) * 2.0f * kPi;
        for (int x = 0; x < 64; ++x) {
            float fx = (static_cast<float>(x) / 64.0f) * 2.0f * kPi;
            float w = 0.5f + 0.25f * std::sin(fx * 2.0f + std::cos(fy * 2.0f))
                           + 0.25f * std::cos(fy * 3.0f - std::sin(fx * 2.0f));
            float ridge = 1.0f - std::fabs(w * 2.0f - 1.0f);
            float c = ridge * ridge * ridge;
            uint8_t v = static_cast<uint8_t>(c * 255.0f);
            uint8_t *p = &px[(y * 64 + x) * 4];
            p[0] = v; p[1] = v; p[2] = v; p[3] = 255;
        }
    }
    return vstage_texture_create_rgba8(64u, 64u, px, VSTAGE_FILTER_LINEAR, VSTAGE_WRAP_REPEAT);
}

} // namespace vstage_shapes

#endif /* VSTAGE_EXAMPLES_SHAPES_H */
