#include "sensor_driver.h"

#include "sensor_env_aht20_node.h"
#include "sdkconfig.h"
#include "sensor_imu_mpu6050_node.h"
#include "sensor_led_node.h"
#include "sensor_pir_node.h"

const sensor_driver_t *sensor_registry_get_active(void)
{
#if CONFIG_C3_SENSOR_PROFILE_ENV_AHT20
    return sensor_env_aht20_node_get_driver();
#elif CONFIG_C3_SENSOR_PROFILE_IMU_MPU6050
    return sensor_imu_mpu6050_node_get_driver();
#elif CONFIG_C3_SENSOR_PROFILE_PIR
    return sensor_pir_node_get_driver();
#elif CONFIG_C3_SENSOR_PROFILE_LED
    return sensor_led_node_get_driver();
#else
    return NULL;
#endif
}