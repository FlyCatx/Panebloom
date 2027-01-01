// 插件清单发现与校验。主要接口为 Load、Find。
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace dw::plugin {

struct PluginPackage {
  std::string id;
  std::string name;
  std::string version;
  std::filesystem::path package_dir;
  std::filesystem::path manifest_path;
  std::filesystem::path dll_path;
  std::filesystem::path settings_schema_path;
  std::vector<std::string> widget_types;
  std::vector<std::string> requested_capabilities;
  std::string description;
};

// Scans a plugin root. Only metadata is read here: the host process never calls
// LoadLibrary on a package DLL. Package paths are validated to stay inside the
// package directory and entry files must exist.
class Catalog {
 public:
  bool Load(const std::filesystem::path& plugin_root,
            const std::filesystem::path& schema_dir, std::string* error);
  const PluginPackage* Find(const std::string& id) const;
  const std::vector<PluginPackage>& packages() const { return packages_; }
  const std::string& last_error() const { return last_error_; }

 private:
  std::vector<PluginPackage> packages_;
  std::string last_error_;
};

}  // namespace dw::plugin
