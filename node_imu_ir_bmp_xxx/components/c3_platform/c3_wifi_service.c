#include "c3_wifi_service.h"

#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/event_groups.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT BIT1

static const char *TAG = "c3_wifi_service";
static EventGroupHandle_t s_wifi_event_group;
static esp_netif_t *s_wifi_netif;
static bool s_wifi_initialized;
static bool s_wifi_connected;
static int s_retry_count;

static const char *wifi_disconnect_reason_to_name(wifi_err_reason_t reason)
{
    switch (reason) {
    case WIFI_REASON_AUTH_EXPIRE:
        return "AUTH_EXPIRE";
    case WIFI_REASON_AUTH_FAIL:
        return "AUTH_FAIL";
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
        return "4WAY_HANDSHAKE_TIMEOUT";
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
        return "HANDSHAKE_TIMEOUT";
    case WIFI_REASON_CONNECTION_FAIL:
        return "CONNECTION_FAIL";
    case WIFI_REASON_NO_AP_FOUND:
        return "NO_AP_FOUND";
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
        return "NO_AP_FOUND_W_COMPATIBLE_SECURITY";
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
        return "NO_AP_FOUND_IN_AUTHMODE_THRESHOLD";
    default:
        return "UNKNOWN";
    }
}

static void wifi_event_handler(void *arg,
                               esp_event_base_t event_base,
                               int32_t event_id,
                               void *event_data)
{
    (void)arg;

    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
        return;
    }

    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *event = (wifi_event_sta_disconnected_t *)event_data;

        s_wifi_connected = false;
        if (s_retry_count < CONFIG_C3_WIFI_MAXIMUM_RETRY) {
            s_retry_count++;
            ESP_LOGW(TAG,
                     "Wi-Fi disconnected, reason=%d (%s), retry %d/%d",
                     event->reason,
                     wifi_disconnect_reason_to_name(event->reason),
                     s_retry_count,
                     CONFIG_C3_WIFI_MAXIMUM_RETRY);
            esp_wifi_connect();
        } else {
            xEventGroupSetBits(s_wifi_event_group, WIFI_FAIL_BIT);
        }
        return;
    }

    if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        s_retry_count = 0;
        s_wifi_connected = true;
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

esp_err_t c3_wifi_service_init(void)
{
    esp_err_t ret = nvs_flash_init();
    esp_event_handler_instance_t instance_any_id;
    esp_event_handler_instance_t instance_got_ip;
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();

    if (s_wifi_initialized) {
        return ESP_OK;
    }

    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    s_wifi_event_group = xEventGroupCreate();
    if (s_wifi_event_group == NULL) {
        return ESP_ERR_NO_MEM;
    }

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_wifi_netif = esp_netif_create_default_wifi_sta();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT,
                                                        ESP_EVENT_ANY_ID,
                                                        &wifi_event_handler,
                                                        NULL,
                                                        &instance_any_id));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT,
                                                        IP_EVENT_STA_GOT_IP,
                                                        &wifi_event_handler,
                                                        NULL,
                                                        &instance_got_ip));

    s_wifi_initialized = true;
    return ESP_OK;
}

esp_err_t c3_wifi_service_start(void)
{
    wifi_config_t wifi_config = {
        .sta = {
            .scan_method = WIFI_ALL_CHANNEL_SCAN,
            .sort_method = WIFI_CONNECT_AP_BY_SIGNAL,
            .threshold.rssi = -127,
            .pmf_cfg = {
                .capable = true,
                .required = false,
            },
            .sae_pwe_h2e = WPA3_SAE_PWE_BOTH,
        },
    };

    if (!s_wifi_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    if (strlen(CONFIG_WIFI_SSID) == 0) {
        ESP_LOGE(TAG, "CONFIG_WIFI_SSID is empty. Configure Wi-Fi credentials in menuconfig.");
        xEventGroupSetBits(s_wifi_event_group, WIFI_FAIL_BIT);
        return ESP_ERR_INVALID_STATE;
    }

    snprintf((char *)wifi_config.sta.ssid,
             sizeof(wifi_config.sta.ssid),
             "%s",
             CONFIG_WIFI_SSID);
    snprintf((char *)wifi_config.sta.password,
             sizeof(wifi_config.sta.password),
             "%s",
             CONFIG_WIFI_PASSWORD);
    wifi_config.sta.threshold.authmode = strlen(CONFIG_WIFI_PASSWORD) == 0 ?
        WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
    wifi_config.sta.failure_retry_cnt = 2;

    s_retry_count = 0;
    s_wifi_connected = false;
    xEventGroupClearBits(s_wifi_event_group, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT);

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));

    return ESP_OK;
}

esp_err_t c3_wifi_service_wait_connected(TickType_t timeout_ticks)
{
    EventBits_t bits;

    if (s_wifi_event_group == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    bits = xEventGroupWaitBits(s_wifi_event_group,
                               WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
                               pdFALSE,
                               pdFALSE,
                               timeout_ticks);

    if ((bits & WIFI_CONNECTED_BIT) != 0) {
        return ESP_OK;
    }

    if ((bits & WIFI_FAIL_BIT) != 0) {
        return ESP_FAIL;
    }

    return ESP_ERR_TIMEOUT;
}

bool c3_wifi_service_is_connected(void)
{
    return s_wifi_connected;
}

esp_err_t c3_wifi_service_get_ip_string(char *buffer, size_t buffer_size)
{
    esp_netif_ip_info_t ip_info;

    if (buffer == NULL || buffer_size < 16 || s_wifi_netif == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    ESP_ERROR_CHECK(esp_netif_get_ip_info(s_wifi_netif, &ip_info));
    snprintf(buffer,
             buffer_size,
             IPSTR,
             IP2STR(&ip_info.ip));
    return ESP_OK;
}

const char *c3_wifi_service_get_ssid(void)
{
    return CONFIG_WIFI_SSID;
}

int c3_wifi_service_get_rssi(void)
{
    wifi_ap_record_t ap_info;

    if (!s_wifi_connected) {
        return 0;
    }

    if (esp_wifi_sta_get_ap_info(&ap_info) != ESP_OK) {
        return 0;
    }

    return ap_info.rssi;
}