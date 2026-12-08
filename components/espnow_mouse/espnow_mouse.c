#include "tiltmouse/espnow_mouse.h"

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "esp_event.h"
#include "nvs_flash.h"
#include "esp_now.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include "psa/crypto.h"
#include "tiltmouse/espnow_codec.h"
#include "tiltmouse/espnow_health.h"

static tm_fnr_sender_t s_sender;
static tm_mouse_transport_t s_transport;
static tm_espnow_health_t s_health;
static tm_espnow_mouse_config_t s_config;
static uint8_t s_receiver_mac[6];
static atomic_int s_completion; /* 0=pending, 1=MAC success, 2=MAC failure */
static atomic_bool s_accept_completion;
static atomic_uint_fast32_t s_unexpected_callbacks;
static esp_err_t s_last_error;
static bool s_configured;
static bool s_radio_up;
enum {
    TEARDOWN_UNREGISTER = 0,
    TEARDOWN_ESPNOW,
    TEARDOWN_WIFI_STOP,
    TEARDOWN_WIFI_DEINIT,
    TEARDOWN_COMPLETE,
};
static unsigned s_teardown_step = TEARDOWN_COMPLETE;
static bool s_timeout_fence_pending;

static esp_err_t teardown_radio(void);

static void wipe(void *buffer, size_t length)
{
    volatile uint8_t *p = buffer;
    for (size_t i = 0; i < length; ++i) {
        p[i] = 0;
    }
}

static bool valid_receiver_mac(const uint8_t mac[6])
{
    if ((mac[0] & 1u) != 0u) {
        return false;
    }
    uint8_t any = 0;
    for (size_t i = 0; i < 6; ++i) {
        any |= mac[i];
    }
    return any != 0;
}

static bool valid_sender_config(const tm_espnow_mouse_config_t *cfg)
{
    if (cfg == NULL || cfg->channel < 1u || cfg->channel > 14u ||
        cfg->config_id == 0 || cfg->generation == 0 ||
        !valid_receiver_mac(cfg->receiver_mac) ||
        !valid_receiver_mac(cfg->sender_mac)) {
        return false;
    }
    uint8_t any = 0;
    for (size_t i = 0; i < sizeof(cfg->peer_key); ++i) {
        any |= cfg->peer_key[i];
    }
    return any != 0;
}

static bool idf_hmac(void *context, const uint8_t *key, size_t key_size,
                     const uint8_t *message, size_t message_size,
                     uint8_t digest[32])
{
    (void)context;
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attributes, PSA_KEY_TYPE_HMAC);
    psa_set_key_bits(&attributes, key_size * 8u);
    psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&attributes, PSA_ALG_HMAC(PSA_ALG_SHA_256));
    psa_key_id_t key_id = 0;
    const psa_status_t imported =
        psa_import_key(&attributes, key, key_size, &key_id);
    psa_reset_key_attributes(&attributes);
    if (imported != PSA_SUCCESS) {
        return false;
    }
    size_t written = 0;
    const psa_status_t status = psa_mac_compute(
        key_id, PSA_ALG_HMAC(PSA_ALG_SHA_256),
        message, message_size, digest, TM_FNR_SHA256_SIZE, &written);
    (void)psa_destroy_key(key_id);
    return status == PSA_SUCCESS && written == TM_FNR_SHA256_SIZE;
}

static bool radio_ready(void *context)
{
    (void)context;
    return s_configured && s_radio_up && !s_health.recovery_pending &&
           atomic_load(&s_completion) == 0;
}

static bool radio_submit(void *context, const tm_mouse_report_t *report)
{
    (void)context;
    uint8_t wire[TM_FNR_AUTH_PACKET_SIZE] = {0};
    size_t length = 0;
    if (!tm_fnr_sender_encode(&s_sender, report, idf_hmac, NULL,
                              wire, sizeof(wire), &length)) {
        return false;
    }
    /* Successful API submission consumes motion. Callback status is MAC
     * evidence only; receiver-level application ACK is not defined in v1. */
    atomic_store(&s_accept_completion, true);
    const esp_err_t err = esp_now_send(s_receiver_mac, wire, length);
    const bool accepted = err == ESP_OK;
    tm_espnow_health_submit(
        &s_health, accepted, (uint64_t)esp_timer_get_time());
    if (!accepted) {
        atomic_store(&s_accept_completion, false);
        atomic_store(&s_completion, 0);
        s_last_error = err;
    }
    return accepted;
}

static void on_send(const esp_now_send_info_t *info,
                    esp_now_send_status_t status)
{
    if (info == NULL || info->des_addr == NULL ||
        info->ifidx != WIFI_IF_STA ||
        memcmp(info->des_addr, s_receiver_mac, 6u) != 0 ||
        !atomic_exchange(&s_accept_completion, false)) {
        atomic_fetch_add(&s_unexpected_callbacks, 1u);
        return;
    }
    atomic_store(&s_completion, status == ESP_NOW_SEND_SUCCESS ? 1 : 2);
}

static void drain_completion(void)
{
    const int result = atomic_exchange(&s_completion, 0);
    if (result != 0) {
        const bool success = result == 1;
        const uint64_t now_us = (uint64_t)esp_timer_get_time();
        if (!tm_espnow_health_callback(&s_health, success, now_us)) {
            atomic_fetch_add(&s_unexpected_callbacks, 1u);
            return;
        }
        const uint64_t ticket = tm_mouse_transport_pending_ticket(&s_transport);
        if (ticket != 0) {
            (void)tm_mouse_transport_complete(&s_transport, ticket, success);
        }
        if (!success) {
            s_last_error = ESP_FAIL;
        } else {
            s_last_error = ESP_OK;
        }
    }
}

static esp_err_t init_wifi_and_peer(const tm_espnow_mouse_config_t *cfg,
                                    tm_fnr_auth_context_t *auth)
{
    /* A prior partial initialization may itself have failed cleanup. Finish
     * that driver's teardown before allocating another generation, including
     * when the caller retries initial startup rather than normal recovery. */
    esp_err_t err = teardown_radio();
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_flash_init();
    if (err != ESP_OK) {
        return err;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    wifi_init_config_t wifi = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&wifi);
    if (err != ESP_OK) {
        return err;
    }
    s_teardown_step = TEARDOWN_UNREGISTER;
    do {
        err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
        if (err != ESP_OK) break;
        err = esp_wifi_set_mode(WIFI_MODE_STA);
        if (err != ESP_OK) break;
        err = esp_wifi_start();
        if (err != ESP_OK) break;
        err = esp_wifi_set_channel(cfg->channel, WIFI_SECOND_CHAN_NONE);
        if (err != ESP_OK) break;
        err = esp_wifi_get_mac(WIFI_IF_STA, auth->sender_mac);
        if (err != ESP_OK) break;
        if (memcmp(auth->sender_mac, cfg->sender_mac, 6) != 0) {
            err = ESP_ERR_INVALID_STATE;
            break; /* Fail closed if receiver provisioning expects another sender. */
        }
        memcpy(auth->receiver_mac, cfg->receiver_mac, 6);
        auth->config_id = cfg->config_id;
        auth->generation = cfg->generation;

        err = esp_now_init();
        if (err != ESP_OK) break;

        /* Derive a local PMK separate from the over-air LMK. Receiver PMK
         * protects its own local key storage and need not equal this PMK. */
        static const uint8_t pmk_domain[] = "TM-ESP-NOW-PMK-v1";
        uint8_t pmk_digest[32] = {0};
        const bool derived = idf_hmac(
            NULL, cfg->peer_key, 16, pmk_domain,
            sizeof(pmk_domain) - 1, pmk_digest);
        if (!derived) {
            wipe(pmk_digest, sizeof(pmk_digest));
            err = ESP_FAIL;
            break;
        }
        err = esp_now_set_pmk(pmk_digest);
        wipe(pmk_digest, sizeof(pmk_digest));
        if (err != ESP_OK) break;

        esp_now_peer_info_t peer = {0};
        memcpy(peer.peer_addr, cfg->receiver_mac, 6);
        memcpy(peer.lmk, cfg->peer_key, 16);
        peer.channel = cfg->channel;
        peer.ifidx = WIFI_IF_STA;
        peer.encrypt = true;
        err = esp_now_add_peer(&peer);
        wipe(peer.lmk, sizeof(peer.lmk));
        if (err != ESP_OK) break;

        err = esp_now_register_send_cb(on_send);
        if (err == ESP_OK) {
            return ESP_OK;
        }
    } while (false);

    const esp_err_t cleanup = teardown_radio();
    return cleanup == ESP_OK ? err : cleanup;
}


static esp_err_t teardown_radio(void)
{
    atomic_store(&s_accept_completion, false);
    if (s_radio_up) {
        s_teardown_step = TEARDOWN_UNREGISTER;
        s_radio_up = false;
    }
    /* Do not start a new driver generation until the old callback/radio
     * resources are stopped. On an API error the next backoff attempt resumes
     * at that step, rather than ignoring teardown failure and reusing state. */
    while (s_teardown_step != TEARDOWN_COMPLETE) {
        esp_err_t error = ESP_FAIL;
        switch (s_teardown_step) {
        case TEARDOWN_UNREGISTER:
            error = esp_now_unregister_send_cb();
            if (error == ESP_ERR_ESPNOW_NOT_INIT) error = ESP_OK;
            break;
        case TEARDOWN_ESPNOW:
            error = esp_now_deinit();
            if (error == ESP_ERR_ESPNOW_NOT_INIT) error = ESP_OK;
            break;
        case TEARDOWN_WIFI_STOP:
            error = esp_wifi_stop();
            if (error == ESP_ERR_WIFI_NOT_INIT ||
                error == ESP_ERR_WIFI_NOT_STARTED) error = ESP_OK;
            break;
        case TEARDOWN_WIFI_DEINIT:
            error = esp_wifi_deinit();
            if (error == ESP_ERR_WIFI_NOT_INIT) error = ESP_OK;
            break;
        default:
            break;
        }
        if (error != ESP_OK) {
            return error;
        }
        ++s_teardown_step;
    }
    atomic_store(&s_completion, 0);
    return ESP_OK;
}

static bool activate_transport(void)
{
    const tm_mouse_transport_sink_t sink = {
        .ready = radio_ready,
        .submit = radio_submit,
        .context = NULL,
    };
    return tm_mouse_transport_activate(
        &s_transport, TM_MOUSE_TRANSPORT_ESPNOW, sink);
}

static void recover_radio_if_due(void)
{
    if (!s_configured) {
        return;
    }
    const uint64_t now_us = (uint64_t)esp_timer_get_time();
    const bool timed_out = tm_espnow_health_poll(&s_health, now_us);
    if (timed_out) {
        s_timeout_fence_pending = true;
    }
    if (s_timeout_fence_pending) {
        if (!timed_out && !tm_espnow_health_recovery_due(&s_health, now_us)) {
            return;
        }
        /* A callback deadline is not proof of failed delivery. Fence the
         * driver before completing the local ticket as unknown/failed. Its
         * movement stays consumed; recovery publishes only a neutral fence. */
        const esp_err_t fence = teardown_radio();
        if (fence != ESP_OK) {
            s_last_error = fence;
            if (!timed_out) {
                tm_espnow_health_recovery_result(&s_health, false, now_us);
            }
            return;
        }
        const uint64_t ticket = tm_mouse_transport_pending_ticket(&s_transport);
        if (ticket != 0u) {
            (void)tm_mouse_transport_complete(&s_transport, ticket, false);
        }
        s_timeout_fence_pending = false;
        s_last_error = ESP_ERR_TIMEOUT;
    }
    if (!tm_espnow_health_recovery_due(&s_health, now_us)) {
        return;
    }
    if (tm_mouse_transport_pending_ticket(&s_transport) != 0u) {
        return;
    }

    const bool preserve_quiesce = s_transport.quiescing;
    const esp_err_t stopped = teardown_radio();
    if (stopped != ESP_OK) {
        s_last_error = stopped;
        tm_espnow_health_recovery_result(&s_health, false, now_us);
        return;
    }
    tm_fnr_auth_context_t auth = {0};
    const esp_err_t err = init_wifi_and_peer(&s_config, &auth);
    bool success = err == ESP_OK && activate_transport();
    if (success && preserve_quiesce) {
        success = tm_mouse_transport_begin_quiesce(&s_transport);
    }
    s_radio_up = success;
    s_last_error = success ? ESP_OK : (err == ESP_OK ? ESP_FAIL : err);
    tm_espnow_health_recovery_result(&s_health, success, now_us);
}

esp_err_t tm_espnow_mouse_init(const tm_espnow_mouse_config_t *cfg)
{
    if (s_configured) {
        return ESP_ERR_INVALID_STATE;
    }
    if (psa_crypto_init() != PSA_SUCCESS) {
        return ESP_FAIL;
    }
    if (!valid_sender_config(cfg)) {
        return ESP_ERR_INVALID_ARG;
    }
    const tm_espnow_health_config_t health_config =
        tm_espnow_health_default_config();
    if (!tm_espnow_health_init(&s_health, &health_config)) {
        return ESP_FAIL;
    }
    tm_fnr_auth_context_t auth = {0};
    esp_err_t err = init_wifi_and_peer(cfg, &auth);
    if (err != ESP_OK) {
        s_last_error = err;
        return err; /* Fail closed; caller may perform a bounded retry. */
    }

    /* RF-backed ESP random value, fresh nonzero u64 per sender activation. */
    uint64_t session = 0;
    do {
        session = ((uint64_t)esp_random() << 32) | esp_random();
    } while (session == 0);

    if (!tm_fnr_sender_init(&s_sender, &auth, cfg->peer_key, session)) {
        const esp_err_t cleanup = teardown_radio();
        s_last_error = cleanup == ESP_OK ? ESP_ERR_INVALID_ARG : cleanup;
        return s_last_error;
    }
    memcpy(&s_config, cfg, sizeof(s_config));
    memcpy(s_receiver_mac, cfg->receiver_mac, 6);
    atomic_store(&s_completion, 0);
    atomic_store(&s_accept_completion, false);
    atomic_store(&s_unexpected_callbacks, 0u);
    s_configured = true;
    s_radio_up = true;
    s_last_error = ESP_OK;
    if (!activate_transport()) {
        s_configured = false;
        wipe(&s_sender, sizeof(s_sender));
        wipe(&s_config, sizeof(s_config));
        const esp_err_t cleanup = teardown_radio();
        s_last_error = cleanup == ESP_OK ? ESP_FAIL : cleanup;
        return s_last_error;
    }
    return ESP_OK;
}

bool tm_espnow_mouse_initialized(void)
{
    return s_configured && s_radio_up;
}

tm_espnow_mouse_status_t tm_espnow_mouse_status(void)
{
    drain_completion();
    recover_radio_if_due();
    return (tm_espnow_mouse_status_t){
        .configured = s_configured,
        .radio_up = s_radio_up,
        .recovery_pending = s_health.recovery_pending,
        .quiescing = s_transport.quiescing,
        .quiesced = tm_mouse_transport_is_quiesced(&s_transport),
        .session = s_sender.session,
        .next_sequence = s_sender.next_sequence,
        .consecutive_failures = s_health.consecutive_failures,
        .send_attempts = s_health.send_attempts,
        .immediate_failures = s_health.immediate_failures,
        .callback_successes = s_health.callback_successes,
        .callback_failures = s_health.callback_failures,
        .callback_timeouts = s_health.callback_timeouts,
        .unexpected_callbacks = (uint32_t)atomic_load(&s_unexpected_callbacks),
        .awaiting_callback = s_health.awaiting_callback,
        .recovery_attempts = s_health.recovery_attempts,
        .recovery_successes = s_health.recovery_successes,
        .recovery_failures = s_health.recovery_failures,
        .next_recovery_us = s_health.next_recovery_us,
        .last_error = s_last_error,
    };
}

bool tm_espnow_mouse_begin_quiesce(void)
{
    drain_completion();
    return tm_mouse_transport_begin_quiesce(&s_transport);
}

bool tm_espnow_mouse_is_quiesced(void)
{
    drain_completion();
    recover_radio_if_due();
    return tm_mouse_transport_is_quiesced(&s_transport);
}

tm_mouse_publish_result_t tm_espnow_mouse_publish(
    const tm_mouse_report_t *report, uint64_t now_us, uint64_t deadline_us)
{
    drain_completion();
    recover_radio_if_due();
    return tm_mouse_transport_publish(
        &s_transport, TM_MOUSE_TRANSPORT_ESPNOW,
        report, now_us, deadline_us);
}

tm_mouse_publish_result_t tm_espnow_mouse_service(void)
{
    drain_completion();
    recover_radio_if_due();
    return tm_mouse_transport_service(
        &s_transport, TM_MOUSE_TRANSPORT_ESPNOW);
}
