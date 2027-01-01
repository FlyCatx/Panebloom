// 带大小和深度限制的 JSON 解析。主要接口为 ToString、Validate、Parse。
#pragma once

#include <cstddef>
#include <filesystem>
#include <string>

struct cJSON;

namespace dw::json {

struct Limits {
  size_t max_bytes = 4ull * 1024ull * 1024ull;
  size_t max_string_bytes = 256ull * 1024ull;
  int max_depth = 64;
};

struct Error {
  size_t offset = 0;
  std::string path;
  std::string message;

  std::string ToString() const;
};

// Strict pre-validation before handing bytes to cJSON. Rejects duplicate object
// keys, embedded NUL, invalid UTF-8, invalid escapes/surrogate pairs, non-finite
// or malformed numbers, excessive depth, excessive string length, and trailing
// data. cJSON is used as the DOM parser, not as a validator.
bool Validate(const char* data, size_t size, const Limits& limits, Error* error);
bool Validate(const std::string& text, const Limits& limits, Error* error);

class Document {
 public:
  Document() = default;
  ~Document();
  Document(const Document&) = delete;
  Document& operator=(const Document&) = delete;
  Document(Document&& other) noexcept;
  Document& operator=(Document&& other) noexcept;

  static bool Parse(const char* data, size_t size, const Limits& limits, Document* output,
                    std::string* error);
  static bool Parse(const std::string& text, const Limits& limits, Document* output,
                    std::string* error);
  static bool ParseFile(const std::filesystem::path& path, const Limits& limits,
                        Document* output, std::string* error);

  cJSON* root() const { return root_; }
  cJSON* Release();

 private:
  cJSON* root_ = nullptr;
};

std::string PrintUnformatted(const cJSON* value);
std::string TypeName(const cJSON* value);

// Typed accessors. `path` is the JSON path used in error messages.
bool GetString(const cJSON* object, const char* key, const std::string& path,
               std::string* output, std::string* error);
bool GetNumber(const cJSON* object, const char* key, const std::string& path, double* output,
               std::string* error);
bool GetBool(const cJSON* object, const char* key, const std::string& path, bool* output,
             std::string* error);
bool GetInt(const cJSON* object, const char* key, const std::string& path, int* output,
            std::string* error);
std::string ChildPath(const std::string& base, const char* key);
std::string IndexPath(const std::string& base, size_t index);

}  // namespace dw::json
