#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"

typedef void (*c3_mqtt_message_handler_t)(const char *topic, const char *payload);

esp_err_t c3_mqtt_service_init(c3_mqtt_message_handler_t handler);
esp_err_t c3_mqtt_service_start(void);
esp_err_t c3_mqtt_service_wait_connected(TickType_t timeout_ticks);
bool c3_mqtt_service_is_connected(void);
esp_err_t c3_mqtt_service_publish_status(const char *subject,
										 const char *message_type,
										 const char *payload_json,
										 int qos,
										 int retain);
esp_err_t c3_mqtt_service_publish_resp(const char *subject,
									   const char *message_type,
									   const char *payload_json,
									   int qos);
esp_err_t c3_mqtt_service_publish_sensor(const char *subject,
									 const char *message_type,
									 const char *payload_json,
									 int qos);
const char *c3_mqtt_service_get_command_topic_filter(void);
const char *c3_mqtt_service_get_root_topic(void);