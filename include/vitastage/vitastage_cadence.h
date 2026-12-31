/* SPDX-License-Identifier: MIT */
#ifndef VITASTAGE_CADENCE_H
#define VITASTAGE_CADENCE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VSTAGE_CADENCE_60_NATIVE = 0, /* 1 render frame per step (60 Hz logic -> 60 FPS) */
    VSTAGE_CADENCE_30_TO_60  = 1, /* 2 render frames per step (30 Hz logic -> 60 FPS via interpolation) */
    VSTAGE_CADENCE_30_LOCKED = 2, /* 1 render frame per step paced to 30 FPS */
    VSTAGE_CADENCE_AUTO      = 3  /* Starts in 30->60, drops to 30-locked with hysteresis if GPU overruns */
} VstageCadenceMode;

typedef struct {
    VstageCadenceMode requested_mode;
    VstageCadenceMode active_mode;
    uint32_t          overrun_streak;
    uint32_t          recovery_streak;
    uint32_t          overrun_threshold;   /* Default: 6 consecutive frames > budget_ms */
    uint32_t          recovery_threshold;  /* Default: 45 consecutive frames < budget_ms * 0.78 */
    float             target_frame_ms;     /* Default: 16.6667f */
    uint64_t          presented_frames;
    uint64_t          interpolated_frames;
} VstageCadence;

/** Initialize cadence state with balanced hysteresis defaults. */
void vstage_cadence_init(VstageCadence *c, VstageCadenceMode mode);

/** Change requested cadence mode at runtime. */
void vstage_cadence_set_mode(VstageCadence *c, VstageCadenceMode mode);

/**
 * Return how many display sub-frames (1 or 2) should be rendered for the current game step,
 * and write their interpolation alphas into `out_alphas` (capacity >= 2).
 *  - Native 60 / Locked 30: returns 1, out_alphas[0] = 1.0f
 *  - 30->60 interpolated:   returns 2, out_alphas[0] = 0.5f, out_alphas[1] = 1.0f
 */
uint32_t vstage_cadence_subframes(const VstageCadence *c, float out_alphas[2]);

/** Feed measured frame duration (ms) to update AUTO hysteresis and counters. */
void vstage_cadence_record_frame(VstageCadence *c, float frame_ms, bool was_interpolated);

#ifdef __cplusplus
}
#endif

#endif /* VITASTAGE_CADENCE_H */
