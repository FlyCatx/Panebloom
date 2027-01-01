#include "support/test_harness.h"

#include <filesystem>

#include "common/path.h"
#include "common/strings.h"
#include "config/config.h"
using namespace dw;
using namespace test;



TEST_CASE(ConfigLoadsRepositoryExample) {
  config::AppConfig config;
  const config::LoadResult result =
      config::Load(SourceDir() / "config", SourceDir() / "schemas", &config);
  CHECK(result.ok);
  CHECK_EQ(config.widgets.size(), static_cast<size_t>(7));
  CHECK_EQ(config.theme.id, std::string("dark"));
  CHECK_EQ(config.FindWidget("clock") != nullptr, true);
  CHECK(config.FindWidget("clock")->type == config::WidgetType::kClock);
  CHECK(config.FindWidget("clock")->clock_show_date);
  CHECK_EQ(config.FindWidget("clock")->clock_face, std::string("ticks"));
  CHECK(config.FindWidget("liquid-glass") != nullptr);
  CHECK(config.FindWidget("control-center") != nullptr);
  CHECK(config.FindWidget("note-welcome")->type == config::WidgetType::kNote);
  CHECK(config.FindWidget("todo-main")->type == config::WidgetType::kTodo);
  CHECK(config.FindWidget("calendar-main")->type == config::WidgetType::kCalendar);
  CHECK(config.FindWidget("sysmon")->type == config::WidgetType::kData);
  CHECK_EQ(config.FindWidget("sysmon")->data_layout, std::string("detailed"));
  CHECK(config.FindWidget("note-welcome")->enabled);
  // 发行模板不能携带开发机的便签/清单 ID，否则新数据目录会显示内容缺失。
  CHECK(config.FindWidget("note-welcome")->note_id.empty());
  CHECK(config.FindWidget("todo-main")->list_id.empty());
  CHECK_NEAR(config.theme.surface.a, 1.0, 0.0001);
}

TEST_CASE(ConfigRejectsDuplicateAndUnknownFields) {
  const std::filesystem::path directory = WorkDir() / "config-invalid";
  path::EnsureDirectory(directory, nullptr);
  CHECK(path::WriteFileAtomic(directory / "theme.json",
                              "{\"schema_version\":1,\"id\":\"x\"}", nullptr));
  CHECK(path::WriteFileAtomic(
      directory / "widget.json",
      "{\"schema_version\":1,\"theme\":\"theme.json\",\"widgets\":[],"
      "\"widgets\":[]}",
      nullptr));
  config::AppConfig config;
  config::LoadResult result = config::Load(directory, SourceDir() / "schemas", &config);
  CHECK(!result.ok);
  CHECK(path::WriteFileAtomic(
      directory / "widget.json",
      "{\"schema_version\":1,\"theme\":\"theme.json\",\"widgets\":[],\"extra\":1}", nullptr));
  result = config::Load(directory, SourceDir() / "schemas", &config);
  CHECK(!result.ok);
}

TEST_CASE(ConfigRejectsUnsafeThemeAndWidgetValues) {
  const std::filesystem::path directory = WorkDir() / "config-unsafe";
  path::EnsureDirectory(directory, nullptr);
  CHECK(path::WriteFileAtomic(directory / "theme.json",
                              "{\"schema_version\":1,\"id\":\"x\"}", nullptr));
  CHECK(path::WriteFileAtomic(
      directory / "widget.json",
      "{\"schema_version\":1,\"theme\":\"../theme.json\",\"widgets\":[]}", nullptr));
  config::AppConfig config;
  config::LoadResult result = config::Load(directory, SourceDir() / "schemas", &config);
  CHECK(!result.ok);
  CHECK(path::WriteFileAtomic(
      directory / "widget.json",
      "{\"schema_version\":1,\"theme\":\"theme.json\",\"widgets\":["
      "{\"id\":\"a\",\"type\":\"plugin\",\"size\":{\"width\":100,\"height\":100},"
      "\"settings\":{\"plugin_id\":\"org.example.rect\",\"settings\":{}}}]}",
      nullptr));
  result = config::Load(directory, SourceDir() / "schemas", &config);
  CHECK(result.ok);
}

TEST_CASE(ConfigSerializesNewWidgetTypesAndRoundTrips) {
  const std::filesystem::path directory = WorkDir() / "config-roundtrip";
  std::error_code ec;
  std::filesystem::remove_all(directory, ec);
  path::EnsureDirectory(directory, nullptr);
  std::filesystem::copy_file(SourceDir() / "config" / "theme.json",
                             directory / "theme.json",
                             std::filesystem::copy_options::overwrite_existing, ec);
  CHECK(!ec);
  config::AppConfig source;
  const config::LoadResult loaded =
      config::Load(SourceDir() / "config", SourceDir() / "schemas", &source);
  CHECK(loaded.ok);
  source.config_dir = directory;
  source.schema_dir = SourceDir() / "schemas";
  source.widgets[0].display_name = "工作便签";
  source.widgets[0].note_id = "note-1";
  source.widgets[1].list_id = "list-1";
  source.widgets[1].hide_done = true;
  source.widgets[3].clock_show_weekday = false;
  source.widgets[3].clock_24h = false;
  source.widgets[4].background_color = "#11223344";
  source.widgets[4].background_opacity = 0.5;
  source.widgets[4].text_color = "#F0F0F0FF";
  config::Widget weather;
  weather.card_style = "mono";
  weather.id = "weather-home";
  weather.type = config::WidgetType::kWeather;
  weather.type_name = "weather";
  weather.width = 320;
  weather.height = 210;
  weather.weather_location = "上海";
  weather.weather_latitude = 31.2304;
  weather.weather_longitude = 121.4737;
  weather.weather_unit = "celsius";
  weather.weather_refresh_minutes = 10;
  source.widgets.push_back(weather);
  std::string error;
  CHECK(config::Save(source, &error));
  config::AppConfig roundtrip;
  const config::LoadResult reloaded =
      config::Load(directory, SourceDir() / "schemas", &roundtrip);
  CHECK(reloaded.ok);
  CHECK_EQ(roundtrip.FindWidget("weather-home")->card_style,std::string("mono"));
  CHECK_EQ(roundtrip.widgets.size(), source.widgets.size());
  CHECK_EQ(roundtrip.FindWidget("note-welcome")->display_name, std::string("工作便签"));
  CHECK_EQ(roundtrip.FindWidget("note-welcome")->note_id, std::string("note-1"));
  CHECK_EQ(roundtrip.FindWidget("todo-main")->list_id, std::string("list-1"));
  CHECK(roundtrip.FindWidget("todo-main")->hide_done);
  CHECK(!roundtrip.FindWidget("clock")->clock_show_weekday);
  CHECK(!roundtrip.FindWidget("clock")->clock_24h);
  CHECK_EQ(roundtrip.FindWidget("sysmon")->background_color, std::string("#11223344"));
  CHECK_NEAR(roundtrip.FindWidget("sysmon")->background_opacity, 0.5, 0.0001);
  const config::Widget* weather_roundtrip = roundtrip.FindWidget("weather-home");
  CHECK(weather_roundtrip != nullptr);
  CHECK_EQ(weather_roundtrip->weather_location, std::string("上海"));
  CHECK_NEAR(weather_roundtrip->weather_latitude, 31.2304, 0.0001);
  CHECK_NEAR(weather_roundtrip->weather_longitude, 121.4737, 0.0001);
  CHECK_EQ(weather_roundtrip->weather_unit, std::string("celsius"));
  CHECK_EQ(weather_roundtrip->weather_refresh_minutes, 10);
}

TEST_CASE(ConfigRejectsNewTypeSpecificMistakes) {
  const std::filesystem::path directory = WorkDir() / "config-new-types";
  path::EnsureDirectory(directory, nullptr);
  CHECK(path::WriteFileAtomic(directory / "theme.json",
                              "{\"schema_version\":1,\"id\":\"x\"}", nullptr));
  auto load_widget = [&](const std::string& body) {
    CHECK(path::WriteFileAtomic(
        directory / "widget.json",
        "{\"schema_version\":1,\"theme\":\"theme.json\",\"widgets\":[" + body + "]}",
        nullptr));
    config::AppConfig config;
    return config::Load(directory, SourceDir() / "schemas", &config);
  };
  CHECK(load_widget(
            "{\"id\":\"n\",\"type\":\"note\",\"size\":{\"width\":200,\"height\":200},"
            "\"settings\":{\"note_id\":\"bad id!\"}}")
            .ok == false);
  CHECK(load_widget(
            "{\"id\":\"n\",\"type\":\"note\",\"size\":{\"width\":200,\"height\":200},"
            "\"settings\":{\"note_id\":\"note-1\",\"plugin_id\":\"x\"}}")
            .ok == false);
  CHECK(load_widget(
            "{\"id\":\"t\",\"type\":\"todo\",\"size\":{\"width\":200,\"height\":200},"
            "\"settings\":{\"list_id\":\"list-1\",\"hide_done\":true}}")
            .ok);
  CHECK(load_widget(
            "{\"id\":\"c\",\"type\":\"calendar\",\"size\":{\"width\":200,\"height\":200},"
            "\"settings\":{\"plugin_id\":\"x\"}}")
            .ok == false);
  CHECK(load_widget(
            "{\"id\":\"w\",\"type\":\"weather\",\"size\":{\"width\":320,\"height\":210},"
            "\"settings\":{\"location\":\"上海\",\"latitude\":31.2,\"longitude\":121.5,"
            "\"unit\":\"celsius\",\"refresh_minutes\":10}}")
            .ok);
  CHECK(load_widget(
            "{\"id\":\"w\",\"type\":\"weather\",\"size\":{\"width\":320,\"height\":210},"
            "\"settings\":{\"latitude\":95}}")
            .ok == false);
  CHECK(load_widget(
            "{\"id\":\"w\",\"type\":\"weather\",\"size\":{\"width\":320,\"height\":210},"
            "\"settings\":{\"unit\":\"kelvin\"}}")
            .ok == false);
  CHECK(load_widget(
            "{\"id\":\"w\",\"type\":\"weather\",\"size\":{\"width\":320,\"height\":210},"
            "\"settings\":{\"location\":\"上海\",\"unknown\":1}}")
            .ok == false);
}

TEST_CASE(ConfigParsesColorsAnchorsAndInputModes) {
  config::Color color;
  CHECK(config::ParseColorHex("#11223344", &color));
  CHECK_NEAR(color.r, 0x11 / 255.0, 0.0001);
  CHECK_NEAR(color.a, 0x44 / 255.0, 0.0001);
  CHECK(!config::ParseColorHex("#112233", &color));
  CHECK(!config::ParseColorHex("#GGGGGGGG", &color));
  config::Anchor anchor = config::Anchor::kCenter;
  CHECK(config::ParseAnchor("bottom-right", &anchor));
  CHECK(anchor == config::Anchor::kBottomRight);
  CHECK(!config::ParseAnchor("diagonal", &anchor));
  config::InputMode input = config::InputMode::kNone;
  CHECK(config::ParseInputMode("local", &input));
  CHECK(input == config::InputMode::kLocal);
  CHECK(!config::ParseInputMode("clicky", &input));
}
