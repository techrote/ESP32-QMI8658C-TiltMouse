#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tiltmouse/app_pipeline.h"

/* These fixtures exercise the application's actual timestamp boundary, not
 * just the timestamp-free touch conditioner. No hardware or transport I/O. */
static tm_mouse_publish_result_t publish(
    void *context, const tm_mouse_report_t *report,
    uint64_t now_us, uint64_t deadline_us)
{
    (void)context;
    (void)report;
    (void)now_us;
    (void)deadline_us;
    return (tm_mouse_publish_result_t){0};
}

static tm_mouse_publish_result_t service(void *context)
{
    (void)context;
    return (tm_mouse_publish_result_t){0};
}

static bool quiesce(void *context)
{
    (void)context;
    return true;
}

static tm_app_pipeline_t setup(bool adaptive)
{
    tm_app_pipeline_t app;
    tm_app_config_t config = tm_app_default_config();
    config.touch = adaptive ? tiltmouse_touch_buttons_adaptive_config()
                            : tiltmouse_touch_buttons_default_config();
    const tm_app_output_t output = {
        .owner = TM_MOUSE_TRANSPORT_USB,
        .publish = publish,
        .service = service,
        .begin_quiesce = quiesce,
        .is_quiesced = quiesce,
    };
    assert(tm_app_init(&app, &config, TM_MOUSE_TRANSPORT_USB, output));
    return app;
}

static void scan_at(tm_app_pipeline_t *app, uint64_t now_us, bool high_group)
{
    const uint32_t high = high_group ? 10200U : 10000U;
    const uint32_t raw[7] = {10000U, 10000U, 10000U, 10000U, high, high, high};
    assert(tm_app_on_touch(app, raw, now_us));
}

static void scan(tm_app_pipeline_t *app, uint64_t *now_us, bool high_group)
{
    *now_us += UINT64_C(8000);
    scan_at(app, *now_us, high_group);
}

static void arm(tm_app_pipeline_t *app, uint64_t *now_us)
{
    unsigned scans = 0U;
    while (!app->touch_valid && scans++ < 64U) {
        scan(app, now_us, false);
    }
    assert(app->touch_valid);
    assert(!app->buttons.left_pressed && !app->buttons.right_pressed);
}

static void assert_all_up(tm_app_pipeline_t *app, uint64_t now_us)
{
    tm_mouse_report_t report;
    assert(tm_app_make_report(app, now_us, &report));
    assert(report.kind == TM_MOUSE_REPORT_RELEASE_ALL);
    assert(report.buttons == 0U && report.dx == 0 && report.dy == 0);
    assert(!tm_app_make_report(app, now_us + 1U, &report));
}

static void test_unarmed_adaptive_gap_restarts_quiet_window(void)
{
    tm_app_pipeline_t app = setup(true);
    uint64_t now_us = 0U;
    arm(&app, &now_us);
    tm_app_touch_error(&app);
    for (unsigned i = 0U; i < 5U; ++i) {
        scan(&app, &now_us, false);
    }
    assert(!app.touch_valid && app.touch.quiet_samples == 5U);
    /* Dispatch while unarmed cannot determine which scan starts a new run.
     * The next acquisition must enforce its own age boundary. */
    assert_all_up(&app, now_us + UINT64_C(150000));
    now_us += UINT64_C(200000);
    for (unsigned i = 0U; i < 3U; ++i) {
        scan(&app, &now_us, false);
        assert(!app.touch_valid);
    }
    assert(app.touch.quiet_samples == 3U);
    assert(app.touch_stale == 1U && app.touch_errors == 1U);
    assert(app.touch_recalibrations == 2U && app.touch_recoveries == 0U);
    for (unsigned i = 0U; i < 5U; ++i) {
        scan(&app, &now_us, false);
    }
    assert(app.touch_valid && app.touch_recoveries == 1U);
    for (unsigned i = 0U; i < 7U; ++i) {
        assert(app.touch.channels[i].baseline == 10000.0f);
    }
}

static void test_reacquisition_before_dispatch_cannot_hide_gap(bool adaptive)
{
    tm_app_pipeline_t app = setup(adaptive);
    uint64_t now_us = 0U;
    arm(&app, &now_us);
    scan(&app, &now_us, true);
    scan(&app, &now_us, true);
    tm_mouse_report_t pressed;
    assert(tm_app_make_report(&app, now_us, &pressed));
    assert(pressed.buttons == TM_MOUSE_BUTTON_LEFT);
    /* A stalled loop can acquire before its next due dispatch. Previously
     * that acquisition hid the age of the older debounced button state. */
    now_us += UINT64_C(200000);
    scan(&app, &now_us, true);
    assert(!app.touch_valid && app.touch_faulted);
    assert(app.touch_stale == 1U && app.last_touch_us == now_us);
    assert(!app.buttons.left_pressed && !app.buttons.right_pressed);
    assert_all_up(&app, now_us);
    if (adaptive) {
        for (unsigned i = 0U; i < 20U; ++i) {
            scan(&app, &now_us, true);
            assert(!app.touch_valid);
        }
        assert(app.touch.channels[4].baseline == 10000.0f);
        arm(&app, &now_us);
        scan(&app, &now_us, true);
        assert(!app.buttons.right_pressed);
        scan(&app, &now_us, true);
        assert(app.buttons.right_pressed);
    }
}

static void test_debounce_gap_and_inclusive_freshness_boundary(bool adaptive)
{
    tm_app_pipeline_t app = setup(adaptive);
    uint64_t now_us = 0U;
    arm(&app, &now_us);
    scan(&app, &now_us, true);
    assert(!app.buttons.right_pressed);
    now_us += app.config.touch_fresh_us;
    scan_at(&app, now_us, true);
    assert(app.touch_valid && app.buttons.right_pressed);
    assert(app.touch_stale == 0U);

    app = setup(adaptive);
    now_us = 0U;
    arm(&app, &now_us);
    scan(&app, &now_us, true);
    now_us += app.config.touch_fresh_us + 1U;
    scan_at(&app, now_us, true);
    assert(!app.touch_valid && !app.buttons.right_pressed);
    assert(app.touch_stale == 1U);
}

static void test_reference_calibration_cannot_span_a_stale_gap(void)
{
    tm_app_pipeline_t app = setup(false);
    uint64_t now_us = 0U;
    for (unsigned i = 0U; i < 8U; ++i) {
        scan(&app, &now_us, false);
    }
    now_us += UINT64_C(200000);
    for (unsigned i = 0U; i < 8U; ++i) {
        scan(&app, &now_us, false);
        assert(!app.touch_valid);
    }
    assert(app.touch_stale == 1U);
    for (unsigned i = 0U; i < 8U; ++i) {
        scan(&app, &now_us, false);
    }
    assert(app.touch_valid && app.touch_recoveries == 1U);
}

static void test_rejected_clock_never_refreshes_or_advances_recovery(void)
{
    const uint32_t raw[7] = {10000U, 10000U, 10000U, 10000U, 10000U, 10000U, 10000U};
    for (unsigned kind = 0U; kind < 3U; ++kind) {
        tm_app_pipeline_t app = setup(true);
        uint64_t now_us = 0U;
        arm(&app, &now_us);
        tm_app_touch_error(&app);
        for (unsigned i = 0U; i < 3U; ++i) {
            scan(&app, &now_us, false);
        }
        const uint64_t rejected = kind == 0U ? now_us : kind == 1U ? now_us - 1U : 0U;
        assert(!tm_app_on_touch(&app, raw, rejected));
        assert(app.last_touch_us == now_us && app.touch.quiet_samples == 3U);
        /* Main and the replay runner convert this false result to a source
         * error. The timestamp-free conditioner then starts a fresh window. */
        tm_app_touch_error(&app);
        assert(!app.touch_valid && app.touch.quiet_samples == 0U);
        for (unsigned i = 0U; i < 7U; ++i) {
            scan(&app, &now_us, false);
            assert(!app.touch_valid);
        }
        scan(&app, &now_us, false);
        assert(app.touch_valid);
        assert(app.touch_errors == 2U && app.touch_stale == 0U);
    }
}

int main(void)
{
    test_unarmed_adaptive_gap_restarts_quiet_window();
    test_reacquisition_before_dispatch_cannot_hide_gap(false);
    test_reacquisition_before_dispatch_cannot_hide_gap(true);
    test_debounce_gap_and_inclusive_freshness_boundary(false);
    test_debounce_gap_and_inclusive_freshness_boundary(true);
    test_reference_calibration_cannot_span_a_stale_gap();
    test_rejected_clock_never_refreshes_or_advances_recovery();
    return 0;
}
