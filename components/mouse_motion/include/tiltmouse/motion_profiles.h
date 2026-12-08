#pragma once

#include <stdbool.h>

#include "tiltmouse/mouse_motion.h"
#include "tiltmouse/orientation.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    TILTMOUSE_MOTION_PROFILE_REFERENCE = 0,
    TILTMOUSE_MOTION_PROFILE_PRECISION,
    TILTMOUSE_MOTION_PROFILE_RAPID,
    TILTMOUSE_MOTION_PROFILE_STEADY,
    TILTMOUSE_MOTION_PROFILE_ADAPTIVE,
    TILTMOUSE_MOTION_PROFILE_COUNT,
} tiltmouse_motion_profile_t;

/* Experimental presets, not physical acceptance. Reference is exactly the
 * TM-008 curve, estimator and signs. Caller may adjust returned configuration
 * through bounded settings before initializing the pipeline. */
bool tiltmouse_motion_profile_config(
    tiltmouse_motion_profile_t profile,
    tiltmouse_orientation_config_t *orientation,
    tiltmouse_mouse_motion_config_t *motion);

const char *tiltmouse_motion_profile_name(tiltmouse_motion_profile_t profile);
bool tiltmouse_motion_profile_parse(
    const char *name, tiltmouse_motion_profile_t *profile);

#ifdef __cplusplus
}
#endif
