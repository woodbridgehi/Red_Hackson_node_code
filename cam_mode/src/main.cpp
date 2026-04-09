#include <Arduino.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <esp_mac.h>
#include "esp_camera.h"
#include "app_config.h"
#include "stream_protocol.h"

// AI-Thinker ESP32-CAM 引脚定义
#define PWDN_GPIO     32
#define RESET_GPIO    -1
#define XCLK_GPIO      0
#define SIOD_GPIO     26
#define SIOC_GPIO     27
#define Y9_GPIO       35
#define Y8_GPIO       34
#define Y7_GPIO       39
#define Y6_GPIO       36
#define Y5_GPIO       21
#define Y4_GPIO       19
#define Y3_GPIO       18
#define Y2_GPIO        5
#define VSYNC_GPIO    25
#define HREF_GPIO     23
#define PCLK_GPIO     22

namespace {

enum class DeviceState {
    kBoot,
    kCameraInit,
    kWifiJoin,
    kUdpListen,
    kTcpConnect,
    kStreaming,
    kBackoff,
};

WiFiUDP g_discoveryUdp;
WiFiClient g_streamClient;

DeviceState g_state = DeviceState::kBoot;
DeviceState g_backoffTargetState = DeviceState::kWifiJoin;

bool g_cameraInitialized = false;
bool g_udpBound = false;
bool g_wifiBeginIssued = false;
bool g_pendingDroppedFrame = false;

uint8_t g_deviceMac[6] = {};
uint32_t g_bootSessionId = 0;
uint32_t g_lastAnnouncementSequence = 0;
uint32_t g_frameSequence = 0;
uint8_t g_cameraInitAttempts = 0;
uint8_t g_captureFailures = 0;
uint8_t g_sendFailures = 0;

unsigned long g_stateDeadlineMs = 0;
unsigned long g_backoffDeadlineMs = 0;
unsigned long g_currentBackoffMs = AppConfig::kInitialBackoffMs;
unsigned long g_lastFrameSentMs = 0;
unsigned long g_masterLeaseDeadlineMs = 0;

IPAddress g_masterIp;
uint16_t g_masterTcpPort = 0;

const char *stateName(DeviceState state) {
    switch (state) {
        case DeviceState::kBoot:
            return "BOOT";
        case DeviceState::kCameraInit:
            return "CAMERA_INIT";
        case DeviceState::kWifiJoin:
            return "WIFI_JOIN";
        case DeviceState::kUdpListen:
            return "UDP_LISTEN";
        case DeviceState::kTcpConnect:
            return "TCP_CONNECT";
        case DeviceState::kStreaming:
            return "STREAMING";
        case DeviceState::kBackoff:
            return "BACKOFF";
    }
    return "UNKNOWN";
}

bool elapsedSince(unsigned long startMs, unsigned long durationMs) {
    return static_cast<unsigned long>(millis() - startMs) >= durationMs;
}

bool deadlineReached(unsigned long deadlineMs) {
    return static_cast<int32_t>(millis() - deadlineMs) >= 0;
}

bool credentialsConfigured() {
    return strcmp(AppConfig::kWifiSsid, "YOUR_WIFI_SSID") != 0 &&
           strcmp(AppConfig::kWifiPassword, "YOUR_WIFI_PASSWORD") != 0;
}

bool sequenceIsNewer(uint32_t incoming, uint32_t current) {
    return static_cast<int32_t>(incoming - current) > 0;
}

bool leaseActive() {
    return g_masterLeaseDeadlineMs != 0 && !deadlineReached(g_masterLeaseDeadlineMs);
}

void frameSizeToResolution(framesize_t frameSize, uint16_t &width, uint16_t &height) {
    switch (frameSize) {
        case FRAMESIZE_QQVGA:
            width = 160;
            height = 120;
            break;
        case FRAMESIZE_QVGA:
            width = 320;
            height = 240;
            break;
        case FRAMESIZE_CIF:
            width = 400;
            height = 296;
            break;
        case FRAMESIZE_VGA:
            width = 640;
            height = 480;
            break;
        case FRAMESIZE_SVGA:
            width = 800;
            height = 600;
            break;
        case FRAMESIZE_XGA:
            width = 1024;
            height = 768;
            break;
        case FRAMESIZE_SXGA:
            width = 1280;
            height = 1024;
            break;
        case FRAMESIZE_UXGA:
            width = 1600;
            height = 1200;
            break;
        default:
            width = 320;
            height = 240;
            break;
    }
}

void setState(DeviceState newState) {
    if (g_state == newState) {
        return;
    }
    Serial.printf("State: %s -> %s\n", stateName(g_state), stateName(newState));
    g_state = newState;
    g_stateDeadlineMs = millis();
}

void closeStreamClient() {
    if (g_streamClient.connected()) {
        g_streamClient.stop();
    }
}

void closeDiscoverySocket() {
    if (g_udpBound) {
        g_discoveryUdp.stop();
        g_udpBound = false;
    }
}

void scheduleBackoff(DeviceState targetState, const char *reason) {
    Serial.printf("Backoff: %s (%lu ms)\n", reason, g_currentBackoffMs);
    g_backoffTargetState = targetState;
    g_backoffDeadlineMs = millis() + g_currentBackoffMs;
    const unsigned long doubledBackoff = g_currentBackoffMs * 2UL;
    g_currentBackoffMs = doubledBackoff < AppConfig::kMaxBackoffMs ? doubledBackoff : AppConfig::kMaxBackoffMs;
    closeStreamClient();
    setState(DeviceState::kBackoff);
}

void acceptAnnouncement(const IPAddress &sourceIp, uint16_t tcpPort, uint32_t sequence, uint16_t leaseSeconds) {
    g_masterIp = sourceIp;
    g_masterTcpPort = tcpPort;
    g_lastAnnouncementSequence = sequence;
    g_masterLeaseDeadlineMs = millis() + static_cast<unsigned long>(leaseSeconds) * 1000UL;
    Serial.printf("Master: %s:%u seq=%lu lease=%us\n",
                  g_masterIp.toString().c_str(),
                  g_masterTcpPort,
                  static_cast<unsigned long>(sequence),
                  leaseSeconds);
    if (g_state == DeviceState::kUdpListen) {
        setState(DeviceState::kTcpConnect);
    }
}

bool ensureDiscoverySocket() {
    if (g_udpBound) {
        return true;
    }
    if (!g_discoveryUdp.begin(AppConfig::kDiscoveryPort)) {
        Serial.printf("UDP begin failed on port %u\n", AppConfig::kDiscoveryPort);
        return false;
    }
    g_udpBound = true;
    Serial.printf("UDP listen on port %u\n", AppConfig::kDiscoveryPort);
    return true;
}

bool pollAnnouncements() {
    if (!g_udpBound) {
        return false;
    }

    bool accepted = false;
    int packetSize = g_discoveryUdp.parsePacket();
    while (packetSize > 0) {
        uint8_t buffer[StreamProtocol::kDiscoveryPacketSize] = {};
        IPAddress sourceIp = g_discoveryUdp.remoteIP();
        if (packetSize == static_cast<int>(StreamProtocol::kDiscoveryPacketSize)) {
            int bytesRead = g_discoveryUdp.read(buffer, sizeof(buffer));
            if (bytesRead == static_cast<int>(StreamProtocol::kDiscoveryPacketSize)) {
                const uint32_t magic = StreamProtocol::readU32BE(buffer, 0);
                const uint8_t version = buffer[4];
                const uint8_t opcode = buffer[5];
                const uint16_t tcpPort = StreamProtocol::readU16BE(buffer, 8);
                const uint32_t sequence = StreamProtocol::readU32BE(buffer, 10);
                const uint16_t leaseSeconds = StreamProtocol::readU16BE(buffer, 14);

                const bool fromCurrentMaster = g_masterTcpPort != 0 && sourceIp == g_masterIp;
                const bool currentLeaseExpired = g_masterLeaseDeadlineMs == 0 || deadlineReached(g_masterLeaseDeadlineMs);
                const bool newerSequence = sequenceIsNewer(sequence, g_lastAnnouncementSequence);

                if (magic == StreamProtocol::kDiscoveryMagic &&
                    version == StreamProtocol::kProtocolVersion &&
                    opcode == StreamProtocol::kOpcodeHostAnnounce &&
                    tcpPort != 0 &&
                    leaseSeconds != 0) {
                    if (g_state == DeviceState::kUdpListen &&
                        (g_masterTcpPort == 0 || currentLeaseExpired || newerSequence || fromCurrentMaster)) {
                        acceptAnnouncement(sourceIp, tcpPort, sequence, leaseSeconds);
                        accepted = true;
                    } else if (fromCurrentMaster && (newerSequence || currentLeaseExpired)) {
                        acceptAnnouncement(sourceIp, tcpPort, sequence, leaseSeconds);
                        accepted = true;
                    }
                }
            }
        } else {
            while (packetSize-- > 0) {
                g_discoveryUdp.read();
            }
        }
        packetSize = g_discoveryUdp.parsePacket();
    }
    return accepted;
}

bool initCamera() {
    if (g_cameraInitialized) {
        esp_camera_deinit();
        g_cameraInitialized = false;
    }

    pinMode(PWDN_GPIO, OUTPUT);
    digitalWrite(PWDN_GPIO, HIGH);
    delay(100);
    digitalWrite(PWDN_GPIO, LOW);
    delay(100);

    camera_config_t config = {};
    config.pin_pwdn     = PWDN_GPIO;
    config.pin_reset    = RESET_GPIO;
    config.pin_xclk     = XCLK_GPIO;
    config.pin_sccb_sda = SIOD_GPIO;
    config.pin_sccb_scl = SIOC_GPIO;
    config.pin_d7 = Y9_GPIO;
    config.pin_d6 = Y8_GPIO;
    config.pin_d5 = Y7_GPIO;
    config.pin_d4 = Y6_GPIO;
    config.pin_d3 = Y5_GPIO;
    config.pin_d2 = Y4_GPIO;
    config.pin_d1 = Y3_GPIO;
    config.pin_d0 = Y2_GPIO;
    config.pin_vsync = VSYNC_GPIO;
    config.pin_href  = HREF_GPIO;
    config.pin_pclk  = PCLK_GPIO;

    config.xclk_freq_hz = AppConfig::kCameraXclkHz;
    config.ledc_timer   = LEDC_TIMER_0;
    config.ledc_channel = LEDC_CHANNEL_0;
    config.pixel_format = AppConfig::kPixelFormat;
    config.frame_size   = AppConfig::kCameraFrameSize;
    config.jpeg_quality = AppConfig::kJpegQuality;
    config.fb_count     = AppConfig::kFrameBufferCount;
    config.fb_location  = CAMERA_FB_IN_PSRAM;
    config.grab_mode    = AppConfig::kFrameBufferCount > 1 ? CAMERA_GRAB_LATEST : CAMERA_GRAB_WHEN_EMPTY;

    esp_err_t err = esp_camera_init(&config);
    if (err != ESP_OK) {
        Serial.printf("Camera init failed: 0x%x\n", err);
        return false;
    }
    g_cameraInitialized = true;
    g_cameraInitAttempts = 0;
    Serial.println("Camera ready!");
    return true;
}

bool sendBuffer(const uint8_t *buffer, size_t length, uint32_t timeoutMs) {
    size_t sent = 0;
    unsigned long startMs = millis();
    constexpr size_t kFallbackChunkSize = 1024;
    while (sent < length) {
        if (!g_streamClient.connected()) {
            return false;
        }

        if (elapsedSince(startMs, timeoutMs)) {
            Serial.printf("sendBuffer timeout: sent %u/%u\n",
                          static_cast<unsigned>(sent),
                          static_cast<unsigned>(length));
            return false;
        }

        size_t chunkSize = length - sent;
        if (chunkSize > kFallbackChunkSize) {
            chunkSize = kFallbackChunkSize;
        }

        const size_t written = g_streamClient.write(buffer + sent, chunkSize);
        if (written == 0) {
            delay(10);
            continue;
        }
        sent += written;
    }
    return true;
}

bool sendRegistrationPacket() {
    uint16_t width = 0;
    uint16_t height = 0;
    frameSizeToResolution(AppConfig::kCameraFrameSize, width, height);

    uint8_t packet[StreamProtocol::kRegisterPacketSize] = {};
    StreamProtocol::writeU32BE(packet, 0, StreamProtocol::kRegisterMagic);
    packet[4] = StreamProtocol::kProtocolVersion;
    packet[5] = StreamProtocol::kMessageTypeRegister;
    StreamProtocol::writeU16BE(packet, 6, StreamProtocol::kRegisterPacketSize);
    memcpy(packet + 8, g_deviceMac, sizeof(g_deviceMac));
    StreamProtocol::writeU16BE(packet, 14, 0);
    StreamProtocol::writeU16BE(packet, 16, width);
    StreamProtocol::writeU16BE(packet, 18, height);
    packet[20] = StreamProtocol::kPixelFormatJpeg;
    packet[21] = StreamProtocol::kBoardTypeEsp32Cam;
    StreamProtocol::writeU32BE(packet, 22, g_bootSessionId);
    return sendBuffer(packet, sizeof(packet), AppConfig::kRegistrationSendTimeoutMs);
}

bool streamSingleFrame() {
    camera_fb_t *fb = esp_camera_fb_get();
    if (fb == nullptr) {
        ++g_captureFailures;
        Serial.printf("Capture failed (%u/%u)\n", g_captureFailures, AppConfig::kMaxCaptureFailures);
        if (g_captureFailures >= AppConfig::kMaxCaptureFailures) {
            scheduleBackoff(DeviceState::kCameraInit, "camera capture failure");
        }
        return false;
    }

    uint8_t header[StreamProtocol::kFrameHeaderSize] = {};
    StreamProtocol::writeU32BE(header, 0, StreamProtocol::kFrameMagic);
    header[4] = StreamProtocol::kProtocolVersion;
    header[5] = StreamProtocol::kMessageTypeFrame;
    StreamProtocol::writeU16BE(header, 6, StreamProtocol::kFrameHeaderSize);
    memcpy(header + 8, g_deviceMac, sizeof(g_deviceMac));
    StreamProtocol::writeU32BE(header, 14, g_frameSequence);
    StreamProtocol::writeU32BE(header, 18, millis());
    StreamProtocol::writeU16BE(header, 22, fb->width);
    StreamProtocol::writeU16BE(header, 24, fb->height);
    header[26] = StreamProtocol::kPixelFormatJpeg;
    header[27] = g_pendingDroppedFrame ? 0x01 : 0x00;
    StreamProtocol::writeU32BE(header, 28, fb->len);

    const bool headerSent = sendBuffer(header, sizeof(header), AppConfig::kSocketSendTimeoutMs);
    const bool payloadSent = headerSent && sendBuffer(fb->buf, fb->len, AppConfig::kSocketSendTimeoutMs);

    esp_camera_fb_return(fb);

    if (!headerSent || !payloadSent) {
        ++g_sendFailures;
        g_pendingDroppedFrame = true;
        Serial.printf("Frame send stalled (%u/%u)\n", g_sendFailures, AppConfig::kMaxSendFailures);
        if (g_sendFailures >= AppConfig::kMaxSendFailures) {
            scheduleBackoff(DeviceState::kUdpListen, "stream send failure");
        }
        return false;
    }

    g_captureFailures = 0;
    g_sendFailures = 0;
    g_pendingDroppedFrame = false;
    ++g_frameSequence;
    g_lastFrameSentMs = millis();
    return true;
}

void processCameraInitState() {
    if (initCamera()) {
        g_currentBackoffMs = AppConfig::kInitialBackoffMs;
        if (g_streamClient.connected()) {
            setState(DeviceState::kStreaming);
        } else if (WiFi.status() == WL_CONNECTED) {
            if (g_masterTcpPort != 0 && leaseActive()) {
                setState(DeviceState::kTcpConnect);
            } else {
                setState(DeviceState::kUdpListen);
            }
        } else {
            setState(DeviceState::kWifiJoin);
        }
        return;
    }

    ++g_cameraInitAttempts;
    if (g_cameraInitAttempts >= AppConfig::kMaxCameraInitAttempts) {
        g_cameraInitAttempts = 0;
        scheduleBackoff(DeviceState::kCameraInit, "camera init retry limit");
    } else {
        delay(500);
    }
}

void processWifiJoinState() {
    if (!credentialsConfigured()) {
        scheduleBackoff(DeviceState::kWifiJoin, "configure WIFI_SSID/WIFI_PASSWORD in include/app_config.h");
        return;
    }

    if (!g_wifiBeginIssued && !elapsedSince(g_stateDeadlineMs, AppConfig::kWifiStartDelayMs)) {
        return;
    }

    if (WiFi.status() == WL_CONNECTED) {
        Serial.printf("Wi-Fi connected: %s RSSI=%d\n", WiFi.localIP().toString().c_str(), WiFi.RSSI());
        g_wifiBeginIssued = false;
        if (!ensureDiscoverySocket()) {
            scheduleBackoff(DeviceState::kWifiJoin, "udp bind failed");
            return;
        }
        setState(DeviceState::kUdpListen);
        return;
    }

    if (!g_wifiBeginIssued) {
        WiFi.mode(WIFI_STA);
        WiFi.persistent(false);
        WiFi.setSleep(true);
        WiFi.begin(AppConfig::kWifiSsid, AppConfig::kWifiPassword);
        g_wifiBeginIssued = true;
        g_stateDeadlineMs = millis();
        Serial.printf("Connecting Wi-Fi SSID=%s\n", AppConfig::kWifiSsid);
        return;
    }

    if (elapsedSince(g_stateDeadlineMs, AppConfig::kWifiConnectTimeoutMs)) {
        WiFi.disconnect(false, false);
        g_wifiBeginIssued = false;
        scheduleBackoff(DeviceState::kWifiJoin, "wifi connect timeout");
    }
}

void processUdpListenState() {
    if (!ensureDiscoverySocket()) {
        scheduleBackoff(DeviceState::kWifiJoin, "udp bind failed");
        return;
    }
}

void processTcpConnectState() {
    if (g_masterTcpPort == 0) {
        setState(DeviceState::kUdpListen);
        return;
    }

    closeStreamClient();
    Serial.printf("Connecting TCP -> %s:%u\n", g_masterIp.toString().c_str(), g_masterTcpPort);
    if (!g_streamClient.connect(g_masterIp, g_masterTcpPort)) {
        scheduleBackoff(DeviceState::kUdpListen, "tcp connect failed");
        return;
    }

    g_streamClient.setNoDelay(true);
    delay(AppConfig::kTcpSettleDelayMs);
    if (!sendRegistrationPacket()) {
        Serial.printf("Registration send failed: connected=%d writable=%d\n",
                      g_streamClient.connected() ? 1 : 0,
                      g_streamClient.availableForWrite());
        scheduleBackoff(DeviceState::kUdpListen, "registration send failed");
        return;
    }

    g_frameSequence = 0;
    g_sendFailures = 0;
    g_pendingDroppedFrame = false;
    g_lastFrameSentMs = 0;
    g_currentBackoffMs = AppConfig::kInitialBackoffMs;
    Serial.println("TCP connected, initializing camera");
    setState(DeviceState::kCameraInit);
}

void processStreamingState() {
    if (!g_streamClient.connected()) {
        Serial.println("Master disconnected");
        closeStreamClient();
        setState(DeviceState::kUdpListen);
        return;
    }

    if (g_masterLeaseDeadlineMs != 0 && deadlineReached(g_masterLeaseDeadlineMs)) {
        Serial.println("Master lease expired");
        closeStreamClient();
        setState(DeviceState::kUdpListen);
        return;
    }

    if (g_lastFrameSentMs != 0 && !elapsedSince(g_lastFrameSentMs, AppConfig::kFrameIntervalMs)) {
        return;
    }

    streamSingleFrame();
}

void processBackoffState() {
    if (deadlineReached(g_backoffDeadlineMs)) {
        setState(g_backoffTargetState);
    }
}

void maintainConnectivity() {
    const bool requiresActiveWifi =
        g_state == DeviceState::kUdpListen ||
        g_state == DeviceState::kTcpConnect ||
        g_state == DeviceState::kStreaming;

    if (!requiresActiveWifi) {
        return;
    }

    if (WiFi.status() != WL_CONNECTED) {
        Serial.println("Wi-Fi lost, reconnecting");
        closeStreamClient();
        closeDiscoverySocket();
        g_wifiBeginIssued = false;
        g_masterLeaseDeadlineMs = 0;
        g_masterTcpPort = 0;
        scheduleBackoff(DeviceState::kWifiJoin, "wifi disconnected");
    }
}

}  // namespace

void setup() {
    Serial.begin(115200);
    Serial.setDebugOutput(true);
    delay(1000);
    Serial.println();
    Serial.println("ESP32-CAM booting...");

    esp_read_mac(g_deviceMac, ESP_MAC_WIFI_STA);
    g_bootSessionId = esp_random();
    Serial.printf("Device MAC: %02X:%02X:%02X:%02X:%02X:%02X\n",
                  g_deviceMac[0], g_deviceMac[1], g_deviceMac[2],
                  g_deviceMac[3], g_deviceMac[4], g_deviceMac[5]);

    setState(DeviceState::kWifiJoin);
}

void loop() {
    maintainConnectivity();
    if (WiFi.status() == WL_CONNECTED) {
        ensureDiscoverySocket();
        pollAnnouncements();
    }

    switch (g_state) {
        case DeviceState::kBoot:
            setState(DeviceState::kCameraInit);
            break;
        case DeviceState::kCameraInit:
            processCameraInitState();
            break;
        case DeviceState::kWifiJoin:
            processWifiJoinState();
            break;
        case DeviceState::kUdpListen:
            processUdpListenState();
            break;
        case DeviceState::kTcpConnect:
            processTcpConnectState();
            break;
        case DeviceState::kStreaming:
            processStreamingState();
            break;
        case DeviceState::kBackoff:
            processBackoffState();
            break;
    }

    delay(1);
}