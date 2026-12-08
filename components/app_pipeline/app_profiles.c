#include "tiltmouse/app_profiles.h"

#include <stddef.h>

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
