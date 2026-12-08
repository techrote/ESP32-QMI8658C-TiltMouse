#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

#include "tiltmouse/mouse_report.h"
#include "tiltmouse/mouse_transport.h"

typedef struct {
    tm_mouse_report_t last;
    unsigned submitted;
} fake_sink_t;

static bool ready(void *context)
{
    (void)context;
    return true;
}

static bool submit(void *context, const tm_mouse_report_t *report)
{
    fake_sink_t *sink = context;
    sink->last = *report;
    ++sink->submitted;
    return true;
}

static tm_mouse_report_t current(int x, int y, uint32_t buttons)
{
    tm_mouse_report_t report;
    assert(tm_mouse_report_make_current(x, y, buttons, &report));
    return report;
}

static void complete(tm_mouse_transport_t *transport, bool success)
{
    const uint64_t ticket = tm_mouse_transport_pending_ticket(transport);
    assert(ticket != 0u);
    assert(tm_mouse_transport_complete(transport, ticket, success));
}

static void test_first_packet_is_neutral_even_without_held_buttons(void)
{
    for (unsigned owner = TM_MOUSE_TRANSPORT_USB;
         owner <= TM_MOUSE_TRANSPORT_ESPNOW; ++owner) {
        fake_sink_t sink = {0};
        tm_mouse_transport_t transport = {0};
        assert(tm_mouse_transport_activate(&transport,
            (tm_mouse_transport_id_t)owner,
            (tm_mouse_transport_sink_t){ready, submit, &sink}));
        tm_mouse_report_t report = current(47, -23, 0u);
        const tm_mouse_publish_result_t first = tm_mouse_transport_publish(
            &transport, (tm_mouse_transport_id_t)owner, &report, 10u, 20u);
        assert(first.motion == TM_MOUSE_MOTION_DROPPED);
        assert(first.reason == TM_MOUSE_REASON_RELEASE_FIRST);
        assert(sink.submitted == 1u);
        assert(sink.last.dx == 0 && sink.last.dy == 0 && sink.last.buttons == 0u);

        /* A failed fence does not expose the first fresh movement either. */
        complete(&transport, false);
        const tm_mouse_publish_result_t retry = tm_mouse_transport_publish(
            &transport, (tm_mouse_transport_id_t)owner, &report, 11u, 20u);
        assert(retry.motion == TM_MOUSE_MOTION_DROPPED);
        assert(sink.last.dx == 0 && sink.last.dy == 0 && sink.last.buttons == 0u);
        complete(&transport, true);

        report = current(3, -2, 0u);
        const tm_mouse_publish_result_t fresh = tm_mouse_transport_publish(
            &transport, (tm_mouse_transport_id_t)owner, &report, 12u, 20u);
        assert(fresh.motion == TM_MOUSE_MOTION_ACCEPTED);
        assert(sink.last.dx == 3 && sink.last.dy == -2);
        complete(&transport, true);
        (void)tm_mouse_transport_service(&transport, (tm_mouse_transport_id_t)owner);
        assert(sink.submitted == 3u); /* Failed/cancelled motion was not queued. */
    }
}

static void test_fault_fence_cannot_be_replaced_by_fresh_motion(void)
{
    fake_sink_t sink = {0};
    tm_mouse_transport_t transport = {0};
    assert(tm_mouse_transport_activate(&transport, TM_MOUSE_TRANSPORT_USB,
        (tm_mouse_transport_sink_t){ready, submit, &sink}));
    (void)tm_mouse_transport_service(&transport, TM_MOUSE_TRANSPORT_USB);
    complete(&transport, true);
    tm_mouse_report_t report = current(8, 1, TM_MOUSE_BUTTON_LEFT);
    (void)tm_mouse_transport_publish(&transport, TM_MOUSE_TRANSPORT_USB,
        &report, 10u, 20u);

    tm_mouse_report_t invalid = {0};
    (void)tm_mouse_transport_publish(&transport, TM_MOUSE_TRANSPORT_USB,
        &invalid, 11u, 20u);
    complete(&transport, true); /* Completion belongs to pre-fault work. */
    report = current(9, 2, 0u);
    const tm_mouse_publish_result_t result = tm_mouse_transport_publish(
        &transport, TM_MOUSE_TRANSPORT_USB, &report, 12u, 20u);
    assert(result.motion == TM_MOUSE_MOTION_DROPPED);
    assert(sink.last.buttons == 0u && sink.last.dx == 0 && sink.last.dy == 0);
    complete(&transport, true);
    (void)tm_mouse_transport_service(&transport, TM_MOUSE_TRANSPORT_USB);
    assert(sink.submitted == 3u);
}

int main(void)
{
    test_first_packet_is_neutral_even_without_held_buttons();
    test_fault_fence_cannot_be_replaced_by_fresh_motion();
    return 0;
}
