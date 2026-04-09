idf_component_register(
    SRCS "c3_mqtt_service.c"
    INCLUDE_DIRS "include"
    REQUIRES mqtt freertos c3_platform esp_timer esp_system
)