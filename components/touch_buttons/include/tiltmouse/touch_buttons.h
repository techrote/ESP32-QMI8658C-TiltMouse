#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "tiltmouse/touch_channels.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    TILTMOUSE_TOUCH_FUSION_SUM = 0,
    TILTMOUSE_TOUCH_FUSION_STRONG_OR_TWO_MODERATE = 1,
    TILTMOUSE_TOUCH_FUSION_TWO_OF_THREE = 2,
} tiltmouse_touch_fusion_policy_t;

typedef enum {
    /* TM-008 thresholds, normalization, calibration and adaptation. */
    TILTMOUSE_TOUCH_CONDITIONING_REFERENCE = 0,
    /* TM-009 experimental, opt-in coupling and recovery policy. */
    TILTMOUSE_TOUCH_CONDITIONING_ADAPTIVE = 1,
} tiltmouse_touch_conditioning_t;

typedef struct {
    uint32_t calibration_samples;
    float minimum_delta_ratio;
    float noise_multiplier;
    float maximum_normalized_evidence;
    float baseline_alpha;
    float noise_alpha;
    float baseline_freeze_evidence;

    tiltmouse_touch_fusion_policy_t fusion_policy;
    float sum_press;
    float sum_release;
    float strong_press;
    float strong_release;
    float moderate_press;
    float moderate_release;
    float vote_press;
    float vote_release;
    uint32_t press_debounce_samples;
    uint32_t release_debounce_samples;

    tiltmouse_touch_conditioning_t conditioning;
    float common_mode_gain;
    float common_mode_max_ratio;
    float calibration_max_span_ratio;
    float baseline_max_step_ratio;
    float noise_max_sample_ratio;
    uint32_t rearm_quiet_samples;
} tiltmouse_touch_buttons_config_t;

typedef struct {
    float baseline;
    float noise;
    float calibration_min;
    float calibration_max;
    float previous_conditioned;
    uint32_t calibration_count;
    bool calibrated;
    bool previous_conditioned_valid;
} tiltmouse_touch_channel_state_t;

typedef struct {
    bool pressed;
    uint32_t pending_count;
} tiltmouse_touch_group_state_t;

typedef struct {
    tiltmouse_touch_buttons_config_t config;
    tiltmouse_touch_channel_state_t channels[TILTMOUSE_TOUCH_CHANNEL_COUNT];
    tiltmouse_touch_group_state_t left;
    tiltmouse_touch_group_state_t right;
    uint32_t quiet_samples;
    uint32_t calibration_restarts;
    uint32_t invalid_frames;
    bool armed;
    bool initialized;
} tiltmouse_touch_buttons_t;

typedef struct {
    bool calibrated;
    bool left_pressed;
    bool right_pressed;
    float normalized[TILTMOUSE_TOUCH_CHANNEL_COUNT];
    float baseline[TILTMOUSE_TOUCH_CHANNEL_COUNT];
    float noise[TILTMOUSE_TOUCH_CHANNEL_COUNT];
    float reference_normalized;
    /* Before common-mode rejection; indices always refer to GPIO1..7. */
    float raw_normalized[TILTMOUSE_TOUCH_CHANNEL_COUNT];
    float signed_delta_ratio[TILTMOUSE_TOUCH_CHANNEL_COUNT];
    /* GPIO1..3 / GPIO5..7 physical groups, before application placement. */
    float group_confidence[2];
    float common_mode_ratio;
    bool common_mode_limited;
    bool input_valid;
    bool armed;
} tiltmouse_touch_buttons_output_t;

/** Provisional logic defaults; physical threshold tuning belongs to TM-008. */
tiltmouse_touch_buttons_config_t tiltmouse_touch_buttons_default_config(void);

/** Experimental candidate; no physical touch acceptance is implied. */
tiltmouse_touch_buttons_config_t tiltmouse_touch_buttons_adaptive_config(void);

bool tiltmouse_touch_buttons_config_valid(
    const tiltmouse_touch_buttons_config_t *config);

/** Initialize a pure, host-testable touch logic state machine. */
bool tiltmouse_touch_buttons_init(
    tiltmouse_touch_buttons_t *state,
    const tiltmouse_touch_buttons_config_t *config);

/** Release immediately on an acquisition fault. Reference mode recalibrates.
 * Adaptive mode retains a trusted baseline and requires fresh quiet input
 * before rearming, so a held contact cannot be learned into a new baseline.
 * Before first calibration it restarts the bounded startup window. */
void tiltmouse_touch_buttons_invalidate(tiltmouse_touch_buttons_t *state);

/**
 * Consume one raw GPIO1..GPIO7 frame.
 *
 * ESP32-S3 V2 raw values rise with touch. GPIO4 is normalized and exposed for
 * diagnostics but is never included in either logical button group.
 */
void tiltmouse_touch_buttons_update(
    tiltmouse_touch_buttons_t *state,
    const uint32_t raw[TILTMOUSE_TOUCH_CHANNEL_COUNT],
    tiltmouse_touch_buttons_output_t *output);

#ifdef __cplusplus
}
#endif
