#pragma once

#include <stdint.h>

#include "esp_err.h"

typedef struct {
    uint32_t free_heap;
    uint32_t min_free_heap;
    uint32_t largest_free_block;
    uint32_t internal_free_heap;
} c3_resource_snapshot_t;

esp_err_t c3_resource_monitor_init(void);
esp_err_t c3_resource_monitor_start(void);
esp_err_t c3_resource_monitor_refresh(void);
esp_err_t c3_resource_monitor_get_snapshot(c3_resource_snapshot_t *snapshot);