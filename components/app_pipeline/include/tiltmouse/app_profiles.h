#pragma once

#include "tiltmouse/app_pipeline.h"
#include "tiltmouse/motion_profiles.h"

/* Touch is selected independently. A motion profile never silently replaces
 * the physically motivated reference touch thresholds or button placement. */
bool tm_app_profile_config(tiltmouse_motion_profile_t profile,
                           bool adaptive_touch, tm_app_config_t *config);

/* Match menuconfig's integer units exactly. Unselected fields preserve their
 * preset values. Apply once to a freshly selected configuration; speed is a
 * multiplier of that configuration, not a persistent absolute setting. */
typedef struct {
    bool set_speed;
    bool set_deadzone;
    bool set_exponent;
    uint32_t speed_percent;
    uint32_t deadzone_mdeg;
    uint32_t exponent_milli;
} tm_app_tuning_t;

/* Inclusive ranges: speed 25..200%, deadzone 0..10000 mdeg, exponent
 * 1000..4000 thousandths. Failure leaves the supplied configuration intact. */
bool tm_app_apply_tuning(tm_app_config_t *config, const tm_app_tuning_t *tuning);
