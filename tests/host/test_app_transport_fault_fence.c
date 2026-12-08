#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "tiltmouse/app_pipeline.h"
#include "tiltmouse/mouse_transport.h"

/* Actual application + publisher, asynchronous completion at the adapter seam.
 * Like USB/ESP-NOW, both publication and service drain completion first. */
typedef struct {
    tm_mouse_transport_t transport;
    tm_mouse_transport_id_t owner;
    tm_mouse_report_t last;
    tm_mouse_report_t offered;
    unsigned submitted;
    int total_dx;
    int total_dy;
    bool completion;
    bool ready;
    bool accept;
} sink_t;

static bool ready(void *context) { return ((sink_t *)context)->ready; }

static bool submit(void *context, const tm_mouse_report_t *report)
{
    sink_t *sink = context;
    if (!sink->accept) return false;
    sink->last = *report;
    ++sink->submitted;
    sink->total_dx += report->dx;
    sink->total_dy += report->dy;
    return true;
}

static void drain(sink_t *sink)
{
    if (sink->completion) {
        sink->completion = false;
        assert(tm_mouse_transport_complete(&sink->transport,
            tm_mouse_transport_pending_ticket(&sink->transport), true));
    }
}

static tm_mouse_publish_result_t publish(void *context,
    const tm_mouse_report_t *report, uint64_t now_us, uint64_t deadline_us)
{
    sink_t *sink = context;
    drain(sink);
    sink->offered = *report;
    return tm_mouse_transport_publish(&sink->transport, sink->owner,
                                      report, now_us, deadline_us);
}

static tm_mouse_publish_result_t service(void *context)
{
    sink_t *sink = context;
    drain(sink);
    return tm_mouse_transport_service(&sink->transport, sink->owner);
}

static bool begin(void *context)
{
    return tm_mouse_transport_begin_quiesce(&((sink_t *)context)->transport);
}

static bool quiesced(void *context)
{
    return tm_mouse_transport_is_quiesced(&((sink_t *)context)->transport);
}

static tm_app_output_t output(sink_t *sink)
{
    return (tm_app_output_t){.context = sink, .owner = sink->owner,
        .publish = publish, .service = service,
        .begin_quiesce = begin, .is_quiesced = quiesced};
}

static void initialize_sink(sink_t *sink, tm_mouse_transport_id_t owner)
{
    *sink = (sink_t){.owner = owner, .ready = true, .accept = true};
    assert(tm_mouse_transport_activate(&sink->transport, owner,
        (tm_mouse_transport_sink_t){ready, submit, sink}));
}

static void scan(tm_app_pipeline_t *app, uint64_t now_us, bool high_group)
{
    const uint32_t high = high_group ? 10200u : 10000u;
    const uint32_t raw[7] = {10000u, 10000u, 10000u, 10000u, high, high, high};
    assert(tm_app_on_touch(app, raw, now_us));
}

static uint64_t setup_pending_press_config(tm_app_pipeline_t *app, sink_t *sink,
    tm_mouse_transport_id_t owner, const tm_app_config_t *config)
{
    initialize_sink(sink, owner);
    (void)service(sink); /* Initial zero-motion fence. */
    sink->completion = true;
    (void)service(sink);
    sink->submitted = 0u;
    assert(tm_app_init(app, config, owner, output(sink)));
    uint64_t now_us = 0u;
    for (unsigned i = 0; !app->touch_valid && i < 64u; ++i) {
        now_us += UINT64_C(8000);
        scan(app, now_us, false);
    }
    assert(app->touch_valid);
    tm_mouse_report_t moving;
    assert(tm_mouse_report_make_current(21, -7, 0u, &moving));
    assert(publish(sink, &moving, now_us, now_us).motion == TM_MOUSE_MOTION_ACCEPTED);
    for (unsigned i = 0; i < 2u; ++i) {
        now_us += UINT64_C(8000);
        scan(app, now_us, true);
    }
    tm_mouse_publish_result_t result;
    assert(tm_app_dispatch(app, now_us, &result));
    assert(result.reason == TM_MOUSE_REASON_BUSY);
    assert(sink->transport.desired_buttons == TM_MOUSE_BUTTON_LEFT);
    assert(sink->submitted == 1u && sink->last.buttons == 0u);
    return now_us;
}

static uint64_t setup_pending_press(tm_app_pipeline_t *app, sink_t *sink,
                                    tm_mouse_transport_id_t owner, bool fast_calibration)
{
    tm_app_config_t config = tm_app_default_config();
    if (fast_calibration) config.touch.calibration_samples = 1u;
    return setup_pending_press_config(app, sink, owner, &config);
}

static void assert_release(sink_t *sink)
{
    assert(sink->last.buttons == 0u && sink->last.dx == 0 && sink->last.dy == 0);
    assert(sink->total_dx == 21 && sink->total_dy == -7); /* Accepted once. */
}

static void test_fault_before_busy_completion(tm_mouse_transport_id_t owner)
{
    tm_app_pipeline_t app;
    sink_t sink;
    const uint64_t now = setup_pending_press(&app, &sink, owner, false);
    tm_app_touch_error(&app);
    sink.completion = true;
    tm_app_service_at(&app, now + UINT64_C(4000));
    tm_app_service(&app); /* Legacy no-clock service must also respect known faults. */
    assert(sink.submitted == 1u && sink.completion);
    tm_mouse_publish_result_t result;
    assert(tm_app_dispatch(&app, now + UINT64_C(8000), &result));
    assert(sink.offered.kind == TM_MOUSE_REPORT_RELEASE_ALL);
    assert(!app.touch_release_pending && sink.submitted == 2u);
    assert_release(&sink);
    sink.completion = true;
    tm_app_service_at(&app, now + UINT64_C(12000));
    assert(sink.submitted == 2u);
    assert_release(&sink);
}

static void test_requalified_touch_cannot_erase_fault_obligation(void)
{
    tm_app_pipeline_t app;
    sink_t sink;
    const uint64_t now = setup_pending_press(&app, &sink, TM_MOUSE_TRANSPORT_USB, true);
    tm_app_touch_error(&app);
    /* Deliberately configure a one-sample reference calibration so recovery
     * can happen before the next normal dispatch. Production defaults are longer. */
    scan(&app, now + UINT64_C(1000), false);
    assert(app.touch_valid);
    sink.completion = true;
    tm_app_service_at(&app, now + UINT64_C(4000));
    assert(sink.submitted == 1u);
    tm_mouse_publish_result_t result;
    assert(tm_app_dispatch(&app, now + UINT64_C(8000), &result));
    assert(sink.offered.kind == TM_MOUSE_REPORT_RELEASE_ALL);
    assert_release(&sink);
}

static void test_conditioner_rejection_fences_retained_press(bool adaptive)
{
    tm_app_pipeline_t app;
    sink_t sink;
    tm_app_config_t config = tm_app_default_config();
    if (adaptive) config.touch = tiltmouse_touch_buttons_adaptive_config();
    const uint64_t now = setup_pending_press_config(
        &app, &sink, TM_MOUSE_TRANSPORT_USB, &config);
    uint32_t raw[7] = {0};
    if (adaptive) {
        for (unsigned i = 0u; i < 7u; ++i) raw[i] = 11000u;
    }
    /* The hardware read succeeds. The actual conditioner rejects a zero
     * frame or saturated broad contact, without a tm_app_touch_error call. */
    assert(tm_app_on_touch(&app, raw, now + UINT64_C(1000)));
    assert(!app.touch_valid && !app.buttons.input_valid);
    assert(app.touch_release_pending);
    if (adaptive) {
        assert(app.buttons.common_mode_limited);
        for (unsigned i = 0u; i < 7u; ++i) {
            assert(app.touch.channels[i].baseline == 10000.0f);
        }
    }
    sink.completion = true;
    tm_app_service_at(&app, now + UINT64_C(4000));
    assert(sink.submitted == 1u);
    tm_mouse_publish_result_t result;
    assert(tm_app_dispatch(&app, now + UINT64_C(8000), &result));
    assert_release(&sink);
}

static void test_no_new_acquisition_and_exact_age_boundary(void)
{
    for (unsigned boundary = 0u; boundary < 3u; ++boundary) {
        tm_app_pipeline_t app;
        sink_t sink;
        const uint64_t now = setup_pending_press(&app, &sink, TM_MOUSE_TRANSPORT_USB, false);
        const uint64_t serviced_at = boundary == 2u ? now - 1u
            : now + app.config.touch_fresh_us + boundary;
        sink.completion = true;
        /* No touch acquisition occurs: report/service time may not refresh it. */
        tm_app_service_at(&app, serviced_at);
        assert(app.last_touch_us == now);
        if (boundary == 0u) {
            assert(sink.submitted == 2u && sink.last.buttons == TM_MOUSE_BUTTON_LEFT);
            assert(!app.touch_release_pending);
        } else {
            assert(sink.submitted == 1u && app.touch_release_pending);
            assert(app.touch_valid && app.touch_stale == 0u); /* Due-slot mutation retained. */
            tm_mouse_publish_result_t result;
            assert(tm_app_dispatch(&app, serviced_at, &result));
            assert(!app.touch_valid && app.touch_stale == 1u);
            assert_release(&sink);
        }
    }
}

static void test_fault_release_waits_for_busy_completion(void)
{
    tm_app_pipeline_t app;
    sink_t sink;
    const uint64_t now = setup_pending_press(&app, &sink, TM_MOUSE_TRANSPORT_USB, false);
    tm_app_touch_error(&app);
    tm_mouse_publish_result_t result;
    assert(tm_app_dispatch(&app, now + UINT64_C(8000), &result));
    assert(result.reason == TM_MOUSE_REASON_BUSY);
    assert(!app.touch_release_pending && sink.transport.desired_buttons == 0u);
    tm_app_service_at(&app, now + UINT64_C(12000));
    assert(sink.submitted == 1u); /* The accepted old packet cannot be cancelled. */
    sink.completion = true;
    tm_app_service_at(&app, now + UINT64_C(16000));
    assert(sink.submitted == 2u);
    assert_release(&sink);
}

static void test_release_survives_transport_refusal(bool not_ready)
{
    tm_app_pipeline_t app;
    sink_t sink;
    const uint64_t now = setup_pending_press(&app, &sink, TM_MOUSE_TRANSPORT_USB, false);
    tm_app_touch_error(&app);
    sink.completion = true;
    sink.ready = !not_ready;
    sink.accept = not_ready;
    tm_mouse_publish_result_t result;
    assert(tm_app_dispatch(&app, now + UINT64_C(8000), &result));
    assert(result.reason == (not_ready ? TM_MOUSE_REASON_NOT_READY : TM_MOUSE_REASON_SUBMIT_FAILED));
    assert(!app.touch_release_pending && sink.transport.desired_buttons == 0u);
    sink.ready = sink.accept = true;
    tm_app_service_at(&app, now + UINT64_C(12000));
    assert_release(&sink);
}

static void test_imu_only_fault_preserves_valid_touch(void)
{
    tm_app_pipeline_t app;
    sink_t sink;
    const uint64_t now = setup_pending_press(&app, &sink, TM_MOUSE_TRANSPORT_USB, false);
    tm_app_imu_error(&app);
    sink.completion = true;
    tm_app_service_at(&app, now + UINT64_C(4000));
    assert(app.touch_valid && !app.touch_release_pending);
    assert(sink.submitted == 2u && sink.last.buttons == TM_MOUSE_BUTTON_LEFT);
    assert(sink.last.dx == 0 && sink.last.dy == 0);
    assert(sink.total_dx == 21 && sink.total_dy == -7);
}

static void test_fault_during_handoff_keeps_rearm_gate(void)
{
    tm_app_pipeline_t app;
    sink_t old, next;
    uint64_t now = setup_pending_press(&app, &old, TM_MOUSE_TRANSPORT_USB, false);
    initialize_sink(&next, TM_MOUSE_TRANSPORT_ESPNOW);
    tm_app_touch_error(&app);
    assert(tm_app_request_output_switch(&app, output(&next)));
    old.completion = true;
    tm_app_service_at(&app, now + UINT64_C(4000));
    assert_release(&old);
    old.completion = true;
    tm_app_service_at(&app, now + UINT64_C(8000));
    assert(!app.switch_pending && app.switch_rearm && next.submitted == 0u);
    tm_mouse_publish_result_t result;
    assert(tm_app_dispatch(&app, now + UINT64_C(8000), &result));
    assert(next.offered.kind == TM_MOUSE_REPORT_RELEASE_ALL && next.last.buttons == 0u);
    assert(app.switch_rearm); /* Safety fencing is not a fresh all-up observation. */
    next.completion = true;
    tm_app_service_at(&app, now + UINT64_C(12000));
    now += UINT64_C(12000);
    for (unsigned i = 0; !app.touch_valid && i < 64u; ++i) {
        now += UINT64_C(8000);
        scan(&app, now, false);
    }
    assert(app.touch_valid);
    assert(tm_app_dispatch(&app, now, &result));
    assert(!app.switch_rearm && next.last.buttons == 0u);
}

int main(void)
{
    test_fault_before_busy_completion(TM_MOUSE_TRANSPORT_USB);
    test_fault_before_busy_completion(TM_MOUSE_TRANSPORT_ESPNOW);
    test_requalified_touch_cannot_erase_fault_obligation();
    test_conditioner_rejection_fences_retained_press(false);
    test_conditioner_rejection_fences_retained_press(true);
    test_no_new_acquisition_and_exact_age_boundary();
    test_fault_release_waits_for_busy_completion();
    test_release_survives_transport_refusal(true);
    test_release_survives_transport_refusal(false);
    test_imu_only_fault_preserves_valid_touch();
    test_fault_during_handoff_keeps_rearm_gate();
    return 0;
}
