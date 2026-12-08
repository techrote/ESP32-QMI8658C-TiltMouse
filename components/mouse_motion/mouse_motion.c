#include "tiltmouse/mouse_motion.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

#define TILTMOUSE_TWO_PI 6.2831853071795864769f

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

static bool axis_config_valid(const tiltmouse_motion_axis_config_t *axis)
{
    const bool basic = axis != NULL &&
           (axis->source == TILTMOUSE_MOTION_AXIS_ROLL ||
            axis->source == TILTMOUSE_MOTION_AXIS_PITCH) &&
           isfinite(axis->deadzone_deg) && axis->deadzone_deg >= 0.0f &&
           isfinite(axis->max_tilt_deg) && axis->max_tilt_deg > axis->deadzone_deg &&
           isfinite(axis->response_exponent) && axis->response_exponent > 0.0f &&
           isfinite(axis->gain_counts_per_s) && axis->gain_counts_per_s >= 0.0f &&
           isfinite(axis->max_velocity_counts_per_s) &&
           axis->max_velocity_counts_per_s >= 0.0f &&
           isfinite(axis->soft_deadzone_deg) && axis->soft_deadzone_deg >= 0.0f &&
           axis->soft_deadzone_deg < axis->max_tilt_deg - axis->deadzone_deg &&
           isfinite(axis->linear_gain_counts_per_s_per_deg) &&
           axis->linear_gain_counts_per_s_per_deg >= 0.0f;
    if (!basic) {
        return false;
    }
    const float effective_span = axis->max_tilt_deg - axis->deadzone_deg -
                                  0.5f * axis->soft_deadzone_deg;
    return axis->linear_gain_counts_per_s_per_deg * effective_span <=
        axis->gain_counts_per_s;
}

tiltmouse_mouse_motion_config_t tiltmouse_mouse_motion_default_config(void)
{
    return (tiltmouse_mouse_motion_config_t){
        .x = {
            .source = TILTMOUSE_MOTION_AXIS_ROLL,
            .invert = true,
            .deadzone_deg = 3.0f,
            .max_tilt_deg = 35.0f,
            .response_exponent = 1.6f,
            .gain_counts_per_s = 900.0f,
            .max_velocity_counts_per_s = 1000.0f,
        },
        .y = {
            .source = TILTMOUSE_MOTION_AXIS_PITCH,
            .invert = false,
            .deadzone_deg = 3.0f,
            .max_tilt_deg = 35.0f,
            .response_exponent = 1.6f,
            .gain_counts_per_s = 900.0f,
            .max_velocity_counts_per_s = 1000.0f,
        },
        .max_report_dt_s = 0.050f,
        .max_delta_per_report = 127,
    };
}

bool tiltmouse_mouse_motion_config_valid(const tiltmouse_mouse_motion_config_t *config)
{
    const bool common = config != NULL && axis_config_valid(&config->x) &&
           axis_config_valid(&config->y) && isfinite(config->max_report_dt_s) &&
           config->max_report_dt_s > 0.0f && config->max_delta_per_report > 0 &&
           config->max_delta_per_report <= 127 &&
           isfinite(config->neutral_hysteresis_deg) &&
           config->neutral_hysteresis_deg >= 0.0f &&
           config->neutral_hysteresis_deg <= config->x.deadzone_deg &&
           config->neutral_hysteresis_deg <= config->y.deadzone_deg;
    if (!common) {
        return false;
    }
    if (config->min_cutoff_hz == 0.0f) {
        return true;
    }
    return isfinite(config->min_cutoff_hz) && config->min_cutoff_hz > 0.0f &&
        isfinite(config->max_cutoff_hz) &&
        config->max_cutoff_hz >= config->min_cutoff_hz &&
        config->max_cutoff_hz <= 125.0f &&
        isfinite(config->speed_coefficient) && config->speed_coefficient >= 0.0f &&
        isfinite(config->derivative_cutoff_hz) && config->derivative_cutoff_hz > 0.0f;
}

void tiltmouse_mouse_motion_reset(tiltmouse_mouse_motion_state_t *state)
{
    if (state == NULL) {
        return;
    }

    memset(state, 0, sizeof(*state));
}

static float relative_angle(
    const tiltmouse_orientation_pose_t *pose,
    tiltmouse_motion_axis_source_t source)
{
    if (source == TILTMOUSE_MOTION_AXIS_ROLL) {
        return pose->roll_deg - pose->neutral_roll_deg;
    }
    return pose->pitch_deg - pose->neutral_pitch_deg;
}

static float mapped_angle(const tiltmouse_motion_axis_config_t *config,
                          const tiltmouse_orientation_pose_t *pose)
{
    float angle_deg = relative_angle(pose, config->source);
    if (config->invert) {
        angle_deg = -angle_deg;
    }
    return angle_deg;
}

static float map_axis_angle(const tiltmouse_motion_axis_config_t *config,
                            float angle_deg)
{
    const float magnitude = fabsf(angle_deg);
    if (magnitude <= config->deadzone_deg) {
        return 0.0f;
    }

    const float span = config->max_tilt_deg - config->deadzone_deg;
    float velocity;
    if (config->soft_deadzone_deg == 0.0f &&
        config->linear_gain_counts_per_s_per_deg == 0.0f) {
        /* Preserve the reference curve's floating-point operation order. */
        const float normalized =
            clampf((magnitude - config->deadzone_deg) / span, 0.0f, 1.0f);
        const float response = powf(normalized, config->response_exponent);
        velocity = response * config->gain_counts_per_s;
    } else {
        float excess = fminf(magnitude - config->deadzone_deg, span);
        const float soft = config->soft_deadzone_deg;
        if (soft > 0.0f) {
            /* C1 soft hinge, zero slope at the deadzone and unit slope after
             * the blend. It cannot jump on either boundary. */
            excess = excess < soft ? excess * excess / (2.0f * soft)
                                   : excess - 0.5f * soft;
        }
        const float effective_span = span - 0.5f * soft;
        const float linear = config->linear_gain_counts_per_s_per_deg;
        const float curved_gain = config->gain_counts_per_s - linear * effective_span;
        velocity = linear * excess + curved_gain *
            powf(excess / effective_span, config->response_exponent);
    }
    velocity = fminf(velocity, config->max_velocity_counts_per_s);
    return copysignf(velocity, angle_deg);
}

static bool finite_pose(const tiltmouse_orientation_pose_t *pose)
{
    return isfinite(pose->roll_deg) && isfinite(pose->pitch_deg) &&
        isfinite(pose->neutral_roll_deg) && isfinite(pose->neutral_pitch_deg) &&
        isfinite(pose->roll_deg - pose->neutral_roll_deg) &&
        isfinite(pose->pitch_deg - pose->neutral_pitch_deg);
}

tiltmouse_mouse_motion_status_t tiltmouse_mouse_motion_velocity(
    const tiltmouse_mouse_motion_config_t *config,
    const tiltmouse_orientation_pose_t *pose,
    tiltmouse_mouse_velocity_t *velocity)
{
    if (config == NULL || pose == NULL || velocity == NULL) {
        return TILTMOUSE_MOUSE_MOTION_ERR_INVALID_ARGUMENT;
    }

    *velocity = (tiltmouse_mouse_velocity_t){0};
    if (!finite_pose(pose)) {
        return TILTMOUSE_MOUSE_MOTION_ERR_INVALID_ARGUMENT;
    }
    if (!tiltmouse_mouse_motion_config_valid(config)) {
        return TILTMOUSE_MOUSE_MOTION_ERR_INVALID_CONFIG;
    }
    if (!pose->neutral_valid) {
        return TILTMOUSE_MOUSE_MOTION_NOT_READY;
    }

    velocity->x_counts_per_s = map_axis_angle(&config->x, mapped_angle(&config->x, pose));
    velocity->y_counts_per_s = map_axis_angle(&config->y, mapped_angle(&config->y, pose));
    return TILTMOUSE_MOUSE_MOTION_OK;
}

static float lowpass_alpha(float cutoff_hz, float dt)
{
    return dt / (dt + 1.0f / (TILTMOUSE_TWO_PI * cutoff_hz));
}

static float filter_angle(float angle, float dt,
                          const tiltmouse_mouse_motion_config_t *config,
                          float *previous, float *filtered, float *speed)
{
    const float derivative = (angle - *previous) / dt;
    *previous = angle;
    const float derivative_alpha = lowpass_alpha(config->derivative_cutoff_hz, dt);
    *speed += derivative_alpha * (derivative - *speed);
    const float cutoff = clampf(config->min_cutoff_hz +
        config->speed_coefficient * fabsf(*speed), config->min_cutoff_hz,
        config->max_cutoff_hz);
    *filtered += lowpass_alpha(cutoff, dt) * (angle - *filtered);
    return *filtered;
}

static void residual_hysteresis(float angle, float deadzone, float hysteresis,
                                bool *engaged, float *residual)
{
    if (hysteresis == 0.0f) {
        return;
    }
    const float magnitude = fabsf(angle);
    if (magnitude > deadzone) {
        *engaged = true;
    } else if (magnitude <= deadzone - hysteresis) {
        *engaged = false;
        /* No fractional movement is carried through a deliberate neutral
         * stop. The Schmitt band avoids repeated clearing at the boundary. */
        *residual = 0.0f;
    }
}

static int8_t integrate_axis(
    float velocity,
    float dt_s,
    float *residual,
    uint8_t max_delta)
{
    float exact = velocity * dt_s + *residual;
    exact = clampf(exact, -(float)max_delta, (float)max_delta);
    const float whole = truncf(exact);
    *residual = exact - whole;
    return (int8_t)whole;
}

tiltmouse_mouse_motion_status_t tiltmouse_mouse_motion_step(
    tiltmouse_mouse_motion_state_t *state,
    const tiltmouse_mouse_motion_config_t *config,
    const tiltmouse_orientation_pose_t *pose,
    float report_dt_s,
    tiltmouse_mouse_delta_t *delta,
    tiltmouse_mouse_velocity_t *velocity)
{
    if (delta != NULL) {
        *delta = (tiltmouse_mouse_delta_t){0};
    }
    if (velocity != NULL) {
        *velocity = (tiltmouse_mouse_velocity_t){0};
    }
    if (state == NULL || config == NULL || pose == NULL || delta == NULL ||
        velocity == NULL || !isfinite(report_dt_s) || report_dt_s <= 0.0f) {
        tiltmouse_mouse_motion_reset(state);
        return TILTMOUSE_MOUSE_MOTION_ERR_INVALID_ARGUMENT;
    }

    const tiltmouse_mouse_motion_status_t status =
        tiltmouse_mouse_motion_velocity(config, pose, velocity);
    if (status != TILTMOUSE_MOUSE_MOTION_OK) {
        tiltmouse_mouse_motion_reset(state);
        return status;
    }
    if (!isfinite(state->residual_x) || !isfinite(state->residual_y)) {
        tiltmouse_mouse_motion_reset(state);
        *velocity = (tiltmouse_mouse_velocity_t){0};
        return TILTMOUSE_MOUSE_MOTION_ERR_INVALID_ARGUMENT;
    }
    if (state->filter_initialized &&
        (!isfinite(state->previous_angle_x) || !isfinite(state->previous_angle_y) ||
         !isfinite(state->filtered_angle_x) || !isfinite(state->filtered_angle_y) ||
         !isfinite(state->filtered_speed_x) || !isfinite(state->filtered_speed_y))) {
        tiltmouse_mouse_motion_reset(state);
        *velocity = (tiltmouse_mouse_velocity_t){0};
        return TILTMOUSE_MOUSE_MOTION_ERR_INVALID_ARGUMENT;
    }

    const float bounded_dt = fminf(report_dt_s, config->max_report_dt_s);
    float angle_x = mapped_angle(&config->x, pose);
    float angle_y = mapped_angle(&config->y, pose);
    if (config->min_cutoff_hz > 0.0f) {
        if (!state->filter_initialized) {
            state->previous_angle_x = state->filtered_angle_x = angle_x;
            state->previous_angle_y = state->filtered_angle_y = angle_y;
            state->filter_initialized = true;
        }
        angle_x = filter_angle(angle_x, bounded_dt, config,
            &state->previous_angle_x, &state->filtered_angle_x, &state->filtered_speed_x);
        angle_y = filter_angle(angle_y, bounded_dt, config,
            &state->previous_angle_y, &state->filtered_angle_y, &state->filtered_speed_y);
        if (!isfinite(angle_x) || !isfinite(angle_y)) {
            tiltmouse_mouse_motion_reset(state);
            *velocity = (tiltmouse_mouse_velocity_t){0};
            return TILTMOUSE_MOUSE_MOTION_ERR_INVALID_ARGUMENT;
        }
        velocity->x_counts_per_s = map_axis_angle(&config->x, angle_x);
        velocity->y_counts_per_s = map_axis_angle(&config->y, angle_y);
    }
    if (!isfinite(velocity->x_counts_per_s) || !isfinite(velocity->y_counts_per_s)) {
        tiltmouse_mouse_motion_reset(state);
        *velocity = (tiltmouse_mouse_velocity_t){0};
        return TILTMOUSE_MOUSE_MOTION_ERR_INVALID_ARGUMENT;
    }
    residual_hysteresis(angle_x, config->x.deadzone_deg,
        config->neutral_hysteresis_deg, &state->engaged_x, &state->residual_x);
    residual_hysteresis(angle_y, config->y.deadzone_deg,
        config->neutral_hysteresis_deg, &state->engaged_y, &state->residual_y);
    state->last_velocity_x = velocity->x_counts_per_s;
    state->last_velocity_y = velocity->y_counts_per_s;
    delta->x = integrate_axis(
        velocity->x_counts_per_s,
        bounded_dt,
        &state->residual_x,
        config->max_delta_per_report);
    delta->y = integrate_axis(
        velocity->y_counts_per_s,
        bounded_dt,
        &state->residual_y,
        config->max_delta_per_report);
    return TILTMOUSE_MOUSE_MOTION_OK;
}
