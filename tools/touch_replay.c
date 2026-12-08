/* Offline raw-pin replay through the production touch implementation.
 * No target, USB, serial, or network access is performed by this tool. */
#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tiltmouse/touch_buttons.h"

static const char header[] =
    "timestamp_us,raw1,raw2,raw3,raw4,raw5,raw6,raw7,touch_valid,expected_groups";

static bool parse_row(const char *line, uint64_t values[10])
{
    const char *next = line;
    for (unsigned field = 0U; field < 10U; ++field) {
        if (*next < '0' || *next > '9') {
            return false;
        }
        char *end;
        errno = 0;
        const unsigned long long value = strtoull(next, &end, 10);
        if (errno != 0 || end == next || value > UINT64_MAX) {
            return false;
        }
        values[field] = (uint64_t)value;
        if (field < 9U) {
            if (*end != ',') {
                return false;
            }
            next = end + 1;
        } else if (*end != '\0') {
            return false;
        }
    }
    if (values[0] == 0U || values[8] > 1U || values[9] > 3U) {
        return false;
    }
    for (unsigned field = 1U; field <= 7U; ++field) {
        if (values[field] > UINT32_MAX) {
            return false;
        }
    }
    return true;
}

static void emit_header(void)
{
    printf("profile,timestamp_us,expected_groups,groups,calibrated,armed,input_valid,");
    printf("common_mode_ratio,common_mode_limited,confidence_low,confidence_high");
    const char *arrays[] = {"raw_evidence", "evidence", "baseline", "noise"};
    for (unsigned array = 0U; array < 4U; ++array) {
        for (unsigned channel = 1U; channel <= 7U; ++channel) {
            printf(",%s%u", arrays[array], channel);
        }
    }
    putchar('\n');
}

static void emit_row(const char *name, uint64_t timestamp, unsigned expected,
                     const tiltmouse_touch_buttons_output_t *output)
{
    const unsigned groups = (output->left_pressed ? 1U : 0U) |
                            (output->right_pressed ? 2U : 0U);
    printf("%s,%" PRIu64 ",%u,%u,%u,%u,%u,%.9g,%u,%.9g,%.9g",
           name, timestamp, expected, groups, (unsigned)output->calibrated,
           (unsigned)output->armed, (unsigned)output->input_valid, output->common_mode_ratio,
           (unsigned)output->common_mode_limited, output->group_confidence[0],
           output->group_confidence[1]);
    const float *arrays[] = {output->raw_normalized, output->normalized,
                            output->baseline, output->noise};
    for (unsigned array = 0U; array < 4U; ++array) {
        for (unsigned channel = 0U; channel < 7U; ++channel) {
            printf(",%.9g", arrays[array][channel]);
        }
    }
    putchar('\n');
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: touch_replay raw-pins.csv > comparison.csv\n");
        return 2;
    }
    FILE *input = fopen(argv[1], "r");
    if (input == NULL) {
        perror(argv[1]);
        return 2;
    }
    tiltmouse_touch_buttons_t states[2];
    const tiltmouse_touch_buttons_config_t configs[2] = {
        tiltmouse_touch_buttons_default_config(),
        tiltmouse_touch_buttons_adaptive_config(),
    };
    const char *names[2] = {"reference", "adaptive"};
    for (unsigned profile = 0U; profile < 2U; ++profile) {
        if (!tiltmouse_touch_buttons_init(&states[profile], &configs[profile])) {
            (void)fclose(input);
            return 2;
        }
    }
    char line[512];
    uint64_t previous_us = 0U;
    unsigned line_number = 0U;
    bool saw_header = false;
    emit_header();
    while (fgets(line, sizeof(line), input) != NULL) {
        ++line_number;
        size_t length = strlen(line);
        if (length == sizeof(line) - 1U && line[length - 1U] != '\n') {
            fprintf(stderr, "line %u: line exceeds bounded parser capacity\n", line_number);
            (void)fclose(input);
            return 2;
        }
        if (length != 0U && line[length - 1U] == '\n') {
            line[--length] = '\0';
        }
        if (length != 0U && line[length - 1U] == '\r') {
            line[--length] = '\0';
        }
        if (line[0] == '#' || line[0] == '\0') {
            continue;
        }
        if (!saw_header) {
            if (strcmp(line, header) != 0) {
                fprintf(stderr, "line %u: expected raw touch schema header\n", line_number);
                (void)fclose(input);
                return 2;
            }
            saw_header = true;
            continue;
        }
        uint64_t values[10];
        if (!parse_row(line, values) || values[0] <= previous_us) {
            fprintf(stderr, "line %u: invalid values or non-monotonic timestamp\n", line_number);
            (void)fclose(input);
            return 2;
        }
        uint32_t raw[7];
        for (unsigned channel = 0U; channel < 7U; ++channel) {
            raw[channel] = (uint32_t)values[channel + 1U];
        }
        for (unsigned profile = 0U; profile < 2U; ++profile) {
            tiltmouse_touch_buttons_output_t output = {0};
            if (values[8] == 0U ||
                (previous_us != 0U && values[0] - previous_us > UINT64_C(100000))) {
                tiltmouse_touch_buttons_invalidate(&states[profile]);
            }
            if (values[8] != 0U) {
                tiltmouse_touch_buttons_update(&states[profile], raw, &output);
            }
            emit_row(names[profile], values[0], (unsigned)values[9], &output);
        }
        previous_us = values[0];
    }
    const bool failed = ferror(input) || !saw_header || previous_us == 0U;
    if (fclose(input) != 0 || failed || fflush(stdout) != 0 || ferror(stdout)) {
        fprintf(stderr, "replay input/output failed or has no samples\n");
        return 2;
    }
    return 0;
}
