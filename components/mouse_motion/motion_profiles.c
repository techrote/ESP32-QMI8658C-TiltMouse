#include "tiltmouse/motion_profiles.h"

#include <stddef.h>
#include <string.h>

static void adaptive_orientation(tiltmouse_orientation_config_t *config)
{
    config->estimator = TILTMOUSE_ORIENTATION_ADAPTIVE_COMPLEMENTARY;
    config->accel_full_trust_error_g = 0.04f;
    config->accel_zero_trust_error_g = 0.18f;
    config->innovation_full_trust_deg = 3.0f;
    config->innovation_zero_trust_deg = 12.0f;
    config->innovation_min_trust = 0.02f;
}

static void control_curve(tiltmouse_mouse_motion_config_t *config,
                          float deadzone, float soft_width, float linear_gain,
                          float gain, float exponent)
{
    config->x.deadzone_deg = deadzone;
    config->x.soft_deadzone_deg = soft_width;
    config->x.linear_gain_counts_per_s_per_deg = linear_gain;
    config->x.gain_counts_per_s = gain;
    config->x.max_velocity_counts_per_s = gain;
    config->x.response_exponent = exponent;
    config->y = config->x;
    config->y.source = TILTMOUSE_MOTION_AXIS_PITCH;
    config->y.invert = false;
}

static void angle_filter(tiltmouse_mouse_motion_config_t *config,
                         float min_hz, float max_hz, float beta,
                         float hysteresis)
{
    config->min_cutoff_hz = min_hz;
    config->max_cutoff_hz = max_hz;
    config->speed_coefficient = beta;
    config->derivative_cutoff_hz = 1.0f;
    config->neutral_hysteresis_deg = hysteresis;
}

bool tiltmouse_motion_profile_config(
    tiltmouse_motion_profile_t profile,
    tiltmouse_orientation_config_t *orientation,
    tiltmouse_mouse_motion_config_t *motion)
{
    if (orientation == NULL || motion == NULL ||
        profile < TILTMOUSE_MOTION_PROFILE_REFERENCE ||
        profile >= TILTMOUSE_MOTION_PROFILE_COUNT) {
        return false;
    }
    *orientation = tiltmouse_orientation_default_config();
    *motion = tiltmouse_mouse_motion_default_config();
    if (profile == TILTMOUSE_MOTION_PROFILE_REFERENCE) {
        return true;
    }
    switch (profile) {
    case TILTMOUSE_MOTION_PROFILE_PRECISION:
        control_curve(motion, 0.50f, 0.20f, 3.0f, 900.0f, 2.0f);
        angle_filter(motion, 8.0f, 35.0f, 0.06f, 0.20f);
        break;
    case TILTMOUSE_MOTION_PROFILE_RAPID:
        control_curve(motion, 1.50f, 0.50f, 4.0f, 1800.0f, 1.6f);
        angle_filter(motion, 14.0f, 45.0f, 0.08f, 0.35f);
        break;
    case TILTMOUSE_MOTION_PROFILE_STEADY:
        control_curve(motion, 2.00f, 0.60f, 2.0f, 850.0f, 2.1f);
        angle_filter(motion, 2.2f, 30.0f, 0.035f, 0.50f);
        break;
    case TILTMOUSE_MOTION_PROFILE_ADAPTIVE:
        adaptive_orientation(orientation);
        orientation->estimator = TILTMOUSE_ORIENTATION_GRAVITY_VECTOR;
        control_curve(motion, 0.70f, 0.30f, 3.5f, 1200.0f, 2.0f);
        angle_filter(motion, 5.0f, 40.0f, 0.09f, 0.25f);
        break;
    default:
        return false;
    }
    return tiltmouse_orientation_config_valid(orientation) &&
        tiltmouse_mouse_motion_config_valid(motion);
}

const char *tiltmouse_motion_profile_name(tiltmouse_motion_profile_t profile)
{
    switch (profile) {
    case TILTMOUSE_MOTION_PROFILE_REFERENCE: return "reference";
    case TILTMOUSE_MOTION_PROFILE_PRECISION: return "precision";
    case TILTMOUSE_MOTION_PROFILE_RAPID: return "rapid";
    case TILTMOUSE_MOTION_PROFILE_STEADY: return "steady";
    case TILTMOUSE_MOTION_PROFILE_ADAPTIVE: return "adaptive";
    default: return "invalid";
    }
}

bool tiltmouse_motion_profile_parse(
    const char *name, tiltmouse_motion_profile_t *profile)
{
    if (name == NULL || profile == NULL) {
        return false;
    }
    for (int i = 0; i < TILTMOUSE_MOTION_PROFILE_COUNT; ++i) {
        if (strcmp(name, tiltmouse_motion_profile_name(
                (tiltmouse_motion_profile_t)i)) == 0) {
            *profile = (tiltmouse_motion_profile_t)i;
            return true;
        }
    }
    return false;
}
