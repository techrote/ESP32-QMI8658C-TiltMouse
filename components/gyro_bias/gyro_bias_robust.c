#include "tiltmouse/gyro_bias_robust.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

void tm_gyro_bias_robust_reset(tm_gyro_bias_robust_t *state)
{
    if (state != NULL) {
        memset(state, 0, sizeof(*state));
    }
}

static bool can_exclude(const tm_gyro_bias_robust_t *state,
                         const float accel[3], const float gyro[3], uint64_t now)
{
    const tm_gyro_bias_t *base = &state->baseline;
    if (accel == NULL || gyro == NULL || base->ready ||
        base->samples < TM_GYRO_BIAS_ROBUST_ANCHOR_SAMPLES ||
        base->samples >= TM_GYRO_BIAS_MAX_SAMPLES ||
        state->skipped_samples >= TM_GYRO_BIAS_ROBUST_MAX_SKIPPED ||
        state->previous_skipped || now <= base->last_us ||
        now - base->last_us > TM_GYRO_BIAS_MAX_GAP_US) {
        return false;
    }
    float norm_sq = 0.0f;
    bool span_violation = false;
    for (size_t i = 0; i < 3; ++i) {
        if (!isfinite(accel[i]) || !isfinite(gyro[i]) || fabsf(gyro[i]) > 16.0f) {
            return false;
        }
        norm_sq += accel[i] * accel[i];
        span_violation = span_violation ||
            fmaxf(base->accel_max[i], accel[i]) -
                fminf(base->accel_min[i], accel[i]) > 0.10f ||
            fmaxf(base->gyro_max[i], gyro[i]) -
                fminf(base->gyro_min[i], gyro[i]) > 4.0f;
    }
    return isfinite(norm_sq) && norm_sq >= 0.75f * 0.75f &&
        norm_sq <= 1.25f * 1.25f && span_violation;
}

tm_gyro_bias_result_t tm_gyro_bias_robust_update(
    tm_gyro_bias_robust_t *state, const float accel_g[3], const float gyro_dps[3],
    uint64_t timestamp_us, float corrected_dps[3])
{
    if (corrected_dps != NULL) {
        memset(corrected_dps, 0, 3 * sizeof(float));
    }
    if (state == NULL) {
        return TM_GYRO_BIAS_INVALID_SAMPLE;
    }
    if (corrected_dps != NULL &&
        can_exclude(state, accel_g, gyro_dps, timestamp_us)) {
        ++state->skipped_samples;
        if (state->skipped_total != UINT32_MAX) {
            ++state->skipped_total;
        }
        state->previous_skipped = true;
        state->last_skipped_us = timestamp_us;
        state->baseline.last_us = timestamp_us;
        return TM_GYRO_BIAS_PENDING;
    }
    const uint32_t previous_rejected = state->baseline.rejected_windows;
    const uint64_t previous_first = state->baseline.first_us;
    const bool was_ready = state->baseline.ready;
    tm_gyro_bias_result_t result = tm_gyro_bias_update(&state->baseline,
        accel_g, gyro_dps, timestamp_us, corrected_dps);
    if (state->baseline.rejected_windows != previous_rejected ||
        state->baseline.first_us != previous_first ||
        state->baseline.samples == 0) {
        state->skipped_samples = 0;
        state->last_skipped_us = 0;
    }
    state->previous_skipped = false;
    if (!was_ready && result == TM_GYRO_BIAS_READY && state->last_skipped_us != 0 &&
        timestamp_us - state->last_skipped_us < TM_GYRO_BIAS_ROBUST_CLEAN_TAIL_US) {
        state->baseline.ready = false;
        state->baseline.qualified_us = 0;
        memset(state->baseline.bias_dps, 0, sizeof(state->baseline.bias_dps));
        memset(corrected_dps, 0, 3 * sizeof(float));
        result = TM_GYRO_BIAS_PENDING;
    }
    return result;
}
