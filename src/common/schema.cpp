// 配置结构与字段校验。主要接口为 IsSchemaObjectOrBool、Item、ChildPath。
#include "common/schema.h"

#include <cmath>
#include <cstring>
#include <memory>
#include <regex>

#include "common/json.h"
#include "common/path.h"
#include "common/strings.h"
#include "cJSON.h"

namespace dw::schema {
namespace {

bool IsSchemaObjectOrBool(const cJSON* node) {
  return cJSON_IsObject(node) || cJSON_IsBool(node);
}

const cJSON* Item(const cJSON* object, const char* key) {
  return cJSON_GetObjectItemCaseSensitive(object, key);
}

std::string ChildPath(const std::string& base, const char* key) {
  return base + "." + key;
}

bool IsAllowedKeyword(const char* key) {
  static const char* kAllowed[] = {
      "$schema",  "$id",      "$comment",   "title",     "description",
      "default",  "examples", "format",     "readOnly",  "writeOnly",
      "type",     "properties", "required", "additionalProperties",
      "items",    "enum",     "const",      "minimum",   "maximum",
      "exclusiveMinimum", "exclusiveMaximum", "minLength", "maxLength",
      "pattern",  "minItems", "maxItems",   "uniqueItems",
  };
  for (const char* allowed : kAllowed) {
    if (std::strcmp(key, allowed) == 0) return true;
  }
  return false;
}

size_t CountCodePoints(const char* text) {
  size_t count = 0;
  for (const unsigned char* p = reinterpret_cast<const unsigned char*>(text); *p; ++p) {
    if ((*p & 0xC0) != 0x80) ++count;
  }
  return count;
}

bool DeepEqual(const cJSON* a, const cJSON* b) {
  if (!a || !b) return a == b;
  if ((a->type & 0xFF) != (b->type & 0xFF)) return false;
  switch (a->type & 0xFF) {
    case cJSON_False:
    case cJSON_True:
    case cJSON_NULL: return true;
    case cJSON_Number: return a->valuedouble == b->valuedouble;
    case cJSON_String:
      return a->valuestring && b->valuestring &&
             std::strcmp(a->valuestring, b->valuestring) == 0;
    case cJSON_Array: {
      if (cJSON_GetArraySize(a) != cJSON_GetArraySize(b)) return false;
      for (int i = 0; i < cJSON_GetArraySize(a); ++i) {
        if (!DeepEqual(cJSON_GetArrayItem(a, i), cJSON_GetArrayItem(b, i))) return false;
      }
      return true;
    }
    case cJSON_Object: {
      if (cJSON_GetArraySize(a) != cJSON_GetArraySize(b)) return false;
      for (const cJSON* item = a->child; item; item = item->next) {
        if (!item->string) return false;
        const cJSON* other = cJSON_GetObjectItemCaseSensitive(b, item->string);
        if (!other || !DeepEqual(item, other)) return false;
      }
      return true;
    }
    default: return false;
  }
}

bool MatchesType(const cJSON* instance, const std::string& type, bool* invalid_type_name) {
  *invalid_type_name = false;
  if (type == "object") return cJSON_IsObject(instance) != 0;
  if (type == "array") return cJSON_IsArray(instance) != 0;
  if (type == "string") return cJSON_IsString(instance) != 0;
  if (type == "number") return cJSON_IsNumber(instance) != 0;
  if (type == "integer") {
    return cJSON_IsNumber(instance) != 0 && std::floor(instance->valuedouble) ==
                                                 instance->valuedouble;
  }
  if (type == "boolean") return cJSON_IsBool(instance) != 0;
  if (type == "null") return cJSON_IsNull(instance) != 0;
  *invalid_type_name = true;
  return false;
}

bool IsIntegerValue(const cJSON* value) {
  return cJSON_IsNumber(value) && std::floor(value->valuedouble) == value->valuedouble;
}

}  // namespace

Validator::Validator() = default;

Validator::~Validator() {
  if (root_) cJSON_Delete(root_);
}

Validator::Validator(Validator&& other) noexcept : root_(other.root_) {
  other.root_ = nullptr;
}

Validator& Validator::operator=(Validator&& other) noexcept {
  if (this != &other) {
    if (root_) cJSON_Delete(root_);
    root_ = other.root_;
    other.root_ = nullptr;
  }
  return *this;
}

bool Validator::LoadFile(const std::filesystem::path& file_path, std::string* error) {
  json::Limits limits;
  limits.max_bytes = 1024 * 1024;
  std::string content;
  if (!path::ReadFileToString(file_path, limits.max_bytes, &content, error)) return false;
  if (!LoadText(content, error)) {
    if (error) *error = "schema " + Utf16ToUtf8(file_path.wstring()) + ": " + *error;
    return false;
  }
  return true;
}

bool Validator::LoadText(const std::string& text, std::string* error) {
  json::Limits limits;
  limits.max_bytes = 1024 * 1024;
  json::Document document;
  if (!json::Document::Parse(text, limits, &document, error)) return false;
  if (!CheckDefinition(document.root(), "$", error)) return false;
  if (root_) cJSON_Delete(root_);
  root_ = document.Release();
  return true;
}

bool Validator::CheckDefinition(const cJSON* node, const std::string& path,
                                std::string* error) {
  if (cJSON_IsBool(node)) return true;
  if (!cJSON_IsObject(node)) {
    if (error) *error = path + ": schema must be an object or boolean";
    return false;
  }
  for (const cJSON* item = node->child; item; item = item->next) {
    if (!item->string) {
      if (error) *error = path + ": schema object has an invalid key";
      return false;
    }
    if (!IsAllowedKeyword(item->string)) {
      if (error) {
        *error = path + "." + item->string +
                 ": unsupported JSON Schema keyword (supported subset is documented)";
      }
      return false;
    }
  }
  const cJSON* type = Item(node, "type");
  if (type) {
    if (cJSON_IsString(type)) {
      static const char* kTypes[] = {"object", "array", "string", "number",
                                     "integer", "boolean", "null"};
      bool found = false;
      for (const char* name : kTypes) {
        if (std::strcmp(type->valuestring, name) == 0) found = true;
      }
      if (!found) {
        if (error) *error = path + ".type: unknown type name";
        return false;
      }
    } else if (cJSON_IsArray(type)) {
      if (cJSON_GetArraySize(type) == 0) {
        if (error) *error = path + ".type: type array must not be empty";
        return false;
      }
      for (const cJSON* entry = type->child; entry; entry = entry->next) {
        if (!cJSON_IsString(entry)) {
          if (error) *error = path + ".type: entries must be strings";
          return false;
        }
        static const char* kTypes[] = {"object", "array", "string", "number",
                                       "integer", "boolean", "null"};
        bool found = false;
        for (const char* name : kTypes) {
          if (std::strcmp(entry->valuestring, name) == 0) found = true;
        }
        if (!found) {
          if (error) *error = path + ".type: unknown type name";
          return false;
        }
      }
    } else {
      if (error) *error = path + ".type: must be a string or array of strings";
      return false;
    }
  }
  const cJSON* properties = Item(node, "properties");
  if (properties) {
    if (!cJSON_IsObject(properties)) {
      if (error) *error = path + ".properties: must be an object";
      return false;
    }
    for (const cJSON* property = properties->child; property; property = property->next) {
      if (!property->string) {
        if (error) *error = path + ".properties: invalid property name";
        return false;
      }
      if (!CheckDefinition(property, ChildPath(ChildPath(path, "properties"), property->string),
                           error)) {
        return false;
      }
    }
  }
  const cJSON* required = Item(node, "required");
  if (required) {
    if (!cJSON_IsArray(required)) {
      if (error) *error = path + ".required: must be an array";
      return false;
    }
    for (const cJSON* entry = required->child; entry; entry = entry->next) {
      if (!cJSON_IsString(entry)) {
        if (error) *error = path + ".required: entries must be strings";
        return false;
      }
    }
  }
  const cJSON* additional = Item(node, "additionalProperties");
  if (additional) {
    if (!IsSchemaObjectOrBool(additional)) {
      if (error) *error = path + ".additionalProperties: must be a schema or boolean";
      return false;
    }
    if (!CheckDefinition(additional, path + ".additionalProperties", error)) return false;
  }
  const cJSON* items = Item(node, "items");
  if (items) {
    if (!IsSchemaObjectOrBool(items)) {
      if (error) *error = path + ".items: tuple validation is not supported";
      return false;
    }
    if (!CheckDefinition(items, path + ".items", error)) return false;
  }
  const cJSON* pattern = Item(node, "pattern");
  if (pattern) {
    if (!cJSON_IsString(pattern)) {
      if (error) *error = path + ".pattern: must be a string";
      return false;
    }
    try {
      std::regex compiled(pattern->valuestring, std::regex::ECMAScript);
      (void)compiled;
    } catch (const std::regex_error&) {
      if (error) *error = path + ".pattern: invalid regular expression";
      return false;
    }
  }
  auto require_number = [&](const char* key) {
    const cJSON* value = Item(node, key);
    if (value && !cJSON_IsNumber(value)) {
      if (error) *error = path + "." + key + ": must be a number";
      return false;
    }
    return true;
  };
  if (!require_number("minimum") || !require_number("maximum") ||
      !require_number("exclusiveMinimum") || !require_number("exclusiveMaximum") ||
      !require_number("minLength") || !require_number("maxLength") ||
      !require_number("minItems") || !require_number("maxItems")) {
    return false;
  }
  for (const char* key : {"minLength", "maxLength", "minItems", "maxItems"}) {
    const cJSON* value = Item(node, key);
    if (value && (!IsIntegerValue(value) || value->valuedouble < 0)) {
      if (error) *error = path + "." + key + ": must be a non-negative integer";
      return false;
    }
  }
  const cJSON* unique = Item(node, "uniqueItems");
  if (unique && !cJSON_IsBool(unique)) {
    if (error) *error = path + ".uniqueItems: must be boolean";
    return false;
  }
  const cJSON* enum_values = Item(node, "enum");
  if (enum_values && !cJSON_IsArray(enum_values)) {
    if (error) *error = path + ".enum: must be an array";
    return false;
  }
  return true;
}

bool Validator::Validate(const cJSON* instance, std::vector<std::string>* errors) const {
  if (!root_) {
    if (errors) errors->push_back("$: schema was not loaded");
    return false;
  }
  const bool ok = ValidateNode(root_, instance, "$", errors, 0);
  return ok;
}

bool Validator::Validate(const cJSON* instance, std::string* error) const {
  std::vector<std::string> errors;
  if (Validate(instance, &errors)) return true;
  if (error) {
    std::string joined;
    for (size_t i = 0; i < errors.size(); ++i) {
      if (i) joined += "; ";
      joined += errors[i];
    }
    *error = joined;
  }
  return false;
}

bool Validator::ValidateNode(const cJSON* schema, const cJSON* instance,
                             const std::string& path, std::vector<std::string>* errors,
                             int depth) const {
  if (depth > 128) {
    if (errors) errors->push_back(path + ": schema recursion limit exceeded");
    return false;
  }
  if (cJSON_IsBool(schema)) {
    if (cJSON_IsTrue(schema)) return true;
    if (errors) errors->push_back(path + ": rejected by boolean schema");
    return false;
  }
  bool ok = true;
  const cJSON* type = Item(schema, "type");
  if (type) {
    bool matched = false;
    if (cJSON_IsString(type)) {
      bool invalid = false;
      matched = MatchesType(instance, type->valuestring, &invalid);
      if (invalid) {
        if (errors) errors->push_back(path + ": schema type name is invalid");
        return false;
      }
    } else if (cJSON_IsArray(type)) {
      for (const cJSON* entry = type->child; entry; entry = entry->next) {
        bool invalid = false;
        if (MatchesType(instance, entry->valuestring, &invalid)) matched = true;
      }
    }
    if (!matched) {
      const std::string expected = cJSON_IsString(type)
                                       ? std::string("\"") + type->valuestring + "\""
                                       : std::string("one of the declared types");
      if (errors) {
        errors->push_back(path + ": expected " + expected + ", got " + json::TypeName(instance));
      }
      return false;
    }
  }
  if (cJSON_IsObject(instance)) {
    const cJSON* required = Item(schema, "required");
    if (required) {
      for (const cJSON* entry = required->child; entry; entry = entry->next) {
        if (!cJSON_GetObjectItemCaseSensitive(instance, entry->valuestring)) {
          if (errors) {
            errors->push_back(path + ": missing required property \"" +
                              entry->valuestring + "\"");
          }
          ok = false;
        }
      }
    }
    const cJSON* properties = Item(schema, "properties");
    const cJSON* additional = Item(schema, "additionalProperties");
    for (const cJSON* child = instance->child; child; child = child->next) {
      const cJSON* property_schema =
          properties ? cJSON_GetObjectItemCaseSensitive(properties, child->string) : nullptr;
      if (property_schema) {
        if (!ValidateNode(property_schema, child, ChildPath(path, child->string), errors,
                          depth + 1)) {
          ok = false;
        }
      } else if (additional) {
        if (cJSON_IsBool(additional) && cJSON_IsFalse(additional)) {
          if (errors) {
            errors->push_back(path + ": unknown property \"" + child->string + "\"");
          }
          ok = false;
        } else if (!cJSON_IsBool(additional)) {
          if (!ValidateNode(additional, child, ChildPath(path, child->string), errors,
                            depth + 1)) {
            ok = false;
          }
        }
      }
    }
  }
  if (cJSON_IsArray(instance)) {
    const cJSON* items = Item(schema, "items");
    if (items) {
      int index = 0;
      for (const cJSON* child = instance->child; child; child = child->next, ++index) {
        if (!ValidateNode(items, child, json::IndexPath(path, static_cast<size_t>(index)),
                          errors, depth + 1)) {
          ok = false;
        }
      }
    }
    const cJSON* min_items = Item(schema, "minItems");
    const cJSON* max_items = Item(schema, "maxItems");
    const int size = cJSON_GetArraySize(instance);
    if (min_items && size < static_cast<int>(min_items->valuedouble)) {
      if (errors) {
        errors->push_back(path + ": expected at least " +
                          std::to_string(static_cast<int>(min_items->valuedouble)) +
                          " items, got " + std::to_string(size));
      }
      ok = false;
    }
    if (max_items && size > static_cast<int>(max_items->valuedouble)) {
      if (errors) {
        errors->push_back(path + ": expected at most " +
                          std::to_string(static_cast<int>(max_items->valuedouble)) +
                          " items, got " + std::to_string(size));
      }
      ok = false;
    }
    const cJSON* unique = Item(schema, "uniqueItems");
    if (unique && cJSON_IsTrue(unique)) {
      int index = 0;
      for (const cJSON* a = instance->child; a; a = a->next, ++index) {
        int other_index = 0;
        for (const cJSON* b = instance->child; b && b != a; b = b->next, ++other_index) {
          if (DeepEqual(a, b)) {
            if (errors) {
              errors->push_back(path + ": duplicate item at indexes " +
                                std::to_string(other_index) + " and " +
                                std::to_string(index));
            }
            ok = false;
            break;
          }
        }
      }
    }
  }
  if (cJSON_IsString(instance)) {
    const size_t length = CountCodePoints(instance->valuestring);
    const cJSON* min_length = Item(schema, "minLength");
    const cJSON* max_length = Item(schema, "maxLength");
    if (min_length && length < static_cast<size_t>(min_length->valuedouble)) {
      if (errors) {
        errors->push_back(path + ": string is shorter than minLength " +
                          std::to_string(static_cast<int>(min_length->valuedouble)));
      }
      ok = false;
    }
    if (max_length && length > static_cast<size_t>(max_length->valuedouble)) {
      if (errors) {
        errors->push_back(path + ": string is longer than maxLength " +
                          std::to_string(static_cast<int>(max_length->valuedouble)));
      }
      ok = false;
    }
    const cJSON* pattern = Item(schema, "pattern");
    if (pattern) {
      try {
        std::regex compiled(pattern->valuestring, std::regex::ECMAScript);
        if (!std::regex_search(instance->valuestring, compiled)) {
          if (errors) {
            errors->push_back(path + ": string does not match pattern \"" +
                              pattern->valuestring + "\"");
          }
          ok = false;
        }
      } catch (const std::regex_error&) {
        if (errors) errors->push_back(path + ": schema pattern failed to compile");
        ok = false;
      }
    }
  }
  if (cJSON_IsNumber(instance)) {
    auto check = [&](const char* key, bool exclusive, bool upper) {
      const cJSON* bound = Item(schema, key);
      if (!bound) return;
      const double value = instance->valuedouble;
      const double limit = bound->valuedouble;
      const bool failed = upper ? (exclusive ? value >= limit : value > limit)
                                : (exclusive ? value <= limit : value < limit);
      if (failed) {
        if (errors) {
          errors->push_back(path + ": value " + FormatDouble(value, 6) + " violates " +
                            key + " " + FormatDouble(limit, 6));
        }
        ok = false;
      }
    };
    check("minimum", false, false);
    check("maximum", false, true);
    check("exclusiveMinimum", true, false);
    check("exclusiveMaximum", true, true);
  }
  const cJSON* enum_values = Item(schema, "enum");
  if (enum_values) {
    bool found = false;
    for (const cJSON* entry = enum_values->child; entry; entry = entry->next) {
      if (DeepEqual(entry, instance)) {
        found = true;
        break;
      }
    }
    if (!found) {
      if (errors) errors->push_back(path + ": value is not one of the enum alternatives");
      ok = false;
    }
  }
  const cJSON* constant = Item(schema, "const");
  if (constant && !DeepEqual(constant, instance)) {
    if (errors) errors->push_back(path + ": value does not equal const");
    ok = false;
  }
  return ok;
}

}  // namespace dw::schema
