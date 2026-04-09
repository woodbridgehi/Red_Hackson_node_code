#pragma once

#include <Arduino.h>
#include "esp_camera.h"

#ifndef WIFI_SSID
#define WIFI_SSID "ladygaga"
#endif

#ifndef WIFI_PASSWORD
#define WIFI_PASSWORD "19970401"
#endif

namespace AppConfig {

constexpr char kWifiSsid[] = WIFI_SSID;
constexpr char kWifiPassword[] = WIFI_PASSWORD;

constexpr uint16_t kDiscoveryPort = 40000;
constexpr uint16_t kDefaultLeaseSeconds = 6;
constexpr uint16_t kStreamingTcpPort = 5000;

constexpr uint32_t kWifiConnectTimeoutMs = 15000;
constexpr uint32_t kWifiStartDelayMs = 750;
constexpr uint32_t kFrameIntervalMs = 5000;
constexpr uint32_t kTcpSettleDelayMs = 250;
constexpr uint32_t kRegistrationSendTimeoutMs = 2000;
constexpr uint32_t kSocketSendTimeoutMs = 5000;
constexpr uint32_t kTcpConnectTimeoutMs = 3000;
constexpr uint32_t kInitialBackoffMs = 1000;
constexpr uint32_t kMaxBackoffMs = 15000;

constexpr uint8_t kMaxCameraInitAttempts = 3;
constexpr uint8_t kMaxCaptureFailures = 5;
constexpr uint8_t kMaxSendFailures = 3;

constexpr framesize_t kCameraFrameSize = FRAMESIZE_SVGA;
constexpr pixformat_t kPixelFormat = PIXFORMAT_JPEG;
constexpr int kCameraXclkHz = 10000000;
constexpr int kJpegQuality = 15;
constexpr int kFrameBufferCount = 1;

}  // namespace AppConfig