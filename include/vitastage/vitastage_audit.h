/* SPDX-License-Identifier: MIT */
#ifndef VITASTAGE_AUDIT_H
#define VITASTAGE_AUDIT_H

#include "vitastage.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint64_t step_id;
    uint32_t entry_count;
    uint32_t draws_total;
    uint32_t draws_shadow_casters;
    uint32_t draws_opaque;
    uint32_t draws_alpha_test;
    uint32_t draws_transparent;
    uint32_t draws_water;
    uint32_t arena_used_bytes;
    uint32_t arena_capacity_bytes;
} VstageAuditSummary;

/** Inspect the most recently completed step without re-rendering. */
VstageResult vstage_audit_last_step(VstageAuditSummary *out_summary);

/** Write a human-readable trace of the most recently completed step to a text file. */
VstageResult vstage_audit_dump_txt(const char *path);

#ifdef __cplusplus
}
#endif

#endif /* VITASTAGE_AUDIT_H */
