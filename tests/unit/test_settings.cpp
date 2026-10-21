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
  settings.locale = i18n::Locale::kEnUS;
  settings.week_start = calendar::WeekStart::kSunday;
  settings.open_manager_on_start = true;
  settings.autostart = true;
  settings.edit_shortcut = "Ctrl+Alt+Shift+W";
  settings.welcome_note_created = true;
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
