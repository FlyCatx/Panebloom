// BuildWidgetScene 将借用的配置与快照转为场景，命中区域和下次更新时间由调用方接收。
#include "widget/content_labels.h"
#include "widget/scene_builder.h"
#include "widget/atlas/atlas.h"
#include "widget/usage.h"
#include "content/agenda_query.h"

#include "widget/widget_metrics.h"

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
#include "geometry/geometry.h"
#include "ui/tokens.h"
#include "widget/registry.h"
#include "widget/widget_ui.h"
#include "widget/lunar.h"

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
  if (config::UsesNativeSurface(widget.type)) return ToScene(theme.surface, 1.0);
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
  frame.family = "Microsoft YaHei";
  if (frame.family.empty()) frame.family = "Microsoft YaHei";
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

void BuildNote(scene::Scene* output, const SceneContext& context, const Frame& frame,
               std::vector<widget::HitRegion>* hits) {
  const config::Widget& widget = *context.widget;
  const Store& store = *context.content;
  const Note* note = store.FindNote(widget.note_id);
  static const ui::WidgetCardTokens fallback;
  const auto& tokens = context.card_tokens ? *context.card_tokens : fallback;
  const auto ink = PrimaryText(widget, *context.theme);
  const auto muted = MutedText(widget, *context.theme);
  const auto title = note && !note->title.empty() ? note->title : DefaultWidgetName(widget);
  const double p = std::min<double>(tokens.inset, std::min(frame.width,frame.height)*0.11);
  const double width = frame.width - 2*p;
  if (frame.height < 96 || frame.width < 104) {
    const Note* compact_note = note;
    if (widget.recent_notes && !store.notes().empty())
      compact_note = &*std::max_element(store.notes().begin(), store.notes().end(),
          [](const Note& a, const Note& b) { return a.updated_at < b.updated_at; });
    const auto label = compact_note && !compact_note->title.empty() ? compact_note->title : T(S::kTypeNote);
    AddText(output, p, p, width, 18, label, 12, 600, "left", ink, frame.family, false);
    AddText(output, p, p+20, width, frame.height-2*p-20,
            compact_note && !compact_note->body.empty() ? compact_note->body : T(S::kPropNotePreviewEmpty),
            11, 400, "left", muted, frame.family);
    if (hits && compact_note) hits->push_back({0,0,frame.width,frame.height,
        widget.recent_notes ? "note.open:"+compact_note->id : "note.edit", label});
    return;
  }
  const double band = std::min(43.0, std::round(frame.height*.32));
  const auto yellow = tokens.surfaces.sun;

  const bool highlight = widget.panel && widget.background_color.empty() && !context.high_contrast &&
                         widget.background_opacity != 0;
  if (highlight) {
    const scene::Color fill{yellow.r,yellow.g,yellow.b,
        widget.background_opacity >= 0 ? static_cast<float>(widget.background_opacity) : yellow.a};
    AddRoundRect(output, 0, 0, frame.width, band, .1, fill);
    output->commands.back().gradient = true;
    output->commands.back().gradient_end = {.988f,.757f,.004f,fill.a};
  }
  const auto heading = highlight ? scene::Color{1,1,1,1} : ink;
  widget::AddSvgIcon(output,p,(band-21)/2,21,21,"folder",heading);
  const double badge = widget.content_readonly && width > 110 ? 58 : 0;
  AddText(output,p+29,0,width-29-badge,band,i18n::CurrentLocale()==i18n::Locale::kZhCN ? i18n::T(i18n::S::kNotesWindowTitle) : T(S::kTypeNote),14,600,"left",heading,frame.family,false);
  if (badge > 0) AddText(output,frame.width-p-badge,0,badge,band,T(S::kPropNoteReadOnly),
                         10,400,"right",heading,frame.family,false);
  auto divider = muted;
  divider.a *= 0.36f;
  for (double x = 6; x < frame.width-5; x += 5)
    widget::AddCircle(output,x,band+4,0.9,divider);
  const double top = band + 10;
  if (widget.recent_notes && !store.notes().empty()) {
    std::vector<const Note*> notes;
    for (const auto& n : store.notes()) notes.push_back(&n);
    const bool detail = frame.height >= 180;
    const double row = detail ? 44 : 25;
    const auto count = std::min(notes.size(), static_cast<size_t>((frame.height-top-6)/row));
    std::partial_sort(notes.begin(),notes.begin()+count,notes.end(),
        [](const Note* a, const Note* b) { return a->updated_at > b->updated_at; });
    for (size_t i=0; i<count; ++i) {
      const auto& n = *notes[i];
      const auto label = n.title.empty() ? T(S::kTypeNote) : n.title;
      const double y = top + i*row;
      AddText(output,p,y,width,detail ? 21 : row,label,13,600,"left",ink,frame.family,false);
      if (detail) AddText(output,p,y+20,width,20,n.body,12,400,"left",muted,frame.family,false);
      widget::AddLine(output,p,y+row-1,frame.width-p,y+row-1,1,divider);
      if (hits) hits->push_back({p,y,width,row,"note.open:"+n.id,label});
    }
    return;
  }
  if (widget.recent_notes || (!note && widget.note_id.empty()) ||
      (note && note->title.empty() && note->body.empty())) {
    const bool compact_empty = frame.width < 210;
    AddText(output,p,top+3,width,compact_empty ? 24 : frame.height-top-6,
            (i18n::T(i18n::S::kUiNoNotes)),12,500,compact_empty ? "left" : "center",muted,frame.family,false);
    if (hits && note) hits->push_back({0,0,frame.width,frame.height,"note.edit",title});
    return;
  }
  AddText(output,p,top,width,20,title,14,600,"left",ink,frame.family,false);
  AddText(output,p,top+22,width,frame.height-top-22-p,
          !note ? i18n::F(S::kErrNoteMissing,widget.note_id) :
          note->body.empty() ? T(S::kPropNotePreviewEmpty) : note->body,
          12,400,"left",muted,frame.family);
  if (!output->commands.empty()) output->commands.back().top_aligned = true;
  if (hits && !widget.note_id.empty()) hits->push_back({0,0,frame.width,frame.height,"note.edit",title});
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
  const auto color = context.widget->type == config::WidgetType::kPomodoro ||
                     context.widget->type == config::WidgetType::kTodo
                         ? PrimaryText(*context.widget, *context.theme) : Accent(*context.theme);
  AddCardLine(output, frame, x + 1, y, width - 2, height, title, 11, 600, "center", color);
  AddCardHit(hits, x, y, width, height, action, title);
}

// 界面线程从清单快照一次排出标题、展开、任务、添加及筛选区，命中和辅助功能共用边界。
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
  if (frame.width < 28 || frame.height < 28) return;
  const double inset = std::clamp(frame.padding, 2.0, std::min(frame.width, frame.height) * .1);
  const double width = frame.width - 2 * inset;
  const double bottom = frame.height - inset;
  const bool split = widget.span_columns == 4 && widget.span_rows == 2 && width >= 120;
  const bool large = widget.span_columns == 4 && widget.span_rows == 4;
  const bool expanded = width >= 106 && (widget.span_rows >= 4 || widget.span_columns >= 4);
  const auto orange = widget::RGBA(context.widget_light_mode ? 0xAF5300FF : 0xFFA433FF);
  const auto title = list && !list->name.empty() ? ListLabel(*list) : T(S::kTypeTodo);
  const auto count = std::to_string(list ? store.OpenCountForList(list->id) : 0);
  const double section = split ? width * .34 : 0;
  const double header = large ? 57 : std::min(22., frame.height * .35);
  const double icon = large || split ? 28 : std::min(header, width * .36);
  const double icon_x = inset + (split ? section - 4 : width) - icon;
  const double title_w = icon_x - inset;
  if (large || split) {
    const double y = split ? std::max(inset + icon, bottom - 47) : inset;
    const double w = split ? section : title_w;
    const double h = split ? bottom - y : 46;
    AddCardLine(output, frame, inset, y, w, h * .6, count, std::min(28., h * .6), 650, "left", primary);
    AddCardLine(output, frame, inset, y + h * .6, w, h * .4, title, 13, 600, "left", orange);
    AddCardHit(hits, inset, y, w, split ? h : header, "todo.details", title);
    if (large)
      widget::AddLine(output, inset, inset + header, inset + width, inset + header, 1,
                      widget::RGBA(0x87878750));
  } else {
    const double count_w = std::min(title_w * .4, 8. + count.size() * 11.);
    const bool compact = width < 65;
    AddCardLine(output, frame, inset, inset, title_w - count_w, header, title, 14, 600, "left", orange);
    AddCardLine(output, frame, icon_x - count_w, inset, count_w - 2, header, count,
                compact ? std::min(14.,count_w-2) : std::min(20.,header), 700, "right", primary);
    AddCardHit(hits, inset, inset, title_w, header, "todo.details", title);
  }
  const double cx = icon_x + icon / 2, cy = inset + icon / 2, u = icon / 28;
  widget::AddCircle(output, cx, cy, icon / 2, orange);
  for (int i = -1; i <= 1; ++i) {
    const double y = cy + i * 5 * u;
    widget::AddCircle(output, cx - 7 * u, y, u, widget::RGBA(0xFFFFFFFF));
    widget::AddLine(output, cx - 3 * u, y, cx + 7 * u, y, 1.5 * u, widget::RGBA(0xFFFFFFFF));
  }
  AddCardHit(hits, icon_x, inset, icon, icon, "todo.open", T(S::kTodoDetails));
  const double rows_top = split ? inset : inset + header;
  const bool spacious = expanded && bottom - rows_top >= 60;
  const bool show_footer = spacious && list &&
      store.TasksForList(list->id, true).size() >
          static_cast<size_t>(store.OpenCountForList(list->id));
  const double rows_bottom = bottom - (show_footer ? 20 : 0);
  // 保留一整行供添加。窄卡缩小行高，禁止把任务命中区叠在底行上。
  const double available = rows_bottom - rows_top;
  const double row_height = std::min(width < 82 ? 19. : split ? 36. : 40., std::max(18., available / 2));
  const double list_x = inset + section, list_w = width - section;
  const std::string today = calendar::FormatDate(calendar::LocalDateFromUnixMs(context.now_unix_ms));
  size_t visible = 0;
  for (const Task* task : tasks) {
    const double y = rows_top + row_height * static_cast<double>(visible);
    if (y + 2 * row_height > rows_bottom + kEpsilon) break;
    const double box = std::min(19.0, row_height - 3);
    const double box_y = y + (row_height - box) / 2;
    widget::AddCircle(output, list_x + box / 2, box_y + box / 2, box / 2,
                      task->done ? Accent(*context.theme) : muted);
    if (task->done) {
      output->commands.back().emphasis = true;
      widget::AddSvgIcon(output, list_x + 1, box_y + 1, box - 2, box - 2, "check",
                         ToScene(context.theme->surface, 1.0));
      output->commands.back().reverse_ink = true;
    } else {
      auto& ring = output->commands.back();
      ring.ring_fraction = 1;
      ring.line_width = 1.5;
      ring.color.a *= .55f;
    }
    const std::string due = spacious && list_w >= 155 ? DueLabel(*task, today) : std::string();
    const double due_width = due.empty() ? 0 : 58;
    const double sort_width = spacious ? 18 : 0;
    AddCardLine(output, frame, list_x + box + 9, y, list_w - box - 9 - due_width - sort_width,
                row_height, task->title, std::min(frame.base, 14.0), 500, "left",
                task->done ? muted : primary);
    if (hits && list_w > sort_width) {
      const double target = std::min(list_w-sort_width, box+9);
      AddCardHit(hits,list_x+target,y,list_w-sort_width-target,row_height,"todo.edit:"+task->id,task->title);
      hits->push_back({list_x, y, target, row_height, "todo.toggle:" + task->id,
                       task->title, task->done});
    }
    const double right = list_x + list_w - sort_width;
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
  const double add_y = rows_top + row_height * static_cast<double>(visible);
  const double add_height = rows_bottom - add_y;
  const double hit_x = split ? list_x : 0, hit_y = split && !visible ? 0 : add_y;
  const std::string label = T(tasks.empty() ? S::kTodoWidgetEmpty : S::kTodoAdd);
  AddCardHit(hits, hit_x, hit_y, frame.width - hit_x, (show_footer ? rows_bottom : frame.height) - hit_y,
             "todo.add", label);
  if (tasks.empty() || visible < tasks.size()) {
    const double font = widget_layout::FitFontSizeDip(label, list_w, 12, 10);
    const bool wrap = tasks.empty() && widget_layout::EstimateTextWidthDip(label, font) > list_w;
    // 1×1 的逗号不能单独移到下一行，首行需能放下六个全角字。
    // 英文按词换行，为第三行保留高度。
    const bool zh = i18n::CurrentLocale()==i18n::Locale::kZhCN;
    const double wrapped_font = zh ? std::min({font,list_w/6.1,add_height/3.1})
                                   : std::min({font,list_w/5.5,add_height/4.6});
    AddText(output, list_x, add_y, list_w, add_height, label,
            wrap ? wrapped_font : font, tasks.empty() ? 400 : 600,
            wrap || !tasks.empty() ? "center" : "left", muted, frame.family, wrap);
    if (!wrap) output->commands.back().fit_clock_line = true;
  }
  if (show_footer) {
    const S filter = widget.hide_done ? S::kTodoShowDone : S::kTodoHideDone;
    AddCardButton(output, hits, context, frame, list_x, bottom - 18, list_w, 18, filter,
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
  bool show_details = false;
  std::vector<const Task*> detail_tasks;
};

CalendarLayout MakeCalendarLayout(const SceneContext& context, const Frame& frame) {
  CalendarLayout layout;
  const Store& store = *context.content;
  const Date today = calendar::LocalDateFromUnixMs(context.now_unix_ms);
  const Date selected = context.calendar.selected.valid() ? context.calendar.selected : today;
  layout.show_details = frame.height >= 190;
  layout.header = layout.show_details ? 28 : 22;
  layout.week_header = layout.show_details ? 20 : 14;
  layout.nav_w = frame.width < 170 ? 16 : 24;
  layout.today_w = frame.width < 170 ? 28 : 46;
  const double available = frame.height - frame.padding * 2 - layout.header -
      layout.week_header - (layout.show_details ? layout.add_h + 54 : 0);
  layout.cell_w = (frame.width - frame.padding * 2) / 7.0;
  layout.cell_h = std::clamp(available / 6.0, 1.0, 32.0);
  layout.grid_top = frame.padding + layout.header + layout.week_header;
  layout.grid_left = frame.padding;
  layout.detail_top = layout.grid_top + layout.cell_h * 6.0 + 2;
  layout.add_x = frame.width - frame.padding - layout.add_w;
  layout.add_y = frame.height - frame.padding - layout.add_h;
  layout.prev_x = frame.padding;
  layout.next_x = layout.prev_x + layout.nav_w + 2;
  layout.today_x = frame.width - frame.padding - layout.today_w;
  const std::string date = calendar::FormatDate(selected);
  layout.detail_tasks = store.OpenTasksForDate(date);
  return layout;
}

void BuildCalendar(scene::Scene* output, const SceneContext& context, const Frame& frame,
                   std::vector<widget::HitRegion>* hits) {
  const config::Widget& widget = *context.widget;
  const Store& store = *context.content;
  calendar::WeekStart week_start =
      context.settings ? context.settings->week_start : calendar::WeekStart::kMonday;
  const Date today = calendar::LocalDateFromUnixMs(context.now_unix_ms);
  Date selected = context.calendar.selected.valid() ? context.calendar.selected : today;
  const int year = context.calendar.year > 0 ? context.calendar.year : today.year;
  const int month = context.calendar.month >= 1 ? context.calendar.month : today.month;
  CalendarLayout layout = MakeCalendarLayout(context, frame);
  auto grid = calendar::BuildMonthGrid(year, month, week_start, today, selected, {});
  content::AgendaQuery query;
  query.start_date = calendar::FormatDate(grid.cells.front().date);
  query.end_exclusive = calendar::FormatDate(calendar::AddDays(grid.cells.back().date, 1));
  const auto agenda = content::QueryAgenda(query, store.calendar(), store.tasks(), store.lists());
  const auto counts = content::AgendaCountsByDate(agenda);
  grid = calendar::BuildMonthGrid(year, month, week_start, today, selected, counts);

  // 横卡左侧绑定所选日期的真实待办，右侧保留月历和切月命中区。
  const bool horizontal = frame.width >= 196 && frame.width > frame.height * 1.45;
  const double p = std::round(std::min(frame.width, frame.height) * 0.08);
  if (horizontal || !layout.show_details) {
    layout.show_details = false;
    layout.header = 18;
    layout.week_header = frame.height >= 155 ? 20 : 14;
    layout.grid_left = horizontal ? std::round(frame.width * 0.51) : p;
    layout.cell_w = (frame.width - p - layout.grid_left) / 7;
    layout.grid_top = p + layout.header + layout.week_header;
    const int weeks = grid.cells[35].in_month ? 6 : 5;
    layout.cell_h = std::max(1.0, (frame.height - p - layout.grid_top) / weeks);
    const double right = frame.width - p;
    const auto title = i18n::CurrentLocale() == i18n::Locale::kZhCN ?
        std::to_string(month) + i18n::T(i18n::S::kCalViewMonth) : i18n::MonthTitle(year, month);
    AddCardLine(output, frame, layout.grid_left, p, right-layout.grid_left-32, 18, title,
                13, 600, "left", Accent(*context.theme));
    if (i18n::CurrentLocale() == i18n::Locale::kZhCN && selected.year == year &&
        selected.month == month && right-layout.grid_left >= 120) {
      AddCardLine(output,frame,layout.grid_left+36,p,right-layout.grid_left-68,18,
                  widget::LunarLabel(selected),10,500,"left",MutedText(widget,*context.theme));
    }
    AddCardHit(hits, layout.grid_left, p, right-layout.grid_left-32, 18, "cal.today", T(S::kCalToday));
    for (int i = 0; i < 2; ++i) {
      const double x = right - 32 + i * 16;
      AddCardLine(output, frame, x, p, 16, 18, i ? "›" : "‹", 14, 500, "center", MutedText(widget,*context.theme));
      AddCardHit(hits, x, p, 16, 18, i ? "cal.next" : "cal.prev", i ? ">" : "<");
    }
    if (horizontal) {
      const double width = layout.grid_left - 2*p;
      const double header = std::min(46.0, std::floor(frame.height * 0.38));
      AddCardLine(output, frame, p, p, width * 0.55, header, std::to_string(selected.day),
                  header * 0.84, 400, "left", PrimaryText(widget,*context.theme));
      AddCardLine(output, frame, p + width * 0.55, p, width * 0.45, header,
                  i18n::WeekdayLong(calendar::DayOfWeekMonday(selected)), 13, 600, "left", Accent(*context.theme));
      auto daily = content::AgendaItemsForDate(agenda, calendar::FormatDate(selected));
      const double body = frame.height-2*p-header;
      if (daily.empty()) {
        [[maybe_unused]] const bool zh=i18n::CurrentLocale()==i18n::Locale::kZhCN;
        AddCardLine(output,frame,p,p+header,width,body,
            i18n::T(calendar::SameDate(selected,today)?S::kSceneBuilderNoEventsToday:S::kSceneBuilderNoEvents),
            13,500,"left",MutedText(widget,*context.theme));
      }
      const int lines=std::min(int(daily.size()),std::clamp(int(body/22),1,3));
      for(int i=0;i<lines;++i) {
        const auto& event=*daily[i];
        const double y=p+header+body*i/lines;
        const auto color=ToScene(ParseHexOr(event.color,context.theme->accent));
        AddRoundRect(output,p,y+3,3,body/lines-6,1.5,color);
        auto time=event.all_day||event.start_local.size()<16?"":event.start_local.substr(11,5)+" ";
        AddCardLine(output,frame,p+7,y,width-7,body/lines,time+event.title,
                    12,500,"left",PrimaryText(widget,*context.theme));
      }
      AddCardHit(hits,p,p,width,frame.height-2*p,"cal.select:"+calendar::FormatDate(selected),title);
    }
  } else {
  AddText(output, layout.prev_x, frame.padding, layout.nav_w, layout.header, "<", 14, 500,
          "center", MutedText(widget, *context.theme), frame.family, false);
  AddText(output, layout.next_x, frame.padding, layout.nav_w, layout.header, ">", 14, 500,
          "center", MutedText(widget, *context.theme), frame.family, false);
  const double title_x = layout.next_x + layout.nav_w + 2;
  const auto title = frame.width < 170 ? Format("%d/%02d", year, month)
                                      : i18n::MonthTitle(year, month);
  AddCardLine(output, frame, title_x, frame.padding, layout.today_x - title_x - 2,
              layout.header, title, 14, 600, "center", PrimaryText(widget, *context.theme));
  AddCardButton(output, hits, context, frame, layout.today_x, frame.padding,
                layout.today_w, layout.header, S::kCalToday, "cal.today");
  AddCardHit(hits, layout.prev_x, frame.padding, layout.nav_w, layout.header, "cal.prev", "<");
  AddCardHit(hits, layout.next_x, frame.padding, layout.nav_w, layout.header, "cal.next", ">");

  }
  // Weekday header.
  for (int i = 0; i < 7; ++i) {
    const int monday_index =
        week_start == calendar::WeekStart::kMonday ? i : (i + 6) % 7;
    AddText(output, layout.grid_left + layout.cell_w * i, layout.grid_top - layout.week_header,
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
    if (!cell.in_month) continue;
    const auto weekend = calendar::DayOfWeekMonday(cell.date) >= 5;
    const auto number_color = weekend ? MutedText(widget,*context.theme) : PrimaryText(widget,*context.theme);
    if (cell.is_today) {
      AddCircle(output, x + layout.cell_w / 2, y + layout.cell_h / 2,
                std::min(layout.cell_h,layout.cell_w) * 0.47, Accent(*context.theme));
      output->commands.back().emphasis = true;
    } else if (cell.is_selected) {
      widget::AddLine(output, x + 2, y + layout.cell_h - 1, x + layout.cell_w - 2,
                      y + layout.cell_h - 1, 1, Accent(*context.theme));
    }
    const double number_height = std::max(1.0, layout.cell_h - 1.0);
    const double number_size = std::clamp(std::min(layout.cell_w * 0.56,layout.cell_h * 0.61), 7.0, 14.0);
    AddText(output, x, y + 1, layout.cell_w, number_height,
            std::to_string(cell.date.day), number_size,
            cell.is_selected || cell.is_today ? 700 : 400, "center",
            cell.is_today ? scene::Color{1,1,1,1} : number_color,
            frame.family, false);
    if (cell.is_today) output->commands.back().reverse_ink = true;
    if (cell.open_tasks > 0 && layout.cell_h >= 8) {
      AddRoundRect(output, x + layout.cell_w/2 - 4, y + layout.cell_h - 1.5, 8, 1.5,
                   .75, cell.is_today ? scene::Color{1,1,1,1} : Accent(*context.theme));
      output->commands.back().reverse_ink = cell.is_today;
    }
    const std::string date = calendar::FormatDate(cell.date);
    AddCardHit(hits, x, y, layout.cell_w, layout.cell_h, "cal.select:" + date, date);
  }

  if (!layout.show_details) return;
  // Selected-date summary and details.
  const std::string selected_date = calendar::FormatDate(selected);
  const int open_count = store.OpenCountForDate(selected_date);
  const auto summary = i18n::ShortDate(selected.year, selected.month, selected.day) +
      "  ·  " + i18n::F(S::kCalOpenCount, std::to_string(open_count));
  AddCardLine(output, frame, frame.padding, layout.detail_top, frame.width-2*frame.padding, 16,
              summary, 12, 600, "left", PrimaryText(widget, *context.theme));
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
    AddCardHit(hits, frame.padding, y, frame.width - 2 * frame.padding, detail_row,
               "todo.toggle:" + task->id, task->title);
    y += detail_row;
  }
  if (layout.detail_tasks.empty() && layout.detail_top + 36 <= layout.add_y) {
    AddText(output, frame.padding, layout.detail_top + 18,
            frame.width - 2*frame.padding, 18,
            store.lists().empty() ? T(S::kCalNoLists) : T(S::kCalNoTasks), 10, 400, "left",
            MutedText(widget, *context.theme), frame.family, false);
  }
  AddCardButton(output, hits, context, frame, layout.add_x, layout.add_y,
                layout.add_w, layout.add_h, S::kCalAddTask, "cal.add");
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
                          std::vector<widget::HitRegion>* hits, const char* action) {
  const auto layout = MakeCardActions(frame, false);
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
  AddCardButton(output, hits, context, frame, layout.Left(0), layout.top,
                layout.width, layout.height, primary, action);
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

void BuildCountdown(scene::Scene* output, const SceneContext& context, const Frame& frame,
                    std::vector<widget::HitRegion>* hits) {
  const config::Widget& widget = *context.widget;
  if (IsCompactActionCard(widget)) {
    const std::string value = widget.countdown_target_unix_ms > 0
        ? CompactDurationText(widget.countdown_target_unix_ms - context.now_unix_ms)
        : T(S::kCountdownIdle);
    if (widget.span_columns == 2 && widget.span_rows == 2 && frame.height >= 94) {
      const double p = frame.padding, w = frame.width - 2 * p;
      AddCardLine(output, frame, p, p, w, 18, CountdownTitle(widget), 13, 600, "left",
                  PrimaryText(widget, *context.theme));
      AddCardLine(output, frame, p, p + 21, w, frame.height - 2 * p - 43, value, 25, 650, "center",
                  Accent(*context.theme));
      AddCardButton(output, hits, context, frame, p, frame.height - p - 20, w, 20,
                    S::kCountdownReset, "countdown.reset");
      return;
    }
    AddCompactActionCard(output, context, frame, value, {}, S::kCountdownReset, hits, "countdown.reset");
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
  const bool days = remaining >= 86400000;
  const auto big = days ? std::to_string(remaining / 86400000) +
                              (i18n::T(i18n::S::kUiD))
                   : remaining > 0 ? FormatDurationHms(remaining)
                                   : T(S::kCountdownEnded);
  AddText(output, frame.padding, layout.time_top, frame.width - frame.padding * 2,
          layout.time_height, big,
          std::min(layout.time_height * .85, frame.width * (days ? .19 : .12)), 600, "center",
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

void BuildPomodoro(scene::Scene* output, const SceneContext& context, const Frame& frame,
                   std::vector<widget::HitRegion>* hits) {
  const config::Widget& widget = *context.widget;
  i18n::S phase_id = S::kPomodoroFocus;
  PomodoroPhaseName(widget.pomodoro_phase, &phase_id);
  const int64_t remaining = PomodoroRemainingMs(widget, context.now_unix_ms);
  if (frame.width < 108 || frame.height < 104) {
    AddCompactActionCard(output, context, frame, CompactTimerText(remaining), T(phase_id),
                         widget.pomodoro_running ? S::kPomodoroPause : S::kPomodoroStart,
                         hits, "pomodoro.toggle");
    return;
  }
  const double inset = std::min(12.0, frame.height * 0.065);
  const double button_y = frame.height - inset - 23;
  const double button_width = (frame.width - inset * 2 - 8) / 3;
  const bool wide = frame.width > frame.height * 1.5;
  const double cx = wide ? frame.width * 0.25 : frame.width / 2;
  const double cy = (inset + button_y - 4) / 2;
  const double r = std::min(cx - inset, cy - inset) * 0.91;
  auto track = MutedText(widget, *context.theme);
  track.a *= 0.22f;
  const auto duration = PomodoroPhaseDurationMs(widget, widget.pomodoro_phase);
  widget::AddProgressRing(output, cx, cy, r, std::max(3.0, r*0.092),
                          static_cast<double>(remaining) / std::max<int64_t>(1, duration),
                          track, Accent(*context.theme));
  AddCardHit(hits,cx-r,cy-r,2*r,2*r,"pomodoro.toggle",T(phase_id));
  const auto value = CompactTimerText(remaining);
  const double size = std::min(42.0, r * (value.size() > 5 ? 0.30 : 0.46));
  AddCardLine(output, frame, cx-r, cy-size*0.7, 2*r, size*1.4, value, size, 600, "center",
              PrimaryText(widget, *context.theme));
  const double label_x = wide ? frame.width/2 : cx-r*0.8;
  const double label_width = wide ? frame.width/2-inset : 1.6*r;
  AddCardLine(output, frame, label_x, cy-(wide ? 23 : r*0.78), label_width, wide ? 22 : r*0.46,
              T(phase_id), wide ? 16 : std::min(14.0, r*0.29), 600, "center", PrimaryText(widget,*context.theme));
  if (wide || r > 46)
    AddCardLine(output, frame, label_x, cy+(wide ? 3 : r*0.35), label_width, 18,
                i18n::F(S::kPomodoroRounds, std::to_string(widget.pomodoro_completed_rounds + 1)),
                12, 400, "center", MutedText(widget,*context.theme));
  const S labels[] = {widget.pomodoro_running ? S::kPomodoroPause : S::kPomodoroStart,
                      S::kPomodoroSkip, S::kPomodoroReset};
  const char* actions[] = {"pomodoro.toggle", "pomodoro.skip", "pomodoro.reset"};
  for (int i = 0; i < 3; ++i) {
    AddCardButton(output, hits, context, frame, inset + i*(button_width+4), button_y,
                  button_width, 23, labels[i], actions[i]);
  }
}

// ---------------------------------------------------------------------------
// Quick launch

std::string_view LaunchIcon(std::string_view icon) {
  if (icon == "web") return "globe";
  if (icon == "folder" || icon == "file" || icon == "star" || icon == "play") return icon;
  return "launch";
}

// 快捷指令与图标宫格共用绘制、点击和无障碍区域。
void BuildQuickLaunch(scene::Scene* output, const SceneContext& context, const Frame& frame,
                      std::vector<widget::HitRegion>* hits) {
  const auto& card = *context.widget;
  const double w = frame.width, h = frame.height;
  const auto ink = PrimaryText(card, *context.theme);
  if (card.launches.empty()) {
    const double d = std::min(w, h) * .30;
    widget::AddSvgIcon(output, (w - d) / 2, h * .43 - d / 2, d, d, "launch", ink);
    AddCardLine(output, frame, 4, h * .64, w - 8, h * .26, T(S::kLaunchEmpty), 12, 550, "center",
                ink);
    AddCardHit(hits, 0, 0, w, h, "launch.configure", T(S::kLaunchEmpty));
    return;
  }
  const bool icons = card.alternate_style || card.span_columns == 1;
  const int cols = icons ? card.span_columns : std::max(1, card.span_columns / 2);
  const int rows = card.span_rows;
  const double gap = std::min(6.0, std::min(w, h) * .07);
  const double cw = (w - gap) / cols - gap, ch = (h - gap) / rows - gap;
  static const ui::WidgetCardTokens defaults;
  const auto& tokens = context.card_tokens ? *context.card_tokens : defaults;
  const auto& c = tokens.surfaces;
  const ui::Color colors[] = {c.orange, c.blue, c.down, c.red, c.mint, c.rain, c.up, c.sky};
  for (int i = 0; i < cols * rows; ++i) {
    const double x = gap + (i % cols) * (cw + gap), y = gap + (i / cols) * (ch + gap);
    const bool filled = static_cast<size_t>(i) < card.launches.size();
    const auto tone = colors[i % 8];
    if (!icons)
      AddRoundRect(output, x, y, cw, ch, std::min(16.0, ch * .31),
                   filled ? scene::Color{tone.r, tone.g, tone.b, 1} : widget::RGBA(0x00000024));
    if (!filled) continue;
    const auto& item = card.launches[static_cast<size_t>(i)];
    const double size = std::min(cw, ch) * (icons ? .50 : .32);
    const auto fg =
        icons ? ink
              : widget::RGBA((i % 8 == 0 || i % 8 == 2 || i % 8 == 4 || i % 8 == 7) ? 0x162235FF
                                                                                    : 0xFFFFFFFF);
    widget::AddSvgIcon(output, x + (icons ? (cw - size) / 2 : 9), y + ch * .12, size, size,
                       LaunchIcon(item.icon), fg);
    AddCardLine(output, frame, x + 4, y + ch * .60, cw - 8, ch * .36, item.name, icons ? 10 : 12,
                600, icons ? "center" : "left", fg);
    AddCardHit(hits, x, y, cw, ch, "launch:" + item.id, item.name);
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
    case data::Key::kGpu: return "GPU";
    case data::Key::kVram: return "VRAM";
    case data::Key::kDiskRead: return T(S::kDataDiskRead);
    case data::Key::kDiskWrite: return T(S::kDataDiskWrite);
    case data::Key::kSystemCommit: return T(S::kDataCommitted);
  }
  return T(S::kTypeUnknown);
}

std::string FormatDataValue(const data::Value& value, data::Key key) {
  if (!value.valid) return "--";
  switch (key) {
    case data::Key::kCpuUsage:
    case data::Key::kGpu:
    case data::Key::kMemoryUsage:
    case data::Key::kBatteryPercent:
      return Format("%.0f%%", value.value);
    case data::Key::kMemoryUsed:
    case data::Key::kMemoryTotal:
    case data::Key::kProcessWorkingSet:
    case data::Key::kProcessPrivateBytes:
    case data::Key::kVram:
    case data::Key::kSystemCommit:
      return HumanBytes(value.value);
    case data::Key::kDiskRead:
    case data::Key::kDiskWrite:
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
// 功能：按已配置的指标顺序排版。百分比使用定标条，瞬时速率不推算趋势。
void BuildSystemRows(scene::Scene* out, const SceneContext& context, const Frame& frame,
                     std::vector<widget::HitRegion>* hits) {
  using Key = data::Key;
  const auto& spec = *context.widget;
  static const ui::WidgetCardTokens defaults;
  const auto& card = context.card_tokens ? *context.card_tokens : defaults;
  const auto& fonts = card.typography;
  const auto ink = PrimaryText(spec, *context.theme), dim = MutedText(spec, *context.theme);
  const auto accent = Accent(*context.theme);
  auto track = dim;
  track.a *= 0.26f;
  const double p = card.inset, w = frame.width - 2 * p, h = frame.height - 2 * p;
  if (w < 20 || h < 16) return;
  const std::vector<std::string> standard{"cpu.usage", "memory.usage", "net.rx"};
  const auto& keys = spec.rows.empty() ? standard : spec.rows;
  const bool narrow = w < 150;
  const double header = h >= 124 ? 24 : std::min(18.,h*.23);
  const int total = static_cast<int>(keys.size());
  const int limit = std::max(1, static_cast<int>((h - header) / (narrow ? 44 : 30)));
  const int count = std::min({total, limit, spec.span_rows == 4 ? 6 : 3});
  const double summary = total > count && h - header >= count * 24 + 16 ? 16 : 0;
  const double row = (h - header - summary) / count;
  if (header > 0)
    AddCardLine(out, frame, p, p, std::max(1.,w-20), header, spec.text.empty() ? T(S::kDataSystemTitle) : spec.text,
                fonts.section.size, fonts.section.weight, "left", ink);
  for (int i = 0; i < count; ++i) {
    const auto& name = keys[static_cast<size_t>(i)];
    Key key{};
    const bool valid = data::ParseKey(name, &key);
    const auto* sample = valid && context.data_snapshot ? context.data_snapshot->Get(key) : nullptr;
    const bool percent = sample && sample->valid && sample->unit == "%";
    const auto title = valid ? DataLabel(key) : name;
    const auto value = valid ? FormatDataRow(context.data_snapshot, key,
        spec.data_layout == "detailed" && w >= 300) : "--";
    const double y = p + header + i * row, center = y + row / 2;
    if (i) widget::AddLine(out, p, y, p + w, y, 1, track);
    [[maybe_unused]] const bool zh = i18n::CurrentLocale() == i18n::Locale::kZhCN;
    const auto description = [&]() -> std::string {
      if (!valid) return {};
      switch (key) {
        case Key::kCpuUsage: return i18n::T(i18n::S::kUiProcessor);
        case Key::kMemoryUsage: return i18n::T(i18n::S::kUiMemory);
        case Key::kMemoryUsed: return T(S::kDataUsed);
        case Key::kMemoryTotal: return T(S::kDataTotal);
        case Key::kNetRx: return i18n::T(i18n::S::kUiInbound);
        case Key::kNetTx: return i18n::T(i18n::S::kUiOutbound);
        case Key::kProcessCount: return i18n::T(i18n::S::kUiCount);
        case Key::kProcessIoRead: return i18n::T(i18n::S::kUiRead);
        case Key::kProcessIoWrite: return i18n::T(i18n::S::kUiWrite);
        case Key::kProcessWorkingSet: return i18n::T(i18n::S::kUiWorkingSet);
        case Key::kProcessPrivateBytes: return i18n::T(i18n::S::kUiPrivate);
        case Key::kBatteryCharging: return i18n::T(i18n::S::kUiCharging);
        default: return {};
      }
    }();
    if (valid) AddCardHit(hits, p, y, w, row, "metric:" + name, title);
    const bool sub = row >= 32 && !narrow && !description.empty();
    const double line = sub ? std::min(22.0, std::floor((row - 4) / 2)) : row;
    const double label_width = narrow ? w : std::floor(w * 0.34);
    AddCardLine(out, frame, p, narrow ? y : sub ? center - line : y, label_width,
                narrow ? row * 0.4 : line, title, fonts.body.size, fonts.section.weight,
                "left", narrow ? dim : ink);
    if (sub)
      AddCardLine(out, frame, p, center, label_width, line, description, fonts.caption.size,
                  fonts.caption.weight, "left", dim);
    const double right = narrow ? w : std::floor(w * 0.4);
    const bool chart = sample && sample->valid && !narrow && row >= 32 && !context.high_contrast &&
        context.data_snapshot->history.count(key) && context.data_snapshot->history.at(key).size() >= 2;
    AddCardLine(out, frame, p + w - right, narrow ? y + row * 0.4 : y, right,
                narrow || chart ? row * 0.5 : row, value, row >= 54 ? fonts.title.size : chart ? fonts.body.size : fonts.section.size,
                fonts.section.weight, "right", sample && sample->valid ? ink : dim);
    const double x = narrow ? p : p + label_width + 4;
    const double length = narrow ? w : w - label_width - right - 8;
    if (chart) {
      // 以首个可见样本为基线；等值序列保持水平，零变化不加方向符号。
      const auto& points = context.data_snapshot->history.at(key);
      const auto [lo, hi] = std::minmax_element(points.begin(), points.end());
      const double delta = points.back() - points.front();
      const auto& tone = delta > 0 ? card.surfaces.up : card.surfaces.down;
      const auto stroke = delta == 0 ? dim : scene::Color{tone.r,tone.g,tone.b,tone.a};
      const double amplitude = std::min(24.0, row * 0.52);
      auto ordinate = [&](double v) {
        return *hi == *lo ? center : center + amplitude * (0.5 - (v - *lo) / (*hi - *lo));
      };
      const double baseline = ordinate(points.front());
      for (double dx=0; dx+3 < length; dx+=6)
        widget::AddLine(out,x+dx,baseline,x+dx+3,baseline,1,track);
      const double step = length / static_cast<double>(points.size()-1);
      const double strip = std::max(1.0, std::ceil(length / 64.0));
      for (size_t n=1; n<points.size(); ++n) {
        const double end = x + step * static_cast<double>(n);
        const double a = ordinate(points[n-1]), b = ordinate(points[n]);
        // 短竖线淡出，随后绘制连续轮廓。
        auto wash = stroke;
        wash.a = 0.25f;
        const double bottom = center + amplitude * 0.7;
        for (double dx=0; dx<step; dx+=strip) {
          const double top = a + (b-a)*dx/step;
          AddRoundRect(out,end-step+dx,top,std::min(strip,step-dx),bottom-top,0,wash);
          out->commands.back().gradient = true;
          out->commands.back().gradient_end = {stroke.r,stroke.g,stroke.b,0};
        }
        widget::AddLine(out,end-step,a,end,b,1.5,stroke);
      }
      const auto change = std::string(delta > 0 ? "+" : delta < 0 ? "−" : "") +
          (percent ? i18n::F(S::kSceneBuilder1FPercentagePoints,Format("%.1f",std::abs(delta))) :
           sample->unit == "B/s" ? HumanRate(std::abs(delta)) :
           sample->unit == "bytes" ? HumanBytes(std::abs(delta)) : Format("%.1f",std::abs(delta)));
      AddCardLine(out, frame, p+w-right, center, right, row/2, change,
                  fonts.caption.size, fonts.caption.weight, "right", stroke);
    } else if (percent) {
      const double top = narrow ? y + row - 5 : center - 2;
      AddRoundRect(out, x, top, length, 4, 2, track);
      const double fill = std::round(length * std::clamp(sample->value / 100.0, 0.0, 1.0));
      if (fill > 0) AddRoundRect(out, x, top, fill, 4, 2, accent);
    } else if (!narrow && valid && (key == Key::kNetRx || key == Key::kNetTx)) {
      AddCardLine(out, frame, x, y, length, row, key == Key::kNetRx ? "↓" : "↑",
                  fonts.section.size, fonts.section.weight, "center", accent);
    }
  }
  if (summary)
    AddCardLine(out, frame, p, p + h - summary, w, summary,
                i18n::F(S::kTodoMore, std::to_string(total - count)), fonts.caption.size,
                fonts.caption.weight, "right", dim);
}

// 功能：按天气代码构建矢量图标，不加载外部位图或字体图标。
void ForecastIcon(scene::Scene* out, double x, double y, double size, int code,
                  scene::Color ink, scene::Color accent) {
  const double u = size / 20;
  if (code == 0 || code == 1) {
    widget::AddCircle(out, x, y, 5 * u, accent);
    for (int i = 0; i < 8; ++i) {
      const double a = i * 0.7853981634;
      widget::AddLine(out, x + 7 * u * std::cos(a), y + 7 * u * std::sin(a),
                      x + 9 * u * std::cos(a), y + 9 * u * std::sin(a), 1, ink);
    }
    return;
  }
  // 单个闭合轮廓只参与一次透明度混合，失焦时云朵内部不再显示重叠边界。
  widget::AddSvgIcon(out,x-size*.5,y-size*.5,size,size,"weather-cloud",ink);
  if (code == 45 || code == 48) {
    widget::AddLine(out, x - 7 * u, y + 7 * u, x + 7 * u, y + 7 * u, 1, ink);
  } else if (code >= 51) {
    for (int i = -1; i <= 1; ++i) {
      const double dx = x + i * 5 * u;
      if ((code >= 71 && code <= 77) || code == 85 || code == 86)
        widget::AddCircle(out, dx, y + 7 * u, u, ink);
      else
        widget::AddLine(out, dx, y + 6 * u, dx - 2 * u, y + 9 * u, 1, accent);
    }
  }
}

// 功能：按真实可用高度分配实况、逐时与共用温标的多日预报。
#include "widget/atlas/atlas_cards.inc"

void BuildWeather(scene::Scene* output, const SceneContext& context, const Frame& frame,
                  std::vector<widget::HitRegion>* hits) {
  static const ui::WidgetCardTokens fallback;
  const auto& card = context.card_tokens ? *context.card_tokens : fallback;
  const auto& fonts = card.typography;
  const auto& spec = *context.widget;
  const auto* weather = context.weather;
  const auto ink = PrimaryText(spec, *context.theme), dim = MutedText(spec, *context.theme);
  const auto accent = Accent(*context.theme);
  auto rule = dim;
  rule.a *= 0.32f;
  const double p = std::min(frame.width, frame.height) >= 112 ? card.inset : card.compact_inset;
  const double w = frame.width - 2 * p, h = frame.height - 2 * p;
  if (w < 12 || h < 12) return;
  auto label = [&](double x, double y, double width, double height, const std::string& value,
                   ui::TypeStyle font, scene::Color color, const char* align = "left") {
    if (width < 4 || height < 8) return;
    AddCardLine(output, frame, x, y, width, height, value, std::min<double>(font.size, height * 0.8),
                font.weight, align, color);
  };
  const bool ready = weather && (weather->status == data::WeatherStatus::kReady ||
                                  weather->status == data::WeatherStatus::kStale);
  const bool stale = ready && weather->status == data::WeatherStatus::kStale;
  // 整卡进入详情，手动更新放在右键菜单。
  AddCardHit(hits, 0, 0, frame.width, frame.height, "weather.details", T(S::kWeatherDetails));
  const double body = h;
  if (!ready) {
    const bool failed = weather && weather->status == data::WeatherStatus::kError;
    label(p, p, w, body, T(failed ? S::kWeatherUnavailable : S::kWeatherLoading),
          fonts.body, dim, "center");
    return;
  }
  const auto& wx = *weather;
  const bool big = spec.span_columns >= 4 && spec.span_rows >= 4 && w >= 180 && body >= 172;
  const bool wide = w > body * 1.45;
  const bool tall = body > w * 1.45;
  const bool hourly = spec.weather_view == "auto" && (wide || big) && !wx.hourly.empty() && w >= 90 && body >= 40;
  const bool daily = spec.weather_view == "auto" && (tall || big) && !wx.daily.empty() && body >= 80;
  const bool side = hourly && body < 72;
  const double head = side ? body : big ? std::round(body * 0.27) :
                      hourly ? std::floor(body / 2) : daily ? std::min(76.0, body * 0.45) : body;
  const double left = side ? std::floor(w * 0.42) : w;
  const double cap = head >= 36 || stale ? 16 : 0;
  const bool pair = left >= 134 && head >= 40;
  const bool detail = !pair && head >= 64;
  std::string name = spec.weather_location.empty() ? wx.location : spec.weather_location;
  if (stale) {
    const auto updated = FormatLocalDateTimeMs(wx.fetched_at_unix_ms, false);
    name = std::string(T(S::kWeatherCached)) + " " + (updated.size() >= 16 ? updated.substr(11) : "--");
    if (left >= 160 && !wx.error.empty()) name += " · " + wx.error;
  }
  const auto temp = Format("%.0f%s", wx.temperature, wx.unit == "fahrenheit" ? "°F" : w >= 125 ? "°" : "°C");
  const auto& sun = card.surfaces.sun;
  auto icon = [&](double x, double y, double size, int code, int daylight = -1) {
    if (daylight == 0 && code >= 0 && code <= 1) {
      widget::AddSvgIcon(output,x-size*.5,y-size*.5,size,size,"moon",ink);
      return;
    }
    ForecastIcon(output, x, y, size, code, ink,
        code <= 1 ? scene::Color{sun.r,sun.g,sun.b,sun.a} : accent);
  };
  [[maybe_unused]] const bool cn_card = i18n::CurrentLocale() == i18n::Locale::kZhCN;
  // 横卡按日对齐，负数温度各占一列，降水概率缺测时留空。
  if (spec.weather_view == "auto" && wide && w >= 240 && h >= 86 && !wx.daily.empty()) {
    const double split = std::floor(w*.46);
    label(p,p,split-5,18,widget_layout::TruncateTextToWidth(name,split-5,14),{14,600},stale ? accent : ink);
    label(p,p+17,split-4,46,temp,{card.temperature_size,300},ink);
    icon(p+10,p+h-11,18,wx.code);
    label(p+24,p+h-22,split-28,22,data::WeatherProvider::CodeText(wx.code,cn_card),fonts.body,ink);
    const int rows = std::min({5,static_cast<int>(wx.daily.size()),static_cast<int>(h/21)});
    const double row = h/rows, x = p+split, right = p+w;
    for (int i=0;i<rows;++i) {
      const auto& d = wx.daily[static_cast<size_t>(i)];
      const double y = p+i*row;
      label(x,y,36,row,d.weekday < 0 ? d.date : std::string(cn_card ? i18n::T(i18n::S::kCalViewWeek) : "")+
            i18n::WeekdayShort(d.weekday),fonts.caption,ink);
      icon(x+46,y+row*.5,17,d.code);
      if (right-x>=158 && d.rain_chance>=0)
        label(x+57,y,right-x-125,row,Format("%d%%",d.rain_chance),fonts.caption,accent);
      label(right-68,y,33,row,Format("%.0f°",d.minimum),fonts.caption,dim,"right");
      label(right-34,y,34,row,Format("%.0f°",d.maximum),fonts.caption,ink,"right");
    }
    return;
  }
  const bool rain = spec.weather_view == "rain";
  const bool days = spec.weather_view == "daily";
  if (rain || days || spec.weather_view == "hourly") {
    [[maybe_unused]] const bool cn = i18n::CurrentLocale() == i18n::Locale::kZhCN;
    const double title = h >= 54 ? 20 : 0;
    const double foot = rain && h >= 82 ? 20 : 0;
    if (title) label(p, p, w, title, name, fonts.section, stale ? accent : ink);
    const double space = h - title - foot;
    const int total = static_cast<int>(days ? wx.daily.size() : wx.hourly.size());
    const bool horizontal = w >= 160 && w > space * 1.35 && space >= 48;
    const int count = std::min({total, days ? 7 : 8, std::max(1, static_cast<int>(
        horizontal ? w / (days ? 58 : 42) : space / (w < 86 ? 40 : 22)))});
    if (!count) label(p, p + title, w, space, "—", fonts.body, dim, "center");
    for (int i = 0; i < count; ++i) {
      const auto idx = static_cast<size_t>(i);
      const auto time = days ? wx.daily[idx].date : wx.hourly[idx].time;
      const auto code = days ? wx.daily[idx].code : wx.hourly[idx].code;
      const auto val = days ? Format("%.0f/%.0f°", wx.daily[idx].minimum, wx.daily[idx].maximum)
          : rain ? (wx.hourly[idx].rain_chance < 0 ? std::string("—") : Format("%d%%", wx.hourly[idx].rain_chance))
                 : Format("%.0f°", wx.hourly[idx].temperature);
      if (horizontal) {
        const double cell = w / count, x = p + cell * i, y = p + title;
        label(x, y, cell, 16, time, fonts.caption, dim, "center");
        icon(x + cell * .5, y + space * .5, std::min(24., space - 32), code);
        label(x, y + space - 16, cell, 16, val, fonts.caption, ink, "center");
      } else {
        const double row = space / count, y = p + title + row * i;
        if (w < 86) {
          if (row >= 30) label(p, y, w, row / 2, time, fonts.caption, dim, "center");
          label(p, y + (row >= 30 ? row / 2 : 0), w, row >= 30 ? row / 2 : row, val, fonts.body, ink, "center");
        } else {
          label(p, y, 40, row, time, fonts.caption, dim);
          if (w >= 118) icon(p + w * .45, y + row * .5, std::min(18., row * .8), code);
          label(p + w * .5, y, w * .5, row, val, fonts.caption, ink, "right");
        }
      }
    }
    if (foot) label(p, p + h - foot, w, foot, wx.wind_speed < 0 ? "—" :
        i18n::F(S::kSceneBuilderWind1FKmH,Format("%.1f",wx.wind_speed)), fonts.caption, ink);
    return;
  }
  const auto range = wx.daily.empty() ? std::string("—") : Format("%.0f° / %.0f°", wx.daily_maximum, wx.daily_minimum);
  const auto condition = data::WeatherProvider::CodeText(wx.code,
      i18n::CurrentLocale() == i18n::Locale::kZhCN);
  const bool square = !hourly && !daily && left >= 88 && head >= 94;
  const ui::TypeStyle place{14,600};
  label(p, p, pair && !stale ? left - 72 : left, cap, widget_layout::TruncateTextToWidth(name,pair && !stale ? left-72 : left,place.size), place, stale ? accent : ink);
  const double main_h = square ? std::min(52., head-cap-42) : head-cap-(detail ? 18 : 0);
  label(p, p + cap - (square ? 4 : 0), pair ? left / 2 : detail && !square ? left - 26 : left, main_h, temp,
        {card.temperature_size, 300}, ink, left < 70 ? "center" : "left");
  [[maybe_unused]] const bool zh = i18n::CurrentLocale() == i18n::Locale::kZhCN;
  const auto limits = wx.daily.empty() ? std::string("—") : i18n::F(S::kSceneBuilderH0FL0F,Format("%.0f",wx.daily_maximum),Format("%.0f",wx.daily_minimum));
  if (square && !wx.daily.empty() && wx.daily.front().rain_chance>=0 && w>=110) {
    const auto& day=wx.daily.front();
    const auto weekday=day.weekday>=0 && day.weekday<7 ? i18n::WeekdayLong(day.weekday) : day.date;
    icon(p+10,p+head-27,18,wx.code,wx.daylight);
    label(p,p+head-17,w,20,weekday+i18n::F(S::kSceneBuilderRainD,std::to_string(day.rain_chance)),{12,600},ink);
  } else if (square) {
    icon(p + 10, p + head - 32, 20, wx.code, wx.daylight);
    label(p + 26, p + head - 42, w - 26, 20, condition, fonts.body, ink);
    label(p, p + head - 20, w, 20, limits, fonts.body, ink);
  } else if (pair) {
    const double y = p + (stale ? cap : 0);
    const double high = head - (y - p);
    const bool room = high >= 58;
    icon(p + left - 10, y + 10, 20, wx.code, wx.daylight);
    label(p + left / 2, y + (room ? 20 : 0), left / 2 - (room ? 0 : 24), 18, condition,
          fonts.caption, ink, "right");
    label(p + left / 2, y + (room ? 38 : 18), left / 2, high - (room ? 38 : 18),
          limits, fonts.body, ink, "right");
  } else if (detail) {
    icon(p + left - 12, p + cap + main_h / 2, 22, wx.code, wx.daylight);
    if (left >= 96) label(p, p + head - 18, 38, 18, condition, fonts.caption, ink);
    label(p, p + head - 18, left, 18, range, fonts.caption, dim, "right");
  }
  const bool summary = big && hourly && body >= 260 && !wx.hourly.empty();
  if (summary) {
    widget::AddLine(output,p,p+head,p+w,p+head,1,rule);
    icon(p+9,p+head+13,16,wx.hourly.front().code);
    const int chance = wx.hourly.front().rain_chance;
    label(p+24,p+head,w-24,26,chance < 0 ? condition :
          i18n::F(S::kSceneBuilderRainD2,std::to_string(chance)),fonts.caption,ink);
  }
  const double end = big && daily ? std::round(body * (summary ? .58 : .51)) : body;
  if (hourly) {
    const double x = p + (side ? left : 0), y = p + (side ? 0 : head) + (summary ? 26 : 0);
    const double width = w - (side ? left : 0), height = end - (side ? 0 : head) - (summary ? 26 : 0);
    if (!side) widget::AddLine(output, p, y, p + w, y, 1, rule);
    const int count = std::min({6, static_cast<int>(wx.hourly.size()),
                                std::max(1, static_cast<int>(width / 30))});
    for (int i = 0; i < count; ++i) {
      const auto& hour = wx.hourly[static_cast<size_t>(i)];
      const double cell = width / count, start = x + cell * i;
      label(start, y + 1, cell, 15, hour.time, fonts.caption, dim, "center");
      if (height >= 38) icon(start + cell / 2, y + height / 2,
                                    std::min(18.0, height - 30), hour.code, hour.daylight);
      label(start, y + height - 15, cell, 15, Format("%.0f°", hour.temperature),
            fonts.caption, ink, "center");
    }
  }
  if (!daily) return;
  const double top = hourly ? end : head;
  const int count = std::min({5, static_cast<int>(wx.daily.size()),
                              static_cast<int>((body - top) / (w < 80 ? 32 : 18))});
  if (!count) return;
  double low = wx.daily.front().minimum, high = wx.daily.front().maximum;
  for (int i = 0; i < count; ++i) {
    const auto& d = wx.daily[static_cast<size_t>(i)];
    low = std::min(low, d.minimum);
    high = std::max(high, d.maximum);
  }
  widget::AddLine(output, p, p + top, p + w, p + top, 1, rule);
  const double row = (body - top) / count;
  for (int i = 0; i < count; ++i) {
    const auto& d = wx.daily[static_cast<size_t>(i)];
    const double y = p + top + i * row, mid = y + row / 2;
    const auto date = d.weekday >= 0 ? std::string(zh ? i18n::T(i18n::S::kCalViewWeek) : "") + i18n::WeekdayShort(d.weekday) : d.date;
    label(p, y, std::min(40.0, w), w < 80 ? row / 2 : row, date, fonts.caption, ink);
    if (w < 154) {
      label(p, w < 80 ? mid : y, w, w < 80 ? row / 2 : row,
            Format("%.0f/%.0f°", d.minimum, d.maximum), fonts.caption, dim, "right");
      continue;
    }
    icon(p + 52, mid, 16, d.code);
    label(p + 62, y, 32, row, Format("%.0f°", d.minimum), fonts.caption, dim, "right");
    label(p + w - 32, y, 32, row, Format("%.0f°", d.maximum), fonts.caption, ink, "right");
    const double start = p + 100, track = w - 138;
    const double scale = high > low ? (track - 4) / (high - low) : 0;
    AddRoundRect(output, start, mid - 2, track, 4, 2, rule);
    AddRoundRect(output, start + (high > low ? (d.minimum - low) * scale : (track - 4) / 2),
                 mid - 2, 4 + (d.maximum - d.minimum) * scale, 4, 2, accent);
    const auto& mint = card.surfaces.mint;
    output->commands.back().gradient = true;
    output->commands.back().gradient_end = {mint.r,mint.g,mint.b,mint.a};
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
  if (UsesDirectWidgetControls(widget.type) || widget::Handles(widget.type)) return false;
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
    analog.alternate_style = widget.alternate_style;
    analog.settings_json = std::string("{\"hide_second_hand\":") +
        (!widget.clock_show_seconds ? "true" : "false") + ",\"hide_numbers\":" +
        (widget.clock_hide_numbers ? "true}" : "false}");
    widget::UiContext clock;
    clock.widget = &analog;
    clock.card_tokens = context.card_tokens;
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

  const bool ticks = (widget.clock_face == "ticks" || widget.clock_face == "auto") && widget.span_columns >= 2 &&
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
    for (int i = 0; i < 60; ++i) {
      const double a = i * 6.283185307179586 / 60;
      const double dx = std::sin(a), dy = -std::cos(a);
      const double scale = std::pow(std::pow(dx, 6) + std::pow(dy, 6), -1.0 / 6);
      const double x = frame.width/2 + dx * (frame.width/2 - 8) * scale;
      const double y = frame.height/2 + dy * (frame.height/2 - 8) * scale;
      const double run = i % 5 == 0 ? 6 : 4;
      widget::AddLine(output, x, y, x-dx*run, y-dy*run, i % 5 == 0 ? 2 : 1.4,
                      i <= local.tm_min ? time_color : secondary);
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
  // 日期与星期分别保留。窄卡片优先换行，避免短日期覆盖星期。
  std::string weekday;
  if(!split && full && valid && widget.clock_show_date &&
     widget_layout::EstimateTextWidthDip(detail,12)>width-8){
    detail=i18n::ShortDate(local.tm_year+1900,local.tm_mon+1,local.tm_mday);
    if(widget.clock_show_weekday)weekday=i18n::WeekdayLong((local.tm_wday+6)%7);
  }
  const double label_height = detail.empty()?0:weekday.empty()?std::min(22.,height*.28):std::min(34.,height*.36);
  const double main_height = height - label_height;
  auto caption=[&](double y,double line,const std::string& text,const char* align){
    if(text.empty() || line<=0)return;
    AddText(output,padding,y,width,line,text,std::min(12.,line*.72),
            500,align,secondary,frame.family,false);
    output->commands.back().fit_clock_line=true;
  };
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
    caption(padding,label_height,detail,"center");
    return;
  }
  const double size = (ticks || widget.font_size <= 0) ? main_height*0.72 : std::min(frame.base, main_height * 0.72);
  std::string value = full && valid ? ClockTimeText(widget, local) : short_time;
  const double min_time_size = std::min(17.0, size);
  if (widget_layout::EstimateTextWidthDip(value, min_time_size) > width) value = short_time;
  const std::string clock_align = ticks || widget.clock_face == "auto" || widget.clock_face == "ticks" ? "center" : AlignNameForClock(widget.align);
  if(ticks && value==short_time && !widget.clock_show_seconds){
    AddCompactLine(output,frame,padding,padding,width,main_height,value,
                   std::min(size,width/3.05),700,time_color,"center",6);
    value.clear();
  }
  if (ticks && widget.clock_show_seconds && valid && widget.clock_24h &&
      (widget.clock_format.empty() || widget.clock_format == "%H:%M:%S")) {
    AddCompactLine(output, frame, padding, padding + main_height*0.08, width, main_height*0.66,
                   short_time, std::min(size, width / 2.95), 700, time_color, "center", 6);
    AddCompactLine(output, frame, padding, padding + main_height*0.72, width, main_height*0.2,
                   Format("%02d", local.tm_sec), std::min(16.,main_height*.19), 600, secondary, "center", 6);
    value.clear();
  }
  AddCompactLine(output, frame, padding, padding, width, main_height,
                 value, size, ticks ? 700 : widget.font_weight, time_color, clock_align.c_str(), 6);
  const double line=weekday.empty()?label_height:label_height/2;
  caption(padding+main_height,line,detail,clock_align.c_str());
  caption(padding+main_height+line,line,weekday,clock_align.c_str());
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
  const bool data_rows = content.use_rows &&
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
    AddRoundRect(output, inset, inset + header_h + row_h, content_w, 1, 0,
                 ToScene(context.theme->muted, 0.28));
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

static scene::Scene BuildWidgetContents(const SceneContext& context,
                              std::vector<widget::HitRegion>* hits, int64_t* next_update_ms) {
  if (hits) hits->clear();
  if (next_update_ms) {
    *next_update_ms = context.widget ? NextWidgetDeadlineMs(*context.widget, context.now_unix_ms) : 0;
  }
  scene::Scene output;
  output.clear = scene::Color{0, 0, 0, 0};
  if (!context.widget || !context.theme) return output;
  config::Theme backdrop_theme;
  SceneContext local = context;
  backdrop_theme = *context.theme;
  if (context.high_contrast) {
    local.wallpaper_backdrop = false;
  } else if (context.widget_light_mode) {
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
  if (local.wallpaper_backdrop) {
    if (widget.type == config::WidgetType::kGlass) {
      const bool gaussian = widget::Settings(widget).GetString("mode", "glass", 12) == "plain";
      backdrop_theme.surface.a = gaussian ? 0.40f : 0.30f;
    } else {
      backdrop_theme.surface.a = context.widget_light_mode ? 0.56f : 0.50f;
    }
  }
  // 组件专属纸面、环境色和深色监控面板。壁纸仍由宿主在背后独立采样。
  static const ui::WidgetCardTokens defaults;
  const auto& card = context.card_tokens ? *context.card_tokens : defaults;
  const auto& palette = card.surfaces;
  const auto material = config::ResolveMaterial(widget, context.settings ? context.settings->glass.mode : "glass");
  const bool solid = material == "solid" || context.high_contrast;
  if (solid) local.wallpaper_backdrop = false;
  const bool paper =
      widget.type == config::WidgetType::kClock ||
      widget.type == config::WidgetType::kAnalogClock || widget.type == config::WidgetType::kNote ||
      widget.type == config::WidgetType::kTodo || widget.type == config::WidgetType::kTimetable ||
      widget.type == config::WidgetType::kDate || widget.type == config::WidgetType::kSchedule ||
      widget.type == config::WidgetType::kCalendar || widget.type == config::WidgetType::kTranslate;
  const bool forecast = widget.type == config::WidgetType::kWeather;
  const bool monitor = widget.type == config::WidgetType::kData;
  if(monitor || widget.type==config::WidgetType::kAiChat)backdrop_theme.accent=context.theme->accent;
  const bool styled = !context.high_contrast && (paper || forecast);
  ui::Color end_color{};
  if (styled) {
    auto color = [](ui::Color c) { return config::Color{c.r, c.g, c.b, c.a}; };
    const bool light = paper && context.widget_light_mode;
    backdrop_theme.text = color(light ? palette.ink : palette.white);
    backdrop_theme.muted = color(forecast ? palette.mist : light ? palette.gray : card.dark.secondary);
    backdrop_theme.accent = color(paper ? palette.red : palette.ice);
    backdrop_theme.corner_radius = card.radius;
    backdrop_theme.surface = color(light ? palette.paper : palette.charcoal);
    if (!light && (widget.type == config::WidgetType::kClock ||
                   widget.type == config::WidgetType::kAnalogClock))
      backdrop_theme.surface = color(palette.ink);
    if (forecast) {
      const int code = context.weather ? context.weather->code : 3;
      const bool dark_sky = context.weather && context.weather->daylight == 0;
      backdrop_theme.surface = color(dark_sky ? palette.night : code >= 3 ? palette.rain : palette.blue);
      end_color = dark_sky ? palette.storm : code >= 3 ? palette.storm : palette.sky;

    }
  }
  if (!context.high_contrast && (widget.type != config::WidgetType::kGlass || solid)) {
    // 天气专属渐变的两个端点共享底板透明度，实色时不透出桌面。
    if (forecast && solid) backdrop_theme.surface.a=1.f;
    if (!forecast) {
      if (solid || !local.wallpaper_backdrop)
        backdrop_theme.surface.a = 1;
      else if (material == "tinted")
        backdrop_theme.surface.a = card.glass_tinted;
      else
        backdrop_theme.surface.a = material == "plain"         ? card.glass_plain
                                   : context.widget_light_mode ? card.glass_light
                                                               : card.glass_dark;
    }
    if (widget.type == config::WidgetType::kPomodoro) {
      const auto phase = widget.pomodoro_phase == "short" ? palette.down :
                         widget.pomodoro_phase == "long" ? palette.blue : palette.red;
      backdrop_theme.accent = {phase.r, phase.g, phase.b, phase.a};
    }
    if (material == "tinted" || (solid && widget.type == config::WidgetType::kPomodoro)) {
      const auto& phase = backdrop_theme.accent;
      auto& bg = backdrop_theme.surface;
      bg.r += (phase.r - bg.r) * card.phase_tint;
      bg.g += (phase.g - bg.g) * card.phase_tint;
      bg.b += (phase.b - bg.b) * card.phase_tint;
    }
  }
  // 只校正默认玻璃底板。照片、天气、专属配色和用户显式填色不受影响。
  const bool clear_glass = local.wallpaper_backdrop && material == "glass" && !forecast &&
      widget.background_color.empty() && !(widget.type == config::WidgetType::kGlass &&
      widget::Settings(widget).GetString("mode", "glass", 12) == "plain");
  if (clear_glass) {
    const float neutral = context.widget_light_mode ? 1.f : .035f;
    backdrop_theme.surface = {neutral, neutral, neutral,
                              context.widget_light_mode ? card.glass_light : card.glass_dark};
  }
  auto tint = [&](scene::Scene& scene) {
    if (clear_glass) return;
    if (scene.commands.empty() || context.high_contrast) return;
    if (widget.type == config::WidgetType::kCountdown && widget.background_color.empty()) {
      auto& panel = scene.commands.back();
      panel.gradient = true;
      panel.gradient_end = widget::Mix(panel.color, Accent(backdrop_theme), .24);
      panel.gradient_end.a = panel.color.a;
      return;
    }
    if (!styled || !widget.background_color.empty()) return;
    if (paper) {
      if (context.widget_light_mode || widget.type == config::WidgetType::kClock ||
          widget.type == config::WidgetType::kAnalogClock || material == "tinted") return;
      end_color = widget.type == config::WidgetType::kNote ?
          ui::Color{.118f,.118f,.118f,1} : ui::Color{.18f,.18f,.18f,1};
    }
    auto& panel = scene.commands.back();
    panel.gradient = true;
    panel.gradient_end = {end_color.r, end_color.g, end_color.b, panel.color.a};
  };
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
  if(monitor && widget.span_columns>=2 && widget.span_rows>=2) {
#include "widget/cards/monitor_card.inc"
    return output;
  }
  if(widget.type==config::WidgetType::kOrganizer){
    const Frame frame=MakeFrame(widget,theme);
    AddRoundRect(&output,0,0,frame.width,frame.height,frame.radius,PanelColor(widget,theme));
    tint(output);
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
    if (widget.panel) tint(output);
    BuildCompactCard(&output, local, frame, MakeCompactCardContent(local));
    if (widget.type == config::WidgetType::kData) {
      const bool single = (widget.span_columns == 1 && widget.span_rows == 1) || widget.rows.size() == 1;
      const bool horizontal = widget.span_rows == 1 && !single;
      const double dx = horizontal ? frame.width/2 : frame.width;
      const double dy = horizontal || single ? frame.height : frame.height/2;
      for (size_t i=0; i<(single ? 1u : 2u); ++i) {
        const std::string name = widget.rows.empty() ? (i ? "memory.usage" : "cpu.usage") : widget.rows[i];
        AddCardHit(hits, horizontal && i ? dx : 0, !horizontal && i ? dy : 0,
                   dx, dy, "metric:"+name, name);
      }
    }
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
    ui.stopwatch_elapsed = context.stopwatch_elapsed;
    ui.stopwatch_running = context.stopwatch_running;
    ui.settings = context.settings;
    ui.now_ms = context.now_unix_ms;
    ui.width = widget.width;
    ui.height = widget.height;
    ui.columns = std::max(1, widget.span_columns);
    ui.rows = std::max(1, widget.span_rows);
    ui.wallpaper_backdrop = local.wallpaper_backdrop;
    ui.neutral_glass = clear_glass;
    ui.build_child = context.build_child;
    ui.widget_light_mode = context.widget_light_mode;
    ui.card_tokens = context.card_tokens;
    ui.ai_snapshot = context.ai_view;
    ui.image_cache = context.image_cache;
    ui.audio_snapshot = context.audio_snapshot;
    ui.brightness_snapshot = context.brightness_snapshot;
    ui.desktop_icons_visible = context.desktop_icons_visible;
    ui.folder_snapshot = context.folder_snapshot;
    ui.media_snapshot = context.media_snapshot;
    ui.recent_tracks = context.recent_tracks;
    ui.clipboard_snapshot = context.clipboard_snapshot;
    ui.glass_material_ok = context.glass_material_ok;
    ui.glass_material_error = context.glass_material_error;
    widget::BuildResult built = widget::Build(ui);
    built.scene.clear = scene::Color{0, 0, 0, 0};
    if (hits) *hits = std::move(built.hits);
    if (next_update_ms) *next_update_ms = built.next_update_ms;
    return built.scene;
  }
  const Frame frame = MakeFrame(widget, theme);
  const bool panel = widget.type == config::WidgetType::kRect ? false : widget.panel;
  if (panel) {
    AddRoundRect(&output, 0, 0, frame.width, frame.height, frame.radius,
                 PanelColor(widget, theme));
    tint(output);
  }

  if(widget.type==config::WidgetType::kScreenTime) {
#include "widget/cards/usage_card.inc"
    return output;
  }
  if(widget.type==config::WidgetType::kMap || widget.type==config::WidgetType::kStocks) {
    BuildAtlas(&output,local,frame,hits);
    return output;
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
        command.width = frame.width;
        command.height = frame.height;
        command.radius = frame.radius;
        command.image = widget.image;
        command.opacity = widget.image_opacity;
        command.fit = widget.image_fit;
        output.commands.push_back(std::move(command));
      } else {
        AddText(&output, frame.padding, frame.padding, frame.width - frame.padding * 2,
                frame.height - frame.padding * 2, T(S::kTypeImage), frame.base, 400, "center",
                MutedText(widget, theme), frame.family);
      }
      break;
    }
    case config::WidgetType::kData:
      BuildSystemRows(&output, local, frame, hits);
      break;
    case config::WidgetType::kPlugin: {
      if (context.plugin_scene) {
        output.commands.insert(output.commands.end(), context.plugin_scene->commands.begin(),
                               context.plugin_scene->commands.end());
        if (context.plugin_scene->clear.a > 0) output.clear = context.plugin_scene->clear;
      } else {
        const std::string message =
            context.plugin_status.empty() || context.plugin_status == "starting" || context.plugin_status == "ready"
                ? T(S::kPluginPending)
                : std::string(T(S::kPluginError)) + " · " + context.plugin_status;
        AddText(&output, frame.padding, frame.padding, frame.width - frame.padding * 2,
                frame.height - frame.padding * 2, message, std::min(12.0, frame.base), 400,
                "center", MutedText(widget, theme), frame.family);
      }
      break;
    }
    case config::WidgetType::kNote:
      if (local.content) BuildNote(&output, local, frame, hits);
      break;
    case config::WidgetType::kTodo:
      BuildTodo(&output, local, frame, hits);
      break;
    case config::WidgetType::kCalendar:
      if (local.content) BuildCalendar(&output, local, frame, hits);
      break;
    case config::WidgetType::kCountdown:
      BuildCountdown(&output, local, frame, hits);
      break;
    case config::WidgetType::kPomodoro:
      BuildPomodoro(&output, local, frame, hits);
      break;
    case config::WidgetType::kQuickLaunch:
      BuildQuickLaunch(&output, local, frame, hits);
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
  if (!context.content && widget.type != config::WidgetType::kWeather &&
      widget.type != config::WidgetType::kData) {
    AddText(&output, frame.padding, frame.height / 2 - 10, frame.width - frame.padding * 2,
            20, T(S::kStatusUnavailable), 11, 400, "center", MutedText(widget, theme),
            frame.family, false);
  }
  return output;
}
// 桌面和设置预览共享文字覆盖，图标字体与原始布局保留。
scene::Scene BuildWidgetScene(const SceneContext& context,std::vector<widget::HitRegion>* hits,int64_t* next_update_ms){
  auto result=BuildWidgetContents(context,hits,next_update_ms);
  if(!context.widget || !context.theme || context.high_contrast)return result;
  const auto& spec=*context.widget;
  for(auto& cmd:result.commands){
    if(cmd.op!=scene::Op::kText || cmd.font_family=="Segoe MDL2 Assets" ||
       cmd.font_family=="Segoe Fluent Icons" || cmd.font_family=="Segoe UI Emoji")continue;
    if(!spec.font_family.empty())cmd.font_family=spec.font_family;
    if(spec.font_size>0 && spec.type!=config::WidgetType::kText)
      cmd.font_size=std::min(cmd.font_size*spec.font_size/13.,std::max(6.,cmd.height*.9));
    if(!spec.text_color.empty())cmd.color=PrimaryText(spec,*context.theme);
  }
  return result;
}


int64_t NextWidgetDeadlineMs(const config::Widget& widget, int64_t now_unix_ms) {
  if (widget::Handles(widget.type)) {
    switch (widget.type) {
      case config::WidgetType::kStopwatch: return 100;
      case config::WidgetType::kAnalogClock: return 1000;
      // App 的跨日检查统一更新日期及容器内容。
      case config::WidgetType::kDate: return 0;
      case config::WidgetType::kSchedule: return 60000;
      case config::WidgetType::kTranslate:
        return std::max<int64_t>(1000, calendar::MillisecondsUntilNextLocalMidnight(now_unix_ms));
      case config::WidgetType::kQuote:
        return 60000;
      case config::WidgetType::kSlideshow:
        return widget.alternate_style &&
                       widget::Settings(widget).GetNumber("started", 0, 0, 4102444800000.0) > 0
                   ? 1000
                   : 0;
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
  return type == config::WidgetType::kScreenTime || type == config::WidgetType::kMap || type == config::WidgetType::kStocks ||
         type == config::WidgetType::kCountdown || type == config::WidgetType::kPomodoro ||
         type == config::WidgetType::kWeather || type == config::WidgetType::kMedia ||
         type == config::WidgetType::kTodo || type == config::WidgetType::kCalendar ||
         type == config::WidgetType::kGroup || config::IsStack(type) ||
         type == config::WidgetType::kNote || type == config::WidgetType::kQuickLaunch;
}

bool HitTestWidget(const config::Widget& widget, const config::Theme& theme,
                   const content::Store& content, const config::UserSettings& settings,
                   const CalendarView& view, double x, double y, std::string* action) {
  if (!action) return false;
  action->clear();
  SceneContext context;
  context.widget = &widget;
  context.theme = &theme;
  context.content = &content;
  context.settings = &settings;
  context.now_unix_ms = NowUnixMs();
  context.calendar = view;

  switch (widget.type) {
    case config::WidgetType::kNote:
    case config::WidgetType::kQuickLaunch:
    case config::WidgetType::kTodo:
    case config::WidgetType::kWeather:
    case config::WidgetType::kCountdown:
    case config::WidgetType::kCalendar:
    case config::WidgetType::kPomodoro: {
      std::vector<widget::HitRegion> hits;
      BuildWidgetScene(context, &hits);
      for (auto it = hits.rbegin(); it != hits.rend(); ++it) {
        if (x >= it->x && x < it->x + it->width && y >= it->y && y < it->y + it->height) {
          *action = it->action;
          return true;
        }
      }
      return false;
    }
    case config::WidgetType::kTemplate:
      return false;
    default:
      return false;
  }
}

}  // namespace dw::app
