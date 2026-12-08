#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TM_RAW_CAPTURE_FRAME_SIZE 124U
#define TM_RAW_CAPTURE_MAX_PENDING_US UINT64_C(100000)

/* TMR1 diagnostic stream v1. Input events are -1=error, 0=no acquisition,
 * +1=new successful acquisition. Native sensor frame, before gyro correction
 * and the existing (X,-Y,-Z) mounting rotation. */
typedef struct {
    uint64_t now_us;
    uint64_t imu_timestamp_us;
    uint64_t touch_timestamp_us;
    /* Time passed to the BOOT sampler, before potentially slow acquisition. */
    uint64_t boot_timestamp_us;
    float accel_g[3];
    float gyro_dps[3];
    uint32_t raw[7];
    float group_confidence[2];
    int8_t dx;
    int8_t dy;
    int8_t imu_event;
    int8_t touch_event;
    uint8_t buttons;
    uint8_t profile;
    uint8_t touch_profile;
    /* Synchronous publication result only; never evidence of host delivery. */
    uint8_t publish_motion;
    uint8_t publish_reason;
    bool boot;
    /* Slot attempted, even if no logical report was generated. */
    bool report_due;
    bool report_generated;
    bool neutral_valid;
} tm_raw_capture_sample_t;

/* The callback must copy/consume at most length bytes synchronously, return
 * the accepted count, and never block. Zero means temporary backpressure.
 * Only a diagnostic USB build should provide a real writer. */
typedef size_t (*tm_raw_capture_writer_t)(
    void *context, const uint8_t *bytes, size_t length);

typedef struct {
    uint8_t bytes[TM_RAW_CAPTURE_FRAME_SIZE];
    uint64_t pending_since_us;
    uint64_t last_now_us;
    size_t offset;
    uint32_t next_sequence;
    uint32_t dropped_frames;
    uint32_t queued_frames;
    uint32_t abandoned_frames;
    uint32_t writer_errors;
    uint32_t clock_errors;
    uint32_t invalid_samples;
    bool pending;
} tm_raw_capture_t;

typedef enum {
    TM_RAW_CAPTURE_PENDING = 0,
    TM_RAW_CAPTURE_QUEUED,
    TM_RAW_CAPTURE_DROPPED,
    TM_RAW_CAPTURE_ERROR,
} tm_raw_capture_result_t;

/* Zero initialization is valid. A reset starts a new diagnostic sequence;
 * it does not access a device or change mouse state. */
void tm_raw_capture_reset(tm_raw_capture_t *state);

uint32_t tm_raw_capture_crc32(const uint8_t *bytes, size_t length);
bool tm_raw_capture_encode(
    const tm_raw_capture_sample_t *sample, uint32_t sequence,
    uint32_t dropped_frames, uint8_t output[TM_RAW_CAPTURE_FRAME_SIZE]);

/* One current observation per caller tick. At most one writer call per tick.
 * While an earlier frame is pending, drop the current observation and finish
 * only that immutable frame. At 100 ms, or a non-monotonic caller clock,
 * abandon the pending frame. The next tick can start a fresh one.
 * "queued" means accepted by the supplied writer, not received by the host. */
tm_raw_capture_result_t tm_raw_capture_tick(
    tm_raw_capture_t *state, const tm_raw_capture_sample_t *sample,
    tm_raw_capture_writer_t writer, void *context);

#ifdef __cplusplus
}
#endif
