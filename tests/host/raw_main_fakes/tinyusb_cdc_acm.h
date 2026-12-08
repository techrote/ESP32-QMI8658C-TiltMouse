#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

typedef enum {
    TINYUSB_CDC_ACM_0 = 0,
} tinyusb_cdcacm_itf_t;

size_t tinyusb_cdcacm_write_queue(
    tinyusb_cdcacm_itf_t itf, const uint8_t *bytes, size_t length);
esp_err_t tinyusb_cdcacm_write_flush(tinyusb_cdcacm_itf_t itf, uint32_t timeout_ticks);
