#include "tiltmouse/app_profiles.h"

#include <stddef.h>
#include <math.h>

bool tm_app_profile_config(tiltmouse_motion_profile_t profile,
                           bool adaptive_touch, tm_app_config_t *config)
{
    if (config == NULL) {
        return false;
    }
    tm_app_config_t candidate = tm_app_default_config();
    if (!tiltmouse_motion_profile_config(profile,
            &candidate.orientation, &candidate.motion)) {
        return false;
    }
    candidate.confidence_neutral = profile != TILTMOUSE_MOTION_PROFILE_REFERENCE;
    candidate.robust_gyro_bias = profile == TILTMOUSE_MOTION_PROFILE_ADAPTIVE;
    if (adaptive_touch) {
        candidate.touch = tiltmouse_touch_buttons_adaptive_config();
    }
    *config = candidate;
    return true;
}

bool tm_app_apply_tuning(tm_app_config_t *config, const tm_app_tuning_t *tuning)
{
    if (config == NULL || tuning == NULL ||
        (tuning->set_speed && (tuning->speed_percent < 25U || tuning->speed_percent > 200U)) ||
        (tuning->set_deadzone && tuning->deadzone_mdeg > 10000U) ||
        (tuning->set_exponent && (tuning->exponent_milli < 1000U || tuning->exponent_milli > 4000U))) {
        return false;
    }
    tm_app_config_t candidate = *config;
    if (tuning->set_speed) {
        const float scale = (float)tuning->speed_percent / 100.0f;
        candidate.motion.x.gain_counts_per_s *= scale;
        candidate.motion.y.gain_counts_per_s *= scale;
        candidate.motion.x.linear_gain_counts_per_s_per_deg *= scale;
        candidate.motion.y.linear_gain_counts_per_s_per_deg *= scale;
        candidate.motion.x.max_velocity_counts_per_s *= scale;
        candidate.motion.y.max_velocity_counts_per_s *= scale;
    }
    if (tuning->set_deadzone) {
        candidate.motion.x.deadzone_deg = (float)tuning->deadzone_mdeg / 1000.0f;
        candidate.motion.y.deadzone_deg = candidate.motion.x.deadzone_deg;
        candidate.motion.neutral_hysteresis_deg = fminf(
            candidate.motion.neutral_hysteresis_deg, candidate.motion.x.deadzone_deg);
    }
    if (tuning->set_exponent) {
        candidate.motion.x.response_exponent = (float)tuning->exponent_milli / 1000.0f;
        candidate.motion.y.response_exponent = candidate.motion.x.response_exponent;
    }
    if (!tiltmouse_mouse_motion_config_valid(&candidate.motion)) {
        return false;
    }
    *config = candidate;
    return true;
}
