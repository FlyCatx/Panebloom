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

TEST_CASE(ObsoleteCardStyleFallsBackWithoutChangingGlassControls) {
  auto dir=FreshDir("removed-style");
  std::string error;
  CHECK(path::WriteFileAtomic(dir/"settings.json",
    R"({"glass":{"card_style":"tint","blur":9,"tint":0.26}})",&error));
  config::UserSettings prefs;
  CHECK(prefs.Load(dir,&error));
  CHECK_EQ(prefs.glass.card_style,std::string("auto"));
  CHECK_NEAR(prefs.glass.blur,9,0.001);
  CHECK_NEAR(prefs.glass.band_dip,18.0,0.001);
  CHECK(path::WriteFileAtomic(dir/"settings.json",R"({"glass":{"band_dip":42}})",&error));
  config::UserSettings invalid;
  CHECK(invalid.Load(dir,&error));
  CHECK_NEAR(invalid.glass.band_dip,18.0,0.001);
  CHECK_NEAR(prefs.glass.tint,0.26,0.001);
}

TEST_CASE(Build032MenuPreferences) {
  auto dir=FreshDir("context-material");
  std::string error;
  config::UserSettings prefs;
  CHECK(prefs.Load(dir,&error));
  CHECK_EQ(prefs.menu_material,"glass");
  prefs.ui_material="solid";
  for(auto mode:{"blur","solid","glass"}){
    prefs.menu_material=mode;
    CHECK(prefs.Save(&error));
    config::UserSettings after;
    CHECK(after.Load(dir,&error));
    CHECK_EQ(after.menu_material,mode);
    CHECK_EQ(after.ui_material,"solid");
  }
}

TEST_CASE(TaskStyleDefaultsAndRoundTrip) {
  auto dir=FreshDir("task-style");
  config::UserSettings settings;
  std::string error;
  CHECK(settings.Load(dir,&error));
  CHECK_EQ(settings.task_style,"activity");
  for(auto style:{"classic","activity"}) {
    settings.task_style=style;
    CHECK(settings.Save(&error));
    config::UserSettings loaded;
    CHECK(loaded.Load(dir,&error));
    CHECK_EQ(loaded.task_style,style);
  }
  CHECK(path::WriteFileAtomic(dir/"settings.json","{}",&error));
  config::UserSettings upgraded;
  CHECK(upgraded.Load(dir,&error));
  CHECK_EQ(upgraded.task_style,"classic");
}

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
  CHECK_EQ(settings.ui_material, std::string("blur"));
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
  settings.glass.band_dip = 19.0;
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
  CHECK_NEAR(reloaded.glass.band_dip,19.0,0.001);
  CHECK_NEAR(reloaded.glass.background_opacity, 0.42, 0.001);
  // 弹窗材质与组件材质独立保存。
  CHECK_EQ(reloaded.ui_material, std::string("solid"));
  std::string saved;
  CHECK(path::ReadFileToString(directory / "settings.json", 1024 * 1024, &saved, &error));
  CHECK(saved.find("ui_material") != std::string::npos);
}

TEST_CASE(LegacyPopupMaterialsUseGaussianBlurWithoutChangingWidgets) {
  const auto dir = FreshDir("popup-material");
  for (auto value : {"glass", "system", "blur"}) {
    std::string error;
    CHECK(path::WriteFileAtomic(dir / "settings.json",
          std::string("{\"schema_version\":1,\"ui_material\":\"") + value + "\"}", &error));
    config::UserSettings prefs;
    CHECK(prefs.Load(dir, &error));
    CHECK_EQ(prefs.ui_material, std::string("blur"));
    CHECK_EQ(prefs.glass.mode, config::UserSettings{}.glass.mode);
    CHECK(prefs.load_warning.empty());
  }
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
  CHECK_EQ(settings.ui_material, std::string("blur"));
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

#include "app/profile/autostart.h"

TEST_CASE(StartupLegacyAndRollback) {
  using namespace dw::app::startup;
  const auto dir = FreshDir("run-rollback");
  const auto exe = dir / L"PaneBloom-1.0.0-build010" / L"desktop_widget.exe";
  const auto old = Command(dir / L"DesktopWidget-1.0.0-build009" / L"desktop_widget.exe");
  const auto name = L"Software\\PaneBloom.Test." + std::to_wstring(GetCurrentProcessId());
  HKEY key = nullptr;
  DWORD disposition = 0;
  CHECK(RegCreateKeyExW(HKEY_CURRENT_USER,name.c_str(),0,nullptr,REG_OPTION_VOLATILE,
                        KEY_ALL_ACCESS,nullptr,&key,&disposition) == ERROR_SUCCESS);
  CHECK(disposition == REG_CREATED_NEW_KEY);
  config::UserSettings settings;
  std::wstring observed;
  std::string error;
  CHECK(settings.Load(dir,&error));
  CHECK(Inspect(key,exe,&observed) == Entry::Missing);
  CHECK(Write(key,old) == ERROR_SUCCESS);
  CHECK(Inspect(key,exe,&observed) == Entry::Legacy);
  settings.read_only = true;
  CHECK(!Apply(key,exe,settings,true,&error));
  CHECK(!settings.autostart);
  CHECK(Inspect(key,exe,&observed) == Entry::Legacy && observed == old);
  settings.read_only = false;
  HKEY query = nullptr;
  CHECK(RegOpenKeyExW(HKEY_CURRENT_USER,name.c_str(),0,KEY_QUERY_VALUE,&query) == ERROR_SUCCESS);
  CHECK(!Apply(query,exe,settings,true,&error));
  RegCloseKey(query);
  CHECK(!settings.autostart);
  CHECK(Apply(key,exe,settings,true,&error));
  CHECK(Inspect(key,exe,&observed) == Entry::Current);
  CHECK(Apply(key,exe,settings,false,&error));
  CHECK(Inspect(key,exe,&observed) == Entry::Missing);
  CHECK(Write(key,old+L" --unknown") == ERROR_SUCCESS);
  CHECK(!Apply(key,exe,settings,true,&error));
  CHECK(Inspect(key,exe,&observed) == Entry::Unknown && observed == old+L" --unknown");
  RegCloseKey(key);
  CHECK(RegDeleteKeyW(HKEY_CURRENT_USER,name.c_str()) == ERROR_SUCCESS);
}

TEST_CASE(SettingsCorruptionPreserved) {
  const auto dir = FreshDir("broken-settings");
  const auto file = dir / L"settings.json";
  std::string error, raw;
  CHECK(path::WriteFileAtomic(file,"{",&error));
  config::UserSettings settings;
  settings.Load(dir,&error);
  CHECK(settings.read_only);
  CHECK(!settings.Save(&error));
  CHECK(path::ReadFileToString(file,32,&raw,&error) && raw == "{");
}

TEST_CASE(StartupMethodPersistsWithoutRegistration) {
 const auto dir=FreshDir("startup-mode");
 config::UserSettings settings;std::string err;CHECK(settings.Load(dir,&err));
 for(auto method:{"task","service","registry"}){
   settings.startup_method=method;CHECK(settings.Save(&err));
   config::UserSettings after;CHECK(after.Load(dir,&err));CHECK_EQ(after.startup_method,std::string(method));
 }
}

#include "widget/registry.h"
#include "app/profile/profile_paths.h"

TEST_CASE(IndependentInstallAndPortableProfiles) {
  using namespace dw::app::profile;
  const auto root=FreshDir("profile-024");
  auto a=root/L"中文 A", b=root/L"B", local=root/L"local";
  std::string error;
  for(auto dir:{a,b}){
    std::filesystem::create_directories(dir);
    CHECK(Root(dir,local)==dir/L"data");
    CHECK(path::WriteFileAtomic(dir/L"installed.ini","[Install]\nLanguage=en-US",&error));
  }
  CHECK(Root(a,local)!=Root(b,local));
  CHECK(Root(a,local)==Root(a/L".",local));
  CHECK(Root(a,local).parent_path()==local/L"Instances");
  auto old=root/L"old";
  std::filesystem::create_directories(old/L"content");
  CHECK(path::WriteFileAtomic(old/L"settings.json",R"({"autostart":true,"locale":"en-US"})",&error));
  CHECK(path::WriteFileAtomic(old/L"content/content.json","{}",&error));
  std::filesystem::create_directories(old/L"organizer");
  CHECK(path::WriteFileAtomic(old/L"organizer/items.tsv","box\t123\ttest.txt\n",&error));
  CHECK(Import(old,Root(a,local)));
  CHECK(std::filesystem::exists(Root(a,local)/L"previous-organizer.tsv"));
  CHECK(!std::filesystem::exists(Root(a,local)/L"organizer/items.tsv"));
  CHECK(!Import(old,Root(a,local)));
  config::UserSettings prefs;
  CHECK(prefs.Load(Root(a,local),&error));
  CHECK(!prefs.autostart && prefs.locale==i18n::Locale::kEnUS);
  CHECK(std::filesystem::exists(old/L"content/content.json"));
  CHECK(!std::filesystem::exists(Root(b,local)));
  std::filesystem::create_directories(old/L"organizer/token");
  CHECK(path::WriteFileAtomic(old/L"organizer/token/manual.txt","original",&error));
  CHECK(!Import(old,Root(b,local)));
  CHECK(std::filesystem::exists(old/L"organizer/token/manual.txt"));
  CHECK(!std::filesystem::exists(Root(b,local)));
}
TEST_CASE(OrganizerPresetsDoNotLimitManualResize) {
  const auto type=config::WidgetType::kOrganizer;
  for(int x=1;x<=16;++x)for(int y=1;y<=16;++y){
    const bool preset=(x==2&&y==2)||(x==4&&(y==2||y==4));
    CHECK_EQ(widget::Preset(type,{x,y}),preset);
    CHECK(widget::Supports(type,{x,y}));
  }
  CHECK(!widget::Supports(type,{0,4}));
}
TEST_CASE(StartupEntriesBelongToOneInstallation) {
  using namespace dw::app::startup;
  auto dir=FreshDir("per-install-run");
  auto a=dir/L"A"/L"desktop_widget.exe", b=dir/L"B"/L"desktop_widget.exe";
  HKEY key=nullptr;
  auto test=L"Software\\PaneBloom.Test."+std::to_wstring(GetCurrentProcessId());
  CHECK(RegCreateKeyExW(HKEY_CURRENT_USER,test.c_str(),0,nullptr,REG_OPTION_VOLATILE,
         KEY_ALL_ACCESS,nullptr,&key,nullptr)==ERROR_SUCCESS);
  config::UserSettings settings;
  std::string error;
  std::wstring old;
  CHECK(settings.Load(dir,&error));
  auto first=RunName(key,a),second=RunName(key,b);
  CHECK(first!=second);
  for(int n=0;n<2;++n){
    CHECK(Apply(key,a,settings,true,&error,first.c_str()));
    CHECK(Apply(key,b,settings,true,&error,second.c_str()));
    CHECK(Apply(key,a,settings,false,&error,first.c_str()));
    CHECK(Inspect(key,a,&old,first.c_str())==Entry::Missing);
    CHECK(Inspect(key,b,&old,second.c_str())==Entry::Current);
  }
  RegCloseKey(key);
  CHECK(RegDeleteKeyW(HKEY_CURRENT_USER,test.c_str())==ERROR_SUCCESS);
}
