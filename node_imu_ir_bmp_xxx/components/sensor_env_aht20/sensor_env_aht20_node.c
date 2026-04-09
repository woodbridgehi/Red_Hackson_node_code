#include "sensor_env_aht20_node.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "c3_i2c_service.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "sdkconfig.h"

#define AHT20_STATUS_BUSY_MASK 0x80
#define AHT20_STATUS_CALIBRATED_MASK 0x08
#define AHT20_TIMEOUT_MS 1000

static const char *TAG = "sensor_env_aht20";
static i2c_master_dev_handle_t s_aht20_dev;

static esp_err_t aht20_read_status(uint8_t *status)
{
    if (status == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (s_aht20_dev == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    return i2c_master_receive(s_aht20_dev, status, sizeof(*status), AHT20_TIMEOUT_MS);
}

static esp_err_t aht20_wait_ready(void)
{
    uint8_t status = 0;
    esp_err_t err;

    for (int attempt = 0; attempt < 20; ++attempt) {
        err = aht20_read_status(&status);
        if (err != ESP_OK) {
            return err;
        }
        if ((status & AHT20_STATUS_BUSY_MASK) == 0) {
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    return ESP_ERR_TIMEOUT;
}

static esp_err_t aht20_ensure_calibrated(void)
{
    uint8_t status = 0;
    const uint8_t soft_reset_cmd[] = { 0xBA };
    const uint8_t init_cmd[] = { 0xBE, 0x08, 0x00 };
    esp_err_t err;

    err = i2c_master_transmit(s_aht20_dev, soft_reset_cmd, sizeof(soft_reset_cmd), AHT20_TIMEOUT_MS);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "AHT20 soft reset failed: %s", esp_err_to_name(err));
    }
    vTaskDelay(pdMS_TO_TICKS(20));

    err = i2c_master_transmit(s_aht20_dev, init_cmd, sizeof(init_cmd), AHT20_TIMEOUT_MS);
    if (err != ESP_OK) {
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(10));

    err = aht20_read_status(&status);
    if (err != ESP_OK) {
        return err;
    }
    if ((status & AHT20_STATUS_CALIBRATED_MASK) != 0) {
        return ESP_OK;
    }

    return aht20_wait_ready();
}

static esp_err_t sensor_env_aht20_init(void)
{
    i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = CONFIG_C3_AHT20_ADDRESS,
        .scl_speed_hz = CONFIG_C3_I2C_CLOCK_HZ,
        .scl_wait_us = 0,
        .flags.disable_ack_check = 0,
    };
    esp_err_t err;

    ESP_ERROR_CHECK(c3_i2c_service_init());
    err = i2c_master_probe(c3_i2c_service_get_bus(), CONFIG_C3_AHT20_ADDRESS, AHT20_TIMEOUT_MS);
    if (err != ESP_OK) {
        ESP_LOGE(TAG,
                 "AHT20 probe failed at address 0x%02x: %s",
                 CONFIG_C3_AHT20_ADDRESS,
                 esp_err_to_name(err));
        return err;
    }

    if (s_aht20_dev == NULL) {
        err = i2c_master_bus_add_device(c3_i2c_service_get_bus(), &dev_config, &s_aht20_dev);
        if (err != ESP_OK) {
            return err;
        }
    }

    vTaskDelay(pdMS_TO_TICKS(40));
    return aht20_ensure_calibrated();
}

static esp_err_t sensor_env_aht20_start(void)
{
    return ESP_OK;
}

static esp_err_t sensor_env_aht20_poll(char *json_buffer, size_t buffer_size)
{
    const uint8_t trigger_cmd[] = { 0xAC, 0x33, 0x00 };
    uint8_t data[7] = { 0 };
    uint32_t humidity_raw;
    uint32_t temperature_raw;
    float humidity_percent;
    float temperature_c;
    int written;
    esp_err_t err;

    if (s_aht20_dev == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    err = i2c_master_transmit(s_aht20_dev, trigger_cmd, sizeof(trigger_cmd), AHT20_TIMEOUT_MS);
    if (err != ESP_OK) {
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(80));
    err = aht20_wait_ready();
    if (err != ESP_OK) {
        return err;
    }
    err = i2c_master_receive(s_aht20_dev, data, sizeof(data), AHT20_TIMEOUT_MS);
    if (err != ESP_OK) {
        return err;
    }

    humidity_raw = ((uint32_t)data[1] << 12) | ((uint32_t)data[2] << 4) | ((uint32_t)data[3] >> 4);
    temperature_raw = (((uint32_t)data[3] & 0x0F) << 16) | ((uint32_t)data[4] << 8) | data[5];

    humidity_percent = ((float)humidity_raw * 100.0f) / 1048576.0f;
    temperature_c = ((float)temperature_raw * 200.0f) / 1048576.0f - 50.0f;

    written = snprintf(json_buffer,
                       buffer_size,
                       "{\"sensor\":\"aht20\",\"temperature_c\":%.2f,\"humidity_percent\":%.2f}",
                       temperature_c,
                       humidity_percent);
    if (written < 0 || (size_t)written >= buffer_size) {
        return ESP_ERR_INVALID_SIZE;
    }

    return ESP_OK;
}

static esp_err_t sensor_env_aht20_handle_command(const char *subject,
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

static const sensor_driver_t s_sensor_env_aht20_driver = {
    .profile_name = "sensor_env_aht20",
    .type_code = "env",
    .init = sensor_env_aht20_init,
    .start = sensor_env_aht20_start,
    .poll = sensor_env_aht20_poll,
    .handle_command = sensor_env_aht20_handle_command,
};

const sensor_driver_t *sensor_env_aht20_node_get_driver(void)
{
    return &s_sensor_env_aht20_driver;
}