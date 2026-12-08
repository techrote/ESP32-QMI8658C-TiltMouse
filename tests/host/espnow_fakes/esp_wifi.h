#pragma once
#include <stdint.h>
#include "esp_err.h"
typedef struct { int unused; } wifi_init_config_t;
typedef enum { WIFI_IF_STA = 0, WIFI_IF_AP = 1 } wifi_interface_t;
enum { WIFI_STORAGE_RAM, WIFI_MODE_STA, WIFI_SECOND_CHAN_NONE };
enum { ESP_ERR_WIFI_NOT_INIT = 0x3001, ESP_ERR_WIFI_NOT_STARTED = 0x3002 };
#define WIFI_INIT_CONFIG_DEFAULT() ((wifi_init_config_t){0})
esp_err_t esp_wifi_init(const wifi_init_config_t *config);
esp_err_t esp_wifi_set_storage(int storage);
esp_err_t esp_wifi_set_mode(int mode);
esp_err_t esp_wifi_start(void);
esp_err_t esp_wifi_set_channel(uint8_t primary, int secondary);
esp_err_t esp_wifi_get_mac(wifi_interface_t interface, uint8_t mac[6]);
esp_err_t esp_wifi_stop(void);
esp_err_t esp_wifi_deinit(void);
