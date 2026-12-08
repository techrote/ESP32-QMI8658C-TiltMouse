#include <assert.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "tiltmouse/touch_buttons.h"

#define BASELINE 10000U

static void fill(uint32_t raw[TILTMOUSE_TOUCH_CHANNEL_COUNT], uint32_t value)
{
    for (size_t i = 0; i < TILTMOUSE_TOUCH_CHANNEL_COUNT; ++i) {
        raw[i] = value;
    }
}

static tiltmouse_touch_buttons_t make(bool adaptive)
{
    tiltmouse_touch_buttons_t state;
    const tiltmouse_touch_buttons_config_t config = adaptive
        ? tiltmouse_touch_buttons_adaptive_config()
        : tiltmouse_touch_buttons_default_config();
    assert(tiltmouse_touch_buttons_init(&state, &config));
    return state;
}

static tiltmouse_touch_buttons_output_t step(
    tiltmouse_touch_buttons_t *state,
    const uint32_t raw[TILTMOUSE_TOUCH_CHANNEL_COUNT], unsigned repeat)
{
    tiltmouse_touch_buttons_output_t output = {0};
    for (unsigned i = 0; i < repeat; ++i) {
        tiltmouse_touch_buttons_update(state, raw, &output);
    }
    return output;
}

static unsigned mask(tiltmouse_touch_buttons_output_t output)
{
    return (output.left_pressed ? 1U : 0U) | (output.right_pressed ? 2U : 0U);
}

static void calibrate(tiltmouse_touch_buttons_t *state)
{
    uint32_t raw[TILTMOUSE_TOUCH_CHANNEL_COUNT];
    fill(raw, BASELINE);
    const unsigned count = state->config.calibration_samples + state->config.rearm_quiet_samples;
    const tiltmouse_touch_buttons_output_t output = step(state, raw, count);
    assert(output.calibrated && output.armed && output.input_valid);
    assert(mask(output) == 0U);
}

static void test_configuration_and_default_preservation(void)
{
    tiltmouse_touch_buttons_t state;
    tiltmouse_touch_buttons_config_t config = tiltmouse_touch_buttons_default_config();
    assert(config.conditioning == TILTMOUSE_TOUCH_CONDITIONING_REFERENCE);
    assert(config.calibration_samples == 16U);
    assert(config.press_debounce_samples == 2U && config.release_debounce_samples == 2U);
    assert(config.minimum_delta_ratio == 0.005f && config.noise_multiplier == 6.0f);
    assert(config.strong_press == 2.0f && config.moderate_press == 0.9f);
    assert(config.baseline_alpha == 0.01f && config.noise_alpha == 0.05f);
    assert(tiltmouse_touch_buttons_init(&state, &config));
    config.strong_press = NAN;
    assert(!tiltmouse_touch_buttons_init(&state, &config));
    config = tiltmouse_touch_buttons_default_config();
    config.minimum_delta_ratio = INFINITY;
    assert(!tiltmouse_touch_buttons_init(&state, &config));
    config = tiltmouse_touch_buttons_adaptive_config();
    config.common_mode_gain = 1.01f;
    assert(!tiltmouse_touch_buttons_init(&state, &config));
    config = tiltmouse_touch_buttons_adaptive_config();
    config.calibration_max_span_ratio = config.minimum_delta_ratio * 2.0f;
    assert(!tiltmouse_touch_buttons_init(&state, &config));
    config = tiltmouse_touch_buttons_adaptive_config();
    config.rearm_quiet_samples = 0U;
    assert(!tiltmouse_touch_buttons_init(&state, &config));
    config = tiltmouse_touch_buttons_default_config();
    config.vote_release = 0.0f;
    assert(!tiltmouse_touch_buttons_init(&state, &config));
}

static void test_calibration_confidence(void)
{
    tiltmouse_touch_buttons_t state = make(true);
    uint32_t raw[TILTMOUSE_TOUCH_CHANNEL_COUNT];
    fill(raw, BASELINE);
    tiltmouse_touch_buttons_output_t output;
    for (unsigned i = 0; i < 200U; ++i) {
        raw[1] = BASELINE + ((i & 1U) ? 100U : 0U);
        output = step(&state, raw, 1U);
        assert(!output.calibrated && !output.armed && mask(output) == 0U);
    }
    assert(state.calibration_restarts == 199U);
    fill(raw, BASELINE);
    output = step(&state, raw, state.config.calibration_samples);
    assert(output.calibrated && !output.armed && output.input_valid);
    output = step(&state, raw, state.config.rearm_quiet_samples - 1U);
    assert(!output.armed && mask(output) == 0U);
    output = step(&state, raw, 1U);
    assert(output.armed && mask(output) == 0U);
}

static void test_common_mode_and_local_contact(void)
{
    tiltmouse_touch_buttons_t reference = make(false);
    tiltmouse_touch_buttons_t adaptive = make(true);
    calibrate(&reference);
    calibrate(&adaptive);
    uint32_t raw[TILTMOUSE_TOUCH_CHANNEL_COUNT];
    fill(raw, BASELINE + 80U);
    const tiltmouse_touch_buttons_output_t old = step(&reference, raw, 1000U);
    tiltmouse_touch_buttons_output_t output = step(&adaptive, raw, 1000U);
    assert(mask(old) == 3U);
    assert(mask(output) == 0U && output.armed && output.input_valid);
    assert(output.common_mode_ratio > 0.0079f && output.common_mode_ratio < 0.0081f);
    assert(output.group_confidence[0] < 0.001f && output.group_confidence[1] < 0.001f);
    assert(output.raw_normalized[0] > 1.5f && output.normalized[0] < 0.001f);
    assert(output.baseline[0] == (float)BASELINE);

    raw[0] += 200U;
    output = step(&adaptive, raw, 2U);
    assert(mask(output) == 1U && output.group_confidence[0] == 1.0f);
    raw[4] += 200U;
    output = step(&adaptive, raw, 2U);
    assert(mask(output) == 3U && output.group_confidence[1] == 1.0f);
    fill(raw, BASELINE + 80U);
    output = step(&adaptive, raw, 2U);
    assert(mask(output) == 0U);
}

static void test_common_mode_requires_bilateral_support(void)
{
    tiltmouse_touch_buttons_t state = make(true);
    calibrate(&state);
    uint32_t raw[TILTMOUSE_TOUCH_CHANNEL_COUNT];
    fill(raw, BASELINE);
    raw[3] += 2000U;
    tiltmouse_touch_buttons_output_t output = step(&state, raw, 500U);
    assert(mask(output) == 0U && output.common_mode_ratio == 0.0f);
    assert(!output.common_mode_limited && output.input_valid);

    /* GPIO4 plus one cross-group outlier cannot cancel a real group. */
    raw[0] += 80U;
    raw[1] += 80U;
    raw[4] += 20U;
    output = step(&state, raw, 2U);
    assert(mask(output) == 1U && output.common_mode_ratio == 0.0f);
}

static void test_independent_group_scaling(void)
{
    tiltmouse_touch_buttons_t state = make(true);
    uint32_t raw[TILTMOUSE_TOUCH_CHANNEL_COUNT];
    const uint32_t baselines[7] = {5000U, 7000U, 9000U, 11000U, 13000U, 15000U, 17000U};
    memcpy(raw, baselines, sizeof(raw));
    assert(step(&state, raw, 40U).armed);
    for (size_t i = 0; i < 7U; ++i) {
        raw[i] += baselines[i] / 100U;
    }
    tiltmouse_touch_buttons_output_t output = step(&state, raw, 20U);
    assert(mask(output) == 0U);
    assert(output.common_mode_ratio > 0.00999f && output.common_mode_ratio < 0.01001f);
    raw[0] += baselines[0] / 50U;
    raw[5] += baselines[5] / 50U;
    output = step(&state, raw, 2U);
    assert(mask(output) == 3U);
}

static void test_simultaneous_and_long_hold(void)
{
    tiltmouse_touch_buttons_t state = make(true);
    calibrate(&state);
    uint32_t raw[TILTMOUSE_TOUCH_CHANNEL_COUNT];
    fill(raw, BASELINE);
    for (size_t i = 0; i < 7U; ++i) {
        if (i != TILTMOUSE_TOUCH_REFERENCE) {
            raw[i] += 140U;
        }
    }
    tiltmouse_touch_buttons_output_t output = step(&state, raw, 1U);
    assert(mask(output) == 0U);
    output = step(&state, raw, 1U);
    assert(mask(output) == 3U && output.common_mode_ratio == 0.0f);
    output = step(&state, raw, 75000U); /* ten minutes at 125 Hz */
    assert(mask(output) == 3U);
    for (size_t i = 0; i < 7U; ++i) {
        assert(output.baseline[i] == (float)BASELINE);
    }
    fill(raw, BASELINE);
    assert(mask(step(&state, raw, 1U)) == 3U);
    assert(mask(step(&state, raw, 1U)) == 0U);
}

static void test_fault_release_and_quiet_rearm(void)
{
    tiltmouse_touch_buttons_t state = make(true);
    calibrate(&state);
    uint32_t raw[TILTMOUSE_TOUCH_CHANNEL_COUNT];
    fill(raw, BASELINE);
    raw[0] += 200U;
    assert(mask(step(&state, raw, 2U)) == 1U);
    tiltmouse_touch_buttons_invalidate(&state);
    assert(!state.left.pressed && !state.right.pressed && !state.armed);
    tiltmouse_touch_buttons_output_t output = step(&state, raw, 10000U);
    assert(!output.armed && mask(output) == 0U && output.calibrated);
    assert(output.baseline[0] == (float)BASELINE);
    fill(raw, BASELINE);
    assert(!step(&state, raw, 7U).armed);
    assert(step(&state, raw, 1U).armed);
    raw[0] += 200U;
    assert(mask(step(&state, raw, 2U)) == 1U);
    raw[6] = 0U;
    output = step(&state, raw, 1U);
    assert(!output.input_valid && !output.armed && mask(output) == 0U);
    assert(state.invalid_frames == 1U);
    raw[6] = BASELINE;
    assert(!step(&state, raw, 100U).armed);
    raw[6] = UINT32_MAX;
    output = step(&state, raw, 1U);
    assert(!output.input_valid && mask(output) == 0U);
    assert(state.invalid_frames == 2U);

    tiltmouse_touch_buttons_t reference = make(false);
    calibrate(&reference);
    tiltmouse_touch_buttons_invalidate(&reference);
    assert(reference.channels[0].calibration_count == 0U);
    fill(raw, BASELINE);
    assert(!step(&reference, raw, 15U).armed);
    assert(step(&reference, raw, 1U).armed);
}

static void test_broad_contact_ambiguity_and_bound(void)
{
    tiltmouse_touch_buttons_t state = make(true);
    calibrate(&state);
    uint32_t raw[TILTMOUSE_TOUCH_CHANNEL_COUNT];
    fill(raw, BASELINE + 150U);
    /* Retained negative finding: real simultaneous contacts with the exact
     * same signal on GPIO4 are indistinguishable from shared interference. */
    tiltmouse_touch_buttons_output_t output = step(&state, raw, 100U);
    assert(mask(output) == 0U && output.input_valid);
    fill(raw, BASELINE + 400U);
    output = step(&state, raw, 1U);
    assert(output.common_mode_limited && !output.input_valid && !output.armed);
    assert(output.common_mode_ratio <= state.config.common_mode_max_ratio);
    assert(mask(output) == 0U && output.baseline[0] == (float)BASELINE);
    fill(raw, BASELINE + 150U);
    output = step(&state, raw, 200U);
    assert(!output.armed && mask(output) == 0U);
    fill(raw, BASELINE);
    output = step(&state, raw, 8U);
    assert(output.armed && mask(output) == 0U);
}

static void test_startup_held_contact_limit(void)
{
    tiltmouse_touch_buttons_t state = make(true);
    uint32_t raw[TILTMOUSE_TOUCH_CHANNEL_COUNT];
    fill(raw, BASELINE);
    raw[0] += 150U;
    tiltmouse_touch_buttons_output_t output = step(&state, raw, 100U);
    /* With no trusted prior baseline, a stationary contact at power-up
     * cannot be identified. It is absorbed but does not synthesize a press. */
    assert(output.armed && mask(output) == 0U);
    assert(output.baseline[0] == (float)BASELINE + 150.0f);
    fill(raw, BASELINE);
    output = step(&state, raw, 500U);
    assert(mask(output) == 0U);
    assert(output.baseline[0] < (float)BASELINE + 2.0f);
    raw[0] += 150U;
    output = step(&state, raw, 2U);
    assert(mask(output) == 1U);
}

static void test_noise_and_baseline_bounds(void)
{
    tiltmouse_touch_buttons_t state = make(true);
    calibrate(&state);
    uint32_t raw[TILTMOUSE_TOUCH_CHANNEL_COUNT];
    fill(raw, BASELINE);
    const float original = state.channels[0].baseline;
    raw[0] -= 1000U;
    tiltmouse_touch_buttons_output_t output = step(&state, raw, 1U);
    assert(original - output.baseline[0] <= original * state.config.baseline_max_step_ratio + 0.001f);
    assert(mask(output) == 0U);
    state = make(true);
    calibrate(&state);
    for (unsigned i = 0; i < 20000U; ++i) {
        for (size_t channel = 0; channel < 7U; ++channel) {
            const int noise = (int)((i * 7U + (unsigned)channel * 3U) % 11U) - 5;
            raw[channel] = (uint32_t)((int)BASELINE + noise);
        }
        output = step(&state, raw, 1U);
        assert(mask(output) == 0U && output.input_valid && output.armed);
        for (size_t channel = 0; channel < 7U; ++channel) {
            assert(isfinite(output.normalized[channel]));
            assert(output.noise[channel] < 5.1f);
        }
    }
    fill(raw, BASELINE);
    raw[0] += 500U;
    assert(mask(step(&state, raw, 1U)) == 0U);
    fill(raw, BASELINE);
    assert(mask(step(&state, raw, 2U)) == 0U);
}

static void test_no_gpio4_authority_for_all_policies(void)
{
    for (int policy = TILTMOUSE_TOUCH_FUSION_SUM;
         policy <= TILTMOUSE_TOUCH_FUSION_TWO_OF_THREE; ++policy) {
        tiltmouse_touch_buttons_config_t config = tiltmouse_touch_buttons_adaptive_config();
        config.fusion_policy = (tiltmouse_touch_fusion_policy_t)policy;
        tiltmouse_touch_buttons_t state;
        assert(tiltmouse_touch_buttons_init(&state, &config));
        calibrate(&state);
        uint32_t raw[TILTMOUSE_TOUCH_CHANNEL_COUNT];
        fill(raw, BASELINE);
        raw[3] += 30000U;
        const tiltmouse_touch_buttons_output_t output = step(&state, raw, 100U);
        assert(mask(output) == 0U && output.armed);
        assert(output.reference_normalized == config.maximum_normalized_evidence);
        assert(output.common_mode_ratio == 0.0f);
    }
}

int main(void)
{
    test_configuration_and_default_preservation();
    test_calibration_confidence();
    test_common_mode_and_local_contact();
    test_common_mode_requires_bilateral_support();
    test_independent_group_scaling();
    test_simultaneous_and_long_hold();
    test_fault_release_and_quiet_rearm();
    test_broad_contact_ambiguity_and_bound();
    test_startup_held_contact_limit();
    test_noise_and_baseline_bounds();
    test_no_gpio4_authority_for_all_policies();
    puts("touch precision: 11 deterministic campaigns passed; physical acceptance remains open");
    return 0;
}
