idf_component_register(
    SRCS "sensor_imu_mpu6050_node.c"
    INCLUDE_DIRS "include" "../sensor_common/include"
    REQUIRES c3_platform
)