#include <filesystem>
#include <string>

#include "common/path.h"
#include "common/time_util.h"
#include "config/config.h"
#include "support/test_harness.h"

using namespace dw;
using namespace test;

namespace {

std::filesystem::path MakeConfigDir(const char* name) {
  const std::filesystem::path directory = test::WorkDir() / name;
  std::error_code ec;
  std::filesystem::remove_all(directory, ec);
  test::Check(path::EnsureDirectory(directory, nullptr), "create config dir", __FILE__, __LINE__);
  std::filesystem::copy_file(test::SourceDir() / "config" / "theme.json",
                             directory / "theme.json",
                             std::filesystem::copy_options::overwrite_existing, ec);
  test::Check(!ec, "copy theme", __FILE__, __LINE__);
  return directory;
}

bool LoadBody(const std::filesystem::path& directory, const std::string& body,
              config::AppConfig* config) {
  if (!path::WriteFileAtomic(
          directory / "widget.json",
          "{\"schema_version\":1,\"theme\":\"theme.json\",\"widgets\":[" + body + "]}",
          nullptr)) {
    return false;
  }
  return config::Load(directory, test::SourceDir() / "schemas", config).ok;
}

}  // namespace

TEST_CASE(TimeUtilParsesLocalDateTimeAndDuration) {
  int64_t value = 0;
  CHECK(dw::ParseLocalDateTimeMs("2026-10-22 12:34", &value));
  CHECK(value > 0);
  CHECK_EQ(dw::FormatLocalDateTimeMs(value, false), std::string("2026-10-22 12:34"));
  CHECK(dw::ParseLocalDateTimeMs("2026-10-22T12:34:56", &value));
  CHECK_EQ(dw::FormatLocalDateTimeMs(value, true), std::string("2026-10-22 12:34:56"));
  CHECK(!dw::ParseLocalDateTimeMs("2026-13-01 00:00", &value));
  CHECK(!dw::ParseLocalDateTimeMs("2026-02-30 00:00", &value));
  CHECK(!dw::ParseLocalDateTimeMs("not a date", &value));
  CHECK_EQ(dw::FormatDurationHms(0), std::string("00:00:00"));
  CHECK_EQ(dw::FormatDurationHms(90061000), std::string("1d 01:01:01"));
  CHECK_EQ(dw::FormatDurationHms(-500), std::string("00:00:00"));
}

TEST_CASE(ConfigRoundTripsCountdownPomodoroAndLauncher) {
  const std::filesystem::path directory = MakeConfigDir("widget-models");
  config::AppConfig config;
  CHECK(LoadBody(
      directory,
      "{\"id\":\"countdown-1\",\"type\":\"countdown\",\"size\":{\"width\":320,\"height\":160},"
      "\"settings\":{\"title\":\"发布\",\"target\":1893456000000,\"duration_ms\":60000,"
      "\"remind\":true,\"reminded_target\":0}},"
      "{\"id\":\"pomodoro-1\",\"type\":\"pomodoro\",\"size\":{\"width\":300,\"height\":190},"
      "\"settings\":{\"focus_minutes\":25,\"short_minutes\":5,\"long_minutes\":15,"
      "\"rounds_before_long\":4,\"auto_start\":false,\"phase\":\"focus\","
      "\"completed_rounds\":2,\"running\":true,\"deadline\":1893456000000,"
      "\"remaining_ms\":1500000,\"notified_phase\":\"focus:2\"}},"
      "{\"id\":\"launch-1\",\"type\":\"quick-launch\",\"size\":{\"width\":330,\"height\":220},"
      "\"settings\":{\"items\":[{\"id\":\"launch-a\",\"name\":\"记事本\","
      "\"target\":\"C:\\\\Windows\\\\System32\\\\notepad.exe\",\"args\":\"\","
      "\"kind\":\"app\",\"icon\":\"app\"},{\"id\":\"launch-b\",\"name\":\"网页\","
      "\"target\":\"https://example.com\",\"args\":\"--new-window\","
      "\"kind\":\"url\",\"icon\":\"web\"}]}}",
      &config));
  CHECK_EQ(config.widgets.size(), static_cast<size_t>(3));
  CHECK_EQ(config.widgets[0].countdown_target_unix_ms, static_cast<int64_t>(1893456000000LL));
  CHECK_EQ(config.widgets[0].text, std::string("发布"));
  CHECK_EQ(config.widgets[1].pomodoro_completed_rounds, 2);
  CHECK_EQ(config.widgets[1].pomodoro_notified_phase, std::string("focus:2"));
  CHECK_EQ(config.widgets[2].launches.size(), static_cast<size_t>(2));
  CHECK_EQ(config.widgets[2].launches[1].kind, std::string("url"));
  // Save and reload to verify the new settings are serialized, not only parsed.
  config.config_dir = directory;
  config.schema_dir = test::SourceDir() / "schemas";
  std::string error;
  CHECK(config::Save(config, &error));
  config::AppConfig reloaded;
  CHECK(config::Load(directory, test::SourceDir() / "schemas", &reloaded).ok);
  CHECK_EQ(reloaded.widgets.size(), static_cast<size_t>(3));
  CHECK_EQ(reloaded.widgets[0].countdown_target_unix_ms,
           static_cast<int64_t>(1893456000000LL));
  CHECK_EQ(reloaded.widgets[1].pomodoro_phase, std::string("focus"));
  CHECK_EQ(reloaded.widgets[2].launches[0].name, std::string("记事本"));
  CHECK_EQ(reloaded.widgets[2].launches[1].arguments, std::string("--new-window"));
}

TEST_CASE(ConfigRejectsUnsafeLauncherTargets) {
  const std::filesystem::path directory = MakeConfigDir("launcher-invalid");
  config::AppConfig config;
  CHECK(!LoadBody(
      directory,
      "{\"id\":\"launch-1\",\"type\":\"quick-launch\",\"size\":{\"width\":200,\"height\":200},"
      "\"settings\":{\"items\":[{\"id\":\"bad\",\"name\":\"危险\","
      "\"target\":\"file:///C:/Windows/System32/cmd.exe\",\"args\":\"/c calc\","
      "\"kind\":\"url\",\"icon\":\"web\"}]}}",
      &config));
  CHECK(!LoadBody(
      directory,
      "{\"id\":\"launch-1\",\"type\":\"quick-launch\",\"size\":{\"width\":200,\"height\":200},"
      "\"settings\":{\"items\":[{\"id\":\"same\",\"name\":\"A\",\"target\":\"a.exe\","
      "\"args\":\"\",\"kind\":\"app\",\"icon\":\"app\"},"
      "{\"id\":\"same\",\"name\":\"B\",\"target\":\"b.exe\",\"args\":\"\","
      "\"kind\":\"app\",\"icon\":\"app\"}]}}",
      &config));
}
