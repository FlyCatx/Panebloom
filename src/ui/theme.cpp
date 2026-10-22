/*
 * 功能：检测系统主题/高对比度/透明效果并合成实际调色板。
 * 主要函数：ResolveTheme、SystemUsesDarkTheme、SystemHighContrastEnabled。
 * 生命周期：无全局可变状态；注册表读取失败按安全默认值处理。
 */
#include "ui/theme.h"

#include <windows.h>

#include <algorithm>

namespace dw::ui {
namespace {

bool ReadRegistryDword(HKEY root, const wchar_t* subkey, const wchar_t* value, DWORD* data) {
  HKEY key = nullptr;
  if (RegOpenKeyExW(root, subkey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return false;
  DWORD type = 0;
  DWORD size = sizeof(DWORD);
  const LONG status = RegQueryValueExW(key, value, nullptr, &type,
                                       reinterpret_cast<LPBYTE>(data), &size);
  RegCloseKey(key);
  return status == ERROR_SUCCESS && type == REG_DWORD && size == sizeof(DWORD);
}

Color FromRgb(DWORD value, float alpha = 1.0f) {
  return Color{GetRValue(value) / 255.0f, GetGValue(value) / 255.0f,
               GetBValue(value) / 255.0f, alpha};
}

Palette HighContrastPalette() {
  Palette palette;
  palette.window = FromRgb(GetSysColor(COLOR_WINDOW));
  palette.sidebar = FromRgb(GetSysColor(COLOR_BTNFACE));
  palette.card = FromRgb(GetSysColor(COLOR_WINDOW));
  palette.card_hover = FromRgb(GetSysColor(COLOR_BTNFACE));
  palette.control = FromRgb(GetSysColor(COLOR_BTNFACE));
  palette.hover = FromRgb(GetSysColor(COLOR_HIGHLIGHT));
  palette.pressed = FromRgb(GetSysColor(COLOR_HIGHLIGHT));
  palette.text = FromRgb(GetSysColor(COLOR_WINDOWTEXT));
  palette.secondary = FromRgb(GetSysColor(COLOR_WINDOWTEXT));
  palette.disabled = FromRgb(GetSysColor(COLOR_GRAYTEXT));
  palette.border = FromRgb(GetSysColor(COLOR_WINDOWFRAME));
  palette.accent = FromRgb(GetSysColor(COLOR_HIGHLIGHT));
  palette.focus = FromRgb(GetSysColor(COLOR_HIGHLIGHT));
  palette.error = FromRgb(GetSysColor(COLOR_HIGHLIGHT));
  palette.success = FromRgb(GetSysColor(COLOR_WINDOWTEXT));
  palette.warning = FromRgb(GetSysColor(COLOR_WINDOWTEXT));
  palette.selected = FromRgb(GetSysColor(COLOR_HIGHLIGHT));
  palette.divider = FromRgb(GetSysColor(COLOR_WINDOWFRAME));
  palette.shadow = Color{0.0f, 0.0f, 0.0f, 0.0f};
  palette.white = Color{1.0f, 1.0f, 1.0f, 1.0f};
  return palette;
}

Color ReadableAccent(const Color& accent, const Color& background, bool dark) {
  Color adjusted = accent;
  // 强调色既要保持品牌识别，也要保证小字号达到 4.5:1。
  for (int i = 0; i < 8 && ContrastRatio(adjusted, background) < 4.5f; ++i) {
    adjusted = dark ? Mix(adjusted, Color{1.0f, 1.0f, 1.0f, 1.0f}, 0.12f)
                    : Mix(adjusted, Color{0.0f, 0.0f, 0.0f, 1.0f}, 0.12f);
  }
  adjusted.a = 1.0f;
  return adjusted;
}

}  // namespace

bool SystemUsesDarkTheme() {
  DWORD value = 1;
  if (ReadRegistryDword(HKEY_CURRENT_USER,
                        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                        L"AppsUseLightTheme", &value)) {
    return value == 0;
  }
  return false;
}

bool SystemHighContrastEnabled() {
  HIGHCONTRASTW contrast{};
  contrast.cbSize = sizeof(contrast);
  if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0)) {
    return (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
  }
  return false;
}

bool SystemTransparencyEnabled() {
  DWORD value = 1;
  if (ReadRegistryDword(HKEY_CURRENT_USER,
                        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                        L"EnableTransparency", &value)) {
    return value != 0;
  }
  return true;
}

std::string SystemAccentColor() {
  DWORD value = 0;
  if (!ReadRegistryDword(HKEY_CURRENT_USER,
                         L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent",
                         L"AccentColorMenu", &value)) {
    return {};
  }
  // AccentColorMenu 的字节顺序为 ABGR。
  Color color{GetRValue(static_cast<DWORD>(value)) / 255.0f,
              GetGValue(static_cast<DWORD>(value)) / 255.0f,
              GetBValue(static_cast<DWORD>(value)) / 255.0f, 1.0f};
  return FormatColor(color);
}

EffectiveTheme ResolveTheme(const Tokens& tokens, ThemePreference preference,
                            const std::string& accent_hex) {
  EffectiveTheme theme;
  theme.preference = preference;
  theme.high_contrast = SystemHighContrastEnabled();
  const bool system_dark = SystemUsesDarkTheme();
  if (preference == ThemePreference::kDark) {
    theme.dark = true;
  } else if (preference == ThemePreference::kLight) {
    theme.dark = false;
  } else {
    theme.dark = system_dark;
  }
  if (theme.high_contrast) {
    theme.palette = HighContrastPalette();
    theme.dark = RelativeLuminance(theme.palette.window) < 0.35f;
    theme.id = "high-contrast";
    return theme;
  }
  theme.palette = theme.dark ? tokens.dark : tokens.light;
  theme.id = theme.dark ? "dark" : "light";
  Color accent;
  if (!accent_hex.empty() && ParseColor(accent_hex, &accent)) {
    theme.palette.accent = ReadableAccent(accent, theme.palette.window, theme.dark);
    theme.palette.focus = theme.palette.accent;
    theme.palette.selected = WithAlpha(theme.palette.accent, theme.dark ? 0.20f : 0.13f);
  }
  return theme;
}

bool ParseThemePreference(const std::string& text, ThemePreference* preference) {
  if (!preference) return false;
  if (text == "system") {
    *preference = ThemePreference::kSystem;
  } else if (text == "dark") {
    *preference = ThemePreference::kDark;
  } else if (text == "light") {
    *preference = ThemePreference::kLight;
  } else {
    return false;
  }
  return true;
}

const char* ThemePreferenceName(ThemePreference preference) {
  switch (preference) {
    case ThemePreference::kSystem: return "system";
    case ThemePreference::kDark: return "dark";
    case ThemePreference::kLight: return "light";
  }
  return "system";
}

}  // namespace dw::ui
