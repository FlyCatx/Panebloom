// 组件类型与绘制实现注册。主要接口为 Spans、BuildDefinitions、All。
#include "widget/registry.h"

#include <algorithm>
#include <initializer_list>
#include <set>

namespace dw::widget {
namespace {

using config::WidgetType;
using layout::Span;

std::vector<Span> Spans(std::initializer_list<Span> values) {
  return std::vector<Span>(values.begin(), values.end());
}

std::vector<WidgetDefinition> BuildDefinitions() {
  std::vector<WidgetDefinition> all;
  auto add = [&](WidgetType type, const char* name, i18n::S label, Category category,
                 std::initializer_list<Span> spans, Span default_span, bool legacy = false) {
    WidgetDefinition definition;
    definition.type = type;
    definition.type_name = name;
    definition.name = label;
    definition.category = category;
    definition.spans = Spans(spans);
    definition.default_span = default_span;
    definition.legacy = legacy;
    all.push_back(std::move(definition));
  };

  // 旧版基础组件：保留兼容读取；支持的尺寸覆盖常用档位。
  add(WidgetType::kClock, "clock", i18n::S::kTypeClock, Category::kTime,
      {{1, 1}, {1, 2}, {2, 1}, {2, 2}, {2, 4}, {4, 2}, {4, 4}}, {2, 2});
  add(WidgetType::kAnalogClock, "analog-clock", i18n::S::kTypeAnalogClock, Category::kTime,
      {{1, 1}, {1, 2}, {2, 1}, {2, 2}, {2, 4}, {4, 2}, {4, 4}}, {2, 2});
  add(WidgetType::kDate, "date", i18n::S::kTypeDate, Category::kTime,
      {{1, 1}, {2, 1}, {2, 2}}, {2, 1});
  add(WidgetType::kCalendar, "calendar", i18n::S::kTypeCalendar, Category::kTime,
      {{2, 2}, {4, 2}, {4, 4}}, {4, 4});
  add(WidgetType::kSchedule, "schedule", i18n::S::kTypeSchedule, Category::kTime,
      {{1, 1}, {1, 2}, {2, 1}, {2, 2}, {2, 4}, {4, 2}, {4, 4}}, {2, 4});
  add(WidgetType::kCountdown, "countdown", i18n::S::kTypeCountdown, Category::kTime,
      {{1, 1}, {2, 1}, {2, 2}, {4, 2}}, {2, 2});
  add(WidgetType::kStopwatch, "stopwatch", i18n::S::kTypeStopwatch, Category::kTime,
      {{2, 1}, {2, 2}, {4, 2}}, {2, 2});
  add(WidgetType::kPomodoro, "pomodoro", i18n::S::kTypePomodoro, Category::kTime,
      {{1, 1}, {1, 2}, {2, 1}, {2, 2}, {2, 4}, {4, 2}, {4, 4}}, {2, 2});

  add(WidgetType::kNote, "note", i18n::S::kTypeNote, Category::kProductivity,
      {{1, 1}, {1, 2}, {2, 1}, {2, 2}, {2, 4}, {4, 2}, {4, 4}}, {2, 2});
  add(WidgetType::kTodo, "todo", i18n::S::kTypeTodo, Category::kProductivity,
      {{1, 1}, {1, 2}, {2, 1}, {2, 2}, {2, 4}, {4, 2}, {4, 4}}, {2, 4});
  add(WidgetType::kHabit, "habit", i18n::S::kTypeHabit, Category::kProductivity,
      {{1, 1}, {2, 2}, {2, 4}, {4, 4}}, {2, 2});
  add(WidgetType::kGoal, "goal", i18n::S::kTypeGoal, Category::kProductivity,
      {{1, 1}, {2, 1}, {2, 2}, {4, 2}}, {2, 2});
  add(WidgetType::kTimetable, "timetable", i18n::S::kTypeTimetable, Category::kProductivity,
      {{2, 2}, {2, 4}, {4, 2}, {4, 4}}, {4, 4});

  add(WidgetType::kData, "data", i18n::S::kTypeData, Category::kSystem,
      {{2, 2}, {4, 2}, {4, 4}}, {2, 2});
  add(WidgetType::kBattery, "battery", i18n::S::kTypeBattery, Category::kSystem,
      {{1, 1}, {1, 2}, {2, 1}, {2, 2}, {2, 4}, {4, 2}, {4, 4}}, {2, 1});
  add(WidgetType::kControlCenter, "control-center", i18n::S::kTypeControlCenter,
      Category::kSystem, {{2, 2}, {4, 2}, {4, 4}}, {4, 2});
  add(WidgetType::kToggle, "toggle", i18n::S::kTypeToggle, Category::kSystem,
      {{1, 1}, {1, 2}, {2, 1}, {2, 2}}, {1, 1});
  add(WidgetType::kOrganizer,"organizer",i18n::S::kTypeOrganizer,Category::kSystem,
      {{2,2},{4,2},{4,4}}, {4,2});
  add(WidgetType::kFolder, "folder", i18n::S::kTypeFolder, Category::kSystem,
      {{2, 2}, {2, 4}, {4, 2}, {4, 4}}, {2, 4});
  add(WidgetType::kClipboard, "clipboard", i18n::S::kTypeClipboard, Category::kSystem,
      {{2, 2}, {2, 4}, {4, 2}, {4, 4}}, {2, 4});
  add(WidgetType::kMedia, "media", i18n::S::kTypeMedia, Category::kSystem,
      {{2, 1}, {2, 2}, {4, 2}, {4, 4}}, {4, 2});
  const std::initializer_list<Span> full{{2,2},{2,3},{2,4},{3,2},{3,3},{3,4},{4,2},{4,3},{4,4}};
  add(WidgetType::kScreenTime, "screen-time", i18n::S::kTypeScreenTime, Category::kSystem, {{2,2},{4,2},{4,4}}, {4,2});
  add(WidgetType::kStocks, "stocks", i18n::S::kTypeStocks, Category::kSystem, full, {4,2});
  add(WidgetType::kMap, "map", i18n::S::kTypeMap, Category::kSystem, full, {2,2});
  add(WidgetType::kWeather, "weather", i18n::S::kTypeWeather, Category::kSystem,
      {{1, 1}, {1, 2}, {2, 1}, {2, 2}, {2, 4}, {4, 2}, {4, 4}}, {2, 2});

  add(WidgetType::kQuickLaunch, "quick-launch", i18n::S::kTypeQuickLaunch, Category::kTools,
      {{1, 1}, {1, 2}, {2, 1}, {2, 2}, {2, 4}, {4, 2}, {4, 4}}, {2, 2});
  add(WidgetType::kLinks, "links", i18n::S::kTypeLinks, Category::kTools,
      {{1, 1}, {2, 1}, {2, 2}, {2, 4}, {4, 2}}, {2, 2});
  add(WidgetType::kSearch, "search", i18n::S::kTypeSearch, Category::kTools,
      {{1, 1}, {2, 1}, {4, 2}}, {2, 1});
  add(WidgetType::kSlideshow, "slideshow", i18n::S::kTypeSlideshow, Category::kTools,
      {{1, 1}, {2, 2}, {2, 4}, {4, 2}, {4, 4}}, {4, 4});
  add(WidgetType::kQuote, "quote", i18n::S::kTypeQuote, Category::kTools,
      {{2, 1}, {2, 2}, {4, 2}}, {2, 2});
  add(WidgetType::kCalculator, "calculator", i18n::S::kTypeCalculator, Category::kTools,
      {{2, 2}, {4, 2}, {4, 4}}, {2, 2});
  add(WidgetType::kConverter, "converter", i18n::S::kTypeConverter, Category::kTools,
      {{2, 2}, {4, 2}}, {2, 2});
  add(WidgetType::kColorPicker, "color-picker", i18n::S::kTypeColorPicker, Category::kTools,
      {{1, 1}, {2, 2}}, {2, 2});
  add(WidgetType::kTranslate, "translate", i18n::S::kTypeTranslate, Category::kTools,
      {{2, 2}, {4, 2}, {4, 4}}, {4, 2});
  add(WidgetType::kAiChat, "ai-chat", i18n::S::kTypeAiChat, Category::kTools,
      {{2, 2}, {4, 2}}, {4, 2});

  add(WidgetType::kDice, "dice", i18n::S::kTypeDice, Category::kGames,
      {{1, 1}, {2, 2}}, {2, 2});
  add(WidgetType::kGame2048, "game-2048", i18n::S::kTypeGame2048, Category::kGames,
      {{2, 2}, {4, 4}}, {4, 4});
  add(WidgetType::kMinesweeper, "minesweeper", i18n::S::kTypeMinesweeper, Category::kGames,
      {{2, 2}, {4, 4}}, {4, 4});
  add(WidgetType::kTicTacToe, "tic-tac-toe", i18n::S::kTypeTicTacToe, Category::kGames,
      {{2, 2}, {4, 4}}, {2, 2});

  add(WidgetType::kStack, "stack", i18n::S::kTypeStack, Category::kContainers,
      {{2, 2}, {2, 4}, {4, 2}, {4, 4}}, {4, 2});
  add(WidgetType::kSmartStack, "smart-stack", i18n::S::kTypeSmartStack, Category::kContainers,
      {{2, 2}, {2, 4}, {4, 2}, {4, 4}}, {4, 2});
  add(WidgetType::kGroup, "group", i18n::S::kTypeGroup, Category::kContainers,
      {{4, 2}, {4, 4}}, {4, 2});
  add(WidgetType::kGlass, "glass", i18n::S::kTypeGlass, Category::kVisual,
      {{1, 1}, {1, 2}, {2, 1}, {2, 2}, {2, 4}, {4, 2}, {4, 4}}, {2, 2});

  add(WidgetType::kRect, "rect", i18n::S::kTypeRect, Category::kLegacy,
      {{1, 1}, {2, 1}, {2, 2}, {4, 2}, {4, 4}}, {2, 2}, true);
  add(WidgetType::kText, "text", i18n::S::kTypeText, Category::kLegacy,
      {{1, 1}, {2, 1}, {2, 2}, {4, 2}, {4, 4}}, {2, 1}, true);
  add(WidgetType::kImage, "image", i18n::S::kTypeImage, Category::kLegacy,
      {{1, 1}, {2, 2}, {4, 2}, {4, 4}}, {2, 2}, true);
  add(WidgetType::kPlugin, "plugin", i18n::S::kTypePlugin, Category::kLegacy,
      {{1, 1}, {1, 2}, {2, 1}, {2, 2}, {2, 4}, {4, 2}, {4, 4}}, {2, 2}, true);
  add(WidgetType::kTemplate, "template", i18n::S::kTypeTemplate, Category::kLegacy,
      {{2, 2}, {4, 2}, {4, 4}}, {4, 4}, true);
  return all;
}

}  // namespace

const std::vector<WidgetDefinition>& All() {
  static const std::vector<WidgetDefinition> definitions = BuildDefinitions();
  return definitions;
}

const WidgetDefinition* Find(config::WidgetType type) {
  for (const WidgetDefinition& definition : All()) {
    if (definition.type == type) return &definition;
  }
  return nullptr;
}

const WidgetDefinition* FindByName(const std::string& type_name) {
  for (const WidgetDefinition& definition : All()) {
    if (type_name == definition.type_name) return &definition;
  }
  return nullptr;
}

bool Supports(config::WidgetType type, const layout::Span& span) {
  return type==config::WidgetType::kOrganizer ? layout::GridSpan(span) : Preset(type,span);
}

bool Preset(config::WidgetType type, const layout::Span& span) {
  const WidgetDefinition* definition = Find(type);
  if (!definition || !layout::LegalSpan(span)) return false;
  return std::find(definition->spans.begin(), definition->spans.end(), span) !=
         definition->spans.end();
}

layout::Span DefaultSpan(config::WidgetType type) {
  const WidgetDefinition* definition = Find(type);
  return definition ? definition->default_span : layout::Span{2, 2};
}

const char* CategoryName(Category category) {
  switch (category) {
    case Category::kTime: return "time";
    case Category::kProductivity: return "productivity";
    case Category::kSystem: return "system";
    case Category::kTools: return "tools";
    case Category::kGames: return "games";
    case Category::kContainers: return "containers";
    case Category::kVisual: return "visual";
    case Category::kLegacy: return "legacy";
  }
  return "legacy";
}

i18n::S CategoryLabel(Category category) {
  switch (category) {
    case Category::kTime: return i18n::S::kCatTime;
    case Category::kProductivity: return i18n::S::kCatProductivity;
    case Category::kSystem: return i18n::S::kCatSystem;
    case Category::kTools: return i18n::S::kCatTools;
    case Category::kGames: return i18n::S::kCatGames;
    case Category::kContainers: return i18n::S::kCatContainers;
    case Category::kVisual: return i18n::S::kCatVisual;
    case Category::kLegacy: return i18n::S::kCatLegacy;
  }
  return i18n::S::kCatLegacy;
}

std::vector<Category> Categories() {
  return {Category::kTime,        Category::kProductivity, Category::kSystem,
          Category::kTools,       Category::kGames,        Category::kContainers,
          Category::kVisual,      Category::kLegacy};
}

bool ValidateRegistry(std::string* error) {
  std::set<std::string> names;
  for (const WidgetDefinition& definition : All()) {
    if (!names.insert(definition.type_name).second) {
      if (error) *error = std::string("duplicate widget type name: ") + definition.type_name;
      return false;
    }
    if (definition.spans.empty()) {
      if (error) *error = std::string("widget has no supported spans: ") + definition.type_name;
      return false;
    }
    for (const layout::Span& span : definition.spans) {
      if (!layout::LegalSpan(span)) {
        if (error) *error = std::string("illegal supported span: ") + definition.type_name;
        return false;
      }
    }
    if (std::find(definition.spans.begin(), definition.spans.end(), definition.default_span) ==
        definition.spans.end()) {
      if (error) *error = std::string("default span not supported: ") + definition.type_name;
      return false;
    }
    // 枚举名称与注册表名称必须一致，防止两套清单漂移。
    if (std::string(config::WidgetTypeName(definition.type)) != definition.type_name) {
      if (error) {
        *error = std::string("widget type name mismatch: ") + definition.type_name + " vs " +
                 config::WidgetTypeName(definition.type);
      }
      return false;
    }
  }
  return true;
}

}  // namespace dw::widget
