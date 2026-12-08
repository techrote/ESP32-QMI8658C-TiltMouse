/* Runs real TiltMouse encoding against the pinned faikeow portable core.
 * Synthetic delivery schedules only: no RF, USB stack or physical latency. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>

#include "tiltmouse/espnow_codec.h"
#include "tiltmouse/usb_hid_mouse_report.h"
#include "fnr/platform.h"
#include "fnr/hid.h"
#include "fnr/hid_relative_mouse.h"
#include "fnr/profile_relative_mouse.h"
#include "fnr/radio_auth.h"
#include "fnr/receiver.h"

/* Published FNR-007 interoperability vector; never deployment credentials. */
static const uint8_t public_key[16] = {
    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16
};
static const tm_fnr_auth_context_t sender_auth = {
    .sender_mac = {2, 3, 4, 5, 6, 7},
    .receiver_mac = {10, 11, 12, 13, 14, 15},
    .config_id = UINT64_C(0x123456789abcdef0),
    .generation = 1u,
};
static const fnr_auth_context receiver_auth = {
    .sender = {2, 3, 4, 5, 6, 7},
    .receiver = {10, 11, 12, 13, 14, 15},
    .config_id = UINT64_C(0x123456789abcdef0),
    .generation = 1u,
};
static uint8_t derived_auth_key[32];

static bool sender_hmac(void *context, const uint8_t *key, size_t key_size,
    const uint8_t *message, size_t length, uint8_t digest[32])
{
    (void)context;
    unsigned written = 0;
    return HMAC(EVP_sha256(), key, (int)key_size, message, length,
        digest, &written) != NULL && written == 32u;
}

static bool receiver_hmac(void *context, const uint8_t *message,
    size_t length, uint8_t digest[32])
{
    return sender_hmac(NULL, context, 32u, message, length, digest);
}

static tm_mouse_report_t report(int x, int y, uint32_t buttons)
{
    tm_mouse_report_t value;
    assert(tm_mouse_report_make_current(x, y, buttons, &value));
    return value;
}

static void encode(tm_fnr_sender_t *sender, const tm_mouse_report_t *value,
                   uint8_t wire[44])
{
    size_t size = 0;
    assert(tm_fnr_sender_encode(sender, value, sender_hmac, NULL,
        wire, 44u, &size));
    assert(size == 44u);
}

typedef struct {
    fnr_hid_device hid;
    fnr_relative_mouse_state mouse;
    fnr_hid_profile hid_profile;
    fnr_relative_mouse_profile wire_profile;
    fnr_profile_ops profile_ops;
    fnr_receiver_core core;
    bool ready;
    unsigned reports;
    unsigned motion_reports;
    unsigned neutral_reports;
    int total_x;
    int total_y;
    uint8_t last_buttons;
} fixture_t;

static bool usb_ready(void *context, uint8_t instance)
{
    assert(instance == 0u);
    return ((fixture_t *)context)->ready;
}

static bool usb_send(void *context, uint8_t instance, uint8_t id,
                    const uint8_t *bytes, uint16_t size)
{
    fixture_t *fixture = context;
    assert(instance == 0u && id == 0u && size == 3u);
    assert(bytes[0] <= 3u);
    const int x = (int8_t)bytes[1];
    const int y = (int8_t)bytes[2];
    /* Every scenario generates +1 X per report. A later burst/coalesced replay
     * would violate this independently checked per-report bound. */
    assert(x == 0 || x == 1);
    assert(y >= -1 && y <= 1);
    ++fixture->reports;
    fixture->total_x += x;
    fixture->total_y += y;
    fixture->last_buttons = bytes[0];
    if (x != 0 || y != 0) ++fixture->motion_reports;
    if (bytes[0] == 0u && x == 0 && y == 0) ++fixture->neutral_reports;
    return true;
}

static void service(fixture_t *fixture)
{
    const fnr_hid_status status = fnr_hid_device_service(&fixture->hid,
        usb_ready, usb_send, fixture);
    assert(status == FNR_HID_STATUS_OK || status == FNR_HID_STATUS_NOT_READY);
}

static void usb_event(fixture_t *fixture, fnr_hid_usb_event event)
{
    assert(fnr_hid_device_usb_event(&fixture->hid, event) == FNR_HID_STATUS_OK);
    fnr_receiver_core_usb_state(&fixture->core, fixture->hid.usb_state);
}

static void fixture_init(fixture_t *fixture)
{
    memset(fixture, 0, sizeof(*fixture));
    fixture->ready = true;
    fnr_hid_device_init(&fixture->hid);
    fnr_relative_mouse_init(&fixture->mouse);
    fnr_relative_mouse_make_profile(&fixture->mouse, &fixture->hid_profile);
    assert(fnr_hid_device_register_profile(&fixture->hid, &fixture->hid_profile) ==
        FNR_HID_STATUS_OK);
    assert(fnr_hid_device_select_profile(&fixture->hid, "relative_mouse") ==
        FNR_HID_STATUS_OK);
    fnr_relative_mouse_profile_init(&fixture->wire_profile,
        &fixture->mouse, &fixture->hid);
    fnr_relative_mouse_profile_make_ops(&fixture->wire_profile, &fixture->profile_ops);
    fnr_receiver_config config;
    fnr_receiver_config_default(&config);
    config.peer_enabled = true;
    config.profile_enabled = true;
    memcpy(config.peer_mac, sender_auth.sender_mac, 6u);
    assert(fnr_receiver_core_init(&fixture->core, &config, &fixture->profile_ops));
    usb_event(fixture, FNR_HID_USB_MOUNT);
    service(fixture);
    assert(fixture->neutral_reports == 1u);
}

static fnr_receiver_result deliver(fixture_t *fixture,
                                   const uint8_t wire[44], uint32_t now_ms)
{
    const uint8_t *inner = NULL;
    size_t inner_size = 0;
    assert(fnr_auth_unwrap(&receiver_auth, receiver_hmac, derived_auth_key,
        wire, 44u, &inner, &inner_size));
    assert(inner_size == 22u);
    fnr_datagram datagram;
    assert(fnr_datagram_copy(&datagram, sender_auth.sender_mac,
        inner, inner_size) == FNR_COPY_OK);
    return fnr_receiver_core_accept_datagram(&fixture->core, &datagram, now_ms);
}

static void test_cross_repository_bytes_and_authentication(void)
{
    unsigned comparisons = 0;
    for (int x = -127; x <= 127; ++x) {
        for (int y = -127; y <= 127; ++y) {
            for (unsigned buttons = 0; buttons < 4u; ++buttons) {
                const tm_mouse_report_t value = report(x, y, buttons);
                uint8_t inner[22];
                assert(tm_fnr_platform_mouse_encode(&value, 1u, 0u,
                    inner, sizeof(inner)));
                fnr_relative_mouse_payload decoded;
                assert(fnr_relative_mouse_payload_decode(inner + 18u, 4u,
                    &decoded) == FNR_RELATIVE_MOUSE_PAYLOAD_OK);
                tiltmouse_usb_hid_mouse_report_t usb;
                assert(tiltmouse_usb_hid_mouse_from_logical(&value, &usb));
                const uint8_t *bytes = (const uint8_t *)&usb;
                assert(bytes[0] == decoded.buttons &&
                    (int8_t)bytes[1] == decoded.x && (int8_t)bytes[2] == decoded.y);
                ++comparisons;
            }
        }
    }
    assert(comparisons == 260100u);
    tm_fnr_sender_t sender;
    assert(tm_fnr_sender_init(&sender, &sender_auth, public_key, 1u));
    uint8_t wire[44];
    const tm_mouse_report_t value = report(-5, 7, 3u);
    encode(&sender, &value, wire);
    for (unsigned bit = 0; bit < 352u; ++bit) {
        uint8_t corrupt[44];
        memcpy(corrupt, wire, 44u);
        corrupt[bit / 8u] ^= (uint8_t)(1u << (bit % 8u));
        const uint8_t *inner = NULL;
        size_t inner_size = 0;
        assert(!fnr_auth_unwrap(&receiver_auth, receiver_hmac, derived_auth_key,
            corrupt, 44u, &inner, &inner_size));
        assert(inner == NULL && inner_size == 0u);
    }
    fnr_auth_context wrong = receiver_auth;
    ++wrong.generation;
    const uint8_t *inner = NULL;
    size_t inner_size = 0;
    assert(!fnr_auth_unwrap(&wrong, receiver_hmac, derived_auth_key,
        wire, 44u, &inner, &inner_size));
}

enum { LOSS = 1u, DUPLICATE = 2u, REORDER = 4u, BURST = 8u,
       BACKPRESSURE = 16u, DETACH = 32u, RESTART = 64u, WRAP = 128u };

static void scenario(const char *name, unsigned policy)
{
    fixture_t fixture;
    fixture_init(&fixture);
    tm_fnr_sender_t sender;
    assert(tm_fnr_sender_init(&sender, &sender_auth, public_key, 1u));
    if (policy & WRAP) sender.next_sequence = UINT32_MAX - 10u;
    uint8_t previous[44] = {0};
    uint8_t retired[44] = {0};
    bool have_previous = false;
    unsigned delivered = 0;
    for (unsigned i = 1u; i <= 1000u; ++i) {
        const uint32_t now_ms = i * 8u;
        if (policy & BACKPRESSURE) fixture.ready = i < 200u || i >= 350u;
        if ((policy & DETACH) && i == 200u) usb_event(&fixture, FNR_HID_USB_UNMOUNT);
        if ((policy & DETACH) && i == 350u) {
            usb_event(&fixture, FNR_HID_USB_MOUNT);
            service(&fixture);
        }
        if ((policy & RESTART) && i == 500u) {
            memcpy(retired, previous, sizeof(retired));
            assert(tm_fnr_sender_init(&sender, &sender_auth, public_key, 2u));
            have_previous = false;
        }
        const unsigned buttons = i >= 800u ? 0u : (i / 100u) & 3u;
        const tm_mouse_report_t value = report(1, (i & 1u) ? 1 : -1, buttons);
        uint8_t wire[44];
        encode(&sender, &value, wire);
        const bool lost = ((policy & LOSS) && i % 5u == 0u) ||
            ((policy & BURST) && i >= 300u && i < 400u);
        if (!lost) {
            const fnr_receiver_result accepted = deliver(&fixture, wire, now_ms);
            ++delivered;
            if (accepted == FNR_RECEIVER_SESSION_CHANGE_DEFERRED) {
                /* In the combined fixture sequence zero is itself lost. The
                 * receiver intentionally waits for the old 250 ms freshness
                 * to expire before admitting the new session at sequence >0. */
                assert((policy & (LOSS | RESTART)) == (LOSS | RESTART));
                assert(i > 500u && i < 533u);
                fnr_receiver_core_tick(&fixture.core, now_ms);
                service(&fixture);
                continue;
            }
            assert(accepted == FNR_RECEIVER_ACCEPTED ||
                accepted == FNR_RECEIVER_ACCEPTED_OUTPUT_DROPPED);
            service(&fixture);
            const unsigned reports_before = fixture.reports;
            if ((policy & DUPLICATE) && i % 7u == 0u) {
                assert(deliver(&fixture, wire, now_ms) == FNR_RECEIVER_DUPLICATE);
                service(&fixture);
            }
            if ((policy & REORDER) && have_previous && i % 11u == 0u) {
                assert(deliver(&fixture, previous, now_ms) == FNR_RECEIVER_STALE);
                service(&fixture);
            }
            if ((policy & RESTART) && i == 551u) {
                assert(deliver(&fixture, retired, now_ms) ==
                    FNR_RECEIVER_RETIRED_SESSION);
                service(&fixture);
            }
            assert(fixture.reports == reports_before);
            memcpy(previous, wire, 44u);
            have_previous = true;
        }
        fnr_receiver_core_tick(&fixture.core, now_ms);
        service(&fixture);
    }
    /* Silence and late duplicates cannot keep a held button fresh. */
    const unsigned before_silence = fixture.motion_reports;
    fnr_receiver_core_tick(&fixture.core, 9000u);
    fixture.ready = true;
    service(&fixture);
    assert(fixture.last_buttons == 0u && fixture.motion_reports == before_silence);
    assert(fixture.total_x <= (int)delivered && fixture.total_x >= 0);
    if (policy == 0u || policy == WRAP || policy == (DUPLICATE | REORDER)) {
        assert(fixture.total_x == 1000 && fixture.total_y == 0);
    }
    if (policy == LOSS) assert(fixture.total_x == 800);
    if (policy == BURST) assert(fixture.total_x == 900);
    if (policy == BACKPRESSURE || policy == DETACH) assert(fixture.total_x == 850);
    if (policy == RESTART) assert(fixture.total_x == 999);
    printf("%s,1000,%u,%u,%d,%d,%u,%u,%u,%u,%u,%u\n", name, delivered,
        fixture.motion_reports, fixture.total_x, 1000 - fixture.total_x,
        fixture.core.counters.duplicates, fixture.core.counters.stale,
        fixture.core.counters.freshness_timeouts, fixture.neutral_reports,
        fixture.core.counters.session_change_deferred,
        fixture.core.counters.retired_session_rejects);
}

int main(void)
{
    static const uint8_t domain[] = "FNR-radio-auth-key-v1";
    assert(sender_hmac(NULL, public_key, sizeof(public_key), domain,
        sizeof(domain) - 1u, derived_auth_key));
    test_cross_repository_bytes_and_authentication();
    puts("scenario,generated,received,motion_reports,applied_dx,dropped_dx,"
         "duplicates_rejected,stale_rejected,timeouts,neutral_reports,"
         "deferred_session_packets,retired_session_rejects");
    scenario("healthy", 0u);
    scenario("loss_20_percent", LOSS);
    scenario("duplicate_reorder", DUPLICATE | REORDER);
    scenario("burst_loss_800ms", BURST);
    scenario("usb_backpressure_1200ms", BACKPRESSURE);
    scenario("usb_detach_1200ms", DETACH);
    scenario("sender_restart", RESTART);
    scenario("sequence_wrap", WRAP);
    scenario("combined_faults", LOSS | DUPLICATE | REORDER | BURST | RESTART);
    return 0;
}
