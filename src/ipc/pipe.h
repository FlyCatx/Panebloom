// 命名管道的连接与传输。主要接口为 FromSddl、CreateServer、Connect。
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

#include "ipc/frame.h"

namespace dw::ipc {

class PipeSecurity {
 public:
  PipeSecurity() = default;
  ~PipeSecurity();
  PipeSecurity(const PipeSecurity&) = delete;
  PipeSecurity& operator=(const PipeSecurity&) = delete;

  bool FromSddl(const std::wstring& sddl, std::string* error);
  const SECURITY_ATTRIBUTES* attributes() const { return &attributes_; }

 private:
  PSECURITY_DESCRIPTOR descriptor_ = nullptr;
  SECURITY_ATTRIBUTES attributes_{};
};

// Duplex byte-mode named pipe with overlapped I/O and per-operation timeouts.
// A timeout cancels the pending operation before returning, so the overlapped
// structure never outlives its stack frame.
class PipeConnection {
 public:
  PipeConnection() = default;
  ~PipeConnection();
  PipeConnection(const PipeConnection&) = delete;
  PipeConnection& operator=(const PipeConnection&) = delete;
  PipeConnection(PipeConnection&& other) noexcept;
  PipeConnection& operator=(PipeConnection&& other) noexcept;

  bool CreateServer(const std::wstring& pipe_name, const SECURITY_ATTRIBUTES* security,
                    std::string* error);
  bool Connect(DWORD timeout_ms, std::string* error);
  bool OpenClient(const std::wstring& pipe_name, DWORD timeout_ms, std::string* error);

  bool SendFrame(MessageType type, uint64_t sequence, const std::string& payload,
                 DWORD timeout_ms, std::string* error);
  bool ReceiveFrame(Header* header, std::string* payload, DWORD timeout_ms,
                    std::string* error);

  bool valid() const { return pipe_ != INVALID_HANDLE_VALUE; }
  HANDLE handle() const { return pipe_; }
  void Cancel();
  void Close();

 private:
  bool EnsureEvent(std::string* error);
  bool ReadExact(void* buffer, size_t size, DWORD timeout_ms, std::string* error);
  bool WriteExact(const void* buffer, size_t size, DWORD timeout_ms, std::string* error);

  HANDLE pipe_ = INVALID_HANDLE_VALUE;
  HANDLE event_ = nullptr;
};

std::wstring MakePipeName(const std::wstring& prefix);

}  // namespace dw::ipc
