#include "widget/widget_settings.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

#include "common/json.h"
#include "common/strings.h"
#include "cJSON.h"

namespace dw::widget {
namespace {

const char* const kGlassModes[] = {"glass", "plain"};
const char* const kFitModes[] = {"cover", "contain", "stretch"};
const char* const kToggleKinds[] = {"mute", "volume", "wifi", "bluetooth", "brightness"};
const char* const kAiClicks[] = {"window", "expand"};
const char* const kConverterCategories[] = {"length", "weight", "temperature", "volume"};

std::vector<Field> Build(config::WidgetType type) {
  switch (type) {
    case config::WidgetType::kDice:
      return {{"count", i18n::S::kFieldCount, FieldType::kNumber, 1, 6, 8, nullptr, 0},
              {"sides", i18n::S::kFieldSides, FieldType::kNumber, 2, 100, 8, nullptr, 0}};
    case config::WidgetType::kGoal:
      return {{"title", i18n::S::kNoteTitleLabel, FieldType::kText, 0, 0, 64, nullptr, 0},
              {"target", i18n::S::kFieldTarget, FieldType::kNumber, 1, 1000000, 16, nullptr, 0},
              {"current", i18n::S::kFieldCurrent, FieldType::kNumber, 0, 1000000, 16, nullptr,
               0},
              {"unit", i18n::S::kFieldUnit, FieldType::kText, 0, 0, 16, nullptr, 0}};
    case config::WidgetType::kAnalogClock:
      return {{"hide_numbers", i18n::S::kClockHideNumbers, FieldType::kBool, 0, 0, 8, nullptr, 0, "0"},
              {"hide_second_hand", i18n::S::kClockHideSecondHand,
               FieldType::kBool, 0, 0, 8, nullptr, 0, "0"}};
    case config::WidgetType::kControlCenter:
      return {{"hide_network", i18n::S::kControlHideNetwork, FieldType::kBool, 0, 0, 8, nullptr, 0},
              {"hide_brightness", i18n::S::kControlHideBrightness,
               FieldType::kBool, 0, 0, 8, nullptr, 0},
              {"hide_media", i18n::S::kControlHideMedia, FieldType::kBool, 0, 0, 8, nullptr, 0},
              {"hide_desktop_icons", i18n::S::kControlHideDesktopIcons,
               FieldType::kBool, 0, 0, 8, nullptr, 0}};
    case config::WidgetType::kGlass:
      return {{"mode", i18n::S::kGlassMode, FieldType::kChoice, 0, 0, 16, kGlassModes, 2, "glass"},
              {"blur", i18n::S::kGlassBlur, FieldType::kNumber, 0, 48, 8, nullptr, 0, "18"},
              {"tint", i18n::S::kGlassTint, FieldType::kNumber, 0, 0.9, 8, nullptr, 0, "0.18"},
              {"refraction", i18n::S::kGlassRefraction, FieldType::kNumber, 0, 48, 8, nullptr, 0, "20"},
              {"ior", i18n::S::kGlassIor, FieldType::kNumber, 1.0, 2.0, 8, nullptr, 0, "1.7"},
              {"dispersion", i18n::S::kGlassDispersion, FieldType::kNumber, 0, 8, 8, nullptr, 0, "1.0"},
              {"fresnel", i18n::S::kGlassFresnel, FieldType::kNumber, 0, 1, 8, nullptr, 0, "0.5"},
              {"highlight", i18n::S::kGlassHighlight, FieldType::kNumber, 0, 1, 8, nullptr, 0, "0.5"},
              {"exposure", i18n::S::kGlassExposure, FieldType::kNumber, -1, 1, 8, nullptr, 0, "0"},
              {"light_angle", i18n::S::kGlassDirection, FieldType::kNumber, 0, 360, 8, nullptr, 0, "30"}};
    case config::WidgetType::kFolder:
      return {{"path", i18n::S::kFieldPath, FieldType::kText, 0, 0, 1024, nullptr, 0}};
    case config::WidgetType::kSlideshow:
      return {
          {"directory", i18n::S::kFieldDirectory, FieldType::kText, 0, 0, 1024, nullptr, 0},
          {"interval_seconds", i18n::S::kFieldInterval, FieldType::kNumber, 5, 600, 8, nullptr, 0},
          {"fit", i18n::S::kFieldFit, FieldType::kChoice, 0, 0, 16, kFitModes, 3, "cover"}};
    case config::WidgetType::kToggle:
      return {{"kind", i18n::S::kFieldKind, FieldType::kChoice, 0, 0, 16, kToggleKinds, 5},
              {"label", i18n::S::kFieldLabel, FieldType::kText, 0, 0, 32, nullptr, 0},
              {"state", i18n::S::kFieldValue, FieldType::kBool, 0, 0, 8, nullptr, 0}};
    case config::WidgetType::kSearch:
      return {{"query", i18n::S::kFieldQuery, FieldType::kText, 0, 0, 64, nullptr, 0}};
    case config::WidgetType::kTranslate:
      return {{"target", i18n::S::kFieldLanguage, FieldType::kText, 0, 0, 24, nullptr, 0},
              {"input", i18n::S::kFieldInput, FieldType::kText, 0, 0, 2048, nullptr, 0},
              {"connection", i18n::S::kFieldConnection, FieldType::kText, 0, 0, 64, nullptr,
               0}};
    case config::WidgetType::kAiChat:
      return {{"connection", i18n::S::kFieldConnection, FieldType::kText, 0, 0, 64, nullptr, 0},
              {"click", i18n::S::kFieldClick, FieldType::kChoice, 0, 0, 16, kAiClicks, 2}};
    case config::WidgetType::kQuote:
      return {{"offset", i18n::S::kFieldOffset, FieldType::kNumber, -1000, 1000, 8, nullptr, 0}};
    case config::WidgetType::kClipboard:
      return {{"enabled", i18n::S::kClipboardEnable, FieldType::kBool, 0, 0, 8, nullptr, 0}};
    case config::WidgetType::kColorPicker:
      return {{"last_hex", i18n::S::kFieldValue, FieldType::kText, 0, 0, 16, nullptr, 0}};
    case config::WidgetType::kConverter:
      return {{"category", i18n::S::kFieldKind, FieldType::kChoice, 0, 0, 16,
               kConverterCategories, 4},
              {"from", i18n::S::kFieldUnit, FieldType::kText, 0, 0, 8, nullptr, 0},
              {"to", i18n::S::kFieldUnit, FieldType::kText, 0, 0, 8, nullptr, 0},
              {"value", i18n::S::kFieldValue, FieldType::kNumber, -1000000000, 1000000000, 16,
               nullptr, 0}};
    default:
      return {};
  }
}

bool ParseNumber(const std::string& text, double* value) {
  if (text.empty() || text.size() > 64) return false;
  char* end = nullptr;
  const double parsed = std::strtod(text.c_str(), &end);
  if (!end || *end != '\0' || !std::isfinite(parsed)) return false;
  *value = parsed;
  return true;
}

std::string FormatNumber(double value) {
  char buffer[64] = {};
  std::snprintf(buffer, sizeof(buffer), "%.10g", value);
  return buffer;
}

const cJSON* Find(const cJSON* root, const char* key) {
  return root ? cJSON_GetObjectItemCaseSensitive(root, key) : nullptr;
}

}  // namespace

const ListSpec* List(config::WidgetType type) {
  static std::map<config::WidgetType, ListSpec> specs;
  auto found = specs.find(type);
  if (found != specs.end()) return &found->second;
  ListSpec spec;
  switch (type) {
    case config::WidgetType::kSearch:
      spec.array_key = "items";
      spec.fields = {{"label", i18n::S::kListName, false, 64},
                     {"target", i18n::S::kListUrl, false, 2048}};
      break;
    case config::WidgetType::kLinks:
      spec.array_key = "items";
      spec.fields = {{"name", i18n::S::kListName, false, 64},
                     {"url", i18n::S::kListUrl, false, 2048}};
      break;
    case config::WidgetType::kSchedule:
      spec.array_key = "events";
      spec.fields = {{"date", i18n::S::kListDate, false, 10},
                     {"start", i18n::S::kListStart, false, 5},
                     {"end", i18n::S::kListEnd, false, 5},
                     {"title", i18n::S::kListTitle, false, 128}};
      break;
    case config::WidgetType::kHabit:
      spec.array_key = "items";
      spec.fields = {{"name", i18n::S::kListName, false, 64}};
      break;
    case config::WidgetType::kTimetable:
      spec.array_key = "entries";
      spec.fields = {{"day", i18n::S::kListDay, true, 1},
                     {"start", i18n::S::kListStart, false, 5},
                     {"end", i18n::S::kListEnd, false, 5},
                     {"name", i18n::S::kListName, false, 128},
                     {"room", i18n::S::kListRoom, false, 64}};
      break;
    default:
      return nullptr;
  }
  auto inserted = specs.emplace(type, std::move(spec));
  return &inserted.first->second;
}

const std::vector<Field>& Fields(config::WidgetType type) {
  static std::map<config::WidgetType, std::vector<Field>> cache;
  const auto found = cache.find(type);
  if (found != cache.end()) return found->second;
  return cache.emplace(type, Build(type)).first->second;
}

std::string FieldValue(const config::Widget& widget, const Field& field) {
  json::Document document;
  if (!json::Document::Parse(widget.settings_json.empty() ? "{}" : widget.settings_json,
                             json::Limits{}, &document, nullptr) ||
      !document.root() || !cJSON_IsObject(document.root())) {
    return {};
  }
  const cJSON* item = Find(document.root(), field.key);
  if (!item) return field.default_value;
  if (field.type == FieldType::kBool) {
    return cJSON_IsTrue(item) ? "1" : "0";
  }
  if (field.type == FieldType::kNumber) {
    return cJSON_IsNumber(item) ? FormatNumber(item->valuedouble) : std::string();
  }
  if (cJSON_IsString(item) && item->valuestring) return item->valuestring;
  return {};
}

bool SetFieldValue(config::Widget* widget, const Field& field, const std::string& value,
                   std::string* error) {
  if (!widget) return false;
  json::Document document;
  std::string parse_error;
  if (!json::Document::Parse(widget->settings_json.empty() ? "{}" : widget->settings_json,
                             json::Limits{}, &document, &parse_error) ||
      !document.root() || !cJSON_IsObject(document.root())) {
    if (error) *error = parse_error.empty() ? "组件设置不是对象" : parse_error;
    return false;
  }
  cJSON* root = document.root();
  cJSON_DeleteItemFromObjectCaseSensitive(root, field.key);
  if (field.type == FieldType::kBool) {
    cJSON_AddBoolToObject(root, field.key, value == "1");
  } else if (field.type == FieldType::kNumber) {
    double number = 0;
    if (!ParseNumber(value, &number) || number < field.minimum || number > field.maximum) {
      if (error) *error = i18n::T(i18n::S::kParamsInvalid);
      return false;
    }
    cJSON_AddNumberToObject(root, field.key, number);
  } else {
    if (value.size() > static_cast<size_t>(field.maximum_length)) {
      if (error) *error = i18n::T(i18n::S::kParamsInvalid);
      return false;
    }
    if (field.type == FieldType::kChoice) {
      bool valid = false;
      for (int i = 0; i < field.choice_count; ++i) {
        if (value == field.choices[i]) valid = true;
      }
      if (!valid) {
        if (error) *error = i18n::T(i18n::S::kParamsInvalid);
        return false;
      }
    }
    if (!IsValidUtf8(value)) {
      if (error) *error = i18n::T(i18n::S::kParamsInvalid);
      return false;
    }
    cJSON_AddStringToObject(root, field.key, value.c_str());
  }
  widget->settings_json = json::PrintUnformatted(root);
  return true;
}

bool HasSettingsPreview(config::WidgetType type) {
  using config::WidgetType;
  return type != WidgetType::kUnknown && type != WidgetType::kPlugin &&
         type != WidgetType::kTemplate;
}

bool CanResetSettings(config::WidgetType type) {
  using config::WidgetType;
  return type == WidgetType::kClock || type == WidgetType::kAnalogClock ||
         type == WidgetType::kData || type == WidgetType::kGlass ||
         type == WidgetType::kControlCenter;
}

// 功能：只重置所属组件的内容参数，保留布局、主题和同一实例标识。
bool ResetSettings(config::Widget* widget) {
  if (!widget || !CanResetSettings(widget->type)) return false;
  const config::Widget defaults;
  if (widget->type == config::WidgetType::kClock) {
    widget->clock_format = defaults.clock_format;
    widget->clock_face = defaults.clock_face;
    widget->clock_24h = defaults.clock_24h;
    widget->clock_show_date = defaults.clock_show_date;
    widget->clock_show_weekday = defaults.clock_show_weekday;
    widget->clock_show_seconds = defaults.clock_show_seconds;
    widget->clock_hide_numbers = defaults.clock_hide_numbers;
  } else if (widget->type == config::WidgetType::kData) {
    widget->data_layout = defaults.data_layout;
    widget->rows = {"cpu.usage", "memory.usage"};
  } else {
    config::Widget updated = *widget;
    for (const Field& field : Fields(widget->type)) {
      if (!SetFieldValue(&updated, field, field.default_value, nullptr)) return false;
    }
    widget->settings_json = std::move(updated.settings_json);
  }
  return true;
}

}  // namespace dw::widget
