#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

esp_err_t c3_ws2812_apps_init(void);
esp_err_t c3_ws2812_apps_apply_effect(const char *effect_name);
bool c3_ws2812_apps_is_running(void);
const char *c3_ws2812_apps_get_active_effect_name(void);
uint16_t c3_ws2812_apps_get_active_speed_ms(void);
uint8_t c3_ws2812_apps_get_active_brightness(void);
uint16_t c3_ws2812_apps_get_active_hue(void);
esp_err_t c3_ws2812_apps_handle_command(const char *subject,
                                        const char *payload,
                                        bool *handled,
                                        char *response_json,
                                        size_t response_json_size);