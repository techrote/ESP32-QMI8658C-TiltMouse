#include <math.h>
#include <stddef.h>
#include <string.h>

#include "tiltmouse/touch_buttons.h"

static float abs_float(float value)
{
    return value < 0.0f ? -value : value;
}

static float max_float(float a, float b)
{
    return a > b ? a : b;
}

static float clamp_float(float value, float low, float high)
{
    if (value < low) {
        return low;
    }
    if (value > high) {
        return high;
    }
    return value;
}

static void increment_saturating(uint32_t *value)
{
    if (*value != UINT32_MAX) {
        ++*value;
    }
}

bool tiltmouse_touch_buttons_config_valid(
    const tiltmouse_touch_buttons_config_t *config)
{
    if (config == NULL || config->calibration_samples == 0U) {
        return false;
    }
    const float values[] = {
        config->minimum_delta_ratio, config->noise_multiplier,
        config->maximum_normalized_evidence, config->baseline_alpha,
        config->noise_alpha, config->baseline_freeze_evidence,
        config->sum_press, config->sum_release,
        config->strong_press, config->strong_release,
        config->moderate_press, config->moderate_release,
        config->vote_press, config->vote_release,
        config->common_mode_gain, config->common_mode_max_ratio,
        config->calibration_max_span_ratio, config->baseline_max_step_ratio,
        config->noise_max_sample_ratio,
    };
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); ++i) {
        if (!isfinite(values[i])) {
            return false;
        }
    }
    if (config->minimum_delta_ratio <= 0.0f || config->noise_multiplier <= 0.0f ||
        config->maximum_normalized_evidence <= 0.0f) {
        return false;
    }
    if (config->baseline_alpha <= 0.0f || config->baseline_alpha > 1.0f ||
        config->noise_alpha <= 0.0f || config->noise_alpha > 1.0f ||
        config->baseline_freeze_evidence <= 0.0f) {
        return false;
    }
    if (config->sum_release <= 0.0f || config->strong_release <= 0.0f ||
        config->moderate_release <= 0.0f || config->vote_release <= 0.0f ||
        config->sum_release > config->sum_press ||
        config->strong_release > config->strong_press ||
        config->moderate_release > config->moderate_press ||
        config->vote_release > config->vote_press) {
        return false;
    }
    if (config->press_debounce_samples == 0U || config->release_debounce_samples == 0U) {
        return false;
    }
    if (config->conditioning < TILTMOUSE_TOUCH_CONDITIONING_REFERENCE ||
        config->conditioning > TILTMOUSE_TOUCH_CONDITIONING_ADAPTIVE) {
        return false;
    }
    if (config->conditioning == TILTMOUSE_TOUCH_CONDITIONING_ADAPTIVE &&
        (config->common_mode_gain < 0.0f || config->common_mode_gain > 1.0f ||
         config->common_mode_max_ratio <= 0.0f ||
         config->common_mode_max_ratio > 0.25f ||
         config->calibration_max_span_ratio <= 0.0f ||
         config->calibration_max_span_ratio > config->minimum_delta_ratio ||
         config->baseline_max_step_ratio <= 0.0f ||
         config->baseline_max_step_ratio > config->minimum_delta_ratio ||
         config->noise_max_sample_ratio <= 0.0f ||
         config->noise_max_sample_ratio > 0.25f ||
         config->rearm_quiet_samples == 0U)) {
        return false;
    }
    return config->fusion_policy >= TILTMOUSE_TOUCH_FUSION_SUM &&
           config->fusion_policy <= TILTMOUSE_TOUCH_FUSION_TWO_OF_THREE;
}

tiltmouse_touch_buttons_config_t tiltmouse_touch_buttons_default_config(void)
{
    return (tiltmouse_touch_buttons_config_t){
        .calibration_samples = 16,
        .minimum_delta_ratio = 0.005f,
        .noise_multiplier = 6.0f,
        .maximum_normalized_evidence = 8.0f,
        .baseline_alpha = 0.01f,
        .noise_alpha = 0.05f,
        .baseline_freeze_evidence = 0.50f,
        .fusion_policy = TILTMOUSE_TOUCH_FUSION_STRONG_OR_TWO_MODERATE,
        .sum_press = 2.0f,
        .sum_release = 1.2f,
        .strong_press = 2.0f,
        .strong_release = 1.2f,
        .moderate_press = 0.9f,
        .moderate_release = 0.6f,
        .vote_press = 1.0f,
        .vote_release = 0.7f,
        .press_debounce_samples = 2,
        .release_debounce_samples = 2,
        .conditioning = TILTMOUSE_TOUCH_CONDITIONING_REFERENCE,
    };
}

tiltmouse_touch_buttons_config_t tiltmouse_touch_buttons_adaptive_config(void)
{
    tiltmouse_touch_buttons_config_t config = tiltmouse_touch_buttons_default_config();
    config.conditioning = TILTMOUSE_TOUCH_CONDITIONING_ADAPTIVE;
    config.calibration_samples = 32U;
    config.common_mode_gain = 1.0f;
    config.common_mode_max_ratio = 0.03f;
    config.calibration_max_span_ratio = 0.004f;
    config.baseline_max_step_ratio = 0.0002f;
    config.noise_max_sample_ratio = 0.001f;
    config.rearm_quiet_samples = 8U;
    return config;
}

bool tiltmouse_touch_buttons_init(
    tiltmouse_touch_buttons_t *state,
    const tiltmouse_touch_buttons_config_t *config)
{
    if (state == NULL || !tiltmouse_touch_buttons_config_valid(config)) {
        return false;
    }

    memset(state, 0, sizeof(*state));
    state->config = *config;
    state->initialized = true;
    return true;
}

static void calibrate_channel(
    tiltmouse_touch_channel_state_t *channel,
    uint32_t raw,
    uint32_t target_samples)
{
    const float value = (float)raw;
    const uint32_t count = channel->calibration_count + 1U;

    if (count == 1U) {
        channel->baseline = value;
        channel->noise = 0.0f;
        channel->calibration_min = value;
        channel->calibration_max = value;
    } else {
        const float previous_baseline = channel->baseline;
        channel->baseline += (value - channel->baseline) / (float)count;
        const float deviation = abs_float(value - previous_baseline);
        channel->noise += (deviation - channel->noise) / (float)count;
        if (value < channel->calibration_min) {
            channel->calibration_min = value;
        }
        if (value > channel->calibration_max) {
            channel->calibration_max = value;
        }
    }

    channel->calibration_count = count;
    channel->calibrated = count >= target_samples;
}

static bool all_channels_calibrated(const tiltmouse_touch_buttons_t *state)
{
    for (size_t i = 0; i < TILTMOUSE_TOUCH_CHANNEL_COUNT; ++i) {
        if (!state->channels[i].calibrated) {
            return false;
        }
    }
    return true;
}

void tiltmouse_touch_buttons_invalidate(tiltmouse_touch_buttons_t *state)
{
    if (state == NULL || !state->initialized) {
        return;
    }
    if (state->config.conditioning == TILTMOUSE_TOUCH_CONDITIONING_REFERENCE ||
        !all_channels_calibrated(state)) {
        const tiltmouse_touch_buttons_config_t config = state->config;
        const uint32_t invalid_frames = state->invalid_frames;
        const uint32_t calibration_restarts = state->calibration_restarts;
        (void)tiltmouse_touch_buttons_init(state, &config);
        state->invalid_frames = invalid_frames;
        state->calibration_restarts = calibration_restarts;
        return;
    }
    state->left = (tiltmouse_touch_group_state_t){0};
    state->right = (tiltmouse_touch_group_state_t){0};
    state->quiet_samples = 0U;
    state->armed = false;
    for (size_t i = 0; i < TILTMOUSE_TOUCH_CHANNEL_COUNT; ++i) {
        state->channels[i].previous_conditioned_valid = false;
    }
}

static float normalized_delta(
    const tiltmouse_touch_buttons_t *state,
    size_t channel_index,
    float delta)
{
    const tiltmouse_touch_channel_state_t *channel = &state->channels[channel_index];
    if (delta <= 0.0f) {
        return 0.0f;
    }

    const float relative_floor = channel->baseline * state->config.minimum_delta_ratio;
    const float noise_floor = channel->noise * state->config.noise_multiplier;
    const float scale = max_float(relative_floor, noise_floor);
    return clamp_float(
        delta / scale,
        0.0f,
        state->config.maximum_normalized_evidence);
}

static float median_three(float a, float b, float c)
{
    if (a > b) {
        const float swap = a;
        a = b;
        b = swap;
    }
    if (b > c) {
        b = c;
    }
    return a > b ? a : b;
}

static float common_mode_ratio(
    const tiltmouse_touch_buttons_t *state,
    tiltmouse_touch_buttons_output_t *output)
{
    const float *delta = output->signed_delta_ratio;
    const float low_group = median_three(delta[0], delta[1], delta[2]);
    const float high_group = median_three(delta[4], delta[5], delta[6]);
    float shared = delta[TILTMOUSE_TOUCH_REFERENCE];
    if (shared > low_group) {
        shared = low_group;
    }
    if (shared > high_group) {
        shared = high_group;
    }
    /* A reference-only disturbance or a lone cross-group outlier cannot
     * authorize correction. Localized simultaneous contacts are retained
     * when GPIO4 or either group median is quiet. */
    shared = max_float(shared, 0.0f);
    output->common_mode_limited = shared > state->config.common_mode_max_ratio;
    return clamp_float(shared, 0.0f, state->config.common_mode_max_ratio) *
           state->config.common_mode_gain;
}

static float group_confidence(
    const tiltmouse_touch_buttons_t *state,
    const float evidence[TILTMOUSE_TOUCH_CHANNEL_COUNT],
    const size_t indices[3])
{
    const tiltmouse_touch_buttons_config_t *config = &state->config;
    const float a = evidence[indices[0]];
    const float b = evidence[indices[1]];
    const float c = evidence[indices[2]];
    float score = 0.0f;
    switch (config->fusion_policy) {
    case TILTMOUSE_TOUCH_FUSION_SUM:
        score = (a + b + c) / config->sum_press;
        break;
    case TILTMOUSE_TOUCH_FUSION_STRONG_OR_TWO_MODERATE:
        score = max_float(max_float(a, b), c) / config->strong_press;
        score = max_float(score, median_three(a, b, c) / config->moderate_press);
        break;
    case TILTMOUSE_TOUCH_FUSION_TWO_OF_THREE:
        score = median_three(a, b, c) / config->vote_press;
        break;
    default:
        break;
    }
    return clamp_float(score, 0.0f, 1.0f);
}

static bool group_candidate(
    const tiltmouse_touch_buttons_t *state,
    const float evidence[TILTMOUSE_TOUCH_CHANNEL_COUNT],
    const size_t indices[3],
    bool currently_pressed)
{
    const tiltmouse_touch_buttons_config_t *config = &state->config;
    float sum = 0.0f;
    float strong_threshold;
    float moderate_threshold;
    float vote_threshold;
    unsigned moderate_count = 0U;
    unsigned vote_count = 0U;

    if (currently_pressed) {
        strong_threshold = config->strong_release;
        moderate_threshold = config->moderate_release;
        vote_threshold = config->vote_release;
    } else {
        strong_threshold = config->strong_press;
        moderate_threshold = config->moderate_press;
        vote_threshold = config->vote_press;
    }

    for (size_t i = 0; i < 3U; ++i) {
        const float value = evidence[indices[i]];
        sum += value;
        if (value >= moderate_threshold) {
            ++moderate_count;
        }
        if (value >= vote_threshold) {
            ++vote_count;
        }
    }

    switch (config->fusion_policy) {
    case TILTMOUSE_TOUCH_FUSION_SUM:
        return sum >= (currently_pressed ? config->sum_release : config->sum_press);
    case TILTMOUSE_TOUCH_FUSION_STRONG_OR_TWO_MODERATE:
        for (size_t i = 0; i < 3U; ++i) {
            if (evidence[indices[i]] >= strong_threshold) {
                return true;
            }
        }
        return moderate_count >= 2U;
    case TILTMOUSE_TOUCH_FUSION_TWO_OF_THREE:
        return vote_count >= 2U;
    default:
        return false;
    }
}

static void update_group(
    tiltmouse_touch_group_state_t *group,
    bool candidate,
    const tiltmouse_touch_buttons_config_t *config)
{
    if (candidate == group->pressed) {
        group->pending_count = 0U;
        return;
    }

    ++group->pending_count;
    const uint32_t required = candidate
                                  ? config->press_debounce_samples
                                  : config->release_debounce_samples;
    if (group->pending_count >= required) {
        group->pressed = candidate;
        group->pending_count = 0U;
    }
}

static void adapt_channel(
    tiltmouse_touch_buttons_t *state,
    size_t index,
    uint32_t raw,
    float evidence,
    bool group_frozen)
{
    if (group_frozen || evidence >= state->config.baseline_freeze_evidence) {
        return;
    }

    tiltmouse_touch_channel_state_t *channel = &state->channels[index];
    const float value = (float)raw;
    const float previous_baseline = channel->baseline;
    const float deviation = abs_float(value - previous_baseline);

    channel->baseline += state->config.baseline_alpha * (value - channel->baseline);
    channel->noise += state->config.noise_alpha * (deviation - channel->noise);
}

static void adapt_channel_bounded(
    tiltmouse_touch_buttons_t *state,
    size_t index,
    uint32_t raw,
    const tiltmouse_touch_buttons_output_t *output,
    bool group_frozen)
{
    tiltmouse_touch_channel_state_t *channel = &state->channels[index];
    const float value = (float)raw - output->common_mode_ratio * channel->baseline;
    if (!group_frozen &&
        output->raw_normalized[index] < state->config.baseline_freeze_evidence) {
        const float baseline_limit = channel->baseline * state->config.baseline_max_step_ratio;
        const float baseline_step = state->config.baseline_alpha * (value - channel->baseline);
        const float noise_limit = channel->baseline * state->config.noise_max_sample_ratio;
        /* Consecutive conditioned samples measure variation rather than
         * treating slow baseline lag as noise. Limit a recovery/release step
         * before the EWMA so it cannot desensitize the channel indefinitely. */
        if (channel->previous_conditioned_valid) {
            const float variation = clamp_float(
                0.5f * abs_float(value - channel->previous_conditioned),
                0.0f, noise_limit);
            channel->noise += state->config.noise_alpha * (variation - channel->noise);
        }
        channel->baseline += clamp_float(baseline_step, -baseline_limit, baseline_limit);
    }
    channel->previous_conditioned = value;
    channel->previous_conditioned_valid = true;
}

static bool raw_frame_valid(const uint32_t raw[TILTMOUSE_TOUCH_CHANNEL_COUNT])
{
    for (size_t i = 0; i < TILTMOUSE_TOUCH_CHANNEL_COUNT; ++i) {
        /* Zero/fully saturated hardware counters cannot establish touch.
         * No unmeasured board-specific sensitivity range is assumed. */
        if (raw[i] == 0U || raw[i] == UINT32_MAX) {
            return false;
        }
    }
    return true;
}

static bool calibration_unstable(
    const tiltmouse_touch_buttons_t *state,
    const uint32_t raw[TILTMOUSE_TOUCH_CHANNEL_COUNT])
{
    if (state->config.conditioning != TILTMOUSE_TOUCH_CONDITIONING_ADAPTIVE) {
        return false;
    }
    for (size_t i = 0; i < TILTMOUSE_TOUCH_CHANNEL_COUNT; ++i) {
        const tiltmouse_touch_channel_state_t *channel = &state->channels[i];
        if (channel->calibration_count == 0U) {
            continue;
        }
        const float value = (float)raw[i];
        const float low = value < channel->calibration_min ? value : channel->calibration_min;
        const float high = max_float(value, channel->calibration_max);
        if (high - low > channel->baseline * state->config.calibration_max_span_ratio) {
            return true;
        }
    }
    return false;
}

static void copy_calibration(
    const tiltmouse_touch_buttons_t *state,
    tiltmouse_touch_buttons_output_t *output)
{
    for (size_t i = 0; i < TILTMOUSE_TOUCH_CHANNEL_COUNT; ++i) {
        output->baseline[i] = state->channels[i].baseline;
        output->noise[i] = state->channels[i].noise;
    }
}

void tiltmouse_touch_buttons_update(
    tiltmouse_touch_buttons_t *state,
    const uint32_t raw[TILTMOUSE_TOUCH_CHANNEL_COUNT],
    tiltmouse_touch_buttons_output_t *output)
{
    if (output == NULL) {
        return;
    }
    memset(output, 0, sizeof(*output));
    if (state == NULL || !state->initialized || raw == NULL) {
        return;
    }
    if (!raw_frame_valid(raw)) {
        increment_saturating(&state->invalid_frames);
        tiltmouse_touch_buttons_invalidate(state);
        copy_calibration(state, output);
        output->calibrated = all_channels_calibrated(state);
        return;
    }
    output->input_valid = true;
    const bool adaptive =
        state->config.conditioning == TILTMOUSE_TOUCH_CONDITIONING_ADAPTIVE;

    if (!all_channels_calibrated(state)) {
        if (calibration_unstable(state, raw)) {
            increment_saturating(&state->calibration_restarts);
            tiltmouse_touch_buttons_invalidate(state);
        }
        for (size_t i = 0; i < TILTMOUSE_TOUCH_CHANNEL_COUNT; ++i) {
            if (!state->channels[i].calibrated) {
                calibrate_channel(
                    &state->channels[i],
                    raw[i],
                    state->config.calibration_samples);
            }
            output->baseline[i] = state->channels[i].baseline;
            output->noise[i] = state->channels[i].noise;
        }
        output->calibrated = all_channels_calibrated(state);
        state->armed = output->calibrated && !adaptive;
        output->armed = state->armed;
        return;
    }

    for (size_t i = 0; i < TILTMOUSE_TOUCH_CHANNEL_COUNT; ++i) {
        const float delta = (float)raw[i] - state->channels[i].baseline;
        output->signed_delta_ratio[i] = delta / state->channels[i].baseline;
        output->raw_normalized[i] = normalized_delta(state, i, delta);
        output->normalized[i] = output->raw_normalized[i];
    }
    output->reference_normalized = output->raw_normalized[TILTMOUSE_TOUCH_REFERENCE];
    if (adaptive) {
        output->common_mode_ratio = common_mode_ratio(state, output);
        for (size_t i = 0; i < TILTMOUSE_TOUCH_CHANNEL_COUNT; ++i) {
            const float delta = (float)raw[i] - state->channels[i].baseline;
            output->normalized[i] = normalized_delta(
                state, i, delta - output->common_mode_ratio * state->channels[i].baseline);
        }
        if (output->common_mode_limited) {
            /* Saturated shared evidence is not enough to infer two buttons.
             * Release and require a quiet observation against the preserved
             * baseline; do not absorb an ambiguous broad contact. */
            increment_saturating(&state->invalid_frames);
            tiltmouse_touch_buttons_invalidate(state);
            output->input_valid = false;
            output->calibrated = true;
            copy_calibration(state, output);
            return;
        }
    }

    static const size_t left_indices[3] = {
        TILTMOUSE_TOUCH_LEFT_1,
        TILTMOUSE_TOUCH_LEFT_2,
        TILTMOUSE_TOUCH_LEFT_3,
    };
    static const size_t right_indices[3] = {
        TILTMOUSE_TOUCH_RIGHT_1,
        TILTMOUSE_TOUCH_RIGHT_2,
        TILTMOUSE_TOUCH_RIGHT_3,
    };

    output->group_confidence[0] = group_confidence(state, output->normalized, left_indices);
    output->group_confidence[1] = group_confidence(state, output->normalized, right_indices);

    if (adaptive && !state->armed) {
        bool quiet = true;
        for (size_t i = 0; i < TILTMOUSE_TOUCH_CHANNEL_COUNT; ++i) {
            if (output->raw_normalized[i] >= state->config.baseline_freeze_evidence) {
                quiet = false;
            }
        }
        if (quiet) {
            increment_saturating(&state->quiet_samples);
            if (state->quiet_samples >= state->config.rearm_quiet_samples) {
                state->armed = true;
            }
        } else {
            state->quiet_samples = 0U;
        }
        /* A rearm frame never emits a press. Baselines stay fixed until
         * quiet input is established; held recovery cannot calibrate itself. */
        output->armed = state->armed;
        output->calibrated = true;
        copy_calibration(state, output);
        return;
    }

    const bool left_candidate =
        group_candidate(state, output->normalized, left_indices, state->left.pressed);
    const bool right_candidate =
        group_candidate(state, output->normalized, right_indices, state->right.pressed);

    update_group(&state->left, left_candidate, &state->config);
    update_group(&state->right, right_candidate, &state->config);

    const bool freeze_left = left_candidate || state->left.pressed;
    const bool freeze_right = right_candidate || state->right.pressed;

    for (size_t i = 0; i < TILTMOUSE_TOUCH_CHANNEL_COUNT; ++i) {
        bool group_frozen = false;
        if (i <= TILTMOUSE_TOUCH_LEFT_3) {
            group_frozen = freeze_left;
        } else if (i >= TILTMOUSE_TOUCH_RIGHT_1) {
            group_frozen = freeze_right;
        }
        if (adaptive) {
            adapt_channel_bounded(state, i, raw[i], output, group_frozen);
        } else {
            adapt_channel(state, i, raw[i], output->normalized[i], group_frozen);
        }
        output->baseline[i] = state->channels[i].baseline;
        output->noise[i] = state->channels[i].noise;
    }

    output->calibrated = true;
    output->left_pressed = state->left.pressed;
    output->right_pressed = state->right.pressed;
    output->armed = state->armed;
}
