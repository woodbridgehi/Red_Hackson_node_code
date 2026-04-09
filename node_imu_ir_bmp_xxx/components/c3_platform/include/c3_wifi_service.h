#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"

esp_err_t c3_wifi_service_init(void);
esp_err_t c3_wifi_service_start(void);
esp_err_t c3_wifi_service_wait_connected(TickType_t timeout_ticks);
bool c3_wifi_service_is_connected(void);
esp_err_t c3_wifi_service_get_ip_string(char *buffer, size_t buffer_size);
const char *c3_wifi_service_get_ssid(void);
int c3_wifi_service_get_rssi(void);