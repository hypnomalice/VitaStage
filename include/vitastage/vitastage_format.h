/* SPDX-License-Identifier: MIT */
#ifndef VITASTAGE_FORMAT_H
#define VITASTAGE_FORMAT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * VitaStage Native Pre-Baked Mesh Format (.vmsh v1)
 *
 * Designed for zero-parsing GPU upload on PS Vita (and direct reading on PC host):
 *   [VstageMeshHeader]
 *   [VstageMeshSubmesh * submesh_count]
 *   [16-byte aligned VstageLitVertex * vertex_count]
 *   [16-byte aligned uint16_t * index_count]
 */
#define VSTAGE_MESH_MAGIC   0x48534D56u /* "VMSH" little-endian */
#define VSTAGE_MESH_VERSION 1u

typedef struct {
    uint32_t magic;          /* VSTAGE_MESH_MAGIC */
    uint32_t version;        /* VSTAGE_MESH_VERSION */
    uint32_t vertex_count;
    uint32_t index_count;
    uint32_t submesh_count;
    uint32_t vertex_offset;  /* Byte offset from file start (16-byte aligned) */
    uint32_t index_offset;   /* Byte offset from file start (16-byte aligned) */
    uint32_t flags;          /* Reserved (0) */
    float    bounds_cx;      /* Overall local bounding sphere center */
    float    bounds_cy;
    float    bounds_cz;
    float    bounds_radius;
} VstageMeshHeader;

typedef struct {
    uint32_t index_start;    /* First index in uint16_t index buffer */
    uint32_t index_count;    /* Number of triangle indices (multiple of 3) */
    uint16_t material_slot;  /* Caller material array slot index */
    uint16_t flags;          /* Reserved (0) */
    float    bounds_cx;      /* Per-submesh local bounding sphere */
    float    bounds_cy;
    float    bounds_cz;
    float    bounds_radius;
} VstageMeshSubmesh;

#ifdef __cplusplus
}
#endif

#endif /* VITASTAGE_FORMAT_H */
