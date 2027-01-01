// EncodeFrame 生成进程通信帧，DecodeHeader 校验消息类型与字节数。
#include "ipc/frame.h"

#include <cstring>

namespace dw::ipc {
namespace {

void PutU16(uint8_t* out, uint16_t value) {
  out[0] = static_cast<uint8_t>(value & 0xFF);
  out[1] = static_cast<uint8_t>((value >> 8) & 0xFF);
}

void PutU32(uint8_t* out, uint32_t value) {
  out[0] = static_cast<uint8_t>(value & 0xFF);
  out[1] = static_cast<uint8_t>((value >> 8) & 0xFF);
  out[2] = static_cast<uint8_t>((value >> 16) & 0xFF);
  out[3] = static_cast<uint8_t>((value >> 24) & 0xFF);
}

void PutU64(uint8_t* out, uint64_t value) {
  for (int i = 0; i < 8; ++i) out[i] = static_cast<uint8_t>((value >> (8 * i)) & 0xFF);
}

uint16_t GetU16(const uint8_t* in) {
  return static_cast<uint16_t>(in[0] | (static_cast<uint16_t>(in[1]) << 8));
}

uint32_t GetU32(const uint8_t* in) {
  return static_cast<uint32_t>(in[0]) | (static_cast<uint32_t>(in[1]) << 8) |
         (static_cast<uint32_t>(in[2]) << 16) | (static_cast<uint32_t>(in[3]) << 24);
}

uint64_t GetU64(const uint8_t* in) {
  uint64_t value = 0;
  for (int i = 0; i < 8; ++i) value |= static_cast<uint64_t>(in[i]) << (8 * i);
  return value;
}

}  // namespace

const char* MessageTypeName(MessageType type) {
  switch (type) {
    case MessageType::kHello: return "HELLO";
    case MessageType::kHelloAck: return "HELLO_ACK";
    case MessageType::kReady: return "READY";
    case MessageType::kCreate: return "CREATE";
    case MessageType::kCreateResult: return "CREATE_RESULT";
    case MessageType::kResize: return "RESIZE";
    case MessageType::kRender: return "RENDER";
    case MessageType::kScene: return "SCENE";
    case MessageType::kUpdateData: return "UPDATE_DATA";
    case MessageType::kEvent: return "EVENT";
    case MessageType::kConfigure: return "CONFIGURE";
    case MessageType::kDestroy: return "DESTROY";
    case MessageType::kHeartbeat: return "HEARTBEAT";
    case MessageType::kError: return "ERROR";
    case MessageType::kShutdown: return "SHUTDOWN";
    case MessageType::kPing: return "PING";
    case MessageType::kPong: return "PONG";
    case MessageType::kResult: return "RESULT";
  }
  return "UNKNOWN";
}

bool IsKnownMessageType(uint32_t value) {
  return value >= static_cast<uint32_t>(MessageType::kHello) &&
         value <= static_cast<uint32_t>(MessageType::kResult);
}

std::vector<uint8_t> EncodeHeader(const Header& header) {
  std::vector<uint8_t> bytes(kHeaderSize, 0);
  PutU32(bytes.data() + 0, header.magic);
  PutU16(bytes.data() + 4, header.major);
  PutU16(bytes.data() + 6, header.minor);
  PutU32(bytes.data() + 8, static_cast<uint32_t>(header.type));
  PutU32(bytes.data() + 12, header.payload_bytes);
  PutU64(bytes.data() + 16, header.sequence);
  return bytes;
}

bool DecodeHeader(const uint8_t* data, size_t size, Header* header, std::string* error) {
  if (!data || size < kHeaderSize || !header) {
    if (error) *error = "short IPC header";
    return false;
  }
  const uint32_t magic = GetU32(data);
  if (magic != kMagic) {
    if (error) *error = "bad IPC magic";
    return false;
  }
  const uint16_t major = GetU16(data + 4);
  const uint16_t minor = GetU16(data + 6);
  if (major != kVersionMajor || minor != kVersionMinor) {
    if (error) {
      *error = "unsupported IPC version " + std::to_string(major) + "." +
               std::to_string(minor);
    }
    return false;
  }
  const uint32_t type = GetU32(data + 8);
  if (!IsKnownMessageType(type)) {
    if (error) *error = "unknown IPC message type " + std::to_string(type);
    return false;
  }
  const uint32_t payload_bytes = GetU32(data + 12);
  if (payload_bytes > kMaxPayloadBytes) {
    if (error) *error = "IPC payload exceeds the 1 MiB limit";
    return false;
  }
  header->magic = magic;
  header->major = major;
  header->minor = minor;
  header->type = static_cast<MessageType>(type);
  header->payload_bytes = payload_bytes;
  header->sequence = GetU64(data + 16);
  return true;
}

bool EncodeFrame(MessageType type, uint64_t sequence, const std::string& payload,
                 std::vector<uint8_t>* output, std::string* error) {
  if (!output) {
    if (error) *error = "null output frame";
    return false;
  }
  if (payload.size() > kMaxPayloadBytes) {
    if (error) *error = "IPC payload exceeds the 1 MiB limit";
    return false;
  }
  Header header;
  header.type = type;
  header.payload_bytes = static_cast<uint32_t>(payload.size());
  header.sequence = sequence;
  *output = EncodeHeader(header);
  output->insert(output->end(), payload.begin(), payload.end());
  return true;
}

}  // namespace dw::ipc
