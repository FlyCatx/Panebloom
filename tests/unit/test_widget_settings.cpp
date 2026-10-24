#include <string>

#include "config/config.h"
#include "support/test_harness.h"
#include "widget/widget_settings.h"

using namespace dw;
using namespace test;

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
