#pragma once

#include <stdint.h>

#include "esp_err.h"

typedef struct {
    char mac[18];
    char node_id[32];
    char chip_uid[32];
    char fw_version[16];
    char ip[16];
    char ssid[33];
    int rssi;
    uint32_t uptime_s;
    uint32_t free_heap;
} c3_device_info_t;

esp_err_t c3_device_info_init(void);
esp_err_t c3_device_info_refresh(c3_device_info_t *info);
const char *c3_device_info_get_node_id(void);
const char *c3_device_info_get_chip_uid(void);
const char *c3_device_info_get_mac(void);
const char *c3_device_info_get_type_code(void);