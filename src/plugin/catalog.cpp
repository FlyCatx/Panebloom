// 插件清单发现与校验。主要接口为 Item、ReadString、Catalog::Load。
#include "plugin/catalog.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <set>

#include "common/json.h"
#include "common/path.h"
#include "common/schema.h"
#include "common/strings.h"
#include "cJSON.h"

namespace dw::plugin {
namespace {

const cJSON* Item(const cJSON* object, const char* key) {
  return cJSON_GetObjectItemCaseSensitive(object, key);
}

bool ReadString(const cJSON* object, const char* key, const std::string& path,
                std::string* value, std::string* error) {
  const cJSON* item = Item(object, key);
  if (!item) {
    if (error) *error = path + "." + key + ": missing string";
    return false;
  }
  if (!cJSON_IsString(item) || !item->valuestring ||
      !IsValidUtf8(item->valuestring, std::strlen(item->valuestring))) {
    if (error) *error = path + "." + key + ": expected a UTF-8 string";
    return false;
  }
  *value = item->valuestring;
  return true;
}

}  // namespace

bool Catalog::Load(const std::filesystem::path& plugin_root,
                   const std::filesystem::path& schema_dir, std::string* error) {
  packages_.clear();
  last_error_.clear();
  if (!path::IsDirectory(plugin_root)) {
    last_error_ = "plugin root does not exist: " + Utf16ToUtf8(plugin_root.wstring());
    if (error) *error = last_error_;
    return true;  // An empty catalog is valid; plugin widgets will show a placeholder.
  }
  schema::Validator validator;
  std::string schema_error;
  const std::filesystem::path schema_path = schema_dir / "plugin.schema.json";
  if (!validator.LoadFile(schema_path, &schema_error)) {
    last_error_ = "cannot load plugin schema: " + schema_error;
    if (error) *error = last_error_;
    return false;
  }

  std::set<std::string> ids;
  std::error_code ec;
  std::vector<std::filesystem::path> directories;
  for (const auto& entry : std::filesystem::directory_iterator(plugin_root, ec)) {
    if (ec) break;
    if (entry.is_directory(ec)) directories.push_back(entry.path());
  }
  std::sort(directories.begin(), directories.end());
  for (const auto& directory : directories) {
    const std::filesystem::path manifest = directory / "plugin.json";
    if (!path::PathExists(manifest)) continue;
    json::Document document;
    json::Limits limits;
    limits.max_bytes = 256 * 1024;
    std::string parse_error;
    if (!json::Document::ParseFile(manifest, limits, &document, &parse_error)) {
      last_error_ = Utf16ToUtf8(manifest.wstring()) + ": " + parse_error;
      continue;
    }
    std::vector<std::string> schema_errors;
    if (!validator.Validate(document.root(), &schema_errors)) {
      std::string joined;
      for (const auto& message : schema_errors) {
        if (!joined.empty()) joined += "; ";
        joined += message;
      }
      last_error_ = Utf16ToUtf8(manifest.wstring()) + ": " + joined;
      continue;
    }
    const cJSON* root = document.root();
    PluginPackage package;
    package.package_dir = directory;
    package.manifest_path = manifest;
    std::string field_error;
    if (!ReadString(root, "id", "$", &package.id, &field_error) ||
        !ReadString(root, "name", "$", &package.name, &field_error) ||
        !ReadString(root, "version", "$", &package.version, &field_error)) {
      last_error_ = Utf16ToUtf8(manifest.wstring()) + ": " + field_error;
      continue;
    }
    if (!ids.insert(package.id).second) {
      last_error_ = "duplicate plugin id: " + package.id;
      continue;
    }
    const cJSON* entry = Item(root, "entry");
    if (!entry) {
      last_error_ = "plugin manifest has no entry object: " + package.id;
      continue;
    }
    std::string relative_entry;
    if (!ReadString(entry, "windows-x64", "$.entry", &relative_entry, &field_error)) {
      last_error_ = package.id + ": " + field_error;
      continue;
    }
    std::filesystem::path relative_path;
    std::string path_error;
    if (!path::SafeRelativePath(relative_entry, &relative_path, &path_error)) {
      last_error_ = package.id + ": invalid entry path: " + path_error;
      continue;
    }
    const std::filesystem::path dll = directory / relative_path;
    if (!path::IsWithin(directory, dll) || !path::PathExists(dll) || path::IsDirectory(dll)) {
      last_error_ = package.id + ": entry DLL is missing or outside the package";
      continue;
    }
    package.dll_path = dll;
    const cJSON* settings_schema = Item(root, "settings_schema");
    if (settings_schema) {
      if (!cJSON_IsString(settings_schema) || !settings_schema->valuestring ||
          settings_schema->valuestring[0] == '\0') {
        last_error_ = package.id + ": settings_schema is invalid";
        continue;
      }
      std::filesystem::path schema_relative;
      if (!path::SafeRelativePath(settings_schema->valuestring, &schema_relative, &path_error)) {
        last_error_ = package.id + ": settings_schema is unsafe";
        continue;
      }
      const std::filesystem::path full = directory / schema_relative;
      if (!path::IsWithin(directory, full) || !path::PathExists(full)) {
        last_error_ = package.id + ": settings schema file is missing";
        continue;
      }
      package.settings_schema_path = full;
    }
    const cJSON* capabilities = Item(root, "capabilities");
    if (capabilities && cJSON_IsArray(capabilities)) {
      for (const cJSON* capability = capabilities->child; capability; capability = capability->next) {
        if (!cJSON_IsString(capability) || !capability->valuestring) continue;
        const std::string name = capability->valuestring;
        if (name == "trusted" || name == "elevated" || name == "host-process" ||
            name == "system") {
          last_error_ = package.id + ": package requests an unavailable capability: " + name;
          package.id.clear();
          break;
        }
        package.requested_capabilities.push_back(name);
      }
      if (package.id.empty()) continue;
    }
    if (const cJSON* description = Item(root, "description")) {
      if (cJSON_IsString(description) && description->valuestring) {
        package.description = description->valuestring;
      }
    }
    packages_.push_back(std::move(package));
  }
  return true;
}

const PluginPackage* Catalog::Find(const std::string& id) const {
  for (const auto& package : packages_) {
    if (package.id == id) return &package;
  }
  return nullptr;
}

}  // namespace dw::plugin
