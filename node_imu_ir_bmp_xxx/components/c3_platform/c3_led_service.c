#include "c3_led_service.h"

#include "driver/gpio.h"
#include "sdkconfig.h"

static bool s_led_is_on;

static int led_level_from_state(bool on)
{
    if (CONFIG_C3_STATUS_LED_ACTIVE_HIGH) {
        return on ? 1 : 0;
    }

    return on ? 0 : 1;
}

esp_err_t c3_led_service_init(void)
{
    ESP_ERROR_CHECK(gpio_reset_pin((gpio_num_t)CONFIG_C3_STATUS_LED_GPIO));
    ESP_ERROR_CHECK(gpio_set_direction((gpio_num_t)CONFIG_C3_STATUS_LED_GPIO, GPIO_MODE_OUTPUT));
    return c3_led_service_set(false);
}

esp_err_t c3_led_service_set(bool on)
{
    s_led_is_on = on;
    return gpio_set_level((gpio_num_t)CONFIG_C3_STATUS_LED_GPIO, led_level_from_state(on));
}

esp_err_t c3_led_service_toggle(void)
{
    return c3_led_service_set(!s_led_is_on);
}

bool c3_led_service_get(void)
{
    return s_led_is_on;
}

int c3_led_service_get_gpio(void)
{
    return CONFIG_C3_STATUS_LED_GPIO;
}