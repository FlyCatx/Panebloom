#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace dw::ipc {

constexpr uint32_t kMagic = 0x57444754u;  // "WDGT" little-endian
constexpr uint16_t kVersionMajor = 1;
constexpr uint16_t kVersionMinor = 0;
constexpr size_t kHeaderSize = 24;
constexpr uint32_t kMaxPayloadBytes = 1024u * 1024u;
constexpr size_t kMaxFrameBytes = kHeaderSize + kMaxPayloadBytes;

enum class MessageType : uint32_t {
  kHello = 1,
  kHelloAck = 2,
  kReady = 3,
  kCreate = 4,
  kCreateResult = 5,
  kResize = 6,
  kRender = 7,
  kScene = 8,
  kUpdateData = 9,
  kEvent = 10,
  kConfigure = 11,
  kDestroy = 12,
  kHeartbeat = 13,
  kError = 14,
  kShutdown = 15,
  kPing = 16,
  kPong = 17,
  kResult = 18,
};

struct Header {
  uint32_t magic = kMagic;
  uint16_t major = kVersionMajor;
  uint16_t minor = kVersionMinor;
  MessageType type = MessageType::kHello;
  uint32_t payload_bytes = 0;
  uint64_t sequence = 0;
};

const char* MessageTypeName(MessageType type);
bool IsKnownMessageType(uint32_t value);

// Explicit little-endian wire encoding. No C structs are written directly.
std::vector<uint8_t> EncodeHeader(const Header& header);
bool DecodeHeader(const uint8_t* data, size_t size, Header* header, std::string* error);
bool EncodeFrame(MessageType type, uint64_t sequence, const std::string& payload,
                 std::vector<uint8_t>* output, std::string* error);

}  // namespace dw::ipc
