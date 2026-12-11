// 功能：时间类内置组件（日期、模拟时钟、日程、秒表）的绘制、命中与状态转换。
// 依赖：只读 UiContext；状态写入 widget->settings_json，由宿主提交配置事务。
// 线程：构建在 UI 线程；不使用文件、网络或设备资源。

#include "widget/widget_ui.h"
#include "ui/tokens.h"

#include "app/widget_metrics.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>

#include "common/json.h"
#include "cJSON.h"
#include "common/strings.h"
#include "calendar/calendar_model.h"
#include "i18n/localization.h"

namespace dw::widget {
namespace {

constexpr double kPi = 3.14159265358979323846;

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::tm LocalNow(int64_t now_ms) {
  const std::time_t seconds = static_cast<std::time_t>(now_ms / 1000);
  std::tm local{};
  localtime_s(&local, &seconds);
  return local;
}

std::string TwoDigits(int value) {
  char buffer[8] = {};
  std::snprintf(buffer, sizeof(buffer), "%02d", value);
  return buffer;
}

std::string DateIso(const std::tm& local) {
  char buffer[16] = {};
  std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d", local.tm_year + 1900,
                local.tm_mon + 1, local.tm_mday);
  return buffer;
}

std::string ClockShort(const std::tm& local, bool seconds) {
  return TwoDigits(local.tm_hour) + ":" + TwoDigits(local.tm_min) +
         (seconds ? ":" + TwoDigits(local.tm_sec) : std::string());
}

std::string DurationText(int64_t milliseconds) {
  if (milliseconds < 0) milliseconds = 0;
  const int64_t total_seconds = milliseconds / 1000;
  const int64_t hours = total_seconds / 3600;
  const int64_t minutes = (total_seconds / 60) % 60;
  const int64_t seconds = total_seconds % 60;
  const int64_t centis = (milliseconds % 1000) / 10;
  char buffer[32] = {};
  if (hours > 0) {
    std::snprintf(buffer, sizeof(buffer), "%lld:%02lld:%02lld", static_cast<long long>(hours),
                  static_cast<long long>(minutes), static_cast<long long>(seconds));
  } else {
    std::snprintf(buffer, sizeof(buffer), "%02lld:%02lld.%02lld",
                  static_cast<long long>(minutes), static_cast<long long>(seconds),
                  static_cast<long long>(centis));
  }
  return buffer;
}

double AngleFor(double value, double units) { return value / units * 2.0 * kPi - kPi / 2.0; }

// ---- 日期 ----
// 功能：用同一时间快照显示日期。横卡把星期、月份放在日期旁，方卡按垂直顺序阅读。
BuildResult BuildDate(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const std::tm local = LocalNow(context.now_ms);
  const auto& style = CardTokens(context);
  const double inset = CardInset(context);
  const double width = context.width - 2 * inset;
  const double height = context.height - 2 * inset;
  if (width <= 0 || height < 20) return result;
  const int weekday = (local.tm_wday + 6) % 7;
  const std::string day = std::to_string(local.tm_mday);
  const std::string month = i18n::MonthTitle(local.tm_year + 1900, local.tm_mon + 1);
  const std::string week = i18n::WeekdayLong(weekday);
  const auto shape = app::widget_layout::CompactShapeFor(context.width, context.height);
  if (shape == app::widget_layout::CompactShape::kWide && width >= 80) {
    const double day_width = std::min(width * 0.40, height * 1.1);
    const double info_x = inset + day_width + style.gap;
    const double row = std::min(height / 2, static_cast<double>(style.title_text + 4));
    const double top = inset + (height - 2 * row) / 2;
    const double info_width = context.width - inset - info_x;
    AddCardText(&result, context, inset, inset, day_width, height, day,
                style.primary_text, 650, ThemeText(context), "center");
    AddCardText(&result, context, info_x, top, info_width, row, week,
                style.title_text, 600, ThemeText(context));
    AddCardText(&result, context, info_x, top + row, info_width, row, month,
                style.detail_text, 500, ThemeMuted(context));
  } else {
    const bool show_month = height >= 80;
    const double month_height = show_month ? style.detail_text + 4.0 : 0.0;
    const double week_height = std::min(height * 0.34, static_cast<double>(style.title_text + 4));
    const double day_height = height - month_height - week_height;
    if (show_month) {
      AddCardText(&result, context, inset, inset, width, month_height, month,
                  style.detail_text, 500, ThemeMuted(context), "center");
    }
    AddCardText(&result, context, inset, inset + month_height, width, day_height, day,
                style.primary_text, 650, ThemeText(context), "center");
    AddCardText(&result, context, inset, inset + height - week_height, width, week_height,
                width < 53 ? i18n::WeekdayShort(weekday) : week,
                style.title_text, 550, ThemeMuted(context), "center");
  }
  result.next_update_ms = std::max<int64_t>(
      1000, calendar::MillisecondsUntilNextLocalMidnight(context.now_ms));
  return result;
}

// ---- 模拟时钟 ----
BuildResult BuildAnalogClock(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const Settings settings(*context.widget);
  const bool show_numbers = !settings.GetBool("hide_numbers", false);
  const bool show_second = !settings.GetBool("hide_second_hand", false);
  const std::tm local = LocalNow(context.now_ms);
  const double cx = context.width / 2.0;
  const double cy = context.height / 2.0;
  const double radius = std::min(context.width, context.height) * 0.41;
  const double scale = std::min(1.0, radius / 90.0);
  const scene::Color face = RGBA(0xFFFFFF12);
  AddCircle(&result.scene, cx, cy, radius, face);
  if (context.columns >= 2 && context.rows >= 2) {
    for (int i = 0; i < 12; ++i) {
      const double angle = AngleFor(i, 12.0);
      const double outer = radius * 0.94;
      const double inner = radius * (i % 3 == 0 ? 0.83 : 0.88);
      AddLine(&result.scene, cx + std::cos(angle) * inner, cy + std::sin(angle) * inner,
              cx + std::cos(angle) * outer, cy + std::sin(angle) * outer,
              (i % 3 == 0 ? 2.2 : 1.2) * scale, ThemeMuted(context));
      if (show_numbers) {
        const double box = radius * 0.32;
        const double dx = std::cos(angle) * radius * 0.67;
        const double dy = std::sin(angle) * radius * 0.67;
        AddText(&result.scene, cx + dx - box / 2, cy + dy - box / 2, box, box,
                std::to_string(i == 0 ? 12 : i), std::max(7.0, radius * 0.205), 600,
                ThemeText(context), "center", false);
      }
    }
  }
  const double hour = local.tm_hour % 12 + local.tm_min / 60.0;
  const double minute = local.tm_min + (show_second ? local.tm_sec / 60.0 : 0);
  const double second = local.tm_sec;
  const auto hand = [&](double angle, double length, double width, const scene::Color& color) {
    AddLine(&result.scene, cx, cy, cx + std::cos(angle) * length, cy + std::sin(angle) * length,
            width, color);
  };
  hand(AngleFor(hour, 12.0), radius * 0.5, 3.4 * scale, ThemeText(context));
  hand(AngleFor(minute, 60.0), radius * 0.7, 2.4 * scale, ThemeText(context));
  if (show_second) {
    hand(AngleFor(second, 60.0), radius * 0.78, 1.2 * scale, ThemeAccent(context));
  }
  AddCircle(&result.scene, cx, cy, std::max(2.0, 3.0 * scale), ThemeAccent(context));
  if (context.columns >= 4 && context.rows >= 4) {
    AddText(&result.scene, cx - 40, cy + radius * 0.35, 80, 20,
            ClockShort(local, false), 12 * std::max(1.0, scale * 1.2), 400,
            ThemeMuted(context), "center");
  }
  const int64_t period = show_second ? 1000 : 60000;
  result.next_update_ms = period - context.now_ms % period;
  return result;
}

// ---- 日程 ----
struct Event {
  std::string date;
  std::string start;
  std::string end;
  std::string title;
};

BuildResult BuildSchedule(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const std::tm local = LocalNow(context.now_ms);
  const std::string today = DateIso(local);
  std::vector<Event> events;
  const cJSON* root = nullptr;
  json::Document document;
  std::string error;
  if (json::Document::Parse(context.widget->settings_json, json::Limits{}, &document, &error)) {
    root = document.root();
  }
  const cJSON* array = root ? cJSON_GetObjectItemCaseSensitive(root, "events") : nullptr;
  if (array && cJSON_IsArray(array)) {
    const int count = std::min(cJSON_GetArraySize(array), 64);
    for (int i = 0; i < count; ++i) {
      const cJSON* item = cJSON_GetArrayItem(array, i);
      const cJSON* date = item ? cJSON_GetObjectItemCaseSensitive(item, "date") : nullptr;
      const cJSON* start = item ? cJSON_GetObjectItemCaseSensitive(item, "start") : nullptr;
      const cJSON* end = item ? cJSON_GetObjectItemCaseSensitive(item, "end") : nullptr;
      const cJSON* title = item ? cJSON_GetObjectItemCaseSensitive(item, "title") : nullptr;
      if (!cJSON_IsString(date) || !cJSON_IsString(title)) continue;
      if (!date->valuestring || std::string(date->valuestring) != today) continue;
      Event event;
      event.date = date->valuestring;
      event.start = cJSON_IsString(start) && start->valuestring ? start->valuestring : "";
      event.end = cJSON_IsString(end) && end->valuestring ? end->valuestring : "";
      event.title = title->valuestring ? title->valuestring : "";
      events.push_back(std::move(event));
    }
  }
  std::sort(events.begin(), events.end(),
            [](const Event& a, const Event& b) { return a.start < b.start; });
  const double padding = 10.0;
  const double header = AddHeader(context, &result, i18n::T(i18n::S::kTypeSchedule),
                                  today.substr(5));
  if (events.empty()) {
    AddText(&result.scene, padding, header, context.width - 2 * padding,
            context.height - header - padding, i18n::T(i18n::S::kScheduleEmpty),
            12, 400, ThemeMuted(context), "center");
    AddHit(&result, 0, 0, context.width, context.height, "schedule.manage",
           i18n::T(i18n::S::kTypeSchedule));
    return result;
  }
  const double row_height = std::max(20.0, (context.height - header - padding) /
                                              std::min<double>(static_cast<double>(events.size()),
                                                               6.0));
  const int visible = std::min<int>(static_cast<int>(events.size()),
                                    std::max(1, static_cast<int>((context.height - header - padding) /
                                                                 row_height)));
  for (int i = 0; i < visible; ++i) {
    const Event& event = events[static_cast<size_t>(i)];
    const double y = header + i * row_height;
    AddText(&result.scene, padding, y, 48, row_height, event.start, 10.5, 600,
            ThemeAccent(context), "left", false);
    AddText(&result.scene, padding + 50, y, context.width - padding * 2 - 50, row_height,
            event.title, 11.5, 400, ThemeText(context), "left", false);
    AddLine(&result.scene, padding, y + row_height - 1, context.width - padding,
            y + row_height - 1, 0.6, RGBA(0xFFFFFF18));
  }
  AddHit(&result, 0, 0, context.width, context.height, "schedule.manage",
         i18n::T(i18n::S::kTypeSchedule));
  result.next_update_ms = 60000;
  return result;
}

// ---- 秒表 ----
struct StopwatchState {
  bool running = false;
  int64_t elapsed = 0;
  int64_t started = 0;
};

StopwatchState ReadStopwatch(const Settings& settings, int64_t now) {
  StopwatchState state;
  state.running = settings.GetBool("running", false);
  state.elapsed = static_cast<int64_t>(settings.GetNumber("elapsed_ms", 0, 0, 864000000.0));
  state.started = static_cast<int64_t>(settings.GetNumber("started_ms", 0, 0, 4102444800000.0));
  if (state.running && state.started > 0 && now > state.started) {
    state.elapsed += now - state.started;
  }
  return state;
}

BuildResult BuildStopwatch(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const Settings settings(*context.widget);
  const StopwatchState state = ReadStopwatch(settings, context.now_ms);
  const double padding = 10.0;
  const double text_height = context.rows == 1 ? context.height * 0.5 : context.height * 0.42;
  AddText(&result.scene, padding, padding, context.width - 2 * padding, text_height,
          DurationText(state.elapsed), std::min(context.width * 0.16, text_height * 0.62),
          600, ThemeText(context), "center");
  const double button_y = context.height - padding - 30;
  const double button_width = (context.width - padding * 2 - 8) / 2.0;
  const std::string toggle = state.running ? i18n::T(i18n::S::kAiStop)
                                           : i18n::T(i18n::S::kStopwatchStart);
  AddRoundRect(&result.scene, padding, button_y, button_width, 28, 8,
               state.running ? RGBA(0xE0555518) : RGBA(0x3B82F630));
  AddText(&result.scene, padding, button_y + 5, button_width, 20, toggle, 11, 600,
          ThemeText(context), "center");
  AddHit(&result, padding, button_y, button_width, 28,
         state.running ? "stopwatch.pause" : "stopwatch.start", toggle);
  AddRoundRect(&result.scene, padding + button_width + 8, button_y, button_width, 28, 8,
               RGBA(0xFFFFFF14));
  AddText(&result.scene, padding + button_width + 8, button_y + 5, button_width, 20,
          i18n::T(i18n::S::kStopwatchReset), 11, 400, ThemeText(context), "center");
  AddHit(&result, padding + button_width + 8, button_y, button_width, 28, "stopwatch.reset",
         i18n::T(i18n::S::kStopwatchReset));
  if (context.rows >= 2 && state.elapsed > 0) {
    AddText(&result.scene, padding, text_height + 8, context.width - 2 * padding, 16,
            i18n::T(i18n::S::kStopwatchHint), 10, 400, ThemeMuted(context), "center");
  }
  result.next_update_ms = state.running ? 100 : 0;
  return result;
}

}  // namespace

BuildResult BuildTimeWidgets(const UiContext& context) {
  if (!context.widget) return BuildResult{};
  switch (context.widget->type) {
    case config::WidgetType::kDate: return BuildDate(context);
    case config::WidgetType::kAnalogClock: return BuildAnalogClock(context);
    case config::WidgetType::kSchedule: return BuildSchedule(context);
    case config::WidgetType::kStopwatch: return BuildStopwatch(context);
    default: return BuildResult{};
  }
}

int64_t PomodoroDurationMs(const config::Widget& widget, const std::string& phase) {
  const int minutes = phase == "short" ? widget.pomodoro_short_minutes
                                       : (phase == "long" ? widget.pomodoro_long_minutes
                                                          : widget.pomodoro_focus_minutes);
  return std::max(1, minutes) * static_cast<int64_t>(60000);
}

// 功能：截止时间到达时只结束当前阶段，睡眠或隐藏后的调用也不会补算多轮。
bool AdvancePomodoro(config::Widget& widget, int64_t now) {
  if (widget.type != config::WidgetType::kPomodoro || !widget.pomodoro_running ||
      widget.pomodoro_deadline_unix_ms <= 0 || now < widget.pomodoro_deadline_unix_ms) return false;
  const std::string finished_phase = widget.pomodoro_phase;
  if (finished_phase == "focus") {
    widget.pomodoro_completed_rounds = std::min(1000000, widget.pomodoro_completed_rounds + 1);
    const int interval = std::max(2, widget.pomodoro_rounds_before_long);
    widget.pomodoro_phase =
        (widget.pomodoro_completed_rounds % interval == 0) ? "long" : "short";
  } else {
    widget.pomodoro_phase = "focus";
  }
  const int64_t duration = PomodoroDurationMs(widget, widget.pomodoro_phase);
  widget.pomodoro_remaining_ms = duration;
  widget.pomodoro_running = widget.pomodoro_auto_start;
  widget.pomodoro_deadline_unix_ms =
      widget.pomodoro_running ? now + duration : 0;
  widget.pomodoro_notified_phase = finished_phase + ":" +
                                   std::to_string(widget.pomodoro_completed_rounds);
  return true;
}

bool ChangePomodoro(config::Widget& widget, const std::string& action,
                    int64_t now, std::string* error) {
  if (action == "toggle") {
    if (widget.pomodoro_running) {
      const int64_t remaining = std::max<int64_t>(
          0, widget.pomodoro_deadline_unix_ms - now);
      widget.pomodoro_remaining_ms = remaining > 0 ? remaining
                                                   : PomodoroDurationMs(widget, widget.pomodoro_phase);
      widget.pomodoro_running = false;
      widget.pomodoro_deadline_unix_ms = 0;
    } else {
      const int64_t remaining =
          widget.pomodoro_remaining_ms > 0 ? widget.pomodoro_remaining_ms
                                           : PomodoroDurationMs(widget, widget.pomodoro_phase);
      widget.pomodoro_remaining_ms = remaining;
      widget.pomodoro_deadline_unix_ms = now + remaining;
      widget.pomodoro_running = true;
    }
  } else if (action == "skip") {
    const int interval = std::max(2, widget.pomodoro_rounds_before_long);
    if (widget.pomodoro_phase == "focus") {
      widget.pomodoro_phase =
          ((widget.pomodoro_completed_rounds + 1) % interval == 0) ? "long" : "short";
    } else {
      widget.pomodoro_phase = "focus";
    }
    const int64_t duration = PomodoroDurationMs(widget, widget.pomodoro_phase);
    widget.pomodoro_remaining_ms = duration;
    widget.pomodoro_running = widget.pomodoro_auto_start;
    widget.pomodoro_deadline_unix_ms = widget.pomodoro_running ? now + duration : 0;
    widget.pomodoro_notified_phase.clear();
  } else if (action == "reset") {
    widget.pomodoro_phase = "focus";
    widget.pomodoro_completed_rounds = 0;
    widget.pomodoro_running = false;
    widget.pomodoro_deadline_unix_ms = 0;
    widget.pomodoro_remaining_ms = PomodoroDurationMs(widget, "focus");
    widget.pomodoro_notified_phase.clear();
  } else {
    if (error) *error = "unknown pomodoro action";
    return false;
  }
  return true;
}

bool ApplyTimeAction(config::Widget* widget, const std::string& action, std::string* error) {
  if (!widget) return false;
  if (widget->type != config::WidgetType::kStopwatch) return false;
  if (action != "stopwatch.start" && action != "stopwatch.pause" &&
      action != "stopwatch.reset" && action != "stopwatch.lap") {
    return false;
  }
  json::Document document;
  std::string parse_error;
  const std::string input = widget->settings_json.empty() ? "{}" : widget->settings_json;
  if (!json::Document::Parse(input, json::Limits{}, &document, &parse_error) ||
      !document.root() || !cJSON_IsObject(document.root())) {
    if (error) *error = parse_error;
    return false;
  }
  cJSON* root = document.root();
  const int64_t now = NowMs();
  const cJSON* running_item = cJSON_GetObjectItemCaseSensitive(root, "running");
  bool running = running_item && cJSON_IsTrue(running_item);
  double elapsed_number = 0;
  if (const cJSON* item = cJSON_GetObjectItemCaseSensitive(root, "elapsed_ms");
      item && cJSON_IsNumber(item)) {
    elapsed_number = item->valuedouble;
  }
  double started_number = 0;
  if (const cJSON* item = cJSON_GetObjectItemCaseSensitive(root, "started_ms");
      item && cJSON_IsNumber(item)) {
    started_number = item->valuedouble;
  }
  int64_t elapsed = static_cast<int64_t>(std::max(0.0, elapsed_number));
  const int64_t started = static_cast<int64_t>(std::max(0.0, started_number));
  if (running && started > 0 && now > started) elapsed += now - started;
  if (action == "stopwatch.start") {
    if (running) return false;
    running = true;
    started_number = static_cast<double>(now);
  } else if (action == "stopwatch.pause") {
    if (!running) return false;
    running = false;
    elapsed_number = static_cast<double>(elapsed);
    started_number = 0;
  } else if (action == "stopwatch.reset") {
    running = false;
    elapsed_number = 0;
    started_number = 0;
    cJSON_DeleteItemFromObjectCaseSensitive(root, "laps");
  } else if (action == "stopwatch.lap") {
    if (!running) return false;
    cJSON* laps = cJSON_GetObjectItemCaseSensitive(root, "laps");
    if (!laps || !cJSON_IsArray(laps)) {
      cJSON_DeleteItemFromObjectCaseSensitive(root, "laps");
      laps = cJSON_AddArrayToObject(root, "laps");
    }
    if (cJSON_GetArraySize(laps) >= 50) cJSON_DeleteItemFromArray(laps, 0);
    cJSON_AddItemToArray(laps, cJSON_CreateNumber(static_cast<double>(elapsed)));
  }
  cJSON_DeleteItemFromObjectCaseSensitive(root, "running");
  cJSON_AddBoolToObject(root, "running", running);
  cJSON_DeleteItemFromObjectCaseSensitive(root, "elapsed_ms");
  cJSON_AddNumberToObject(root, "elapsed_ms", elapsed_number);
  cJSON_DeleteItemFromObjectCaseSensitive(root, "started_ms");
  cJSON_AddNumberToObject(root, "started_ms", started_number);
  widget->settings_json = json::PrintUnformatted(root);
  return true;
}

}  // namespace dw::widget
