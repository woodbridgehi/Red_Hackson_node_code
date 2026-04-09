# ESP32-C3 Unified Node Rectification Plan

**Date:** 2026-04-08  
**Scope:** ESP32-C3 nodes only  
**Reference:** [ESP32_AI_Hub_Interface_Spec.md](g:/workspace/HM/Hackson/c3_sensor/skills/ESP32_AI_Hub_Interface_Spec.md)

## 1. Goal

Build a single ESP32-C3 firmware architecture that can support multiple sensor node types with one codebase, while selecting the target sensor at compile time through Kconfig.

The unified firmware should standardize:

- Wi-Fi setup
- MQTT connection and topic conventions
- node identity generation
- common device info collection
- LED and command handling
- sensor driver lifecycle
- message envelope and telemetry publishing

The immediate target is not "one binary auto-supports all hardware at runtime". The recommended target is "one codebase, one selected sensor profile per build".

## 2. Feasibility Conclusion

This is feasible and is the right direction for the current repository.

Reasons:

- Current project is still small and centered around one `main` program, so restructuring cost is low.
- ESP32-C3 is suitable for sensor nodes with MQTT uplink, but not suitable for a large runtime plugin system.
- Compile-time selection via Kconfig is simpler, more stable, and more resource-efficient than runtime auto-detection.
- The existing interface spec already defines a usable MQTT topic model and common node metadata model.

## 3. Recommended Architecture

Use a layered architecture with strict separation between:

1. platform common services
2. node protocol and MQTT abstraction
3. sensor adapters
4. application entry

Recommended layout:

```text
main/
  app_main.c
  Kconfig.projbuild

components/
  c3_platform/
    include/c3_device_info.h
    include/c3_wifi_service.h
    include/c3_led_service.h
    c3_device_info.c
    c3_wifi_service.c
    c3_led_service.c

  c3_mqtt/
    include/c3_mqtt_service.h
    include/c3_topic_builder.h
    include/c3_message_codec.h
    c3_mqtt_service.c
    c3_topic_builder.c
    c3_message_codec.c

  sensor_common/
    include/sensor_driver.h
    sensor_registry.c

  sensor_led/
    sensor_led_node.c

  sensor_env_aht20/
    sensor_env_aht20.c

  sensor_imu_mpu6050/
    sensor_imu_mpu6050.c

  sensor_pir/
    sensor_pir.c

  sensor_gas_sgp30/
    sensor_gas_sgp30.c

  sensor_hrox_max30102/
    sensor_hrox_max30102.c
```

## 4. Two Alternative Paths

### Option A: One codebase, one sensor profile per build

Characteristics:

- select one sensor node type in Kconfig
- compile only the required driver and dependencies
- smallest firmware size
- clearest maintenance boundary

Pros:

- best fit for ESP32-C3 resource limits
- easy to reason about and debug
- avoids dead code and unnecessary drivers
- clean release matrix

Cons:

- one firmware image cannot be flashed onto every hardware variant without rebuilding

### Option B: One codebase, multiple sensor drivers compiled in, runtime selection by config

Characteristics:

- compile multiple drivers
- use Kconfig or NVS to decide which one is active at runtime

Pros:

- flexible in lab environments
- easier if the hardware variants are nearly identical

Cons:

- wastes flash and RAM
- increases initialization complexity
- larger test matrix
- worse fit for low-cost sensor nodes

### Recommendation

Choose **Option A** first.

That gives you a unified program architecture without forcing a heavyweight runtime abstraction that ESP32-C3 does not need.

## 5. Core Design Decisions

### 5.1 Single codebase, compile-time sensor selection

Use a `choice` block in Kconfig:

```kconfig
choice C3_SENSOR_PROFILE
    prompt "Sensor profile"
    default C3_SENSOR_PROFILE_LED

    config C3_SENSOR_PROFILE_LED
        bool "LED test node"

    config C3_SENSOR_PROFILE_ENV_AHT20
        bool "AHT20 environment node"

    config C3_SENSOR_PROFILE_IMU_MPU6050
        bool "MPU6050 IMU node"

    config C3_SENSOR_PROFILE_PIR
        bool "PIR motion node"

    config C3_SENSOR_PROFILE_GAS_SGP30
        bool "SGP30 gas node"

    config C3_SENSOR_PROFILE_HROX_MAX30102
        bool "MAX30102 heart-rate and SpO2 node"
endchoice
```

Each profile can then expose its own secondary options, such as I2C pins, sample rate, thresholds, and publish interval.

### 5.2 Unified sensor driver interface

All sensor implementations should conform to one interface.

Recommended C interface:

```c
typedef struct {
    const char *type_code;
    esp_err_t (*init)(void);
    esp_err_t (*start)(void);
    esp_err_t (*poll)(char *json_buffer, size_t buffer_size);
    esp_err_t (*handle_command)(const char *subject, const char *json_payload);
} sensor_driver_t;

const sensor_driver_t *sensor_registry_get_active(void);
```

Design rule:

- `init()` handles bus and hardware setup
- `start()` performs one-time startup or task creation
- `poll()` produces the sensor payload in unified JSON form
- `handle_command()` processes sensor-specific commands if needed

### 5.3 Unified MQTT service

Wrap MQTT behind one internal service. Sensor drivers should not call ESP-IDF MQTT APIs directly.

Recommended service responsibilities:

- broker connect/disconnect and reconnect
- online/offline and heartbeat publishing
- command subscription and routing
- message envelope construction
- topic naming based on node identity
- LWT support

Recommended API surface:

```c
esp_err_t c3_mqtt_service_init(void);
esp_err_t c3_mqtt_service_start(void);
esp_err_t c3_mqtt_publish_status(const char *subject, const char *payload_json, int qos, bool retain);
esp_err_t c3_mqtt_publish_sensor(const char *subject, const char *payload_json, int qos);
esp_err_t c3_mqtt_publish_event(const char *subject, const char *payload_json, int qos);
esp_err_t c3_mqtt_publish_resp(const char *subject, const char *payload_json, int qos);
esp_err_t c3_mqtt_register_command_handler(void (*handler)(const char *topic, const char *payload));
```

### 5.4 Common device information service

Create a common service to expose device identity and runtime information.

Recommended API:

```c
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
const char *c3_device_get_node_id(void);
const char *c3_device_get_type_code(void);
```

Important note:

- ESP32-C3 does not provide a traditional UUID in the same sense as some MCU families.
- The practical stable identifier should be derived from the eFuse MAC.
- `chip_uid` should be defined as a deterministic string derived from MAC and chip model, not a random runtime UUID.

Recommended format:

- `mac`: `AA:BB:CC:DD:EE:FF`
- `node_id`: `{type_code}_{mac_suffix_6}`
- `chip_uid`: `esp32c3-aabbccddeeff`

This stays aligned with the existing interface spec.

## 6. Kconfig Rectification Plan

Current repository already uses Kconfig for Wi-Fi and MQTT broker settings. This should be expanded into three groups.

### 6.1 Node identity and build profile

- sensor profile choice
- node type override, if needed for testing
- firmware version string
- heartbeat period
- sensor report period

### 6.2 Network and MQTT

- Wi-Fi SSID
- Wi-Fi password
- MQTT broker URI
- MQTT username and password, optional
- MQTT root topic prefix, default `aihub`
- keepalive interval
- offline retain enable

### 6.3 Hardware profile

- status LED pin, default GPIO8
- LED active level
- I2C SDA/SCL pins
- UART pins if used by a sensor
- sample interval and threshold values per sensor profile

Recommendation:

- move away from hardcoded demo topics like `/c3_sensor/demo/in`
- adopt topic generation from the interface spec, based on `aihub/{scope}/{node_id}/{subject}`

## 7. MQTT Topic and Message Strategy

Use the topic conventions already defined in the interface spec.

For C3 nodes, the baseline set should be:

- `aihub/status/{node_id}/online`
- `aihub/status/{node_id}/offline`
- `aihub/status/{node_id}/heartbeat`
- `aihub/sensor/{node_id}/data`
- `aihub/cmd/{node_id}/#`
- `aihub/resp/{node_id}/#`
- `aihub/event/{node_id}/#`

Use JSON envelope for every MQTT payload:

```json
{
  "v": 1,
  "ts": 1744123456789,
  "node_id": "env_a1b2c3",
  "msg_id": "00ab12cd",
  "type": "sensor_data",
  "payload": {
    "temperature_c": 23.5,
    "humidity_pct": 58.2
  }
}
```

Recommendation:

- do not continue mixing raw string command protocol with JSON in the long term
- keep string command compatibility only as a temporary developer convenience layer
- standardize production traffic on JSON only

## 8. Command Model Recommendation

Use one command router with common command subjects:

- `led`
- `info`
- `reboot`
- `net`
- `sensor_config`

Examples:

### LED control

Topic:

```text
aihub/cmd/env_a1b2c3/led
```

Payload:

```json
{
  "state": "on"
}
```

### Node info query

Topic:

```text
aihub/cmd/env_a1b2c3/info
```

Payload:

```json
{
  "query": "summary"
}
```

Response should be published to:

```text
aihub/resp/env_a1b2c3/info
```

## 9. Proposed Minimal Component Responsibilities

### c3_platform

Responsibilities:

- MAC and chip identity
- uptime and heap metrics
- Wi-Fi state query
- LED control
- restart reason

### c3_mqtt

Responsibilities:

- broker connection
- LWT
- topic generation
- envelope generation
- publish helpers
- command subscription

### sensor_common

Responsibilities:

- common driver interface
- active driver selection
- common telemetry scheduling

### sensor_xxx components

Responsibilities:

- hardware init
- sensor read
- payload generation
- optional sensor-specific command handling

## 10. Migration Path

### Phase 1: Foundation cleanup

- split current `hello_world_main.c` into platform, Wi-Fi, MQTT, and LED modules
- preserve current demo behavior
- keep GPIO8 LED and current public broker for smoke testing

### Phase 2: MQTT protocol normalization

- replace demo topics with spec-driven topics
- add message envelope builder
- add online, offline, heartbeat, and response flows

### Phase 3: Sensor abstraction

- add `sensor_driver_t`
- implement a `sensor_led` test profile first
- then port one real sensor, preferably the simplest I2C sensor

### Phase 4: Kconfig build profiles

- add sensor profile `choice`
- add per-profile pin and interval options
- ensure only the selected profile is compiled into the app

### Phase 5: Common command and info APIs

- add `info`, `reboot`, and `led` command handlers
- expose MAC, chip UID, RSSI, IP, free heap, uptime

### Phase 6: Sensor family rollout

- port AHT20
- port MPU6050
- port PIR
- port SGP30
- port MAX30102

## 11. Risks and Constraints

### Risk 1: Too much abstraction too early

Mitigation:

- keep the interface small
- support one active sensor profile only
- do not build a plugin system

### Risk 2: MQTT payload churn

Mitigation:

- adopt the existing spec as the single source of truth
- keep old demo topics only during transition

### Risk 3: Hardware-specific drivers diverge

Mitigation:

- isolate each sensor into its own component
- keep bus-specific code local to the sensor component

### Risk 4: Public broker instability or security

Mitigation:

- keep `broker.emqx.io` only for development and early integration
- reserve username, password, TLS, and broker override in Kconfig from day one

### Risk 5: Node identity inconsistency

Mitigation:

- centralize identity generation in one module
- never let sensor drivers build node IDs themselves

## 12. Recommended Next-Step Deliverables

If moving from plan to implementation, the first concrete deliverables should be:

1. create `components/c3_platform`
2. create `components/c3_mqtt`
3. move current Wi-Fi and LED logic out of `main`
4. convert current LED demo into `sensor_led`
5. add Kconfig `choice` for sensor profile
6. switch MQTT topics from demo topics to spec-derived topics

## 13. Final Recommendation

The right rectification direction is:

- **one unified C3 codebase**
- **one selected sensor profile per firmware build**
- **one shared MQTT abstraction layer**
- **one shared device info layer**
- **all configurable through Kconfig**
- **temporary use of the public broker `broker.emqx.io` for development**

This gives you a maintainable architecture without over-designing for runtime flexibility that the ESP32-C3 nodes do not actually need.