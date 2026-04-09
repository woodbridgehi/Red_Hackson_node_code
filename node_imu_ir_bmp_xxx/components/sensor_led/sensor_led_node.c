#include "sensor_led_node.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "c3_led_service.h"

typedef enum {
    LED_COMMAND_INVALID = 0,
    LED_COMMAND_ON,
    LED_COMMAND_OFF,
    LED_COMMAND_TOGGLE,
} led_command_t;

static void trim_in_place(char *text)
{
    char *start = text;
    char *end;

    while (*start != '\0' && isspace((unsigned char)*start)) {
        start++;
    }

    if (start != text) {
        memmove(text, start, strlen(start) + 1);
    }

    end = text + strlen(text);
    while (end > text && isspace((unsigned char)end[-1])) {
        end--;
    }
    *end = '\0';
}

static void lowercase_in_place(char *text)
{
    while (*text != '\0') {
        *text = (char)tolower((unsigned char)*text);
        text++;
    }
}

static void normalize_payload(char *buffer, size_t buffer_size, const char *payload)
{
    snprintf(buffer, buffer_size, "%s", payload != NULL ? payload : "");
    trim_in_place(buffer);
    lowercase_in_place(buffer);
}

static led_command_t parse_led_command(const char *payload)
{
    if (strcmp(payload, "on") == 0 || strcmp(payload, "1") == 0 || strcmp(payload, "true") == 0) {
        return LED_COMMAND_ON;
    }

    if (strcmp(payload, "off") == 0 || strcmp(payload, "0") == 0 || strcmp(payload, "false") == 0) {
        return LED_COMMAND_OFF;
    }

    if (strcmp(payload, "toggle") == 0) {
        return LED_COMMAND_TOGGLE;
    }

    if (payload[0] == '{') {
        if (strstr(payload, "\"toggle\"") != NULL) {
            return LED_COMMAND_TOGGLE;
        }

        if (strstr(payload, "\"on\"") != NULL || strstr(payload, ":1") != NULL ||
            strstr(payload, ":true") != NULL || strstr(payload, ": true") != NULL) {
            return LED_COMMAND_ON;
        }

        if (strstr(payload, "\"off\"") != NULL || strstr(payload, ":0") != NULL ||
            strstr(payload, ":false") != NULL || strstr(payload, ": false") != NULL) {
            return LED_COMMAND_OFF;
        }
    }

    return LED_COMMAND_INVALID;
}

static esp_err_t sensor_led_init(void)
{
    return ESP_OK;
}

static esp_err_t sensor_led_start(void)
{
    return ESP_OK;
}

static esp_err_t sensor_led_poll(char *json_buffer, size_t buffer_size)
{
    int written = snprintf(json_buffer,
                           buffer_size,
                           "{\"sensor\":\"led\",\"state\":\"%s\",\"pin\":%d}",
                           c3_led_service_get() ? "on" : "off",
                           c3_led_service_get_gpio());

    if (written < 0 || (size_t)written >= buffer_size) {
        return ESP_ERR_INVALID_SIZE;
    }

    return ESP_OK;
}

static esp_err_t sensor_led_handle_command(const char *subject,
                                           const char *payload,
                                           sensor_command_response_t *response)
{
    char normalized_payload[SENSOR_PAYLOAD_BUFFER_SIZE];

    if (response == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(response, 0, sizeof(*response));

    if (subject == NULL || strcmp(subject, "led") != 0) {
        return ESP_OK;
    }

    response->handled = true;
    normalize_payload(normalized_payload, sizeof(normalized_payload), payload);

    switch (parse_led_command(normalized_payload)) {
    case LED_COMMAND_ON:
        ESP_ERROR_CHECK(c3_led_service_set(true));
        break;
    case LED_COMMAND_OFF:
        ESP_ERROR_CHECK(c3_led_service_set(false));
        break;
    case LED_COMMAND_TOGGLE:
        ESP_ERROR_CHECK(c3_led_service_toggle());
        break;
    case LED_COMMAND_INVALID:
    default:
        response->respond = true;
        response->subject = "led";
        response->message_type = "command_result";
        snprintf(response->payload,
                 sizeof(response->payload),
                 "{\"result\":\"invalid_command\",\"state\":\"%s\",\"pin\":%d}",
                 c3_led_service_get() ? "on" : "off",
                 c3_led_service_get_gpio());
        return ESP_OK;
    }

    response->respond = true;
    response->subject = "led";
    response->message_type = "command_result";
    snprintf(response->payload,
             sizeof(response->payload),
             "{\"result\":\"ok\",\"state\":\"%s\",\"pin\":%d}",
             c3_led_service_get() ? "on" : "off",
             c3_led_service_get_gpio());
    return ESP_OK;
}

static const sensor_driver_t s_sensor_led_driver = {
    .profile_name = "sensor_led",
    .type_code = "led",
    .init = sensor_led_init,
    .start = sensor_led_start,
    .poll = sensor_led_poll,
    .handle_command = sensor_led_handle_command,
};

const sensor_driver_t *sensor_led_node_get_driver(void)
{
    return &s_sensor_led_driver;
}