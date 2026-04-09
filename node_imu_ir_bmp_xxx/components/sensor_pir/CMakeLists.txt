idf_component_register(
    SRCS "sensor_pir_node.c"
    INCLUDE_DIRS "include" "../sensor_common/include"
    REQUIRES c3_platform esp_driver_gpio
)