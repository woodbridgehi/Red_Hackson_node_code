#include "c3_resource_monitor.h"

#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"

static const char *TAG = "c3_res_monitor";

static SemaphoreHandle_t s_snapshot_mutex;
static TaskHandle_t s_monitor_task_handle;
static c3_resource_snapshot_t s_snapshot;
static bool s_initialized;

static void collect_snapshot(c3_resource_snapshot_t *snapshot)
{
    memset(snapshot, 0, sizeof(*snapshot));
    snapshot->free_heap = esp_get_free_heap_size();
    snapshot->min_free_heap = esp_get_minimum_free_heap_size();
    snapshot->largest_free_block = heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT);
    snapshot->internal_free_heap = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

static void resource_monitor_task(void *arg)
{
    const TickType_t interval_ticks = pdMS_TO_TICKS(CONFIG_C3_RESOURCE_MONITOR_INTERVAL_SECONDS * 1000);

    (void)arg;

    while (true) {
        vTaskDelay(interval_ticks);
        if (c3_resource_monitor_refresh() != ESP_OK) {
            ESP_LOGW(TAG, "Failed to refresh resource snapshot");
        }
    }
}

esp_err_t c3_resource_monitor_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    s_snapshot_mutex = xSemaphoreCreateMutex();
    if (s_snapshot_mutex == NULL) {
        return ESP_ERR_NO_MEM;
    }

    collect_snapshot(&s_snapshot);
    s_initialized = true;
    return ESP_OK;
}

esp_err_t c3_resource_monitor_start(void)
{
    BaseType_t task_created;

    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    if (s_monitor_task_handle != NULL) {
        return ESP_OK;
    }

    task_created = xTaskCreate(resource_monitor_task,
                               "c3_res_monitor",
                               3072,
                               NULL,
                               4,
                               &s_monitor_task_handle);
    if (task_created != pdPASS) {
        s_monitor_task_handle = NULL;
        return ESP_ERR_NO_MEM;
    }

    return ESP_OK;
}

esp_err_t c3_resource_monitor_refresh(void)
{
    c3_resource_snapshot_t snapshot;

    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    collect_snapshot(&snapshot);

    if (xSemaphoreTake(s_snapshot_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }

    s_snapshot = snapshot;
    xSemaphoreGive(s_snapshot_mutex);
    return ESP_OK;
}

esp_err_t c3_resource_monitor_get_snapshot(c3_resource_snapshot_t *snapshot)
{
    if (!s_initialized || snapshot == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (xSemaphoreTake(s_snapshot_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }

    *snapshot = s_snapshot;
    xSemaphoreGive(s_snapshot_mutex);
    return ESP_OK;
}