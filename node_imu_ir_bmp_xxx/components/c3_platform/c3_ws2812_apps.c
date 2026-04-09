#include "c3_ws2812_apps.h"

#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "c3_ws2812_service.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#ifndef CONFIG_C3_WS2812_EFFECT_DEFAULT_SPEED_MS
#define CONFIG_C3_WS2812_EFFECT_DEFAULT_SPEED_MS 40
#endif

#ifndef CONFIG_C3_WS2812_EFFECT_DEFAULT_BRIGHTNESS
#define CONFIG_C3_WS2812_EFFECT_DEFAULT_BRIGHTNESS 192
#endif

#ifndef CONFIG_C3_WS2812_EFFECT_DEFAULT_HUE
#define CONFIG_C3_WS2812_EFFECT_DEFAULT_HUE 210
#endif

#define C3_WS2812_APPS_TASK_STACK_SIZE 4096
#define C3_WS2812_APPS_TASK_PRIORITY 4
#define C3_WS2812_BASELINE_LED_COUNT 8u
#define C3_WS2812_PARTICLE_MAX_COUNT 16u

typedef enum {
    C3_WS2812_EFFECT_OFF = 0,
    C3_WS2812_EFFECT_RAINBOW,
    C3_WS2812_EFFECT_PARTICLES,
    C3_WS2812_EFFECT_SIRI,
    C3_WS2812_EFFECT_BOOT,
    C3_WS2812_EFFECT_WIFI_CONNECTING,
    C3_WS2812_EFFECT_MQTT_ONLINE,
} c3_ws2812_effect_t;

typedef struct {
    c3_ws2812_effect_t effect;
    uint16_t speed_ms;
    uint8_t brightness;
    uint16_t hue;
} c3_ws2812_effect_config_t;

typedef struct {
    bool has_effect;
    bool has_speed;
    bool has_brightness;
    bool has_hue;
    bool is_status;
    bool is_invalid;
    c3_ws2812_effect_t effect;
    uint16_t speed_ms;
    uint8_t brightness;
    uint16_t hue;
} c3_ws2812_command_request_t;

typedef struct {
    float position;
    float velocity;
    uint16_t hue;
    uint8_t intensity;
    uint8_t ttl;
} c3_ws2812_particle_t;

typedef struct {
    SemaphoreHandle_t lock;
    TaskHandle_t task_handle;
    bool initialized;
    c3_ws2812_effect_config_t active_config;
    uint32_t frame_index;
    uint32_t rng_state;
    c3_ws2812_particle_t particles[C3_WS2812_PARTICLE_MAX_COUNT];
    float *particle_accum_buffer;
    size_t particle_accum_capacity;
} c3_ws2812_apps_state_t;

static const char *TAG = "c3_ws2812_apps";
static c3_ws2812_apps_state_t s_state = {
    .rng_state = 0x00c3a15u,
};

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

static uint16_t clamp_int_to_u16(int value, uint16_t min_value, uint16_t max_value)
{
    if (value < (int)min_value) {
        return min_value;
    }
    if (value > (int)max_value) {
        return max_value;
    }
    return (uint16_t)value;
}

static uint16_t parse_uint16_clamped(const char *text, uint16_t min_value, uint16_t max_value)
{
    long parsed_value = strtol(text, NULL, 10);

    if (parsed_value < (long)min_value) {
        return min_value;
    }
    if (parsed_value > (long)max_value) {
        return max_value;
    }
    return (uint16_t)parsed_value;
}

static bool is_ws2812_subject(const char *subject)
{
    return subject != NULL &&
           (strcmp(subject, "ws2812") == 0 || strcmp(subject, "ring") == 0 ||
            strcmp(subject, "lightfx") == 0);
}

static const char *effect_name(c3_ws2812_effect_t effect)
{
    switch (effect) {
    case C3_WS2812_EFFECT_RAINBOW:
        return "rainbow";
    case C3_WS2812_EFFECT_PARTICLES:
        return "particles";
    case C3_WS2812_EFFECT_SIRI:
        return "siri";
    case C3_WS2812_EFFECT_BOOT:
        return "boot";
    case C3_WS2812_EFFECT_WIFI_CONNECTING:
        return "wifi_connecting";
    case C3_WS2812_EFFECT_MQTT_ONLINE:
        return "mqtt_online";
    case C3_WS2812_EFFECT_OFF:
    default:
        return "off";
    }
}

static bool try_parse_effect_name(const char *text, c3_ws2812_effect_t *effect)
{
    if (text == NULL || effect == NULL) {
        return false;
    }

    if (strcmp(text, "off") == 0 || strcmp(text, "stop") == 0 || strcmp(text, "clear") == 0 ||
        strcmp(text, "none") == 0) {
        *effect = C3_WS2812_EFFECT_OFF;
        return true;
    }
    if (strcmp(text, "rainbow") == 0) {
        *effect = C3_WS2812_EFFECT_RAINBOW;
        return true;
    }
    if (strcmp(text, "particles") == 0 || strcmp(text, "particle") == 0 || strcmp(text, "spark") == 0) {
        *effect = C3_WS2812_EFFECT_PARTICLES;
        return true;
    }
    if (strcmp(text, "siri") == 0) {
        *effect = C3_WS2812_EFFECT_SIRI;
        return true;
    }
    if (strcmp(text, "boot") == 0) {
        *effect = C3_WS2812_EFFECT_BOOT;
        return true;
    }
    if (strcmp(text, "wifi_connecting") == 0 || strcmp(text, "wifi") == 0 || strcmp(text, "connecting") == 0) {
        *effect = C3_WS2812_EFFECT_WIFI_CONNECTING;
        return true;
    }
    if (strcmp(text, "mqtt_online") == 0 || strcmp(text, "mqtt") == 0 || strcmp(text, "online") == 0) {
        *effect = C3_WS2812_EFFECT_MQTT_ONLINE;
        return true;
    }

    return false;
}

static uint16_t default_hue_for_effect(c3_ws2812_effect_t effect)
{
    switch (effect) {
    case C3_WS2812_EFFECT_BOOT:
        return 210u;
    case C3_WS2812_EFFECT_WIFI_CONNECTING:
        return 32u;
    case C3_WS2812_EFFECT_MQTT_ONLINE:
        return 145u;
    case C3_WS2812_EFFECT_OFF:
    case C3_WS2812_EFFECT_RAINBOW:
    case C3_WS2812_EFFECT_PARTICLES:
    case C3_WS2812_EFFECT_SIRI:
    default:
        return CONFIG_C3_WS2812_EFFECT_DEFAULT_HUE;
    }
}

static uint16_t default_speed_for_effect(c3_ws2812_effect_t effect)
{
    switch (effect) {
    case C3_WS2812_EFFECT_BOOT:
        return 45u;
    case C3_WS2812_EFFECT_WIFI_CONNECTING:
        return 70u;
    case C3_WS2812_EFFECT_MQTT_ONLINE:
        return 90u;
    case C3_WS2812_EFFECT_OFF:
    case C3_WS2812_EFFECT_RAINBOW:
    case C3_WS2812_EFFECT_PARTICLES:
    case C3_WS2812_EFFECT_SIRI:
    default:
        return CONFIG_C3_WS2812_EFFECT_DEFAULT_SPEED_MS;
    }
}

static uint8_t default_brightness_for_effect(c3_ws2812_effect_t effect)
{
    switch (effect) {
    case C3_WS2812_EFFECT_BOOT:
        return 255u;
    case C3_WS2812_EFFECT_WIFI_CONNECTING:
        return 220u;
    case C3_WS2812_EFFECT_MQTT_ONLINE:
        return 180u;
    case C3_WS2812_EFFECT_OFF:
    case C3_WS2812_EFFECT_RAINBOW:
    case C3_WS2812_EFFECT_PARTICLES:
    case C3_WS2812_EFFECT_SIRI:
    default:
        return (uint8_t)CONFIG_C3_WS2812_EFFECT_DEFAULT_BRIGHTNESS;
    }
}

static c3_ws2812_effect_config_t make_default_config(c3_ws2812_effect_t effect)
{
    c3_ws2812_effect_config_t config = {
        .effect = effect,
        .speed_ms = default_speed_for_effect(effect),
        .brightness = default_brightness_for_effect(effect),
        .hue = default_hue_for_effect(effect),
    };

    return config;
}

static uint32_t next_random_u32(void)
{
    s_state.rng_state = (1103515245u * s_state.rng_state) + 12345u;
    return s_state.rng_state;
}

static uint32_t random_range(uint32_t max_exclusive)
{
    if (max_exclusive == 0u) {
        return 0u;
    }
    return next_random_u32() % max_exclusive;
}

static size_t scale_led_steps(size_t led_count, size_t baseline_steps, size_t min_steps)
{
    size_t scaled_steps;

    if (led_count == 0u) {
        return 0u;
    }

    scaled_steps = (led_count * baseline_steps + (C3_WS2812_BASELINE_LED_COUNT - 1u)) /
                   C3_WS2812_BASELINE_LED_COUNT;
    if (scaled_steps < min_steps) {
        scaled_steps = min_steps;
    }
    if (scaled_steps > led_count) {
        scaled_steps = led_count;
    }

    return scaled_steps;
}

static float scale_led_span(size_t led_count, float baseline_span, float min_span)
{
    float scaled_span;

    if (led_count == 0u) {
        return 0.0f;
    }

    scaled_span = ((float)led_count * baseline_span) / (float)C3_WS2812_BASELINE_LED_COUNT;
    if (scaled_span < min_span) {
        scaled_span = min_span;
    }
    if (scaled_span > (float)led_count) {
        scaled_span = (float)led_count;
    }

    return scaled_span;
}

static size_t get_active_particle_count(size_t led_count)
{
    size_t particle_count = scale_led_steps(led_count, 4u, 4u);

    if (particle_count > C3_WS2812_PARTICLE_MAX_COUNT) {
        particle_count = C3_WS2812_PARTICLE_MAX_COUNT;
    }

    return particle_count;
}

static esp_err_t ensure_particle_accum_buffer(size_t led_count)
{
    float *new_buffer;

    if (led_count == 0u) {
        return ESP_ERR_INVALID_SIZE;
    }

    if (s_state.particle_accum_capacity >= led_count && s_state.particle_accum_buffer != NULL) {
        return ESP_OK;
    }

    new_buffer = calloc(led_count * 3u, sizeof(float));
    if (new_buffer == NULL) {
        return ESP_ERR_NO_MEM;
    }

    free(s_state.particle_accum_buffer);
    s_state.particle_accum_buffer = new_buffer;
    s_state.particle_accum_capacity = led_count;
    return ESP_OK;
}

static void hsv_to_rgb(uint16_t hue, uint8_t saturation, uint8_t value, uint8_t *red, uint8_t *green, uint8_t *blue)
{
    float hue_sector;
    float chroma;
    float secondary;
    float match_value;
    float red_f = 0.0f;
    float green_f = 0.0f;
    float blue_f = 0.0f;
    float sat_f = (float)saturation / 255.0f;
    float value_f = (float)value / 255.0f;
    float hue_f = (float)(hue % 360u);

    if (saturation == 0u) {
        *red = value;
        *green = value;
        *blue = value;
        return;
    }

    chroma = value_f * sat_f;
    hue_sector = hue_f / 60.0f;
    secondary = chroma * (1.0f - fabsf(fmodf(hue_sector, 2.0f) - 1.0f));
    match_value = value_f - chroma;

    if (hue_sector < 1.0f) {
        red_f = chroma;
        green_f = secondary;
    } else if (hue_sector < 2.0f) {
        red_f = secondary;
        green_f = chroma;
    } else if (hue_sector < 3.0f) {
        green_f = chroma;
        blue_f = secondary;
    } else if (hue_sector < 4.0f) {
        green_f = secondary;
        blue_f = chroma;
    } else if (hue_sector < 5.0f) {
        red_f = secondary;
        blue_f = chroma;
    } else {
        red_f = chroma;
        blue_f = secondary;
    }

    *red = (uint8_t)((red_f + match_value) * 255.0f);
    *green = (uint8_t)((green_f + match_value) * 255.0f);
    *blue = (uint8_t)((blue_f + match_value) * 255.0f);
}

static uint8_t scale_app_brightness(uint8_t value)
{
    return (uint8_t)(((uint32_t)value * (uint32_t)s_state.active_config.brightness) / 255u);
}

static esp_err_t set_pixel_hsv_scaled(size_t index, uint16_t hue, uint8_t saturation, uint8_t value)
{
    uint8_t red;
    uint8_t green;
    uint8_t blue;

    hsv_to_rgb(hue, saturation, scale_app_brightness(value), &red, &green, &blue);
    return c3_ws2812_service_set_pixel(index, red, green, blue);
}

static float wrap_distance(float a, float b, float ring_size)
{
    float distance = fabsf(a - b);

    if (distance > (ring_size * 0.5f)) {
        distance = ring_size - distance;
    }

    return distance;
}

static esp_err_t extract_json_string_value(const char *payload,
                                           const char *key,
                                           char *value_buffer,
                                           size_t value_buffer_size)
{
    char pattern[32];
    const char *key_pos;
    const char *colon_pos;
    const char *value_start;
    const char *value_end;
    size_t copy_len;

    snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    key_pos = strstr(payload, pattern);
    if (key_pos == NULL) {
        return ESP_ERR_NOT_FOUND;
    }

    colon_pos = strchr(key_pos + strlen(pattern), ':');
    if (colon_pos == NULL) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    value_start = colon_pos + 1;
    while (*value_start != '\0' && isspace((unsigned char)*value_start)) {
        value_start++;
    }
    if (*value_start != '"') {
        return ESP_ERR_INVALID_RESPONSE;
    }
    value_start++;

    value_end = strchr(value_start, '"');
    if (value_end == NULL) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    copy_len = (size_t)(value_end - value_start);
    if (copy_len >= value_buffer_size) {
        return ESP_ERR_INVALID_SIZE;
    }

    memcpy(value_buffer, value_start, copy_len);
    value_buffer[copy_len] = '\0';
    return ESP_OK;
}

static esp_err_t extract_json_int_value(const char *payload, const char *key, int *value)
{
    char pattern[32];
    const char *key_pos;
    const char *colon_pos;
    char *end_ptr;
    long parsed_value;

    snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    key_pos = strstr(payload, pattern);
    if (key_pos == NULL) {
        return ESP_ERR_NOT_FOUND;
    }

    colon_pos = strchr(key_pos + strlen(pattern), ':');
    if (colon_pos == NULL) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    colon_pos++;
    while (*colon_pos != '\0' && isspace((unsigned char)*colon_pos)) {
        colon_pos++;
    }

    parsed_value = strtol(colon_pos, &end_ptr, 10);
    if (end_ptr == colon_pos) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    *value = (int)parsed_value;
    return ESP_OK;
}

static void parse_key_value_token(char *token, c3_ws2812_command_request_t *request)
{
    char *separator = strchr(token, '=');

    if (separator == NULL) {
        separator = strchr(token, ':');
    }
    if (separator == NULL) {
        return;
    }

    *separator = '\0';
    separator++;

    if (strcmp(token, "speed") == 0 || strcmp(token, "speed_ms") == 0) {
        request->has_speed = true;
        request->speed_ms = parse_uint16_clamped(separator, 10u, 1000u);
        return;
    }
    if (strcmp(token, "brightness") == 0) {
        request->has_brightness = true;
        request->brightness = (uint8_t)parse_uint16_clamped(separator, 0u, 255u);
        return;
    }
    if (strcmp(token, "hue") == 0 || strcmp(token, "color") == 0) {
        request->has_hue = true;
        request->hue = parse_uint16_clamped(separator, 0u, 360u);
        return;
    }
    if ((strcmp(token, "effect") == 0 || strcmp(token, "mode") == 0 || strcmp(token, "preset") == 0) &&
        try_parse_effect_name(separator, &request->effect)) {
        request->has_effect = true;
        return;
    }

    request->is_invalid = true;
}

static void parse_string_command_request(char *payload, c3_ws2812_command_request_t *request)
{
    char *context = NULL;
    char *token = strtok_r(payload, " ,;", &context);

    while (token != NULL) {
        if (strcmp(token, "status") == 0 || strcmp(token, "state") == 0 || strcmp(token, "list") == 0) {
            request->is_status = true;
        } else if (strchr(token, '=') != NULL || strchr(token, ':') != NULL) {
            parse_key_value_token(token, request);
        } else if (!request->has_effect && try_parse_effect_name(token, &request->effect)) {
            request->has_effect = true;
        } else {
            request->is_invalid = true;
        }

        token = strtok_r(NULL, " ,;", &context);
    }
}

static void parse_json_command_request(const char *payload, c3_ws2812_command_request_t *request)
{
    char effect_buffer[32];
    int int_value;

    if (extract_json_string_value(payload, "effect", effect_buffer, sizeof(effect_buffer)) == ESP_OK ||
        extract_json_string_value(payload, "mode", effect_buffer, sizeof(effect_buffer)) == ESP_OK ||
        extract_json_string_value(payload, "preset", effect_buffer, sizeof(effect_buffer)) == ESP_OK) {
        if (strcmp(effect_buffer, "status") == 0 || strcmp(effect_buffer, "state") == 0 ||
            strcmp(effect_buffer, "list") == 0) {
            request->is_status = true;
        } else if (try_parse_effect_name(effect_buffer, &request->effect)) {
            request->has_effect = true;
        } else {
            request->is_invalid = true;
        }
    }

    if (extract_json_int_value(payload, "speed", &int_value) == ESP_OK ||
        extract_json_int_value(payload, "speed_ms", &int_value) == ESP_OK) {
        request->has_speed = true;
        request->speed_ms = clamp_int_to_u16(int_value, 10u, 1000u);
    }
    if (extract_json_int_value(payload, "brightness", &int_value) == ESP_OK) {
        request->has_brightness = true;
        request->brightness = (uint8_t)clamp_int_to_u16(int_value, 0u, 255u);
    }
    if (extract_json_int_value(payload, "hue", &int_value) == ESP_OK ||
        extract_json_int_value(payload, "color", &int_value) == ESP_OK) {
        request->has_hue = true;
        request->hue = clamp_int_to_u16(int_value, 0u, 360u);
    }

    if (strstr(payload, "\"status\"") != NULL || strstr(payload, "\"list\"") != NULL) {
        request->is_status = true;
    }
}

static void parse_command_request(char *payload, c3_ws2812_command_request_t *request)
{
    memset(request, 0, sizeof(*request));

    if (payload[0] == '\0') {
        request->is_status = true;
        return;
    }

    if (payload[0] == '{') {
        parse_json_command_request(payload, request);
    } else {
        parse_string_command_request(payload, request);
    }
}

static void reset_particles_locked(void)
{
    size_t index;

    for (index = 0; index < (sizeof(s_state.particles) / sizeof(s_state.particles[0])); ++index) {
        s_state.particles[index].position = 0.0f;
        s_state.particles[index].velocity = 0.0f;
        s_state.particles[index].hue = 0u;
        s_state.particles[index].intensity = 0u;
        s_state.particles[index].ttl = 0u;
    }
}

static void set_effect_locked(const c3_ws2812_effect_config_t *config)
{
    s_state.active_config = *config;
    s_state.frame_index = 0u;
    reset_particles_locked();
}

static void respawn_particle_locked(size_t index)
{
    c3_ws2812_particle_t *particle = &s_state.particles[index];
    float velocity = 0.20f + ((float)random_range(80u) / 100.0f);

    particle->position = (float)random_range((uint32_t)c3_ws2812_service_get_count());
    particle->velocity = (random_range(2u) == 0u) ? velocity : -velocity;
    particle->hue = (uint16_t)((s_state.active_config.hue + random_range(120u)) % 360u);
    particle->intensity = (uint8_t)(180u + random_range(76u));
    particle->ttl = (uint8_t)(14u + random_range(20u));
}

static esp_err_t render_rainbow_effect_locked(void)
{
    size_t led_count = c3_ws2812_service_get_count();
    float breathe_wave = 0.5f + (0.5f * sinf((float)s_state.frame_index * 0.12f));
    uint8_t value = (uint8_t)(50.0f + (205.0f * breathe_wave));
    size_t index;
    esp_err_t err;

    for (index = 0; index < led_count; ++index) {
        uint16_t hue = (uint16_t)fmodf((float)s_state.active_config.hue +
                                           ((float)s_state.frame_index * 9.0f) +
                                           (((float)index * 360.0f) / (float)led_count),
                                       360.0f);

        err = set_pixel_hsv_scaled(index, hue, 255u, value);
        if (err != ESP_OK) {
            return err;
        }
    }

    return c3_ws2812_service_refresh();
}

static esp_err_t render_particles_effect_locked(void)
{
    size_t led_count = c3_ws2812_service_get_count();
    size_t particle_count = get_active_particle_count(led_count);
    float *red_accum;
    float *green_accum;
    float *blue_accum;
    size_t particle_index;
    size_t index;
    esp_err_t err;

    err = ensure_particle_accum_buffer(led_count);
    if (err != ESP_OK) {
        return err;
    }

    red_accum = s_state.particle_accum_buffer;
    green_accum = red_accum + led_count;
    blue_accum = green_accum + led_count;
    memset(s_state.particle_accum_buffer, 0, sizeof(float) * led_count * 3u);

    for (particle_index = 0; particle_index < particle_count; ++particle_index) {
        c3_ws2812_particle_t *particle = &s_state.particles[particle_index];
        uint8_t red;
        uint8_t green;
        uint8_t blue;
        size_t base_index;
        size_t next_index;
        float fraction;
        float primary_weight;
        float secondary_weight;

        if (particle->ttl == 0u) {
            respawn_particle_locked(particle_index);
        } else {
            particle->position += particle->velocity;
            while (particle->position < 0.0f) {
                particle->position += (float)led_count;
            }
            while (particle->position >= (float)led_count) {
                particle->position -= (float)led_count;
            }
            if (particle->intensity > 12u) {
                particle->intensity = (uint8_t)((particle->intensity * 235u) / 256u);
            }
            particle->ttl--;
        }

        hsv_to_rgb(particle->hue, 220u, scale_app_brightness(particle->intensity), &red, &green, &blue);
        base_index = (size_t)particle->position;
        next_index = (base_index + 1u) % led_count;
        fraction = particle->position - (float)base_index;
        primary_weight = 1.0f - fraction;
        secondary_weight = fraction;

        red_accum[base_index] += (float)red * primary_weight;
        green_accum[base_index] += (float)green * primary_weight;
        blue_accum[base_index] += (float)blue * primary_weight;
        red_accum[next_index] += (float)red * secondary_weight;
        green_accum[next_index] += (float)green * secondary_weight;
        blue_accum[next_index] += (float)blue * secondary_weight;
    }

    for (index = 0; index < led_count; ++index) {
        err = c3_ws2812_service_set_pixel(index,
                                          (uint8_t)fminf(red_accum[index], 255.0f),
                                          (uint8_t)fminf(green_accum[index], 255.0f),
                                          (uint8_t)fminf(blue_accum[index], 255.0f));
        if (err != ESP_OK) {
            return err;
        }
    }

    return c3_ws2812_service_refresh();
}

static esp_err_t render_siri_effect_locked(void)
{
    static const int16_t hue_offsets[] = { 0, 28, 210, 255, 318 };
    size_t led_count = c3_ws2812_service_get_count();
    float center = fmodf((float)s_state.frame_index * 0.18f, (float)led_count);
    float width = scale_led_span(led_count, 1.8f, 1.8f);
    size_t index;
    esp_err_t err;

    for (index = 0; index < led_count; ++index) {
        float red_accum = 0.0f;
        float green_accum = 0.0f;
        float blue_accum = 0.0f;
        size_t palette_index;

        for (palette_index = 0; palette_index < (sizeof(hue_offsets) / sizeof(hue_offsets[0])); ++palette_index) {
            float orbital_offset = ((float)palette_index * (float)led_count) /
                                   (float)(sizeof(hue_offsets) / sizeof(hue_offsets[0]));
            float wave_center = fmodf(center + orbital_offset +
                                          (0.7f * sinf(((float)s_state.frame_index * 0.05f) +
                                                       ((float)palette_index * 0.8f))),
                                      (float)led_count);
            float distance = wrap_distance((float)index, wave_center, (float)led_count);
            float amplitude = 0.30f +
                              (0.70f * (0.5f +
                                        (0.5f * sinf(((float)s_state.frame_index * 0.09f) +
                                                     ((float)palette_index * 1.3f)))));
            float normalized = fmaxf(0.0f, 1.0f - (distance / width));
            float weight = amplitude * normalized * normalized;
            uint8_t red;
            uint8_t green;
            uint8_t blue;
            uint16_t hue = (uint16_t)((s_state.active_config.hue + hue_offsets[palette_index] + 360) % 360);

            hsv_to_rgb(hue, 220u, scale_app_brightness(255u), &red, &green, &blue);
            red_accum += (float)red * weight;
            green_accum += (float)green * weight;
            blue_accum += (float)blue * weight;
        }

        err = c3_ws2812_service_set_pixel(index,
                          (uint8_t)fminf(red_accum, 255.0f),
                          (uint8_t)fminf(green_accum, 255.0f),
                          (uint8_t)fminf(blue_accum, 255.0f));
        if (err != ESP_OK) {
            return err;
        }
    }

    return c3_ws2812_service_refresh();
}

static esp_err_t render_boot_effect_locked(void)
{
    size_t led_count = c3_ws2812_service_get_count();
    float head_position = fmodf((float)s_state.frame_index * 0.45f, (float)(led_count * 2u));
    float width = scale_led_span(led_count, 2.4f, 2.4f);
    size_t index;
    esp_err_t err;

    for (index = 0; index < led_count; ++index) {
        float distance = fabsf((float)index - head_position);
        float weight = fmaxf(0.0f, 1.0f - (distance / width));
        uint8_t value = (uint8_t)(255.0f * weight);

        err = set_pixel_hsv_scaled(index, s_state.active_config.hue, 220u, value);
        if (err != ESP_OK) {
            return err;
        }
    }

    return c3_ws2812_service_refresh();
}

static esp_err_t render_wifi_connecting_effect_locked(void)
{
    size_t led_count = c3_ws2812_service_get_count();
    size_t head_index = (size_t)(s_state.frame_index % led_count);
    size_t trail_span = scale_led_steps(led_count, 3u, 3u);
    size_t index;
    esp_err_t err;

    for (index = 0; index < led_count; ++index) {
        size_t trail = (head_index + led_count - index) % led_count;
        uint8_t value = 0u;

        if (trail < trail_span) {
            float weight = 1.0f - ((float)trail / (float)trail_span);
            value = (uint8_t)(255.0f * weight * weight);
        }

        err = set_pixel_hsv_scaled(index, s_state.active_config.hue, 255u, value);
        if (err != ESP_OK) {
            return err;
        }
    }

    return c3_ws2812_service_refresh();
}

static esp_err_t render_mqtt_online_effect_locked(void)
{
    size_t led_count = c3_ws2812_service_get_count();
    float pulse = 0.5f + (0.5f * sinf((float)s_state.frame_index * 0.20f));
    uint8_t base_value = (uint8_t)(90.0f + (110.0f * pulse));
    size_t index;
    esp_err_t err;

    for (index = 0; index < led_count; ++index) {
        float local_pulse = 0.75f +
                            (0.25f * sinf(((float)s_state.frame_index * 0.20f) +
                                          (((float)index * 6.2831853f) / (float)led_count)));
        uint8_t value = (uint8_t)((float)base_value * local_pulse);

        err = set_pixel_hsv_scaled(index, s_state.active_config.hue, 190u, value);
        if (err != ESP_OK) {
            return err;
        }
    }

    return c3_ws2812_service_refresh();
}

static esp_err_t render_active_effect_locked(void)
{
    switch (s_state.active_config.effect) {
    case C3_WS2812_EFFECT_RAINBOW:
        return render_rainbow_effect_locked();
    case C3_WS2812_EFFECT_PARTICLES:
        return render_particles_effect_locked();
    case C3_WS2812_EFFECT_SIRI:
        return render_siri_effect_locked();
    case C3_WS2812_EFFECT_BOOT:
        return render_boot_effect_locked();
    case C3_WS2812_EFFECT_WIFI_CONNECTING:
        return render_wifi_connecting_effect_locked();
    case C3_WS2812_EFFECT_MQTT_ONLINE:
        return render_mqtt_online_effect_locked();
    case C3_WS2812_EFFECT_OFF:
    default:
        return ESP_OK;
    }
}

static void ws2812_apps_task(void *arg)
{
    uint16_t frame_interval_ms = CONFIG_C3_WS2812_EFFECT_DEFAULT_SPEED_MS;

    (void)arg;

    while (true) {
        if (xSemaphoreTake(s_state.lock, portMAX_DELAY) == pdTRUE) {
            frame_interval_ms = s_state.active_config.speed_ms;
            if (s_state.active_config.effect != C3_WS2812_EFFECT_OFF) {
                esp_err_t err = render_active_effect_locked();

                if (err != ESP_OK) {
                    ESP_LOGW(TAG, "WS2812 effect render failed: %s", esp_err_to_name(err));
                } else {
                    s_state.frame_index++;
                }
            }
            xSemaphoreGive(s_state.lock);
        }

        vTaskDelay(pdMS_TO_TICKS(frame_interval_ms));
    }
}

static void build_status_response(char *response_json, size_t response_json_size, const char *result)
{
    snprintf(response_json,
             response_json_size,
             "{\"result\":\"%s\",\"effect\":\"%s\",\"running\":%s,\"speed_ms\":%u,\"brightness\":%u,\"hue\":%u,\"available\":[\"off\",\"rainbow\",\"particles\",\"siri\",\"boot\",\"wifi_connecting\",\"mqtt_online\"]}",
             result,
             c3_ws2812_apps_get_active_effect_name(),
             c3_ws2812_apps_is_running() ? "true" : "false",
             (unsigned)c3_ws2812_apps_get_active_speed_ms(),
             (unsigned)c3_ws2812_apps_get_active_brightness(),
             (unsigned)c3_ws2812_apps_get_active_hue());
}

static esp_err_t apply_effect_config(const c3_ws2812_effect_config_t *config)
{
    esp_err_t render_err;

    if (config == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (!c3_ws2812_service_is_enabled() || !c3_ws2812_service_is_ready()) {
        return ESP_ERR_INVALID_STATE;
    }

    if (xSemaphoreTake(s_state.lock, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }

    set_effect_locked(config);

    if (config->effect == C3_WS2812_EFFECT_OFF) {
        render_err = c3_ws2812_service_clear();
    } else {
        render_err = render_active_effect_locked();
        if (render_err == ESP_OK) {
            s_state.frame_index = 1u;
        }
    }

    xSemaphoreGive(s_state.lock);
    return render_err;
}

esp_err_t c3_ws2812_apps_init(void)
{
    BaseType_t task_created;
    c3_ws2812_effect_config_t initial_config = make_default_config(C3_WS2812_EFFECT_OFF);

    if (s_state.initialized) {
        return ESP_OK;
    }

    s_state.lock = xSemaphoreCreateMutex();
    if (s_state.lock == NULL) {
        return ESP_ERR_NO_MEM;
    }

    set_effect_locked(&initial_config);
    s_state.initialized = true;

    if (!c3_ws2812_service_is_enabled() || !c3_ws2812_service_is_ready()) {
        return ESP_OK;
    }

    task_created = xTaskCreate(ws2812_apps_task,
                               "c3_ws2812_fx",
                               C3_WS2812_APPS_TASK_STACK_SIZE,
                               NULL,
                               C3_WS2812_APPS_TASK_PRIORITY,
                               &s_state.task_handle);
    if (task_created != pdPASS) {
        s_state.task_handle = NULL;
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "WS2812 effects task ready");
    return ESP_OK;
}

esp_err_t c3_ws2812_apps_apply_effect(const char *effect_name_text)
{
    c3_ws2812_effect_t effect;
    c3_ws2812_effect_config_t config;

    if (effect_name_text == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (!try_parse_effect_name(effect_name_text, &effect)) {
        return ESP_ERR_INVALID_ARG;
    }

    config = make_default_config(effect);
    return apply_effect_config(&config);
}

bool c3_ws2812_apps_is_running(void)
{
    return s_state.active_config.effect != C3_WS2812_EFFECT_OFF;
}

const char *c3_ws2812_apps_get_active_effect_name(void)
{
    return effect_name(s_state.active_config.effect);
}

uint16_t c3_ws2812_apps_get_active_speed_ms(void)
{
    return s_state.active_config.speed_ms;
}

uint8_t c3_ws2812_apps_get_active_brightness(void)
{
    return s_state.active_config.brightness;
}

uint16_t c3_ws2812_apps_get_active_hue(void)
{
    return s_state.active_config.hue;
}

esp_err_t c3_ws2812_apps_handle_command(const char *subject,
                                        const char *payload,
                                        bool *handled,
                                        char *response_json,
                                        size_t response_json_size)
{
    char normalized_payload[192];
    c3_ws2812_command_request_t request;
    c3_ws2812_effect_config_t next_config;
    esp_err_t render_err;

    if (handled == NULL || response_json == NULL || response_json_size == 0u) {
        return ESP_ERR_INVALID_ARG;
    }

    *handled = false;
    response_json[0] = '\0';

    if (!is_ws2812_subject(subject)) {
        return ESP_OK;
    }

    *handled = true;

    if (!c3_ws2812_service_is_enabled() || !c3_ws2812_service_is_ready()) {
        snprintf(response_json,
                 response_json_size,
                 "{\"result\":\"unavailable\",\"effect\":\"off\",\"running\":false,\"reason\":\"ws2812_not_ready\"}");
        return ESP_OK;
    }

    normalize_payload(normalized_payload, sizeof(normalized_payload), payload);
    parse_command_request(normalized_payload, &request);

    if (request.is_status) {
        build_status_response(response_json, response_json_size, "ok");
        return ESP_OK;
    }
    if (request.is_invalid) {
        build_status_response(response_json, response_json_size, "invalid_command");
        return ESP_OK;
    }

    if (request.has_effect) {
        next_config = make_default_config(request.effect);
    } else {
        next_config = s_state.active_config;
    }
    if (request.has_speed) {
        next_config.speed_ms = request.speed_ms;
    }
    if (request.has_brightness) {
        next_config.brightness = request.brightness;
    }
    if (request.has_hue) {
        next_config.hue = request.hue;
    }

    render_err = apply_effect_config(&next_config);

    if (render_err != ESP_OK) {
        return render_err;
    }

    build_status_response(response_json, response_json_size, "ok");
    return ESP_OK;
}