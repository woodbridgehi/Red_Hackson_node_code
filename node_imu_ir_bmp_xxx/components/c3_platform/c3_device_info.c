#include "c3_device_info.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "c3_wifi_service.h"
#include "esp_heap_caps.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "sdkconfig.h"

static char s_mac[18];
static char s_node_id[32];
static char s_chip_uid[32];
static bool s_initialized;

static void format_mac_string(const uint8_t mac[6], char *buffer, size_t buffer_size)
{
    snprintf(buffer,
             buffer_size,
             "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0],
             mac[1],
             mac[2],
             mac[3],
             mac[4],
             mac[5]);
}

esp_err_t c3_device_info_init(void)
{
    uint8_t mac[6];

    if (s_initialized) {
        return ESP_OK;
    }

    ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_WIFI_STA));
    format_mac_string(mac, s_mac, sizeof(s_mac));
    snprintf(s_node_id,
             sizeof(s_node_id),
             "%s_%02x%02x%02x",
             CONFIG_C3_NODE_TYPE,
             mac[3],
             mac[4],
             mac[5]);
    snprintf(s_chip_uid,
             sizeof(s_chip_uid),
             "esp32c3-%02x%02x%02x%02x%02x%02x",
             mac[0],
             mac[1],
             mac[2],
             mac[3],
             mac[4],
             mac[5]);

    s_initialized = true;
    return ESP_OK;
}

esp_err_t c3_device_info_refresh(c3_device_info_t *info)
{
    if (info == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    memset(info, 0, sizeof(*info));
    snprintf(info->mac, sizeof(info->mac), "%s", s_mac);
    snprintf(info->node_id, sizeof(info->node_id), "%s", s_node_id);
    snprintf(info->chip_uid, sizeof(info->chip_uid), "%s", s_chip_uid);
    snprintf(info->fw_version, sizeof(info->fw_version), "%s", CONFIG_C3_FW_VERSION);
    snprintf(info->ssid, sizeof(info->ssid), "%s", c3_wifi_service_get_ssid());
    info->rssi = c3_wifi_service_get_rssi();
    info->uptime_s = (uint32_t)(esp_timer_get_time() / 1000000ULL);
    info->free_heap = esp_get_free_heap_size();

    if (c3_wifi_service_is_connected()) {
        c3_wifi_service_get_ip_string(info->ip, sizeof(info->ip));
    }

    return ESP_OK;
}

const char *c3_device_info_get_node_id(void)
{
    return s_node_id;
}

const char *c3_device_info_get_chip_uid(void)
{
    return s_chip_uid;
}

const char *c3_device_info_get_mac(void)
{
    return s_mac;
}

const char *c3_device_info_get_type_code(void)
{
    return CONFIG_C3_NODE_TYPE;
}