#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "tiltmouse/raw_capture.h"

typedef struct {
    uint8_t bytes[1024];
    size_t length;
    size_t limit;
    unsigned calls;
    bool bad_count;
} fake_writer_t;

static size_t fake_write(void *context, const uint8_t *bytes, size_t length)
{
    fake_writer_t *fake = context;
    ++fake->calls;
    if (fake->bad_count) {
        return length + 1U;
    }
    const size_t accepted = length < fake->limit ? length : fake->limit;
    assert(fake->length + accepted <= sizeof(fake->bytes));
    memcpy(fake->bytes + fake->length, bytes, accepted);
    fake->length += accepted;
    return accepted;
}

static uint32_t get_u32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static tm_raw_capture_sample_t sample(void)
{
    return (tm_raw_capture_sample_t){
        .now_us = UINT64_C(0x0102030405060708),
        .imu_timestamp_us = UINT64_C(0x1112131415161718),
        .touch_timestamp_us = UINT64_C(0x2122232425262728),
        .boot_timestamp_us = UINT64_C(0x3132333435363738),
        .accel_g = {0.25f, -0.5f, -1.0f},
        .gyro_dps = {1.0f, 2.0f, -3.0f},
        .raw = {100U, 101U, 102U, 103U, 104U, 105U, 106U},
        .group_confidence = {0.25f, 0.75f},
        .dx = -127, .dy = 127,
        .imu_event = 1, .touch_event = -1,
        .buttons = 3U, .profile = 2U, .touch_profile = 1U,
        .publish_motion = 2U, .publish_reason = 4U,
        .boot = true, .report_due = true, .report_generated = true, .neutral_valid = true,
    };
}

static void test_golden_bytes(void)
{
    /* Independently constructed with Python struct.pack('<...') and
     * zlib.crc32. It fixes endian, signed events/axes, float and CRC bytes. */
    static const uint8_t golden[TM_RAW_CAPTURE_FRAME_SIZE] = {
        0x54, 0x4d, 0x52, 0x31, 0x7c, 0x00, 0x01, 0x00, 0x78, 0x56, 0x34, 0x12,
        0x02, 0x01, 0x01, 0xff, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01,
        0x18, 0x17, 0x16, 0x15, 0x14, 0x13, 0x12, 0x11, 0x28, 0x27, 0x26, 0x25,
        0x24, 0x23, 0x22, 0x21, 0x00, 0x00, 0x80, 0x3e, 0x00, 0x00, 0x00, 0xbf,
        0x00, 0x00, 0x80, 0xbf, 0x00, 0x00, 0x80, 0x3f, 0x00, 0x00, 0x00, 0x40,
        0x00, 0x00, 0x40, 0xc0, 0x64, 0x00, 0x00, 0x00, 0x65, 0x00, 0x00, 0x00,
        0x66, 0x00, 0x00, 0x00, 0x67, 0x00, 0x00, 0x00, 0x68, 0x00, 0x00, 0x00,
        0x69, 0x00, 0x00, 0x00, 0x6a, 0x00, 0x00, 0x00, 0x81, 0x7f, 0x03, 0x01,
        0x00, 0x00, 0x80, 0x3e, 0x00, 0x00, 0x40, 0x3f, 0x01, 0x01, 0x02, 0x04,
        0x10, 0x00, 0x00, 0x00, 0x38, 0x37, 0x36, 0x35, 0x34, 0x33, 0x32, 0x31,
        0xf1, 0xb6, 0xfa, 0x1c,
    };
    const tm_raw_capture_sample_t source = sample();
    uint8_t encoded[TM_RAW_CAPTURE_FRAME_SIZE];
    assert(tm_raw_capture_encode(&source, UINT32_C(0x12345678), 16U, encoded));
    assert(memcmp(encoded, golden, sizeof(golden)) == 0);
    static const uint8_t check[] = "123456789";
    assert(tm_raw_capture_crc32(check, 9U) == UINT32_C(0xcbf43926));
    assert(tm_raw_capture_crc32(NULL, 0U) == 0U);
}

static void test_partial_writes_and_immutable_pending(void)
{
    tm_raw_capture_t state = {0};
    tm_raw_capture_sample_t source = sample();
    source.now_us = 1000U;
    fake_writer_t writer = {.limit = 17U};
    uint8_t original[TM_RAW_CAPTURE_FRAME_SIZE];
    assert(tm_raw_capture_encode(&source, 0U, 0U, original));
    for (unsigned tick = 0U; tick < 8U; ++tick) {
        source.now_us = 1000U + tick * 4000U;
        if (tick != 0U) {
            source.raw[0] = 50000U + tick;
            source.accel_g[0] = 10.0f;
        }
        const tm_raw_capture_result_t result = tm_raw_capture_tick(&state, &source, fake_write, &writer);
        assert(writer.calls == tick + 1U);
        assert(memcmp(state.bytes, original, sizeof(original)) == 0);
        assert(result == (tick == 7U ? TM_RAW_CAPTURE_QUEUED : TM_RAW_CAPTURE_PENDING));
    }
    assert(writer.length == TM_RAW_CAPTURE_FRAME_SIZE);
    assert(memcmp(writer.bytes, original, sizeof(original)) == 0);
    assert(!state.pending && state.queued_frames == 1U);
    assert(state.dropped_frames == 7U && state.next_sequence == 8U);
    source.now_us += 4000U;
    writer.limit = TM_RAW_CAPTURE_FRAME_SIZE;
    assert(tm_raw_capture_tick(&state, &source, fake_write, &writer) == TM_RAW_CAPTURE_QUEUED);
    assert(get_u32(writer.bytes + TM_RAW_CAPTURE_FRAME_SIZE + 8U) == 8U);
    assert(get_u32(writer.bytes + TM_RAW_CAPTURE_FRAME_SIZE + 108U) == 7U);
}

static void test_zero_progress_and_timeout(void)
{
    tm_raw_capture_t state = {0};
    tm_raw_capture_sample_t source = sample();
    source.now_us = 1000U;
    fake_writer_t writer = {0};
    assert(tm_raw_capture_tick(&state, &source, fake_write, &writer) == TM_RAW_CAPTURE_PENDING);
    assert(writer.calls == 1U && state.pending);
    source.now_us += TM_RAW_CAPTURE_MAX_PENDING_US;
    assert(tm_raw_capture_tick(&state, &source, fake_write, &writer) == TM_RAW_CAPTURE_DROPPED);
    assert(writer.calls == 1U && !state.pending);
    assert(state.abandoned_frames == 1U && state.dropped_frames == 2U);
    source.now_us += 4000U;
    writer.limit = TM_RAW_CAPTURE_FRAME_SIZE;
    assert(tm_raw_capture_tick(&state, &source, fake_write, &writer) == TM_RAW_CAPTURE_QUEUED);
    assert(writer.calls == 2U && state.queued_frames == 1U);
    assert(get_u32(writer.bytes + 8U) == 2U);
    assert(get_u32(writer.bytes + 108U) == 2U);
}

static void test_partial_timeout_and_bad_writer(void)
{
    tm_raw_capture_t state = {0};
    tm_raw_capture_sample_t source = sample();
    source.now_us = 1000U;
    fake_writer_t writer = {.limit = 7U};
    assert(tm_raw_capture_tick(&state, &source, fake_write, &writer) == TM_RAW_CAPTURE_PENDING);
    source.now_us += 100000U;
    assert(tm_raw_capture_tick(&state, &source, fake_write, &writer) == TM_RAW_CAPTURE_DROPPED);
    assert(writer.length == 7U && writer.calls == 1U);
    source.now_us += 4000U;
    writer.bad_count = true;
    assert(tm_raw_capture_tick(&state, &source, fake_write, &writer) == TM_RAW_CAPTURE_ERROR);
    assert(!state.pending && state.writer_errors == 1U);
    assert(state.abandoned_frames == 2U && state.dropped_frames == 3U);
}

static void test_clock_reversal_and_duplicate_tick(void)
{
    tm_raw_capture_t state = {0};
    tm_raw_capture_sample_t source = sample();
    source.now_us = 1000U;
    fake_writer_t writer = {.limit = 1U};
    assert(tm_raw_capture_tick(&state, &source, fake_write, &writer) == TM_RAW_CAPTURE_PENDING);
    source.now_us = 900U;
    assert(tm_raw_capture_tick(&state, &source, fake_write, &writer) == TM_RAW_CAPTURE_ERROR);
    assert(writer.calls == 1U && state.clock_errors == 1U && !state.pending);
    assert(state.dropped_frames == 2U && state.abandoned_frames == 1U);
    source.now_us = 901U;
    writer.limit = TM_RAW_CAPTURE_FRAME_SIZE;
    assert(tm_raw_capture_tick(&state, &source, fake_write, &writer) == TM_RAW_CAPTURE_QUEUED);
    assert(tm_raw_capture_tick(&state, &source, fake_write, &writer) == TM_RAW_CAPTURE_ERROR);
    assert(writer.calls == 2U && state.clock_errors == 2U);
}

static void test_invalid_input_and_saturating_counts(void)
{
    tm_raw_capture_t state = {0};
    tm_raw_capture_sample_t source = sample();
    source.now_us = 1000U;
    fake_writer_t writer = {.limit = 0U};
    assert(tm_raw_capture_tick(&state, &source, fake_write, &writer) == TM_RAW_CAPTURE_PENDING);
    source.imu_event = 2;
    source.now_us += 4000U;
    assert(tm_raw_capture_tick(&state, &source, fake_write, &writer) == TM_RAW_CAPTURE_ERROR);
    assert(writer.calls == 1U && state.invalid_samples == 1U && !state.pending);
    assert(state.dropped_frames == 2U);
    source.imu_event = 0;
    source.touch_event = 0;
    source.now_us += 4000U;
    assert(tm_raw_capture_tick(&state, &source, NULL, &writer) == TM_RAW_CAPTURE_ERROR);
    assert(state.writer_errors == 1U);
    state.dropped_frames = UINT32_MAX;
    state.writer_errors = UINT32_MAX;
    source.now_us += 4000U;
    assert(tm_raw_capture_tick(&state, &source, NULL, &writer) == TM_RAW_CAPTURE_ERROR);
    assert(state.dropped_frames == UINT32_MAX && state.writer_errors == UINT32_MAX);
    source.now_us += 4000U;
    state.next_sequence = UINT32_MAX;
    writer.limit = TM_RAW_CAPTURE_FRAME_SIZE;
    assert(tm_raw_capture_tick(&state, &source, fake_write, &writer) == TM_RAW_CAPTURE_QUEUED);
    assert(state.next_sequence == 0U);
    assert(get_u32(writer.bytes + 8U) == UINT32_MAX);
    assert(tm_raw_capture_tick(NULL, &source, fake_write, &writer) == TM_RAW_CAPTURE_ERROR);
    assert(tm_raw_capture_tick(&state, NULL, fake_write, &writer) == TM_RAW_CAPTURE_ERROR);
    tm_raw_capture_reset(&state);
    assert(state.next_sequence == 0U && state.dropped_frames == 0U && !state.pending);

    uint8_t encoded[TM_RAW_CAPTURE_FRAME_SIZE];
    source.publish_motion = 3U;
    assert(!tm_raw_capture_encode(&source, 0U, 0U, encoded));
    source.publish_motion = 2U;
    source.publish_reason = 8U;
    assert(!tm_raw_capture_encode(&source, 0U, 0U, encoded));
    source.publish_reason = 7U;
    assert(tm_raw_capture_encode(&source, 0U, 0U, encoded));
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--emit") == 0) {
        const tm_raw_capture_sample_t source = sample();
        uint8_t encoded[TM_RAW_CAPTURE_FRAME_SIZE];
        assert(tm_raw_capture_encode(&source, UINT32_C(0x12345678), 16U, encoded));
        return fwrite(encoded, 1U, sizeof(encoded), stdout) == sizeof(encoded) ? 0 : 1;
    }
    assert(argc == 1);
    test_golden_bytes();
    test_partial_writes_and_immutable_pending();
    test_zero_progress_and_timeout();
    test_partial_timeout_and_bad_writer();
    test_clock_reversal_and_duplicate_tick();
    test_invalid_input_and_saturating_counts();
    puts("raw capture: golden bytes and bounded nonblocking lifecycle passed");
    return 0;
}
