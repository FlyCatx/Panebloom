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
#include "ui/geometry.h"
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

std::string ClockTimeText(const config::Widget& widget, const std::tm& local) {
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
  const size_t written = wcsftime(buffer, 255, wide_format.c_str(), &local);
  if (written == 0) return "--:--";
  return Utf16ToUtf8(std::wstring(buffer, written));
}

std::string ClockDateText(const config::Widget& widget, const std::tm& local) {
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
  frame.radius = std::max<double>(ui::kWidgetCornerRadius, theme.corner_radius);
  frame.family = widget.font_family.empty() ? theme.font_family : widget.font_family;
  if (frame.family.empty()) frame.family = "Microsoft YaHei UI";
  frame.tier = widget_layout::TierFor(widget.width, widget.height);
  const double requested = widget.font_size > 0 ? widget.font_size : theme.font_size;
  frame.base = widget_layout::ClampBodyFont(requested, frame.tier);
  return frame;
}

const char* CompactWidgetIcon(config::WidgetType type) {
  switch (type) {
    case config::WidgetType::kClock:
    case config::WidgetType::kAnalogClock: return "clock";
    case config::WidgetType::kDate:
    case config::WidgetType::kCalendar: return "calendar";
    case config::WidgetType::kWeather: return "sun";
    case config::WidgetType::kData: return "chip";
    case config::WidgetType::kNote:
    case config::WidgetType::kText: return "note";
    case config::WidgetType::kTodo:
    case config::WidgetType::kSchedule: return "check";
    case config::WidgetType::kImage:
    case config::WidgetType::kSlideshow: return "picture";
    case config::WidgetType::kMedia: return "music";
    case config::WidgetType::kQuickLaunch: return "launch";
    case config::WidgetType::kCountdown:
    case config::WidgetType::kPomodoro:
    case config::WidgetType::kStopwatch: return "timer";
    case config::WidgetType::kBattery: return "battery";
    case config::WidgetType::kControlCenter:
    case config::WidgetType::kToggle: return "controls";
    case config::WidgetType::kGlass: return "glass";
    default: return "info";
  }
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

// 功能：紧凑卡片文字与按钮共用可用边界。按钮绘制时登记同一矩形的动作和标签。
void AddCardLine(scene::Scene* output, const Frame& frame,
                 double x, double y, double width, double height, const std::string& text,
                 double size, int weight, const char* align, scene::Color color) {
  const double font = widget_layout::FitFontSizeDip(text, width, size, std::min(size, 9.0));
  AddText(output, x, y, width, height, widget_layout::TruncateTextToWidth(text, width, font),
          font, weight, align, color, frame.family, false);
}

void AddCardHit(std::vector<widget::HitRegion>* hits, double x, double y, double width,
                double height, std::string action, std::string label) {
  if (hits && width > 0 && height > 0) {
    hits->push_back({x, y, width, height, std::move(action), std::move(label)});
  }
}

void AddCardButton(scene::Scene* output, std::vector<widget::HitRegion>* hits,
                   const SceneContext& context, const Frame& frame, double x, double y,
                   double width, double height, S label, const char* action) {
  const std::string title = T(label);
  AddRoundRect(output, x, y, width, height, 6, ToScene(context.theme->accent, 0.16));
  AddCardLine(output, frame, x + 1, y, width - 2, height, title, 11, 600, "center",
              Accent(*context.theme));
  AddCardHit(hits, x, y, width, height, action, title);
}

// 功能：紧凑与常规待办共用任务行。只为实际画出的行建立命中区，详情面板负责编辑。
void BuildTodo(scene::Scene* output, const SceneContext& context, const Frame& frame,
               std::vector<widget::HitRegion>* hits) {
  if (!context.content) return;
  const config::Widget& widget = *context.widget;
  const Store& store = *context.content;
  const TaskList* list = store.FindList(widget.list_id);
  if (!list) list = store.DefaultList();
  const auto tasks = store.TasksForList(list ? list->id : std::string(), !widget.hide_done);
  const auto primary = PrimaryText(widget, *context.theme);
  const auto muted = MutedText(widget, *context.theme);
  const double inset = std::clamp(frame.padding, 4.0,
      std::max(4.0, std::min(frame.width, frame.height) * 0.13));
  const double width = frame.width - 2 * inset;
  const double bottom = frame.height - inset;
  if (width < 28 || bottom - inset < 32) return;
  const double header = width < 82 ? 18 : 22;
  const bool expanded = width >= 106 && (widget.span_rows >= 4 || widget.span_columns >= 4);
  const bool show_add = expanded;
  const double button = std::min(width, width < 82 ? 34.0 : 52.0);
  const double add_space = show_add ? 22 : 0;
  const std::string title = list && !list->name.empty() ? list->name : T(S::kTypeTodo);
  if (width - button - add_space >= 24) {
    AddCardLine(output, frame, inset, inset, width - button - add_space - 4, header, title,
                std::min(frame.base, 15.0), 600, "left", primary);
  }
  AddCardButton(output, hits, context, frame, inset + width - button - add_space, inset, button,
                header, S::kTodoDetails, "todo.details");

  const double rows_top = inset + header + 3;
  const bool spacious = expanded && bottom - rows_top >= 60;
  const bool show_footer = spacious && list &&
      store.TasksForList(list->id, true).size() >
          static_cast<size_t>(store.OpenCountForList(list->id));
  const double rows_bottom = bottom - (show_footer ? 20 : 0);
  const double row_height = width < 82 ? 19 : 24;
  if (tasks.empty() && rows_bottom > rows_top) {
    AddCardLine(output, frame, inset, rows_top, width, rows_bottom - rows_top,
                T(list ? S::kTodoEmpty : S::kTodoNoLists), 12, 400, "left", muted);
  }
  const std::string today = TodayString();
  size_t visible = 0;
  for (const Task* task : tasks) {
    const double y = rows_top + row_height * static_cast<double>(visible);
    if (y + row_height > rows_bottom + kEpsilon) break;
    const double box = 12;
    const double box_y = y + (row_height - box) / 2;
    AddRoundRect(output, inset, box_y, box, box, 4,
                 task->done ? Accent(*context.theme) : muted);
    if (task->done) {
      widget::AddSvgIcon(output, inset + 1, box_y + 1, box - 2, box - 2, "check",
                         ToScene(context.theme->surface, 1.0));
    } else {
      AddRoundRect(output, inset + 1, box_y + 1, box - 2, box - 2, 3,
                   ToScene(context.theme->surface, 1.0));
    }
    const std::string due = spacious && width >= 155 ? DueLabel(*task, today) : std::string();
    const double due_width = due.empty() ? 0 : 58;
    const double sort_width = spacious ? 18 : 0;
    AddCardLine(output, frame, inset + box + 5, y,
                width - box - 5 - due_width - sort_width, row_height, task->title,
                std::min(frame.base, 14.0), 500, "left", task->done ? muted : primary);
    AddCardHit(hits, inset, y, width - sort_width, row_height,
               "todo.toggle:" + task->id, task->title);
    const double right = inset + width - sort_width;
    if (!due.empty()) {
      AddCardLine(output, frame, right - due_width, y, due_width - 4, row_height, due,
                  10, 500, "right", DueColor(*task, today, *context.theme));
    }
    if (spacious) {
      AddCardLine(output, frame, right, y, sort_width, row_height, "↕", 10, 500, "center", muted);
      AddCardHit(hits, right, y, sort_width, row_height / 2, "todo.up:" + task->id, task->title);
      AddCardHit(hits, right, y + row_height / 2, sort_width, row_height / 2,
                 "todo.down:" + task->id, task->title);
    }
    ++visible;
  }
  const double summary_y = rows_top + row_height * static_cast<double>(visible);
  if (visible < tasks.size() && rows_bottom - summary_y >= 11) {
    AddCardLine(output, frame, inset, summary_y, width, rows_bottom - summary_y,
                i18n::F(S::kTodoMore, std::to_string(tasks.size() - visible)),
                10, 400, "left", muted);
  }
  if (show_add) {
    const double x = inset + width - 18;
    AddCardLine(output, frame, x, inset, 18, header, "+", 14, 600, "center", primary);
    AddCardHit(hits, x, inset, 18, header, "todo.add", T(S::kTodoTaskTitle));
  }
  if (show_footer) {
    const S label = widget.hide_done ? S::kTodoShowDone : S::kTodoHideDone;
    AddCardButton(output, hits, context, frame, inset, bottom - 18, width, 18, label,
                  "todo.toggle_hide");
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

bool IsCompactActionCard(const config::Widget& widget) {
  return widget.span_columns == 1 || widget.span_rows == 1 ||
         (widget.span_columns <= 2 && widget.span_rows <= 2);
}

struct CardActions {
  double inset;
  double top;
  double height;
  double width;
  bool secondary;

  double Left(int index) const { return inset + index * (width + 4); }
  bool Hit(double x, double y, int index) const {
    const double left = Left(index);
    return y >= top && y < top + height && x >= left && x < left + width;
  }
};

CardActions MakeCardActions(const Frame& frame, bool allow_secondary) {
  const double inset = std::clamp(std::min(frame.width, frame.height) * 0.09, 3.0, 10.0);
  const double height = std::clamp(frame.height * 0.30, 16.0, 26.0);
  const double area = frame.width - 2 * inset;
  const bool secondary = allow_secondary && area >= 76;
  return {inset, frame.height - inset - height, height,
          secondary ? (area - 4) / 2 : area, secondary};
}

void AddCompactActionCard(scene::Scene* output, const SceneContext& context, const Frame& frame,
                          const std::string& value, const std::string& detail, S primary,
                          std::optional<S> secondary = std::nullopt) {
  const auto layout = MakeCardActions(frame, secondary.has_value());
  const double width = frame.width - 2 * layout.inset;
  const double body = layout.top - layout.inset - 2;
  const double detail_height = detail.empty() ? 0 : std::clamp(body * 0.30, 10.0, 18.0);
  const double size = widget_layout::FitFontSizeDip(value, width,
      std::max(8.0, std::min(32.0, (body - detail_height) * 0.92)), 7.0);
  AddText(output, layout.inset, layout.inset, width, body - detail_height,
          value, size, 650, "center", PrimaryText(*context.widget, *context.theme),
          frame.family, false);
  AddText(output, layout.inset, layout.top - detail_height - 2, width, detail_height,
          detail, 9, 500, "center", MutedText(*context.widget, *context.theme),
          frame.family, false);
  auto action = [&](int index, S name) {
    const double x = layout.Left(index);
    AddRoundRect(output, x, layout.top, layout.width, layout.height, 6,
                 ToScene(context.theme->accent, 0.16));
    const std::string title = T(name);
    AddText(output, x + 1, layout.top, layout.width - 2, layout.height, title,
            widget_layout::FitFontSizeDip(title, layout.width - 2, 11, 7), 600, "center",
            Accent(*context.theme), frame.family, false);
  };
  action(0, primary);
  if (layout.secondary && secondary) action(1, *secondary);
}

// 功能：紧凑倒计时只保留最重要的单位，避免 "47d 22:…" 被裁掉。
std::string CompactDurationText(int64_t remaining_ms) {
  if (remaining_ms <= 0) return T(S::kCountdownEnded);
  const int64_t total_seconds = remaining_ms / 1000;
  const int64_t days = total_seconds / 86400;
  if (days > 0) return Format("%lldd", static_cast<long long>(days));
  const int64_t hours = total_seconds / 3600;
  if (hours > 0) return Format("%lldh", static_cast<long long>(hours));
  const int64_t minutes = total_seconds / 60;
  const int64_t seconds = total_seconds % 60;
  return Format("%lld:%02lld", static_cast<long long>(minutes),
                static_cast<long long>(seconds));
}

// 功能：紧凑计时器只显示到秒；不足一小时不显示小时段，避免 "00:25:00"
// 这类长文本挤占 2x2 卡片的可用宽度。
std::string CompactTimerText(int64_t remaining_ms) {
  const int64_t total_seconds = std::max<int64_t>(0, remaining_ms) / 1000;
  const int64_t hours = total_seconds / 3600;
  const int64_t minutes = (total_seconds % 3600) / 60;
  const int64_t seconds = total_seconds % 60;
  if (hours > 0) {
    return Format("%lld:%02lld:%02lld", static_cast<long long>(hours),
                  static_cast<long long>(minutes), static_cast<long long>(seconds));
  }
  return Format("%lld:%02lld", static_cast<long long>(minutes),
                static_cast<long long>(seconds));
}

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
  if (IsCompactActionCard(widget)) {
    const std::string value = widget.countdown_target_unix_ms > 0
        ? CompactDurationText(widget.countdown_target_unix_ms - context.now_unix_ms)
        : T(S::kCountdownIdle);
    AddCompactActionCard(output, context, frame, value, {}, S::kCountdownReset);
    return;
  }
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
  i18n::S phase_id = S::kPomodoroFocus;
  PomodoroPhaseName(widget.pomodoro_phase, &phase_id);
  const int64_t remaining = PomodoroRemainingMs(widget, context.now_unix_ms);
  if (IsCompactActionCard(widget)) {
    AddCompactActionCard(output, context, frame, CompactTimerText(remaining), T(phase_id),
                         widget.pomodoro_running ? S::kPomodoroPause : S::kPomodoroStart);
    return;
  }
  const PomodoroLayout layout = MakePomodoroLayout(frame);
  AddText(output, frame.padding, frame.padding, frame.width - frame.padding * 2, layout.header,
          T(phase_id), std::min(frame.base + 1, 18.0), 600, "left",
          PrimaryText(widget, *context.theme), frame.family, false);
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

std::string_view LaunchIcon(std::string_view icon) {
  if (icon == "web") return "globe";
  if (icon == "folder" || icon == "file" || icon == "star" || icon == "play") return icon;
  return "launch";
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
    widget::AddSvgIcon(output, left + 8, top + (layout.cell_height - icon_size) / 2,
                       icon_size, icon_size,
                       LaunchIcon(widget.launches[static_cast<size_t>(index)].icon),
                       Accent(*context.theme));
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

// 功能：按实际卡片比例选择预报。方形突出当前天气，横卡展开小时，竖卡展开日期。
void BuildWeather(scene::Scene* output, const SceneContext& context, const Frame& frame,
                  std::vector<widget::HitRegion>* hits) {
  using widget_layout::CompactShape;
  const auto shape = widget_layout::CompactShapeFor(frame.width, frame.height);
  const bool wide = shape == CompactShape::kWide;
  const bool tall = shape == CompactShape::kTall;
  const config::Widget& widget = *context.widget;
  const auto* weather = context.weather;
  const auto primary = PrimaryText(widget, *context.theme);
  const auto secondary = MutedText(widget, *context.theme);
  const double inset = std::clamp(frame.padding, 4.0,
      std::max(4.0, std::min(frame.width, frame.height) * 0.10));
  const double width = frame.width - inset * 2;
  const double height = frame.height - inset * 2;
  if (width < 26 || height < 36) return;
  const double action_height = height < 66 ? 16 : 22;
  const double action_y = inset + height - action_height;
  const bool refresh = width >= 84;
  const double action_width = refresh ? (width - 4) / 2 : width;
  AddCardButton(output, hits, context, frame, inset, action_y, action_width,
                action_height, S::kWeatherDetails, "weather.details");
  if (refresh) {
    AddCardButton(output, hits, context, frame, inset + action_width + 4, action_y,
                  action_width, action_height, S::kWeatherRefresh, "weather.refresh");
  }

  const double header = height < 66 ? 11 : 16;
  const double body_top = inset + header;
  const double body_height = action_y - body_top - 3;
  const bool ready = weather && (weather->status == data::WeatherStatus::kReady ||
                                 weather->status == data::WeatherStatus::kStale);
  const bool stale = ready && weather->status == data::WeatherStatus::kStale;
  const bool hourly = ready && wide && width >= 90 && !weather->hourly.empty();
  const double current_width = hourly ? std::clamp(width * 0.43, 48.0, 120.0) : width;
  std::string title = widget.weather_location;
  if (stale) {
    const std::string updated = FormatLocalDateTimeMs(weather->fetched_at_unix_ms, false);
    title = updated.size() >= 16 ? std::string(T(S::kWeatherCached)) + " " + updated.substr(11)
                                 : T(S::kWeatherCached);
  }
  AddCardLine(output, frame, inset, inset, width, header, title, height < 66 ? 10 : 13,
              550, wide || tall ? "left" : "center", secondary);
  if (!ready) {
    const S state = weather && weather->status == data::WeatherStatus::kError
                        ? S::kWeatherUnavailable : S::kWeatherLoading;
    AddCardLine(output, frame, inset, body_top, width, body_height, T(state), 12, 500,
                "center", primary);
    return;
  }

  const bool daily = tall && body_height >= 58 && !weather->daily.empty();
  const bool condition = !daily && !hourly && body_height >= 45;
  const bool range = condition && body_height >= 64;
  const double detail_height = (condition ? 18.0 : 0.0) + (range ? 15.0 : 0.0);
  const double value_height = daily ? std::min(30.0, body_height * 0.40)
                                    : body_height - detail_height;
  const char* suffix = weather->unit == "fahrenheit" ? "°F" : "°C";
  AddCardLine(output, frame, inset, body_top, current_width, value_height,
              Format("%.0f%s", weather->temperature, suffix),
              std::clamp(value_height * 0.86, 10.0, 48.0), 650,
              hourly ? "left" : "center", primary);
  if (condition) {
    const bool chinese = i18n::CurrentLocale() == i18n::Locale::kZhCN;
    AddCardLine(output, frame, inset, body_top + value_height, width, 18,
                data::WeatherProvider::CodeText(weather->code, chinese), 12, 500,
                "center", secondary);
  }
  if (range) {
    AddCardLine(output, frame, inset, body_top + value_height + 18, width, 15,
                Format("%.0f° / %.0f°", weather->daily_minimum, weather->daily_maximum),
                11, 500, "center", secondary);
  }
  if (hourly && body_height >= 16) {
    const double available = width - current_width - 4;
    const int count = std::min({4, static_cast<int>(available / 26),
                               static_cast<int>(weather->hourly.size())});
    if (count <= 0) return;
    const double column = available / count;
    const double row = std::min(24.0, body_height / 2);
    const double top = body_top + (body_height - row * 2) / 2;
    for (int i = 0; i < count; ++i) {
      const auto& hour = weather->hourly[static_cast<size_t>(i)];
      const double x = inset + current_width + 4 + i * column;
      AddCardLine(output, frame, x, top, column, row, hour.time, 10, 400, "center", secondary);
      AddCardLine(output, frame, x, top + row, column, row, Format("%.0f°", hour.temperature),
                  14, 600, "center", primary);
    }
  }
  if (daily) {
    const double top = body_top + value_height + 2;
    const bool stacked = width < 82;
    const double row = stacked ? 21 : 20;
    const int count = std::min({4, static_cast<int>((action_y - top - 2) / row),
                               static_cast<int>(weather->daily.size())});
    const double date_width = stacked ? width : width * 0.40;
    for (int i = 0; i < count; ++i) {
      const auto& day = weather->daily[static_cast<size_t>(i)];
      const double y = top + i * row;
      AddCardLine(output, frame, inset, y, date_width, stacked ? 10 : row, day.date, 10, 500,
                  stacked ? "center" : "left", secondary);
      AddCardLine(output, frame, stacked ? inset : inset + date_width, stacked ? y + 10 : y,
                  stacked ? width : width - date_width, stacked ? 11 : row,
                  Format("%.0f/%.0f°", day.minimum, day.maximum), stacked ? 10 : 13,
                  550, stacked ? "center" : "right", primary);
    }
  }
}

// ---------------------------------------------------------------------------
// Compact legacy widget cards
//
// 1x1、1x2、2x1、2x2 的实际窗口只约为旧版边长的 2/5，旧版完整布局会把这些
// 类型的文字和按钮绘到窗口外。旧版内容类组件改为固定边界的图标卡片：图标、
// 主值、标签，空间允许时再加一行次要信息；所有文字按可用宽度拟合字号。
// 0.2.0 起注册的新组件由各自模块按 columns/rows 排版，不走这里。

struct CompactCardContent {
  std::string value;
  std::string label;
  std::string detail;
  bool use_rows = false;
  double progress = -1.0;
  std::string row_label[2];
  std::string row_value[2];
};

// 功能：旧版内容组件和已注册功能组件在 ≤2x2 跨度时使用图标卡片；图片、文本、
// 液态玻璃预览和插件仍由原有场景路径绘制，避免把用户内容或材质预览换成图标。
bool IsCompactCardType(const config::Widget& widget) {
  if (UsesDirectWidgetControls(widget.type)) return false;
  if (widget.span_columns > 2 || widget.span_rows > 2) return false;
  switch (widget.type) {
    case config::WidgetType::kRect:
    case config::WidgetType::kImage:
    case config::WidgetType::kText:
    case config::WidgetType::kGlass:
    case config::WidgetType::kDate:
    case config::WidgetType::kAnalogClock:
    case config::WidgetType::kControlCenter:
    case config::WidgetType::kPlugin:
    case config::WidgetType::kUnknown:
      return false;
    default:
      return true;
  }
}

std::string FirstLineOf(const std::string& text) {
  const size_t end = text.find_first_of("\r\n");
  const std::string line = end == std::string::npos ? text : text.substr(0, end);
  return line;
}

// 功能：把组件状态映射为紧凑卡片的主值、标签和次要信息。只读快照，不发起
// 采样、网络或文件访问；数据缺失时保留明确的 "--"，不伪造数值。
CompactCardContent MakeCompactCardContent(const SceneContext& context) {
  const config::Widget& widget = *context.widget;
  CompactCardContent content;
  std::time_t now = std::time(nullptr);
  std::tm local{};
  const bool have_local = localtime_s(&local, &now) == 0;
  switch (widget.type) {
    case config::WidgetType::kCalendar: {
      if (have_local) {
        content.value = Format("%02d/%02d", local.tm_mon + 1, local.tm_mday);
        content.label = i18n::WeekdayLong((local.tm_wday + 6) % 7);
        content.detail = Format("%d", local.tm_year + 1900);
      }
      break;
    }
    case config::WidgetType::kData: {
      // 主值取用户配置的前两行指标；未配置时回退 CPU 与内存。
      std::vector<data::Key> keys;
      for (const std::string& name : widget.rows) {
        data::Key key = data::Key::kCpuUsage;
        if (data::ParseKey(name, &key)) keys.push_back(key);
        if (keys.size() >= 2) break;
      }
      if (keys.empty()) {
        keys.push_back(data::Key::kCpuUsage);
        keys.push_back(data::Key::kMemoryUsage);
      }
      for (size_t index = 0; index < keys.size() && index < 2; ++index) {
        const data::Key key = keys[index];
        const data::Value* value =
            context.data_snapshot ? context.data_snapshot->Get(key) : nullptr;
        const std::string label = DataLabel(key);
        const std::string text =
            value && value->valid ? FormatDataValue(*value, key) : std::string("--");
        if (index == 0) {
          content.value = text;
          content.label = label;
          if (value && value->valid && value->unit == "%") {
            content.progress = std::clamp(value->value / 100.0, 0.0, 1.0);
          }
        } else {
          content.row_label[1] = label;
          content.row_value[1] = text;
        }
      }
      content.row_label[0] = content.label;
      content.row_value[0] = content.value;
      content.use_rows = !content.row_value[1].empty();
      if (content.use_rows) {
        content.detail = content.row_label[1] + " " + content.row_value[1];
      }
      break;
    }
    case config::WidgetType::kBattery: {
      if (context.data_snapshot) {
        const data::Value* value = context.data_snapshot->Get(data::Key::kBatteryPercent);
        if (value && value->valid) {
          content.value = Format("%.0f%%", value->value);
          content.label = T(S::kTypeBattery);
        }
      }
      break;
    }
    case config::WidgetType::kNote: {
      if (context.content) {
        const Note* note = context.content->FindNote(widget.note_id);
        if (note) {
          content.value = note->title.empty() ? T(S::kTypeNote) : note->title;
          content.detail = FirstLineOf(note->body);
        }
      }
      break;
    }
    case config::WidgetType::kQuickLaunch: {
      content.value = std::to_string(widget.launches.size());
      content.detail =
          widget.launches.empty() ? T(S::kLaunchEmpty) : widget.launches.front().name;
      break;
    }
    default:
      break;
  }
  if (content.label.empty()) content.label = DefaultWidgetName(widget);
  return content;
}

// 功能：绘制一行居中的卡片文字；字号按宽度拟合，超宽时主动截断而不是交给
// DirectWrite 再裁一次，保证不会出现半个字符或意外的 "…"。
void AddCompactLine(scene::Scene* output, const Frame& frame, double x, double y,
                    double width, double height, const std::string& text, double max_size,
                    int weight, const scene::Color& color, const char* align,
                    double min_size = 8.0) {
  if (text.empty() || width < 6.0 || height < 6.0) return;
  max_size = std::min(max_size, height * 0.72);
  min_size = std::min(min_size, max_size);
  const double fitted = widget_layout::FitFontSizeDip(text, width, max_size, min_size);
  const std::string clipped = widget_layout::TruncateTextToWidth(text, width, fitted);
  if (clipped.empty()) return;
  const double size = widget_layout::FitFontSizeDip(clipped, width, max_size, min_size);
  AddText(output, x, y, width, height, clipped, size, weight, align, color, frame.family,
          false);
}

bool ClockUsesAnalogFace(const config::Widget& widget) {
  return widget.clock_face == "analog" ||
         (widget.clock_face == "auto" && widget.span_columns == 1 && widget.span_rows == 1);
}

// 功能：时钟按跨度选择表盘、窄条或完整排版。时间使用场景时钟，便于回归
// 午夜与 23:59；日期使用独立行，避免与主值重叠。
void BuildClock(scene::Scene* output, const SceneContext& context, const Frame& frame) {
  const config::Widget& widget = *context.widget;
  const std::time_t now = context.now_unix_ms > 0
      ? static_cast<std::time_t>(context.now_unix_ms / 1000) : std::time(nullptr);
  if (ClockUsesAnalogFace(widget)) {
    config::Widget analog;
    analog.type = config::WidgetType::kAnalogClock;
    analog.panel = false;
    analog.settings_json = std::string("{\"hide_second_hand\":") +
        (!widget.clock_show_seconds ? "true" : "false") + ",\"hide_numbers\":" +
        (widget.clock_hide_numbers ? "true}" : "false}");
    widget::UiContext clock;
    clock.widget = &analog;
    clock.theme = context.theme;
    clock.width = frame.width;
    clock.height = frame.height;
    clock.columns = widget.span_columns;
    clock.rows = widget.span_rows;
    clock.now_ms = static_cast<int64_t>(now) * 1000;
    auto dial = widget::Build(clock);
    output->commands.insert(output->commands.end(), dial.scene.commands.begin(),
                            dial.scene.commands.end());
    return;
  }

  const bool ticks = widget.clock_face == "ticks" && widget.span_columns >= 2 &&
                     widget.span_rows >= 2;
  const double padding = ticks ? std::max(14.0, frame.padding) : frame.padding;
  const double width = std::max(1.0, frame.width - 2 * padding);
  const double height = std::max(1.0, frame.height - 2 * padding);
  std::tm local{};
  const bool valid = localtime_s(&local, &now) == 0;
  const int hour = widget.clock_24h ? local.tm_hour : (local.tm_hour + 11) % 12 + 1;
  const std::string hours = valid ? Format("%02d", hour) : "--";
  const std::string minutes = valid ? Format("%02d", local.tm_min) : "--";
  const std::string short_time = hours + ":" + minutes;
  const auto time_color = PrimaryText(widget, *context.theme);
  const auto secondary = MutedText(widget, *context.theme);
  if (ticks) {
    const auto ink = ToScene(context.theme->accent, 0.62);
    const double run = std::max(2.0, std::min(frame.width, frame.height) * 0.035);
    for (int i = 1; i <= 7; ++i) {
      const double x = padding + width * i / 8.0;
      const double y = padding + height * i / 8.0;
      const double length = i == 4 ? run * 1.55 : run;
      widget::AddLine(output, x, 6, x, 6 + length, 1.2, ink);
      widget::AddLine(output, x, frame.height - 6, x, frame.height - 6 - length, 1.2, ink);
      widget::AddLine(output, 6, y, 6 + length, y, 1.2, ink);
      widget::AddLine(output, frame.width - 6, y, frame.width - 6 - length, y, 1.2, ink);
    }
  }
  if (widget.span_columns == 1) {
    AddCompactLine(output, frame, padding, padding, width, height / 2,
                   hours, 40, widget.font_weight, time_color, "center", 6);
    AddCompactLine(output, frame, padding, padding + height / 2, width, height / 2,
                   minutes, 40, widget.font_weight, time_color, "center", 6);
    return;
  }
  const bool full = widget.span_rows >= 2;
  const bool split = widget.clock_face == "split";
  std::string detail = (full || split) && valid ? ClockDateText(widget, local) : std::string();
  if (!widget.clock_24h && valid && (split || detail.empty())) {
    if (!detail.empty()) detail += "  ";
    detail += local.tm_hour < 12 ? "AM" : "PM";
  }
  if (split && full && valid && widget.clock_show_seconds) {
    if (!detail.empty()) detail += "  ";
    detail += Format(":%02d", local.tm_sec);
  }
  const double label_height = detail.empty() ? 0 : std::min(22.0, height * 0.28);
  const double main_height = height - label_height;
  if (split) {
    const double gap = std::min(9.0, width * 0.07);
    const double card_width = (width - gap) * 0.5;
    const auto tile = ToScene(context.theme->text, 0.08);
    const auto rule = ToScene(context.theme->text, 0.19);
    for (int i = 0; i < 2; ++i) {
      const double x = padding + i * (card_width + gap);
      AddRoundRect(output, x, padding + label_height, card_width, main_height,
                   9, tile);
      AddCompactLine(output, frame, x, padding + label_height, card_width, main_height,
                     i == 0 ? hours : minutes, frame.base * 1.4, 700,
                     time_color, "center", 6);
      const double line_y = padding + label_height + main_height * 0.54;
      widget::AddLine(output, x + 3, line_y, x + card_width - 3, line_y, 0.8, rule);
    }
    AddCompactLine(output, frame, padding, padding, width, label_height,
                   detail, 12, 500, secondary, "center", 8);
    return;
  }
  const double size = std::min(frame.base, main_height * 0.72);
  std::string value = full && valid ? ClockTimeText(widget, local) : short_time;
  const double min_time_size = std::min(17.0, size);
  if (widget_layout::EstimateTextWidthDip(value, min_time_size) > width) value = short_time;
  const std::string clock_align = AlignNameForClock(widget.align);
  AddCompactLine(output, frame, padding, padding, width, main_height,
                 value, size, widget.font_weight, time_color, clock_align.c_str(), 6);
  AddCompactLine(output, frame, padding, padding + main_height, width, label_height,
                 detail, 12, 500, secondary, clock_align.c_str(), 8);
}

void BuildCompactCard(scene::Scene* output, const SceneContext& context, const Frame& frame,
                      const CompactCardContent& content) {
  const config::Widget& widget = *context.widget;
  const double width = frame.width;
  const double height = frame.height;
  if (width < 12.0 || height < 12.0) return;
  const widget_layout::CompactShape shape = widget_layout::CompactShapeFor(width, height);
  const double short_side = std::min(width, height);
  const double inset = std::clamp(short_side * 0.10, 5.0, 11.0);
  const double content_w = std::max(1.0, width - 2.0 * inset);
  const double content_h = std::max(1.0, height - 2.0 * inset);
  const scene::Color accent = Accent(*context.theme);
  const scene::Color text_color = PrimaryText(widget, *context.theme);
  const scene::Color muted = MutedText(widget, *context.theme);
  const std::string_view icon_name = CompactWidgetIcon(widget.type);
  const std::string name = widget.type == config::WidgetType::kData && !widget.text.empty()
      ? widget.text : DefaultWidgetName(widget);

  auto icon = [&](double center_x, double top, double side) {
    if (side < 10.0) return;
    AddRoundRect(output, center_x - side * 0.5, top, side, side, side * 0.30,
                 ToScene(context.theme->accent, 0.16));
    widget::AddSvgIcon(output, center_x - side * 0.34, top + side * 0.16,
                       side * 0.68, side * 0.68, icon_name, accent);
  };

  const bool has_value = !content.value.empty();
  if (widget.type == config::WidgetType::kData) {
    const bool single = widget.span_columns == 1 && widget.span_rows == 1;
    if (single) {
      const double radius = std::min(content_w, content_h) * 0.25;
      const double center_x = width / 2;
      const double center_y = inset + content_h * 0.36;
      constexpr int segments = 32;
      constexpr double turn = 6.283185307179586;
      for (int i = 0; i < segments; ++i) {
        const double a = (static_cast<double>(i) / segments - 0.25) * turn;
        const double b = (static_cast<double>(i + 1) / segments - 0.25) * turn;
        widget::AddLine(output, center_x + std::cos(a) * radius, center_y + std::sin(a) * radius,
                        center_x + std::cos(b) * radius, center_y + std::sin(b) * radius, 1.5,
                        (i + 1 <= content.progress * segments) ? accent : muted);
      }
      widget::AddSvgIcon(output, center_x - radius * 0.68, center_y - radius * 0.68,
                         radius * 1.36, radius * 1.36, icon_name, accent);
      AddCompactLine(output, frame, inset, inset + content_h * 0.66, content_w, content_h * 0.34,
                     content.value, 15, 650, text_color, "center", 6);
      return;
    }
    if (content.use_rows && (widget.span_columns == 1 || widget.span_rows == 1)) {
      const bool wide = widget.span_rows == 1;
      const double metric_w = wide ? content_w / 2 : content_w;
      const double metric_h = wide ? content_h : content_h / 2;
      for (int i = 0; i < 2; ++i) {
        const double x = inset + (wide ? i * metric_w : 0);
        const double y = inset + (wide ? 0 : i * metric_h);
        AddCompactLine(output, frame, x, y, metric_w, metric_h * 0.42,
                       content.row_label[i], 10, 500, muted, "center", 6);
        AddCompactLine(output, frame, x, y + metric_h * 0.42, metric_w, metric_h * 0.58,
                       content.row_value[i], 20, 650, text_color, "center", 6);
      }
      return;
    }
  }
  const bool data_rows = widget.data_layout == "detailed" && content.use_rows &&
                         shape == widget_layout::CompactShape::kSquare &&
                         content_h >= 45.0 && !content.row_value[1].empty();
  if (data_rows) {
    // 2x2 数据卡直接列出两行指标，避免把第二行压成不可读的小字。
    const double header_h = std::clamp(content_h * 0.20, 14.0, 22.0);
    AddCompactLine(output, frame, inset, inset, content_w, header_h, name, 11.0, 600,
                   muted, "left", 8.0);
    const double rows_h = content_h - header_h;
    const double row_h = rows_h / 2.0;
    const double label_w = content_w * 0.44;
    for (int index = 0; index < 2; ++index) {
      const double top = inset + header_h + row_h * static_cast<double>(index);
      AddCompactLine(output, frame, inset, top, label_w, row_h,
                     content.row_label[index], 10.5, 500, muted, "left", 8.0);
      AddCompactLine(output, frame, inset + label_w, top, content_w - label_w, row_h,
                     content.row_value[index], 14.0, 650, text_color, "right", 8.0);
    }
    return;
  }

  if (shape == widget_layout::CompactShape::kWide) {
    const double icon_side = std::min(content_h * 0.84, 34.0);
    icon(inset + icon_side * 0.5, inset + (content_h - icon_side) * 0.5, icon_side);
    const double left = inset + icon_side + 6.0;
    const double text_w = std::max(1.0, width - left - inset);
    if (has_value) {
      AddCompactLine(output, frame, left, inset + content_h * 0.04, text_w,
                     content_h * 0.44, content.value, std::min(24.0, content_h * 0.48),
                     650, text_color, "left");
      AddCompactLine(output, frame, left, inset + content_h * 0.50, text_w,
                     content_h * 0.22, content.label, 10.5, 500, muted, "left", 8.0);
      AddCompactLine(output, frame, left, inset + content_h * 0.74, text_w,
                     content_h * 0.20, content.detail, 9.0, 400, muted, "left", 8.0);
    } else {
      AddCompactLine(output, frame, left, inset, text_w, content_h, name, 12.0, 550,
                     text_color, "left", 8.0);
    }
    return;
  }

  if (shape == widget_layout::CompactShape::kTall) {
    const double icon_side = std::min(content_w * 0.52, content_h * 0.20);
    icon(width * 0.5, inset + content_h * 0.05, icon_side);
    const double value_top = inset + content_h * 0.32;
    AddCompactLine(output, frame, inset, value_top, content_w, content_h * 0.28,
                   content.value, std::min(content_w * 0.36, content_h * 0.22), 650,
                   text_color, "center");
    AddCompactLine(output, frame, inset, inset + content_h * 0.61, content_w,
                   content_h * 0.15, content.label, 10.0, 500, muted, "center", 8.0);
    AddCompactLine(output, frame, inset, inset + content_h * 0.78, content_w,
                   content_h * 0.14, content.detail, 8.5, 400, muted, "center", 8.0);
    return;
  }

  // 方形：1x1 与 2x2 共用纵向排布，2x2 多留一行次要信息。
  const bool tiny = widget.span_columns == 1 && widget.span_rows == 1;
  if (tiny) {
    if (has_value) {
      const double side = std::min(content_w * 0.52, content_h * 0.55);
      icon(width * 0.5, inset, side);
      AddCompactLine(output, frame, inset, inset + content_h * 0.58, content_w,
                     content_h * 0.42, content.value,
                     std::min(content_w * 0.34, content_h * 0.42), 650, text_color,
                     "center");

    } else {
      const double icon_side = std::min(content_w * 0.44, content_h * 0.42);
      icon(width * 0.5, inset + content_h * 0.08, icon_side);
      AddCompactLine(output, frame, inset, inset + content_h * 0.60, content_w,
                     content_h * 0.26, content.label, 10.5, 500, text_color, "center",
                     8.0);
    }
    return;
  }
  const double icon_side = std::min(content_w * 0.30, content_h * 0.22);
  icon(width * 0.5, inset + content_h * 0.05, icon_side);
  AddCompactLine(output, frame, inset, inset + content_h * 0.34, content_w,
                 content_h * 0.26, content.value,
                 std::min(content_w * 0.34, content_h * 0.28), 650, text_color, "center");
  AddCompactLine(output, frame, inset, inset + content_h * 0.61, content_w,
                 content_h * 0.16, content.label, 10.5, 500, muted, "center", 8.0);
  AddCompactLine(output, frame, inset, inset + content_h * 0.78, content_w,
                 content_h * 0.14, content.detail, 8.75, 400, muted, "center", 8.0);
}

scene::Scene BuildWidgetScene(const SceneContext& context,
                              std::vector<widget::HitRegion>* hits) {
  if (hits) hits->clear();
  scene::Scene output;
  output.clear = scene::Color{0, 0, 0, 0};
  if (!context.widget || !context.theme) return output;
  config::Theme backdrop_theme;
  SceneContext local = context;
  backdrop_theme = *context.theme;
  if (context.widget_light_mode) {
    backdrop_theme.surface = config::Color{0.89f, 0.93f, 0.98f, 0.62f};
    backdrop_theme.text = config::Color{0.055f, 0.16f, 0.29f, 1.0f};
    backdrop_theme.accent = config::Color{0.02f, 0.28f, 0.55f, 1.0f};
    backdrop_theme.muted = config::Color{0.16f, 0.27f, 0.40f, 1.0f};
  } else {
    backdrop_theme.surface = config::Color{0.024f, 0.043f, 0.070f, 0.63f};
    backdrop_theme.text = config::Color{0.95f, 0.97f, 1.0f, 1.0f};
    backdrop_theme.accent = config::Color{0.51f, 0.76f, 1.0f, 1.0f};
    backdrop_theme.muted = config::Color{0.70f, 0.79f, 0.90f, 0.96f};
  }
  local.theme = &backdrop_theme;
  const config::Widget& widget = *context.widget;
  if (context.wallpaper_backdrop) {
    if (widget.type == config::WidgetType::kGlass) {
      const bool gaussian = widget::Settings(widget).GetString("mode", "glass", 12) == "plain";
      backdrop_theme.surface.a = gaussian ? 0.40f : 0.30f;
    } else {
      backdrop_theme.surface.a = context.widget_light_mode ? 0.56f : 0.50f;
    }
  }
  if (widget.type == config::WidgetType::kDate) {
    backdrop_theme.text = ParseHexOr(widget.text_color, ThemeColor(backdrop_theme, widget.color, "text"));
    if (!widget.text_color.empty()) {
      backdrop_theme.muted = ParseHexOr(widget.text_color, backdrop_theme.muted);
      backdrop_theme.muted.a *= 0.8f;
    }
  }
  const config::Theme& theme = *local.theme;
  if (widget.type == config::WidgetType::kClock) {
    const Frame frame = MakeFrame(widget, theme);
    if (widget.panel) {
      AddRoundRect(&output, 0, 0, frame.width, frame.height, frame.radius, PanelColor(widget, theme));
    }
    BuildClock(&output, local, frame);
    return output;
  }
  if (IsCompactCardType(widget)) {
    // 旧版内容组件在 ≤2x2 时使用固定边界的图标卡片，交互通过右键菜单保留；
    // 其余组件仍走各自模块的 columns/rows 紧凑布局。
    const Frame frame = MakeFrame(widget, theme);
    if (widget.panel) {
      AddRoundRect(&output, 0, 0, frame.width, frame.height, frame.radius,
                   PanelColor(widget, theme));
    }
    BuildCompactCard(&output, local, frame, MakeCompactCardContent(local));
    return output;
  }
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
    ui.widget_light_mode = context.widget_light_mode;
    ui.card_tokens = context.card_tokens;
    ui.ai_snapshot = context.ai_view;
    ui.image_cache = context.image_cache;
    ui.audio_snapshot = context.audio_snapshot;
    ui.brightness_snapshot = context.brightness_snapshot;
    ui.desktop_icons_visible = context.desktop_icons_visible;
    ui.folder_snapshot = context.folder_snapshot;
    ui.media_snapshot = context.media_snapshot;
    ui.clipboard_snapshot = context.clipboard_snapshot;
    ui.glass_material_ok = context.glass_material_ok;
    ui.glass_material_error = context.glass_material_error;
    widget::BuildResult built = widget::Build(ui);
    built.scene.clear = scene::Color{0, 0, 0, 0};
    if (hits) *hits = std::move(built.hits);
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
                   frame.radius,
                   ToScene(color, widget.text_opacity));
      break;
    }
    case config::WidgetType::kText: {
      AddText(&output, frame.padding, frame.padding, frame.width - frame.padding * 2,
              frame.height - frame.padding * 2, widget.text, frame.base, widget.font_weight,
              AlignName(widget.align).c_str(), PrimaryText(widget, theme), frame.family);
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
      BuildTodo(&output, local, frame, hits);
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
      BuildWeather(&output, local, frame, hits);
      break;
    case config::WidgetType::kTemplate:
      AddText(&output, frame.padding, frame.height / 2 - 10, frame.width - frame.padding * 2,
              20, T(S::kTypeTemplate), frame.base, 400, "center",
              MutedText(widget, theme), frame.family, false);
      break;
  }
  if (!context.content && widget.type != config::WidgetType::kWeather) {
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
      case config::WidgetType::kAnalogClock: return 1000;
      // App 的跨日检查统一更新日期及容器内容。
      case config::WidgetType::kDate: return 0;
      case config::WidgetType::kSchedule: return 60000;
      case config::WidgetType::kQuote:
      case config::WidgetType::kSlideshow: return 1000;
      default: return 0;
    }
  }
  if (widget.type == config::WidgetType::kClock) {
    const bool full = widget.span_columns >= 2 && widget.span_rows >= 2;
    const bool seconds = widget.clock_show_seconds &&
        (ClockUsesAnalogFace(widget) || (full && (widget.clock_face == "split" ||
            widget.clock_format.empty() || widget.clock_format.find("%S") != std::string::npos)));
    const int64_t period = seconds ? 1000 : 60000;
    return period - now_unix_ms % period;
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

bool UsesDirectWidgetControls(config::WidgetType type) {
  return type == config::WidgetType::kCountdown || type == config::WidgetType::kPomodoro ||
         type == config::WidgetType::kWeather || type == config::WidgetType::kMedia ||
         type == config::WidgetType::kTodo || type == config::WidgetType::kGroup;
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
    case config::WidgetType::kTodo:
    case config::WidgetType::kWeather: {
      std::vector<widget::HitRegion> hits;
      BuildWidgetScene(context, &hits);
      for (const auto& hit : hits) {
        if (x >= hit.x && x < hit.x + hit.width && y >= hit.y && y < hit.y + hit.height) {
          *action = hit.action;
          return true;
        }
      }
      return false;
    }
    case config::WidgetType::kCountdown: {
      if (!IsCompactActionCard(widget) || !MakeCardActions(frame, false).Hit(x, y, 0)) return false;
      *action = "countdown.reset";
      return true;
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
      if (IsCompactActionCard(widget)) {
        if (!MakeCardActions(frame, false).Hit(x, y, 0)) return false;
        *action = "pomodoro.toggle";
        return true;
      }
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
