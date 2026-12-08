/* Offline instrument: production pure C pipeline, simulated immediate sink.
 * Input is documented in docs/PRECISION-009-REPLAY.md. No device access. */
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tiltmouse/app_pipeline.h"
#include "tiltmouse/board_imu_frame.h"
#include "tiltmouse/gyro_bias.h"
#if defined(TM_REPLAY_PROFILES)
#include "tiltmouse/app_profiles.h"
#include "tiltmouse/gyro_bias_robust.h"
#include "tiltmouse/motion_profiles.h"
#endif

#define MAX_COLUMNS 64u
#define MAX_LINE 4096u

typedef struct {
    char *name[MAX_COLUMNS];
    size_t count;
} csv_header_t;

typedef struct {
    tm_app_pipeline_t app;
    tm_gyro_bias_t bias;
#if defined(TM_REPLAY_PROFILES)
    tm_gyro_bias_robust_t robust_bias;
#endif
    tm_mouse_transport_t transport;
    bool sink_ready;
    int row_dx;
    int row_dy;
    unsigned row_submissions;
    unsigned delivered_buttons;
    int64_t cursor_x;
    int64_t cursor_y;
} replay_t;

static bool ready(void *context)
{
    return ((replay_t *)context)->sink_ready;
}

static bool submit(void *context, const tm_mouse_report_t *report)
{
    replay_t *state = context;
    if (!state->sink_ready || !tm_mouse_report_is_valid(report)) {
        return false;
    }
    state->row_dx += report->dx;
    state->row_dy += report->dy;
    state->cursor_x += report->dx;
    state->cursor_y += report->dy;
    state->delivered_buttons = report->buttons;
    ++state->row_submissions;
    return true;
}

static void complete(replay_t *state)
{
    const uint64_t ticket = tm_mouse_transport_pending_ticket(&state->transport);
    if (ticket != 0u) {
        (void)tm_mouse_transport_complete(&state->transport, ticket, true);
    }
}

static tm_mouse_publish_result_t publish(void *context,
    const tm_mouse_report_t *report, uint64_t now_us, uint64_t deadline_us)
{
    replay_t *state = context;
    const tm_mouse_publish_result_t result = tm_mouse_transport_publish(
        &state->transport, TM_MOUSE_TRANSPORT_USB, report, now_us, deadline_us);
    complete(state);
    return result;
}

static tm_mouse_publish_result_t service(void *context)
{
    replay_t *state = context;
    const tm_mouse_publish_result_t result = tm_mouse_transport_service(
        &state->transport, TM_MOUSE_TRANSPORT_USB);
    complete(state);
    return result;
}

static bool begin_quiesce(void *context)
{
    return tm_mouse_transport_begin_quiesce(&((replay_t *)context)->transport);
}

static bool is_quiesced(void *context)
{
    return tm_mouse_transport_is_quiesced(&((replay_t *)context)->transport);
}

static size_t split(char *line, char **cells)
{
    size_t count = 0;
    line[strcspn(line, "\r\n")] = '\0';
    char *start = line;
    for (char *p = line;; ++p) {
        if (*p == ',' || *p == '\0') {
            if (count >= MAX_COLUMNS) {
                return 0;
            }
            const bool end = *p == '\0';
            *p = '\0';
            cells[count++] = start;
            if (end) {
                return count;
            }
            start = p + 1;
        }
    }
}

static int column(const csv_header_t *header, const char *name)
{
    for (size_t i = 0; i < header->count; ++i) {
        if (strcmp(header->name[i], name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static bool parse_unsigned(const char *text, uint64_t limit, uint64_t *out)
{
    if (text == NULL || *text == '\0' || *text == '-' || *text == '+') {
        return false;
    }
    errno = 0;
    char *end = NULL;
    const unsigned long long value = strtoull(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value > limit) {
        return false;
    }
    *out = (uint64_t)value;
    return true;
}

static bool parse_float(const char *text, float *out)
{
    errno = 0;
    char *end = NULL;
    *out = strtof(text, &end);
    /* Explicit nan/inf are valid fault stimuli. Numeric overflow is not. */
    return errno == 0 && end != text && *end == '\0';
}

static bool parse_flag(const char *text, int *out)
{
    if (strcmp(text, "-1") == 0) {
        *out = -1;
        return true;
    }
    uint64_t value;
    if (!parse_unsigned(text, 1, &value)) {
        return false;
    }
    *out = (int)value;
    return true;
}

#if defined(TM_REPLAY_PROFILES)
/* Decimal settings use menuconfig's exact thousandth units. Parse digits
 * directly so 1.25 and 1.2500 produce the same integer, while 1.2501, NaN,
 * infinity or a value outside the configured range cannot be rounded in. */
static bool parse_milli_setting(const char *text, uint32_t maximum, uint32_t *out)
{
    if (text == NULL || *text == '\0') {
        return false;
    }
    const char *cursor = text;
    uint32_t whole = 0U, fraction = 0U, place = 100U;
    bool digit = false;
    while (*cursor >= '0' && *cursor <= '9') {
        digit = true;
        whole = whole * 10U + (uint32_t)(*cursor++ - '0');
        if (whole > maximum / 1000U) {
            return false;
        }
    }
    if (*cursor == '.') {
        ++cursor;
        while (*cursor >= '0' && *cursor <= '9') {
            digit = true;
            const uint32_t value = (uint32_t)(*cursor++ - '0');
            if (place == 0U && value != 0U) {
                return false;
            }
            fraction += value * place;
            place /= 10U;
        }
    }
    const uint32_t units = whole * 1000U + fraction;
    if (!digit || *cursor != '\0' || units > maximum) {
        return false;
    }
    *out = units;
    return true;
}
#endif

static void usage(const char *program)
{
    fprintf(stderr, "usage: %s --input TRACE.csv --output RESULT.csv "
            "[--profile reference] [--touch reference] "
            "[--speed-percent 25..200] [--deadzone-deg 0..10] "
            "[--exponent 1..4]\n", program);
}

int main(int argc, char **argv)
{
    const char *input_path = NULL;
    const char *output_path = NULL;
    const char *profile = "reference";
    const char *touch = "reference";
#if defined(TM_REPLAY_PROFILES)
    tm_app_tuning_t tuning = {0};
#endif
    for (int i = 1; i < argc; i += 2) {
        if (i + 1 >= argc) {
            usage(argv[0]);
            return 2;
        }
        if (strcmp(argv[i], "--input") == 0) {
            input_path = argv[i + 1];
        } else if (strcmp(argv[i], "--output") == 0) {
            output_path = argv[i + 1];
        } else if (strcmp(argv[i], "--profile") == 0) {
            profile = argv[i + 1];
        } else if (strcmp(argv[i], "--touch") == 0) {
            touch = argv[i + 1];
#if defined(TM_REPLAY_PROFILES)
        } else if (strcmp(argv[i], "--speed-percent") == 0) {
            uint64_t value;
            if (tuning.set_speed || !parse_unsigned(argv[i + 1], 200U, &value)) {
                usage(argv[0]);
                return 2;
            }
            tuning.set_speed = true;
            tuning.speed_percent = (uint32_t)value;
        } else if (strcmp(argv[i], "--deadzone-deg") == 0) {
            if (tuning.set_deadzone ||
                !parse_milli_setting(argv[i + 1], 10000U, &tuning.deadzone_mdeg)) {
                usage(argv[0]);
                return 2;
            }
            tuning.set_deadzone = true;
        } else if (strcmp(argv[i], "--exponent") == 0) {
            if (tuning.set_exponent ||
                !parse_milli_setting(argv[i + 1], 4000U, &tuning.exponent_milli)) {
                usage(argv[0]);
                return 2;
            }
            tuning.set_exponent = true;
#endif
        } else {
            usage(argv[0]);
            return 2;
        }
    }
    if (input_path == NULL || output_path == NULL ||
        (strcmp(input_path, output_path) == 0 && strcmp(input_path, "-") != 0)) {
        usage(argv[0]);
        return 2;
    }
    tm_app_config_t config = tm_app_default_config();
    /* The same harness also compiles against the frozen pre-mission source. */
#if defined(TM_REPLAY_PROFILES)
    tiltmouse_motion_profile_t selected_profile;
    if (!tiltmouse_motion_profile_parse(profile, &selected_profile) ||
        (strcmp(touch, "reference") != 0 && strcmp(touch, "adaptive") != 0) ||
        !tm_app_profile_config(selected_profile,
            strcmp(touch, "adaptive") == 0, &config)) {
        fprintf(stderr, "unknown or invalid profile\n");
        return 2;
    }
    if (!tm_app_apply_tuning(&config, &tuning)) {
        fprintf(stderr, "invalid tuning; use speed 25..200%%, deadzone 0..10 degrees, exponent 1..4\n");
        return 2;
    }
    if (tuning.set_speed) {
        fprintf(stderr, "override speed_percent=%" PRIu32 "\n", tuning.speed_percent);
    }
    if (tuning.set_deadzone) {
        fprintf(stderr, "override deadzone_mdeg=%" PRIu32 "\n", tuning.deadzone_mdeg);
    }
    if (tuning.set_exponent) {
        fprintf(stderr, "override exponent_milli=%" PRIu32 "\n", tuning.exponent_milli);
    }
#else
    if (strcmp(profile, "reference") != 0 || strcmp(touch, "reference") != 0) {
        fprintf(stderr, "this build supports reference profiles only\n");
        return 2;
    }
#endif
    replay_t state = {.sink_ready = true};
    const tm_mouse_transport_sink_t sink = {ready, submit, &state};
    const tm_app_output_t output = {
        .context = &state, .owner = TM_MOUSE_TRANSPORT_USB,
        .publish = publish, .service = service,
        .begin_quiesce = begin_quiesce, .is_quiesced = is_quiesced,
    };
    if (!tm_mouse_transport_activate(&state.transport, TM_MOUSE_TRANSPORT_USB, sink) ||
        !tm_app_init(&state.app, &config, TM_MOUSE_TRANSPORT_USB, output)) {
        fprintf(stderr, "pipeline initialization failed\n");
        return 2;
    }

    FILE *input = strcmp(input_path, "-") == 0 ? stdin : fopen(input_path, "r");
    if (input == NULL) {
        perror(input_path);
        return 2;
    }
    char header_line[MAX_LINE];
    csv_header_t header = {0};
    if (fgets(header_line, sizeof(header_line), input) == NULL ||
        strchr(header_line, '\n') == NULL ||
        (header.count = split(header_line, header.name)) == 0u) {
        fprintf(stderr, "invalid or oversized CSV header\n");
        fclose(input);
        return 2;
    }
    for (size_t i = 0; i < header.count; ++i) {
        if (column(&header, header.name[i]) != (int)i) {
            fprintf(stderr, "duplicate CSV column: %s\n", header.name[i]);
            fclose(input);
            return 2;
        }
    }
    const char *required[] = {
        "timestamp_us", "ax_g", "ay_g", "az_g", "gx_dps", "gy_dps", "gz_dps",
        "raw1", "raw2", "raw3", "raw4", "raw5", "raw6", "raw7",
        "boot", "imu_valid", "touch_valid",
    };
    int positions[sizeof(required) / sizeof(required[0])];
    for (size_t i = 0; i < sizeof(required) / sizeof(required[0]); ++i) {
        positions[i] = column(&header, required[i]);
        if (positions[i] < 0) {
            fprintf(stderr, "missing CSV column: %s\n", required[i]);
            fclose(input);
            return 2;
        }
    }
    const int sink_col = column(&header, "sink_ready");
    const int imu_clock_col = column(&header, "imu_timestamp_us");
    const int touch_clock_col = column(&header, "touch_timestamp_us");
    const int report_col = column(&header, "report_due");
    const int boot_clock_col = column(&header, "boot_timestamp_us");
    FILE *result = strcmp(output_path, "-") == 0 ? stdout : fopen(output_path, "w");
    if (result == NULL) {
        perror(output_path);
        fclose(input);
        return 2;
    }
    fputs("timestamp_us,roll_deg,pitch_deg,neutral_roll_deg,neutral_pitch_deg,"
          "neutral_valid,bias_ready,bias_x_dps,bias_y_dps,bias_z_dps,bias_rejected,"
          "quiet_samples,touch_valid,buttons,generated,dx,dy,accepted_reports,"
          "accepted_dx,accepted_dy,accepted_buttons,cursor_x,cursor_y,"
          "motion_result,publish_reason,evidence1,evidence2,evidence3,"
          "evidence4,evidence5,evidence6,evidence7,imu_errors,touch_errors", result);
#if defined(TM_REPLAY_PROFILES)
    fputs(",velocity_x,velocity_y,accel_confidence,innovation_deg,neutral_confidence,"
          "touch_common_mode,group_1_3_confidence,group_5_7_confidence,"
          "touch_input_valid,touch_armed,touch_invalid_frames,bias_skipped", result);
#endif
    fputc('\n', result);
    if (result == stdout) {
        fflush(result);
    }
    char line[MAX_LINE];
    char *cells[MAX_COLUMNS];
    uint64_t last_report_slot = 0;
    size_t line_number = 1;
    bool valid = true;
    while (fgets(line, sizeof(line), input) != NULL) {
        ++line_number;
        if (strchr(line, '\n') == NULL && !feof(input)) {
            valid = false;
            break;
        }
        if (split(line, cells) != header.count) {
            valid = false;
            break;
        }
        uint64_t now_us;
        float accel[3], gyro[3];
        uint32_t raw[7];
        int boot, imu_valid, touch_valid;
        valid = parse_unsigned(cells[positions[0]], UINT64_MAX, &now_us);
        for (unsigned i = 0; valid && i < 3u; ++i) {
            valid = parse_float(cells[positions[1u + i]], &accel[i]) &&
                    parse_float(cells[positions[4u + i]], &gyro[i]);
        }
        for (unsigned i = 0; valid && i < 7u; ++i) {
            uint64_t value;
            valid = parse_unsigned(cells[positions[7u + i]], UINT32_MAX, &value);
            if (valid) {
                raw[i] = (uint32_t)value;
            }
        }
        valid = valid && parse_flag(cells[positions[14]], &boot) && boot >= 0 &&
            parse_flag(cells[positions[15]], &imu_valid) &&
            parse_flag(cells[positions[16]], &touch_valid);
        if (!valid) {
            break;
        }
        uint64_t imu_us = now_us, touch_us = now_us, boot_us = now_us;
        int sink_flag = 1, report_flag = -1;
        valid = (imu_clock_col < 0 || parse_unsigned(cells[imu_clock_col], UINT64_MAX, &imu_us)) &&
            (touch_clock_col < 0 || parse_unsigned(cells[touch_clock_col], UINT64_MAX, &touch_us)) &&
            (boot_clock_col < 0 || parse_unsigned(cells[boot_clock_col], UINT64_MAX, &boot_us)) &&
            (sink_col < 0 || (parse_flag(cells[sink_col], &sink_flag) && sink_flag >= 0)) &&
            (report_col < 0 || (parse_flag(cells[report_col], &report_flag) && report_flag >= 0));
        if (!valid) {
            break;
        }
        state.sink_ready = sink_flag != 0;
        state.row_dx = state.row_dy = 0;
        state.row_submissions = 0;
        tm_app_boot_sample(&state.app, boot != 0, boot_us);
        if (imu_valid < 0) {
            tm_gyro_bias_reset(&state.bias);
#if defined(TM_REPLAY_PROFILES)
            tm_gyro_bias_robust_reset(&state.robust_bias);
#endif
            tm_app_imu_error(&state.app);
        } else if (imu_valid > 0) {
            float corrected[3];
            tm_gyro_bias_result_t bias_result;
#if defined(TM_REPLAY_PROFILES)
            if (config.robust_gyro_bias) {
                bias_result = tm_gyro_bias_robust_update(
                    &state.robust_bias, accel, gyro, imu_us, corrected);
            } else
#endif
            {
                bias_result = tm_gyro_bias_update(
                    &state.bias, accel, gyro, imu_us, corrected);
            }
            if (bias_result == TM_GYRO_BIAS_READY) {
                tiltmouse_imu_sample_t sample = {.timestamp_us = imu_us};
                tiltmouse_board_imu_to_mouse_frame(accel, sample.accel_g);
                tiltmouse_board_imu_to_mouse_frame(corrected, sample.gyro_dps);
                (void)tm_app_on_imu(&state.app, &sample);
            } else if (bias_result == TM_GYRO_BIAS_INVALID_SAMPLE) {
                tm_app_imu_error(&state.app);
            }
        }
        if (touch_valid < 0) {
            tm_app_touch_error(&state.app);
        } else if (touch_valid > 0 && !tm_app_on_touch(&state.app, raw, touch_us)) {
            tm_app_touch_error(&state.app);
        }
#if defined(TM_REPLAY_PROFILES)
        tm_app_service_at(&state.app, now_us);
#else
        tm_app_service(&state.app);
#endif
        tm_mouse_publish_result_t published = {0};
        bool generated = false;
        const bool due = report_col >= 0 ? report_flag != 0 :
            (last_report_slot == 0 || now_us < last_report_slot ||
             now_us - last_report_slot >= UINT64_C(8000));
        if (due) {
            last_report_slot = now_us;
            generated = tm_app_dispatch(&state.app, now_us, &published);
        }
        const tiltmouse_orientation_pose_t pose = tiltmouse_orientation_pose(&state.app.orientation);
        const tm_gyro_bias_t *observed_bias = &state.bias;
#if defined(TM_REPLAY_PROFILES)
        if (config.robust_gyro_bias) {
            observed_bias = &state.robust_bias.baseline;
        }
#endif
        fprintf(result,
            "%" PRIu64 ",%.9g,%.9g,%.9g,%.9g,%d,%d,%.9g,%.9g,%.9g,%" PRIu32
            ",%" PRIu32 ",%d,%u,%d,%d,%d,%u,%d,%d,%u,%" PRId64 ",%" PRId64 ",%d,%d",
            now_us, (double)pose.roll_deg, (double)pose.pitch_deg,
            (double)pose.neutral_roll_deg, (double)pose.neutral_pitch_deg,
            pose.neutral_valid, observed_bias->ready,
            (double)observed_bias->bias_dps[0], (double)observed_bias->bias_dps[1],
            (double)observed_bias->bias_dps[2], observed_bias->rejected_windows,
            state.app.quiet_samples, state.app.touch_valid,
            (unsigned)state.app.last_buttons, generated,
            generated ? state.app.last_dx : 0, generated ? state.app.last_dy : 0,
            state.row_submissions, state.row_dx, state.row_dy,
            state.delivered_buttons, state.cursor_x, state.cursor_y,
            (int)published.motion, (int)published.reason);
        for (unsigned i = 0; i < 7u; ++i) {
            fprintf(result, ",%.9g", (double)state.app.buttons.normalized[i]);
        }
        fprintf(result, ",%" PRIu32 ",%" PRIu32, state.app.imu_errors, state.app.touch_errors);
#if defined(TM_REPLAY_PROFILES)
        fprintf(result, ",%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%d,%d,%" PRIu32 ",%" PRIu32,
            (double)state.app.motion.last_velocity_x,
            (double)state.app.motion.last_velocity_y,
            (double)state.app.orientation.accel_confidence,
            (double)state.app.orientation.accel_innovation_deg,
            (double)state.app.neutral_confidence.confidence,
            (double)state.app.buttons.common_mode_ratio,
            (double)state.app.buttons.group_confidence[0],
            (double)state.app.buttons.group_confidence[1],
            state.app.buttons.input_valid, state.app.buttons.armed,
            state.app.touch.invalid_frames, state.robust_bias.skipped_total);
#endif
        fputc('\n', result);
        if (result == stdout) {
            fflush(result);
        }
    }
    const bool io_ok = !ferror(input) && !ferror(result);
    const int input_closed = fclose(input);
    const int output_closed = fclose(result);
    if (input_closed != 0 || output_closed != 0 || !io_ok) {
        fprintf(stderr, "CSV I/O failure\n");
        return 2;
    }
    if (!valid) {
        fprintf(stderr, "invalid CSV input at line %zu\n", line_number);
        return 2;
    }
    fprintf(stderr, "replayed %zu frames; profile=%s touch=%s cursor=(%" PRId64 ",%" PRId64 ")\n",
            line_number - 1u, profile, touch, state.cursor_x, state.cursor_y);
    return 0;
}
