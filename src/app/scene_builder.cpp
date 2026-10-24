#include "app/scene_builder.h"

#include "app/widget_metrics.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <map>
#include <vector>

#include "common/strings.h"
#include "common/time_util.h"
#include "i18n/localization.h"
#include "widget/registry.h"
#include "widget/widget_ui.h"

namespace dw::app {
namespace {

using calendar::Date;
using content::Note;
using content::Store;
using content::Task;
using content::TaskList;
using i18n::S;
using i18n::T;

constexpr double kEpsilon = 0.01;

scene::Color ToScene(const config::Color& color, double alpha_scale = 1.0) {
  scene::Color result;
  result.r = color.r;
  result.g = color.g;
  result.b = color.b;
  result.a = static_cast<float>(std::clamp(color.a * alpha_scale, 0.0, 1.0));
  return result;
}

config::Color ThemeColor(const config::Theme& theme, const std::string& name,
                         const char* fallback) {
  if (name == "surface") return theme.surface;
  if (name == "text") return theme.text;
  if (name == "accent") return theme.accent;
  if (name == "muted") return theme.muted;
  config::Color color;
  if (std::string(fallback) == "surface") color = theme.surface;
  else if (std::string(fallback) == "muted") color = theme.muted;
  else if (std::string(fallback) == "accent") color = theme.accent;
  else color = theme.text;
  return color;
}

config::Color ParseHexOr(const std::string& text, const config::Color& fallback) {
  config::Color color;
  if (!text.empty() && config::ParseColorHex(text, &color)) return color;
  return fallback;
}

scene::Color PanelColor(const config::Widget& widget, const config::Theme& theme) {
  config::Color base = ParseHexOr(widget.background_color, theme.surface);
  const double opacity = widget.background_opacity >= 0 ? widget.background_opacity : 1.0;
  return ToScene(base, opacity);
}

scene::Color PrimaryText(const config::Widget& widget, const config::Theme& theme) {
  config::Color base = ParseHexOr(widget.text_color, ThemeColor(theme, widget.color, "text"));
  return ToScene(base, widget.text_opacity);
}

scene::Color MutedText(const config::Widget& widget, const config::Theme& theme) {
  if (!widget.text_color.empty()) {
    config::Color base = ParseHexOr(widget.text_color, theme.muted);
    return ToScene(base, widget.text_opacity * 0.72);
  }
  return ToScene(theme.muted, 0.95);
}

scene::Color Accent(const config::Theme& theme) { return ToScene(theme.accent); }

void AddText(scene::Scene* output, double x, double y, double width, double height,
             const std::string& text, double font_size, int weight, const char* align,
             const scene::Color& color, const std::string& family, bool wrap = true) {
  if (width <= 0 || height <= 0 || text.empty()) return;
  scene::Command command;
  command.op = scene::Op::kText;
  command.x = x;
  command.y = y;
  command.width = width;
  command.height = height;
  command.text = text;
  command.font_family = family;
  command.font_size = font_size;
  command.font_weight = weight;
  command.align = align;
  command.color = color;
  command.wrap = wrap;
  output->commands.push_back(std::move(command));
}

void AddRoundRect(scene::Scene* output, double x, double y, double width, double height,
                  double radius, const scene::Color& color) {
  if (width <= 0 || height <= 0) return;
  scene::Command command;
  command.op = scene::Op::kRoundRect;
  command.x = x;
  command.y = y;
  command.width = width;
  command.height = height;
  command.radius = radius;
  command.color = color;
  output->commands.push_back(std::move(command));
}

void AddCircle(scene::Scene* output, double center_x, double center_y, double radius,
               const scene::Color& color) {
  if (radius <= 0) return;
  scene::Command command;
  command.op = scene::Op::kCircle;
  command.center_x = center_x;
  command.center_y = center_y;
  command.radius = radius;
  command.color = color;
  output->commands.push_back(std::move(command));
}

std::string ClockTimeText(const config::Widget& widget) {
  std::string format = widget.clock_format.empty() ? "%H:%M:%S" : widget.clock_format;
  if (!widget.clock_show_seconds) {
    const size_t position = format.find("%S");
    if (position != std::string::npos) format.erase(position, 2);
    while (!format.empty() && format.back() == ':') format.pop_back();
  }
  if (!widget.clock_24h) {
    const size_t position = format.find("%H");
    if (position != std::string::npos) format.replace(position, 2, "%I");
    if (format.find("%p") == std::string::npos) format += " %p";
  }
  if (format.empty()) format = "%H:%M";
  const std::wstring wide_format = Utf8ToUtf16(format);
  wchar_t buffer[256] = {};
  const std::time_t now = std::time(nullptr);
  std::tm local{};
  if (localtime_s(&local, &now) != 0) return "--:--";
  const size_t written = wcsftime(buffer, 255, wide_format.c_str(), &local);
  if (written == 0) return "--:--";
  return Utf16ToUtf8(std::wstring(buffer, written));
}

std::string ClockDateText(const config::Widget& widget) {
  const std::time_t now = std::time(nullptr);
  std::tm local{};
  if (localtime_s(&local, &now) != 0) return {};
  const int year = local.tm_year + 1900;
  const int month = local.tm_mon + 1;
  const int day = local.tm_mday;
  std::string text;
  if (widget.clock_show_date) text = i18n::LongDate(year, month, day);
  if (widget.clock_show_weekday) {
    if (!text.empty()) text += " ";
    text += i18n::WeekdayLong((local.tm_wday + 6) % 7);
  }
  return text;
}

std::string UptimeText(double seconds) {
  const int64_t total = static_cast<int64_t>(std::max(0.0, seconds));
  const int64_t days = total / 86400;
  const int64_t hours = (total % 86400) / 3600;
  const int64_t minutes = (total % 3600) / 60;
  if (days > 0) return Format("%lldd %02lldh", static_cast<long long>(days),
                              static_cast<long long>(hours));
  return Format("%02lld:%02lld", static_cast<long long>(hours),
                static_cast<long long>(minutes));
}

struct Frame {
  double width = 0;
  double height = 0;
  double padding = 12;
  double radius = 10;
  std::string family;
  double base = 14;
  // 尺寸档位决定信息密度与正文最低字号；逐帧绘制只读该结果。
  widget_layout::SizeTier tier = widget_layout::SizeTier::kMedium;
};

Frame MakeFrame(const config::Widget& widget, const config::Theme& theme) {
  Frame frame;
  frame.width = widget.width;
  frame.height = widget.height;
  frame.padding = widget.padding >= 0 ? widget.padding : theme.padding;
  frame.radius = widget.panel_radius >= 0 ? widget.panel_radius : theme.corner_radius;
  frame.family = widget.font_family.empty() ? theme.font_family : widget.font_family;
  if (frame.family.empty()) frame.family = "Microsoft YaHei UI";
  frame.tier = widget_layout::TierFor(widget.width, widget.height);
  const double requested = widget.font_size > 0 ? widget.font_size : theme.font_size;
  frame.base = widget_layout::ClampBodyFont(requested, frame.tier);
  return frame;
}

std::string AlignName(config::TextAlign align) {
  if (align == config::TextAlign::kCenter) return "center";
  if (align == config::TextAlign::kRight) return "right";
  return "left";
}

std::string AlignNameForClock(config::TextAlign align) {
  if (align == config::TextAlign::kLeft) return "left";
  if (align == config::TextAlign::kRight) return "right";
  return "center";
}

std::string TodayString() {
  return calendar::FormatDate(calendar::TodayLocal());
}

std::string DueLabel(const Task& task, const std::string& today) {
  if (task.done) return T(S::kTodoDone);
  if (task.due_date.empty()) return {};
  if (task.due_date == today) return T(S::kTodoToday);
  if (task.due_date < today) return T(S::kTodoOverdue);
  Date date;
  if (!calendar::ParseDate(task.due_date, &date)) return task.due_date;
  return Format("%02d-%02d", date.month, date.day);
}

scene::Color DueColor(const Task& task, const std::string& today, const config::Theme& theme) {
  if (task.done) return ToScene(theme.muted, 0.75);
  if (!task.due_date.empty() && task.due_date < today) {
    return scene::Color{0.96f, 0.45f, 0.42f, 1.0f};
  }
  if (!task.due_date.empty() && task.due_date == today) {
    return ToScene(theme.accent);
  }
  return ToScene(theme.muted, 0.95);
}

// ---------------------------------------------------------------------------
// Note

struct NoteLayout {
  double header_height = 30;
  double body_top = 0;
  double chip_x = 0;
  double chip_y = 0;
  double chip_w = 54;
  double chip_h = 22;
};

NoteLayout MakeNoteLayout(const Frame& frame) {
  NoteLayout layout;
  layout.header_height = std::clamp(frame.base + 14, 26.0, 40.0);
  layout.chip_w = std::clamp(frame.base * 3.4, 44.0, 68.0);
  layout.chip_h = std::clamp(frame.base + 6, 20.0, 26.0);
  layout.chip_x = frame.width - frame.padding - layout.chip_w;
  layout.chip_y = frame.padding + (layout.header_height - layout.chip_h) / 2;
  layout.body_top = frame.padding + layout.header_height + 6;
  return layout;
}

void BuildNote(scene::Scene* output, const SceneContext& context, const Frame& frame) {
  const config::Widget& widget = *context.widget;
  const Store& store = *context.content;
  const Note* note = store.FindNote(widget.note_id);
  const NoteLayout layout = MakeNoteLayout(frame);
  const std::string title = note && !note->title.empty()
                                ? note->title
                                : DefaultWidgetName(widget);
  AddText(output, frame.padding, frame.padding,
          std::max(10.0, layout.chip_x - frame.padding - 8), layout.header_height, title,
          std::min(frame.base + 1, 18.0), 600, "left", PrimaryText(widget, *context.theme),
          frame.family, false);
  AddRoundRect(output, layout.chip_x, layout.chip_y, layout.chip_w, layout.chip_h, 6,
               ToScene(context.theme->accent, 0.18));
  AddText(output, layout.chip_x, layout.chip_y, layout.chip_w, layout.chip_h,
          T(S::kBtnEdit), std::min(frame.base - 1, 12.0), 600, "center", Accent(*context.theme),
          frame.family, false);
  const double body_height = frame.height - layout.body_top - frame.padding;
  if (!note) {
    AddText(output, frame.padding, layout.body_top, frame.width - frame.padding * 2,
            body_height, i18n::F(S::kErrNoteMissing, widget.note_id), frame.base, 400,
            "left", MutedText(widget, *context.theme), frame.family);
    return;
  }
  if (note->body.empty()) {
    AddText(output, frame.padding, layout.body_top, frame.width - frame.padding * 2,
            body_height, T(S::kPropNotePreviewEmpty), frame.base, 400, "left",
            MutedText(widget, *context.theme), frame.family);
  } else {
    AddText(output, frame.padding, layout.body_top, frame.width - frame.padding * 2,
            body_height, note->body, frame.base, 400, "left",
            PrimaryText(widget, *context.theme), frame.family);
  }
  if (widget.content_readonly && body_height > 28) {
    AddText(output, frame.padding, frame.height - frame.padding - 14,
            frame.width - frame.padding * 2, 14, T(S::kPropNoteReadOnly), 10, 400, "right",
            MutedText(widget, *context.theme), frame.family, false);
  }
}

// ---------------------------------------------------------------------------
// Todo

struct TodoLayout {
  double header = 30;
  double add_w = 24;
  double add_h = 22;
  double add_x = 0;
  double add_y = 0;
  double details_w = 44;
  double details_h = 22;
  double details_x = 0;
  double details_y = 0;
  double filter_h = 20;
  double filter_w = 96;
  double filter_x = 0;
  double filter_y = 0;
  double rows_top = 0;
  double rows_bottom = 0;
  double row_height = 24;
  std::vector<const Task*> tasks;
};

TodoLayout MakeTodoLayout(const SceneContext& context, const Frame& frame) {
  TodoLayout layout;
  const config::Widget& widget = *context.widget;
  const Store& store = *context.content;
  const TaskList* list = store.FindList(widget.list_id);
  if (!list) list = store.DefaultList();
  const std::string list_id = list ? list->id : std::string();
  layout.tasks = store.TasksForList(list_id, !widget.hide_done);
  layout.header = std::clamp(frame.base + 12, 26.0, 36.0);
  layout.add_w = std::clamp(frame.base + 10, 22.0, 28.0);
  layout.add_h = std::clamp(frame.base + 8, 20.0, 26.0);
  layout.add_x = frame.width - frame.padding - layout.add_w;
  layout.add_y = frame.padding + (layout.header - layout.add_h) / 2;
  layout.details_h = layout.add_h;
  layout.details_w = std::clamp(frame.base * 3.2, 38.0, 52.0);
  layout.details_x = layout.add_x - layout.details_w - 4;
  layout.details_y = layout.add_y;
  layout.filter_h = 18;
  layout.filter_w = std::clamp(frame.base * 7.0, 76.0, 112.0);
  layout.filter_x = frame.width - frame.padding - layout.filter_w;
  layout.filter_y = frame.height - frame.padding - layout.filter_h;
  layout.rows_top = frame.padding + layout.header + 2;
  layout.rows_bottom = layout.filter_y - 2;
  layout.row_height = std::clamp(frame.base + 10, 20.0, 30.0);
  return layout;
}

void BuildTodo(scene::Scene* output, const SceneContext& context, const Frame& frame) {
  const config::Widget& widget = *context.widget;
  const Store& store = *context.content;
  const TaskList* list = store.FindList(widget.list_id);
  if (!list) list = store.DefaultList();
  const TodoLayout layout = MakeTodoLayout(context, frame);
  const std::string list_name = list ? list->name : T(S::kTodoNoLists);
  AddText(output, frame.padding, frame.padding,
          std::max(10.0, layout.details_x - frame.padding - 6), layout.header, list_name,
          std::min(frame.base + 1, 17.0), 600, "left", PrimaryText(widget, *context.theme),
          frame.family, false);
  // 详情是独立命中区，不依赖点击标题的隐式行为。
  AddText(output, layout.details_x, layout.details_y, layout.details_w, layout.details_h,
          T(S::kTodoDetails), std::min(frame.base - 1, 12.0), 500, "center",
          MutedText(widget, *context.theme), frame.family, false);
  AddCircle(output, layout.add_x + layout.add_w / 2, layout.add_y + layout.add_h / 2,
            layout.add_h / 2, ToScene(context.theme->accent, 0.22));
  AddText(output, layout.add_x, layout.add_y, layout.add_w, layout.add_h, "+",
          std::min(frame.base + 5, 19.0), 600, "center", Accent(*context.theme), frame.family,
          false);

  if (layout.tasks.empty()) {
    const std::string empty = list ? T(S::kTodoEmpty) : T(S::kTodoNoLists);
    AddText(output, frame.padding, layout.rows_top, frame.width - frame.padding * 2,
            std::max(20.0, layout.rows_bottom - layout.rows_top), empty, frame.base, 400,
            "left", MutedText(widget, *context.theme), frame.family);
  }
  const std::string today = TodayString();
  int visible = 0;
  for (size_t i = 0; i < layout.tasks.size(); ++i) {
    const double y = layout.rows_top + layout.row_height * static_cast<double>(i);
    if (y + layout.row_height > layout.rows_bottom + kEpsilon) break;
    ++visible;
    const Task& task = *layout.tasks[i];
    const double box = std::min(14.0, layout.row_height - 6);
    const double box_x = frame.padding + 1;
    const double box_y = y + (layout.row_height - box) / 2;
    if (task.done) {
      AddRoundRect(output, box_x, box_y, box, box, 3, ToScene(context.theme->accent, 0.9));
      AddText(output, box_x, box_y, box, box, "v", box * 0.75, 600, "center",
              scene::Color{0.08f, 0.10f, 0.13f, 1.0f}, frame.family, false);
    } else {
      AddRoundRect(output, box_x, box_y, box, box, 3, ToScene(context.theme->muted, 0.9));
      AddRoundRect(output, box_x + 1, box_y + 1, box - 2, box - 2, 2,
                   ToScene(context.theme->surface, 1.0));
    }
    const std::string due = DueLabel(task, today);
    const double due_width = due.empty() ? 0.0 : std::clamp(frame.base * 4.4, 46.0, 66.0);
    const double sort_width = 14;
    const double sort_x = frame.width - frame.padding - sort_width;
    AddText(output, box_x + box + 6, y,
            std::max(10.0, sort_x - (box_x + box + 6) - due_width - 10),
            layout.row_height, task.title, frame.base - 1, task.done ? 400 : 500, "left",
            task.done ? MutedText(widget, *context.theme) : PrimaryText(widget, *context.theme),
            frame.family, false);
    if (!due.empty()) {
      AddText(output, sort_x - due_width - 4, y, due_width, layout.row_height, due, 10, 500,
              "right", DueColor(task, today, *context.theme), frame.family, false);
    }
    AddText(output, sort_x, y, sort_width, layout.row_height, "↕", 10, 500, "center",
            MutedText(widget, *context.theme), frame.family, false);
  }
  if (visible < static_cast<int>(layout.tasks.size()) && layout.rows_bottom > layout.rows_top) {
    AddText(output, frame.padding, layout.rows_bottom - 14,
            layout.filter_x - frame.padding - 6, 14,
            i18n::F(S::kTodoMore, std::to_string(layout.tasks.size() - visible)), 10, 400,
            "left", MutedText(widget, *context.theme), frame.family, false);
  }
  const std::vector<const Task*> all_tasks =
      store.TasksForList(list ? list->id : std::string(), true);
  bool any_done = false;
  for (const Task* task : all_tasks) {
    if (task->done) {
      any_done = true;
      break;
    }
  }
  if (any_done && layout.filter_y > layout.rows_top) {
    AddText(output, layout.filter_x, layout.filter_y, layout.filter_w, layout.filter_h,
            widget.hide_done ? T(S::kTodoShowDone) : T(S::kTodoHideDone), 10, 500, "right",
            MutedText(widget, *context.theme), frame.family, false);
  }
}

// ---------------------------------------------------------------------------
// Calendar

struct CalendarLayout {
  double header = 28;
  double week_header = 20;
  double grid_top = 0;
  double grid_left = 0;
  double cell_w = 0;
  double cell_h = 0;
  double detail_top = 0;
  double add_w = 82;
  double add_h = 22;
  double add_x = 0;
  double add_y = 0;
  double prev_x = 0;
  double next_x = 0;
  double today_x = 0;
  double today_w = 46;
  double nav_w = 24;
  std::vector<const Task*> detail_tasks;
};

CalendarLayout MakeCalendarLayout(const SceneContext& context, const Frame& frame) {
  CalendarLayout layout;
  const Store& store = *context.content;
  const Date today = calendar::TodayLocal();
  const Date selected = context.calendar.selected.valid() ? context.calendar.selected : today;
  const double available = frame.height - frame.padding * 2 - layout.header -
                           layout.week_header - layout.add_h - 18;
  layout.cell_w = (frame.width - frame.padding * 2) / 7.0;
  layout.cell_h = std::clamp(available / 6.0, 18.0, 34.0);
  layout.grid_top = frame.padding + layout.header + layout.week_header;
  layout.grid_left = frame.padding;
  layout.detail_top = layout.grid_top + layout.cell_h * 6.0 + 2;
  layout.add_x = frame.width - frame.padding - layout.add_w;
  layout.add_y = frame.height - frame.padding - layout.add_h;
  layout.prev_x = frame.padding;
  layout.next_x = frame.padding + layout.nav_w + 2;
  layout.today_x = frame.width - frame.padding - layout.today_w;
  const std::string date = calendar::FormatDate(selected);
  layout.detail_tasks = store.OpenTasksForDate(date);
  return layout;
}

void BuildCalendar(scene::Scene* output, const SceneContext& context, const Frame& frame) {
  const config::Widget& widget = *context.widget;
  const Store& store = *context.content;
  calendar::WeekStart week_start =
      context.settings ? context.settings->week_start : calendar::WeekStart::kMonday;
  const Date today = calendar::TodayLocal();
  Date selected = context.calendar.selected.valid() ? context.calendar.selected : today;
  const int year = context.calendar.year > 0 ? context.calendar.year : today.year;
  const int month = context.calendar.month >= 1 ? context.calendar.month : today.month;
  const CalendarLayout layout = MakeCalendarLayout(context, frame);
  const calendar::MonthGrid grid =
      calendar::BuildMonthGrid(year, month, week_start, today, selected,
                               store.OpenCountsByDate());

  // Header: previous / month title / next / today.
  AddText(output, layout.prev_x, frame.padding, layout.nav_w, layout.header, "<", 16, 500,
          "center", MutedText(widget, *context.theme), frame.family, false);
  AddText(output, layout.next_x, frame.padding, layout.nav_w, layout.header, ">", 16, 500,
          "center", MutedText(widget, *context.theme), frame.family, false);
  AddText(output, layout.next_x + layout.nav_w, frame.padding,
          std::max(10.0, layout.today_x - (layout.next_x + layout.nav_w) - 4), layout.header,
          i18n::MonthTitle(year, month), std::min(frame.base + 2, 17.0), 600, "center",
          PrimaryText(widget, *context.theme), frame.family, false);
  AddRoundRect(output, layout.today_x, frame.padding + 4, layout.today_w,
               layout.header - 8, 6, ToScene(context.theme->accent, 0.16));
  AddText(output, layout.today_x, frame.padding + 4, layout.today_w, layout.header - 8,
          T(S::kCalToday), 10, 600, "center", Accent(*context.theme), frame.family, false);

  // Weekday header.
  for (int i = 0; i < 7; ++i) {
    const int monday_index =
        week_start == calendar::WeekStart::kMonday ? i : (i + 6) % 7;
    AddText(output, layout.grid_left + layout.cell_w * i, frame.padding + layout.header,
            layout.cell_w, layout.week_header, i18n::WeekdayShort(monday_index), 10, 500,
            "center", MutedText(widget, *context.theme), frame.family, false);
  }

  // Date cells.
  for (int index = 0; index < 42; ++index) {
    const calendar::MonthCell& cell = grid.cells[static_cast<size_t>(index)];
    const int column = index % 7;
    const int row = index / 7;
    const double x = layout.grid_left + layout.cell_w * column;
    const double y = layout.grid_top + layout.cell_h * row;
    const scene::Color number_color =
        cell.in_month ? PrimaryText(widget, *context.theme)
                      : ToScene(context.theme->muted, 0.55);
    if (cell.is_selected) {
      AddRoundRect(output, x + 2, y + 1, layout.cell_w - 4, layout.cell_h - 2, 5,
                   ToScene(context.theme->accent, 0.85));
    } else if (cell.is_today) {
      AddRoundRect(output, x + 2, y + 1, layout.cell_w - 4, layout.cell_h - 2, 5,
                   ToScene(context.theme->accent, 0.16));
    }
    const double number_height = std::max(12.0, layout.cell_h - 8.0);
    AddText(output, x, y + 1, layout.cell_w, number_height,
            std::to_string(cell.date.day), std::clamp(frame.base - 1, 10.0, 14.0),
            cell.is_selected || cell.is_today ? 700 : 400, "center",
            cell.is_selected ? scene::Color{0.06f, 0.08f, 0.11f, 1.0f} : number_color,
            frame.family, false);
    if (cell.open_tasks > 0) {
      AddText(output, x, y + layout.cell_h - 12, layout.cell_w - 4, 12,
              std::to_string(cell.open_tasks), 9, 600, "right", Accent(*context.theme),
              frame.family, false);
    }
  }

  // Selected-date summary and details.
  const std::string selected_date = calendar::FormatDate(selected);
  const int open_count = store.OpenCountForDate(selected_date);
  const std::string summary =
      i18n::F(S::kCalSelected, i18n::LongDate(selected.year, selected.month, selected.day)) +
      " · " + i18n::F(S::kCalOpenCount, std::to_string(open_count));
  AddText(output, frame.padding, layout.detail_top, layout.add_x - frame.padding - 6, 16,
          summary, 10, 500, "left", MutedText(widget, *context.theme), frame.family, false);
  const double detail_row = 18;
  double y = layout.detail_top + 18;
  for (const Task* task : layout.detail_tasks) {
    if (y + detail_row > layout.add_y - 2) break;
    const double box = 10;
    AddRoundRect(output, frame.padding, y + (detail_row - box) / 2, box, box, 2,
                 ToScene(context.theme->muted, 0.9));
    AddText(output, frame.padding + box + 5, y,
            std::max(10.0, layout.add_x - frame.padding - box - 10), detail_row, task->title,
            10, 400, "left", PrimaryText(widget, *context.theme), frame.family, false);
    y += detail_row;
  }
  if (layout.detail_tasks.empty()) {
    AddText(output, frame.padding, layout.detail_top + 18,
            layout.add_x - frame.padding - 6, 18,
            store.lists().empty() ? T(S::kCalNoLists) : T(S::kCalNoTasks), 10, 400, "left",
            MutedText(widget, *context.theme), frame.family, false);
  }
  AddRoundRect(output, layout.add_x, layout.add_y, layout.add_w, layout.add_h, 5,
               ToScene(context.theme->accent, 0.18));
  AddText(output, layout.add_x, layout.add_y, layout.add_w, layout.add_h,
          T(S::kCalAddTask), 10, 600, "center", Accent(*context.theme), frame.family, false);
}

// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// Countdown

struct CountdownLayout {
  double header = 30;
  double time_top = 0;
  double time_height = 0;
  double target_top = 0;
  double hint_top = 0;
};

CountdownLayout MakeCountdownLayout(const Frame& frame) {
  CountdownLayout layout;
  layout.header = std::clamp(frame.base + 12, 26.0, 36.0);
  layout.time_top = frame.padding + layout.header + 4;
  layout.target_top = frame.height - frame.padding - 36;
  layout.hint_top = frame.height - frame.padding - 18;
  layout.time_height = std::max(24.0, layout.target_top - layout.time_top - 4);
  return layout;
}

std::string CountdownTitle(const config::Widget& widget) {
  if (!widget.text.empty()) return widget.text;
  return T(S::kTypeCountdown);
}

void BuildCountdown(scene::Scene* output, const SceneContext& context, const Frame& frame) {
  const config::Widget& widget = *context.widget;
  const CountdownLayout layout = MakeCountdownLayout(frame);
  AddText(output, frame.padding, frame.padding,
          std::max(10.0, frame.width - frame.padding * 2), layout.header, CountdownTitle(widget),
          std::min(frame.base + 1, 18.0), 600, "left", PrimaryText(widget, *context.theme),
          frame.family, false);
  if (widget.countdown_target_unix_ms <= 0) {
    AddText(output, frame.padding, layout.time_top, frame.width - frame.padding * 2,
            layout.time_height, T(S::kCountdownNotSet), std::clamp(frame.base * 1.4, 18.0, 34.0),
            600, "center", MutedText(widget, *context.theme), frame.family, false);
    AddText(output, frame.padding, layout.target_top, frame.width - frame.padding * 2, 20,
            T(S::kCountdownEditHint), std::min(frame.base - 2, 11.0), 400, "center",
            MutedText(widget, *context.theme), frame.family);
    return;
  }
  const int64_t remaining = widget.countdown_target_unix_ms - context.now_unix_ms;
  const std::string big = remaining > 0 ? FormatDurationHms(remaining) : T(S::kCountdownEnded);
  AddText(output, frame.padding, layout.time_top, frame.width - frame.padding * 2,
          layout.time_height, big, std::clamp(frame.base * 1.8, 22.0, 46.0), 600, "center",
          remaining > 0 ? PrimaryText(widget, *context.theme) : MutedText(widget, *context.theme),
          frame.family, false);
  const std::string target = FormatLocalDateTimeMs(widget.countdown_target_unix_ms, false);
  AddText(output, frame.padding, layout.target_top, frame.width - frame.padding * 2, 20,
          i18n::F(S::kCountdownTarget, target), std::min(frame.base - 2, 11.0), 400, "center",
          MutedText(widget, *context.theme), frame.family, false);
  if (remaining <= 0) {
    AddText(output, frame.padding, layout.hint_top, frame.width - frame.padding * 2, 16,
            T(S::kCountdownExpiredHint), 9, 400, "center",
            remaining <= 0 && widget.countdown_reminded_target == widget.countdown_target_unix_ms
                ? Accent(*context.theme)
                : MutedText(widget, *context.theme),
            frame.family, false);
  }
}

// ---------------------------------------------------------------------------
// Pomodoro

struct PomodoroLayout {
  double header = 30;
  double time_top = 0;
  double time_height = 0;
  double rounds_top = 0;
  double button_top = 0;
  double button_height = 28;
  double button_gap = 6;
  double button_width = 0;
};

PomodoroLayout MakePomodoroLayout(const Frame& frame) {
  PomodoroLayout layout;
  layout.header = std::clamp(frame.base + 12, 26.0, 36.0);
  layout.button_height = std::clamp(frame.base + 8, 24.0, 30.0);
  layout.button_top = frame.height - frame.padding - layout.button_height;
  layout.rounds_top = layout.button_top - 22;
  layout.time_top = frame.padding + layout.header + 2;
  layout.time_height = std::max(24.0, layout.rounds_top - layout.time_top - 4);
  layout.button_width = (frame.width - frame.padding * 2 - layout.button_gap * 2) / 3;
  return layout;
}

const char* PomodoroPhaseName(const std::string& phase, i18n::S* id) {
  if (phase == "short") {
    *id = S::kPomodoroShort;
    return "short";
  }
  if (phase == "long") {
    *id = S::kPomodoroLong;
    return "long";
  }
  *id = S::kPomodoroFocus;
  return "focus";
}

int64_t PomodoroPhaseDurationMs(const config::Widget& widget, const std::string& phase) {
  const int minutes = phase == "short" ? widget.pomodoro_short_minutes
                                       : (phase == "long" ? widget.pomodoro_long_minutes
                                                          : widget.pomodoro_focus_minutes);
  return std::max<int64_t>(1, minutes) * 60000;
}

int64_t PomodoroRemainingMs(const config::Widget& widget, int64_t now) {
  if (widget.pomodoro_running && widget.pomodoro_deadline_unix_ms > 0) {
    return std::max<int64_t>(0, widget.pomodoro_deadline_unix_ms - now);
  }
  if (widget.pomodoro_remaining_ms > 0) return widget.pomodoro_remaining_ms;
  return PomodoroPhaseDurationMs(widget, widget.pomodoro_phase);
}

void BuildPomodoro(scene::Scene* output, const SceneContext& context, const Frame& frame) {
  const config::Widget& widget = *context.widget;
  const PomodoroLayout layout = MakePomodoroLayout(frame);
  i18n::S phase_id = S::kPomodoroFocus;
  PomodoroPhaseName(widget.pomodoro_phase, &phase_id);
  AddText(output, frame.padding, frame.padding, frame.width - frame.padding * 2, layout.header,
          T(phase_id), std::min(frame.base + 1, 18.0), 600, "left",
          PrimaryText(widget, *context.theme), frame.family, false);
  const int64_t remaining = PomodoroRemainingMs(widget, context.now_unix_ms);
  AddText(output, frame.padding, layout.time_top, frame.width - frame.padding * 2,
          layout.time_height, FormatDurationHms(remaining),
          std::clamp(frame.base * 1.9, 24.0, 48.0), 600, "center",
          widget.pomodoro_running ? Accent(*context.theme)
                                  : PrimaryText(widget, *context.theme),
          frame.family, false);
  const int round = widget.pomodoro_completed_rounds + 1;
  AddText(output, frame.padding, layout.rounds_top, frame.width - frame.padding * 2, 20,
          i18n::F(S::kPomodoroRounds, std::to_string(round)) + "  ·  " +
              std::to_string(widget.pomodoro_completed_rounds % std::max(2, widget.pomodoro_rounds_before_long)) +
              "/" + std::to_string(std::max(2, widget.pomodoro_rounds_before_long)),
          std::min(frame.base - 2, 11.0), 500, "center", MutedText(widget, *context.theme),
          frame.family, false);
  const S labels[] = {widget.pomodoro_running ? S::kPomodoroPause : S::kPomodoroStart,
                      S::kPomodoroSkip, S::kPomodoroReset};
  for (int i = 0; i < 3; ++i) {
    const double left = frame.padding + i * (layout.button_width + layout.button_gap);
    AddRoundRect(output, left, layout.button_top, layout.button_width, layout.button_height, 6,
                 ToScene(context.theme->accent, i == 0 ? 0.22 : 0.10));
    AddText(output, left, layout.button_top, layout.button_width, layout.button_height,
            T(labels[i]), std::min(frame.base - 2, 11.0), 600, "center",
            i == 0 ? Accent(*context.theme) : MutedText(widget, *context.theme), frame.family,
            false);
  }
}

// ---------------------------------------------------------------------------
// Quick launch

struct LaunchLayout {
  double header = 30;
  int columns = 2;
  double cell_height = 38;
  double cell_gap = 6;
  int visible = 0;
};

LaunchLayout MakeLaunchLayout(const Frame& frame, size_t count) {
  LaunchLayout layout;
  layout.header = std::clamp(frame.base + 12, 26.0, 36.0);
  layout.columns = frame.width >= 280.0 ? 2 : 1;
  layout.cell_height = std::clamp(frame.base * 2.4, 30.0, 44.0);
  const double available = frame.height - frame.padding * 2 - layout.header - 4;
  const double row_height = layout.cell_height + layout.cell_gap;
  const int rows = static_cast<int>(std::max(0.0, available - layout.cell_gap) / row_height);
  layout.visible = std::min(static_cast<int>(count), rows * layout.columns);
  return layout;
}

const wchar_t* LaunchGlyph(const std::string& icon) {
  if (icon == "folder") return L"\uE8B7";
  if (icon == "file") return L"\uE7C3";
  if (icon == "web") return L"\uE774";
  if (icon == "star") return L"\uE734";
  if (icon == "play") return L"\uE768";
  return L"\uE71D";
}

void BuildQuickLaunch(scene::Scene* output, const SceneContext& context, const Frame& frame) {
  const config::Widget& widget = *context.widget;
  const LaunchLayout layout = MakeLaunchLayout(frame, widget.launches.size());
  AddText(output, frame.padding, frame.padding, frame.width - frame.padding * 2, layout.header,
          T(S::kTypeQuickLaunch), std::min(frame.base + 1, 17.0), 600, "left",
          PrimaryText(widget, *context.theme), frame.family, false);
  if (widget.launches.empty()) {
    AddText(output, frame.padding, frame.padding + layout.header + 4,
            frame.width - frame.padding * 2,
            std::max(20.0, frame.height - frame.padding * 2 - layout.header - 4),
            T(S::kLaunchEmpty), frame.base - 1, 400, "left",
            MutedText(widget, *context.theme), frame.family);
    return;
  }
  const double available = frame.width - frame.padding * 2;
  const double cell_width =
      (available - layout.cell_gap * (layout.columns - 1)) / layout.columns;
  for (int index = 0; index < layout.visible; ++index) {
    const int column = index % layout.columns;
    const int row = index / layout.columns;
    const double left = frame.padding + column * (cell_width + layout.cell_gap);
    const double top =
        frame.padding + layout.header + 4 + row * (layout.cell_height + layout.cell_gap);
    AddRoundRect(output, left, top, cell_width, layout.cell_height, 7,
                 ToScene(context.theme->accent, 0.10));
    const double icon_size = std::min(18.0, layout.cell_height - 12);
    AddText(output, left + 8, top + (layout.cell_height - icon_size) / 2, icon_size, icon_size,
            Utf16ToUtf8(std::wstring(LaunchGlyph(
                widget.launches[static_cast<size_t>(index)].icon))),
            icon_size * 0.85, 400, "center", Accent(*context.theme), "Segoe MDL2 Assets", false);
    AddText(output, left + 8 + icon_size + 7, top,
            std::max(10.0, cell_width - icon_size - 23), layout.cell_height,
            widget.launches[static_cast<size_t>(index)].name, frame.base - 2, 500, "left",
            PrimaryText(widget, *context.theme), frame.family, false);
  }
  if (static_cast<int>(widget.launches.size()) > layout.visible) {
    AddText(output, frame.padding, frame.height - frame.padding - 14,
            frame.width - frame.padding * 2, 14,
            i18n::F(S::kTodoMore,
                    std::to_string(widget.launches.size() - layout.visible)),
            9, 400, "right", MutedText(widget, *context.theme), frame.family, false);
  }
}

std::string FormatDataRow(const data::Snapshot* snapshot, data::Key key, bool detailed) {
  const data::Value* value = snapshot ? snapshot->Get(key) : nullptr;
  if (!value || !value->valid) {
    if (key == data::Key::kBatteryPercent || key == data::Key::kBatteryCharging) {
      return T(S::kDataBatteryUnavailable);
    }
    return "--";
  }
  if (detailed && (key == data::Key::kMemoryUsage)) {
    const data::Value* used = snapshot->Get(data::Key::kMemoryUsed);
    const data::Value* total = snapshot->Get(data::Key::kMemoryTotal);
    if (used && total && used->valid && total->valid) {
      return Format("%.0f%% · %s / %s", value->value, HumanBytes(used->value).c_str(),
                    HumanBytes(total->value).c_str());
    }
  }
  return FormatDataValue(*value, key);
}

}  // namespace

std::string DefaultWidgetName(const config::Widget& widget) {
  // 注册表是名称与类型的单一来源；旧类型也走同一表，避免新增组件显示“未知类型”。
  if (const widget::WidgetDefinition* definition = widget::Find(widget.type)) {
    return i18n::T(definition->name);
  }
  return T(S::kTypeUnknown);
}

std::string HumanBytes(double bytes) {
  if (!std::isfinite(bytes) || bytes < 0) return "--";
  static const char* kUnits[] = {"B", "KB", "MB", "GB", "TB", "PB"};
  int unit = 0;
  double value = bytes;
  while (value >= 1024.0 && unit < 5) {
    value /= 1024.0;
    ++unit;
  }
  if (unit == 0) return Format("%.0f %s", value, kUnits[unit]);
  return Format("%.1f %s", value, kUnits[unit]);
}

std::string HumanRate(double bytes_per_second) {
  if (!std::isfinite(bytes_per_second) || bytes_per_second < 0) return "--";
  return HumanBytes(bytes_per_second) + "/s";
}

std::string DataLabel(data::Key key) {
  switch (key) {
    case data::Key::kCpuUsage: return T(S::kDataCpu);
    case data::Key::kMemoryUsage:
    case data::Key::kMemoryUsed:
    case data::Key::kMemoryTotal: return T(S::kDataRam);
    case data::Key::kProcessCount:
    case data::Key::kProcessWorkingSet:
    case data::Key::kProcessPrivateBytes:
    case data::Key::kProcessIoRead:
    case data::Key::kProcessIoWrite: return T(S::kDataProcesses);
    case data::Key::kNetRx: return T(S::kDataDownload);
    case data::Key::kNetTx: return T(S::kDataUpload);
    case data::Key::kBatteryPercent:
    case data::Key::kBatteryCharging: return T(S::kDataBattery);
    case data::Key::kUptime: return T(S::kDataUptime);
    case data::Key::kSystemCommit: return "COMMIT";
  }
  return T(S::kTypeUnknown);
}

std::string FormatDataValue(const data::Value& value, data::Key key) {
  if (!value.valid) return "--";
  switch (key) {
    case data::Key::kCpuUsage:
    case data::Key::kMemoryUsage:
    case data::Key::kBatteryPercent:
      return Format("%.0f%%", value.value);
    case data::Key::kMemoryUsed:
    case data::Key::kMemoryTotal:
    case data::Key::kProcessWorkingSet:
    case data::Key::kProcessPrivateBytes:
    case data::Key::kSystemCommit:
      return HumanBytes(value.value);
    case data::Key::kProcessIoRead:
    case data::Key::kProcessIoWrite:
    case data::Key::kNetRx:
    case data::Key::kNetTx:
      return HumanRate(value.value);
    case data::Key::kProcessCount:
      return Format("%.0f", value.value);
    case data::Key::kUptime:
      return UptimeText(value.value);
    case data::Key::kBatteryCharging:
      return value.value >= 0.5 ? "AC" : "BAT";
  }
  return "--";
}

// ---------------------------------------------------------------------------
// Weather

struct WeatherLayout {
  double header = 28;
  double details_w = 44;
  double details_h = 20;
  double details_x = 0;
  double details_y = 0;
  double refresh_w = 44;
  double refresh_x = 0;
};

WeatherLayout MakeWeatherLayout(const Frame& frame) {
  WeatherLayout layout;
  layout.header = std::clamp(frame.base + 12, 26.0, 36.0);
  layout.details_h = 20;
  layout.details_w = std::clamp(frame.base * 3.2, 38.0, 52.0);
  layout.refresh_w = layout.details_w;
  layout.details_x = frame.width - frame.padding - layout.details_w;
  layout.details_y = frame.padding + (layout.header - layout.details_h) / 2;
  layout.refresh_x = layout.details_x - layout.refresh_w - 4;
  return layout;
}

void BuildWeather(scene::Scene* output, const SceneContext& context, const Frame& frame) {
  const config::Widget& widget = *context.widget;
  const data::WeatherSnapshot* weather = context.weather;
  const WeatherLayout layout = MakeWeatherLayout(frame);
  const bool chinese = i18n::CurrentLocale() == i18n::Locale::kZhCN;
  const std::string title =
      weather && !weather->location.empty() ? weather->location : widget.weather_location;
  AddText(output, frame.padding, frame.padding,
          std::max(10.0, layout.refresh_x - frame.padding - 6), layout.header, title,
          std::min(frame.base + 2, 18.0), 600, "left", PrimaryText(widget, *context.theme),
          frame.family, false);
  AddText(output, layout.refresh_x, layout.details_y, layout.refresh_w, layout.details_h,
          T(S::kWeatherRefresh), std::min(frame.base - 1, 12.0), 500, "center",
          MutedText(widget, *context.theme), frame.family, false);
  AddText(output, layout.details_x, layout.details_y, layout.details_w, layout.details_h,
          T(S::kWeatherDetails), std::min(frame.base - 1, 12.0), 500, "center",
          MutedText(widget, *context.theme), frame.family, false);

  const double body_top = frame.padding + layout.header + 2;
  if (!weather || weather->status == data::WeatherStatus::kLoading) {
    AddText(output, frame.padding, body_top, frame.width - frame.padding * 2,
            std::max(20.0, frame.height - body_top - frame.padding), T(S::kWeatherLoading),
            frame.base, 400, "left", MutedText(widget, *context.theme), frame.family);
    return;
  }
  if (weather->status == data::WeatherStatus::kError) {
    AddText(output, frame.padding, body_top, frame.width - frame.padding * 2,
            std::max(20.0, frame.height - body_top - frame.padding),
            T(S::kWeatherUnavailable), frame.base + 2, 500, "left",
            PrimaryText(widget, *context.theme), frame.family);
    return;
  }
  const std::string suffix = weather->unit == "fahrenheit" ? "°F" : "°C";
  const double temperature = weather->temperature;
  char temperature_text[32] = {};
  std::snprintf(temperature_text, sizeof(temperature_text), "%.0f%s", temperature,
                suffix.c_str());
  AddText(output, frame.padding, body_top, frame.width * 0.55, frame.height * 0.34,
          temperature_text, std::clamp(frame.height * 0.24, 26.0, 52.0), 600, "left",
          PrimaryText(widget, *context.theme), frame.family, false);
  AddText(output, frame.width * 0.46, body_top + 6, frame.width * 0.52,
          std::max(18.0, frame.height * 0.2),
          data::WeatherProvider::CodeText(weather->code, chinese), frame.base + 1, 500,
          "right", PrimaryText(widget, *context.theme), frame.family, false);
  char range[64] = {};
  std::snprintf(range, sizeof(range), "H %.0f°  L %.0f°", weather->daily_maximum,
                weather->daily_minimum);
  AddText(output, frame.padding, body_top + frame.height * 0.34 - 2,
          frame.width - frame.padding * 2, 18, range, frame.base - 1, 400, "left",
          MutedText(widget, *context.theme), frame.family, false);
  if (weather->status == data::WeatherStatus::kStale) {
    AddText(output, frame.padding, frame.height - frame.padding - 14,
            frame.width - frame.padding * 2, 14,
            i18n::F(S::kWeatherStale, FormatLocalDateTimeMs(weather->fetched_at_unix_ms,
                                                             false)),
            10, 400, "left", MutedText(widget, *context.theme), frame.family, false);
  } else if (frame.tier != widget_layout::SizeTier::kSmall) {
    // 中/大卡显示接下来几小时；小卡只保留主指标，不缩成一排小字。
    const double hourly_top = frame.height - frame.padding - 34;
    const int columns = std::min<int>(4, static_cast<int>(weather->hourly.size()));
    if (columns > 0 && hourly_top > body_top + frame.height * 0.55) {
      const double width = (frame.width - frame.padding * 2) / columns;
      for (int i = 0; i < columns; ++i) {
        const data::WeatherHour& hour = weather->hourly[static_cast<size_t>(i)];
        const double left = frame.padding + width * i;
        AddText(output, left, hourly_top, width, 14, hour.time, 10, 400, "center",
                MutedText(widget, *context.theme), frame.family, false);
        char value[32] = {};
        std::snprintf(value, sizeof(value), "%.0f°", hour.temperature);
        AddText(output, left, hourly_top + 14, width, 18, value, frame.base - 1, 500,
                "center", PrimaryText(widget, *context.theme), frame.family, false);
      }
    }
  }
}

scene::Scene BuildWidgetScene(const SceneContext& context) {
  scene::Scene output;
  output.clear = scene::Color{0, 0, 0, 0};
  if (!context.widget || !context.theme) return output;
  config::Theme backdrop_theme;
  SceneContext local = context;
  if (context.wallpaper_backdrop) {
    backdrop_theme = *context.theme;
    // 深蓝黑底色保证壁纸模糊上的文字对比度；比纯黑更接近系统深色面板。
    // 深蓝黑底色压住壁纸高亮区域，保留约两成模糊纹理，保证正文对比度。
    backdrop_theme.surface = config::Color{0.030f, 0.052f, 0.082f, 0.78f};
    backdrop_theme.text = config::Color{0.95f, 0.97f, 1.0f, 1.0f};
    backdrop_theme.muted = config::Color{0.72f, 0.78f, 0.86f, 1.0f};
    local.theme = &backdrop_theme;
  }
  const config::Widget& widget = *context.widget;
  const config::Theme& theme = *local.theme;
  if (widget::Handles(widget.type)) {
    // 0.2.0 组件由独立模块统一返回场景与命中区域；这里只做只读快照映射。
    widget::UiContext ui;
    ui.widget = &widget;
    ui.theme = &theme;
    ui.data = context.data_snapshot;
    ui.weather = context.weather;
    ui.content = context.content;
    ui.settings = context.settings;
    ui.now_ms = context.now_unix_ms;
    ui.width = widget.width;
    ui.height = widget.height;
    ui.columns = std::max(1, widget.span_columns);
    ui.rows = std::max(1, widget.span_rows);
    ui.wallpaper_backdrop = context.wallpaper_backdrop;
    ui.ai_snapshot = context.ai_view;
    ui.image_cache = context.image_cache;
    ui.audio_snapshot = context.audio_snapshot;
    ui.brightness_snapshot = context.brightness_snapshot;
    ui.folder_snapshot = context.folder_snapshot;
    ui.media_snapshot = context.media_snapshot;
    ui.clipboard_snapshot = context.clipboard_snapshot;
    widget::BuildResult built = widget::Build(ui);
    built.scene.clear = scene::Color{0, 0, 0, 0};
    return built.scene;
  }
  const Frame frame = MakeFrame(widget, theme);
  const bool panel = widget.type == config::WidgetType::kRect ? false : widget.panel;
  if (panel) {
    AddRoundRect(&output, 0, 0, frame.width, frame.height, frame.radius,
                 PanelColor(widget, theme));
  }

  switch (widget.type) {
    case config::WidgetType::kRect: {
      const config::Color color = ThemeColor(theme, widget.color, "accent");
      AddRoundRect(&output, 0, 0, frame.width, frame.height,
                   widget.panel_radius >= 0 ? widget.panel_radius : theme.corner_radius,
                   ToScene(color, widget.text_opacity));
      break;
    }
    case config::WidgetType::kText: {
      AddText(&output, frame.padding, frame.padding, frame.width - frame.padding * 2,
              frame.height - frame.padding * 2, widget.text, frame.base, widget.font_weight,
              AlignName(widget.align).c_str(), PrimaryText(widget, theme), frame.family);
      break;
    }
    case config::WidgetType::kClock: {
      // 小尺寸只保留时间主指标；日期属于次要信息，不在同一卡片里压缩显示。
      const std::string requested_date = ClockDateText(widget);
      const std::string date_text =
          widget_layout::ShowSecondaryDetails(frame.tier) ? requested_date : std::string();
      const double date_height = date_text.empty() ? 0 : 18;
      const double label_height = date_text.empty() ? 16 : 0;
      const double time_height =
          frame.height - frame.padding * 2 - date_height - label_height;
      AddText(&output, frame.padding, frame.padding, frame.width - frame.padding * 2,
              std::max(20.0, time_height), ClockTimeText(widget), frame.base,
              widget.font_weight, AlignNameForClock(widget.align).c_str(),
              PrimaryText(widget, theme), frame.family, false);
      if (!date_text.empty()) {
        AddText(&output, frame.padding, frame.height - frame.padding - date_height,
                frame.width - frame.padding * 2, date_height, date_text,
                std::min(12.0, frame.base * 0.42), 400,
                AlignNameForClock(widget.align).c_str(), MutedText(widget, theme),
                frame.family, false);
      } else {
        AddText(&output, frame.padding, frame.height - frame.padding - label_height,
                frame.width - frame.padding * 2, label_height, T(S::kClockLocalTime), 10,
                400, AlignNameForClock(widget.align).c_str(), MutedText(widget, theme),
                frame.family, false);
      }
      break;
    }
    case config::WidgetType::kImage: {
      if (!widget.image.empty()) {
        scene::Command command;
        command.op = scene::Op::kImage;
        command.x = frame.padding;
        command.y = frame.padding;
        command.width = frame.width - frame.padding * 2;
        command.height = frame.height - frame.padding * 2;
        command.image = widget.image;
        command.opacity = widget.image_opacity;
        command.fit = widget.image_fit;
        output.commands.push_back(std::move(command));
      } else {
        AddText(&output, frame.padding, frame.padding, frame.width - frame.padding * 2,
                frame.height - frame.padding * 2, "image", frame.base, 400, "center",
                MutedText(widget, theme), frame.family);
      }
      break;
    }
    case config::WidgetType::kData: {
      const bool detailed = widget.data_layout == "detailed";
      const double title_height = 22;
      AddText(&output, frame.padding, frame.padding,
              frame.width - frame.padding * 2, title_height,
              widget.text.empty() ? T(S::kDataSystemTitle) : widget.text,
              std::min(12.0, frame.base * 0.9), 600, "left", MutedText(widget, theme),
              frame.family, false);
      const int available_rows = static_cast<int>(widget.rows.size());
      // 小/中尺寸显示重点行，其余行用汇总说明，不把全部行等比压到不可读。
      const int row_count = widget_layout::DataRowLimit(frame.tier, available_rows);
      const int hidden_rows = available_rows - row_count;
      if (row_count > 0) {
        const double summary_height = hidden_rows > 0 ? 16.0 : 0.0;
        const double rows_height =
            frame.height - frame.padding * 2 - title_height - summary_height;
        const double row_height = std::max(16.0, rows_height / row_count);
        for (int index = 0; index < row_count; ++index) {
          const std::string& key_name = widget.rows[static_cast<size_t>(index)];
          data::Key key = data::Key::kCpuUsage;
          const bool known = data::ParseKey(key_name, &key);
          const std::string label = known ? DataLabel(key) : key_name;
          const std::string formatted =
              known ? FormatDataRow(context.data_snapshot, key, detailed) : "--";
          const bool valid = known && context.data_snapshot &&
                             context.data_snapshot->Get(key) &&
                             context.data_snapshot->Get(key)->valid;
          const double y = frame.padding + title_height + row_height * index;
          AddText(&output, frame.padding, y, (frame.width - frame.padding * 2) * 0.34,
                  row_height, label, std::min(12.0, frame.base * 0.9), 500, "left",
                  MutedText(widget, theme), frame.family, false);
          AddText(&output, frame.padding + (frame.width - frame.padding * 2) * 0.34, y,
                  (frame.width - frame.padding * 2) * 0.66, row_height, formatted,
                  frame.base, valid ? 600 : 400, "right",
                  valid ? PrimaryText(widget, theme) : MutedText(widget, theme),
                  frame.family, false);
        }
        if (hidden_rows > 0) {
          AddText(&output, frame.padding, frame.height - frame.padding - 14.0,
                  frame.width - frame.padding * 2, 14.0,
                  "+" + std::to_string(hidden_rows), 10.0, 400, "right",
                  MutedText(widget, theme), frame.family, false);
        }
      }
      break;
    }
    case config::WidgetType::kPlugin: {
      if (context.plugin_scene) {
        output.commands.insert(output.commands.end(), context.plugin_scene->commands.begin(),
                               context.plugin_scene->commands.end());
        if (context.plugin_scene->clear.a > 0) output.clear = context.plugin_scene->clear;
      } else {
        const std::string message =
            context.plugin_status.empty()
                ? std::string("plugin pending")
                : "plugin " + context.plugin_status;
        AddText(&output, frame.padding, frame.padding, frame.width - frame.padding * 2,
                frame.height - frame.padding * 2, message, std::min(12.0, frame.base), 400,
                "center", MutedText(widget, theme), frame.family);
      }
      break;
    }
    case config::WidgetType::kNote:
      BuildNote(&output, local, frame);
      break;
    case config::WidgetType::kTodo:
      BuildTodo(&output, local, frame);
      break;
    case config::WidgetType::kCalendar:
      BuildCalendar(&output, local, frame);
      break;
    case config::WidgetType::kCountdown:
      BuildCountdown(&output, local, frame);
      break;
    case config::WidgetType::kPomodoro:
      BuildPomodoro(&output, local, frame);
      break;
    case config::WidgetType::kQuickLaunch:
      BuildQuickLaunch(&output, local, frame);
      break;
    case config::WidgetType::kWeather:
      BuildWeather(&output, local, frame);
      break;
    case config::WidgetType::kTemplate:
      AddText(&output, frame.padding, frame.height / 2 - 10, frame.width - frame.padding * 2,
              20, T(S::kTypeTemplate), frame.base, 400, "center",
              MutedText(widget, theme), frame.family, false);
      break;
  }
  if (!context.content) {
    AddText(&output, frame.padding, frame.height / 2 - 10, frame.width - frame.padding * 2,
            20, T(S::kStatusUnavailable), 11, 400, "center", MutedText(widget, theme),
            frame.family, false);
  }
  return output;
}

int64_t NextWidgetDeadlineMs(const config::Widget& widget, int64_t now_unix_ms) {
  if (widget::Handles(widget.type)) {
    switch (widget.type) {
      case config::WidgetType::kStopwatch: return 100;
      case config::WidgetType::kAnalogClock:
      case config::WidgetType::kDate: return 1000;
      case config::WidgetType::kSchedule: return 60000;
      case config::WidgetType::kQuote:
      case config::WidgetType::kSlideshow: return 1000;
      default: return 0;
    }
  }
  if (widget.type == config::WidgetType::kClock) {
    const bool seconds = widget.clock_show_seconds || widget.clock_format.find("%S") !=
                                                          std::string::npos;
    const int64_t period = seconds ? 1000 : 60000;
    const int64_t remainder = now_unix_ms % period;
    int64_t delay = period - remainder;
    if (delay < 20) delay = period;
    return delay;
  }
  if (widget.type == config::WidgetType::kTodo ||
      widget.type == config::WidgetType::kCalendar) {
    int64_t delay = calendar::MillisecondsUntilNextLocalMidnight(now_unix_ms);
    if (delay < 1000) delay = 1000;
    return delay;
  }
  if (widget.type == config::WidgetType::kCountdown) {
    if (widget.countdown_target_unix_ms > 0 &&
        widget.countdown_target_unix_ms > now_unix_ms) {
      const int64_t delay = widget.countdown_target_unix_ms - now_unix_ms;
      return std::max<int64_t>(200, std::min<int64_t>(1000, delay));
    }
    return 0;
  }
  if (widget.type == config::WidgetType::kPomodoro) {
    if (!widget.pomodoro_running || widget.pomodoro_deadline_unix_ms <= 0) return 0;
    const int64_t delay = widget.pomodoro_deadline_unix_ms - now_unix_ms;
    return std::max<int64_t>(200, std::min<int64_t>(1000, delay));
  }
  return 0;
}

bool HitTestWidget(const config::Widget& widget, const config::Theme& theme,
                   const content::Store& content, const config::UserSettings& settings,
                   const CalendarView& view, double x, double y, std::string* action) {
  if (!action) return false;
  action->clear();
  const Frame frame = MakeFrame(widget, theme);
  SceneContext context;
  context.widget = &widget;
  context.theme = &theme;
  context.content = &content;
  context.settings = &settings;
  context.now_unix_ms = NowUnixMs();
  context.calendar = view;

  switch (widget.type) {
    case config::WidgetType::kNote: {
      const NoteLayout layout = MakeNoteLayout(frame);
      const bool chip = x >= layout.chip_x && x <= layout.chip_x + layout.chip_w &&
                        y >= layout.chip_y && y <= layout.chip_y + layout.chip_h;
      if (chip) {
        *action = "note.edit";
        return true;
      }
      if (y >= frame.padding + layout.header_height && y <= frame.height - frame.padding) {
        *action = "note.edit";
        return true;
      }
      return false;
    }
    case config::WidgetType::kTodo: {
      const TodoLayout layout = MakeTodoLayout(context, frame);
      if (x >= layout.details_x && x <= layout.details_x + layout.details_w &&
          y >= layout.details_y && y <= layout.details_y + layout.details_h) {
        *action = "todo.details";
        return true;
      }
      if (x >= layout.add_x && x <= layout.add_x + layout.add_w && y >= layout.add_y &&
          y <= layout.add_y + layout.add_h) {
        *action = "todo.add";
        return true;
      }
      if (x >= layout.filter_x && x <= layout.filter_x + layout.filter_w &&
          y >= layout.filter_y && y <= layout.filter_y + layout.filter_h) {
        *action = "todo.toggle_hide";
        return true;
      }
      if (y >= layout.rows_top && y < layout.rows_bottom) {
        const int row = static_cast<int>((y - layout.rows_top) / layout.row_height);
        if (row >= 0 && row < static_cast<int>(layout.tasks.size())) {
          const Task* task = layout.tasks[static_cast<size_t>(row)];
          const double row_y = layout.rows_top + layout.row_height * row;
          const double sort_x = frame.width - frame.padding - 14;
          if (x >= sort_x && x <= frame.width - frame.padding) {
            *action = (y < row_y + layout.row_height / 2 ? "todo.up:" : "todo.down:") +
                      task->id;
          } else {
            *action = "todo.toggle:" + task->id;
          }
          return true;
        }
      }
      if (layout.tasks.empty() && y >= layout.rows_top && y < layout.rows_bottom) {
        *action = "todo.add";
        return true;
      }
      return false;
    }
    case config::WidgetType::kWeather: {
      const WeatherLayout layout = MakeWeatherLayout(frame);
      if (x >= layout.details_x && x <= layout.details_x + layout.details_w &&
          y >= layout.details_y && y <= layout.details_y + layout.details_h) {
        *action = "weather.details";
        return true;
      }
      if (x >= layout.refresh_x && x <= layout.refresh_x + layout.refresh_w &&
          y >= layout.details_y && y <= layout.details_y + layout.details_h) {
        *action = "weather.refresh";
        return true;
      }
      return false;
    }
    case config::WidgetType::kCalendar: {
      const CalendarLayout layout = MakeCalendarLayout(context, frame);
      if (x >= layout.prev_x && x <= layout.prev_x + layout.nav_w && y >= frame.padding &&
          y <= frame.padding + layout.header) {
        *action = "cal.prev";
        return true;
      }
      if (x >= layout.next_x && x <= layout.next_x + layout.nav_w && y >= frame.padding &&
          y <= frame.padding + layout.header) {
        *action = "cal.next";
        return true;
      }
      if (x >= layout.today_x && x <= layout.today_x + layout.today_w &&
          y >= frame.padding && y <= frame.padding + layout.header) {
        *action = "cal.today";
        return true;
      }
      if (x >= layout.add_x && x <= layout.add_x + layout.add_w && y >= layout.add_y &&
          y <= layout.add_y + layout.add_h) {
        *action = "cal.add";
        return true;
      }
      if (y >= layout.grid_top && y < layout.grid_top + layout.cell_h * 6 && x >= layout.grid_left &&
          x < layout.grid_left + layout.cell_w * 7) {
        const int column = static_cast<int>((x - layout.grid_left) / layout.cell_w);
        const int row = static_cast<int>((y - layout.grid_top) / layout.cell_h);
        const int index = row * 7 + column;
        if (column >= 0 && column < 7 && row >= 0 && row < 6) {
          const Date today = calendar::TodayLocal();
          const int year = view.year > 0 ? view.year : today.year;
          const int month = view.month >= 1 ? view.month : today.month;
          const calendar::MonthGrid grid =
              calendar::BuildMonthGrid(year, month, settings.week_start, today,
                                       view.selected.valid() ? view.selected : today,
                                       content.OpenCountsByDate());
          *action = "cal.select:" + calendar::FormatDate(grid.cells[static_cast<size_t>(index)].date);
          return true;
        }
      }
      // Detail task rows.
      double task_y = layout.detail_top + 18;
      for (const Task* task : layout.detail_tasks) {
        if (task_y + 18 > layout.add_y - 2) break;
        if (y >= task_y && y < task_y + 18) {
          *action = "todo.toggle:" + task->id;
          return true;
        }
        task_y += 18;
      }
      return false;
    }
    case config::WidgetType::kPomodoro: {
      const PomodoroLayout layout = MakePomodoroLayout(frame);
      if (y >= layout.button_top && y <= layout.button_top + layout.button_height) {
        for (int i = 0; i < 3; ++i) {
          const double left = frame.padding + i * (layout.button_width + layout.button_gap);
          if (x >= left && x <= left + layout.button_width) {
            *action = i == 0 ? "pomodoro.toggle"
                             : (i == 1 ? "pomodoro.skip" : "pomodoro.reset");
            return true;
          }
        }
      }
      return false;
    }
    case config::WidgetType::kTemplate:
      return false;
    case config::WidgetType::kQuickLaunch: {
      const LaunchLayout layout = MakeLaunchLayout(frame, widget.launches.size());
      if (widget.launches.empty()) return false;
      const double available = frame.width - frame.padding * 2;
      const double cell_width =
          (available - layout.cell_gap * (layout.columns - 1)) / layout.columns;
      for (int index = 0; index < layout.visible; ++index) {
        const int column = index % layout.columns;
        const int row = index / layout.columns;
        const double left = frame.padding + column * (cell_width + layout.cell_gap);
        const double top =
            frame.padding + layout.header + 4 + row * (layout.cell_height + layout.cell_gap);
        if (x >= left && x <= left + cell_width && y >= top &&
            y <= top + layout.cell_height) {
          *action = "launch:" + widget.launches[static_cast<size_t>(index)].id;
          return true;
        }
      }
      return false;
    }
    default:
      return false;
  }
}

}  // namespace dw::app
