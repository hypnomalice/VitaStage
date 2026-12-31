/* SPDX-License-Identifier: MIT */
#include "vstage_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

VstageMesh *vstage_mesh_create_mem(const void *vmsh_bytes, size_t size_bytes) {
    if (!vstage_is_initialized() || !vmsh_bytes || size_bytes < sizeof(VstageMeshHeader)) {
        return NULL;
    }

    VstageMeshHeader hdr;
    memcpy(&hdr, vmsh_bytes, sizeof(hdr));
    if (hdr.magic != VSTAGE_MESH_MAGIC || hdr.version != VSTAGE_MESH_VERSION) {
        return NULL;
    }
    if (hdr.vertex_count == 0u || hdr.index_count == 0u || hdr.submesh_count == 0u) {
        return NULL;
    }
    if ((hdr.vertex_offset & 3u) != 0u || (hdr.index_offset & 1u) != 0u) {
        return NULL;
    }
    if ((size_t)hdr.submesh_count > (size_bytes - sizeof(VstageMeshHeader)) / sizeof(VstageMeshSubmesh) ||
        hdr.vertex_offset > size_bytes ||
        (size_t)hdr.vertex_count  > (size_bytes - hdr.vertex_offset) / sizeof(VstageLitVertex) ||
        hdr.index_offset  > size_bytes ||
        (size_t)hdr.index_count   > (size_bytes - hdr.index_offset) / sizeof(uint16_t)) {
        return NULL;
    }

    size_t sub_bytes = (size_t)hdr.submesh_count * sizeof(VstageMeshSubmesh);

    VstageMesh *m = (VstageMesh *)calloc(1u, sizeof(VstageMesh));
    if (!m) return NULL;

    m->submeshes = (VstageMeshSubmesh *)malloc(sub_bytes);
    if (!m->submeshes) {
        free(m);
        return NULL;
    }

    const uint8_t *base = (const uint8_t *)vmsh_bytes;
    memcpy(m->submeshes, base + sizeof(VstageMeshHeader), sub_bytes);

    for (uint32_t s = 0u; s < hdr.submesh_count; ++s) {
        const VstageMeshSubmesh *sm = &m->submeshes[s];
        if (sm->index_start > hdr.index_count ||
            sm->index_count > hdr.index_count - sm->index_start) {
            free(m->submeshes);
            free(m);
            return NULL;
        }
    }

    m->vertex_count  = hdr.vertex_count;
    m->index_count   = hdr.index_count;
    m->submesh_count = hdr.submesh_count;
    m->bounds.cx     = hdr.bounds_cx;
    m->bounds.cy     = hdr.bounds_cy;
    m->bounds.cz     = hdr.bounds_cz;
    m->bounds.radius = hdr.bounds_radius;

    const VstageLitVertex *verts = (const VstageLitVertex *)(base + hdr.vertex_offset);
    const uint16_t *indices      = (const uint16_t *)(base + hdr.index_offset);

    for (uint32_t i = 0u; i < hdr.index_count; ++i) {
        if ((uint32_t)indices[i] >= hdr.vertex_count) {
            free(m->submeshes);
            free(m);
            return NULL;
        }
    }

    if (vstage_backend_mesh_upload(m, verts, hdr.vertex_count, indices, hdr.index_count) != VSTAGE_OK) {
        free(m->submeshes);
        free(m);
        return NULL;
    }
    return m;
}

VstageMesh *vstage_mesh_load_file(const char *path) {
    if (!path) return NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz <= 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    void *buf = malloc((size_t)sz);
    if (!buf) { fclose(f); return NULL; }
    size_t rd = fread(buf, 1u, (size_t)sz, f);
    fclose(f);
    if (rd != (size_t)sz) { free(buf); return NULL; }
    VstageMesh *m = vstage_mesh_create_mem(buf, (size_t)sz);
    free(buf);
    return m;
}

void vstage_mesh_destroy(VstageMesh *mesh) {
    if (!mesh) return;
    vstage_backend_mesh_release(mesh);
    free(mesh->submeshes);
    free(mesh->cpu_verts);
    free(mesh->cpu_indices);
    free(mesh);
}

VstageBounds vstage_mesh_bounds(const VstageMesh *mesh) {
    if (!mesh) {
        VstageBounds z = {0.0f, 0.0f, 0.0f, 0.0f};
        return z;
    }
    return mesh->bounds;
}

uint32_t vstage_mesh_submesh_count(const VstageMesh *mesh) {
    return mesh ? mesh->submesh_count : 0u;
}
