// 命名管道的连接与传输。主要接口为 PipeSecurity::FromSddl、MakePipeName、PipeConnection::EnsureEvent。
#include "ipc/pipe.h"

#include <sddl.h>

#include <chrono>

#include "common/strings.h"

namespace dw::ipc {

PipeSecurity::~PipeSecurity() {
  if (descriptor_) LocalFree(descriptor_);
}

bool PipeSecurity::FromSddl(const std::wstring& sddl, std::string* error) {
  if (descriptor_) {
    LocalFree(descriptor_);
    descriptor_ = nullptr;
  }
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1,
                                                            &descriptor_, nullptr)) {
    if (error) *error = "invalid pipe SDDL: " + Win32ErrorText(GetLastError());
    return false;
  }
  attributes_.nLength = sizeof(attributes_);
  attributes_.lpSecurityDescriptor = descriptor_;
  attributes_.bInheritHandle = FALSE;
  return true;
}

PipeConnection::~PipeConnection() { Close(); }

PipeConnection::PipeConnection(PipeConnection&& other) noexcept
    : pipe_(other.pipe_), event_(other.event_) {
  other.pipe_ = INVALID_HANDLE_VALUE;
  other.event_ = nullptr;
}

PipeConnection& PipeConnection::operator=(PipeConnection&& other) noexcept {
  if (this != &other) {
    Close();
    pipe_ = other.pipe_;
    event_ = other.event_;
    other.pipe_ = INVALID_HANDLE_VALUE;
    other.event_ = nullptr;
  }
  return *this;
}

std::wstring MakePipeName(const std::wstring& prefix) {
  return L"\\\\.\\pipe\\" + prefix + L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
         Utf8ToUtf16(RandomHex(8));
}

bool PipeConnection::EnsureEvent(std::string* error) {
  if (event_) return true;
  event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!event_) {
    if (error) *error = "cannot create overlapped event: " + Win32ErrorText(GetLastError());
    return false;
  }
  return true;
}

bool PipeConnection::CreateServer(const std::wstring& pipe_name,
                                  const SECURITY_ATTRIBUTES* security, std::string* error) {
  Close();
  if (!EnsureEvent(error)) return false;
  pipe_ = CreateNamedPipeW(
      pipe_name.c_str(),
      PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
      PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1,
      64 * 1024, 64 * 1024, 0,
      const_cast<LPSECURITY_ATTRIBUTES>(security));
  if (pipe_ == INVALID_HANDLE_VALUE) {
    if (error) *error = "CreateNamedPipeW failed: " + Win32ErrorText(GetLastError());
    return false;
  }
  return true;
}

bool PipeConnection::Connect(DWORD timeout_ms, std::string* error) {
  if (!valid() || !EnsureEvent(error)) {
    if (error && error->empty()) *error = "pipe is not created";
    return false;
  }
  ResetEvent(event_);
  OVERLAPPED overlapped{};
  overlapped.hEvent = event_;
  const BOOL started = ConnectNamedPipe(pipe_, &overlapped);
  DWORD last_error = started ? ERROR_SUCCESS : GetLastError();
  if (!started && last_error == ERROR_PIPE_CONNECTED) return true;
  if (!started && last_error != ERROR_IO_PENDING) {
    if (error) *error = "ConnectNamedPipe failed: " + Win32ErrorText(last_error);
    return false;
  }
  const DWORD wait = WaitForSingleObject(event_, timeout_ms);
  if (wait != WAIT_OBJECT_0) {
    CancelIoEx(pipe_, &overlapped);
    DWORD transferred = 0;
    GetOverlappedResult(pipe_, &overlapped, &transferred, TRUE);
    if (error) *error = wait == WAIT_TIMEOUT ? "pipe connect timed out" : "pipe connect wait failed";
    return false;
  }
  DWORD transferred = 0;
  if (!GetOverlappedResult(pipe_, &overlapped, &transferred, FALSE)) {
    if (error) *error = "ConnectNamedPipe completion failed: " + Win32ErrorText(GetLastError());
    return false;
  }
  return true;
}

bool PipeConnection::OpenClient(const std::wstring& pipe_name, DWORD timeout_ms,
                                std::string* error) {
  Close();
  if (!EnsureEvent(error)) return false;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  for (;;) {
    pipe_ = CreateFileW(pipe_name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                        OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (pipe_ != INVALID_HANDLE_VALUE) return true;
    const DWORD last_error = GetLastError();
    if (last_error != ERROR_PIPE_BUSY && last_error != ERROR_FILE_NOT_FOUND) {
      if (error) *error = "cannot open pipe: " + Win32ErrorText(last_error);
      return false;
    }
    if (std::chrono::steady_clock::now() >= deadline) {
      if (error) *error = "pipe client connect timed out";
      return false;
    }
    WaitNamedPipeW(pipe_name.c_str(), 100);
  }
}

void PipeConnection::Cancel() {
  if (pipe_ != INVALID_HANDLE_VALUE) CancelIoEx(pipe_, nullptr);
}

void PipeConnection::Close() {
  if (pipe_ != INVALID_HANDLE_VALUE) {
    CancelIoEx(pipe_, nullptr);
    CloseHandle(pipe_);
    pipe_ = INVALID_HANDLE_VALUE;
  }
  if (event_) {
    CloseHandle(event_);
    event_ = nullptr;
  }
}

bool PipeConnection::ReadExact(void* buffer, size_t size, DWORD timeout_ms,
                               std::string* error) {
  auto* cursor = static_cast<uint8_t*>(buffer);
  size_t remaining = size;
  while (remaining > 0) {
    ResetEvent(event_);
    OVERLAPPED overlapped{};
    overlapped.hEvent = event_;
    DWORD read = 0;
    const DWORD chunk = static_cast<DWORD>(remaining > 16 * 1024 ? 16 * 1024 : remaining);
    const BOOL ok = ReadFile(pipe_, cursor, chunk, &read, &overlapped);
    if (ok) {
      if (read == 0) {
        if (error) *error = "pipe closed during read";
        return false;
      }
      cursor += read;
      remaining -= read;
      continue;
    }
    const DWORD last_error = GetLastError();
    if (last_error != ERROR_IO_PENDING) {
      if (error) *error = "ReadFile failed: " + Win32ErrorText(last_error);
      return false;
    }
    const DWORD wait = WaitForSingleObject(event_, timeout_ms);
    if (wait != WAIT_OBJECT_0) {
      CancelIoEx(pipe_, &overlapped);
      DWORD transferred = 0;
      GetOverlappedResult(pipe_, &overlapped, &transferred, TRUE);
      if (error) *error = wait == WAIT_TIMEOUT ? "pipe read timed out" : "pipe read wait failed";
      return false;
    }
    if (!GetOverlappedResult(pipe_, &overlapped, &read, FALSE)) {
      if (error) *error = "pipe read completion failed: " + Win32ErrorText(GetLastError());
      return false;
    }
    if (read == 0) {
      if (error) *error = "pipe closed during read";
      return false;
    }
    cursor += read;
    remaining -= read;
  }
  return true;
}

bool PipeConnection::WriteExact(const void* buffer, size_t size, DWORD timeout_ms,
                                std::string* error) {
  const auto* cursor = static_cast<const uint8_t*>(buffer);
  size_t remaining = size;
  while (remaining > 0) {
    ResetEvent(event_);
    OVERLAPPED overlapped{};
    overlapped.hEvent = event_;
    DWORD written = 0;
    const DWORD chunk = static_cast<DWORD>(remaining > 32 * 1024 ? 32 * 1024 : remaining);
    const BOOL ok = WriteFile(pipe_, cursor, chunk, &written, &overlapped);
    if (ok) {
      cursor += written;
      remaining -= written;
      continue;
    }
    const DWORD last_error = GetLastError();
    if (last_error != ERROR_IO_PENDING) {
      if (error) *error = "WriteFile failed: " + Win32ErrorText(last_error);
      return false;
    }
    const DWORD wait = WaitForSingleObject(event_, timeout_ms);
    if (wait != WAIT_OBJECT_0) {
      CancelIoEx(pipe_, &overlapped);
      DWORD transferred = 0;
      GetOverlappedResult(pipe_, &overlapped, &transferred, TRUE);
      if (error) *error = wait == WAIT_TIMEOUT ? "pipe write timed out" : "pipe write wait failed";
      return false;
    }
    if (!GetOverlappedResult(pipe_, &overlapped, &written, FALSE)) {
      if (error) *error = "pipe write completion failed: " + Win32ErrorText(GetLastError());
      return false;
    }
    cursor += written;
    remaining -= written;
  }
  return true;
}

bool PipeConnection::SendFrame(MessageType type, uint64_t sequence, const std::string& payload,
                               DWORD timeout_ms, std::string* error) {
  std::vector<uint8_t> frame;
  if (!EncodeFrame(type, sequence, payload, &frame, error)) return false;
  return WriteExact(frame.data(), frame.size(), timeout_ms, error);
}

bool PipeConnection::ReceiveFrame(Header* header, std::string* payload, DWORD timeout_ms,
                                  std::string* error) {
  if (!header || !payload) {
    if (error) *error = "null frame output";
    return false;
  }
  uint8_t raw_header[kHeaderSize];
  if (!ReadExact(raw_header, sizeof(raw_header), timeout_ms, error)) return false;
  if (!DecodeHeader(raw_header, sizeof(raw_header), header, error)) return false;
  payload->assign(header->payload_bytes, '\0');
  if (header->payload_bytes > 0 &&
      !ReadExact(payload->data(), header->payload_bytes, timeout_ms, error)) {
    return false;
  }
  return true;
}

}  // namespace dw::ipc
