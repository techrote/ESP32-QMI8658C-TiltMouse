#include "tiltmouse/neutral_confidence.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

#define TM_NEUTRAL_RAD_TO_DEG 57.295779513082320876f

void tiltmouse_neutral_confidence_reset(tiltmouse_neutral_confidence_t *state)
{
    if (state != NULL) {
        memset(state, 0, sizeof(*state));
    }
}

bool tiltmouse_neutral_confidence_update(
    tiltmouse_neutral_confidence_t *state,
    const tiltmouse_imu_sample_t *sample)
{
    if (state == NULL) {
        return false;
    }
    if (sample == NULL || sample->timestamp_us == 0 ||
        (state->last_us != 0 && sample->timestamp_us <= state->last_us)) {
        tiltmouse_neutral_confidence_reset(state);
        return false;
    }
    if (state->last_us != 0 &&
        sample->timestamp_us - state->last_us > TM_NEUTRAL_CONFIDENCE_MAX_GAP_US) {
        tiltmouse_neutral_confidence_reset(state);
    }
    float norm_sq = 0.0f;
    for (size_t i = 0; i < 3; ++i) {
        if (!isfinite(sample->accel_g[i]) || !isfinite(sample->gyro_dps[i]) ||
            fabsf(sample->gyro_dps[i]) > 3.0f) {
            tiltmouse_neutral_confidence_reset(state);
            return false;
        }
        norm_sq += sample->accel_g[i] * sample->accel_g[i];
    }
    if (!isfinite(norm_sq) || norm_sq < 0.75f * 0.75f ||
        norm_sq > 1.25f * 1.25f) {
        tiltmouse_neutral_confidence_reset(state);
        return false;
    }
    const float ax = sample->accel_g[0];
    const float ay = sample->accel_g[1];
    const float az = sample->accel_g[2];
    const float roll = atan2f(ay, az) * TM_NEUTRAL_RAD_TO_DEG;
    const float pitch = atan2f(-ax, sqrtf(ay * ay + az * az)) * TM_NEUTRAL_RAD_TO_DEG;
    bool restart = false;
    if (state->samples != 0) {
        for (size_t i = 0; i < 3; ++i) {
            restart = restart || fmaxf(state->accel_max[i], sample->accel_g[i]) -
                fminf(state->accel_min[i], sample->accel_g[i]) > 0.10f;
        }
        restart = restart || fmaxf(state->roll_max_deg, roll) -
            fminf(state->roll_min_deg, roll) > 1.0f ||
            fmaxf(state->pitch_max_deg, pitch) -
            fminf(state->pitch_min_deg, pitch) > 1.0f;
    }
    if (restart) {
        tiltmouse_neutral_confidence_reset(state);
    }
    if (state->samples == 0) {
        state->first_us = sample->timestamp_us;
        for (size_t i = 0; i < 3; ++i) {
            state->accel_min[i] = state->accel_max[i] = sample->accel_g[i];
        }
        state->roll_min_deg = state->roll_max_deg = roll;
        state->pitch_min_deg = state->pitch_max_deg = pitch;
    }
    for (size_t i = 0; i < 3; ++i) {
        state->accel_min[i] = fminf(state->accel_min[i], sample->accel_g[i]);
        state->accel_max[i] = fmaxf(state->accel_max[i], sample->accel_g[i]);
    }
    state->roll_min_deg = fminf(state->roll_min_deg, roll);
    state->roll_max_deg = fmaxf(state->roll_max_deg, roll);
    state->pitch_min_deg = fminf(state->pitch_min_deg, pitch);
    state->pitch_max_deg = fmaxf(state->pitch_max_deg, pitch);
    state->last_us = sample->timestamp_us;
    if (state->samples != UINT32_MAX) {
        ++state->samples;
    }
    const uint64_t duration = sample->timestamp_us - state->first_us;
    state->ready = state->samples >= TM_NEUTRAL_CONFIDENCE_MIN_SAMPLES &&
        duration >= TM_NEUTRAL_CONFIDENCE_WINDOW_US;
    state->confidence = fminf(1.0f, fminf(
        (float)state->samples / (float)TM_NEUTRAL_CONFIDENCE_MIN_SAMPLES,
        (float)duration / (float)TM_NEUTRAL_CONFIDENCE_WINDOW_US));
    return state->ready;
}
