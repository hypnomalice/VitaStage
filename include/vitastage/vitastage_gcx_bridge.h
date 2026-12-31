/* SPDX-License-Identifier: MIT */
#ifndef VITASTAGE_GCX_BRIDGE_H
#define VITASTAGE_GCX_BRIDGE_H

#include "vitastage.h"
#include "vitastage_post.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Opt-in bridge letting VitaGCX static recomp ports (e.g. Billy Hatcher, SMB2, Melee)
 * submit pre-transformed or world-space GX batches into VitaStage's Core-1 deferred
 * worker, TBDR post-FX pipeline (bloom / depth AO / DoF / mist), and PC host capture
 * without rewriting existing GX* call sites.
 *
 * Zero hard compile-time dependency on VitaGCX: callers convert their active GX
 * draw state into VstageGcxPacket and call vstage_gcx_submit_packet().
 */
typedef struct {
    VstageMat44          proj;
    VstageMat34          modelview;
    VstageMaterial       material;
    VstagePrimitive      prim;
    VstageVertexLayout   layout;
    const void          *vertices;
    uint32_t             vertex_count;
    const uint16_t      *indices;
    uint32_t             index_count;
    bool                 has_bounds;
    VstageBounds         bounds;
    bool                 cast_shadow;
} VstageGcxPacket;

typedef struct {
    bool             attached;
    uint32_t         packets_forwarded;
    VstagePostParams post_override;
    bool             use_post_override;
} VstageGcxBridgeState;

/** Attach the VitaGCX bridge (VitaStage must already be initialized). */
VstageResult vstage_gcx_bridge_attach(void);

/** Detach the VitaGCX bridge. */
void vstage_gcx_bridge_detach(void);

/** Configure optional TBDR post-FX applied automatically at vstage_gcx_bridge_end_frame(). */
void vstage_gcx_bridge_set_post(const VstagePostParams *post);

/** Begin a bridged VitaGCX frame (opens a VitaStage step and sets clear color/depth). */
VstageResult vstage_gcx_bridge_begin_frame(uint64_t frame_id, uint32_t clear_rgba8, float clear_depth);

/** Forward one VitaGCX draw packet into the active VitaStage step. */
VstageResult vstage_gcx_bridge_submit_packet(const VstageGcxPacket *pkt);

/** End a bridged VitaGCX frame (applies optional TBDR post-FX and dispatches Core-1 worker). */
VstageResult vstage_gcx_bridge_end_frame(void);

/** Query bridge statistics. */
void vstage_gcx_bridge_get_state(VstageGcxBridgeState *out_state);

#ifdef __cplusplus
}
#endif

#endif /* VITASTAGE_GCX_BRIDGE_H */
