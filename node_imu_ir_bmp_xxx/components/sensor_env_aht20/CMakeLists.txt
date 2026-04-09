idf_component_register(
    SRCS "sensor_env_aht20_node.c"
    INCLUDE_DIRS "include" "../sensor_common/include"
    REQUIRES c3_platform esp_driver_i2c
)