/* SPDX-License-Identifier: MIT */
#include "vitastage/vitastage.h"
#include "vitastage/vitastage_audit.h"
#include "vitastage/vitastage_gcx_bridge.h"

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

static VstageMesh *make_unit_tri_mesh(void) {
    VstageLitVertex verts[3] = {
        {  0.0f,  0.6f, 0.0f,  0.0f, 0.0f, 1.0f,  0.5f, 0.0f,  255, 220, 180, 255 },
        { -0.6f, -0.5f, 0.0f,  0.0f, 0.0f, 1.0f,  0.0f, 1.0f,  180, 255, 200, 255 },
        {  0.6f, -0.5f, 0.0f,  0.0f, 0.0f, 1.0f,  1.0f, 1.0f,  180, 200, 255, 255 }
    };
    uint16_t indices[3] = { 0, 1, 2 };

    size_t h_sz = sizeof(VstageMeshHeader);
    size_t s_sz = sizeof(VstageMeshSubmesh);
    size_t v_off = (h_sz + s_sz + 15u) & ~(size_t)15u;
    size_t i_off = (v_off + sizeof(verts) + 15u) & ~(size_t)15u;
    size_t total = (i_off + sizeof(indices) + 15u) & ~(size_t)15u;

    uint8_t *buf = (uint8_t *)calloc(1u, total);
    VstageMeshHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic         = VSTAGE_MESH_MAGIC;
    hdr.version       = VSTAGE_MESH_VERSION;
    hdr.vertex_count  = 3u;
    hdr.index_count   = 3u;
    hdr.submesh_count = 1u;
    hdr.vertex_offset = (uint32_t)v_off;
    hdr.index_offset  = (uint32_t)i_off;
    hdr.bounds_radius = 0.85f;

    VstageMeshSubmesh sm;
    memset(&sm, 0, sizeof(sm));
    sm.index_start   = 0u;
    sm.index_count   = 3u;
    sm.material_slot = 0u;
    sm.bounds_radius = 0.85f;

    memcpy(buf, &hdr, sizeof(hdr));
    memcpy(buf + h_sz, &sm, sizeof(sm));
    memcpy(buf + v_off, verts, sizeof(verts));
    memcpy(buf + i_off, indices, sizeof(indices));

    VstageMesh *m = vstage_mesh_create_mem(buf, total);
    free(buf);
    return m;
}

static void test_mesh_audit_and_post(void) {
    VstageConfig cfg;
    vstage_config_defaults(&cfg);
    cfg.width  = 240u;
    cfg.height = 136u;
    CHECK(vstage_init(&cfg) == VSTAGE_OK);

    VstageMesh *m = make_unit_tri_mesh();
    CHECK(m != NULL);
    CHECK(vstage_mesh_submesh_count(m) == 1u);

    VstageMaterial mat;
    vstage_material_defaults(&mat);
    mat.shader = VSTAGE_SHADER_TOON_TEX;
    mat.cull   = VSTAGE_CULL_NONE;
    mat.flags  = VSTAGE_MAT_FLAG_CAST_SHADOW | VSTAGE_MAT_FLAG_RECEIVE_SHADOW;

    VstageMat44 proj = vstage_mat44_perspective(1.0f, 240.0f / 136.0f, 0.1f, 30.0f);
    VstageMat34 view = vstage_mat34_translate(0.0f, 0.0f, -2.5f);
    VstageMat34 id   = vstage_mat34_identity();
    VstagePose  p    = { &id, NULL, 1u, 0u };

    VstageShadowConfig shd;
    vstage_shadow_defaults(&shd);
    shd.enabled = true;

    VstageFog fog;
    vstage_fog_defaults(&fog);
    fog.enabled = true;

    VstagePostParams post;
    vstage_post_defaults(&post);
    post.bloom_enabled = true;
    post.ao_enabled    = true;
    post.dof_enabled   = true;
    post.mist_enabled  = true;

    CHECK(vstage_begin_step(42u) == VSTAGE_OK);
    vstage_clear(0x121828FFu, 1.0f, 0u);
    vstage_camera(&proj, &view, NULL);
    vstage_fog(&fog);
    vstage_shadow(&shd);
    vstage_post(&post);
    CHECK(vstage_draw_mesh(m, &p, &mat, 1u) == VSTAGE_OK);
    CHECK(vstage_end_step() == VSTAGE_OK);

    VstageStats st;
    vstage_get_stats(&st);
    CHECK(st.draws_submitted == 1u);
    CHECK(st.shadow_draws == 1u);
    CHECK(st.triangles == 1u);

    VstageAuditSummary sum;
    CHECK(vstage_audit_last_step(&sum) == VSTAGE_OK);
    CHECK(sum.step_id == 42u);
    CHECK(sum.draws_total == 1u);
    CHECK(sum.draws_shadow_casters == 1u);
    CHECK(sum.draws_opaque == 1u);
    CHECK(vstage_audit_dump_txt("test_audit_step42.txt") == VSTAGE_OK);

    /* Test opt-in VitaGCX bridge */
    CHECK(vstage_gcx_bridge_attach() == VSTAGE_OK);
    vstage_gcx_bridge_set_post(&post);
    CHECK(vstage_gcx_bridge_begin_frame(100u, 0x081018FFu, 1.0f) == VSTAGE_OK);

    VstagePlainVertex pv[3] = {
        {  0.0f,  0.7f, -2.0f, 255,  60,  60, 255 },
        { -0.7f, -0.5f, -2.0f,  60, 255,  60, 255 },
        {  0.7f, -0.5f, -2.0f,  60,  60, 255, 255 }
    };
    VstageGcxPacket pkt;
    memset(&pkt, 0, sizeof(pkt));
    pkt.proj         = proj;
    pkt.modelview    = vstage_mat34_identity();
    vstage_material_defaults(&pkt.material);
    pkt.material.shader = VSTAGE_SHADER_UNLIT_COLOR;
    pkt.material.cull   = VSTAGE_CULL_NONE;
    pkt.prim         = VSTAGE_PRIM_TRIANGLES;
    pkt.layout       = VSTAGE_VTX_PLAIN;
    pkt.vertices     = pv;
    pkt.vertex_count = 3u;
    CHECK(vstage_gcx_bridge_submit_packet(&pkt) == VSTAGE_OK);
    CHECK(vstage_gcx_bridge_end_frame() == VSTAGE_OK);

    VstageGcxBridgeState bs;
    vstage_gcx_bridge_get_state(&bs);
    CHECK(bs.attached == true);
    CHECK(bs.packets_forwarded == 1u);

    uint32_t w = 0u, h = 0u;
    const uint8_t *px = vstage_host_get_rgba8(&w, &h);
    CHECK(px != NULL && w == 240u && h == 136u);
    const uint8_t *mid = px + ((h / 2u) * w + (w / 2u)) * 4u;
    CHECK(!(mid[0] == 0x08u && mid[1] == 0x10u && mid[2] == 0x18u));

    vstage_gcx_bridge_detach();
    vstage_mesh_destroy(m);
    vstage_shutdown();
}

int main(void) {
    test_mesh_audit_and_post();
    if (g_fails == 0) {
        printf("VitaStage Phase 2/3 tests: ALL PASSED\n");
        return 0;
    }
    fprintf(stderr, "VitaStage Phase 2/3 tests: %d FAILED\n", g_fails);
    return 1;
}
