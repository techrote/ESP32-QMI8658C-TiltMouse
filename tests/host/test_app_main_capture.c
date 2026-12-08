#include <assert.h>
#include <math.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Exercise actual target acquisition/scheduling/capture wiring. These fakes
 * provide only clocks and device I/O; they do not reproduce the scheduler. */
#include "app_main.c"

#define TEST_ITERATIONS 850U
#define TEST_BASE_US UINT64_C(1000000)

typedef struct {
    uint64_t timestamp_us;
    int8_t dx;
    int8_t dy;
    uint8_t buttons;
    uint8_t kind;
} observed_report_t;

typedef struct {
    observed_report_t reports[TEST_ITERATIONS];
    unsigned imu_reads;
    unsigned touch_reads;
    unsigned publications;
    unsigned movement;
    unsigned rejected_reports;
    unsigned queue_calls;
    unsigned flush_calls;
    unsigned capture_frames;
    unsigned imu_events[3];
    unsigned touch_events[3];
    unsigned suppressed_slots;
    unsigned boot_samples;
    uint8_t seen_button_states;
} test_result_t;

static jmp_buf done;
static test_result_t current;
static uint64_t clock_us;
static unsigned iterations;
static unsigned queue_calls_this_loop;
static bool blocked;
static bool generated_this_loop;
static qmi8658_sample_t last_native_imu;
static tiltmouse_touch_raw_sample_t last_native_touch;
static int8_t expected_imu_event;
static int8_t expected_touch_event;
static tm_mouse_publish_result_t expected_publication;
static FILE *capture_dump;

static uint64_t get_u64(const uint8_t *bytes)
{
    uint64_t value = 0U;
    for (unsigned i = 0U; i < 8U; ++i) {
        value |= (uint64_t)bytes[i] << (8U * i);
    }
    return value;
}

static uint32_t get_u32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8U) |
        ((uint32_t)bytes[2] << 16U) | ((uint32_t)bytes[3] << 24U);
}

static float get_float(const uint8_t *bytes)
{
    const uint32_t value = get_u32(bytes);
    float result;
    memcpy(&result, &value, sizeof(result));
    return result;
}

static bool boot_pressed(void)
{
    /* Exactly 600 ms. The release acquisition is shorter than the press
     * acquisition, so replaying BOOT on output time would shorten the hold. */
    return iterations >= 650U && iterations < 800U;
}

void test_log(const char *tag, const char *format, ...)
{
    (void)tag;
    (void)format;
}

int64_t esp_timer_get_time(void) { return (int64_t)clock_us; }
esp_err_t esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *timer)
{
    assert(args->callback != NULL);
    *timer = &clock_us;
    return ESP_OK;
}
esp_err_t esp_timer_start_periodic(esp_timer_handle_t timer, uint64_t period_us)
{
    assert(timer != NULL && period_us == 4000U);
    return ESP_OK;
}
TaskHandle_t xTaskGetCurrentTaskHandle(void) { return &clock_us; }
void xTaskNotifyGive(TaskHandle_t task) { assert(task != NULL); }
unsigned uxTaskGetStackHighWaterMark(TaskHandle_t task) { (void)task; return 1024U; }
uint32_t ulTaskNotifyTake(int clear, uint32_t timeout)
{
    assert(clear == pdTRUE && timeout == portMAX_DELAY);
    assert(queue_calls_this_loop <= 1U);
    if (++iterations > TEST_ITERATIONS) {
        longjmp(done, 1);
    }
    queue_calls_this_loop = 0U;
    generated_this_loop = false;
    expected_imu_event = 0;
    expected_touch_event = 0;
    expected_publication = (tm_mouse_publish_result_t){0};
    clock_us = TEST_BASE_US + (uint64_t)iterations * 4000U;
    return 1U;
}
esp_err_t gpio_config(const gpio_config_t *config) { assert(config != NULL); return ESP_OK; }
int gpio_get_level(int pin) { assert(pin == 0); return boot_pressed() ? 0 : 1; }
esp_err_t tiltmouse_board_init_safe(void) { return ESP_OK; }
esp_err_t qmi8658_esp_idf_bus_init(qmi8658_bus_t *bus) { (void)bus; return ESP_OK; }
void qmi8658_esp_idf_bus_deinit(qmi8658_bus_t *bus) { (void)bus; }
qmi8658_status_t qmi8658_init(qmi8658_device_t *imu, const qmi8658_bus_t *bus)
{
    (void)bus;
    imu->initialized = true;
    return QMI8658_OK;
}
const char *qmi8658_status_string(qmi8658_status_t status)
{
    (void)status;
    return "fake";
}
qmi8658_status_t qmi8658_read_sample(qmi8658_device_t *imu, qmi8658_sample_t *sample)
{
    assert(imu->initialized);
    ++current.imu_reads;
    clock_us += 100U + (iterations % 7U) * 37U;
    if (iterations == 50U) {
        expected_imu_event = -1;
        return QMI8658_ERR_IO;
    }
    if (iterations == 52U) {
        return QMI8658_NO_DATA;
    }
    expected_imu_event = 1;
    memset(sample, 0, sizeof(*sample));
    sample->host_time_us = clock_us;
    float roll_deg = 0.0f;
    float rate_dps = 0.0f;
    if (iterations > 400U && iterations <= 430U) {
        roll_deg = (float)(iterations - 400U) * 0.6f;
        rate_dps = 150.0f;
    } else if (iterations > 430U && iterations <= 600U) {
        roll_deg = 18.0f;
    } else if (iterations > 600U && iterations <= 630U) {
        roll_deg = (float)(630U - iterations) * 0.6f;
        rate_dps = -150.0f;
    }
    sample->accel_g[1] = -sinf(roll_deg * 0.01745329252f);
    sample->accel_g[2] = -cosf(roll_deg * 0.01745329252f);
    /* Native measured stationary bias, plus coherent deliberate rotation. */
    sample->gyro_dps[0] = -1.9f + rate_dps;
    sample->gyro_dps[1] = 10.3f;
    sample->gyro_dps[2] = -0.83f;
    last_native_imu = *sample;
    return QMI8658_OK;
}
esp_err_t tiltmouse_touch_input_init(tiltmouse_touch_input_t *touch) { (void)touch; return ESP_OK; }
esp_err_t tiltmouse_touch_input_deinit(tiltmouse_touch_input_t *touch) { (void)touch; return ESP_OK; }
esp_err_t tiltmouse_touch_input_read(tiltmouse_touch_input_t *touch, tiltmouse_touch_raw_sample_t *sample)
{
    (void)touch;
    ++current.touch_reads;
    clock_us += 123U + (iterations % 5U) * 29U;
    if (iterations == 151U) {
        expected_touch_event = -1;
        return ESP_FAIL;
    }
    expected_touch_event = 1;
    sample->timestamp_us = clock_us;
    for (unsigned i = 0U; i < 7U; ++i) {
        const bool low_held = i < 3U && iterations >= 470U && iterations < 520U;
        const bool high_held = i > 3U && iterations >= 450U && iterations < 500U;
        sample->raw[i] = low_held || high_held ? 10200U : 10000U;
    }
    last_native_touch = *sample;
    return ESP_OK;
}
esp_err_t tiltmouse_usb_hid_mouse_init(void) { return ESP_OK; }
bool tiltmouse_usb_hid_mouse_begin_quiesce(void) { return true; }
bool tiltmouse_usb_hid_mouse_is_quiesced(void) { return true; }
tm_usb_hid_mouse_status_t tiltmouse_usb_hid_mouse_status(void)
{
    return (tm_usb_hid_mouse_status_t){.initialized = true, .mounted = true};
}
tm_mouse_publish_result_t tiltmouse_usb_hid_mouse_service(void)
{
    return (tm_mouse_publish_result_t){0};
}
tm_mouse_publish_result_t tiltmouse_usb_hid_mouse_publish(
    const tm_mouse_report_t *report, uint64_t now_us, uint64_t deadline_us)
{
    assert(now_us == deadline_us && now_us == clock_us);
    assert(tm_mouse_report_is_valid(report));
    assert(!generated_this_loop && current.publications < TEST_ITERATIONS);
    current.reports[current.publications++] = (observed_report_t){
        .timestamp_us = now_us, .dx = report->dx, .dy = report->dy,
        .buttons = report->buttons, .kind = (uint8_t)report->kind,
    };
    generated_this_loop = true;
    current.movement += report->dx != 0 || report->dy != 0;
    current.seen_button_states |= (uint8_t)(1U << report->buttons);
    const bool busy = iterations >= 560U && iterations < 576U;
    current.rejected_reports += busy;
    expected_publication = (tm_mouse_publish_result_t){
        .motion = busy ? TM_MOUSE_MOTION_DROPPED : TM_MOUSE_MOTION_ACCEPTED,
        .state = TM_MOUSE_STATE_BUTTONS_RETAINED,
        .reason = busy ? TM_MOUSE_REASON_BUSY : TM_MOUSE_REASON_OK,
    };
    return expected_publication;
}

size_t tinyusb_cdcacm_write_queue(
    tinyusb_cdcacm_itf_t itf, const uint8_t *bytes, size_t length)
{
    assert(itf == TINYUSB_CDC_ACM_0);
    assert(++queue_calls_this_loop == 1U);
    ++current.queue_calls;
    assert(length == TM_RAW_CAPTURE_FRAME_SIZE);
    if (blocked) {
        return 0U;
    }
    assert(memcmp(bytes, "TMR1", 4U) == 0);
    assert(bytes[4] == 124U && bytes[5] == 0U);
    assert(tm_raw_capture_crc32(bytes, 120U) == get_u32(bytes + 120U));
    assert(get_u32(bytes + 8U) == iterations - 1U);
    assert(bytes[12] == (uint8_t)build_profile());
    assert(bytes[13] == (uint8_t)s_app.config.touch.conditioning);
    assert(get_u64(bytes + 16U) == clock_us);
    assert(get_u64(bytes + 112U) == TEST_BASE_US + (uint64_t)iterations * 4000U);
    assert(get_u64(bytes + 112U) < get_u64(bytes + 16U));
    assert(get_u64(bytes + 24U) == last_native_imu.host_time_us);
    assert(get_u64(bytes + 32U) == last_native_touch.timestamp_us);
    assert((int8_t)bytes[14] == expected_imu_event);
    assert((int8_t)bytes[15] == expected_touch_event);
    ++current.imu_events[expected_imu_event + 1];
    ++current.touch_events[expected_touch_event + 1];
    for (unsigned i = 0U; i < 3U; ++i) {
        assert(get_float(bytes + 40U + 4U * i) == last_native_imu.accel_g[i]);
        assert(get_float(bytes + 52U + 4U * i) == last_native_imu.gyro_dps[i]);
    }
    assert(get_float(bytes + 48U) < 0.0f);
    assert(get_float(bytes + 56U) == 10.3f);
    for (unsigned i = 0U; i < 7U; ++i) {
        assert(get_u32(bytes + 64U + 4U * i) == last_native_touch.raw[i]);
    }
    assert(bytes[6] == (uint8_t)boot_pressed() && bytes[7] == 0U);
    current.boot_samples += boot_pressed();
    assert(bytes[95] == (iterations % 2U));
    assert(bytes[105] == (uint8_t)generated_this_loop);
    assert(bytes[106] == (uint8_t)expected_publication.motion);
    assert(bytes[107] == (uint8_t)expected_publication.reason);
    assert(bytes[104] == (uint8_t)s_app.orientation.neutral_valid);
    assert(get_float(bytes + 96U) == s_app.buttons.group_confidence[0]);
    assert(get_float(bytes + 100U) == s_app.buttons.group_confidence[1]);
    if (generated_this_loop) {
        const observed_report_t *report = &current.reports[current.publications - 1U];
        assert((int8_t)bytes[92] == report->dx && (int8_t)bytes[93] == report->dy);
        assert(bytes[94] == report->buttons);
    } else {
        assert(bytes[92] == 0U && bytes[93] == 0U && bytes[94] == 0U);
        current.suppressed_slots += bytes[95] != 0U;
    }
    assert(get_u32(bytes + 108U) == 0U);
    if (capture_dump != NULL) {
        assert(fwrite(bytes, 1U, length, capture_dump) == length);
    }
    ++current.capture_frames;
    return length;
}

esp_err_t tinyusb_cdcacm_write_flush(tinyusb_cdcacm_itf_t itf, uint32_t timeout_ticks)
{
    assert(itf == TINYUSB_CDC_ACM_0 && timeout_ticks == 0U);
    ++current.flush_calls;
    assert(current.flush_calls == current.queue_calls);
    return blocked ? ESP_ERR_TIMEOUT : ESP_OK;
}

static test_result_t run(bool block_writer)
{
    current = (test_result_t){0};
    clock_us = TEST_BASE_US;
    iterations = 0U;
    queue_calls_this_loop = 0U;
    blocked = block_writer;
    generated_this_loop = false;
    last_native_imu = (qmi8658_sample_t){0};
    last_native_touch = (tiltmouse_touch_raw_sample_t){0};
    if (setjmp(done) == 0) {
        app_main();
        assert(!"Target application returned unexpectedly");
    }
    assert(current.imu_reads == TEST_ITERATIONS);
    assert(current.touch_reads == TEST_ITERATIONS / 2U);
    assert(current.movement > 0U && current.seen_button_states == 15U);
    assert(s_app.imu_stale == 0U && s_app.touch_stale == 0U);
    assert(s_app.imu_errors == 1U && s_app.touch_errors == 1U);
    assert(s_app.orientation.neutral_valid && s_app.touch_valid);
    assert(s_app.recenters == 1U);
    assert(s_app.dropped_motion > 0U && current.rejected_reports == 8U);
    assert(current.queue_calls == current.flush_calls);
    return current;
}

int main(int argc, char **argv)
{
    if (argc != 1 && (argc != 3 || strcmp(argv[1], "--dump-capture") != 0)) {
        fprintf(stderr, "usage: %s [--dump-capture SAVED.bin]\n", argv[0]);
        return 2;
    }
    if (argc == 3) {
        capture_dump = fopen(argv[2], "wb");
        if (capture_dump == NULL) {
            perror(argv[2]);
            return 2;
        }
    }
    const test_result_t full = run(false);
    if (capture_dump != NULL) {
        assert(fclose(capture_dump) == 0);
        capture_dump = NULL;
    }
    const test_result_t stalled = run(true);
    assert(full.capture_frames == TEST_ITERATIONS);
    assert(full.queue_calls == TEST_ITERATIONS);
    assert(full.imu_events[0] == 1U && full.imu_events[1] == 1U);
    assert(full.imu_events[2] == TEST_ITERATIONS - 2U);
    assert(full.touch_events[0] == 1U && full.touch_events[1] == TEST_ITERATIONS / 2U);
    assert(full.touch_events[2] == TEST_ITERATIONS / 2U - 1U);
    assert(full.boot_samples == 150U && full.suppressed_slots > 0U);
    assert(stalled.capture_frames == 0U);
    assert(stalled.queue_calls > 0U && stalled.queue_calls < TEST_ITERATIONS);
    assert(full.publications == stalled.publications);
    assert(full.rejected_reports == stalled.rejected_reports);
    assert(full.imu_reads == stalled.imu_reads && full.touch_reads == stalled.touch_reads);
    for (unsigned i = 0U; i < full.publications; ++i) {
        const observed_report_t a = full.reports[i], b = stalled.reports[i];
        assert(a.timestamp_us == b.timestamp_us && a.dx == b.dx && a.dy == b.dy);
        assert(a.buttons == b.buttons && a.kind == b.kind);
    }
    printf("raw main adapter: frames=%u, reports=%u, motion=%u, blocked-writes=%u; identical reports and acquisition counts\n",
           full.capture_frames, full.publications, full.movement, stalled.queue_calls);
    return 0;
}
