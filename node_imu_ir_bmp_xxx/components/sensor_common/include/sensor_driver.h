#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

#define SENSOR_PAYLOAD_BUFFER_SIZE 256

typedef struct {
    bool handled;
    bool respond;
    const char *subject;
    const char *message_type;
    char payload[SENSOR_PAYLOAD_BUFFER_SIZE];
} sensor_command_response_t;

typedef struct {
    const char *profile_name;
    const char *type_code;
    esp_err_t (*init)(void);
    esp_err_t (*start)(void);
    esp_err_t (*poll)(char *json_buffer, size_t buffer_size);
    esp_err_t (*handle_command)(const char *subject,
                                const char *payload,
                                sensor_command_response_t *response);
} sensor_driver_t;

const sensor_driver_t *sensor_registry_get_active(void);