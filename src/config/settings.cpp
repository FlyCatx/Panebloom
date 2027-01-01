/*
 * 功能：读取、校验并原子保存用户偏好，解析快捷键。
 * 主要函数：UserSettings::Load、UserSettings::Save、ParseShortcut、FormatShortcut。
 * 生命周期：path 指向显式 --data-dir；文件写入失败不修改旧文件，
 * 未来 schema 版本保持只读。
 */
#include "config/settings.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <set>
#include <vector>

#include "common/json.h"
#include "common/path.h"
#include "common/strings.h"
#include "cJSON.h"

namespace dw::config {
namespace {

const cJSON* Opt(const cJSON* object, const char* key) {
  return cJSON_GetObjectItemCaseSensitive(object, key);
}

bool ReadString(const cJSON* object, const char* key, std::string* value) {
  const cJSON* item = Opt(object, key);
  if (!item) return false;
  if (!cJSON_IsString(item) || !item->valuestring) return false;
  const size_t length = std::strlen(item->valuestring);
  if (!IsValidUtf8(item->valuestring, length)) return false;
  *value = std::string(item->valuestring, length);
  return true;
}

bool ReadBool(const cJSON* object, const char* key, bool* value) {
  const cJSON* item = Opt(object, key);
  if (!item || !cJSON_IsBool(item)) return false;
  *value = cJSON_IsTrue(item) != 0;
  return true;
}

bool ReadNumberInRange(const cJSON* object, const char* key, double minimum, double maximum,
                       double* value) {
  const cJSON* item = Opt(object, key);
  if (!item || !cJSON_IsNumber(item) || !std::isfinite(item->valuedouble)) return false;
  if (item->valuedouble < minimum || item->valuedouble > maximum) return false;
  *value = item->valuedouble;
  return true;
}

bool ReadRevision(const cJSON* object, uint64_t* value) {
  const cJSON* item = Opt(object, "revision");
  if (!item || !cJSON_IsNumber(item) || !std::isfinite(item->valuedouble) ||
      item->valuedouble < 0 || std::floor(item->valuedouble) != item->valuedouble ||
      item->valuedouble > 9007199254740991.0) {
    return false;
  }
  *value = static_cast<uint64_t>(item->valuedouble);
  return true;
}

std::string Serialize(const UserSettings& settings) {
  std::string out = "{\n  \"schema_version\": 1,\n  \"revision\": ";
  out += std::to_string(settings.revision);
  out += ",\n  \"locale\": \"";
  out += i18n::LocaleCode(settings.locale);
  out += "\",\n  \"week_start\": \"";
  out += settings.week_start == calendar::WeekStart::kSunday ? "sunday" : "monday";
  out += "\",\n  \"open_manager_on_start\": ";
  out += settings.open_manager_on_start ? "true" : "false";
  out += ",\n  \"autostart\": ";
  out += settings.autostart ? "true" : "false";
  out += ",\n  \"startup_method\": \"" + JsonEscape(settings.startup_method) + "\"";
  out += ",\n  \"edit_shortcut\": \"";
  out += JsonEscape(settings.edit_shortcut);
  out += "\",\n  \"ui_theme\": \"";
  out += JsonEscape(settings.ui_theme);
  out += "\",\n  \"ui_material\": \"";
  out += JsonEscape(settings.ui_material);
  out += "\",\n  \"menu_material\": \"";
  out += JsonEscape(settings.menu_material);
  out += "\",\n  \"widget_scale\": "+std::to_string(settings.widget_scale)+",\n  \"task_style\": \"";
  out += JsonEscape(settings.task_style);
  out += "\",\n  \"ui_accent\": \"";
  out += JsonEscape(settings.ui_accent);
  out += "\",\n  \"welcome_note_created\": ";
  out += settings.welcome_note_created ? "true" : "false";
  out += ",\n  \"default_layout_seeded\": ";
  out += settings.default_layout_seeded ? "true" : "false";
  out += ",\n  \"glass\": {\n    \"mode\": \"";
  out += JsonEscape(settings.glass.mode);
  out += "\",\n    \"card_style\": \"" + JsonEscape(settings.glass.card_style);
  out += "\",\n    \"blur\": ";
  out += std::to_string(settings.glass.blur);
  out += ",\n    \"background_opacity\": ";
  out += std::to_string(settings.glass.background_opacity);
  out += ",\n    \"tint\": ";
  out += std::to_string(settings.glass.tint);
  out += ",\n    \"refraction\": ";
  out += std::to_string(settings.glass.refraction);
  out += ",\n    \"band_dip\": ";
  out += std::to_string(settings.glass.band_dip);
  out += ",\n    \"ior\": ";
  out += std::to_string(settings.glass.ior);
  out += ",\n    \"dispersion\": ";
  out += std::to_string(settings.glass.dispersion);
  out += ",\n    \"fresnel\": ";
  out += std::to_string(settings.glass.fresnel);
  out += ",\n    \"glare\": ";
  out += std::to_string(settings.glass.glare);
  out += ",\n    \"light_angle\": ";
  out += std::to_string(settings.glass.light_angle);
  out += ",\n    \"exposure\": ";
  out += std::to_string(settings.glass.exposure);
  out += "\n  }\n}\n";
  return out;
}

}  // namespace

bool UserSettings::Load(const std::filesystem::path& data_dir, std::string* error) {
  path = data_dir / L"settings.json";
  load_warning.clear();
  read_only = false;
  if (!path::PathExists(path)) return true;
  json::Document document;
  json::Limits limits;
  limits.max_bytes = 256 * 1024;
  std::string parse_error;
  if (!json::Document::ParseFile(path, limits, &document, &parse_error)) {
    read_only = true;
    load_warning = "settings.json is unreadable: " + parse_error;
    if (error) *error = load_warning;
    return true;
  }
  const cJSON* root = document.root();
  if (!cJSON_IsObject(root)) {
    read_only = true;
    load_warning = "settings.json root is not an object";
    if (error) *error = load_warning;
    return true;
  }
  const cJSON* version = Opt(root, "schema_version");
  if (cJSON_IsNumber(version) && version->valuedouble > 1) {
    read_only = true;
    load_warning = "settings.json uses a newer schema version; preferences are read-only";
    if (error) *error = load_warning;
    return true;
  }
  if (!ReadRevision(root, &revision)) revision = 0;
  std::string text;
  if (ReadString(root, "locale", &text)) {
    i18n::Locale parsed_locale = i18n::Locale::kZhCN;
    if (i18n::ParseLocale(text, &parsed_locale)) {
      this->locale = parsed_locale;
    } else {
      load_warning = "settings.json has an unknown locale; using zh-CN";
    }
  }
  if (ReadString(root, "week_start", &text)) {
    if (text == "sunday") {
      week_start = calendar::WeekStart::kSunday;
    } else if (text == "monday") {
      week_start = calendar::WeekStart::kMonday;
    } else {
      load_warning = "settings.json has an unknown week_start; using Monday";
    }
  }
  ReadBool(root, "open_manager_on_start", &open_manager_on_start);
  ReadBool(root, "autostart", &autostart);
  if(ReadString(root,"startup_method",&text)&&(text=="registry"||text=="task"||text=="service"))startup_method=text;
  ReadBool(root, "welcome_note_created", &welcome_note_created);
  ReadBool(root, "default_layout_seeded", &default_layout_seeded);
  if (ReadString(root, "edit_shortcut", &text)) {
    UINT modifiers = 0;
    UINT virtual_key = 0;
    if (ParseShortcut(text, &modifiers, &virtual_key)) {
      edit_shortcut = FormatShortcut(modifiers, virtual_key);
    } else {
      load_warning = "settings.json has an invalid edit shortcut; using Ctrl+Alt+Shift+W";
      edit_shortcut = "Ctrl+Alt+Shift+W";
    }
  }
  if (ReadString(root, "ui_theme", &text)) {
    if (text == "system" || text == "dark" || text == "light") {
      ui_theme = text;
    } else {
      load_warning = "settings.json has an unknown ui_theme; using system";
      ui_theme = "system";
    }
  }
  if (ReadString(root, "ui_accent", &text)) {
    bool valid = text.empty();
    if (!valid && (text.size() == 7 || text.size() == 9) && text[0] == '#') {
      valid = true;
      for (size_t i = 1; i < text.size(); ++i) {
        if (!std::isxdigit(static_cast<unsigned char>(text[i]))) valid = false;
      }
    }
    if (valid) {
      ui_accent = text;
    } else {
      load_warning = "settings.json has an invalid ui_accent; using theme accent";
      ui_accent.clear();
    }
  }
  widget_scale=1.;
  ReadNumberInRange(root,"widget_scale",.8,1.25,&widget_scale);
  task_style = ReadString(root,"task_style",&text) && text=="activity" ? "activity" : "classic";
  menu_material = "glass";
  if (ReadString(root, "menu_material", &text)) {
    if (text == "glass" || text == "blur" || text == "solid") menu_material = text;
    else load_warning = "settings.json has an unknown menu_material; using glass";
  }
  if (ReadString(root, "ui_material", &text)) {
    if (text == "system" || text == "glass" || text == "blur" || text == "solid") {
      ui_material = text == "solid" ? "solid" : "blur";
    } else {
      load_warning = "settings.json has an unknown ui_material; using blur";
      ui_material = "blur";
    }
  }
  const cJSON* glass_json = Opt(root, "glass");
  if (cJSON_IsObject(glass_json)) {
    if (ReadString(glass_json,"card_style",&text) &&
        (text=="auto" || text=="color" || text=="mono"))
      this->glass.card_style=text;
    if (ReadString(glass_json, "mode", &text)) {
      if (text == "glass" || text == "plain" || text == "auto" || text == "solid") {
        this->glass.mode = text;
      } else {
        load_warning = "settings.json has an unknown glass.mode; using glass";
        this->glass.mode = "glass";
      }
    }
    const auto read_glass = [&](const char* key, double minimum, double maximum,
                                double* target) {
      const cJSON* item = Opt(glass_json, key);
      if (!item) return;
      if (!ReadNumberInRange(glass_json, key, minimum, maximum, target)) {
        load_warning = std::string("settings.json has an invalid glass.") + key;
      }
    };
    read_glass("blur", 0.0, 48.0, &this->glass.blur);
    read_glass("background_opacity", 0.0, 1.0, &this->glass.background_opacity);
    read_glass("tint", 0.0, 0.9, &this->glass.tint);
    read_glass("band_dip", 16.0, 20.0, &this->glass.band_dip);
    read_glass("refraction", 0.0, 48.0, &this->glass.refraction);
    read_glass("ior", 1.0, 2.0, &this->glass.ior);
    read_glass("dispersion", 0.0, 8.0, &this->glass.dispersion);
    read_glass("fresnel", 0.0, 1.0, &this->glass.fresnel);
    read_glass("glare", 0.0, 1.0, &this->glass.glare);
    read_glass("light_angle", 0.0, 360.0, &this->glass.light_angle);
    read_glass("exposure", -1.0, 1.0, &this->glass.exposure);
  }
  return true;
}

bool UserSettings::Save(std::string* error) {
  if (read_only) {
    if (error) *error = i18n::T(i18n::S::kInvalidSettings);
    return false;
  }
  if (path.empty()) {
    if (error) *error = "settings path is not set";
    return false;
  }
  const auto previous_revision = revision;
  ++revision;
  if (revision == 0) revision = 1;
  std::string write_error;
  if (!path::WriteFileAtomic(path, Serialize(*this), &write_error)) {
    revision = previous_revision;
    if (error) *error = write_error;
    return false;
  }
  return true;
}

bool ParseShortcut(const std::string& text, UINT* modifiers, UINT* virtual_key) {
  if (!modifiers || !virtual_key) return false;
  const std::string trimmed = TrimAscii(text);
  if (trimmed.empty() || trimmed.size() > 64) return false;
  const std::vector<std::string> parts = SplitAscii(trimmed, '+');
  if (parts.size() < 2) return false;
  UINT mods = 0;
  bool has_ctrl = false;
  bool has_alt = false;
  bool has_shift = false;
  bool has_win = false;
  for (size_t i = 0; i + 1 < parts.size(); ++i) {
    const std::string part = ToLowerAscii(TrimAscii(parts[i]));
    if (part == "ctrl" || part == "control") {
      if (has_ctrl) return false;
      has_ctrl = true;
      mods |= MOD_CONTROL;
    } else if (part == "alt") {
      if (has_alt) return false;
      has_alt = true;
      mods |= MOD_ALT;
    } else if (part == "shift") {
      if (has_shift) return false;
      has_shift = true;
      mods |= MOD_SHIFT;
    } else if (part == "win" || part == "windows" || part == "super") {
      if (has_win) return false;
      has_win = true;
      mods |= MOD_WIN;
    } else {
      return false;
    }
  }
  if (mods == 0) return false;
  const std::string key = TrimAscii(parts.back());
  const std::string lower = ToLowerAscii(key);
  UINT vk = 0;
  if (key.size() == 1) {
    const char c = static_cast<char>(toupper(static_cast<unsigned char>(key[0])));
    if (c >= 'A' && c <= 'Z') {
      vk = static_cast<UINT>(c);
    } else if (c >= '0' && c <= '9') {
      vk = static_cast<UINT>(c);
    }
  }
  if (vk == 0 && lower.size() >= 2 && lower[0] == 'f') {
    bool digits = true;
    for (size_t i = 1; i < lower.size(); ++i) {
      if (lower[i] < '0' || lower[i] > '9') digits = false;
    }
    if (digits) {
      const int number = std::atoi(lower.c_str() + 1);
      if (number >= 1 && number <= 24) vk = static_cast<UINT>(VK_F1 + number - 1);
    }
  }
  struct Named {
    const char* name;
    UINT vk;
  };
  static const Named kNamed[] = {
      {"space", VK_SPACE},       {"tab", VK_TAB},          {"enter", VK_RETURN},
      {"escape", VK_ESCAPE},     {"esc", VK_ESCAPE},       {"left", VK_LEFT},
      {"right", VK_RIGHT},       {"up", VK_UP},            {"down", VK_DOWN},
      {"home", VK_HOME},         {"end", VK_END},          {"insert", VK_INSERT},
      {"delete", VK_DELETE},     {"pageup", VK_PRIOR},     {"pagedown", VK_NEXT},
      {"minus", VK_OEM_MINUS},   {"equal", VK_OEM_PLUS},   {"comma", VK_OEM_COMMA},
      {"period", VK_OEM_PERIOD}, {"slash", VK_OEM_2},      {"semicolon", VK_OEM_1},
  };
  if (vk == 0) {
    for (const auto& named : kNamed) {
      if (lower == named.name) {
        vk = named.vk;
        break;
      }
    }
  }
  if (vk == 0) return false;
  *modifiers = mods;
  *virtual_key = vk;
  return true;
}

std::string FormatShortcut(UINT modifiers, UINT virtual_key) {
  std::string text;
  if (modifiers & MOD_CONTROL) text += "Ctrl+";
  if (modifiers & MOD_ALT) text += "Alt+";
  if (modifiers & MOD_SHIFT) text += "Shift+";
  if (modifiers & MOD_WIN) text += "Win+";
  if (virtual_key >= 'A' && virtual_key <= 'Z') {
    text.push_back(static_cast<char>(virtual_key));
  } else if (virtual_key >= '0' && virtual_key <= '9') {
    text.push_back(static_cast<char>(virtual_key));
  } else if (virtual_key >= VK_F1 && virtual_key <= VK_F24) {
    text += "F" + std::to_string(virtual_key - VK_F1 + 1);
  } else {
    switch (virtual_key) {
      case VK_SPACE: text += "Space"; break;
      case VK_TAB: text += "Tab"; break;
      case VK_RETURN: text += "Enter"; break;
      case VK_ESCAPE: text += "Escape"; break;
      case VK_LEFT: text += "Left"; break;
      case VK_RIGHT: text += "Right"; break;
      case VK_UP: text += "Up"; break;
      case VK_DOWN: text += "Down"; break;
      case VK_HOME: text += "Home"; break;
      case VK_END: text += "End"; break;
      case VK_INSERT: text += "Insert"; break;
      case VK_DELETE: text += "Delete"; break;
      case VK_PRIOR: text += "PageUp"; break;
      case VK_NEXT: text += "PageDown"; break;
      default: text += "Key" + std::to_string(virtual_key); break;
    }
  }
  return text;
}

}  // namespace dw::config
