// 插件消息的编解码。主要接口为 Writer::Key、Writer::String、Writer::Number。
#include "plugin/messages.h"

#include <cmath>
#include <cstring>

#include "common/strings.h"
#include "cJSON.h"

namespace dw::plugin {
namespace {

bool Fail(std::string* error, const std::string& message) {
  if (error) *error = message;
  return false;
}

}  // namespace

Writer::Writer() = default;

void Writer::Key(const char* key) {
  if (!first_) body_.push_back(',');
  first_ = false;
  body_.push_back('"');
  body_.append(JsonEscape(key ? key : ""));
  body_.append("\":");
}

Writer& Writer::String(const char* key, const std::string& value) {
  Key(key);
  body_.push_back('"');
  body_.append(JsonEscape(value));
  body_.push_back('"');
  return *this;
}

Writer& Writer::Number(const char* key, double value) {
  Key(key);
  body_.append(std::isfinite(value) ? FormatDouble(value, 6) : "0");
  return *this;
}

Writer& Writer::Integer(const char* key, int64_t value) {
  Key(key);
  body_.append(std::to_string(value));
  return *this;
}

Writer& Writer::Unsigned(const char* key, uint64_t value) {
  Key(key);
  body_.append(std::to_string(value));
  return *this;
}

Writer& Writer::Boolean(const char* key, bool value) {
  Key(key);
  body_.append(value ? "true" : "false");
  return *this;
}

std::string Writer::Finish() const { return "{" + body_ + "}"; }

Reader::Reader() = default;

bool Reader::Parse(const std::string& text, std::string* error) {
  json::Limits limits;
  limits.max_bytes = 1024 * 1024;
  limits.max_depth = 16;
  limits.max_string_bytes = 64 * 1024;
  return json::Document::Parse(text, limits, &document_, error);
}

const cJSON* Reader::Get(const char* key) const {
  if (!document_.root()) return nullptr;
  return cJSON_GetObjectItemCaseSensitive(document_.root(), key);
}

bool Reader::CheckSession(uint32_t expected, std::string* error) {
  uint32_t session = 0;
  if (!UInt32("session", &session, error, true)) return false;
  if (session != expected) {
    return Fail(error, "IPC session mismatch (expected " + std::to_string(expected) +
                           ", got " + std::to_string(session) + ")");
  }
  return true;
}

bool Reader::String(const char* key, std::string* value, std::string* error,
                    bool required) const {
  const cJSON* item = Get(key);
  if (!item) return required ? Fail(error, std::string("missing field \"") + key + "\"") : true;
  if (!cJSON_IsString(item) || !item->valuestring) {
    return Fail(error, std::string("field \"") + key + "\" must be a string");
  }
  const size_t length = std::strlen(item->valuestring);
  if (!IsValidUtf8(item->valuestring, length)) {
    return Fail(error, std::string("field \"") + key + "\" is not valid UTF-8");
  }
  *value = item->valuestring;
  return true;
}

bool Reader::Number(const char* key, double* value, std::string* error, bool required) const {
  const cJSON* item = Get(key);
  if (!item) return required ? Fail(error, std::string("missing field \"") + key + "\"") : true;
  if (!cJSON_IsNumber(item) || !std::isfinite(item->valuedouble)) {
    return Fail(error, std::string("field \"") + key + "\" must be a finite number");
  }
  *value = item->valuedouble;
  return true;
}

bool Reader::Boolean(const char* key, bool* value, std::string* error, bool required) const {
  const cJSON* item = Get(key);
  if (!item) return required ? Fail(error, std::string("missing field \"") + key + "\"") : true;
  if (!cJSON_IsBool(item)) {
    return Fail(error, std::string("field \"") + key + "\" must be a boolean");
  }
  *value = cJSON_IsTrue(item) != 0;
  return true;
}

bool Reader::UInt32(const char* key, uint32_t* value, std::string* error, bool required) const {
  double number = 0;
  if (!Number(key, &number, error, required)) return false;
  if (Get(key) == nullptr) return true;
  if (number < 0 || number > 4294967295.0 || std::floor(number) != number) {
    return Fail(error, std::string("field \"") + key + "\" must be a uint32");
  }
  *value = static_cast<uint32_t>(number);
  return true;
}

bool Reader::UInt64(const char* key, uint64_t* value, std::string* error, bool required) const {
  double number = 0;
  if (!Number(key, &number, error, required)) return false;
  if (Get(key) == nullptr) return true;
  if (number < 0 || number > 9007199254740991.0 || std::floor(number) != number) {
    return Fail(error, std::string("field \"") + key + "\" must be a safe integer");
  }
  *value = static_cast<uint64_t>(number);
  return true;
}

}  // namespace dw::plugin
