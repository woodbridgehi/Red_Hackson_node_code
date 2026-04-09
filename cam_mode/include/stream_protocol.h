#pragma once

#include <Arduino.h>

namespace StreamProtocol {

constexpr uint32_t kDiscoveryMagic = 0x4543414DUL;
constexpr uint32_t kRegisterMagic = 0x45435247UL;
constexpr uint32_t kFrameMagic = 0x45434652UL;

constexpr uint8_t kProtocolVersion = 1;

constexpr uint8_t kOpcodeHostAnnounce = 1;
constexpr uint8_t kMessageTypeRegister = 1;
constexpr uint8_t kMessageTypeFrame = 2;

constexpr uint8_t kPixelFormatJpeg = 1;
constexpr uint8_t kBoardTypeEsp32Cam = 1;

constexpr size_t kDiscoveryPacketSize = 20;
constexpr size_t kRegisterPacketSize = 32;
constexpr size_t kFrameHeaderSize = 32;

inline void writeU16BE(uint8_t *buffer, size_t offset, uint16_t value) {
    buffer[offset] = static_cast<uint8_t>((value >> 8) & 0xFF);
    buffer[offset + 1] = static_cast<uint8_t>(value & 0xFF);
}

inline void writeU32BE(uint8_t *buffer, size_t offset, uint32_t value) {
    buffer[offset] = static_cast<uint8_t>((value >> 24) & 0xFF);
    buffer[offset + 1] = static_cast<uint8_t>((value >> 16) & 0xFF);
    buffer[offset + 2] = static_cast<uint8_t>((value >> 8) & 0xFF);
    buffer[offset + 3] = static_cast<uint8_t>(value & 0xFF);
}

inline uint16_t readU16BE(const uint8_t *buffer, size_t offset) {
    return static_cast<uint16_t>((static_cast<uint16_t>(buffer[offset]) << 8) |
                                 static_cast<uint16_t>(buffer[offset + 1]));
}

inline uint32_t readU32BE(const uint8_t *buffer, size_t offset) {
    return (static_cast<uint32_t>(buffer[offset]) << 24) |
           (static_cast<uint32_t>(buffer[offset + 1]) << 16) |
           (static_cast<uint32_t>(buffer[offset + 2]) << 8) |
           static_cast<uint32_t>(buffer[offset + 3]);
}

}  // namespace StreamProtocol