#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

esp_err_t c3_ws2812_service_init(void);
bool c3_ws2812_service_is_enabled(void);
bool c3_ws2812_service_is_ready(void);
int c3_ws2812_service_get_gpio(void);
size_t c3_ws2812_service_get_count(void);
uint8_t c3_ws2812_service_get_brightness(void);
esp_err_t c3_ws2812_service_set_pixel(size_t index, uint8_t red, uint8_t green, uint8_t blue);
esp_err_t c3_ws2812_service_fill(uint8_t red, uint8_t green, uint8_t blue);
esp_err_t c3_ws2812_service_clear(void);
esp_err_t c3_ws2812_service_refresh(void);