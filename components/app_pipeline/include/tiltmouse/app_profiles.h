#pragma once

#include "tiltmouse/app_pipeline.h"
#include "tiltmouse/motion_profiles.h"

/* Touch is selected independently. A motion profile never silently replaces
 * the physically motivated reference touch thresholds or button placement. */
bool tm_app_profile_config(tiltmouse_motion_profile_t profile,
                           bool adaptive_touch, tm_app_config_t *config);
