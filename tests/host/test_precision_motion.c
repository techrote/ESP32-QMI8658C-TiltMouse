#include <assert.h>
#include <float.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "tiltmouse/gyro_bias.h"
#include "tiltmouse/gyro_bias_robust.h"
#include "tiltmouse/motion_profiles.h"
#include "tiltmouse/neutral_confidence.h"

#define RAD 0.01745329251994329577f
#define TWO_PI 6.2831853071795864769f

static void near(float actual, float expected, float tolerance)
{
    if (fabsf(actual - expected) > tolerance) {
        fprintf(stderr, "actual=%g expected=%g tolerance=%g\n",
            (double)actual, (double)expected, (double)tolerance);
        assert(false);
    }
}

static tiltmouse_imu_sample_t roll_sample(uint64_t t, float roll, float rate)
{
    return (tiltmouse_imu_sample_t){
        .timestamp_us = t,
        .accel_g = {0.0f, sinf(roll * RAD), cosf(roll * RAD)},
        .gyro_dps = {rate, 0.0f, 0.0f},
    };
}

static tiltmouse_mouse_velocity_t velocity_at(
    const tiltmouse_mouse_motion_config_t *config, float angle)
{
    const tiltmouse_orientation_pose_t pose = {
        .roll_deg = angle, .pitch_deg = angle, .neutral_valid = true,
    };
    tiltmouse_mouse_velocity_t velocity;
    assert(tiltmouse_mouse_motion_velocity(config, &pose, &velocity) ==
        TILTMOUSE_MOUSE_MOTION_OK);
    return velocity;
}

static void profile_contracts(void)
{
    for (int i = 0; i < TILTMOUSE_MOTION_PROFILE_COUNT; ++i) {
        const tiltmouse_motion_profile_t profile = (tiltmouse_motion_profile_t)i;
        tiltmouse_orientation_config_t orientation;
        tiltmouse_mouse_motion_config_t motion;
        assert(tiltmouse_motion_profile_config(profile, &orientation, &motion));
        assert(tiltmouse_orientation_config_valid(&orientation));
        assert(tiltmouse_mouse_motion_config_valid(&motion));
        assert(motion.x.invert && !motion.y.invert);
        assert(motion.x.source == TILTMOUSE_MOTION_AXIS_ROLL);
        assert(motion.y.source == TILTMOUSE_MOTION_AXIS_PITCH);
        assert(motion.max_delta_per_report == 127);
        if (profile != TILTMOUSE_MOTION_PROFILE_ADAPTIVE) {
            assert(orientation.estimator == TILTMOUSE_ORIENTATION_COMPLEMENTARY);
        }
        tiltmouse_motion_profile_t parsed = TILTMOUSE_MOTION_PROFILE_COUNT;
        assert(tiltmouse_motion_profile_parse(tiltmouse_motion_profile_name(profile),
            &parsed));
        assert(parsed == profile);
        if (i == 0) {
            assert(orientation.estimator == TILTMOUSE_ORIENTATION_COMPLEMENTARY);
            near(orientation.complementary_tau_s, 0.5f, 0.0f);
            near(motion.x.deadzone_deg, 3.0f, 0.0f);
            near(motion.x.gain_counts_per_s, 900.0f, 0.0f);
            near(motion.x.response_exponent, 1.6f, 0.0f);
            near(motion.min_cutoff_hz, 0.0f, 0.0f);
            near(motion.neutral_hysteresis_deg, 0.0f, 0.0f);
            near(motion.x.soft_deadzone_deg, 0.0f, 0.0f);
            near(motion.x.linear_gain_counts_per_s_per_deg, 0.0f, 0.0f);
        }
    }
    tiltmouse_orientation_config_t orientation;
    tiltmouse_mouse_motion_config_t motion;
    assert(!tiltmouse_motion_profile_config(TILTMOUSE_MOTION_PROFILE_COUNT,
        &orientation, &motion));
    assert(!tiltmouse_motion_profile_config((tiltmouse_motion_profile_t)-1,
        &orientation, &motion));
    assert(!tiltmouse_motion_profile_config(TILTMOUSE_MOTION_PROFILE_REFERENCE,
        NULL, &motion));
    tiltmouse_motion_profile_t profile;
    assert(!tiltmouse_motion_profile_parse("not-a-profile", &profile));
}

static void curve_continuity_symmetry_and_bounds(void)
{
    for (int p = 0; p < TILTMOUSE_MOTION_PROFILE_COUNT; ++p) {
        tiltmouse_orientation_config_t orientation;
        tiltmouse_mouse_motion_config_t motion;
        assert(tiltmouse_motion_profile_config((tiltmouse_motion_profile_t)p,
            &orientation, &motion));
        float previous = 0.0f;
        for (unsigned n = 0; n <= 8500; ++n) {
            const float angle = (float)n * 0.01f;
            const tiltmouse_mouse_velocity_t positive = velocity_at(&motion, angle);
            const tiltmouse_mouse_velocity_t negative = velocity_at(&motion, -angle);
            const float magnitude = -positive.x_counts_per_s;
            assert(magnitude + 0.0001f >= previous);
            assert(magnitude <= motion.x.max_velocity_counts_per_s + 0.001f);
            near(magnitude, positive.y_counts_per_s, 0.0001f);
            near(magnitude, negative.x_counts_per_s, 0.0001f);
            near(-magnitude, negative.y_counts_per_s, 0.0001f);
            previous = magnitude;
        }
        const float edge = motion.x.deadzone_deg;
        near(velocity_at(&motion, edge).x_counts_per_s, 0.0f, 0.0f);
        assert(fabsf(velocity_at(&motion, edge + 0.0001f).x_counts_per_s) < 0.001f);
        if (motion.x.soft_deadzone_deg > 0.0f) {
            const float join = edge + motion.x.soft_deadzone_deg;
            const float left = velocity_at(&motion, join - 0.0001f).x_counts_per_s;
            const float right = velocity_at(&motion, join + 0.0001f).x_counts_per_s;
            assert(fabsf(left - right) < 0.002f);
        }
    }
}

static void low_speed_accumulation_and_hysteresis(void)
{
    tiltmouse_orientation_config_t orientation;
    tiltmouse_mouse_motion_config_t motion;
    assert(tiltmouse_motion_profile_config(TILTMOUSE_MOTION_PROFILE_PRECISION,
        &orientation, &motion));
    tiltmouse_mouse_motion_state_t state = {0};
    tiltmouse_orientation_pose_t pose = {.roll_deg = 1.0f, .neutral_valid = true};
    tiltmouse_mouse_delta_t delta;
    tiltmouse_mouse_velocity_t velocity;
    int displacement = 0;
    for (unsigned i = 0; i < 1250; ++i) {
        assert(tiltmouse_mouse_motion_step(&state, &motion, &pose, 0.008f,
            &delta, &velocity) == TILTMOUSE_MOUSE_MOTION_OK);
        displacement += delta.x;
        assert(delta.y == 0);
        near(state.last_velocity_x, velocity.x_counts_per_s, 0.0f);
        near(state.last_velocity_y, velocity.y_counts_per_s, 0.0f);
    }
    assert(displacement < -10);
    near((float)displacement + state.residual_x,
        10.0f * velocity.x_counts_per_s, 0.001f);
    printf("precision_1deg_10s_counts=%d; exact=%g\n", displacement,
        (double)(10.0f * velocity.x_counts_per_s));

    /* The reference remains at rest at the same 1 degree tilt. */
    const tiltmouse_mouse_motion_config_t reference = tiltmouse_mouse_motion_default_config();
    near(velocity_at(&reference, 1.0f).x_counts_per_s, 0.0f, 0.0f);

    /* Isolate the residual Schmitt band from angle-filter dynamics. */
    motion.min_cutoff_hz = 0.0f;
    state.residual_x = -0.75f;
    state.engaged_x = true;
    pose.roll_deg = motion.x.deadzone_deg - 0.10f;
    assert(tiltmouse_mouse_motion_step(&state, &motion, &pose, 0.008f,
        &delta, &velocity) == TILTMOUSE_MOUSE_MOTION_OK);
    near(state.residual_x, -0.75f, 0.0f);
    assert(delta.x == 0 && state.engaged_x);
    pose.roll_deg = 0.0f;
    assert(tiltmouse_mouse_motion_step(&state, &motion, &pose, 0.008f,
        &delta, &velocity) == TILTMOUSE_MOUSE_MOTION_OK);
    assert(delta.x == 0 && !state.engaged_x && state.residual_x == 0.0f);

    /* Explicit recenter/fault reset clears every stateful filter field. */
    tiltmouse_mouse_motion_reset(&state);
    assert(!state.filter_initialized && state.last_velocity_x == 0.0f);
}

static void malformed_motion_fails_closed(void)
{
    tiltmouse_orientation_config_t orientation;
    tiltmouse_mouse_motion_config_t motion;
    assert(tiltmouse_motion_profile_config(TILTMOUSE_MOTION_PROFILE_ADAPTIVE,
        &orientation, &motion));
    const float bad[] = {NAN, INFINITY, -INFINITY};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        tiltmouse_mouse_motion_state_t state = {.residual_x = 0.9f};
        const tiltmouse_orientation_pose_t pose = {
            .roll_deg = bad[i], .neutral_valid = true,
        };
        tiltmouse_mouse_delta_t delta = {12, 34};
        tiltmouse_mouse_velocity_t velocity = {12, 34};
        assert(tiltmouse_mouse_motion_step(&state, &motion, &pose, 0.008f,
            &delta, &velocity) == TILTMOUSE_MOUSE_MOTION_ERR_INVALID_ARGUMENT);
        assert(delta.x == 0 && delta.y == 0);
        assert(velocity.x_counts_per_s == 0 && velocity.y_counts_per_s == 0);
        assert(state.residual_x == 0 && !state.filter_initialized);
    }
    tiltmouse_mouse_motion_state_t state = {.residual_x = NAN};
    tiltmouse_orientation_pose_t pose = {.roll_deg = 10, .neutral_valid = true};
    tiltmouse_mouse_delta_t delta = {12, 34};
    tiltmouse_mouse_velocity_t velocity;
    assert(tiltmouse_mouse_motion_step(&state, &motion, &pose, 0.008f,
        &delta, &velocity) == TILTMOUSE_MOUSE_MOTION_ERR_INVALID_ARGUMENT);
    assert(delta.x == 0 && state.residual_x == 0);
    state.filter_initialized = true;
    state.filtered_angle_x = NAN;
    assert(tiltmouse_mouse_motion_step(&state, &motion, &pose, 0.008f,
        &delta, &velocity) == TILTMOUSE_MOUSE_MOTION_ERR_INVALID_ARGUMENT);
    assert(delta.x == 0 && !state.filter_initialized);
    pose.roll_deg = FLT_MAX;
    pose.neutral_roll_deg = -FLT_MAX;
    assert(tiltmouse_mouse_motion_step(&state, &motion, &pose, 0.008f,
        &delta, &velocity) == TILTMOUSE_MOUSE_MOTION_ERR_INVALID_ARGUMENT);
    assert(delta.x == 0);
    pose.roll_deg = pose.neutral_roll_deg = 0.0f;
    assert(tiltmouse_mouse_motion_step(&state, &motion, &pose, NAN,
        &delta, &velocity) == TILTMOUSE_MOUSE_MOTION_ERR_INVALID_ARGUMENT);
    assert(delta.x == 0 && delta.y == 0);
}

static void translation_decoy_and_real_rotation(void)
{
    float peak[3] = {0};
    for (int mode = 0; mode < 3; ++mode) {
        tiltmouse_orientation_config_t orientation;
        tiltmouse_mouse_motion_config_t motion;
        assert(tiltmouse_motion_profile_config(TILTMOUSE_MOTION_PROFILE_ADAPTIVE,
            &orientation, &motion));
        orientation.estimator = (tiltmouse_orientation_estimator_t)mode;
        tiltmouse_orientation_state_t state;
        tiltmouse_orientation_reset(&state, &orientation);
        tiltmouse_imu_sample_t sample = roll_sample(1000, 0, 0);
        assert(tiltmouse_orientation_update(&state, &sample) ==
            TILTMOUSE_ORIENTATION_INITIALIZED);
        assert(tiltmouse_orientation_capture_neutral(&state));
        /* A unit-norm fake 20 degree gravity direction with zero real rotation.
         * The old magnitude-only gate accepts it fully. */
        for (unsigned n = 1; n <= 100; ++n) {
            sample = roll_sample(1000 + (uint64_t)n * 4000, 20.0f, 0.0f);
            assert(tiltmouse_orientation_update(&state, &sample) == TILTMOUSE_ORIENTATION_OK);
            peak[mode] = fmaxf(peak[mode], fabsf(state.roll_deg));
        }
        if (mode != 0) {
            assert(state.accel_confidence < 0.03f);
        }
        for (unsigned n = 101; n <= 600; ++n) {
            sample = roll_sample(1000 + (uint64_t)n * 4000, 0.0f, 0.0f);
            assert(tiltmouse_orientation_update(&state, &sample) == TILTMOUSE_ORIENTATION_OK);
        }
        assert(fabsf(state.roll_deg) < 0.25f);
        /* Matching gyro/gravity rotation should retain the short-latency
         * gyro path instead of rejecting all fast physical motion. */
        tiltmouse_orientation_reset(&state, &orientation);
        sample = roll_sample(1000, 0, 0);
        assert(tiltmouse_orientation_update(&state, &sample) == TILTMOUSE_ORIENTATION_INITIALIZED);
        for (unsigned n = 1; n <= 50; ++n) {
            sample = roll_sample(1000 + (uint64_t)n * 4000, (float)n * 0.6f, 150.0f);
            assert(tiltmouse_orientation_update(&state, &sample) == TILTMOUSE_ORIENTATION_OK);
            near(state.roll_deg, (float)n * 0.6f, 0.01f);
        }
    }
    assert(peak[0] > 10.0f);
    assert(peak[1] < peak[0] * 0.05f);
    assert(peak[2] < peak[0] * 0.05f);
    printf("unit_norm_translation_peak_deg=reference:%g adaptive_euler:%g gravity:%g\n",
        (double)peak[0], (double)peak[1], (double)peak[2]);
}

static void gravity_vector_yaw_while_tilted(void)
{
    float final_error[3] = {0};
    for (int mode = 0; mode < 3; ++mode) {
        tiltmouse_orientation_config_t orientation;
        tiltmouse_mouse_motion_config_t motion;
        assert(tiltmouse_motion_profile_config(TILTMOUSE_MOTION_PROFILE_ADAPTIVE,
            &orientation, &motion));
        orientation.estimator = (tiltmouse_orientation_estimator_t)mode;
        tiltmouse_orientation_state_t state;
        tiltmouse_orientation_reset(&state, &orientation);
        for (unsigned n = 0; n <= 250; ++n) {
            const float yaw = (float)n * 0.12f * RAD;
            tiltmouse_imu_sample_t sample = {
                .timestamp_us = 1000 + (uint64_t)n * 4000,
                .accel_g = {0.5f * sinf(yaw), 0.5f * cosf(yaw), cosf(30.0f * RAD)},
                .gyro_dps = {0.0f, 0.0f, 30.0f},
            };
            const tiltmouse_orientation_status_t status =
                tiltmouse_orientation_update(&state, &sample);
            assert(status == TILTMOUSE_ORIENTATION_OK ||
                status == TILTMOUSE_ORIENTATION_INITIALIZED);
        }
        const float expected_pitch = -asinf(0.25f) / RAD;
        const float expected_roll = atan2f(0.5f * cosf(30.0f * RAD),
            cosf(30.0f * RAD)) / RAD;
        final_error[mode] = hypotf(state.roll_deg - expected_roll,
                                    state.pitch_deg - expected_pitch);
        if (mode == 2) {
            assert(final_error[mode] < 0.01f);
            const float norm = hypotf(hypotf(state.gravity_unit[0], state.gravity_unit[1]),
                state.gravity_unit[2]);
            near(norm, 1.0f, 0.00001f);
        }
    }
    assert(final_error[0] > 5.0f);
    printf("yaw_while_tilted_error_deg=reference:%g adaptive_euler:%g gravity:%g\n",
        (double)final_error[0], (double)final_error[1], (double)final_error[2]);
}

static float control_jitter(tiltmouse_mouse_motion_config_t config)
{
    tiltmouse_mouse_motion_state_t state = {0};
    double sum = 0, square = 0;
    unsigned count = 0;
    for (unsigned n = 0; n < 500; ++n) {
        const tiltmouse_orientation_pose_t pose = {
            .roll_deg = 8.0f + 0.6f * sinf((float)n * 0.008f * TWO_PI * 8.0f),
            .neutral_valid = true,
        };
        tiltmouse_mouse_delta_t delta;
        tiltmouse_mouse_velocity_t velocity;
        assert(tiltmouse_mouse_motion_step(&state, &config, &pose, 0.008f,
            &delta, &velocity) == TILTMOUSE_MOUSE_MOTION_OK);
        if (n >= 125) {
            sum += velocity.x_counts_per_s;
            square += (double)velocity.x_counts_per_s * velocity.x_counts_per_s;
            ++count;
        }
    }
    return (float)sqrt(square / count - (sum / count) * (sum / count));
}

static unsigned response_delay_ms(tiltmouse_mouse_motion_config_t config)
{
    tiltmouse_mouse_motion_state_t state = {0};
    for (unsigned n = 0; n < 250; ++n) {
        const tiltmouse_orientation_pose_t pose = {
            .roll_deg = n < 125 ? 0.0f : 20.0f, .neutral_valid = true,
        };
        tiltmouse_mouse_delta_t delta;
        tiltmouse_mouse_velocity_t velocity;
        assert(tiltmouse_mouse_motion_step(&state, &config, &pose, 0.008f,
            &delta, &velocity) == TILTMOUSE_MOUSE_MOTION_OK);
        const float target = fabsf(velocity_at(&config, 20.0f).x_counts_per_s);
        if (n >= 125 && fabsf(velocity.x_counts_per_s) >= 0.9f * target) {
            return (n - 125) * 8;
        }
    }
    return UINT32_MAX;
}

static void jitter_latency_tradeoff(void)
{
    tiltmouse_orientation_config_t orientation;
    tiltmouse_mouse_motion_config_t steady;
    assert(tiltmouse_motion_profile_config(TILTMOUSE_MOTION_PROFILE_STEADY,
        &orientation, &steady));
    tiltmouse_mouse_motion_config_t unfiltered = steady;
    unfiltered.min_cutoff_hz = 0.0f;
    tiltmouse_mouse_motion_config_t fixed = steady;
    fixed.speed_coefficient = 0.0f;
    const float raw_rms = control_jitter(unfiltered);
    const float filtered_rms = control_jitter(steady);
    const unsigned adaptive_delay = response_delay_ms(steady);
    const unsigned fixed_delay = response_delay_ms(fixed);
    assert(filtered_rms < raw_rms * 0.45f);
    assert(adaptive_delay <= 150);
    assert(adaptive_delay < fixed_delay);
    printf("steady_8hz_velocity_jitter_rms=unfiltered:%g adaptive:%g; "
           "step90_ms=adaptive:%u fixed:%u\n", (double)raw_rms,
        (double)filtered_rms, adaptive_delay, fixed_delay);
}

static void confidence_neutral_acquisition(void)
{
    tiltmouse_neutral_confidence_t state = {0};
    for (unsigned n = 0; n <= 32; ++n) {
        const tiltmouse_imu_sample_t sample = roll_sample(1000 + (uint64_t)n * 4000,
            0.1f * sinf((float)n), 0.2f);
        assert(tiltmouse_neutral_confidence_update(&state, &sample) == (n == 32));
    }
    assert(state.ready && state.confidence == 1.0f);
    tiltmouse_imu_sample_t sample = roll_sample(state.last_us, 0, 0);
    assert(!tiltmouse_neutral_confidence_update(&state, &sample));
    assert(state.samples == 0 && !state.ready);
    for (unsigned n = 0; n < 1000; ++n) {
        sample = roll_sample(1000 + (uint64_t)n * 4000,
            n % 2 ? 2.0f : -2.0f, 0.0f);
        assert(!tiltmouse_neutral_confidence_update(&state, &sample));
    }
    tiltmouse_neutral_confidence_reset(&state);
    for (unsigned n = 0; n < 1000; ++n) {
        sample = roll_sample(1000 + (uint64_t)n * 4000, 0.0f, 3.01f);
        assert(!tiltmouse_neutral_confidence_update(&state, &sample));
    }
    assert(state.samples == 0);
    /* A count burst cannot replace 128 ms of observed stationarity. */
    for (unsigned n = 1; n <= 128; ++n) {
        sample = roll_sample(n, 0.0f, 0.0f);
        assert(!tiltmouse_neutral_confidence_update(&state, &sample));
    }
    sample = roll_sample(200000, 0.0f, 0.0f);
    assert(!tiltmouse_neutral_confidence_update(&state, &sample));
    assert(state.samples == 1);
    sample.timestamp_us += 4000;
    sample.accel_g[0] = NAN;
    assert(!tiltmouse_neutral_confidence_update(&state, &sample));
    assert(state.samples == 0);
}

static const float native_flat[3] = {0.043f, 0.032f, -0.999f};
static const float native_bias[3] = {-1.9f, 10.3f, -0.83f};

static void robust_bias_isolated_spikes(void)
{
    tm_gyro_bias_t reference = {0};
    tm_gyro_bias_robust_t robust = {0};
    uint64_t reference_ready = 0, robust_ready = 0;
    for (unsigned n = 0; n <= 750; ++n) {
        const uint64_t t = 1000 + (uint64_t)n * 4000;
        const bool spike = n >= 80 && (n - 80) % 160 == 0;
        const float gyro[3] = {native_bias[0], native_bias[1] + (spike ? 5.0f : 0.0f),
            native_bias[2]};
        float reference_corrected[3], robust_corrected[3];
        if (tm_gyro_bias_update(&reference, native_flat, gyro, t,
                reference_corrected) == TM_GYRO_BIAS_READY && reference_ready == 0) {
            reference_ready = t;
        }
        if (tm_gyro_bias_robust_update(&robust, native_flat, gyro, t,
                robust_corrected) == TM_GYRO_BIAS_READY && robust_ready == 0) {
            robust_ready = t;
        }
    }
    assert(reference_ready == 0);
    assert(robust_ready == 1217000);
    assert(robust.baseline.samples >= TM_GYRO_BIAS_MIN_SAMPLES);
    assert(robust.skipped_samples == 2);
    for (size_t i = 0; i < 3; ++i) {
        near(robust.baseline.bias_dps[i], native_bias[i], 0.001f);
    }
    const uint64_t qualified = robust.baseline.qualified_us;
    float corrected[3];
    const float moving[3] = {40, -120, 200};
    const float accelerated[3] = {2, 3, -1};
    assert(tm_gyro_bias_robust_update(&robust, accelerated, moving, 3005000,
        corrected) == TM_GYRO_BIAS_READY);
    assert(robust.baseline.qualified_us == qualified);
    for (size_t i = 0; i < 3; ++i) {
        near(corrected[i], moving[i] - native_bias[i], 0.001f);
    }
    printf("synthetic_spike_bias_ready_us=reference:none_in_3000000 robust:%llu; skips=%u\n",
        (unsigned long long)robust_ready, robust.skipped_samples);
}

static void robust_bias_failures_and_time_guards(void)
{
    tm_gyro_bias_robust_t robust = {0};
    float corrected[3];
    for (unsigned n = 0; n < 1000; ++n) {
        const float gyro[3] = {0, n % 2 ? 12.0f : 6.0f, 0};
        assert(tm_gyro_bias_robust_update(&robust, native_flat, gyro,
            1000 + (uint64_t)n * 4000, corrected) == TM_GYRO_BIAS_PENDING);
    }
    assert(!robust.baseline.ready);
    tm_gyro_bias_robust_reset(&robust);
    /* A sustained-changing gravity direction is never a stationary bias. */
    for (unsigned n = 0; n < 1000; ++n) {
        const float angle = (float)n * 0.1f * RAD;
        const float accel[3] = {0, sinf(angle), -cosf(angle)};
        assert(tm_gyro_bias_robust_update(&robust, accel, native_bias,
            1000 + (uint64_t)n * 4000, corrected) == TM_GYRO_BIAS_PENDING);
    }
    assert(!robust.baseline.ready);
    tm_gyro_bias_robust_reset(&robust);
    for (unsigned n = 0; n < 100; ++n) {
        assert(tm_gyro_bias_robust_update(&robust, native_flat, native_bias,
            1000 + (uint64_t)n * 4000, corrected) == TM_GYRO_BIAS_PENDING);
    }
    const float over_limit[3] = {0, 16.01f, 0};
    assert(tm_gyro_bias_robust_update(&robust, native_flat, over_limit, 401000,
        corrected) == TM_GYRO_BIAS_PENDING);
    assert(robust.baseline.samples == 0 && robust.skipped_samples == 0);
    const float not_finite[3] = {0, NAN, 0};
    assert(tm_gyro_bias_robust_update(&robust, native_flat, not_finite, 405000,
        corrected) == TM_GYRO_BIAS_INVALID_SAMPLE);
    for (unsigned n = 0; n <= 250; ++n) {
        assert(tm_gyro_bias_robust_update(&robust, native_flat, native_bias,
            409000 + (uint64_t)n * 4000, corrected) ==
            (n == 250 ? TM_GYRO_BIAS_READY : TM_GYRO_BIAS_PENDING));
    }
    assert(robust.baseline.ready && robust.baseline.samples == 251);
    const uint64_t last = robust.baseline.last_us;
    assert(tm_gyro_bias_robust_update(&robust, native_flat, native_bias, last,
        corrected) == TM_GYRO_BIAS_INVALID_SAMPLE);
    assert(!robust.baseline.ready);
    assert(corrected[0] == 0 && corrected[1] == 0 && corrected[2] == 0);
    assert(tm_gyro_bias_robust_update(&robust, native_flat, native_bias, last + 104000,
        corrected) == TM_GYRO_BIAS_PENDING);
    assert(robust.baseline.samples == 1);
}

static void long_stationary_and_invalid_estimator_data(void)
{
    for (int mode = 0; mode < 3; ++mode) {
        tiltmouse_orientation_config_t config;
        tiltmouse_mouse_motion_config_t motion;
        assert(tiltmouse_motion_profile_config(TILTMOUSE_MOTION_PROFILE_ADAPTIVE,
            &config, &motion));
        config.estimator = (tiltmouse_orientation_estimator_t)mode;
        tiltmouse_orientation_state_t state;
        tiltmouse_orientation_reset(&state, &config);
        for (unsigned n = 0; n <= 15000; ++n) {
            tiltmouse_imu_sample_t sample = roll_sample(1000 + (uint64_t)n * 4000,
                0.03f * sinf((float)n * 0.7f), 0.08f);
            const tiltmouse_orientation_status_t status =
                tiltmouse_orientation_update(&state, &sample);
            assert(status == TILTMOUSE_ORIENTATION_OK ||
                status == TILTMOUSE_ORIENTATION_INITIALIZED);
            assert(fabsf(state.roll_deg) < 0.10f);
        }
        const tiltmouse_orientation_state_t before = state;
        tiltmouse_imu_sample_t sample = roll_sample(state.last_timestamp_us, 0, 0);
        assert(tiltmouse_orientation_update(&state, &sample) ==
            TILTMOUSE_ORIENTATION_ERR_NON_MONOTONIC_TIME);
        assert(state.last_timestamp_us == before.last_timestamp_us);
        near(state.roll_deg, before.roll_deg, 0.0f);
        sample.timestamp_us += 4000;
        sample.gyro_dps[0] = FLT_MAX;
        assert(tiltmouse_orientation_update(&state, &sample) ==
            TILTMOUSE_ORIENTATION_ERR_INVALID_ARGUMENT);
        near(state.roll_deg, before.roll_deg, 0.0f);
        sample = roll_sample(before.last_timestamp_us + 1000000, 12.0f, 400);
        assert(tiltmouse_orientation_update(&state, &sample) ==
            TILTMOUSE_ORIENTATION_GAP_REBASED);
        near(state.roll_deg, 12.0f, 0.001f);
    }
}

static void robust_bias_outlier_budget_and_samples(void)
{
    for (unsigned pattern = 0; pattern < 2; ++pattern) {
        tm_gyro_bias_robust_t state = {0};
        uint64_t ready = 0;
        for (unsigned n = 0; n <= 400; ++n) {
            const bool spike = pattern == 0 ? (n == 60 || n == 61) :
                (n == 60 || n == 90 || n == 120);
            const float gyro[3] = {native_bias[0], native_bias[1] +
                (spike ? 5.0f : 0.0f), native_bias[2]};
            float corrected[3];
            const uint64_t t = 1000 + (uint64_t)n * 4000;
            if (tm_gyro_bias_robust_update(&state, native_flat, gyro, t,
                    corrected) == TM_GYRO_BIAS_READY && ready == 0) {
                ready = t;
            }
        }
        /* Consecutive outliers or a third isolated outlier discard the
         * entire window; the following still interval must span one second. */
        assert(ready == (pattern == 0 ? 1249000u : 1485000u));
        assert(state.skipped_samples == 0);
        for (size_t axis = 0; axis < 3; ++axis) {
            near(state.baseline.bias_dps[axis], native_bias[axis], 0.001f);
        }
    }
    tm_gyro_bias_robust_t state = {0};
    float corrected[3];
    uint64_t ready = 0;
    for (unsigned n = 0; n <= 129; ++n) {
        const bool spike = n == 40 || n == 80;
        const float gyro[3] = {native_bias[0], native_bias[1] +
            (spike ? 5.0f : 0.0f), native_bias[2]};
        const uint64_t t = 1000 + (uint64_t)n * 8000;
        const tm_gyro_bias_result_t result = tm_gyro_bias_robust_update(
            &state, native_flat, gyro, t, corrected);
        assert(result == (n == 129 ? TM_GYRO_BIAS_READY : TM_GYRO_BIAS_PENDING));
        if (result == TM_GYRO_BIAS_READY) {
            ready = t;
        }
    }
    assert(ready == 1033000 && state.baseline.samples == 128);
    /* Even qualified robust offsets expire over a stale acquisition gap. */
    assert(tm_gyro_bias_robust_update(&state, native_flat, native_bias,
        ready + TM_GYRO_BIAS_MAX_GAP_US + 1, corrected) == TM_GYRO_BIAS_PENDING);
    assert(!state.baseline.ready && state.baseline.samples == 1);
    assert(state.skipped_samples == 0 && corrected[0] == 0);
    tm_gyro_bias_robust_reset(&state);
    for (unsigned n = 1; n <= TM_GYRO_BIAS_MAX_SAMPLES + 1; ++n) {
        assert(tm_gyro_bias_robust_update(&state, native_flat, native_bias, n,
            corrected) == TM_GYRO_BIAS_PENDING);
    }
    assert(state.baseline.samples == 1 && state.baseline.rejected_windows == 1);
}

static void retained_unobservable_yaw_limitation(void)
{
    /* A flat board spinning at constant yaw gives the same six-axis data as
     * a stationary board with a different gyro offset. Neither bounded
     * startup heuristic can prove that this is a zero-rate calibration. */
    const float spinning[3] = {0.0f, 0.0f, 5.0f};
    const float perfectly_flat[3] = {0.0f, 0.0f, -1.0f};
    tm_gyro_bias_t reference = {0};
    tm_gyro_bias_robust_t robust = {0};
    float corrected[3];
    for (unsigned n = 0; n <= 250; ++n) {
        const uint64_t t = 1000 + (uint64_t)n * 4000;
        (void)tm_gyro_bias_update(&reference, perfectly_flat, spinning, t, corrected);
        (void)tm_gyro_bias_robust_update(&robust, perfectly_flat, spinning, t, corrected);
    }
    assert(reference.ready && robust.baseline.ready);
    near(reference.bias_dps[2], 5.0f, 0.0f);
    near(robust.baseline.bias_dps[2], 5.0f, 0.0f);
    puts("retained limitation: constant flat yaw is indistinguishable from gyro bias");
}

static void bounded_gravity_state_and_large_error_recovery(void)
{
    tiltmouse_orientation_config_t config;
    tiltmouse_mouse_motion_config_t motion;
    assert(tiltmouse_motion_profile_config(TILTMOUSE_MOTION_PROFILE_ADAPTIVE,
        &config, &motion));
    tiltmouse_orientation_state_t state;
    tiltmouse_orientation_reset(&state, &config);
    tiltmouse_imu_sample_t sample = roll_sample(1000, 0.0f, 0.0f);
    assert(tiltmouse_orientation_update(&state, &sample) ==
        TILTMOUSE_ORIENTATION_INITIALIZED);
    /* A rejected-gravity disturbance must not leave hidden beyond-limit
     * orientation behind otherwise bounded public angles. */
    for (unsigned n = 0; n < 9; ++n) {
        sample.timestamp_us += 40000;
        sample.accel_g[2] = 2.0f;
        sample.gyro_dps[0] = 500.0f;
        assert(tiltmouse_orientation_update(&state, &sample) == TILTMOUSE_ORIENTATION_OK);
        const float expected_y = sinf(state.roll_deg * RAD) * cosf(state.pitch_deg * RAD);
        const float expected_z = cosf(state.roll_deg * RAD) * cosf(state.pitch_deg * RAD);
        near(state.gravity_unit[1], expected_y, 0.00001f);
        near(state.gravity_unit[2], expected_z, 0.00001f);
    }

    uint64_t recovery_us[3] = {0};
    float residual_at_4s[3] = {0};
    for (int mode = 0; mode < 3; ++mode) {
        config.estimator = (tiltmouse_orientation_estimator_t)mode;
        tiltmouse_orientation_reset(&state, &config);
        sample = roll_sample(1000, 0.0f, 0.0f);
        assert(tiltmouse_orientation_update(&state, &sample) ==
            TILTMOUSE_ORIENTATION_INITIALIZED);
        /* Simulated gyro disturbance, not physical device latency. */
        sample = roll_sample(41000, 0.0f, 500.0f);
        assert(tiltmouse_orientation_update(&state, &sample) == TILTMOUSE_ORIENTATION_OK);
        for (unsigned n = 1; n <= 15000; ++n) {
            sample = roll_sample(41000 + (uint64_t)n * 4000, 0.0f, 0.0f);
            assert(tiltmouse_orientation_update(&state, &sample) == TILTMOUSE_ORIENTATION_OK);
            if (n == 1000) {
                residual_at_4s[mode] = fabsf(state.roll_deg);
            }
            if (recovery_us[mode] == 0 && fabsf(state.roll_deg) <= 1.0f) {
                recovery_us[mode] = (uint64_t)n * 4000;
            }
        }
        assert(recovery_us[mode] > 0 && recovery_us[mode] < 60000000);
    }
    assert(recovery_us[0] < 2000000);
    assert(recovery_us[1] > 5000000 && recovery_us[2] > 5000000);
    printf("large_error_recovery_to1deg_ms=reference:%llu adaptive_euler:%llu gravity:%llu; "
           "error_at4s_deg=%g,%g,%g\n", (unsigned long long)(recovery_us[0] / 1000),
        (unsigned long long)(recovery_us[1] / 1000),
        (unsigned long long)(recovery_us[2] / 1000),
        (double)residual_at_4s[0], (double)residual_at_4s[1], (double)residual_at_4s[2]);
}

static void unusable_gravity_gap_requires_complete_rebase(void)
{
    for (int mode = 0; mode < 3; ++mode) {
        tiltmouse_orientation_config_t config;
        tiltmouse_mouse_motion_config_t motion;
        assert(tiltmouse_motion_profile_config(TILTMOUSE_MOTION_PROFILE_ADAPTIVE,
            &config, &motion));
        config.estimator = (tiltmouse_orientation_estimator_t)mode;
        tiltmouse_orientation_state_t state;
        tiltmouse_orientation_reset(&state, &config);
        tiltmouse_imu_sample_t sample = roll_sample(1000, 20.0f, 0.0f);
        assert(tiltmouse_orientation_update(&state, &sample) ==
            TILTMOUSE_ORIENTATION_INITIALIZED);
        assert(tiltmouse_orientation_capture_neutral(&state));

        /* A gap within the gyro-bias 100 ms limit can still exceed the
         * orientation 50 ms limit. No gravity rebase was possible here. */
        sample = roll_sample(61000, 0.0f, 500.0f);
        sample.accel_g[2] = 2.0f;
        assert(tiltmouse_orientation_update(&state, &sample) ==
            TILTMOUSE_ORIENTATION_GAP_REBASED);
        tiltmouse_orientation_clear_neutral(&state);
        assert(!tiltmouse_orientation_capture_neutral(&state));
        near(state.roll_deg, 20.0f, 0.00001f);

        tiltmouse_neutral_confidence_t confidence = {0};
        for (unsigned n = 0; n < 16; ++n) {
            sample.timestamp_us += 4000;
            /* Pending data remains explicitly outside the ordinary OK
             * path, so app_pipeline restarts its neutral gate each time. */
            assert(tiltmouse_orientation_update(&state, &sample) ==
                TILTMOUSE_ORIENTATION_GAP_REBASED);
            assert(!tiltmouse_orientation_capture_neutral(&state));
            assert(!tiltmouse_neutral_confidence_update(&confidence, &sample));
            near(state.roll_deg, 20.0f, 0.00001f);
        }

        sample = roll_sample(sample.timestamp_us + 4000, 0.0f, 0.0f);
        assert(tiltmouse_orientation_update(&state, &sample) ==
            TILTMOUSE_ORIENTATION_GAP_REBASED);
        near(state.roll_deg, 0.0f, 0.0f);
        near(state.pitch_deg, 0.0f, 0.0f);
        tiltmouse_neutral_confidence_reset(&confidence);
        assert(!tiltmouse_neutral_confidence_update(&confidence, &sample));
        /* Completing the rebase does not itself qualify a neutral. The
         * selected confidence policy still requires its full actual dwell. */
        for (unsigned n = 1; n <= 32; ++n) {
            sample.timestamp_us += 4000;
            assert(tiltmouse_orientation_update(&state, &sample) ==
                TILTMOUSE_ORIENTATION_OK);
            assert(!state.neutral_valid);
            const bool ready = tiltmouse_neutral_confidence_update(&confidence, &sample);
            assert(ready == (n == 32));
        }
        assert(tiltmouse_orientation_capture_neutral(&state));
        near(state.neutral_roll_deg, 0.0f, 0.0f);
        near(state.neutral_pitch_deg, 0.0f, 0.0f);
    }
}

int main(void)
{
    profile_contracts();
    curve_continuity_symmetry_and_bounds();
    low_speed_accumulation_and_hysteresis();
    malformed_motion_fails_closed();
    translation_decoy_and_real_rotation();
    gravity_vector_yaw_while_tilted();
    jitter_latency_tradeoff();
    confidence_neutral_acquisition();
    robust_bias_isolated_spikes();
    robust_bias_failures_and_time_guards();
    robust_bias_outlier_budget_and_samples();
    retained_unobservable_yaw_limitation();
    bounded_gravity_state_and_large_error_recovery();
    unusable_gravity_gap_requires_complete_rebase();
    long_stationary_and_invalid_estimator_data();
    puts("precision motion: profiles, rejection, control, startup and fail-closed tests pass");
    return 0;
}
