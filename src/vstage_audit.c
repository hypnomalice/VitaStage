/* SPDX-License-Identifier: MIT */
#include "vstage_internal.h"
#include "vitastage/vitastage_gcx_bridge.h"

#include <stdio.h>
#include <string.h>

/* =========================================================================
 * Step Audit Inspection & Trace Dump
 * ========================================================================= */

static void tally_mat(const VstageMaterial *mat, uint32_t mult, VstageAuditSummary *s) {
    s->draws_total += mult;
    if (mat->flags & VSTAGE_MAT_FLAG_CAST_SHADOW) s->draws_shadow_casters += mult;
    if (mat->shader == VSTAGE_SHADER_WATER) s->draws_water += mult;
    else if (mat->shader == VSTAGE_SHADER_ALPHATEST_TEX) s->draws_alpha_test += mult;
    else if (mat->blend != VSTAGE_BLEND_OPAQUE) s->draws_transparent += mult;
    else s->draws_opaque += mult;
}

VstageResult vstage_audit_last_step(VstageAuditSummary *out_summary) {
    if (!out_summary) return VSTAGE_ERR_INVALID_ARG;
    const VstageStepSlot *slot = vstage_get_last_completed_slot();
    if (!slot) return VSTAGE_ERR_STATE;

    memset(out_summary, 0, sizeof(*out_summary));
    out_summary->step_id              = slot->step_id;
    out_summary->entry_count          = slot->entry_count;
    out_summary->arena_used_bytes     = (uint32_t)slot->arena_used;
    out_summary->arena_capacity_bytes = (uint32_t)slot->arena_cap;

    for (uint32_t i = 0; i < slot->entry_count; ++i) {
        const VstageEntry *e = &slot->entries[i];
        if (e->type == VSTAGE_ENT_DRAW) {
            tally_mat(&e->u.draw.mat, (uint32_t)e->u.draw.pose_count, out_summary);
        } else if (e->type == VSTAGE_ENT_MESH && e->u.mesh.mesh) {
            const VstageMesh *m = e->u.mesh.mesh;
            for (uint32_t s = 0; s < m->submesh_count; ++s) {
                uint32_t ms = m->submeshes[s].material_slot;
                if (ms >= e->u.mesh.material_count) ms = e->u.mesh.material_count - 1u;
                tally_mat(&e->u.mesh.materials[ms], (uint32_t)e->u.mesh.pose_count, out_summary);
            }
        }
    }
    return VSTAGE_OK;
}

VstageResult vstage_audit_dump_txt(const char *path) {
    if (!path) return VSTAGE_ERR_INVALID_ARG;
    const VstageStepSlot *slot = vstage_get_last_completed_slot();
    if (!slot) return VSTAGE_ERR_STATE;

    FILE *f = fopen(path, "w");
    if (!f) return VSTAGE_ERR_IO;

    fprintf(f, "VitaStage Step Audit (step=%llu entries=%u arena=%zu/%zu bytes)\n",
            (unsigned long long)slot->step_id, slot->entry_count,
            slot->arena_used, slot->arena_cap);

    for (uint32_t i = 0; i < slot->entry_count; ++i) {
        const VstageEntry *e = &slot->entries[i];
        switch (e->type) {
            case VSTAGE_ENT_VIEWPORT:
                fprintf(f, "  [%03u] VIEWPORT (%d,%d %dx%d)\n", i, e->u.rect.x, e->u.rect.y, e->u.rect.w, e->u.rect.h);
                break;
            case VSTAGE_ENT_SCISSOR:
                fprintf(f, "  [%03u] SCISSOR (%d,%d %dx%d)\n", i, e->u.rect.x, e->u.rect.y, e->u.rect.w, e->u.rect.h);
                break;
            case VSTAGE_ENT_CLEAR:
                fprintf(f, "  [%03u] CLEAR rgba=0x%08X depth=%.3f stencil=%u\n",
                        i, e->u.clear.rgba8, e->u.clear.depth, (unsigned)e->u.clear.stencil);
                break;
            case VSTAGE_ENT_TIME:
                fprintf(f, "  [%03u] TIME %.3fs\n", i, e->u.time.seconds);
                break;
            case VSTAGE_ENT_CAMERA:
                fprintf(f, "  [%03u] CAMERA interp=%s\n", i, e->u.camera.has_before ? "yes" : "no");
                break;
            case VSTAGE_ENT_LIGHT:
                fprintf(f, "  [%03u] LIGHT dir=(%.2f,%.2f,%.2f)\n",
                        i, e->u.light.light.dir[0], e->u.light.light.dir[1], e->u.light.light.dir[2]);
                break;
            case VSTAGE_ENT_FOG:
                fprintf(f, "  [%03u] FOG enabled=%d range=[%.1f..%.1f]\n",
                        i, (int)e->u.fog.fog.enabled, e->u.fog.fog.start, e->u.fog.fog.end);
                break;
            case VSTAGE_ENT_SHADOW:
                fprintf(f, "  [%03u] SHADOW enabled=%d extent=%.1f strength=%.2f\n",
                        i, (int)e->u.shadow.shadow.enabled, e->u.shadow.shadow.ortho_extent, e->u.shadow.shadow.strength);
                break;
            case VSTAGE_ENT_POST:
                fprintf(f, "  [%03u] POST bloom=%d ao=%d dof=%d mist=%d exp=%.2f\n",
                        i, (int)e->u.post.post.bloom_enabled, (int)e->u.post.post.ao_enabled,
                        (int)e->u.post.post.dof_enabled, (int)e->u.post.post.mist_enabled,
                        e->u.post.post.exposure);
                break;
            case VSTAGE_ENT_DRAW:
                fprintf(f, "  [%03u] DRAW_BATCH shader=%d blend=%d poses=%u verts=%u idx=%u shadow_cast=%d\n",
                        i, (int)e->u.draw.mat.shader, (int)e->u.draw.mat.blend,
                        (unsigned)e->u.draw.pose_count, e->u.draw.vertex_count, e->u.draw.index_count,
                        (int)((e->u.draw.mat.flags & VSTAGE_MAT_FLAG_CAST_SHADOW) != 0u));
                break;
            case VSTAGE_ENT_MESH:
                fprintf(f, "  [%03u] DRAW_MESH submeshes=%u poses=%u verts=%u\n",
                        i, e->u.mesh.mesh ? e->u.mesh.mesh->submesh_count : 0u,
                        (unsigned)e->u.mesh.pose_count,
                        e->u.mesh.mesh ? e->u.mesh.mesh->vertex_count : 0u);
                break;
        }
    }
    fclose(f);
    return VSTAGE_OK;
}

/* =========================================================================
 * Opt-In VitaGCX Bridge (For Static Recomp Ports)
 * ========================================================================= */

static VstageGcxBridgeState g_gcx_bridge;
static VstageMat44          g_gcx_last_proj;
static bool                 g_gcx_has_last_proj;

VstageResult vstage_gcx_bridge_attach(void) {
    if (!vstage_is_initialized()) return VSTAGE_ERR_NOT_INIT;
    memset(&g_gcx_bridge, 0, sizeof(g_gcx_bridge));
    g_gcx_has_last_proj = false;
    vstage_post_defaults(&g_gcx_bridge.post_override);
    g_gcx_bridge.attached = true;
    return VSTAGE_OK;
}

void vstage_gcx_bridge_detach(void) {
    memset(&g_gcx_bridge, 0, sizeof(g_gcx_bridge));
    g_gcx_has_last_proj = false;
}

void vstage_gcx_bridge_set_post(const VstagePostParams *post) {
    if (!g_gcx_bridge.attached) return;
    if (post) {
        g_gcx_bridge.post_override = *post;
        g_gcx_bridge.use_post_override = true;
    } else {
        g_gcx_bridge.use_post_override = false;
    }
}

VstageResult vstage_gcx_bridge_begin_frame(uint64_t frame_id, uint32_t clear_rgba8, float clear_depth) {
    if (!g_gcx_bridge.attached) return VSTAGE_ERR_STATE;
    g_gcx_bridge.packets_forwarded = 0u;
    g_gcx_has_last_proj = false;
    VstageResult r = vstage_begin_step(frame_id);
    if (r != VSTAGE_OK) return r;
    vstage_clear(clear_rgba8, clear_depth, 0u);
    return VSTAGE_OK;
}

VstageResult vstage_gcx_bridge_submit_packet(const VstageGcxPacket *pkt) {
    if (!g_gcx_bridge.attached) return VSTAGE_ERR_STATE;
    if (!pkt || !pkt->vertices || pkt->vertex_count == 0u) return VSTAGE_ERR_INVALID_ARG;

    /* GX packets already provide eye-space modelview + projection directly; deduplicate unchanged proj */
    if (!g_gcx_has_last_proj || memcmp(&g_gcx_last_proj, &pkt->proj, sizeof(VstageMat44)) != 0) {
        vstage_flat(&pkt->proj);
        g_gcx_last_proj     = pkt->proj;
        g_gcx_has_last_proj = true;
    }

    VstageMaterial mat = pkt->material;
    if (pkt->cast_shadow) {
        mat.flags |= VSTAGE_MAT_FLAG_CAST_SHADOW;
    }

    VstagePose p;
    p.now    = &pkt->modelview;
    p.before = NULL;
    p.count  = 1u;
    p.flags  = VSTAGE_POSE_FLAG_EYE_SPACE;

    VstageResult r = vstage_draw_batch(&mat, &p, pkt->prim, pkt->layout,
                                       pkt->vertices, pkt->vertex_count,
                                       pkt->indices, pkt->index_count,
                                       pkt->has_bounds ? &pkt->bounds : NULL);
    if (r == VSTAGE_OK) {
        g_gcx_bridge.packets_forwarded++;
    }
    return r;
}

VstageResult vstage_gcx_bridge_end_frame(void) {
    if (!g_gcx_bridge.attached) return VSTAGE_ERR_STATE;
    if (g_gcx_bridge.use_post_override) {
        vstage_post(&g_gcx_bridge.post_override);
    }
    return vstage_end_step();
}

void vstage_gcx_bridge_get_state(VstageGcxBridgeState *out_state) {
    if (!out_state) return;
    *out_state = g_gcx_bridge;
}
