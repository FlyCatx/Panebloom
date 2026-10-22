#pragma once

#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <string>

#include "calendar/calendar_model.h"
#include "i18n/localization.h"

namespace dw::config {

// User preferences that are independent from widget layout and user content.
// Stored in <data-dir>/settings.json with an atomic commit and revision.
struct UserSettings {
  int schema_version = 1;
  i18n::Locale locale = i18n::Locale::kZhCN;
  calendar::WeekStart week_start = calendar::WeekStart::kMonday;
  bool open_manager_on_start = false;
  bool autostart = false;
  std::string edit_shortcut = "Ctrl+Alt+Shift+W";
  // 界面主题与强调色只影响管理/编辑器窗口，不改变用户组件内容。
  std::string ui_theme = "system";  // system | dark | light
  std::string ui_accent;            // 空表示跟随 token/系统；否则 #RRGGBB
  // 旧版字段只兼容读取，不再写回，也不影响渲染。
  std::string ui_material = "system";
  bool welcome_note_created = false;
  bool default_layout_seeded = false;
  uint64_t revision = 0;
  bool read_only = false;
  std::string load_warning;
  std::filesystem::path path;

  bool Load(const std::filesystem::path& data_dir, std::string* error);
  bool Save(std::string* error);
};

// Parses "Ctrl+Alt+E" style shortcuts. Returns false for unknown modifiers,
// missing key names or duplicate modifiers. `modifiers` receives MOD_* flags,
// `virtual_key` receives a VK_* code.
bool ParseShortcut(const std::string& text, UINT* modifiers, UINT* virtual_key);
std::string FormatShortcut(UINT modifiers, UINT virtual_key);

}  // namespace dw::config
