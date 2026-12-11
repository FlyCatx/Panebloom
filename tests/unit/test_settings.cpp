#include "support/test_harness.h"

#include <filesystem>
#include <string>

#include "common/path.h"
#include "config/settings.h"

using namespace dw;
using namespace test;

namespace {

std::filesystem::path FreshDir(const char* name) {
  const std::filesystem::path directory = WorkDir() / name;
  std::error_code ec;
  std::filesystem::remove_all(directory, ec);
  path::EnsureDirectory(directory, nullptr);
  return directory;
}

}  // namespace

TEST_CASE(SettingsShortcutParsing) {
  UINT modifiers = 0;
  UINT key = 0;
  CHECK(config::ParseShortcut("Ctrl+Alt+E", &modifiers, &key));
  CHECK_EQ(modifiers, static_cast<UINT>(MOD_CONTROL | MOD_ALT));
  CHECK_EQ(key, static_cast<UINT>('E'));
  CHECK_EQ(config::FormatShortcut(modifiers, key), std::string("Ctrl+Alt+E"));
  CHECK(config::ParseShortcut("ctrl+shift+f12", &modifiers, &key));
  CHECK_EQ(key, static_cast<UINT>(VK_F12));
  CHECK(config::ParseShortcut("Win+Space", &modifiers, &key));
  CHECK_EQ(key, static_cast<UINT>(VK_SPACE));
  CHECK(!config::ParseShortcut("E", &modifiers, &key));
  CHECK(!config::ParseShortcut("Ctrl+Ctrl+E", &modifiers, &key));
  CHECK(!config::ParseShortcut("Ctrl+", &modifiers, &key));
  CHECK(!config::ParseShortcut("Ctrl+NotAKey", &modifiers, &key));
}

TEST_CASE(SettingsPersistLocaleWeekStartAndFlags) {
  const std::filesystem::path directory = FreshDir("settings-persist");
  config::UserSettings settings;
  std::string error;
  CHECK(settings.Load(directory, &error));
  CHECK(settings.locale == i18n::Locale::kZhCN);
  CHECK(settings.week_start == calendar::WeekStart::kMonday);
  CHECK(!settings.autostart);
  CHECK(!settings.open_manager_on_start);
  CHECK_EQ(settings.ui_theme, std::string("system"));
  CHECK_EQ(settings.ui_material, std::string("system"));
  CHECK(settings.ui_accent.empty());
  settings.locale = i18n::Locale::kEnUS;
  settings.week_start = calendar::WeekStart::kSunday;
  settings.open_manager_on_start = true;
  settings.autostart = true;
  settings.edit_shortcut = "Ctrl+Alt+Shift+W";
  settings.welcome_note_created = true;
  settings.ui_theme = "dark";
  settings.ui_accent = "#8E5CFF";
  settings.ui_material = "solid";
  settings.glass.mode = "plain";
  settings.glass.blur = 31.0;
  settings.glass.background_opacity = 0.42;
  CHECK(settings.Save(&error));
  CHECK(settings.revision > 0);
  config::UserSettings reloaded;
  CHECK(reloaded.Load(directory, &error));
  CHECK(reloaded.locale == i18n::Locale::kEnUS);
  CHECK(reloaded.week_start == calendar::WeekStart::kSunday);
  CHECK(reloaded.open_manager_on_start);
  CHECK(reloaded.autostart);
  CHECK_EQ(reloaded.edit_shortcut, std::string("Ctrl+Alt+Shift+W"));
  CHECK(reloaded.welcome_note_created);
  CHECK_EQ(reloaded.ui_theme, std::string("dark"));
  CHECK_EQ(reloaded.ui_accent, std::string("#8E5CFF"));
  CHECK_EQ(reloaded.glass.mode, std::string("plain"));
  CHECK_NEAR(reloaded.glass.blur, 31.0, 0.001);
  CHECK_NEAR(reloaded.glass.background_opacity, 0.42, 0.001);
  // 旧材质字段只兼容读取；保存时丢弃，不再影响渲染。
  CHECK_EQ(reloaded.ui_material, std::string("system"));
  std::string saved;
  CHECK(path::ReadFileToString(directory / "settings.json", 1024 * 1024, &saved, &error));
  CHECK(saved.find("ui_material") == std::string::npos);
}

TEST_CASE(SettingsRejectsInvalidUiAppearanceWithoutLosingOtherFields) {
  const std::filesystem::path directory = FreshDir("settings-ui-invalid");
  CHECK(path::WriteFileAtomic(
      directory / "settings.json",
      "{\"schema_version\":1,\"revision\":3,\"locale\":\"en-US\","
      "\"ui_theme\":\"neon\",\"ui_accent\":\"not-a-color\",\"ui_material\":\"liquid\"}",
      nullptr));
  config::UserSettings settings;
  std::string error;
  CHECK(settings.Load(directory, &error));
  CHECK_EQ(settings.ui_theme, std::string("system"));
  CHECK(settings.ui_accent.empty());
  CHECK_EQ(settings.ui_material, std::string("system"));
  CHECK(settings.locale == i18n::Locale::kEnUS);
  CHECK(!settings.load_warning.empty());
}

TEST_CASE(SettingsFutureVersionIsReadOnly) {
  const std::filesystem::path directory = FreshDir("settings-future");
  CHECK(path::WriteFileAtomic(
      directory / "settings.json",
      "{\"schema_version\":2,\"revision\":9,\"locale\":\"en-US\"}", nullptr));
  config::UserSettings settings;
  std::string error;
  CHECK(settings.Load(directory, &error));
  CHECK(settings.read_only);
  CHECK(!settings.Save(&error));
  CHECK(!error.empty());
}
