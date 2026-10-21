#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

struct cJSON;

namespace dw::schema {

// Implements a deliberately small, documented JSON Schema subset. Anything
// outside the subset is rejected when the schema is loaded; it is never silently
// ignored.
//
// Supported: type, properties, required, additionalProperties, items, enum,
// const, minimum, maximum, exclusiveMinimum, exclusiveMaximum, minLength,
// maxLength, pattern (ECMAScript), minItems, maxItems, uniqueItems, boolean
// schemas, and the annotations $schema, $id, title, description, $comment,
// default, examples, format, readOnly, writeOnly.
class Validator {
 public:
  Validator();
  ~Validator();
  Validator(const Validator&) = delete;
  Validator& operator=(const Validator&) = delete;
  Validator(Validator&&) noexcept;
  Validator& operator=(Validator&&) noexcept;

  bool LoadFile(const std::filesystem::path& path, std::string* error);
  bool LoadText(const std::string& text, std::string* error);
  bool valid() const { return root_ != nullptr; }

  // Returns true when valid. Errors are human-readable and include a JSON path.
  bool Validate(const cJSON* instance, std::vector<std::string>* errors) const;
  bool Validate(const cJSON* instance, std::string* error) const;

 private:
  bool CheckDefinition(const cJSON* node, const std::string& path, std::string* error);
  bool ValidateNode(const cJSON* schema, const cJSON* instance, const std::string& path,
                    std::vector<std::string>* errors, int depth) const;

  cJSON* root_ = nullptr;
};

}  // namespace dw::schema
