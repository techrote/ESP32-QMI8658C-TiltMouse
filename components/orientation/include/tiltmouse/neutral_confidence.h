#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "tiltmouse/orientation.h"

#define TM_NEUTRAL_CONFIDENCE_MIN_SAMPLES 32u
#define TM_NEUTRAL_CONFIDENCE_WINDOW_US UINT64_C(128000)
#define TM_NEUTRAL_CONFIDENCE_MAX_GAP_US UINT64_C(50000)

typedef struct {
    uint64_t first_us;
    uint64_t last_us;
    uint32_t samples;
    float accel_min[3];
    float accel_max[3];
    float roll_min_deg;
    float roll_max_deg;
    float pitch_min_deg;
    float pitch_max_deg;
    float confidence;
    bool ready;
} tiltmouse_neutral_confidence_t;

/* Optional acquisition gate. Consume corrected gyro and estimator-frame
 * acceleration. Requires both elapsed time and count, bounded acceleration
 * and gravity-angle spread, and <=3dps on each corrected gyro axis. It never
 * changes an existing neutral or estimates a gyro offset. */
void tiltmouse_neutral_confidence_reset(tiltmouse_neutral_confidence_t *state);
bool tiltmouse_neutral_confidence_update(
    tiltmouse_neutral_confidence_t *state,
    const tiltmouse_imu_sample_t *sample);
