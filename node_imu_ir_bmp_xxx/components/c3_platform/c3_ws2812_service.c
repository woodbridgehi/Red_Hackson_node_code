#include "c3_ws2812_service.h"

#include "esp_log.h"
#include "led_strip.h"
#include "sdkconfig.h"

#define C3_WS2812_RMT_RESOLUTION_HZ (10 * 1000 * 1000)

static const char *TAG = "c3_ws2812";
static led_strip_handle_t s_strip;
static bool s_ready;

static uint8_t scale_color(uint8_t value)
{
    return (uint8_t)(((uint32_t)value * (uint32_t)CONFIG_C3_WS2812_BRIGHTNESS) / 255U);
}

bool c3_ws2812_service_is_enabled(void)
{
    return CONFIG_C3_WS2812_ENABLE;
}

bool c3_ws2812_service_is_ready(void)
{
    return s_ready;
}

int c3_ws2812_service_get_gpio(void)
{
    return CONFIG_C3_WS2812_GPIO;
}

size_t c3_ws2812_service_get_count(void)
{
    return CONFIG_C3_WS2812_LED_COUNT;
}

uint8_t c3_ws2812_service_get_brightness(void)
{
    return (uint8_t)CONFIG_C3_WS2812_BRIGHTNESS;
}

esp_err_t c3_ws2812_service_init(void)
{
    led_strip_config_t strip_config = {
        .strip_gpio_num = CONFIG_C3_WS2812_GPIO,
        .max_leds = CONFIG_C3_WS2812_LED_COUNT,
        .led_model = LED_MODEL_WS2812,
        .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB,
        .flags = {
            .invert_out = false,
        },
    };
    led_strip_rmt_config_t rmt_config = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = C3_WS2812_RMT_RESOLUTION_HZ,
        .mem_block_symbols = 0,
        .flags = {
            .with_dma = false,
        },
    };
    esp_err_t err;

    if (!CONFIG_C3_WS2812_ENABLE) {
        return ESP_OK;
    }

    if (s_ready) {
        return ESP_OK;
    }

    err = led_strip_new_rmt_device(&strip_config, &rmt_config, &s_strip);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create WS2812 strip: %s", esp_err_to_name(err));
        return err;
    }

    s_ready = true;
    ESP_LOGI(TAG,
             "WS2812 strip ready on GPIO %d with %d LEDs",
             CONFIG_C3_WS2812_GPIO,
             CONFIG_C3_WS2812_LED_COUNT);
    return c3_ws2812_service_clear();
}

esp_err_t c3_ws2812_service_set_pixel(size_t index, uint8_t red, uint8_t green, uint8_t blue)
{
    if (!CONFIG_C3_WS2812_ENABLE) {
        return ESP_OK;
    }

    if (!s_ready || s_strip == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    if (index >= CONFIG_C3_WS2812_LED_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }

    return led_strip_set_pixel(s_strip,
                               (uint32_t)index,
                               scale_color(red),
                               scale_color(green),
                               scale_color(blue));
}

esp_err_t c3_ws2812_service_fill(uint8_t red, uint8_t green, uint8_t blue)
{
    esp_err_t err;

    if (!CONFIG_C3_WS2812_ENABLE) {
        return ESP_OK;
    }

    if (!s_ready || s_strip == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    for (size_t index = 0; index < CONFIG_C3_WS2812_LED_COUNT; ++index) {
        err = c3_ws2812_service_set_pixel(index, red, green, blue);
        if (err != ESP_OK) {
            return err;
        }
    }

    return ESP_OK;
}

esp_err_t c3_ws2812_service_clear(void)
{
    if (!CONFIG_C3_WS2812_ENABLE) {
        return ESP_OK;
    }

    if (!s_ready || s_strip == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    return led_strip_clear(s_strip);
}

esp_err_t c3_ws2812_service_refresh(void)
{
    if (!CONFIG_C3_WS2812_ENABLE) {
        return ESP_OK;
    }

    if (!s_ready || s_strip == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    return led_strip_refresh(s_strip);
}