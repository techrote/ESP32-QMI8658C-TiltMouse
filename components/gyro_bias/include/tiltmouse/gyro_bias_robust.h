#pragma once

#include "tiltmouse/gyro_bias.h"

#define TM_GYRO_BIAS_ROBUST_MAX_SKIPPED 2u
#define TM_GYRO_BIAS_ROBUST_CLEAN_TAIL_US UINT64_C(256000)
#define TM_GYRO_BIAS_ROBUST_ANCHOR_SAMPLES 32u

typedef struct {
    /* Same bounds, mean, frozen offset and observer fields as the reference. */
    tm_gyro_bias_t baseline;
    uint64_t last_skipped_us;
    uint32_t skipped_samples;
    uint32_t skipped_total;
    bool previous_skipped;
} tm_gyro_bias_robust_t;

/* Experimental only. At most two isolated span outliers may be excluded from
 * an otherwise original-bound window, after 32 anchor samples. Absolute raw
 * guards, accepted sample count and time are never relaxed; the final 256 ms
 * must be clean. Invalid/future-discontinuous data still discards calibration.
 * Offset remains frozen once ready, including during BOOT recenter. */
void tm_gyro_bias_robust_reset(tm_gyro_bias_robust_t *state);
tm_gyro_bias_result_t tm_gyro_bias_robust_update(
    tm_gyro_bias_robust_t *state, const float accel_g[3], const float gyro_dps[3],
    uint64_t timestamp_us, float corrected_dps[3]);
