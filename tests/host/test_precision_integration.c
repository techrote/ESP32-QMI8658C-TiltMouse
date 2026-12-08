/* Deterministic synthetic integration fixtures. These exercise the production
 * profile, bias, frame rotation, fusion, neutral, touch and report components;
 * they do not claim physical latency, human control quality or radio delivery. */
#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "tiltmouse/app_profiles.h"
#include "tiltmouse/board_imu_frame.h"
#include "tiltmouse/gyro_bias.h"
#include "tiltmouse/gyro_bias_robust.h"

#define RAD 0.01745329251994329577f

typedef struct {
    uint64_t publications;
    uint64_t button_reports;
    int64_t cursor_x;
    int64_t cursor_y;
} accepting_sink_t;

typedef struct {
    tm_app_pipeline_t app;
    accepting_sink_t sink;
    tm_gyro_bias_t bias;
    tm_gyro_bias_robust_t robust_bias;
    uint64_t now_us;
    uint64_t report_slot_us;
} fixture_t;

static tm_mouse_publish_result_t publish(
    void *context, const tm_mouse_report_t *report, uint64_t now, uint64_t deadline)
{
    accepting_sink_t *sink = context;
    assert(now == deadline);
    assert(tm_mouse_report_is_valid(report));
    ++sink->publications;
    sink->cursor_x += report->dx;
    sink->cursor_y += report->dy;
    sink->button_reports += report->buttons != 0;
    return (tm_mouse_publish_result_t){
        .motion = TM_MOUSE_MOTION_ACCEPTED,
        .state = TM_MOUSE_STATE_BUTTONS_RETAINED,
        .reason = TM_MOUSE_REASON_OK,
    };
}

static tm_mouse_publish_result_t service(void *context)
{
    (void)context;
    return (tm_mouse_publish_result_t){0};
}

static bool quiesce(void *context)
{
    (void)context;
    return true;
}

static void setup(fixture_t *fixture, tiltmouse_motion_profile_t profile,
                   bool adaptive_touch)
{
    memset(fixture, 0, sizeof(*fixture));
    fixture->now_us = 1000;
    tm_app_config_t config;
    assert(tm_app_profile_config(profile, adaptive_touch, &config));
    assert(config.confidence_neutral == (profile != TILTMOUSE_MOTION_PROFILE_REFERENCE));
    assert(config.robust_gyro_bias == (profile == TILTMOUSE_MOTION_PROFILE_ADAPTIVE));
    assert(config.swap_touch_buttons);
    assert(config.motion.x.invert && !config.motion.y.invert);
    const tm_app_output_t output = {
        .context = &fixture->sink,
        .owner = TM_MOUSE_TRANSPORT_USB,
        .publish = publish,
        .service = service,
        .begin_quiesce = quiesce,
        .is_quiesced = quiesce,
    };
    assert(tm_app_init(&fixture->app, &config, TM_MOUSE_TRANSPORT_USB, output));
}

static void service_inputs(fixture_t *fixture)
{
    const uint32_t untouched[7] = {1000, 1000, 1000, 1000, 1000, 1000, 1000};
    if (fixture->app.last_touch_us == 0 ||
        fixture->now_us - fixture->app.last_touch_us >= 8000) {
        assert(tm_app_on_touch(&fixture->app, untouched, fixture->now_us));
    }
    if (fixture->report_slot_us == 0 ||
        fixture->now_us - fixture->report_slot_us >= 8000) {
        fixture->report_slot_us = fixture->now_us;
        tm_mouse_publish_result_t result;
        (void)tm_app_dispatch(&fixture->app, fixture->now_us, &result);
    }
    assert(fixture->sink.button_reports == 0);
}

static tiltmouse_imu_sample_t roll_sample(uint64_t now, float roll, float gyro_x)
{
    return (tiltmouse_imu_sample_t){
        .timestamp_us = now,
        .accel_g = {0.0f, sinf(roll * RAD), cosf(roll * RAD)},
        .gyro_dps = {gyro_x, 0.0f, 0.0f},
    };
}

static void estimator_frame(fixture_t *fixture, float roll, float gyro_x,
                            bool usable_gravity, uint64_t dt_us)
{
    fixture->now_us += dt_us;
    tiltmouse_imu_sample_t sample = roll_sample(fixture->now_us, roll, gyro_x);
    if (!usable_gravity) {
        sample.accel_g[0] = sample.accel_g[1] = 0.0f;
        sample.accel_g[2] = 2.0f;
    }
    assert(tm_app_on_imu(&fixture->app, &sample));
    service_inputs(fixture);
}

static const tm_gyro_bias_t *observed_bias(const fixture_t *fixture)
{
    return fixture->app.config.robust_gyro_bias ? &fixture->robust_bias.baseline :
        &fixture->bias;
}

static tm_gyro_bias_result_t native_acquisition(
    fixture_t *fixture, const float accel[3], const float gyro[3], uint64_t timestamp)
{
    float corrected[3];
    const tm_gyro_bias_result_t result = fixture->app.config.robust_gyro_bias
        ? tm_gyro_bias_robust_update(&fixture->robust_bias,
            accel, gyro, timestamp, corrected)
        : tm_gyro_bias_update(&fixture->bias, accel, gyro, timestamp, corrected);
    if (result == TM_GYRO_BIAS_READY) {
        tiltmouse_imu_sample_t sample = {.timestamp_us = timestamp};
        tiltmouse_board_imu_to_mouse_frame(accel, sample.accel_g);
        tiltmouse_board_imu_to_mouse_frame(corrected, sample.gyro_dps);
        assert(tm_app_on_imu(&fixture->app, &sample));
    } else if (result == TM_GYRO_BIAS_INVALID_SAMPLE) {
        tm_app_imu_error(&fixture->app);
    }
    return result;
}

static void native_tick(fixture_t *fixture, const float accel[3], const float gyro[3])
{
    fixture->now_us += 4000;
    (void)native_acquisition(fixture, accel, gyro, fixture->now_us);
    service_inputs(fixture);
}

static void gap_recovery_has_no_stale_neutral(void)
{
    for (int p = 0; p < TILTMOUSE_MOTION_PROFILE_COUNT; ++p) {
        for (unsigned touch = 0; touch < 2; ++touch) {
            fixture_t fixture;
            setup(&fixture, (tiltmouse_motion_profile_t)p, touch != 0);
            for (unsigned n = 0; n < 80; ++n) {
                estimator_frame(&fixture, 20.0f, 0.0f, true, 4000);
            }
            assert(fixture.app.orientation.neutral_valid);
            assert(fabsf(fixture.app.orientation.neutral_roll_deg - 20.0f) < 0.00001f);
            assert(fixture.app.touch_valid);

            estimator_frame(&fixture, 0.0f, 500.0f, false, 60000);
            assert(fixture.app.orientation.gravity_rebase_pending);
            assert(!fixture.app.orientation.neutral_valid);
            for (unsigned n = 0; n < 16; ++n) {
                estimator_frame(&fixture, 0.0f, 500.0f, false, 4000);
                assert(!fixture.app.orientation.neutral_valid);
                assert(fixture.app.quiet_samples == 0);
                assert(!fixture.app.neutral_confidence.ready);
                assert(fixture.app.last_dx == 0 && fixture.app.last_dy == 0);
            }

            estimator_frame(&fixture, 0.0f, 0.0f, true, 4000);
            const uint64_t first_usable = fixture.now_us;
            assert(!fixture.app.orientation.gravity_rebase_pending);
            assert(!fixture.app.orientation.neutral_valid);
            assert(fixture.app.orientation.roll_deg == 0.0f);
            const unsigned intervals = fixture.app.config.confidence_neutral ? 32 : 31;
            for (unsigned n = 1; n <= intervals; ++n) {
                estimator_frame(&fixture, 0.0f, 0.0f, true, 4000);
                assert(fixture.app.orientation.neutral_valid == (n == intervals));
            }
            const uint64_t expected_dwell = fixture.app.config.confidence_neutral
                ? UINT64_C(128000) : UINT64_C(124000);
            assert(fixture.now_us - first_usable == expected_dwell);
            assert(fixture.app.orientation.neutral_roll_deg == 0.0f);
            for (unsigned n = 0; n < 250; ++n) {
                estimator_frame(&fixture, 0.0f, 0.0f, true, 4000);
            }
            assert(fixture.sink.cursor_x == 0 && fixture.sink.cursor_y == 0);
        }
    }
}

static void native_bias_stationarity_and_fault_recovery(void)
{
    const float flat[3] = {0.0f, 0.0f, -1.0f};
    const float bias[3] = {-1.9f, 10.3f, -0.83f};
    const float outside_limit[3] = {-1.9f, 17.0f, -0.83f};
    for (int p = 0; p < TILTMOUSE_MOTION_PROFILE_COUNT; ++p) {
        fixture_t fixture;
        setup(&fixture, (tiltmouse_motion_profile_t)p, false);
        for (unsigned n = 0; n < 750; ++n) {
            native_tick(&fixture, flat, outside_limit);
            assert(!observed_bias(&fixture)->ready);
            assert(!fixture.app.orientation.initialized);
            assert(!fixture.app.orientation.neutral_valid);
        }
        assert(fixture.sink.cursor_x == 0 && fixture.sink.cursor_y == 0);
        for (unsigned n = 0; n < 300; ++n) {
            native_tick(&fixture, flat, bias);
        }
        assert(observed_bias(&fixture)->ready && fixture.app.orientation.neutral_valid);
        float qualified_bias[3];
        memcpy(qualified_bias, observed_bias(&fixture)->bias_dps, sizeof(qualified_bias));
        for (unsigned i = 0; i < 3; ++i) {
            assert(fabsf(qualified_bias[i] - bias[i]) < 0.001f);
        }
        for (unsigned n = 0; n < 15000; ++n) {
            native_tick(&fixture, flat, bias);
        }
        assert(memcmp(qualified_bias, observed_bias(&fixture)->bias_dps,
            sizeof(qualified_bias)) == 0);
        assert(fixture.sink.cursor_x == 0 && fixture.sink.cursor_y == 0);

        /* Coherent physical-frame rotation, then a hold: establish active
         * motion before invalidating the input, without mutating app state. */
        for (unsigned n = 1; n <= 250; ++n) {
            const float roll = fminf(10.0f, (float)n * 0.2f);
            const float accel[3] = {0.0f, -sinf(roll * RAD), -cosf(roll * RAD)};
            const float gyro[3] = {bias[0] + (n <= 50 ? 50.0f : 0.0f), bias[1], bias[2]};
            native_tick(&fixture, accel, gyro);
        }
        assert(fixture.sink.cursor_x < 0 && fixture.sink.cursor_y == 0);
        assert(memcmp(qualified_bias, observed_bias(&fixture)->bias_dps,
            sizeof(qualified_bias)) == 0);

        const float invalid[3] = {NAN, bias[1], bias[2]};
        native_tick(&fixture, flat, invalid);
        assert(!observed_bias(&fixture)->ready);
        assert(!fixture.app.orientation.neutral_valid && !fixture.app.imu_valid);
        assert(fixture.app.imu_errors == 1);
        const int64_t stopped_x = fixture.sink.cursor_x;
        for (unsigned n = 0; n < 300; ++n) {
            native_tick(&fixture, flat, bias);
        }
        assert(observed_bias(&fixture)->ready && fixture.app.orientation.neutral_valid);
        assert(fixture.sink.cursor_x == stopped_x && fixture.sink.cursor_y == 0);
        assert(fabsf(fixture.app.orientation.neutral_roll_deg) < 0.001f);

        /* Acquisition-time reversal fails at the bias ingress and prevents
         * a previously qualified pose being reused as fresh mouse movement. */
        fixture.now_us += 4000;
        assert(native_acquisition(&fixture, flat, bias, fixture.now_us - 8000) ==
            TM_GYRO_BIAS_INVALID_SAMPLE);
        service_inputs(&fixture);
        assert(!observed_bias(&fixture)->ready && !fixture.app.orientation.neutral_valid);
        for (unsigned n = 0; n < 300; ++n) {
            native_tick(&fixture, flat, bias);
        }
        assert(observed_bias(&fixture)->ready && fixture.app.orientation.neutral_valid);
        assert(fixture.sink.cursor_x == stopped_x && fixture.sink.cursor_y == 0);
        assert(fixture.app.imu_errors == 2 && fixture.app.imu_recoveries == 2);
    }
}

static void rejected_configuration_does_not_replace_live_state(void)
{
    for (int p = 0; p < TILTMOUSE_MOTION_PROFILE_COUNT; ++p) {
        fixture_t fixture;
        setup(&fixture, (tiltmouse_motion_profile_t)p, true);
        tm_app_pipeline_t snapshot;
        memcpy(&snapshot, &fixture.app, sizeof(snapshot));
        tm_app_config_t invalid = fixture.app.config;
        invalid.motion.x.linear_gain_counts_per_s_per_deg = 10000.0f;
        assert(!tm_app_init(&fixture.app, &invalid, TM_MOUSE_TRANSPORT_USB,
            fixture.app.output));
        assert(memcmp(&snapshot, &fixture.app, sizeof(snapshot)) == 0);
        invalid = fixture.app.config;
        invalid.orientation.estimator = (tiltmouse_orientation_estimator_t)99;
        assert(!tm_app_init(&fixture.app, &invalid, TM_MOUSE_TRANSPORT_USB,
            fixture.app.output));
        assert(memcmp(&snapshot, &fixture.app, sizeof(snapshot)) == 0);
    }
}

int main(void)
{
    gap_recovery_has_no_stale_neutral();
    native_bias_stationarity_and_fault_recovery();
    rejected_configuration_does_not_replace_live_state();
    puts("precision integration: five profiles, both touch modes, gap dwell, "
         "60s idle, bounded offset and active-motion fault recovery pass");
    return 0;
}
