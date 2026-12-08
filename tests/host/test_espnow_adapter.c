#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>

#include "esp_now.h"
#include "esp_timer.h"
#include "psa/crypto.h"
#include "tiltmouse/espnow_mouse.h"

/* Public FNR interoperability fixture only. No deployment credentials. */
static const tm_espnow_mouse_config_t config = {
    .sender_mac = {2, 3, 4, 5, 6, 7},
    .receiver_mac = {10, 11, 12, 13, 14, 15},
    .peer_key = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16},
    .channel = 6,
    .config_id = UINT64_C(0x123456789abcdef0),
    .generation = 1u,
};

static struct {
    uint64_t now_us;
    unsigned radio_starts;
    unsigned radio_stops;
    unsigned send_calls;
    unsigned successful_sends;
    esp_err_t submit_result;
    esp_err_t init_result;
    esp_err_t peer_result;
    bool fail_cleanup_on_peer_failure;
    esp_err_t unregister_result;
    esp_err_t espnow_deinit_result;
    esp_err_t wifi_stop_result;
    esp_err_t wifi_deinit_result;
    esp_now_send_cb_t callback;
    uint8_t last[44];
    uint8_t key[32];
    size_t key_size;
    bool key_active;
} fake;

esp_err_t nvs_flash_init(void) { return ESP_OK; }
esp_err_t esp_event_loop_create_default(void) { return ESP_OK; }
esp_err_t esp_wifi_init(const wifi_init_config_t *unused)
{ (void)unused; return fake.init_result; }
esp_err_t esp_wifi_set_storage(int value)
{ assert(value == WIFI_STORAGE_RAM); return ESP_OK; }
esp_err_t esp_wifi_set_mode(int value)
{ assert(value == WIFI_MODE_STA); return ESP_OK; }
esp_err_t esp_wifi_start(void) { ++fake.radio_starts; return ESP_OK; }
esp_err_t esp_wifi_set_channel(uint8_t primary, int secondary)
{ assert(primary == 6u && secondary == WIFI_SECOND_CHAN_NONE); return ESP_OK; }
esp_err_t esp_wifi_get_mac(wifi_interface_t interface, uint8_t mac[6])
{ assert(interface == WIFI_IF_STA); memcpy(mac, config.sender_mac, 6u); return ESP_OK; }
esp_err_t esp_wifi_stop(void)
{ ++fake.radio_stops; return fake.wifi_stop_result; }
esp_err_t esp_wifi_deinit(void) { return fake.wifi_deinit_result; }
esp_err_t esp_now_init(void) { return ESP_OK; }
esp_err_t esp_now_deinit(void) { return fake.espnow_deinit_result; }
esp_err_t esp_now_set_pmk(const uint8_t *pmk)
{ assert(pmk != NULL); return ESP_OK; }
esp_err_t esp_now_add_peer(const esp_now_peer_info_t *peer)
{
    assert(peer->encrypt && peer->ifidx == WIFI_IF_STA && peer->channel == 6u);
    assert(memcmp(peer->lmk, config.peer_key, 16u) == 0);
    assert(memcmp(peer->peer_addr, config.receiver_mac, 6u) == 0);
    if (fake.peer_result != ESP_OK && fake.fail_cleanup_on_peer_failure) {
        fake.wifi_stop_result = ESP_FAIL;
    }
    return fake.peer_result;
}
esp_err_t esp_now_register_send_cb(esp_now_send_cb_t callback)
{ fake.callback = callback; return ESP_OK; }
esp_err_t esp_now_unregister_send_cb(void)
{
    if (fake.unregister_result != ESP_OK) return fake.unregister_result;
    fake.callback = NULL;
    return ESP_OK;
}
esp_err_t esp_now_send(const uint8_t *peer, const uint8_t *data, size_t length)
{
    assert(memcmp(peer, config.receiver_mac, 6u) == 0);
    assert(length == 44u && memcmp(data, "FNA1", 4u) == 0);
    ++fake.send_calls;
    if (fake.submit_result == ESP_OK) {
        memcpy(fake.last, data, length);
        ++fake.successful_sends;
    }
    return fake.submit_result;
}
int64_t esp_timer_get_time(void) { return (int64_t)fake.now_us; }
uint32_t esp_random(void) { return UINT32_C(0x44556677); }

psa_status_t psa_crypto_init(void) { return PSA_SUCCESS; }
psa_status_t psa_import_key(const psa_key_attributes_t *attributes,
    const uint8_t *key, size_t key_size, psa_key_id_t *id)
{
    (void)attributes;
    assert(!fake.key_active && key_size <= sizeof(fake.key));
    memcpy(fake.key, key, key_size);
    fake.key_size = key_size;
    fake.key_active = true;
    *id = 1u;
    return PSA_SUCCESS;
}
psa_status_t psa_mac_compute(psa_key_id_t id, unsigned algorithm,
    const uint8_t *message, size_t size, uint8_t *digest, size_t capacity,
    size_t *written)
{
    (void)algorithm;
    assert(id == 1u && fake.key_active && capacity >= 32u);
    unsigned length = 0;
    assert(HMAC(EVP_sha256(), fake.key, (int)fake.key_size,
        message, size, digest, &length) != NULL);
    *written = length;
    return PSA_SUCCESS;
}
psa_status_t psa_destroy_key(psa_key_id_t id)
{
    assert(id == 1u && fake.key_active);
    memset(fake.key, 0, sizeof(fake.key));
    fake.key_active = false;
    return PSA_SUCCESS;
}

static void callback(bool success)
{
    assert(fake.callback != NULL);
    const esp_now_send_info_t info = {
        .des_addr = (uint8_t *)config.receiver_mac,
        .src_addr = (uint8_t *)config.sender_mac,
        .ifidx = WIFI_IF_STA,
    };
    fake.callback(&info, success ? ESP_NOW_SEND_SUCCESS : ESP_NOW_SEND_FAIL);
}

static tm_mouse_report_t current(int x, int y, uint32_t buttons)
{
    tm_mouse_report_t report;
    assert(tm_mouse_report_make_current(x, y, buttons, &report));
    return report;
}

static void test_callback_timeout(void)
{
    const tm_espnow_mouse_status_t established = tm_espnow_mouse_status();
    assert(established.radio_up && established.callback_successes == 1u);
    const tm_mouse_report_t move = current(37, -11, TM_MOUSE_BUTTON_LEFT);
    assert(tm_espnow_mouse_publish(&move, fake.now_us, 0u).motion ==
        TM_MOUSE_MOTION_ACCEPTED);
    const unsigned before = fake.send_calls;
    fake.now_us += UINT64_C(99999);
    assert(!tm_espnow_mouse_status().recovery_pending);
    const esp_now_send_cb_t retired_callback = fake.callback;
    ++fake.now_us;
    const tm_espnow_mouse_status_t timed_out = tm_espnow_mouse_status();
    /* Missing MAC completion must not leave the sender BUSY forever. */
    assert(timed_out.recovery_pending && !timed_out.radio_up);
    assert(timed_out.callback_timeouts == 1u && !timed_out.awaiting_callback);
    assert(timed_out.last_error == ESP_ERR_TIMEOUT);
    assert(fake.send_calls == before);
    assert(fake.radio_stops == 1u && fake.callback == NULL);

    /* Rapid input during the backoff is terminal, including a complete short
     * press/release. Only current full-state may be repaired on the far side. */
    for (unsigned i = 0; i < 100u; ++i) {
        const tm_mouse_report_t busy = current(5, -2, i & TM_MOUSE_BUTTON_ALL);
        assert(tm_espnow_mouse_publish(&busy, fake.now_us, 0u).motion ==
            TM_MOUSE_MOTION_DROPPED);
    }
    assert(fake.send_calls == before);
    const esp_now_send_info_t old_info = {
        .des_addr = (uint8_t *)config.receiver_mac,
        .src_addr = (uint8_t *)config.sender_mac,
        .ifidx = WIFI_IF_STA,
    };
    retired_callback(&old_info, ESP_NOW_SEND_SUCCESS);
    assert(tm_espnow_mouse_status().recovery_pending);
    fake.now_us = timed_out.next_recovery_us - 1u;
    assert(tm_espnow_mouse_status().recovery_attempts == 0u);
    ++fake.now_us;
    const tm_espnow_mouse_status_t recovered = tm_espnow_mouse_status();
    assert(recovered.radio_up && !recovered.recovery_pending);
    assert(recovered.recovery_attempts == 1u && recovered.recovery_successes == 1u);
    assert(recovered.session == established.session);
    assert(recovered.next_sequence == timed_out.next_sequence);
    assert(recovered.unexpected_callbacks == 1u);

    /* A direct publication before service must still establish a strictly
     * zero-motion all-up packet after reinitialization. */
    const tm_mouse_report_t no_buttons = current(19, 4, 0u);
    assert(tm_espnow_mouse_publish(&no_buttons, fake.now_us, 0u).motion ==
        TM_MOUSE_MOTION_DROPPED);
    assert(fake.last[25] == 0 && fake.last[26] == 0 && fake.last[27] == 0);
    callback(true);
    (void)tm_espnow_mouse_status();
    assert(tm_espnow_mouse_publish(&no_buttons, fake.now_us, 0u).motion ==
        TM_MOUSE_MOTION_ACCEPTED);
    assert(fake.last[26] == 19u && fake.last[27] == 4u);
    callback(true);
    (void)tm_espnow_mouse_status();

    const tm_espnow_mouse_status_t before_duplicate = tm_espnow_mouse_status();
    assert(tm_espnow_mouse_publish(&move, fake.now_us, 0u).motion ==
        TM_MOUSE_MOTION_ACCEPTED);
    callback(true);
    callback(false); /* Conversely, duplicate failure cannot erase success. */
    const tm_espnow_mouse_status_t succeeded = tm_espnow_mouse_status();
    assert(succeeded.callback_successes == before_duplicate.callback_successes + 1u);
    assert(succeeded.callback_failures == before_duplicate.callback_failures);
}

static void test_callback_validation_and_first_outcome(void)
{
    const tm_mouse_report_t move = current(7, 3, TM_MOUSE_BUTTON_RIGHT);
    assert(tm_espnow_mouse_publish(&move, fake.now_us, 0u).motion ==
        TM_MOUSE_MOTION_ACCEPTED);
    tm_espnow_mouse_status_t before = tm_espnow_mouse_status();
    const uint8_t wrong_mac[6] = {2, 2, 2, 2, 2, 2};
    esp_now_send_info_t info = {
        .des_addr = (uint8_t *)wrong_mac,
        .ifidx = WIFI_IF_STA,
    };
    fake.callback(NULL, ESP_NOW_SEND_SUCCESS);
    fake.callback(&info, ESP_NOW_SEND_SUCCESS);
    info.des_addr = (uint8_t *)config.receiver_mac;
    info.ifidx = WIFI_IF_AP;
    fake.callback(&info, ESP_NOW_SEND_SUCCESS);
    tm_espnow_mouse_status_t pending = tm_espnow_mouse_status();
    assert(pending.awaiting_callback);
    assert(pending.callback_successes == before.callback_successes);
    assert(pending.unexpected_callbacks == before.unexpected_callbacks + 3u);

    callback(false);
    callback(true); /* A duplicate success may not erase the earlier failure. */
    const tm_espnow_mouse_status_t failed = tm_espnow_mouse_status();
    assert(failed.callback_failures == before.callback_failures + 1u);
    assert(failed.callback_successes == before.callback_successes);
    assert(failed.unexpected_callbacks == before.unexpected_callbacks + 4u);
    (void)tm_espnow_mouse_service();
    assert(fake.last[26] == 0u && fake.last[27] == 0u);
    callback(true);
    (void)tm_espnow_mouse_status();
}

static void test_api_failure_and_recovery_backoff(void)
{
    tm_espnow_mouse_status_t before = tm_espnow_mouse_status();
    fake.submit_result = ESP_FAIL;
    const tm_mouse_report_t move = current(-33, 21, TM_MOUSE_BUTTON_ALL);
    for (unsigned i = 0; i < 3u; ++i) {
        assert(tm_espnow_mouse_publish(&move, fake.now_us, 0u).motion ==
            TM_MOUSE_MOTION_DROPPED);
    }
    tm_espnow_mouse_status_t failed = tm_espnow_mouse_status();
    assert(failed.recovery_pending && !failed.awaiting_callback);
    assert(failed.immediate_failures == before.immediate_failures + 3u);
    assert(failed.next_sequence == before.next_sequence + 3u);
    fake.submit_result = ESP_OK;
    fake.init_result = ESP_FAIL;
    fake.now_us = failed.next_recovery_us;
    (void)tm_espnow_mouse_service();
    failed = tm_espnow_mouse_status();
    assert(!failed.radio_up && failed.recovery_pending);
    assert(failed.recovery_failures == before.recovery_failures + 1u);
    const unsigned attempts = failed.recovery_attempts;
    for (unsigned i = 0; i < 20u; ++i) (void)tm_espnow_mouse_status();
    assert(tm_espnow_mouse_status().recovery_attempts == attempts);
    fake.now_us = failed.next_recovery_us;
    (void)tm_espnow_mouse_status();
    failed = tm_espnow_mouse_status();
    assert(failed.recovery_failures == before.recovery_failures + 2u);
    fake.init_result = ESP_OK;
    fake.now_us = failed.next_recovery_us;
    (void)tm_espnow_mouse_service();
    const tm_espnow_mouse_status_t recovered = tm_espnow_mouse_status();
    assert(recovered.radio_up && recovered.session == before.session);
    assert(fake.last[25] == 0 && fake.last[26] == 0 && fake.last[27] == 0);
    callback(true);
    (void)tm_espnow_mouse_status();
}

static void test_teardown_failure_and_quiesce(unsigned stage)
{
    const tm_mouse_report_t move = current(-17, -9, TM_MOUSE_BUTTON_LEFT);
    assert(tm_espnow_mouse_publish(&move, fake.now_us, 0u).motion ==
        TM_MOUSE_MOTION_ACCEPTED);
    if (stage == 3u) {
        assert(tm_espnow_mouse_begin_quiesce());
        assert(!tm_espnow_mouse_is_quiesced());
    }
    const unsigned starts = fake.radio_starts;
    const unsigned sends = fake.send_calls;
    esp_err_t *failure[] = {&fake.unregister_result, &fake.espnow_deinit_result,
        &fake.wifi_stop_result, &fake.wifi_deinit_result};
    const esp_now_send_cb_t retired_callback = fake.callback;
    *failure[stage] = ESP_FAIL;
    fake.now_us += UINT64_C(100000);
    tm_espnow_mouse_status_t failed = tm_espnow_mouse_status();
    assert(!failed.radio_up && failed.recovery_pending);
    assert(failed.quiescing == (stage == 3u));
    assert(fake.radio_starts == starts);
    const esp_now_send_info_t old_info = {
        .des_addr = (uint8_t *)config.receiver_mac,
        .ifidx = WIFI_IF_STA,
    };
    retired_callback(&old_info, ESP_NOW_SEND_SUCCESS);
    assert(tm_espnow_mouse_status().recovery_pending);
    fake.now_us = failed.next_recovery_us;
    (void)tm_espnow_mouse_service();
    failed = tm_espnow_mouse_status();
    assert(fake.radio_starts == starts && fake.send_calls == sends);
    *failure[stage] = ESP_OK;
    fake.now_us = failed.next_recovery_us;
    (void)tm_espnow_mouse_service();
    const tm_espnow_mouse_status_t recovered = tm_espnow_mouse_status();
    assert(recovered.radio_up && !recovered.quiesced);
    assert(recovered.quiescing == (stage == 3u));
    assert(fake.last[25] == 0 && fake.last[26] == 0 && fake.last[27] == 0);
    callback(true);
    assert(tm_espnow_mouse_is_quiesced() == (stage == 3u));
    if (stage == 3u) {
        assert(tm_espnow_mouse_publish(&move, fake.now_us, 0u).reason ==
            TM_MOUSE_REASON_INACTIVE);
    }
}

static void test_partial_initialization_cleanup_failure(void)
{
    const tm_mouse_report_t move = current(6, -3, 0u);
    fake.submit_result = ESP_FAIL;
    for (unsigned i = 0; i < 3u; ++i) {
        assert(tm_espnow_mouse_publish(&move, fake.now_us, 0u).motion ==
            TM_MOUSE_MOTION_DROPPED);
    }
    tm_espnow_mouse_status_t failed = tm_espnow_mouse_status();
    assert(failed.recovery_pending);
    const unsigned starts = fake.radio_starts;
    const unsigned sends = fake.send_calls;
    fake.submit_result = ESP_OK;
    fake.peer_result = ESP_FAIL;
    fake.fail_cleanup_on_peer_failure = true;
    fake.now_us = failed.next_recovery_us;
    (void)tm_espnow_mouse_service();
    failed = tm_espnow_mouse_status();
    assert(!failed.radio_up && failed.recovery_pending);
    assert(fake.radio_starts == starts + 1u);
    assert(fake.send_calls == sends);

    /* The new driver failed after starting, then its cleanup failed. A later
     * attempt must finish that cleanup before starting any other driver. */
    fake.peer_result = ESP_OK;
    fake.fail_cleanup_on_peer_failure = false;
    fake.now_us = failed.next_recovery_us;
    (void)tm_espnow_mouse_service();
    failed = tm_espnow_mouse_status();
    assert(!failed.radio_up && failed.recovery_pending);
    assert(fake.radio_starts == starts + 1u);
    assert(fake.send_calls == sends);

    fake.wifi_stop_result = ESP_OK;
    fake.now_us = failed.next_recovery_us;
    (void)tm_espnow_mouse_service();
    assert(tm_espnow_mouse_status().radio_up);
    assert(fake.radio_starts == starts + 2u);
    assert(fake.last[25] == 0 && fake.last[26] == 0 && fake.last[27] == 0);
    callback(true);
    (void)tm_espnow_mouse_status();
}

static void test_startup_cleanup_failure(void)
{
    fake.peer_result = ESP_FAIL;
    fake.fail_cleanup_on_peer_failure = true;
    assert(tm_espnow_mouse_init(&config) != ESP_OK);
    assert(!tm_espnow_mouse_initialized());
    assert(fake.radio_starts == 1u && fake.send_calls == 0u);
    fake.peer_result = ESP_OK;
    fake.fail_cleanup_on_peer_failure = false;
    assert(tm_espnow_mouse_init(&config) != ESP_OK);
    assert(fake.radio_starts == 1u && fake.send_calls == 0u);
    fake.wifi_stop_result = ESP_OK;
    assert(tm_espnow_mouse_init(&config) == ESP_OK);
    assert(fake.radio_starts == 2u);
    (void)tm_espnow_mouse_service();
    assert(fake.last[25] == 0 && fake.last[26] == 0 && fake.last[27] == 0);
    callback(true);
    (void)tm_espnow_mouse_status();
}

static void negative_driver_contract_witness(void)
{
    (void)tm_espnow_mouse_status();
    const tm_mouse_report_t move = current(1, 0, 0u);
    assert(tm_espnow_mouse_publish(&move, fake.now_us, 0u).motion ==
        TM_MOUSE_MOTION_ACCEPTED);
    const esp_now_send_cb_t retired_callback = fake.callback;
    fake.now_us += UINT64_C(100000);
    const tm_espnow_mouse_status_t timeout = tm_espnow_mouse_status();
    fake.now_us = timeout.next_recovery_us;
    (void)tm_espnow_mouse_service();
    callback(true);
    (void)tm_espnow_mouse_status();
    assert(tm_espnow_mouse_publish(&move, fake.now_us, 0u).motion ==
        TM_MOUSE_MOTION_ACCEPTED);
    const tm_espnow_mouse_status_t pending = tm_espnow_mouse_status();
    assert(pending.awaiting_callback);
    /* Deliberately violate IDF's contract that deinit stops the callback task.
     * No application cookie identifies this as the old physical transfer. */
    const esp_now_send_info_t old_info = {
        .des_addr = (uint8_t *)config.receiver_mac,
        .ifidx = WIFI_IF_STA,
    };
    retired_callback(&old_info, ESP_NOW_SEND_SUCCESS);
    const tm_espnow_mouse_status_t observed = tm_espnow_mouse_status();
    assert(!observed.awaiting_callback);
    assert(observed.callback_successes == pending.callback_successes + 1u);
    puts("KNOWN LIMIT: a callback injected after successful full Wi-Fi task "
         "teardown is indistinguishable without a driver-supplied send cookie");
}

int main(int argc, char **argv)
{
    fake.now_us = 1000u;
    tm_espnow_mouse_config_t invalid = config;
    memset(invalid.peer_key, 0, sizeof(invalid.peer_key));
    assert(tm_espnow_mouse_init(&invalid) == ESP_ERR_INVALID_ARG);
    assert(fake.radio_starts == 0u);
    if (argc == 2 && strcmp(argv[1], "--startup-cleanup") == 0) {
        test_startup_cleanup_failure();
        return 0;
    }
    assert(tm_espnow_mouse_init(&config) == ESP_OK);
    (void)tm_espnow_mouse_service();
    callback(true);
    if (argc == 2 && strcmp(argv[1], "--violate-driver-quiescence") == 0) {
        negative_driver_contract_witness();
        return 0;
    }
    assert(argc == 1);
    test_callback_timeout();
    test_callback_validation_and_first_outcome();
    test_api_failure_and_recovery_backoff();
    test_partial_initialization_cleanup_failure();
    for (unsigned stage = 0u; stage < 4u; ++stage) {
        test_teardown_failure_and_quiesce(stage);
    }
    return 0;
}
