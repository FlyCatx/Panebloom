#include <string>

#include "config/config.h"
#include "support/test_harness.h"
#include "widget/widget_settings.h"
#include "window/widget_window.h"

using namespace dw;
using namespace test;

TEST_CASE(TranslationEngineRoundTripKeepsInputAndDropsOldResponse) {
  config::Widget card;
  card.type=config::WidgetType::kTranslate;
  card.settings_json=R"({"input":"hello","conversation":"old","output":"stale"})";
  const auto& fields=widget::Fields(card.type);
  CHECK_EQ(widget::FieldValue(card,fields.front()),std::string("offline"));
  for (const std::string engine:{"model","dictionary","offline"}) {
    CHECK(widget::SetFieldValue(&card,fields.front(),engine,nullptr));
    CHECK_EQ(widget::FieldValue(card,fields.front()),engine);
    CHECK_EQ(widget::FieldValue(card,fields[2]),std::string("hello"));
    CHECK(card.settings_json.find("conversation")==std::string::npos);
    CHECK(card.settings_json.find("output")==std::string::npos);
  }
  CHECK(!widget::SetFieldValue(&card,fields.front(),"invalid",nullptr));
  CHECK_EQ(widget::FieldValue(card,fields.front()),std::string("offline"));
}

TEST_CASE(TranslationDirectionSwapsLocalPairAndRejectsUnknownTarget) {
  config::Widget card;
  card.type=config::WidgetType::kTranslate;
  card.settings_json=R"({"input":"apple","output":"old","conversation":"stale"})";
  const auto& fields=widget::Fields(card.type);
  CHECK(widget::SetFieldValue(&card,fields[1],"English",nullptr));
  CHECK_EQ(widget::FieldValue(card,fields[2]),std::string("苹果"));
  CHECK(card.settings_json.find("stale")==std::string::npos);
  CHECK(widget::SetFieldValue(&card,fields[1],"中文",nullptr));
  CHECK_EQ(widget::FieldValue(card,fields[2]),std::string("apple"));
  CHECK(!widget::SetFieldValue(&card,fields[1],"other",nullptr));
}

TEST_CASE(ComponentSettingsValidateBoundsAndRoundTrip) {
  config::Widget widget;
  widget.type = config::WidgetType::kDice;
  widget.type_name = "dice";
  widget.settings_json = "{}";
  const auto& fields = widget::Fields(config::WidgetType::kDice);
  CHECK_EQ(fields.size(), static_cast<size_t>(2));
  if (fields.size() < 2) return;
  const widget::Field& count = fields[0];
  const widget::Field& sides = fields[1];
  std::string error;
  CHECK(widget::SetFieldValue(&widget, count, "3", &error));
  CHECK(widget::SetFieldValue(&widget, sides, "20", &error));
  CHECK_EQ(widget::FieldValue(widget, count), std::string("3"));
  CHECK_EQ(widget::FieldValue(widget, sides), std::string("20"));
  CHECK(!widget::SetFieldValue(&widget, count, "0", &error));
  CHECK(!widget::SetFieldValue(&widget, count, "7", &error));
  CHECK(!widget::SetFieldValue(&widget, sides, "1", &error));
  CHECK(!widget::SetFieldValue(&widget, count, "abc", &error));
  CHECK(!widget::SetFieldValue(&widget, count, "nan", &error));
  CHECK_EQ(widget::FieldValue(widget, count), std::string("3"));

  const auto& glass = widget::Fields(config::WidgetType::kGlass);
  CHECK(!glass.empty());
  widget.type = config::WidgetType::kGlass;
  widget.settings_json = "{}";
  bool saw_mode = false;
  for (const widget::Field& field : glass) {
    if (std::string(field.key) == "mode") {
      saw_mode = true;
      CHECK(widget::SetFieldValue(&widget, field, "plain", &error));
      CHECK_EQ(widget::FieldValue(widget, field), std::string("plain"));
      CHECK(!widget::SetFieldValue(&widget, field, "invalid", &error));
    }
  }
  CHECK(saw_mode);

  CHECK(widget::Fields(config::WidgetType::kText).empty());
}

TEST_CASE(ShowcaseSettingsResetUsesTypeSpecificDefaults) {
  config::Widget clock;
  clock.type = config::WidgetType::kClock;
  clock.clock_face = "analog";
  clock.clock_hide_numbers = true;
  clock.width = 222;
  CHECK(widget::ResetSettings(&clock));
  CHECK_EQ(clock.clock_face, std::string("auto"));
  CHECK(!clock.clock_hide_numbers);
  CHECK_EQ(clock.width, 222.0);

  config::Widget data;
  data.type = config::WidgetType::kData;
  data.data_layout = "detailed";
  data.rows = {"net.rx"};
  CHECK(widget::ResetSettings(&data));
  CHECK_EQ(data.data_layout, std::string("compact"));
  CHECK(data.rows == data.MonitorDefaults());
  if (!data.rows.empty()) CHECK_EQ(data.rows.front(), std::string("cpu.usage"));

  config::Widget glass;
  glass.type = config::WidgetType::kGlass;
  glass.settings_json = "{}";
  const auto& fields = widget::Fields(glass.type);
  CHECK_EQ(widget::FieldValue(glass, fields.front()), std::string("glass"));
  CHECK(widget::SetFieldValue(&glass, fields.front(), "plain", nullptr));
  CHECK(widget::ResetSettings(&glass));
  CHECK_EQ(widget::FieldValue(glass, fields.front()), std::string("glass"));
  CHECK_EQ(widget::FieldValue(glass, fields[1]), std::string("5"));
  const config::GlassPreferences defaults;
  CHECK_EQ(defaults.mode, std::string("glass"));
  CHECK_NEAR(defaults.background_opacity, 1.0, 0.001);
  CHECK_NEAR(defaults.blur, 5.0, 0.001);
  CHECK_NEAR(window::WidgetWindow::GlassSettings(glass, &defaults).blur, 5.0f, 0.001);
}

TEST_CASE(GlobalGlassModeDoesNotOverrideTheGlassPreviewToggle) {
  config::GlassPreferences global;
  global.mode = "plain";
  global.blur = 27.0;
  global.background_opacity = 0.41;
  config::Widget clock;
  clock.type = config::WidgetType::kClock;
  clock.background_opacity = -1;
  const auto clock_params = window::WidgetWindow::GlassSettings(clock, &global);
  CHECK(clock_params.plain);
  CHECK_NEAR(clock_params.blur, 27.0f, 0.001);
  CHECK_NEAR(clock_params.background_opacity, 0.41f, 0.001);
  CHECK_EQ(clock_params.refraction, 0.0f);

  config::Widget glass;
  glass.type = config::WidgetType::kGlass;
  glass.background_opacity = -1;
  glass.settings_json = "{\"mode\":\"glass\"}";
  const auto glass_params = window::WidgetWindow::GlassSettings(glass, &global);
  CHECK(!glass_params.plain);
  CHECK(glass_params.refraction > 0);
}

TEST_CASE(GlassBandInheritsUnlessExplicitlySet) {
  config::GlassPreferences prefs;
  prefs.band_dip=17;
  config::Widget glass;
  glass.type=config::WidgetType::kGlass;
  glass.settings_json=R"({"blur":5})";
  CHECK_NEAR(window::WidgetWindow::GlassSettings(glass,&prefs).band_dip,17,0.001);
  glass.settings_json=R"({"band_dip":20})";
  CHECK_NEAR(window::WidgetWindow::GlassSettings(glass,&prefs).band_dip,20,0.001);
  CHECK(widget::ResetSettings(&glass));
  CHECK_NEAR(window::WidgetWindow::GlassSettings(glass,&prefs).band_dip,18,0.001);
}

TEST_CASE(LiquidAndPlainGlassUseTheConfiguredGaussianRadius) {
  config::Widget glass;
  glass.type = config::WidgetType::kGlass;
  glass.settings_json = "{\"mode\":\"plain\",\"blur\":25,\"tint\":0.4}";
  const auto plain = window::WidgetWindow::GlassSettings(glass);
  glass.settings_json = "{\"mode\":\"glass\",\"blur\":25,\"tint\":0.4}";
  const auto liquid = window::WidgetWindow::GlassSettings(glass);
  CHECK_NEAR(plain.blur, 25.0f, 0.001);
  CHECK_NEAR(liquid.blur, plain.blur, 0.001);
  CHECK(liquid.tint < plain.tint);
  CHECK_EQ(plain.refraction, 0.0f);
  CHECK(liquid.refraction > 0);
  CHECK_NEAR(liquid.ior, 1.7f, 0.001);
  CHECK_NEAR(liquid.fresnel, 0.5f, 0.001);
  CHECK_NEAR(liquid.glare, 0.5f, 0.001);
  CHECK_EQ(plain.fresnel, 0.0f);
  CHECK_EQ(plain.glare, 0.0f);
}

TEST_CASE(ComponentSettingsWriteValidJsonObject) {
  config::Widget widget;
  widget.type = config::WidgetType::kFolder;
  widget.settings_json = "{}";
  const auto& fields = widget::Fields(config::WidgetType::kFolder);
  CHECK_EQ(fields.size(), static_cast<size_t>(1));
  if (fields.empty()) return;
  std::string error;
  CHECK(widget::SetFieldValue(&widget, fields[0], "C:\\Temp", &error));
  CHECK(widget.settings_json.front() == '{');
  CHECK(widget.settings_json.find("\"path\"") != std::string::npos);
  CHECK_EQ(widget::FieldValue(widget, fields[0]), std::string("C:\\Temp"));
}

TEST_CASE(ComponentListSpecsCoverEditableLists) {
  const widget::ListSpec* search = widget::List(config::WidgetType::kSearch);
  CHECK(search != nullptr);
  if (search) {
    CHECK_EQ(std::string(search->array_key), std::string("items"));
    CHECK_EQ(search->fields.size(), static_cast<size_t>(2));
    CHECK_EQ(std::string(search->fields[0].key), std::string("label"));
    CHECK_EQ(std::string(search->fields[1].key), std::string("target"));
  }
  const widget::ListSpec* links = widget::List(config::WidgetType::kLinks);
  CHECK(links != nullptr);
  if (links) {
    CHECK_EQ(std::string(links->array_key), std::string("items"));
    CHECK_EQ(links->fields.size(), static_cast<size_t>(2));
    CHECK_EQ(std::string(links->fields[1].key), std::string("url"));
  }
  const widget::ListSpec* schedule = widget::List(config::WidgetType::kSchedule);
  CHECK(schedule != nullptr);
  if (schedule) {
    CHECK_EQ(std::string(schedule->array_key), std::string("events"));
    CHECK_EQ(schedule->fields.size(), static_cast<size_t>(4));
  }
  const widget::ListSpec* timetable = widget::List(config::WidgetType::kTimetable);
  CHECK(timetable != nullptr);
  if (timetable) {
    CHECK_EQ(std::string(timetable->array_key), std::string("entries"));
    CHECK_EQ(timetable->fields.size(), static_cast<size_t>(5));
    CHECK(timetable->fields[0].numeric);
  }
  const widget::ListSpec* habit = widget::List(config::WidgetType::kHabit);
  CHECK(habit != nullptr);
  if (habit) CHECK_EQ(habit->fields.size(), static_cast<size_t>(1));
  CHECK(widget::List(config::WidgetType::kText) == nullptr);
}
