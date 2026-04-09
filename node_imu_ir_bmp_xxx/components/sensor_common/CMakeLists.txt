idf_component_register(
    SRCS "sensor_registry.c"
    INCLUDE_DIRS "include"
    REQUIRES sensor_env_aht20 sensor_imu_mpu6050 sensor_led sensor_pir
)