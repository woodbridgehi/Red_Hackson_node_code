#include "sensor_imu_mpu6050_node.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "c3_i2c_service.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#define MPU6050_TIMEOUT_MS 1000
#define MPU6050_WHO_AM_I_REG 0x75
#define MPU6050_PWR_MGMT_1_REG 0x6B
#define MPU6050_SMPLRT_DIV_REG 0x19
#define MPU6050_CONFIG_REG 0x1A
#define MPU6050_GYRO_CONFIG_REG 0x1B
#define MPU6050_ACCEL_CONFIG_REG 0x1C
#define MPU6050_SENSOR_DATA_REG 0x3B
#define MPU6050_WHO_AM_I_VALUE 0x68
#define MPU6050_ACCEL_LSB_PER_G 16384.0f
#define MPU6050_GYRO_LSB_PER_DPS 131.0f
#define MPU6050_STANDARD_GRAVITY 9.80665f
#define MPU6050_DEG_TO_RAD (3.14159265358979323846f / 180.0f)
#define MPU6050_RAD_TO_DEG (180.0f / 3.14159265358979323846f)

static const char *TAG = "sensor_imu_mpu6050";
static i2c_master_dev_handle_t s_mpu6050_dev;

static esp_err_t mpu6050_write_register(uint8_t reg_addr, uint8_t value)
{
    uint8_t buffer[2] = { reg_addr, value };

    if (s_mpu6050_dev == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    return i2c_master_transmit(s_mpu6050_dev, buffer, sizeof(buffer), MPU6050_TIMEOUT_MS);
}

static esp_err_t mpu6050_read_registers(uint8_t reg_addr, uint8_t *data, size_t data_len)
{
    if (s_mpu6050_dev == NULL || data == NULL || data_len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    return i2c_master_transmit_receive(s_mpu6050_dev,
                                       &reg_addr,
                                       sizeof(reg_addr),
                                       data,
                                       data_len,
                                       MPU6050_TIMEOUT_MS);
}

static int16_t combine_bytes(uint8_t high, uint8_t low)
{
    return (int16_t)((high << 8) | low);
}

static esp_err_t sensor_imu_mpu6050_init(void)
{
    i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = CONFIG_C3_MPU6050_ADDRESS,
        .scl_speed_hz = CONFIG_C3_I2C_CLOCK_HZ,
        .scl_wait_us = 0,
        .flags.disable_ack_check = 0,
    };
    uint8_t who_am_i = 0;
    esp_err_t err;

    ESP_ERROR_CHECK(c3_i2c_service_init());
    err = i2c_master_probe(c3_i2c_service_get_bus(), CONFIG_C3_MPU6050_ADDRESS, MPU6050_TIMEOUT_MS);
    if (err != ESP_OK) {
        ESP_LOGE(TAG,
                 "MPU6050 probe failed at address 0x%02x: %s",
                 CONFIG_C3_MPU6050_ADDRESS,
                 esp_err_to_name(err));
        return err;
    }

    if (s_mpu6050_dev == NULL) {
        err = i2c_master_bus_add_device(c3_i2c_service_get_bus(), &dev_config, &s_mpu6050_dev);
        if (err != ESP_OK) {
            return err;
        }
    }

    err = mpu6050_read_registers(MPU6050_WHO_AM_I_REG, &who_am_i, sizeof(who_am_i));
    if (err != ESP_OK) {
        return err;
    }

    if (who_am_i != MPU6050_WHO_AM_I_VALUE && who_am_i != 0x69) {
        ESP_LOGE(TAG, "Unexpected WHO_AM_I value: 0x%02x", who_am_i);
        return ESP_ERR_INVALID_RESPONSE;
    }

    err = mpu6050_write_register(MPU6050_PWR_MGMT_1_REG, 0x80);
    if (err != ESP_OK) {
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(100));

    err = mpu6050_write_register(MPU6050_PWR_MGMT_1_REG, 0x00);
    if (err != ESP_OK) {
        return err;
    }
    err = mpu6050_write_register(MPU6050_SMPLRT_DIV_REG, 0x07);
    if (err != ESP_OK) {
        return err;
    }
    err = mpu6050_write_register(MPU6050_CONFIG_REG, 0x03);
    if (err != ESP_OK) {
        return err;
    }
    err = mpu6050_write_register(MPU6050_GYRO_CONFIG_REG, 0x00);
    if (err != ESP_OK) {
        return err;
    }

    return mpu6050_write_register(MPU6050_ACCEL_CONFIG_REG, 0x00);
}

static esp_err_t sensor_imu_mpu6050_start(void)
{
    return ESP_OK;
}

static esp_err_t sensor_imu_mpu6050_poll(char *json_buffer, size_t buffer_size)
{
    uint8_t raw_data[14] = { 0 };
    int16_t accel_x_raw;
    int16_t accel_y_raw;
    int16_t accel_z_raw;
    int16_t temp_raw;
    int16_t gyro_x_raw;
    int16_t gyro_y_raw;
    int16_t gyro_z_raw;
    float accel_x_ms2;
    float accel_y_ms2;
    float accel_z_ms2;
    float gyro_x_rad_s;
    float gyro_y_rad_s;
    float gyro_z_rad_s;
    float temp_c;
    float roll_deg;
    float pitch_deg;
    int written;
    esp_err_t err;

    err = mpu6050_read_registers(MPU6050_SENSOR_DATA_REG, raw_data, sizeof(raw_data));
    if (err != ESP_OK) {
        return err;
    }

    accel_x_raw = combine_bytes(raw_data[0], raw_data[1]);
    accel_y_raw = combine_bytes(raw_data[2], raw_data[3]);
    accel_z_raw = combine_bytes(raw_data[4], raw_data[5]);
    temp_raw = combine_bytes(raw_data[6], raw_data[7]);
    gyro_x_raw = combine_bytes(raw_data[8], raw_data[9]);
    gyro_y_raw = combine_bytes(raw_data[10], raw_data[11]);
    gyro_z_raw = combine_bytes(raw_data[12], raw_data[13]);

    accel_x_ms2 = ((float)accel_x_raw / MPU6050_ACCEL_LSB_PER_G) * MPU6050_STANDARD_GRAVITY;
    accel_y_ms2 = ((float)accel_y_raw / MPU6050_ACCEL_LSB_PER_G) * MPU6050_STANDARD_GRAVITY;
    accel_z_ms2 = ((float)accel_z_raw / MPU6050_ACCEL_LSB_PER_G) * MPU6050_STANDARD_GRAVITY;
    gyro_x_rad_s = ((float)gyro_x_raw / MPU6050_GYRO_LSB_PER_DPS) * MPU6050_DEG_TO_RAD;
    gyro_y_rad_s = ((float)gyro_y_raw / MPU6050_GYRO_LSB_PER_DPS) * MPU6050_DEG_TO_RAD;
    gyro_z_rad_s = ((float)gyro_z_raw / MPU6050_GYRO_LSB_PER_DPS) * MPU6050_DEG_TO_RAD;
    temp_c = ((float)temp_raw / 340.0f) + 36.53f;

    roll_deg = atan2f(accel_y_raw, accel_z_raw) * MPU6050_RAD_TO_DEG;
    pitch_deg = atan2f(-accel_x_raw,
                       sqrtf((float)(accel_y_raw * accel_y_raw) + (float)(accel_z_raw * accel_z_raw))) *
                MPU6050_RAD_TO_DEG;

    written = snprintf(json_buffer,
                       buffer_size,
                       "{\"sensor\":\"mpu6050\",\"accel\":{\"x\":%.3f,\"y\":%.3f,\"z\":%.3f},\"gyro\":{\"x\":%.4f,\"y\":%.4f,\"z\":%.4f},\"temp_c\":%.2f,\"attitude\":{\"roll\":%.2f,\"pitch\":%.2f,\"yaw\":0.00}}",
                       accel_x_ms2,
                       accel_y_ms2,
                       accel_z_ms2,
                       gyro_x_rad_s,
                       gyro_y_rad_s,
                       gyro_z_rad_s,
                       temp_c,
                       roll_deg,
                       pitch_deg);
    if (written < 0 || (size_t)written >= buffer_size) {
        return ESP_ERR_INVALID_SIZE;
    }

    return ESP_OK;
}

static esp_err_t sensor_imu_mpu6050_handle_command(const char *subject,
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

static const sensor_driver_t s_sensor_imu_mpu6050_driver = {
    .profile_name = "sensor_imu_mpu6050",
    .type_code = "imu",
    .init = sensor_imu_mpu6050_init,
    .start = sensor_imu_mpu6050_start,
    .poll = sensor_imu_mpu6050_poll,
    .handle_command = sensor_imu_mpu6050_handle_command,
};

const sensor_driver_t *sensor_imu_mpu6050_node_get_driver(void)
{
    return &s_sensor_imu_mpu6050_driver;
}