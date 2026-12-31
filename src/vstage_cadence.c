/* SPDX-License-Identifier: MIT */
#include "vitastage/vitastage_cadence.h"

#include <string.h>

void vstage_cadence_init(VstageCadence *c, VstageCadenceMode mode) {
    if (!c) return;
    memset(c, 0, sizeof(*c));
    c->requested_mode     = mode;
    c->active_mode        = (mode == VSTAGE_CADENCE_AUTO) ? VSTAGE_CADENCE_30_TO_60 : mode;
    c->overrun_threshold  = 6u;
    c->recovery_threshold = 45u;
    c->target_frame_ms    = 16.6667f;
}

void vstage_cadence_set_mode(VstageCadence *c, VstageCadenceMode mode) {
    if (!c) return;
    c->requested_mode  = mode;
    c->active_mode     = (mode == VSTAGE_CADENCE_AUTO) ? VSTAGE_CADENCE_30_TO_60 : mode;
    c->overrun_streak  = 0u;
    c->recovery_streak = 0u;
}

uint32_t vstage_cadence_subframes(const VstageCadence *c, float out_alphas[2]) {
    if (!c || !out_alphas) return 0u;
    if (c->active_mode == VSTAGE_CADENCE_30_TO_60) {
        out_alphas[0] = 0.5f;
        out_alphas[1] = 1.0f;
        return 2u;
    }
    out_alphas[0] = 1.0f;
    out_alphas[1] = 1.0f;
    return 1u;
}

void vstage_cadence_record_frame(VstageCadence *c, float frame_ms, bool was_interpolated) {
    if (!c) return;
    c->presented_frames++;
    if (was_interpolated) {
        c->interpolated_frames++;
    }
    if (c->requested_mode != VSTAGE_CADENCE_AUTO) {
        return;
    }
    if (c->active_mode == VSTAGE_CADENCE_30_TO_60) {
        if (frame_ms > c->target_frame_ms) {
            c->overrun_streak++;
            c->recovery_streak = 0u;
            if (c->overrun_streak >= c->overrun_threshold) {
                c->active_mode    = VSTAGE_CADENCE_30_LOCKED;
                c->overrun_streak = 0u;
            }
        } else {
            c->overrun_streak = 0u;
        }
    } else if (c->active_mode == VSTAGE_CADENCE_30_LOCKED) {
        if (frame_ms < c->target_frame_ms * 0.78f) {
            c->recovery_streak++;
            if (c->recovery_streak >= c->recovery_threshold) {
                c->active_mode     = VSTAGE_CADENCE_30_TO_60;
                c->recovery_streak = 0u;
            }
        } else {
            c->recovery_streak = 0u;
        }
    }
}
