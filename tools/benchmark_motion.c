/* Host CPU throughput only. This does not measure ESP32 timing, USB latency,
 * human target acquisition or physical control quality. The default build
 * deliberately uses only the TM-008 public API so the identical harness can
 * compile against frozen reference 884be661 and the candidate. */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "tiltmouse/mouse_motion.h"
#include "tiltmouse/orientation.h"

#if defined(TM_BENCH_PROFILES) && TM_BENCH_PROFILES
#include "tiltmouse/motion_profiles.h"
#endif

static int benchmark(uint32_t iterations, unsigned profile)
{
    tiltmouse_orientation_config_t config = tiltmouse_orientation_default_config();
    tiltmouse_mouse_motion_config_t mapping = tiltmouse_mouse_motion_default_config();
    const char *profile_name = "reference";
#if defined(TM_BENCH_PROFILES) && TM_BENCH_PROFILES
    if (!tiltmouse_motion_profile_config((tiltmouse_motion_profile_t)profile,
            &config, &mapping)) {
        return 1;
    }
    profile_name = tiltmouse_motion_profile_name((tiltmouse_motion_profile_t)profile);
#else
    (void)profile;
#endif
    tiltmouse_orientation_state_t orientation;
    tiltmouse_mouse_motion_state_t motion = {0};
    tiltmouse_orientation_reset(&orientation, &config);
    tiltmouse_imu_sample_t sample = {
        .timestamp_us = 1000,
        .accel_g = {0.0f, 0.0f, 1.0f},
        .gyro_dps = {0.1f, 0.0f, 0.0f},
    };
    if (tiltmouse_orientation_update(&orientation, &sample) !=
            TILTMOUSE_ORIENTATION_INITIALIZED ||
        !tiltmouse_orientation_capture_neutral(&orientation)) {
        return 1;
    }
    /* A constant held-tilt workload. The first transient is included equally
     * in both builds. No random-data generation or I/O occurs in the timing. */
    sample.accel_g[1] = 0.3f;
    sample.accel_g[2] = 0.9539392f;
    int64_t checksum = 0;
    const clock_t begin = clock();
    if (begin == (clock_t)-1) {
        return 1;
    }
    for (uint32_t n = 0; n < iterations; ++n) {
        sample.timestamp_us += 4000;
        if (tiltmouse_orientation_update(&orientation, &sample) !=
            TILTMOUSE_ORIENTATION_OK) {
            return 1;
        }
        if (n % 2 == 0) {
            tiltmouse_mouse_delta_t delta;
            tiltmouse_mouse_velocity_t velocity;
            const tiltmouse_orientation_pose_t pose =
                tiltmouse_orientation_pose(&orientation);
            if (tiltmouse_mouse_motion_step(&motion, &mapping, &pose, 0.008f,
                    &delta, &velocity) != TILTMOUSE_MOUSE_MOTION_OK) {
                return 1;
            }
            checksum += delta.x;
        }
    }
    const clock_t end = clock();
    if (end == (clock_t)-1 || end <= begin) {
        fputs("CPU clock has insufficient resolution\n", stderr);
        return 1;
    }
    const double seconds = (double)(end - begin) / (double)CLOCKS_PER_SEC;
    printf("{\"profile\":\"%s\",\"workload\":\"held_tilt\","
           "\"iterations\":%u,\"report_steps\":%u,\"cpu_seconds\":%.9f,"
           "\"cpu_ns_per_sample\":%.3f,\"checksum_dx\":%lld,"
           "\"final_roll_deg\":%.6f,\"evidence\":\"host_cpu_only\"}\n",
        profile_name, iterations, (iterations + 1) / 2, seconds,
        seconds * 1000000000.0 / (double)iterations, (long long)checksum,
        (double)orientation.roll_deg);
    return 0;
}

int main(int argc, char **argv)
{
    uint32_t iterations = 3000000;
    if (argc > 2) {
        fputs("usage: benchmark_motion [iterations]\n", stderr);
        return 2;
    }
    if (argc == 2) {
        char *end = NULL;
        errno = 0;
        const unsigned long value = strtoul(argv[1], &end, 10);
        if (errno != 0 || end == argv[1] || *end != '\0' ||
            value < 100000 || value > 10000000) {
            fputs("iterations must be an integer in 100000..10000000\n", stderr);
            return 2;
        }
        iterations = (uint32_t)value;
    }
    unsigned profiles = 1;
#if defined(TM_BENCH_PROFILES) && TM_BENCH_PROFILES
    profiles = TILTMOUSE_MOTION_PROFILE_COUNT;
#endif
    for (unsigned p = 0; p < profiles; ++p) {
        if (benchmark(iterations, p) != 0) {
            return 1;
        }
    }
    return 0;
}
