// 功能：效率类内置组件（习惯、课程表、目标进度）的绘制、命中与状态转换。

#include "widget/widget_ui.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>

#include "common/json.h"
#include "cJSON.h"
#include "common/strings.h"
#include "i18n/localization.h"

namespace dw::widget {
namespace {

std::tm LocalNow(int64_t now_ms) {
  const std::time_t seconds = static_cast<std::time_t>(now_ms / 1000);
  std::tm local{};
  localtime_s(&local, &seconds);
  return local;
}

std::string TodayIso(int64_t now_ms) {
  const std::tm local = LocalNow(now_ms);
  char buffer[16] = {};
  std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d", local.tm_year + 1900,
                local.tm_mon + 1, local.tm_mday);
  return buffer;
}

std::string TwoDigits(int value) {
  char buffer[8] = {};
  std::snprintf(buffer, sizeof(buffer), "%02d", value);
  return buffer;
}

std::string NowHm(int64_t now_ms) {
  const std::tm local = LocalNow(now_ms);
  return TwoDigits(local.tm_hour) + ":" + TwoDigits(local.tm_min);
}

bool DateBefore(const std::string& a, const std::string& b) { return a < b; }

int StreakFor(const std::vector<std::string>& dates, const std::string& today) {
  // 连续天数：从今天（或昨天）向前数；不存在的日期终止。
  int streak = 0;
  std::string cursor = today;
  char buffer[16] = {};
  for (int i = 0; i < 3660; ++i) {
    const bool found = std::find(dates.begin(), dates.end(), cursor) != dates.end();
    if (!found) {
      if (i == 0) {
        // 今天还没打卡：允许从昨天继续计算。
        const std::time_t seconds = std::time(nullptr);
        std::tm local{};
        localtime_s(&local, &seconds);
        local.tm_mday -= 1;
        std::mktime(&local);
        std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d", local.tm_year + 1900,
                      local.tm_mon + 1, local.tm_mday);
        cursor = buffer;
        continue;
      }
      break;
    }
    ++streak;
    const std::time_t seconds = std::time(nullptr);
    std::tm local{};
    localtime_s(&local, &seconds);
    const int y = std::atoi(cursor.substr(0, 4).c_str());
    const int m = std::atoi(cursor.substr(5, 2).c_str());
    const int d = std::atoi(cursor.substr(8, 2).c_str());
    local.tm_year = y - 1900;
    local.tm_mon = m - 1;
    local.tm_mday = d - 1;
    local.tm_hour = 12;
    local.tm_min = 0;
    local.tm_sec = 0;
    std::mktime(&local);
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d", local.tm_year + 1900,
                  local.tm_mon + 1, local.tm_mday);
    cursor = buffer;
  }
  return streak;
}

// ---- 习惯 ----
BuildResult BuildHabit(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const Settings settings(*context.widget);
  const std::string today = TodayIso(context.now_ms);
  json::Document document;
  std::string parse_error;
  if (!json::Document::Parse(context.widget->settings_json, json::Limits{}, &document,
                             &parse_error)) {
    return result;
  }
  const char* name = "习惯";
  cJSON* item = nullptr;
  const cJSON* items = cJSON_GetObjectItemCaseSensitive(document.root(), "items");
  if (items && cJSON_IsArray(items) && cJSON_GetArraySize(items) > 0) {
    item = cJSON_GetArrayItem(items, 0);
    const cJSON* title = item ? cJSON_GetObjectItemCaseSensitive(item, "name") : nullptr;
    if (title && cJSON_IsString(title) && title->valuestring) name = title->valuestring;
  }
  std::vector<std::string> dates;
  const cJSON* date_array = item ? cJSON_GetObjectItemCaseSensitive(item, "dates") : nullptr;
  if (date_array && cJSON_IsArray(date_array)) {
    for (int i = 0; i < std::min(cJSON_GetArraySize(date_array), 3660); ++i) {
      const cJSON* value = cJSON_GetArrayItem(date_array, i);
      if (cJSON_IsString(value) && value->valuestring) dates.push_back(value->valuestring);
    }
  }
  const bool checked = std::find(dates.begin(), dates.end(), today) != dates.end();
  const int streak = StreakFor(dates, today);
  const double padding = 12.0;
  if (context.columns == 1 && context.rows == 1) {
    const double icon_size = std::min(context.width, context.height) * 0.34;
    AddSvgIcon(&result.scene, (context.width - icon_size) / 2, context.height * 0.2,
               icon_size, icon_size, checked ? "check" : "circle",
               checked ? ThemeAccent(context) : ThemeMuted(context));
    AddText(&result.scene, 0, context.height * 0.64, context.width, context.height * 0.22,
            std::to_string(streak) + "d", context.height * 0.13, 600, ThemeText(context),
            "center");
    AddHit(&result, 0, 0, context.width, context.height, "habit.toggle:0", name);
    return result;
  }
  const double header = AddHeader(context, &result, name,
                                  std::to_string(streak) + "d");
  const double box = std::min(context.width - 2 * padding, context.height - header - padding);
  const double size = std::max(40.0, std::min(box, 96.0));
  const double x = (context.width - size) / 2.0;
  const double y = header + 6;
  AddRoundRect(&result.scene, x, y, size, size, size * 0.24,
               checked ? ThemeAccent(context) : RGBA(0xFFFFFF16));
  AddSvgIcon(&result.scene, x + size * 0.25, y + size * 0.25, size * 0.5, size * 0.5,
             checked ? "check" : "circle",
             checked ? RGBA(0xFFFFFFFF) : ThemeMuted(context));
  AddHit(&result, x, y, size, size, "habit.toggle:0", name);
  AddText(&result.scene, padding, context.height - 30, context.width - 2 * padding, 20,
          i18n::T(i18n::S::kHabitToday), 10.5, 400, ThemeMuted(context), "center");
  if (context.rows >= 4 && context.columns >= 4) {
    AddText(&result.scene, padding, y + size + 8, context.width - 2 * padding, 18,
            std::string(i18n::T(i18n::S::kCommonToday)) + " " + today, 10, 400,
            ThemeMuted(context), "center");
  }
  return result;
}

// ---- 课程表 ----
struct Course {
  int day = 1;
  std::string start;
  std::string end;
  std::string name;
  std::string room;
};

BuildResult BuildTimetable(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  json::Document document;
  std::string parse_error;
  if (!json::Document::Parse(context.widget->settings_json, json::Limits{}, &document,
                             &parse_error)) {
    return result;
  }
  std::vector<Course> courses;
  const cJSON* array = cJSON_GetObjectItemCaseSensitive(document.root(), "entries");
  if (array && cJSON_IsArray(array)) {
    const int count = std::min(cJSON_GetArraySize(array), 128);
    for (int i = 0; i < count; ++i) {
      const cJSON* item = cJSON_GetArrayItem(array, i);
      const cJSON* day = item ? cJSON_GetObjectItemCaseSensitive(item, "day") : nullptr;
      const cJSON* start = item ? cJSON_GetObjectItemCaseSensitive(item, "start") : nullptr;
      const cJSON* name = item ? cJSON_GetObjectItemCaseSensitive(item, "name") : nullptr;
      if (!cJSON_IsString(name) || !name->valuestring) continue;
      Course course;
      course.day = cJSON_IsNumber(day) ? static_cast<int>(day->valuedouble) : 1;
      course.start = cJSON_IsString(start) && start->valuestring ? start->valuestring : "";
      const cJSON* end = item ? cJSON_GetObjectItemCaseSensitive(item, "end") : nullptr;
      course.end = cJSON_IsString(end) && end->valuestring ? end->valuestring : "";
      const cJSON* room = item ? cJSON_GetObjectItemCaseSensitive(item, "room") : nullptr;
      course.room = cJSON_IsString(room) && room->valuestring ? room->valuestring : "";
      course.name = name->valuestring;
      courses.push_back(std::move(course));
    }
  }
  const std::tm local = LocalNow(context.now_ms);
  const int weekday = ((local.tm_wday + 6) % 7) + 1;
  const std::string now_hm = NowHm(context.now_ms);
  std::vector<const Course*> today;
  for (const Course& course : courses) {
    if (course.day == weekday) today.push_back(&course);
  }
  std::sort(today.begin(), today.end(),
            [](const Course* a, const Course* b) { return a->start < b->start; });
  const Course* current = nullptr;
  const Course* next = nullptr;
  for (const Course* course : today) {
    if (!course->start.empty() && course->start <= now_hm &&
        (course->end.empty() || now_hm < course->end)) {
      current = course;
    } else if (course->start > now_hm && !next) {
      next = course;
    }
  }
  const double padding = 12.0;
  const double header = AddHeader(context, &result, i18n::T(i18n::S::kTypeTimetable),
                                  i18n::WeekdayShort(weekday - 1));
  if (today.empty()) {
    AddText(&result.scene, padding, header, context.width - 2 * padding,
            context.height - header - padding, i18n::T(i18n::S::kTimetableEmpty), 12, 400,
            ThemeMuted(context), "center");
    return result;
  }
  const Course* focus = current ? current : next;
  if (focus) {
    AddText(&result.scene, padding, header, context.width - 2 * padding, 18,
            std::string(i18n::T(current ? i18n::S::kTimetableNow : i18n::S::kTimetableNext)) +
                "  " + focus->start + (focus->end.empty() ? "" : "-" + focus->end),
            10.5, 600, ThemeAccent(context));
    AddText(&result.scene, padding, header + 20, context.width - 2 * padding, 24,
            focus->name, 15, 600, ThemeText(context));
    if (!focus->room.empty()) {
      AddText(&result.scene, padding, header + 46, context.width - 2 * padding, 16,
              focus->room, 10, 400, ThemeMuted(context));
    }
  }
  if (context.columns >= 4 && context.rows >= 2) {
    const double list_top = header + (focus ? 70 : 0);
    const double row_height = std::max(16.0, (context.height - list_top - padding) /
                                                 std::max<size_t>(today.size(), 1));
    for (size_t i = 0; i < today.size(); ++i) {
      const double y = list_top + static_cast<double>(i) * row_height;
      if (y + row_height > context.height - padding) break;
      AddText(&result.scene, padding, y, 42, row_height, today[i]->start, 10, 600,
              ThemeMuted(context));
      AddText(&result.scene, padding + 44, y, context.width - padding * 2 - 44, row_height,
              today[i]->name, 11, 400, ThemeText(context));
    }
  }
  result.next_update_ms = 60000;
  return result;
}

// ---- 目标进度 ----
BuildResult BuildGoal(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const Settings settings(*context.widget);
  const std::string title = settings.GetString("title", "目标", 64);
  const double target = settings.GetNumber("target", 100.0, 0.0001, 1000000.0);
  const double current = settings.GetNumber("current", 0.0, 0.0, 1000000.0);
  const std::string unit = settings.GetString("unit", "", 16);
  const double progress = std::clamp(current / target, 0.0, 1.0);
  const double padding = 12.0;
  if (context.columns == 1 && context.rows == 1) {
    AddText(&result.scene, 0, context.height * 0.2, context.width, context.height * 0.4,
            std::to_string(static_cast<int>(std::lround(progress * 100))) + "%",
            context.height * 0.24, 600, ThemeText(context), "center");
    AddRoundRect(&result.scene, padding, context.height * 0.68, context.width - 2 * padding,
                 5, 3, RGBA(0xFFFFFF1C));
    AddRoundRect(&result.scene, padding, context.height * 0.68,
                 (context.width - 2 * padding) * progress, 5, 3, ThemeAccent(context));
    AddHit(&result, 0, 0, context.width, context.height, "goal.inc", title);
    return result;
  }
  if (context.height < 96) {
    const double width = context.width - 2 * padding;
    const std::string value = std::to_string(static_cast<int>(std::lround(progress * 100))) + "%";
    AddCardText(&result, context, padding, 4, width - 24, 16, title, 10, 500,
                ThemeMuted(context));
    AddCardText(&result, context, padding, 20, width - 24, 23, value, 20, 650,
                ThemeText(context));
    AddRoundRect(&result.scene, padding, context.height - 12, width, 5, 2, RGBA(0xFFFFFF22));
    AddRoundRect(&result.scene, padding, context.height - 12, width * progress, 5, 2,
                 ThemeAccent(context));
    AddRoundRect(&result.scene, context.width - padding - 21, 15, 21, 24, 5,
                 RGBA(0x3B82F630));
    AddCardText(&result, context, context.width - padding - 21, 15, 21, 24, "+", 15, 600,
                ThemeText(context), "center");
    AddHit(&result, context.width - padding - 21, 15, 21, 24, "goal.inc",
           i18n::T(i18n::S::kGoalIncrease));
    return result;
  }
  const double header = AddHeader(context, &result, title,
                                  std::to_string(static_cast<int>(std::lround(progress * 100))) +
                                      "%");
  AddText(&result.scene, padding, header, context.width - 2 * padding, 26,
          std::to_string(static_cast<int>(std::lround(current))) + " / " +
              std::to_string(static_cast<int>(std::lround(target))) +
              (unit.empty() ? "" : " " + unit),
          14, 600, ThemeText(context));
  const double bar_y = header + 30;
  AddRoundRect(&result.scene, padding, bar_y, context.width - 2 * padding, 8, 4,
               RGBA(0xFFFFFF1C));
  AddRoundRect(&result.scene, padding, bar_y, (context.width - 2 * padding) * progress, 8, 4,
               ThemeAccent(context));
  const double button_y = context.height - padding - 28;
  if (button_y > bar_y + 14) {
    const double width = (context.width - 2 * padding - 8) / 2.0;
    AddRoundRect(&result.scene, padding, button_y, width, 26, 8, RGBA(0x3B82F626));
    AddText(&result.scene, padding, button_y + 4, width, 18,
            "+" + std::to_string(std::max(1, static_cast<int>(std::lround(target / 10.0)))),
            11, 600, ThemeText(context), "center");
    AddHit(&result, padding, button_y, width, 26, "goal.inc", i18n::T(i18n::S::kGoalIncrease));
    AddRoundRect(&result.scene, padding + width + 8, button_y, width, 26, 8,
                 RGBA(0xFFFFFF14));
    AddText(&result.scene, padding + width + 8, button_y + 4, width, 18,
            i18n::T(i18n::S::kGoalReset), 11, 400, ThemeText(context), "center");
    AddHit(&result, padding + width + 8, button_y, width, 26, "goal.reset",
           i18n::T(i18n::S::kGoalReset));
  }
  return result;
}

}  // namespace

BuildResult BuildProductivityWidgets(const UiContext& context) {
  if (!context.widget) return BuildResult{};
  switch (context.widget->type) {
    case config::WidgetType::kHabit: return BuildHabit(context);
    case config::WidgetType::kTimetable: return BuildTimetable(context);
    case config::WidgetType::kGoal: return BuildGoal(context);
    default: return BuildResult{};
  }
}

bool ApplyProductivityAction(config::Widget* widget, const std::string& action,
                             std::string* error) {
  if (!widget) return false;
  json::Document document;
  std::string parse_error;
  const std::string input = widget->settings_json.empty() ? "{}" : widget->settings_json;
  if (!json::Document::Parse(input, json::Limits{}, &document, &parse_error) ||
      !document.root() || !cJSON_IsObject(document.root())) {
    if (error) *error = parse_error;
    return false;
  }
  cJSON* root = document.root();
  if (widget->type == config::WidgetType::kHabit && action.rfind("habit.toggle:", 0) == 0) {
    const int index = std::atoi(action.c_str() + 13);
    cJSON* items = cJSON_GetObjectItemCaseSensitive(root, "items");
    if (!items || !cJSON_IsArray(items)) {
      items = cJSON_AddArrayToObject(root, "items");
      cJSON* item = cJSON_CreateObject();
      cJSON_AddStringToObject(item, "name", "习惯");
      cJSON* dates = cJSON_CreateArray();
      cJSON_AddItemToObject(item, "dates", dates);
      cJSON_AddItemToArray(items, item);
    }
    cJSON* item = cJSON_GetArrayItem(items, index);
    if (!item) return false;
    cJSON* dates = cJSON_GetObjectItemCaseSensitive(item, "dates");
    if (!dates || !cJSON_IsArray(dates)) {
      cJSON_DeleteItemFromObjectCaseSensitive(item, "dates");
      dates = cJSON_AddArrayToObject(item, "dates");
    }
    const std::string today = TodayIso(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count());
    int existing = -1;
    for (int i = 0; i < cJSON_GetArraySize(dates); ++i) {
      const cJSON* value = cJSON_GetArrayItem(dates, i);
      if (cJSON_IsString(value) && value->valuestring && today == value->valuestring) {
        existing = i;
        break;
      }
    }
    if (existing >= 0) {
      cJSON_DeleteItemFromArray(dates, existing);
    } else {
      if (cJSON_GetArraySize(dates) >= 3660) cJSON_DeleteItemFromArray(dates, 0);
      cJSON_AddItemToArray(dates, cJSON_CreateString(today.c_str()));
    }
    widget->settings_json = json::PrintUnformatted(root);
    return true;
  }
  if (widget->type == config::WidgetType::kGoal) {
    const cJSON* target_item = cJSON_GetObjectItemCaseSensitive(root, "target");
    const double target = target_item && cJSON_IsNumber(target_item) ? target_item->valuedouble : 100.0;
    const cJSON* current_item = cJSON_GetObjectItemCaseSensitive(root, "current");
    double current = current_item && cJSON_IsNumber(current_item) ? current_item->valuedouble : 0.0;
    if (action == "goal.inc") {
      current = std::min(target, current + std::max(1.0, target / 10.0));
    } else if (action == "goal.reset") {
      current = 0;
    } else {
      return false;
    }
    cJSON_DeleteItemFromObjectCaseSensitive(root, "current");
    cJSON_AddNumberToObject(root, "current", current);
    widget->settings_json = json::PrintUnformatted(root);
    return true;
  }
  return false;
}

}  // namespace dw::widget
