#pragma once

#include <string>

#include "ui/tokens.h"

namespace dw::ui {

enum class ThemePreference { kSystem, kDark, kLight };

// 功能：保存用户偏好解析后的实际主题。
struct EffectiveTheme {
  ThemePreference preference = ThemePreference::kSystem;
  bool dark = true;
  bool high_contrast = false;
  Palette palette;
  std::string id = "dark";
};

// 功能：读取系统“应用使用深色模式”设置；读取失败时按浅色处理。
bool SystemUsesDarkTheme();

// 功能：读取系统高对比度开关；开启时主题使用系统语义色。
bool SystemHighContrastEnabled();

// 功能：读取系统“透明效果”开关；关闭时不得请求云母/亚克力。
bool SystemTransparencyEnabled();

// 功能：读取系统强调色；失败时返回空字符串。
std::string SystemAccentColor();

// 功能：把用户偏好、系统主题、高对比度和强调色合成为一套调色板。
// 参数：accent_hex 为空时使用 token 的 accent；非法颜色会被忽略。
EffectiveTheme ResolveTheme(const Tokens& tokens, ThemePreference preference,
                            const std::string& accent_hex);

// 功能：解析设置文件中的主题字符串。
bool ParseThemePreference(const std::string& text, ThemePreference* preference);
const char* ThemePreferenceName(ThemePreference preference);

}  // namespace dw::ui
