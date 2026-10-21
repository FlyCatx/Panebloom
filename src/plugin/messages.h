#pragma once

#include <cstdint>
#include <string>

#include "common/json.h"

namespace dw::plugin {

// Minimal typed JSON writer used for worker IPC payloads. Payloads are bounded
// by the frame codec (1 MiB) before they ever reach the pipe.
class Writer {
 public:
  Writer();
  Writer& String(const char* key, const std::string& value);
  Writer& Number(const char* key, double value);
  Writer& Integer(const char* key, int64_t value);
  Writer& Unsigned(const char* key, uint64_t value);
  Writer& Boolean(const char* key, bool value);
  std::string Finish() const;

 private:
  void Key(const char* key);
  std::string body_;
  bool first_ = true;
};

// Strict payload reader. Construction/Parse validates duplicate keys, UTF-8,
// depth and number syntax through common/json.
class Reader {
 public:
  Reader();
  bool Parse(const std::string& text, std::string* error);
  bool CheckSession(uint32_t expected, std::string* error);
  const cJSON* Get(const char* key) const;

  bool String(const char* key, std::string* value, std::string* error,
              bool required = true) const;
  bool Number(const char* key, double* value, std::string* error,
              bool required = true) const;
  bool Boolean(const char* key, bool* value, std::string* error, bool required = true) const;
  bool UInt32(const char* key, uint32_t* value, std::string* error,
              bool required = true) const;
  bool UInt64(const char* key, uint64_t* value, std::string* error,
              bool required = true) const;

 private:
  json::Document document_;
};

}  // namespace dw::plugin
