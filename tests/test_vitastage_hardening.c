/* SPDX-License-Identifier: MIT */
/* Hardening, fuzz/edge-case, and stress regression tests for VitaStage v1.1.0 */
#include <vitastage/vitastage.h>
#include <vitastage/vitastage_audit.h>
#include <vitastage/vitastage_gcx_bridge.h>

#undef NDEBUG
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void test_malformed_vmsh(void) {
    /* 1. Truncated / NULL */
    assert(vstage_mesh_create_mem(NULL, 128u) == NULL);
    uint8_t tiny[8] = {0};
    assert(vstage_mesh_create_mem(tiny, sizeof(tiny)) == NULL);

    /* Build a valid minimal 1-triangle .vmsh first */
    uint8_t blob[512];
    memset(blob, 0, sizeof(blob));
    VstageMeshHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic         = VSTAGE_MESH_MAGIC;
    hdr.version       = VSTAGE_MESH_VERSION;
    hdr.vertex_count  = 3u;
    hdr.index_count   = 3u;
    hdr.submesh_count = 1u;
    hdr.vertex_offset = 128u;
    hdr.index_offset  = 320u;

    VstageMeshSubmesh sm;
    memset(&sm, 0, sizeof(sm));
    sm.index_start   = 0u;
    sm.index_count   = 3u;
    sm.material_slot = 0u;
    sm.bounds_radius = 1.0f;

    uint16_t idx[3] = { 0u, 1u, 2u };
    memcpy(blob, &hdr, sizeof(hdr));
    memcpy(blob + sizeof(hdr), &sm, sizeof(sm));
    memcpy(blob + hdr.index_offset, idx, sizeof(idx));

    /* Valid baseline must succeed */
    VstageMesh *ok_mesh = vstage_mesh_create_mem(blob, sizeof(blob));
    assert(ok_mesh != NULL);
    vstage_mesh_destroy(ok_mesh);

    /* 2. Bad magic */
    uint8_t bad[512];
    memcpy(bad, blob, sizeof(blob));
    bad[0] ^= 0xFFu;
    assert(vstage_mesh_create_mem(bad, sizeof(bad)) == NULL);

    /* 3. Misaligned vertex_offset */
    memcpy(bad, blob, sizeof(blob));
    VstageMeshHeader h2 = hdr;
    h2.vertex_offset = 129u;
    memcpy(bad, &h2, sizeof(h2));
    assert(vstage_mesh_create_mem(bad, sizeof(bad)) == NULL);

    /* 4. Misaligned index_offset */
    memcpy(bad, blob, sizeof(blob));
    h2 = hdr;
    h2.index_offset = 321u;
    memcpy(bad, &h2, sizeof(h2));
    assert(vstage_mesh_create_mem(bad, sizeof(bad)) == NULL);

    /* 5. Submesh index_start + index_count out of bounds */
    memcpy(bad, blob, sizeof(blob));
    VstageMeshSubmesh sm_oob = sm;
    sm_oob.index_start = 2u;
    sm_oob.index_count = 3u; /* 2 + 3 > 3 */
    memcpy(bad + sizeof(hdr), &sm_oob, sizeof(sm_oob));
    assert(vstage_mesh_create_mem(bad, sizeof(bad)) == NULL);

    /* 6. Submesh integer overflow in start + count */
    memcpy(bad, blob, sizeof(blob));
    sm_oob.index_start = 0xFFFFFFFEu;
    sm_oob.index_count = 4u;
    memcpy(bad + sizeof(hdr), &sm_oob, sizeof(sm_oob));
    assert(vstage_mesh_create_mem(bad, sizeof(bad)) == NULL);

    /* 7. Out-of-range vertex index in IBO */
    memcpy(bad, blob, sizeof(blob));
    uint16_t bad_idx[3] = { 0u, 1u, 3u }; /* vertex_count == 3 */
    memcpy(bad + hdr.index_offset, bad_idx, sizeof(bad_idx));
    assert(vstage_mesh_create_mem(bad, sizeof(bad)) == NULL);

    /* 8. Overflowing submesh_count */
    memcpy(bad, blob, sizeof(blob));
    h2 = hdr;
    h2.submesh_count = 0xFFFFFFFFu;
    memcpy(bad, &h2, sizeof(h2));
    assert(vstage_mesh_create_mem(bad, sizeof(bad)) == NULL);
}

static void test_gcx_bridge_proj_dedup_and_capacity(void) {
    assert(vstage_gcx_bridge_attach() == VSTAGE_OK);

    static const VstagePlainVertex tri[3] = {
        { -0.2f, -0.2f, -2.0f, 255, 100, 100, 255 },
        {  0.2f, -0.2f, -2.0f, 100, 255, 100, 255 },
        {  0.0f,  0.2f, -2.0f, 100, 100, 255, 255 }
    };
    VstageMat44 proj = vstage_mat44_perspective(0.9f, 960.0f / 544.0f, 0.1f, 50.0f);
    VstageMat34 mv   = vstage_mat34_identity();
    VstageMaterial mat;
    vstage_material_defaults(&mat);
    mat.shader = VSTAGE_SHADER_UNLIT_COLOR;

    VstageGcxPacket pkt;
    memset(&pkt, 0, sizeof(pkt));
    pkt.material     = mat;
    pkt.proj         = proj;
    pkt.modelview    = mv;
    pkt.prim         = VSTAGE_PRIM_TRIANGLES;
    pkt.layout       = VSTAGE_VTX_PLAIN;
    pkt.vertices     = tri;
    pkt.vertex_count = 3u;

    /* Submit 3,000 packets with the same projection: without proj dedup this
     * would consume 6,001 entries and overflow VSTAGE_MAX_ENTRIES (4096). */
    assert(vstage_gcx_bridge_begin_frame(10u, 0x101018FFu, 1.0f) == VSTAGE_OK);
    for (uint32_t i = 0u; i < 3000u; ++i) {
        assert(vstage_gcx_bridge_submit_packet(&pkt) == VSTAGE_OK);
    }
    assert(vstage_gcx_bridge_end_frame() == VSTAGE_OK);

    VstageGcxBridgeState bst;
    vstage_gcx_bridge_get_state(&bst);
    assert(bst.packets_forwarded == 3000u);

    VstageAuditSummary sum;
    assert(vstage_audit_last_step(&sum) == VSTAGE_OK);
    /* Expect 1 CLEAR + 1 CAMERA + 3000 DRAW = 3002 entries (not 6001!) */
    assert(sum.entry_count == 3002u);
    assert(sum.draws_total == 3000u);

    vstage_gcx_bridge_detach();
}

static void test_arena_exhaustion_recovery(void) {
    vstage_shutdown();

    /* Minimum 64 KiB arena: 2000 poses * 48 B = 96 KiB -> must hit VSTAGE_ERR_ARENA_FULL cleanly */
    VstageConfig cfg;
    vstage_config_defaults(&cfg);
    cfg.width            = 160u;
    cfg.height           = 96u;
    cfg.step_arena_bytes = 64u * 1024u;
    cfg.cadence          = VSTAGE_CADENCE_60_NATIVE;
    assert(vstage_init(&cfg) == VSTAGE_OK);

    static const VstagePlainVertex tri[3] = {
        { 0.0f, 0.5f, -2.0f, 255, 255, 255, 255 },
        {-0.5f,-0.5f, -2.0f, 255, 255, 255, 255 },
        { 0.5f,-0.5f, -2.0f, 255, 255, 255, 255 }
    };
    VstageMaterial mat;
    vstage_material_defaults(&mat);
    mat.shader = VSTAGE_SHADER_UNLIT_COLOR;
    VstageMat34 m = vstage_mat34_identity();
    VstagePose p = { &m, NULL, 1u, 0u };

    assert(vstage_begin_step(1u) == VSTAGE_OK);
    int hit_full = 0;
    for (int i = 0; i < 2000; ++i) {
        VstageResult r = vstage_draw_batch(&mat, &p, VSTAGE_PRIM_TRIANGLES, VSTAGE_VTX_PLAIN,
                                           tri, 3u, NULL, 0u, NULL);
        if (r == VSTAGE_ERR_ARENA_FULL) { hit_full = 1; break; }
        assert(r == VSTAGE_OK);
    }
    assert(hit_full == 1);
    /* Ending the step and starting a fresh step must still succeed cleanly */
    assert(vstage_end_step() == VSTAGE_OK);
    assert(vstage_begin_step(2u) == VSTAGE_OK);
    assert(vstage_draw_batch(&mat, &p, VSTAGE_PRIM_TRIANGLES, VSTAGE_VTX_PLAIN,
                             tri, 3u, NULL, 0u, NULL) == VSTAGE_OK);
    assert(vstage_end_step() == VSTAGE_OK);
}

static void test_cadence_hysteresis_and_moving_shadow(void) {
    VstageCadence cad;
    vstage_cadence_init(&cad, VSTAGE_CADENCE_AUTO);
    float alphas[2] = {0};
    assert(vstage_cadence_subframes(&cad, alphas) == 2u);
    assert(fabsf(alphas[0] - 0.5f) < 1e-4f && fabsf(alphas[1] - 1.0f) < 1e-4f);

    /* Simulate 6 consecutive overruns (> 16.67ms) -> must drop to 30_LOCKED */
    for (int i = 0; i < 6; ++i) {
        vstage_cadence_record_frame(&cad, 21.0f, true);
    }
    assert(cad.active_mode == VSTAGE_CADENCE_30_LOCKED);
    assert(vstage_cadence_subframes(&cad, alphas) == 1u);

    /* Simulate 45 consecutive fast frames (< 16.67 * 0.78) -> must recover to 30_TO_60 */
    for (int i = 0; i < 45; ++i) {
        vstage_cadence_record_frame(&cad, 8.0f, false);
    }
    assert(cad.active_mode == VSTAGE_CADENCE_30_TO_60);
    assert(vstage_cadence_subframes(&cad, alphas) == 2u);

    /* Moving-vertex shadow caster at alpha=0.5 vs alpha=1.0 must shift rendered shadow/geometry */
    VstageMovingVertex mv_tri[3] = {
        { -0.4f,  0.4f, -2.0f, vstage_movement(0.5f, 0.0f, 0.0f), 0.0f, 0.0f, 255, 255, 255, 255 },
        { -0.4f, -0.4f, -2.0f, vstage_movement(0.5f, 0.0f, 0.0f), 0.0f, 1.0f, 255, 255, 255, 255 },
        {  0.4f,  0.0f, -2.0f, vstage_movement(0.5f, 0.0f, 0.0f), 1.0f, 0.5f, 255, 255, 255, 255 }
    };
    VstageMaterial mat;
    vstage_material_defaults(&mat);
    mat.shader = VSTAGE_SHADER_UNLIT_TEX;
    mat.flags  = VSTAGE_MAT_FLAG_CAST_SHADOW;
    VstageMat44 proj = vstage_mat44_perspective(1.0f, 160.0f / 96.0f, 0.1f, 20.0f);
    VstageMat34 id   = vstage_mat34_identity();
    VstagePose p     = { &id, NULL, 1u, 0u };
    VstageShadowConfig shd;
    vstage_shadow_defaults(&shd);
    shd.enabled = true;

    assert(vstage_begin_step(99u) == VSTAGE_OK);
    vstage_clear(0x000000FFu, 1.0f, 0u);
    vstage_camera(&proj, &id, NULL);
    vstage_shadow(&shd);
    assert(vstage_draw_batch(&mat, &p, VSTAGE_PRIM_TRIANGLES, VSTAGE_VTX_MOVING,
                             mv_tri, 3u, NULL, 0u, NULL) == VSTAGE_OK);
    assert(vstage_end_step() == VSTAGE_OK);
    assert(vstage_render_subframe(0.5f) == VSTAGE_OK);
    uint32_t w = 0u, h = 0u;
    const uint8_t *fb_mid = vstage_host_get_rgba8(&w, &h);
    assert(fb_mid != NULL && w == 160u && h == 96u);
    uint8_t mid_copy[160u * 96u * 4u];
    memcpy(mid_copy, fb_mid, sizeof(mid_copy));
    assert(vstage_render_subframe(1.0f) == VSTAGE_OK);
    const uint8_t *fb_now = vstage_host_get_rgba8(&w, &h);
    assert(memcmp(mid_copy, fb_now, sizeof(mid_copy)) != 0);
}

int main(void) {
    VstageConfig cfg;
    vstage_config_defaults(&cfg);
    cfg.width            = 160u;
    cfg.height           = 96u;
    cfg.cadence          = VSTAGE_CADENCE_60_NATIVE;
    cfg.step_arena_bytes = 2u * 1024u * 1024u;
    assert(vstage_init(&cfg) == VSTAGE_OK);

    test_malformed_vmsh();
    test_gcx_bridge_proj_dedup_and_capacity();
    test_cadence_hysteresis_and_moving_shadow();
    test_arena_exhaustion_recovery();

    vstage_shutdown();
    printf("[PASS] test_vitastage_hardening\n");
    return 0;
}
