/*
 * SPDX-FileCopyrightText: 2010-2022 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 */

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "c3_device_info.h"
#include "c3_led_service.h"
#include "c3_mqtt_service.h"
#include "c3_resource_monitor.h"
#include "c3_ws2812_apps.h"
#include "c3_wifi_service.h"
#include "c3_ws2812_service.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "sensor_driver.h"

#define STATUS_PAYLOAD_BUFFER_SIZE 1280

static TaskHandle_t s_heartbeat_task_handle;
static TaskHandle_t s_sensor_publish_task_handle;
static const sensor_driver_t *s_active_sensor_driver;
static bool s_sensor_ready;

static const char *TAG = "c3_node_app";

static void apply_ws2812_lifecycle_effect(const char *effect_name)
{
    esp_err_t err;

    err = c3_ws2812_apps_apply_effect(effect_name);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG,
                 "Failed to apply WS2812 lifecycle effect %s: %s",
                 effect_name,
                 esp_err_to_name(err));
    }
}

static const char *get_command_subject(const char *topic)
{
    const char *last_slash = strrchr(topic, '/');

    if (last_slash == NULL || *(last_slash + 1) == '\0') {
        return topic;
    }

    return last_slash + 1;
}

static esp_err_t build_status_payload(char *payload, size_t payload_size)
{
    c3_device_info_t info;
    c3_resource_snapshot_t resources;
    int written;

    ESP_ERROR_CHECK(c3_device_info_refresh(&info));
    ESP_ERROR_CHECK(c3_resource_monitor_get_snapshot(&resources));
    written = snprintf(payload,
                       payload_size,
                       "{\"node_type\":\"%s\",\"fw_version\":\"%s\",\"chip_uid\":\"%s\",\"net\":{\"ip\":\"%s\",\"ssid\":\"%s\",\"rssi\":%d,\"mac\":\"%s\"},\"uptime_s\":%lu,\"free_heap\":%lu,\"led\":{\"state\":\"%s\",\"pin\":%d},\"ws2812\":{\"enabled\":%s,\"ready\":%s,\"gpio\":%d,\"count\":%u,\"brightness\":%u,\"effect\":\"%s\",\"running\":%s,\"speed_ms\":%u,\"effect_brightness\":%u,\"hue\":%u},\"resources\":{\"heap\":{\"free\":%lu,\"min_free\":%lu,\"largest_block\":%lu,\"internal_free\":%lu}}}",
                       c3_device_info_get_type_code(),
                       info.fw_version,
                       info.chip_uid,
                       info.ip,
                       info.ssid,
                       info.rssi,
                       info.mac,
                       (unsigned long)info.uptime_s,
                       (unsigned long)resources.free_heap,
                       c3_led_service_get() ? "on" : "off",
                       c3_led_service_get_gpio(),
                       c3_ws2812_service_is_enabled() ? "true" : "false",
                       c3_ws2812_service_is_ready() ? "true" : "false",
                       c3_ws2812_service_get_gpio(),
                       (unsigned)c3_ws2812_service_get_count(),
                       (unsigned)c3_ws2812_service_get_brightness(),
                       c3_ws2812_apps_get_active_effect_name(),
                       c3_ws2812_apps_is_running() ? "true" : "false",
                       (unsigned)c3_ws2812_apps_get_active_speed_ms(),
                       (unsigned)c3_ws2812_apps_get_active_brightness(),
                       (unsigned)c3_ws2812_apps_get_active_hue(),
                       (unsigned long)resources.free_heap,
                       (unsigned long)resources.min_free_heap,
                       (unsigned long)resources.largest_free_block,
                       (unsigned long)resources.internal_free_heap);

    if (written < 0 || (size_t)written >= payload_size) {
        return ESP_ERR_INVALID_SIZE;
    }

    return ESP_OK;
}

static void publish_info_response(void)
{
    char payload[STATUS_PAYLOAD_BUFFER_SIZE];
    esp_err_t err;

    err = build_status_payload(payload, sizeof(payload));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to build info payload: %s", esp_err_to_name(err));
        return;
    }

    err = c3_mqtt_service_publish_resp("info", "info_response", payload, 1);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to publish info response: %s", esp_err_to_name(err));
    }
}

static void publish_online_status(void)
{
    char payload[STATUS_PAYLOAD_BUFFER_SIZE];
    esp_err_t err;

    err = build_status_payload(payload, sizeof(payload));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to build online payload: %s", esp_err_to_name(err));
        return;
    }

    err = c3_mqtt_service_publish_status("online", "online", payload, 1, 1);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to publish online status: %s", esp_err_to_name(err));
    }
}

static void publish_heartbeat_status(void)
{
    char payload[STATUS_PAYLOAD_BUFFER_SIZE];
    esp_err_t err;

    if (!c3_mqtt_service_is_connected()) {
        ESP_LOGW(TAG, "Skipping heartbeat because MQTT is disconnected");
        return;
    }

    err = build_status_payload(payload, sizeof(payload));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to build heartbeat payload: %s", esp_err_to_name(err));
        return;
    }

    err = c3_mqtt_service_publish_status("heartbeat", "heartbeat", payload, 0, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to publish heartbeat: %s", esp_err_to_name(err));
        return;
    }

    ESP_LOGI(TAG, "Heartbeat published");
}

static void heartbeat_task(void *arg)
{
    const TickType_t interval_ticks = pdMS_TO_TICKS(CONFIG_C3_HEARTBEAT_INTERVAL_SECONDS * 1000);

    (void)arg;

    while (true) {
        vTaskDelay(interval_ticks);
        publish_heartbeat_status();
    }
}

static void publish_sensor_data(void)
{
    char payload[SENSOR_PAYLOAD_BUFFER_SIZE];
    esp_err_t err;

    if (!s_sensor_ready || s_active_sensor_driver == NULL || s_active_sensor_driver->poll == NULL) {
        return;
    }

    if (!c3_mqtt_service_is_connected()) {
        ESP_LOGW(TAG, "Skipping sensor publish because MQTT is disconnected");
        return;
    }

    err = s_active_sensor_driver->poll(payload, sizeof(payload));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Sensor poll failed: %s", esp_err_to_name(err));
        return;
    }

    err = c3_mqtt_service_publish_sensor("data", "sensor_data", payload, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to publish sensor data: %s", esp_err_to_name(err));
        return;
    }

    ESP_LOGI(TAG, "Sensor data published");
}

static void sensor_publish_task(void *arg)
{
    const TickType_t interval_ticks = pdMS_TO_TICKS(CONFIG_C3_SENSOR_REPORT_INTERVAL_SECONDS * 1000);

    (void)arg;

    while (true) {
        vTaskDelay(interval_ticks);
        publish_sensor_data();
    }
}

static void app_mqtt_command_handler(const char *topic, const char *payload)
{
    const char *subject = get_command_subject(topic);
    sensor_command_response_t response;
    char ws2812_response[SENSOR_PAYLOAD_BUFFER_SIZE];
    bool ws2812_handled = false;
    esp_err_t err;

    ESP_LOGI(TAG, "MQTT command topic=%s payload=%s", topic, payload);

    if (strcmp(subject, "info") == 0) {
        publish_info_response();
        return;
    }

    err = c3_ws2812_apps_handle_command(subject,
                                        payload,
                                        &ws2812_handled,
                                        ws2812_response,
                                        sizeof(ws2812_response));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "WS2812 command handling failed: %s", esp_err_to_name(err));
        return;
    }
    if (ws2812_handled) {
        if (ws2812_response[0] != '\0') {
            err = c3_mqtt_service_publish_resp("ws2812", "command_result", ws2812_response, 1);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "Failed to publish WS2812 response: %s", esp_err_to_name(err));
            }
        }
        return;
    }

    if (!s_sensor_ready) {
        ESP_LOGW(TAG, "Sensor driver is not ready, command ignored for subject: %s", subject);
        return;
    }

    if (s_active_sensor_driver != NULL && s_active_sensor_driver->handle_command != NULL) {
        memset(&response, 0, sizeof(response));
        err = s_active_sensor_driver->handle_command(subject, payload, &response);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Sensor command handling failed: %s", esp_err_to_name(err));
            return;
        }

        if (response.handled) {
            if (response.respond && response.subject != NULL && response.message_type != NULL) {
                err = c3_mqtt_service_publish_resp(response.subject,
                                                   response.message_type,
                                                   response.payload,
                                                   1);
                if (err != ESP_OK) {
                    ESP_LOGE(TAG, "Failed to publish sensor response: %s", esp_err_to_name(err));
                }
            }
            return;
        }
    }

    ESP_LOGW(TAG, "Unsupported command subject: %s", subject);
}

void app_main(void)
{
    BaseType_t task_created;

    s_active_sensor_driver = sensor_registry_get_active();
    if (s_active_sensor_driver == NULL) {
        ESP_LOGE(TAG, "No active sensor profile configured");
        return;
    }

    ESP_ERROR_CHECK(c3_device_info_init());
    ESP_ERROR_CHECK(c3_led_service_init());
    {
        esp_err_t ws2812_err = c3_ws2812_service_init();
        if (ws2812_err != ESP_OK) {
            ESP_LOGW(TAG, "WS2812 service init failed: %s", esp_err_to_name(ws2812_err));
        }
    }
    {
        esp_err_t ws2812_apps_err = c3_ws2812_apps_init();
        if (ws2812_apps_err != ESP_OK) {
            ESP_LOGW(TAG, "WS2812 apps init failed: %s", esp_err_to_name(ws2812_apps_err));
        }
    }
    apply_ws2812_lifecycle_effect("boot");
    ESP_ERROR_CHECK(c3_resource_monitor_init());
    ESP_ERROR_CHECK(c3_wifi_service_init());
    ESP_ERROR_CHECK(c3_resource_monitor_start());
    s_sensor_ready = false;
    if (s_active_sensor_driver->init != NULL) {
        esp_err_t sensor_err = s_active_sensor_driver->init();
        if (sensor_err != ESP_OK) {
            ESP_LOGE(TAG,
                     "Sensor init failed for profile %s: %s",
                     s_active_sensor_driver->profile_name,
                     esp_err_to_name(sensor_err));
        } else if (s_active_sensor_driver->start != NULL) {
            sensor_err = s_active_sensor_driver->start();
            if (sensor_err != ESP_OK) {
                ESP_LOGE(TAG,
                         "Sensor start failed for profile %s: %s",
                         s_active_sensor_driver->profile_name,
                         esp_err_to_name(sensor_err));
            } else {
                s_sensor_ready = true;
            }
        } else {
            s_sensor_ready = true;
        }
    }

    ESP_LOGI(TAG, "Starting unified C3 common services");
    ESP_LOGI(TAG, "Sensor profile: %s", s_active_sensor_driver->profile_name);
    ESP_LOGI(TAG, "Sensor ready: %s", s_sensor_ready ? "yes" : "no");
    ESP_LOGI(TAG, "Node ID: %s", c3_device_info_get_node_id());
    ESP_LOGI(TAG, "Chip UID: %s", c3_device_info_get_chip_uid());
    ESP_LOGI(TAG, "MAC: %s", c3_device_info_get_mac());
    ESP_LOGI(TAG,
             "Target Wi-Fi: ssid=%s password=%s",
             CONFIG_WIFI_SSID,
             strlen(CONFIG_WIFI_PASSWORD) == 0 ? "<open>" : CONFIG_WIFI_PASSWORD);
    ESP_LOGI(TAG, "Broker: %s", CONFIG_MQTT_BROKER_URI);
    ESP_LOGI(TAG, "MQTT root: %s", c3_mqtt_service_get_root_topic());
    ESP_LOGI(TAG,
             "WS2812 ring: enabled=%s ready=%s gpio=%d count=%u brightness=%u effect=%s speed_ms=%u effect_brightness=%u hue=%u",
             c3_ws2812_service_is_enabled() ? "yes" : "no",
             c3_ws2812_service_is_ready() ? "yes" : "no",
             c3_ws2812_service_get_gpio(),
             (unsigned)c3_ws2812_service_get_count(),
             (unsigned)c3_ws2812_service_get_brightness(),
             c3_ws2812_apps_get_active_effect_name(),
             (unsigned)c3_ws2812_apps_get_active_speed_ms(),
             (unsigned)c3_ws2812_apps_get_active_brightness(),
             (unsigned)c3_ws2812_apps_get_active_hue());
    ESP_LOGI(TAG,
             "Resource monitor enabled: every %d seconds",
             CONFIG_C3_RESOURCE_MONITOR_INTERVAL_SECONDS);

    apply_ws2812_lifecycle_effect("wifi_connecting");
    ESP_ERROR_CHECK(c3_wifi_service_start());
    if (c3_wifi_service_wait_connected(portMAX_DELAY) != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi connection failed, MQTT will not start");
        return;
    }

    ESP_ERROR_CHECK(c3_mqtt_service_init(app_mqtt_command_handler));
    ESP_ERROR_CHECK(c3_mqtt_service_start());
    ESP_LOGI(TAG, "Command topic filter: %s", c3_mqtt_service_get_command_topic_filter());
    if (c3_mqtt_service_wait_connected(pdMS_TO_TICKS(10000)) != ESP_OK) {
        ESP_LOGE(TAG, "MQTT connection timed out");
        return;
    }

    apply_ws2812_lifecycle_effect("mqtt_online");
    publish_online_status();
    publish_sensor_data();
    if (s_heartbeat_task_handle == NULL) {
        task_created = xTaskCreate(heartbeat_task,
                                   "c3_heartbeat",
                                   4096,
                                   NULL,
                                   5,
                                   &s_heartbeat_task_handle);
        if (task_created != pdPASS) {
            ESP_LOGE(TAG, "Failed to create heartbeat task");
            s_heartbeat_task_handle = NULL;
            return;
        }
        ESP_LOGI(TAG,
                 "Heartbeat enabled: every %d seconds to %s/status/%s/heartbeat",
                 CONFIG_C3_HEARTBEAT_INTERVAL_SECONDS,
                 c3_mqtt_service_get_root_topic(),
                 c3_device_info_get_node_id());
    }

    if (s_sensor_publish_task_handle == NULL) {
        task_created = xTaskCreate(sensor_publish_task,
                                   "c3_sensor_pub",
                                   4096,
                                   NULL,
                                   5,
                                   &s_sensor_publish_task_handle);
        if (task_created != pdPASS) {
            ESP_LOGE(TAG, "Failed to create sensor publish task");
            s_sensor_publish_task_handle = NULL;
            return;
        }
        ESP_LOGI(TAG,
                 "Sensor publish enabled: every %d seconds to %s/sensor/%s/data",
                 CONFIG_C3_SENSOR_REPORT_INTERVAL_SECONDS,
                 c3_mqtt_service_get_root_topic(),
                 c3_device_info_get_node_id());
    }
}
