// 带大小和深度限制的 JSON 解析。主要接口为 CLocale、AppendCodePointUtf8、Run。
#include "common/json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <locale>
#include <vector>

#include "common/path.h"
#include "common/strings.h"
#include "cJSON.h"

namespace dw::json {
namespace {

_locale_t CLocale() {
  static _locale_t locale = _create_locale(LC_NUMERIC, "C");
  return locale;
}

void AppendCodePointUtf8(uint32_t code_point, std::string* output) {
  if (code_point <= 0x7F) {
    output->push_back(static_cast<char>(code_point));
  } else if (code_point <= 0x7FF) {
    output->push_back(static_cast<char>(0xC0 | (code_point >> 6)));
    output->push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
  } else if (code_point <= 0xFFFF) {
    output->push_back(static_cast<char>(0xE0 | (code_point >> 12)));
    output->push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
    output->push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
  } else {
    output->push_back(static_cast<char>(0xF0 | (code_point >> 18)));
    output->push_back(static_cast<char>(0x80 | ((code_point >> 12) & 0x3F)));
    output->push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
    output->push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
  }
}

class Scanner {
 public:
  Scanner(const char* data, size_t size, const Limits& limits, Error* error)
      : data_(data), size_(size), limits_(limits), error_(error) {}

  bool Run() {
    if (size_ > limits_.max_bytes) {
      return Fail(0, "$", "document exceeds the byte limit");
    }
    for (size_t i = 0; i < size_; ++i) {
      if (data_[i] == '\0') return Fail(i, "$", "document contains an embedded NUL byte");
    }
    if (!ParseValue("$", 0)) return false;
    SkipWhitespace();
    if (position_ != size_) return Fail(position_, "$", "trailing data after the JSON value");
    return true;
  }

 private:
  bool Fail(size_t offset, const std::string& json_path, const std::string& message) {
    if (error_) {
      error_->offset = offset;
      error_->path = json_path;
      error_->message = message;
    }
    return false;
  }

  void SkipWhitespace() {
    while (position_ < size_) {
      const char c = data_[position_];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
        ++position_;
      } else {
        break;
      }
    }
  }

  bool ParseValue(const std::string& json_path, int depth) {
    if (depth > limits_.max_depth) {
      return Fail(position_, json_path, "maximum nesting depth exceeded");
    }
    SkipWhitespace();
    if (position_ >= size_) return Fail(position_, json_path, "unexpected end of input");
    const char c = data_[position_];
    switch (c) {
      case '{': return ParseObject(json_path, depth);
      case '[': return ParseArray(json_path, depth);
      case '"': {
        std::string ignored;
        return ParseString(json_path, &ignored);
      }
      case 't':
        if (MatchLiteral("true")) return true;
        return Fail(position_, json_path, "invalid literal");
      case 'f':
        if (MatchLiteral("false")) return true;
        return Fail(position_, json_path, "invalid literal");
      case 'n':
        if (MatchLiteral("null")) return true;
        return Fail(position_, json_path, "invalid literal");
      default:
        if (c == '-' || (c >= '0' && c <= '9')) return ParseNumber(json_path);
        return Fail(position_, json_path, "unexpected character");
    }
  }

  bool MatchLiteral(const char* literal) {
    const size_t length = std::strlen(literal);
    if (position_ + length > size_) return false;
    if (std::memcmp(data_ + position_, literal, length) != 0) return false;
    position_ += length;
    return true;
  }

  bool ParseObject(const std::string& json_path, int depth) {
    ++position_;  // '{'
    SkipWhitespace();
    if (position_ < size_ && data_[position_] == '}') {
      ++position_;
      return true;
    }
    std::vector<std::string> keys;
    for (;;) {
      SkipWhitespace();
      if (position_ >= size_ || data_[position_] != '"') {
        return Fail(position_, json_path, "object key must be a string");
      }
      std::string key;
      if (!ParseString(json_path, &key)) return false;
      for (const std::string& existing : keys) {
        if (existing == key) {
          return Fail(position_, json_path, "duplicate object key \"" + key + "\"");
        }
      }
      keys.push_back(key);
      SkipWhitespace();
      if (position_ >= size_ || data_[position_] != ':') {
        return Fail(position_, json_path, "expected ':' after object key");
      }
      ++position_;
      if (!ParseValue(ChildPath(json_path, key.c_str()), depth + 1)) return false;
      SkipWhitespace();
      if (position_ >= size_) return Fail(position_, json_path, "unterminated object");
      if (data_[position_] == ',') {
        ++position_;
        SkipWhitespace();
        if (position_ < size_ && data_[position_] == '}') {
          return Fail(position_, json_path, "trailing comma in object");
        }
        continue;
      }
      if (data_[position_] == '}') {
        ++position_;
        return true;
      }
      return Fail(position_, json_path, "expected ',' or '}' in object");
    }
  }

  bool ParseArray(const std::string& json_path, int depth) {
    ++position_;  // '['
    SkipWhitespace();
    if (position_ < size_ && data_[position_] == ']') {
      ++position_;
      return true;
    }
    size_t index = 0;
    for (;;) {
      if (!ParseValue(IndexPath(json_path, index), depth + 1)) return false;
      ++index;
      SkipWhitespace();
      if (position_ >= size_) return Fail(position_, json_path, "unterminated array");
      if (data_[position_] == ',') {
        ++position_;
        SkipWhitespace();
        if (position_ < size_ && data_[position_] == ']') {
          return Fail(position_, json_path, "trailing comma in array");
        }
        continue;
      }
      if (data_[position_] == ']') {
        ++position_;
        return true;
      }
      return Fail(position_, json_path, "expected ',' or ']' in array");
    }
  }

  bool ParseNumber(const std::string& json_path) {
    const size_t start = position_;
    if (data_[position_] == '-') ++position_;
    if (position_ >= size_) return Fail(start, json_path, "truncated number");
    if (data_[position_] == '0') {
      ++position_;
      if (position_ < size_ && data_[position_] >= '0' && data_[position_] <= '9') {
        return Fail(start, json_path, "leading zeros are not allowed");
      }
    } else if (data_[position_] >= '1' && data_[position_] <= '9') {
      while (position_ < size_ && data_[position_] >= '0' && data_[position_] <= '9') {
        ++position_;
      }
    } else {
      return Fail(start, json_path, "invalid number");
    }
    if (position_ < size_ && data_[position_] == '.') {
      ++position_;
      if (position_ >= size_ || data_[position_] < '0' || data_[position_] > '9') {
        return Fail(start, json_path, "fraction requires at least one digit");
      }
      while (position_ < size_ && data_[position_] >= '0' && data_[position_] <= '9') {
        ++position_;
      }
    }
    if (position_ < size_ && (data_[position_] == 'e' || data_[position_] == 'E')) {
      ++position_;
      if (position_ < size_ && (data_[position_] == '+' || data_[position_] == '-')) {
        ++position_;
      }
      if (position_ >= size_ || data_[position_] < '0' || data_[position_] > '9') {
        return Fail(start, json_path, "exponent requires at least one digit");
      }
      while (position_ < size_ && data_[position_] >= '0' && data_[position_] <= '9') {
        ++position_;
      }
    }
    const size_t length = position_ - start;
    if (length > 128) return Fail(start, json_path, "number token is too long");
    const std::string token(data_ + start, length);
    char* end = nullptr;
    const double value = _strtod_l(token.c_str(), &end, CLocale());
    if (end != token.c_str() + token.size()) {
      return Fail(start, json_path, "invalid number");
    }
    if (!std::isfinite(value)) {
      return Fail(start, json_path, "number is not finite");
    }
    return true;
  }

  bool ParseHex4(uint32_t* value) {
    if (position_ + 4 > size_) return false;
    uint32_t result = 0;
    for (int i = 0; i < 4; ++i) {
      const char c = data_[position_ + i];
      result <<= 4;
      if (c >= '0' && c <= '9') {
        result |= static_cast<uint32_t>(c - '0');
      } else if (c >= 'a' && c <= 'f') {
        result |= static_cast<uint32_t>(c - 'a' + 10);
      } else if (c >= 'A' && c <= 'F') {
        result |= static_cast<uint32_t>(c - 'A' + 10);
      } else {
        return false;
      }
    }
    position_ += 4;
    *value = result;
    return true;
  }

  bool ParseString(const std::string& json_path, std::string* decoded) {
    const size_t start = position_;
    ++position_;  // opening quote
    decoded->clear();
    size_t raw_bytes = 0;
    while (position_ < size_) {
      const unsigned char c = static_cast<unsigned char>(data_[position_]);
      if (c == '"') {
        ++position_;
        if (raw_bytes > limits_.max_string_bytes) {
          return Fail(start, json_path, "string exceeds the length limit");
        }
        return true;
      }
      if (c < 0x20) {
        return Fail(position_, json_path, "unescaped control character in string");
      }
      if (c == '\\') {
        ++position_;
        if (position_ >= size_) return Fail(position_, json_path, "truncated escape");
        const char escape = data_[position_++];
        switch (escape) {
          case '"': decoded->push_back('"'); break;
          case '\\': decoded->push_back('\\'); break;
          case '/': decoded->push_back('/'); break;
          case 'b': decoded->push_back('\b'); break;
          case 'f': decoded->push_back('\f'); break;
          case 'n': decoded->push_back('\n'); break;
          case 'r': decoded->push_back('\r'); break;
          case 't': decoded->push_back('\t'); break;
          case 'u': {
            uint32_t code_point = 0;
            if (!ParseHex4(&code_point)) {
              return Fail(position_, json_path, "invalid \\u escape");
            }
            if (code_point >= 0xD800 && code_point <= 0xDBFF) {
              if (position_ + 2 > size_ || data_[position_] != '\\' ||
                  data_[position_ + 1] != 'u') {
                return Fail(position_, json_path, "unpaired high surrogate");
              }
              position_ += 2;
              uint32_t low = 0;
              if (!ParseHex4(&low)) {
                return Fail(position_, json_path, "invalid low surrogate escape");
              }
              if (low < 0xDC00 || low > 0xDFFF) {
                return Fail(position_, json_path, "invalid low surrogate");
              }
              code_point = 0x10000 + ((code_point - 0xD800) << 10) + (low - 0xDC00);
            } else if (code_point >= 0xDC00 && code_point <= 0xDFFF) {
              return Fail(position_, json_path, "unpaired low surrogate");
            }
            AppendCodePointUtf8(code_point, decoded);
            raw_bytes += 4;
            break;
          }
          default:
            return Fail(position_, json_path, "invalid escape sequence");
        }
        continue;
      }
      if (c < 0x80) {
        decoded->push_back(static_cast<char>(c));
        ++position_;
        ++raw_bytes;
        continue;
      }
      // Validate and copy one raw UTF-8 sequence.
      int continuation = 0;
      uint32_t code_point = 0;
      if ((c & 0xE0) == 0xC0) {
        continuation = 1;
        code_point = c & 0x1F;
      } else if ((c & 0xF0) == 0xE0) {
        continuation = 2;
        code_point = c & 0x0F;
      } else if ((c & 0xF8) == 0xF0) {
        continuation = 3;
        code_point = c & 0x07;
      } else {
        return Fail(position_, json_path, "invalid UTF-8 lead byte");
      }
      if (position_ + static_cast<size_t>(continuation) >= size_) {
        return Fail(position_, json_path, "truncated UTF-8 sequence");
      }
      for (int i = 1; i <= continuation; ++i) {
        const unsigned char next = static_cast<unsigned char>(data_[position_ + i]);
        if ((next & 0xC0) != 0x80) {
          return Fail(position_, json_path, "invalid UTF-8 continuation byte");
        }
        code_point = (code_point << 6) | (next & 0x3F);
      }
      if ((continuation == 1 && code_point < 0x80) ||
          (continuation == 2 && code_point < 0x800) ||
          (continuation == 3 && code_point < 0x10000) || code_point > 0x10FFFF ||
          (code_point >= 0xD800 && code_point <= 0xDFFF)) {
        return Fail(position_, json_path, "invalid UTF-8 code point");
      }
      for (int i = 0; i <= continuation; ++i) {
        decoded->push_back(data_[position_ + i]);
      }
      position_ += static_cast<size_t>(continuation) + 1;
      raw_bytes += static_cast<size_t>(continuation) + 1;
    }
    return Fail(position_, json_path, "unterminated string");
  }

  const char* data_;
  size_t size_;
  Limits limits_;
  Error* error_;
  size_t position_ = 0;
};

}  // namespace

std::string Error::ToString() const {
  return Format("%s at offset %zu (JSON path %s)", message.c_str(), offset, path.c_str());
}

bool Validate(const char* data, size_t size, const Limits& limits, Error* error) {
  if (!data && size != 0) {
    if (error) error->message = "null data pointer";
    return false;
  }
  Scanner scanner(data, size, limits, error);
  return scanner.Run();
}

bool Validate(const std::string& text, const Limits& limits, Error* error) {
  return Validate(text.data(), text.size(), limits, error);
}

Document::~Document() {
  if (root_) cJSON_Delete(root_);
}

Document::Document(Document&& other) noexcept : root_(other.root_) {
  other.root_ = nullptr;
}

Document& Document::operator=(Document&& other) noexcept {
  if (this != &other) {
    if (root_) cJSON_Delete(root_);
    root_ = other.root_;
    other.root_ = nullptr;
  }
  return *this;
}

bool Document::Parse(const char* data, size_t size, const Limits& limits, Document* output,
                     std::string* error) {
  if (!output) {
    if (error) *error = "internal: null output document";
    return false;
  }
  Error validation;
  if (!Validate(data, size, limits, &validation)) {
    if (error) *error = validation.ToString();
    return false;
  }
  const std::string copy(data, size);
  const char* end = nullptr;
  cJSON* root = cJSON_ParseWithLengthOpts(copy.c_str(), copy.size() + 1, &end, 1);
  if (!root) {
    if (error) *error = "cJSON could not parse a document that passed strict validation";
    return false;
  }
  if (output->root_) cJSON_Delete(output->root_);
  output->root_ = root;
  return true;
}

bool Document::Parse(const std::string& text, const Limits& limits, Document* output,
                     std::string* error) {
  return Parse(text.data(), text.size(), limits, output, error);
}

bool Document::ParseFile(const std::filesystem::path& path, const Limits& limits,
                         Document* output, std::string* error) {
  std::string content;
  std::string read_error;
  if (!path::ReadFileToString(path, limits.max_bytes, &content, &read_error)) {
    if (error) *error = read_error;
    return false;
  }
  return Parse(content, limits, output, error);
}

cJSON* Document::Release() {
  cJSON* root = root_;
  root_ = nullptr;
  return root;
}

std::string PrintUnformatted(const cJSON* value) {
  if (!value) return std::string();
  char* text = cJSON_PrintUnformatted(value);
  if (!text) return std::string();
  std::string result(text);
  cJSON_free(text);
  return result;
}

std::string TypeName(const cJSON* value) {
  if (!value) return "missing";
  switch (value->type & 0xFF) {
    case cJSON_False:
    case cJSON_True: return "boolean";
    case cJSON_NULL: return "null";
    case cJSON_Number: return "number";
    case cJSON_String: return "string";
    case cJSON_Array: return "array";
    case cJSON_Object: return "object";
    default: return "unknown";
  }
}

bool GetString(const cJSON* object, const char* key, const std::string& path,
               std::string* output, std::string* error) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(object, key);
  if (!item) {
    if (error) *error = ChildPath(path, key) + ": missing required string";
    return false;
  }
  if (!cJSON_IsString(item) || !item->valuestring) {
    if (error) {
      *error = ChildPath(path, key) + ": expected string, got " + TypeName(item);
    }
    return false;
  }
  if (!IsValidUtf8(item->valuestring, std::strlen(item->valuestring))) {
    if (error) *error = ChildPath(path, key) + ": string is not valid UTF-8";
    return false;
  }
  *output = item->valuestring;
  return true;
}

bool GetNumber(const cJSON* object, const char* key, const std::string& path, double* output,
               std::string* error) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(object, key);
  if (!item) {
    if (error) *error = ChildPath(path, key) + ": missing required number";
    return false;
  }
  if (!cJSON_IsNumber(item) || !std::isfinite(item->valuedouble)) {
    if (error) {
      *error = ChildPath(path, key) + ": expected finite number, got " + TypeName(item);
    }
    return false;
  }
  *output = item->valuedouble;
  return true;
}

bool GetBool(const cJSON* object, const char* key, const std::string& path, bool* output,
             std::string* error) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(object, key);
  if (!item) {
    if (error) *error = ChildPath(path, key) + ": missing required boolean";
    return false;
  }
  if (!cJSON_IsBool(item)) {
    if (error) {
      *error = ChildPath(path, key) + ": expected boolean, got " + TypeName(item);
    }
    return false;
  }
  *output = cJSON_IsTrue(item) != 0;
  return true;
}

bool GetInt(const cJSON* object, const char* key, const std::string& path, int* output,
            std::string* error) {
  double number = 0;
  std::string local_error;
  if (!GetNumber(object, key, path, &number, &local_error)) {
    if (error) *error = local_error;
    return false;
  }
  if (number < -2147483648.0 || number > 2147483647.0 || std::floor(number) != number) {
    if (error) *error = ChildPath(path, key) + ": expected a 32-bit integer";
    return false;
  }
  *output = static_cast<int>(number);
  return true;
}

std::string ChildPath(const std::string& base, const char* key) {
  std::string result = base;
  result += ".";
  result += key ? key : "?";
  return result;
}

std::string IndexPath(const std::string& base, size_t index) {
  return base + "[" + std::to_string(index) + "]";
}

}  // namespace dw::json
