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
#include "content/agenda_query.h"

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
  const char* name = i18n::T(i18n::S::kTypeHabit);
  cJSON* item = nullptr;
  const cJSON* items = cJSON_GetObjectItemCaseSensitive(document.root(), "items");
  // 每个环只对应真实习惯，空位不生成虚构的打卡记录。
  if (cJSON_IsArray(items) && cJSON_GetArraySize(items) >= 2 &&
      context.width >= 112 && context.height >= 100) {
    const int n = std::min(4, cJSON_GetArraySize(items));
    const int cols = context.width >= context.height * 1.6 ? n : 2;
    const double cw = (context.width - 12) / cols;
    const double ch = (context.height - 12) / ((n+cols-1)/cols);
    const double r = std::min(cw,ch)*.39;
    for (int i=0; i<n; ++i) {
      const auto* entry = cJSON_GetArrayItem(items,i);
      const char* title = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry,"name"));
      const auto* log = cJSON_GetObjectItemCaseSensitive(entry,"dates");
      bool done = false;
      const cJSON* value = nullptr;
      cJSON_ArrayForEach(value,log) {
        if (cJSON_IsString(value) && value->valuestring && today == value->valuestring) {
          done = true;
          break;
        }
      }
      const double x = 6+(i%cols+.5)*cw, y = 6+(i/cols+.5)*ch;
      auto track = ThemeText(context);
      track.a *= .16f;
      AddProgressRing(&result.scene,x,y,r,r*.19,done ? 1 : 0,track,ThemeAccent(context));
      AddCardText(&result,context,x-r*.8,y-r*.42,r*1.6,r*.84,title ? title : name,
                  std::min(12.,r*.48),600,ThemeText(context),"center");
      AddHit(&result,x-r*1.1,y-r*1.1,r*2.2,r*2.2,"habit.toggle:"+std::to_string(i),title ? title : name);
    }
    result.next_update_ms = 60000;
    return result;
  }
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
  const double w = context.width - 2 * padding;
  const double button = std::min(32.0, context.height * .24);
  const double bottom = context.height - padding - button;
  const double icon = std::min(32.0, context.height * .18);
  AddSvgIcon(&result.scene, padding, padding, icon, icon, checked ? "check" : "circle",
             ThemeAccent(context));
  AddCardText(&result, context, padding + icon, padding, w - icon, icon,
              std::to_string(streak) + "d", 13, 600, ThemeMuted(context), "right");
  AddCardText(&result, context, padding, padding + icon, w, bottom - padding - icon, name, 16, 650,
              ThemeText(context));
  AddRoundRect(&result.scene, padding, bottom, w, button, button / 2,
               Mix(ThemeAccent(context), RGBA(0xFFFFFF00), checked ? .63 : .84));
  [[maybe_unused]] const bool en = i18n::CurrentLocale() == i18n::Locale::kEnUS;
  const auto label = checked ? (i18n::T(i18n::S::kUiDoneToday)) : (i18n::T(i18n::S::kUiCheckIn));
  AddCardText(&result, context, padding, bottom, w, button, label, 13, 600, ThemeAccent(context),
              "center");
  AddHit(&result, padding, padding, icon, icon, "habit.toggle:0", name);
  AddHit(&result, padding, bottom, w, button, "habit.toggle:0", label);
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
  AddHit(&result,0,0,context.width,context.height,"timetable.open",i18n::T(i18n::S::kTypeTimetable));
  std::vector<Course> courses;
  const cJSON* array = cJSON_GetObjectItemCaseSensitive(document.root(), "entries");
  if (array && cJSON_IsArray(array) && !(context.content&&context.content->calendar().FindCategory("course-"+context.widget->id))) {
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
  if(context.content){
    content::AgendaQuery q;auto date=calendar::LocalDateFromUnixMs(context.now_ms);
    q.start_date=calendar::FormatDate(date);q.end_exclusive=calendar::FormatDate(calendar::AddDays(date,1));
    q.include_hidden_categories=true;
    for(auto& e:content::QueryAgenda(q,context.content->calendar(),{},{}).items)
      if(e.category_id.starts_with("course-")&&e.start_local.size()>=16&&e.end_local.size()>=16)
      {
        auto event=context.content->calendar().FindEvent(e.source_id);
        courses.push_back({weekday,e.start_local.substr(11,5),e.end_local.substr(11,5),e.title,event?event->notes.substr(0,event->notes.find('\n')):""});
      }
  }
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
  // 左侧为时间列，课程块显示教室与名称；从当前或下一节课开始取可见行。
  const bool narrow = context.columns < 4;
  const int rows = context.rows == 4 ? 4 : narrow ? 1 : 2;
  const double p = CardInset(context);
  const double gap = 6;
  const double slot = (context.height - 2 * p + gap) / rows;
  const double time = narrow ? 34 : 44;
  const double x = p + time, w = context.width - x - p;
  if (today.empty()) {
    AddCardText(&result, context, p, p, context.width - p * 2, context.height - p * 2,
                i18n::T(i18n::S::kTimetableEmpty), 13, 500, ThemeMuted(context), "center");
  }
  const auto focus = current ? current : next;
  const int end = static_cast<int>(today.size());
  const int first =
      std::min(std::max(0, end - rows),
               static_cast<int>(std::find(today.begin(), today.end(), focus) - today.begin()));
  for (int i = 0; i < rows && first + i < end; ++i) {
    const auto* course = today[static_cast<size_t>(first + i)];
    const double y = p + i * slot, h = slot - gap;
    const auto tone = i % 2 == 0 ? RGBA(0xA34923FF) : RGBA(0x27568DFF);
    const auto label = context.widget_light_mode ? tone : Mix(tone, RGBA(0xFFFFFFFF), .52);
    AddRoundRect(&result.scene, x, y, w, h, 10, Mix(tone, RGBA(0xFFFFFFFF), .89));
    AddCardText(&result, context, p, y, time - 2, h / 2, course->start, 11, 600, label);
    AddCardText(&result, context, p, y + h / 2, time - 2, h / 2, course->end, 11, 600, label);
    const double split = course->room.empty() ? 0 : h * .5;
    if (split) AddCardText(&result, context, x + 5, y, w - 10, split, course->room, 13, 650, tone);
    AddCardText(&result, context, x + 5, y + split, w - 10, h - split, course->name, 12, 500, tone);
    if (course == current) AddCircle(&result.scene, x + w - 5, y + 6, 3, RGBA(0x30BD67FF));
  }
  result.next_update_ms = 60000;
  return result;
}

// ---- 目标进度 ----
BuildResult BuildGoal(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const Settings settings(*context.widget);
  const std::string title = settings.GetString("title", i18n::T(i18n::S::kLaunchTarget), 64);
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
  if (context.width >= 210) {
    const double r = std::min(context.height * .32, context.width * .17);
    const double cx = padding + 1.12 * r, cy = context.height / 2;
    AddProgressRing(&result.scene, cx, cy, r, r * .14, progress, RGBA(0x88888840),
                    ThemeAccent(context));
    AddText(&result.scene, cx - r, cy - r * .5, 2 * r, r,
            std::to_string(static_cast<int>(std::lround(progress * 100))) + "%", r * .43, 650,
            ThemeText(context), "center");
    const double x = cx + 1.4 * r, w = context.width - padding - x;
    AddCardText(&result, context, x, padding, w, cy - padding, title, 16, 650, ThemeText(context));
    AddCardText(&result, context, x, cy - 4, w, 20,
                std::to_string(static_cast<int>(std::lround(current))) + " / " +
                    std::to_string(static_cast<int>(std::lround(target))) + " " + unit,
                12, 500, ThemeMuted(context));
    for (int i = 0; i < 2; ++i) {
      const double left = x + i * w / 2, y = context.height - padding - 24;
      const auto label = i ? i18n::T(i18n::S::kGoalReset) : "+";
      AddRoundRect(&result.scene, left, y, w / 2 - 3, 24, 12, RGBA(0x88888830));
      AddCardText(&result, context, left, y, w / 2 - 3, 24, label, 12, 600, ThemeText(context),
                  "center");
      AddHit(&result, left, y, w / 2 - 3, 24, i ? "goal.reset" : "goal.inc", label);
    }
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
    if (!cJSON_IsArray(items)) {
      cJSON_DeleteItemFromObjectCaseSensitive(root, "items");
      items = cJSON_AddArrayToObject(root, "items");
    }
    if (cJSON_GetArraySize(items) == 0 && index == 0) {
      cJSON* item = cJSON_CreateObject();
      cJSON_AddStringToObject(item, "name", i18n::T(i18n::S::kTypeHabit));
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
