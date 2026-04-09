#include "sensor_pir_node.h"

#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "sdkconfig.h"

static esp_err_t sensor_pir_init(void)
{
    ESP_ERROR_CHECK(gpio_reset_pin((gpio_num_t)CONFIG_C3_PIR_GPIO));
    ESP_ERROR_CHECK(gpio_set_direction((gpio_num_t)CONFIG_C3_PIR_GPIO, GPIO_MODE_INPUT));
    return ESP_OK;
}

static esp_err_t sensor_pir_start(void)
{
    return ESP_OK;
}

static esp_err_t sensor_pir_poll(char *json_buffer, size_t buffer_size)
{
    int raw_level = gpio_get_level((gpio_num_t)CONFIG_C3_PIR_GPIO);
    bool motion_detected = CONFIG_C3_PIR_ACTIVE_HIGH ? (raw_level != 0) : (raw_level == 0);
    int written = snprintf(json_buffer,
                           buffer_size,
                           "{\"sensor\":\"pir\",\"motion\":%s,\"gpio\":%d,\"raw_level\":%d}",
                           motion_detected ? "true" : "false",
                           CONFIG_C3_PIR_GPIO,
                           raw_level);

    if (written < 0 || (size_t)written >= buffer_size) {
        return ESP_ERR_INVALID_SIZE;
    }

    return ESP_OK;
}

static esp_err_t sensor_pir_handle_command(const char *subject,
                                           const char *payload,
                                           sensor_command_response_t *response)
{
    (void)subject;
    (void)payload;
    if (response != NULL) {
        memset(response, 0, sizeof(*response));
    }
    return ESP_OK;
}

static const sensor_driver_t s_sensor_pir_driver = {
    .profile_name = "sensor_pir",
    .type_code = "pir",
    .init = sensor_pir_init,
    .start = sensor_pir_start,
    .poll = sensor_pir_poll,
    .handle_command = sensor_pir_handle_command,
};

const sensor_driver_t *sensor_pir_node_get_driver(void)
{
    return &s_sensor_pir_driver;
}