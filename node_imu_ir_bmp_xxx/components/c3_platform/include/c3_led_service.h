#pragma once

#include <stdbool.h>

#include "esp_err.h"

esp_err_t c3_led_service_init(void);
esp_err_t c3_led_service_set(bool on);
esp_err_t c3_led_service_toggle(void);
bool c3_led_service_get(void);
int c3_led_service_get_gpio(void);