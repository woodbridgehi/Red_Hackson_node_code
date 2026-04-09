#include "c3_i2c_service.h"

#include "driver/gpio.h"
#include "sdkconfig.h"

static i2c_master_bus_handle_t s_i2c_bus;
static bool s_initialized;

esp_err_t c3_i2c_service_init(void)
{
    i2c_master_bus_config_t bus_config = {
        .i2c_port = -1,
        .sda_io_num = (gpio_num_t)CONFIG_C3_I2C_SDA_GPIO,
        .scl_io_num = (gpio_num_t)CONFIG_C3_I2C_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .intr_priority = 0,
        .trans_queue_depth = 0,
        .flags.enable_internal_pullup = 1,
        .flags.allow_pd = 0,
    };

    if (s_initialized) {
        return ESP_OK;
    }

    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_config, &s_i2c_bus));
    s_initialized = true;
    return ESP_OK;
}

i2c_master_bus_handle_t c3_i2c_service_get_bus(void)
{
    return s_i2c_bus;
}