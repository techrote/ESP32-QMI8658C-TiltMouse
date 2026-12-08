#include <float.h>
#include <string.h>

#include "tiltmouse/raw_capture.h"

_Static_assert(sizeof(float) == 4 && FLT_RADIX == 2 &&
               FLT_MANT_DIG == 24 && FLT_MAX_EXP == 128,
               "TMR1 requires IEEE-754 binary32 float");

static void add_count(uint32_t *counter)
{
    if (*counter != UINT32_MAX) {
        ++*counter;
    }
}

static void put_u16(uint8_t *out, uint16_t value)
{
    out[0] = (uint8_t)value;
    out[1] = (uint8_t)(value >> 8);
}

static void put_u32(uint8_t *out, uint32_t value)
{
    for (unsigned i = 0U; i < 4U; ++i) {
        out[i] = (uint8_t)(value >> (i * 8U));
    }
}

static void put_u64(uint8_t *out, uint64_t value)
{
    for (unsigned i = 0U; i < 8U; ++i) {
        out[i] = (uint8_t)(value >> (i * 8U));
    }
}

static void put_float(uint8_t *out, float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    put_u32(out, bits);
}

void tm_raw_capture_reset(tm_raw_capture_t *state)
{
    if (state != NULL) {
        memset(state, 0, sizeof(*state));
    }
}

uint32_t tm_raw_capture_crc32(const uint8_t *bytes, size_t length)
{
    uint32_t crc = UINT32_MAX;
    if (bytes == NULL && length != 0U) {
        return 0U;
    }
    for (size_t i = 0U; i < length; ++i) {
        crc ^= bytes[i];
        for (unsigned bit = 0U; bit < 8U; ++bit) {
            const uint32_t mask = (uint32_t)(0U - (crc & 1U));
            crc = (crc >> 1) ^ (UINT32_C(0xedb88320) & mask);
        }
    }
    return crc ^ UINT32_MAX;
}

static bool valid_sample(const tm_raw_capture_sample_t *sample)
{
    return sample != NULL && sample->now_us != 0U &&
           sample->imu_event >= -1 && sample->imu_event <= 1 &&
           sample->touch_event >= -1 && sample->touch_event <= 1 &&
           sample->buttons <= 3U && sample->publish_motion <= 2U &&
           sample->publish_reason <= 7U;
}

bool tm_raw_capture_encode(
    const tm_raw_capture_sample_t *sample, uint32_t sequence,
    uint32_t dropped_frames, uint8_t output[TM_RAW_CAPTURE_FRAME_SIZE])
{
    if (output == NULL || !valid_sample(sample)) {
        return false;
    }
    memset(output, 0, TM_RAW_CAPTURE_FRAME_SIZE);
    memcpy(output, "TMR1", 4U);
    put_u16(output + 4U, TM_RAW_CAPTURE_FRAME_SIZE);
    put_u16(output + 6U, sample->boot ? 1U : 0U);
    put_u32(output + 8U, sequence);
    output[12] = sample->profile;
    output[13] = sample->touch_profile;
    output[14] = (uint8_t)sample->imu_event;
    output[15] = (uint8_t)sample->touch_event;
    put_u64(output + 16U, sample->now_us);
    put_u64(output + 24U, sample->imu_timestamp_us);
    put_u64(output + 32U, sample->touch_timestamp_us);
    for (unsigned i = 0U; i < 3U; ++i) {
        put_float(output + 40U + 4U * i, sample->accel_g[i]);
        put_float(output + 52U + 4U * i, sample->gyro_dps[i]);
    }
    for (unsigned i = 0U; i < 7U; ++i) {
        put_u32(output + 64U + 4U * i, sample->raw[i]);
    }
    output[92] = (uint8_t)sample->dx;
    output[93] = (uint8_t)sample->dy;
    output[94] = sample->buttons;
    output[95] = sample->report_due ? 1U : 0U;
    put_float(output + 96U, sample->group_confidence[0]);
    put_float(output + 100U, sample->group_confidence[1]);
    output[104] = sample->neutral_valid ? 1U : 0U;
    output[105] = sample->report_generated ? 1U : 0U;
    output[106] = sample->publish_motion;
    output[107] = sample->publish_reason;
    put_u32(output + 108U, dropped_frames);
    put_u64(output + 112U, sample->boot_timestamp_us);
    put_u32(output + 120U, tm_raw_capture_crc32(output, 120U));
    return true;
}

static void abandon_pending(tm_raw_capture_t *state)
{
    if (state->pending) {
        add_count(&state->dropped_frames);
        add_count(&state->abandoned_frames);
    }
    state->pending = false;
    state->offset = 0U;
}

tm_raw_capture_result_t tm_raw_capture_tick(
    tm_raw_capture_t *state, const tm_raw_capture_sample_t *sample,
    tm_raw_capture_writer_t writer, void *context)
{
    if (state == NULL || sample == NULL) {
        return TM_RAW_CAPTURE_ERROR;
    }
    const uint32_t sequence = state->next_sequence++;
    if (!valid_sample(sample)) {
        add_count(&state->invalid_samples);
        add_count(&state->dropped_frames);
        abandon_pending(state);
        return TM_RAW_CAPTURE_ERROR;
    }
    if (state->last_now_us != 0U && sample->now_us <= state->last_now_us) {
        add_count(&state->clock_errors);
        add_count(&state->dropped_frames);
        abandon_pending(state);
        state->last_now_us = sample->now_us;
        return TM_RAW_CAPTURE_ERROR;
    }
    state->last_now_us = sample->now_us;
    if (writer == NULL) {
        add_count(&state->writer_errors);
        add_count(&state->dropped_frames);
        abandon_pending(state);
        return TM_RAW_CAPTURE_ERROR;
    }
    if (state->pending) {
        add_count(&state->dropped_frames);
        if (sample->now_us - state->pending_since_us >= TM_RAW_CAPTURE_MAX_PENDING_US) {
            abandon_pending(state);
            return TM_RAW_CAPTURE_DROPPED;
        }
    } else {
        if (!tm_raw_capture_encode(sample, sequence, state->dropped_frames, state->bytes)) {
            add_count(&state->invalid_samples);
            add_count(&state->dropped_frames);
            return TM_RAW_CAPTURE_ERROR;
        }
        state->pending = true;
        state->pending_since_us = sample->now_us;
        state->offset = 0U;
    }
    const size_t remaining = TM_RAW_CAPTURE_FRAME_SIZE - state->offset;
    const size_t accepted = writer(context, state->bytes + state->offset, remaining);
    if (accepted > remaining) {
        add_count(&state->writer_errors);
        abandon_pending(state);
        return TM_RAW_CAPTURE_ERROR;
    }
    state->offset += accepted;
    if (state->offset == TM_RAW_CAPTURE_FRAME_SIZE) {
        state->pending = false;
        state->offset = 0U;
        add_count(&state->queued_frames);
        return TM_RAW_CAPTURE_QUEUED;
    }
    return TM_RAW_CAPTURE_PENDING;
}
