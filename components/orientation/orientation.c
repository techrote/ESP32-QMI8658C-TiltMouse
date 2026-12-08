#include "tiltmouse/orientation.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

#define TILTMOUSE_RAD_TO_DEG 57.295779513082320876f
#define TILTMOUSE_DEG_TO_RAD 0.01745329251994329577f
#define TILTMOUSE_MAX_GYRO_DPS 4096.0f

static float clampf(float value, float lower, float upper)
{
    if (value < lower) {
        return lower;
    }
    if (value > upper) {
        return upper;
    }
    return value;
}

static bool finite_sample(const tiltmouse_imu_sample_t *sample)
{
    for (size_t i = 0; i < 3; ++i) {
        if (!isfinite(sample->accel_g[i]) || !isfinite(sample->gyro_dps[i]) ||
            fabsf(sample->gyro_dps[i]) > TILTMOUSE_MAX_GYRO_DPS) {
            return false;
        }
    }
    return true;
}

static bool normalize(float vector[3])
{
    const float norm = sqrtf(vector[0] * vector[0] + vector[1] * vector[1] +
                             vector[2] * vector[2]);
    if (!isfinite(norm) || norm < 0.000001f) {
        return false;
    }
    for (size_t i = 0; i < 3; ++i) {
        vector[i] /= norm;
    }
    return true;
}

static void gravity_from_angles(float roll, float pitch, float gravity[3])
{
    const float r = roll * TILTMOUSE_DEG_TO_RAD;
    const float p = pitch * TILTMOUSE_DEG_TO_RAD;
    gravity[0] = -sinf(p);
    gravity[1] = sinf(r) * cosf(p);
    gravity[2] = cosf(r) * cosf(p);
}

static float fade_confidence(float value, float full, float zero)
{
    const float t = clampf((value - full) / (zero - full), 0.0f, 1.0f);
    /* Smoothstep preserves continuity in value and first derivative. */
    return 1.0f - t * t * (3.0f - 2.0f * t);
}

static float adaptive_confidence(
    const tiltmouse_orientation_config_t *config,
    const float accel[3], float innovation)
{
    const float magnitude = sqrtf(accel[0] * accel[0] + accel[1] * accel[1] +
                                  accel[2] * accel[2]);
    const float norm_confidence = fade_confidence(fabsf(magnitude - 1.0f),
        config->accel_full_trust_error_g, config->accel_zero_trust_error_g);
    const float innovation_confidence = fade_confidence(innovation,
        config->innovation_full_trust_deg, config->innovation_zero_trust_deg);
    return norm_confidence *
        (config->innovation_min_trust +
         (1.0f - config->innovation_min_trust) * innovation_confidence);
}

static bool accel_angles(
    const tiltmouse_orientation_config_t *config,
    const float accel_g[3],
    float *roll_deg,
    float *pitch_deg)
{
    const float ax = accel_g[0];
    const float ay = accel_g[1];
    const float az = accel_g[2];
    const float magnitude = sqrtf(ax * ax + ay * ay + az * az);
    if (!isfinite(magnitude) || magnitude < config->accel_min_g ||
        magnitude > config->accel_max_g) {
        return false;
    }

    *roll_deg = atan2f(ay, az) * TILTMOUSE_RAD_TO_DEG;
    *pitch_deg = atan2f(-ax, sqrtf(ay * ay + az * az)) * TILTMOUSE_RAD_TO_DEG;
    *roll_deg = clampf(*roll_deg, -config->angle_limit_deg, config->angle_limit_deg);
    *pitch_deg = clampf(*pitch_deg, -config->angle_limit_deg, config->angle_limit_deg);
    return true;
}

tiltmouse_orientation_config_t tiltmouse_orientation_default_config(void)
{
    return (tiltmouse_orientation_config_t){
        .complementary_tau_s = 0.50f,
        .accel_min_g = 0.75f,
        .accel_max_g = 1.25f,
        .max_dt_s = 0.050f,
        .angle_limit_deg = 85.0f,
    };
}

bool tiltmouse_orientation_config_valid(const tiltmouse_orientation_config_t *config)
{
    const bool common_valid = config != NULL && isfinite(config->complementary_tau_s) &&
           config->complementary_tau_s > 0.0f && isfinite(config->accel_min_g) &&
           config->accel_min_g > 0.0f && isfinite(config->accel_max_g) &&
           config->accel_max_g > config->accel_min_g && isfinite(config->max_dt_s) &&
           config->max_dt_s > 0.0f && isfinite(config->angle_limit_deg) &&
           config->angle_limit_deg > 0.0f && config->angle_limit_deg <= 90.0f;
    if (!common_valid) {
        return false;
    }
    if (config->estimator == TILTMOUSE_ORIENTATION_COMPLEMENTARY) {
        return true;
    }
    return (config->estimator == TILTMOUSE_ORIENTATION_ADAPTIVE_COMPLEMENTARY ||
            config->estimator == TILTMOUSE_ORIENTATION_GRAVITY_VECTOR) &&
        isfinite(config->accel_full_trust_error_g) &&
        config->accel_full_trust_error_g >= 0.0f &&
        isfinite(config->accel_zero_trust_error_g) &&
        config->accel_zero_trust_error_g > config->accel_full_trust_error_g &&
        isfinite(config->innovation_full_trust_deg) &&
        config->innovation_full_trust_deg >= 0.0f &&
        isfinite(config->innovation_zero_trust_deg) &&
        config->innovation_zero_trust_deg > config->innovation_full_trust_deg &&
        config->innovation_zero_trust_deg <= 180.0f &&
        isfinite(config->innovation_min_trust) &&
        config->innovation_min_trust >= 0.0f && config->innovation_min_trust <= 1.0f;
}

void tiltmouse_orientation_reset(
    tiltmouse_orientation_state_t *state,
    const tiltmouse_orientation_config_t *config)
{
    if (state == NULL) {
        return;
    }

    memset(state, 0, sizeof(*state));
    if (tiltmouse_orientation_config_valid(config)) {
        state->config = *config;
    } else {
        state->config = tiltmouse_orientation_default_config();
    }
}

static void propagate_gravity(
    const float gravity[3], const float gyro[3], float dt, float predicted[3])
{
    const float rate = sqrtf(gyro[0] * gyro[0] + gyro[1] * gyro[1] +
                              gyro[2] * gyro[2]);
    if (rate < 0.000001f) {
        memcpy(predicted, gravity, 3 * sizeof(float));
        return;
    }
    const float axis[3] = {gyro[0] / rate, gyro[1] / rate, gyro[2] / rate};
    const float angle = rate * dt * TILTMOUSE_DEG_TO_RAD;
    const float cosine = cosf(angle);
    const float sine = sinf(angle);
    const float dot = axis[0] * gravity[0] + axis[1] * gravity[1] +
                       axis[2] * gravity[2];
    const float cross[3] = {
        axis[1] * gravity[2] - axis[2] * gravity[1],
        axis[2] * gravity[0] - axis[0] * gravity[2],
        axis[0] * gravity[1] - axis[1] * gravity[0],
    };
    /* g_dot = -omega cross g: rotate the world gravity reference into the
     * moving body frame. This also accounts for yaw while already tilted. */
    for (size_t i = 0; i < 3; ++i) {
        predicted[i] = cosine * gravity[i] - sine * cross[i] +
                        (1.0f - cosine) * axis[i] * dot;
    }
    (void)normalize(predicted);
}

static void update_gravity_vector(tiltmouse_orientation_state_t *state,
                                  const tiltmouse_imu_sample_t *sample,
                                  float dt, bool accel_valid)
{
    float predicted[3];
    propagate_gravity(state->gravity_unit, sample->gyro_dps, dt, predicted);
    state->accel_confidence = 0.0f;
    state->accel_innovation_deg = 0.0f;
    if (accel_valid) {
        float measured[3] = {sample->accel_g[0], sample->accel_g[1],
                             sample->accel_g[2]};
        (void)normalize(measured);
        const float dot = measured[0] * predicted[0] +
                           measured[1] * predicted[1] +
                           measured[2] * predicted[2];
        const float innovation = acosf(clampf(dot, -1.0f, 1.0f)) *
                                  TILTMOUSE_RAD_TO_DEG;
        state->accel_innovation_deg = innovation;
        state->accel_confidence = adaptive_confidence(
            &state->config, sample->accel_g, innovation);
        const float gain = dt / (state->config.complementary_tau_s + dt) *
                            state->accel_confidence;
        float corrected[3];
        for (size_t i = 0; i < 3; ++i) {
            corrected[i] = predicted[i] + gain * (measured[i] - predicted[i]);
        }
        if (normalize(corrected)) {
            memcpy(predicted, corrected, sizeof(corrected));
        }
    }
    memcpy(state->gravity_unit, predicted, sizeof(predicted));
    const float roll = atan2f(predicted[1], predicted[2]) * TILTMOUSE_RAD_TO_DEG;
    const float pitch = atan2f(-predicted[0],
        sqrtf(predicted[1] * predicted[1] + predicted[2] * predicted[2])) *
        TILTMOUSE_RAD_TO_DEG;
    state->roll_deg = clampf(roll, -state->config.angle_limit_deg,
                             state->config.angle_limit_deg);
    state->pitch_deg = clampf(pitch, -state->config.angle_limit_deg,
                              state->config.angle_limit_deg);
    if (roll != state->roll_deg || pitch != state->pitch_deg) {
        /* Clamp the actual state as well as its public projection. Otherwise
         * a disturbance can leave an invisible upside-down vector behind a
         * plausible 85 degree output, including an antipodal correction trap. */
        gravity_from_angles(state->roll_deg, state->pitch_deg, state->gravity_unit);
    }
}

tiltmouse_orientation_status_t tiltmouse_orientation_update(
    tiltmouse_orientation_state_t *state,
    const tiltmouse_imu_sample_t *sample)
{
    if (state == NULL || sample == NULL || !finite_sample(sample)) {
        return TILTMOUSE_ORIENTATION_ERR_INVALID_ARGUMENT;
    }
    if (!tiltmouse_orientation_config_valid(&state->config)) {
        return TILTMOUSE_ORIENTATION_ERR_INVALID_CONFIG;
    }

    float accel_roll_deg = 0.0f;
    float accel_pitch_deg = 0.0f;
    const bool accel_valid = accel_angles(
        &state->config, sample->accel_g, &accel_roll_deg, &accel_pitch_deg);

    if (!state->initialized) {
        if (!accel_valid) {
            return TILTMOUSE_ORIENTATION_ERR_ACCEL_UNUSABLE;
        }

        state->roll_deg = accel_roll_deg;
        state->pitch_deg = accel_pitch_deg;
        state->last_timestamp_us = sample->timestamp_us;
        state->initialized = true;
        gravity_from_angles(state->roll_deg, state->pitch_deg, state->gravity_unit);
        state->accel_confidence = 1.0f;
        return TILTMOUSE_ORIENTATION_INITIALIZED;
    }

    if (sample->timestamp_us <= state->last_timestamp_us) {
        return TILTMOUSE_ORIENTATION_ERR_NON_MONOTONIC_TIME;
    }

    const float dt_s =
        (float)(sample->timestamp_us - state->last_timestamp_us) / 1000000.0f;
    state->last_timestamp_us = sample->timestamp_us;

    if (dt_s > state->config.max_dt_s || state->gravity_rebase_pending) {
        state->gravity_rebase_pending = !accel_valid;
        if (accel_valid) {
            state->roll_deg = accel_roll_deg;
            state->pitch_deg = accel_pitch_deg;
            gravity_from_angles(state->roll_deg, state->pitch_deg, state->gravity_unit);
        }
        state->accel_confidence = accel_valid ? 1.0f : 0.0f;
        state->accel_innovation_deg = 0.0f;
        return TILTMOUSE_ORIENTATION_GAP_REBASED;
    }

    if (state->config.estimator == TILTMOUSE_ORIENTATION_GRAVITY_VECTOR) {
        update_gravity_vector(state, sample, dt_s, accel_valid);
        return TILTMOUSE_ORIENTATION_OK;
    }

    float roll_deg = state->roll_deg + sample->gyro_dps[0] * dt_s;
    float pitch_deg = state->pitch_deg + sample->gyro_dps[1] * dt_s;

    state->accel_confidence = 0.0f;
    state->accel_innovation_deg = 0.0f;
    if (accel_valid) {
        if (state->config.estimator == TILTMOUSE_ORIENTATION_COMPLEMENTARY) {
            /* Preserve TM-008 operation ordering and its exact reference. */
            const float alpha = state->config.complementary_tau_s /
                                (state->config.complementary_tau_s + dt_s);
            roll_deg = alpha * roll_deg + (1.0f - alpha) * accel_roll_deg;
            pitch_deg = alpha * pitch_deg + (1.0f - alpha) * accel_pitch_deg;
            state->accel_confidence = 1.0f;
        } else {
            state->accel_innovation_deg = hypotf(accel_roll_deg - roll_deg,
                                                  accel_pitch_deg - pitch_deg);
            state->accel_confidence = adaptive_confidence(&state->config,
                sample->accel_g, state->accel_innovation_deg);
            const float gain = dt_s / (state->config.complementary_tau_s + dt_s) *
                                state->accel_confidence;
            roll_deg += gain * (accel_roll_deg - roll_deg);
            pitch_deg += gain * (accel_pitch_deg - pitch_deg);
        }
    }

    state->roll_deg = clampf(
        roll_deg, -state->config.angle_limit_deg, state->config.angle_limit_deg);
    state->pitch_deg = clampf(
        pitch_deg, -state->config.angle_limit_deg, state->config.angle_limit_deg);
    return TILTMOUSE_ORIENTATION_OK;
}

bool tiltmouse_orientation_capture_neutral(tiltmouse_orientation_state_t *state)
{
    if (state == NULL || !state->initialized || state->gravity_rebase_pending) {
        return false;
    }

    state->neutral_roll_deg = state->roll_deg;
    state->neutral_pitch_deg = state->pitch_deg;
    state->neutral_valid = true;
    return true;
}

void tiltmouse_orientation_clear_neutral(tiltmouse_orientation_state_t *state)
{
    if (state == NULL) {
        return;
    }

    state->neutral_roll_deg = 0.0f;
    state->neutral_pitch_deg = 0.0f;
    state->neutral_valid = false;
}

tiltmouse_orientation_pose_t tiltmouse_orientation_pose(
    const tiltmouse_orientation_state_t *state)
{
    if (state == NULL) {
        return (tiltmouse_orientation_pose_t){0};
    }

    return (tiltmouse_orientation_pose_t){
        .roll_deg = state->roll_deg,
        .pitch_deg = state->pitch_deg,
        .neutral_roll_deg = state->neutral_roll_deg,
        .neutral_pitch_deg = state->neutral_pitch_deg,
        .neutral_valid = state->neutral_valid,
    };
}

const char *tiltmouse_orientation_status_string(tiltmouse_orientation_status_t status)
{
    switch (status) {
    case TILTMOUSE_ORIENTATION_OK:
        return "ok";
    case TILTMOUSE_ORIENTATION_INITIALIZED:
        return "initialized";
    case TILTMOUSE_ORIENTATION_GAP_REBASED:
        return "gap_rebased";
    case TILTMOUSE_ORIENTATION_ERR_INVALID_ARGUMENT:
        return "invalid_argument";
    case TILTMOUSE_ORIENTATION_ERR_INVALID_CONFIG:
        return "invalid_config";
    case TILTMOUSE_ORIENTATION_ERR_ACCEL_UNUSABLE:
        return "accel_unusable";
    case TILTMOUSE_ORIENTATION_ERR_NON_MONOTONIC_TIME:
        return "non_monotonic_time";
    default:
        return "unknown";
    }
}
