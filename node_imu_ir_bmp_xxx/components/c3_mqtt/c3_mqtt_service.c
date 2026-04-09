#include "c3_mqtt_service.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "c3_device_info.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/event_groups.h"
#include "mqtt_client.h"
#include "sdkconfig.h"

#define MQTT_CONNECTED_BIT BIT0
#define MQTT_PAYLOAD_BUFFER_SIZE 512
#define MQTT_TOPIC_BUFFER_SIZE 128

static const char *TAG = "c3_mqtt_service";
static EventGroupHandle_t s_mqtt_event_group;
static esp_mqtt_client_handle_t s_mqtt_client;
static c3_mqtt_message_handler_t s_message_handler;
static bool s_mqtt_connected;
static uint32_t s_message_counter;
static char s_command_topic_filter[MQTT_TOPIC_BUFFER_SIZE];
static char s_offline_topic[MQTT_TOPIC_BUFFER_SIZE];
static char s_offline_payload[MQTT_PAYLOAD_BUFFER_SIZE];

static esp_err_t build_topic(const char *scope,
                             const char *subject,
                             char *buffer,
                             size_t buffer_size)
{
    int written = snprintf(buffer,
                           buffer_size,
                           "%s/%s/%s/%s",
                           CONFIG_MQTT_ROOT_TOPIC,
                           scope,
                           c3_device_info_get_node_id(),
                           subject);

    if (written < 0 || (size_t)written >= buffer_size) {
        return ESP_ERR_INVALID_SIZE;
    }

    return ESP_OK;
}

static esp_err_t build_envelope(char *buffer,
                                size_t buffer_size,
                                uint64_t timestamp_ms,
                                uint32_t message_id,
                                const char *message_type,
                                const char *payload_json)
{
    const char *safe_message_type = message_type != NULL ? message_type : "";
    const char *safe_payload_json = payload_json != NULL ? payload_json : "{}";
    int written = snprintf(buffer,
                           buffer_size,
                           "{\"v\":1,\"ts\":%llu,\"node_id\":\"%s\",\"msg_id\":\"%08" PRIx32 "\",\"type\":\"%s\",\"payload\":%s}",
                           (unsigned long long)timestamp_ms,
                           c3_device_info_get_node_id(),
                           message_id,
                           safe_message_type,
                           safe_payload_json);

    if (written < 0 || (size_t)written >= buffer_size) {
        return ESP_ERR_INVALID_SIZE;
    }

    return ESP_OK;
}

static esp_err_t allocate_envelope(char **buffer,
                                   uint64_t timestamp_ms,
                                   uint32_t message_id,
                                   const char *message_type,
                                   const char *payload_json)
{
    const char *safe_message_type = message_type != NULL ? message_type : "";
    const char *safe_payload_json = payload_json != NULL ? payload_json : "{}";
    int required_size;
    char *allocated_buffer;
    esp_err_t err;

    if (buffer == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    *buffer = NULL;
    required_size = snprintf(NULL,
                             0,
                             "{\"v\":1,\"ts\":%llu,\"node_id\":\"%s\",\"msg_id\":\"%08" PRIx32 "\",\"type\":\"%s\",\"payload\":%s}",
                             (unsigned long long)timestamp_ms,
                             c3_device_info_get_node_id(),
                             message_id,
                             safe_message_type,
                             safe_payload_json);
    if (required_size < 0) {
        return ESP_FAIL;
    }

    allocated_buffer = malloc((size_t)required_size + 1U);
    if (allocated_buffer == NULL) {
        return ESP_ERR_NO_MEM;
    }

    err = build_envelope(allocated_buffer,
                         (size_t)required_size + 1U,
                         timestamp_ms,
                         message_id,
                         safe_message_type,
                         safe_payload_json);
    if (err != ESP_OK) {
        free(allocated_buffer);
        return err;
    }

    *buffer = allocated_buffer;
    return ESP_OK;
}

static esp_err_t publish_scope_message(const char *scope,
                                       const char *subject,
                                       const char *message_type,
                                       const char *payload_json,
                                       int qos,
                                       int retain)
{
    char topic[MQTT_TOPIC_BUFFER_SIZE];
    char *envelope = NULL;
    esp_err_t err;
    int publish_result;

    if (s_mqtt_client == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    if (!s_mqtt_connected) {
        return ESP_ERR_INVALID_STATE;
    }

    err = build_topic(scope, subject, topic, sizeof(topic));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to build topic for %s/%s: %s", scope, subject, esp_err_to_name(err));
        return err;
    }

    s_message_counter++;
    err = allocate_envelope(&envelope,
                            (uint64_t)(esp_timer_get_time() / 1000ULL),
                            s_message_counter,
                            message_type,
                            payload_json);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to build MQTT envelope for %s/%s: %s", scope, subject, esp_err_to_name(err));
        return err;
    }

    publish_result = esp_mqtt_client_publish(s_mqtt_client, topic, envelope, 0, qos, retain);
    free(envelope);

    return publish_result >= 0 ? ESP_OK : ESP_FAIL;
}

static esp_err_t build_offline_lwt(void)
{
    esp_err_t err = build_topic("status", "offline", s_offline_topic, sizeof(s_offline_topic));

    if (err != ESP_OK) {
        return err;
    }

    return build_envelope(s_offline_payload,
                          sizeof(s_offline_payload),
                          0,
                          0,
                          "offline",
                          "{\"reason\":\"lwt\"}");
}

static void mqtt_event_handler(void *handler_args,
                               esp_event_base_t base,
                               int32_t event_id,
                               void *event_data)
{
    esp_mqtt_event_handle_t event = event_data;
    char payload[MQTT_PAYLOAD_BUFFER_SIZE];
    char topic[MQTT_TOPIC_BUFFER_SIZE];
    size_t topic_copy_len;
    size_t payload_copy_len;

    (void)handler_args;
    (void)base;

    switch ((esp_mqtt_event_id_t)event_id) {
    case MQTT_EVENT_CONNECTED:
        s_mqtt_connected = true;
        xEventGroupSetBits(s_mqtt_event_group, MQTT_CONNECTED_BIT);
        ESP_LOGI(TAG, "MQTT connected, subscribing to %s", s_command_topic_filter);
        esp_mqtt_client_subscribe(event->client, s_command_topic_filter, 1);
        break;
    case MQTT_EVENT_DISCONNECTED:
        s_mqtt_connected = false;
        xEventGroupClearBits(s_mqtt_event_group, MQTT_CONNECTED_BIT);
        ESP_LOGW(TAG, "MQTT disconnected");
        break;
    case MQTT_EVENT_DATA:
        topic_copy_len = (size_t)event->topic_len;
        if (topic_copy_len >= sizeof(topic)) {
            topic_copy_len = sizeof(topic) - 1;
        }
        memcpy(topic, event->topic, topic_copy_len);
        topic[topic_copy_len] = '\0';

        payload_copy_len = (size_t)event->data_len;
        if (payload_copy_len >= sizeof(payload)) {
            payload_copy_len = sizeof(payload) - 1;
        }
        memcpy(payload, event->data, payload_copy_len);
        payload[payload_copy_len] = '\0';

        if (s_message_handler != NULL) {
            s_message_handler(topic, payload);
        }
        break;
    case MQTT_EVENT_ERROR:
        ESP_LOGE(TAG, "MQTT event error");
        break;
    default:
        break;
    }
}

esp_err_t c3_mqtt_service_init(c3_mqtt_message_handler_t handler)
{
    esp_mqtt_client_config_t mqtt_cfg;

    if (s_mqtt_client != NULL) {
        s_message_handler = handler;
        return ESP_OK;
    }

    memset(&mqtt_cfg, 0, sizeof(mqtt_cfg));
    mqtt_cfg.broker.address.uri = CONFIG_MQTT_BROKER_URI;

    ESP_ERROR_CHECK(build_topic("cmd", "#", s_command_topic_filter, sizeof(s_command_topic_filter)));
    ESP_ERROR_CHECK(build_offline_lwt());

    mqtt_cfg.session.last_will.topic = s_offline_topic;
    mqtt_cfg.session.last_will.msg = s_offline_payload;
    mqtt_cfg.session.last_will.msg_len = (int)strlen(s_offline_payload);
    mqtt_cfg.session.last_will.qos = 1;
    mqtt_cfg.session.last_will.retain = true;

    s_mqtt_event_group = xEventGroupCreate();
    if (s_mqtt_event_group == NULL) {
        return ESP_ERR_NO_MEM;
    }

    s_message_handler = handler;
    s_mqtt_client = esp_mqtt_client_init(&mqtt_cfg);
    if (s_mqtt_client == NULL) {
        return ESP_FAIL;
    }

    ESP_ERROR_CHECK(esp_mqtt_client_register_event(s_mqtt_client,
                                                   ESP_EVENT_ANY_ID,
                                                   mqtt_event_handler,
                                                   NULL));
    return ESP_OK;
}

esp_err_t c3_mqtt_service_start(void)
{
    if (s_mqtt_client == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    s_mqtt_connected = false;
    xEventGroupClearBits(s_mqtt_event_group, MQTT_CONNECTED_BIT);
    return esp_mqtt_client_start(s_mqtt_client);
}

esp_err_t c3_mqtt_service_wait_connected(TickType_t timeout_ticks)
{
    EventBits_t bits;

    if (s_mqtt_event_group == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    bits = xEventGroupWaitBits(s_mqtt_event_group,
                               MQTT_CONNECTED_BIT,
                               pdFALSE,
                               pdFALSE,
                               timeout_ticks);

    if ((bits & MQTT_CONNECTED_BIT) != 0) {
        return ESP_OK;
    }

    return ESP_ERR_TIMEOUT;
}

bool c3_mqtt_service_is_connected(void)
{
    return s_mqtt_connected;
}

esp_err_t c3_mqtt_service_publish_status(const char *subject,
                                         const char *message_type,
                                         const char *payload_json,
                                         int qos,
                                         int retain)
{
    return publish_scope_message("status", subject, message_type, payload_json, qos, retain);
}

esp_err_t c3_mqtt_service_publish_resp(const char *subject,
                                       const char *message_type,
                                       const char *payload_json,
                                       int qos)
{
    return publish_scope_message("resp", subject, message_type, payload_json, qos, 0);
}

esp_err_t c3_mqtt_service_publish_sensor(const char *subject,
                                         const char *message_type,
                                         const char *payload_json,
                                         int qos)
{
    return publish_scope_message("sensor", subject, message_type, payload_json, qos, 0);
}

const char *c3_mqtt_service_get_command_topic_filter(void)
{
    return s_command_topic_filter;
}

const char *c3_mqtt_service_get_root_topic(void)
{
    return CONFIG_MQTT_ROOT_TOPIC;
}
