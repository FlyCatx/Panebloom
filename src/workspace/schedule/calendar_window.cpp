// Show 打开日历，Rebuild 更新日期网格，OnPaint 绘制日程和导航。
// 窗口和控件由创建线程管理，宿主传入的服务在窗口存续期间保持有效。
#include "widget/content_labels.h"
#include "workspace/schedule/calendar_window.h"
#include "workspace/shared/workspace_rail.h"
#include "workspace/shared/input_dialog.h"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <numbers>

#include "common/strings.h"
#include "config/settings.h"
#include "content/content_store.h"
#include "i18n/localization.h"
#include "ui/controls.h"

namespace dw::app {
namespace {

// 功能：按字符数估算分段宽度。真实实现应改为 canvas.MeasureText，
// 这里保留估算以便在没有绘制目标的 Rebuild 阶段也能排出稳定矩形。
float EstimateTextWidth(float size, int chars) {
  return size * static_cast<float>(chars) * 1.05f;
}

// 以北京时间午夜为边界，太阳视黄经跨过每个 15 度刻度即为节气。
// 近似式限于现代日历，节日只作提示，不写入用户日程或推断法定调休。
std::string Almanac(calendar::Date date, const std::string& lunar) {
  if (date.month == 1 && date.day == 1) return i18n::T(i18n::S::kCalendarWindowNewYearSDay);
  if (date.month == 5 && date.day == 1) return i18n::T(i18n::S::kCalendarWindowLaborDay);
  if (date.month == 10 && date.day == 1) return i18n::T(i18n::S::kCalendarWindowNationalDay);
  if (lunar == i18n::T(i18n::S::kCalendarWindow11)) return i18n::T(i18n::S::kCalendarWindowSpringFestival);
  if (lunar == i18n::T(i18n::S::kCalendarWindow115)) return i18n::T(i18n::S::kCalendarWindowLanternFestival);
  if (lunar == i18n::T(i18n::S::kCalendarWindow55)) return i18n::T(i18n::S::kCalendarWindowDragonBoatFestival);
  if (lunar == i18n::T(i18n::S::kCalendarWindow815)) return i18n::T(i18n::S::kCalendarWindowMidAutumnFestival);
  if (date.year < 1901 || date.year > 2099) return {};
  using namespace std::chrono;
  const sys_days day = year{date.year}/unsigned(date.month)/unsigned(date.day);
  const double offset = double((day - sys_days{year{2000}/1/1}).count()) - .5 - 8./24;
  const auto sector = [](double t) {
    const double g = (357.529 + .98560028*t)*std::numbers::pi/180;
    return int(floor((280.459 + .98564736*t + 1.915*sin(g) + .020*sin(2*g))/15));
  };
  int index = sector(offset+1);
  if (sector(offset) == index) return {};
  const char* terms[]{i18n::T(i18n::S::kCalendarWindowSpringEquinox),i18n::T(i18n::S::kCalendarWindowQingming),i18n::T(i18n::S::kCalendarWindowGrainRain),i18n::T(i18n::S::kCalendarWindowStartOfSummer),i18n::T(i18n::S::kCalendarWindowGrainBuds),i18n::T(i18n::S::kCalendarWindowGrainInEar),
    i18n::T(i18n::S::kCalendarWindowSummerSolstice),i18n::T(i18n::S::kCalendarWindowMinorHeat),i18n::T(i18n::S::kCalendarWindowMajorHeat),i18n::T(i18n::S::kCalendarWindowStartOfAutumn),i18n::T(i18n::S::kCalendarWindowEndOfHeat),i18n::T(i18n::S::kCalendarWindowWhiteDew),i18n::T(i18n::S::kCalendarWindowAutumnEquinox),i18n::T(i18n::S::kCalendarWindowColdDew),i18n::T(i18n::S::kCalendarWindowFrostDescent),i18n::T(i18n::S::kCalendarWindowStartOfWinter),
    i18n::T(i18n::S::kCalendarWindowLightSnow),i18n::T(i18n::S::kCalendarWindowHeavySnow),i18n::T(i18n::S::kCalendarWindowWinterSolstice),i18n::T(i18n::S::kCalendarWindowMinorCold),i18n::T(i18n::S::kCalendarWindowMajorCold),i18n::T(i18n::S::kCalendarWindowStartOfSpring),i18n::T(i18n::S::kCalendarWindowRainWater),i18n::T(i18n::S::kCalendarWindowAwakeningOfInsects)};
  return terms[(index%24+24)%24];
}

std::string DayKey(const calendar::Date& date) { return calendar::FormatDate(date); }

// 功能：分段索引到文案 ID。顺序与界面上“日 周 月 年”一致。
i18n::S SegmentLabelId(size_t index) {
  switch (index) {
    case 0:
      return i18n::S::kCalViewDay;
    case 1:
      return i18n::S::kCalViewWeek;
    case 2:
      return i18n::S::kCalViewMonth;
    default:
      return i18n::S::kCalViewYear;
  }
}

// 功能：从 "YYYY-MM-DD HH:MM" 取出日号与当日分钟数。片段文本由 agenda_query 生成，
// 这里仍做严格校验，避免未来数据来源变化后静默画出错位方块。
bool MinutesOf(const std::string& text, int* day_of_month, int* minutes) {
  if (!day_of_month || !minutes) return false;
  if (text.size() < 16 || text[10] != ' ' || text[13] != ':') return false;
  const size_t digits[] = {8, 9, 11, 12, 14, 15};
  for (size_t index : digits) {
    if (text[index] < '0' || text[index] > '9') return false;
  }
  *day_of_month = (text[8] - '0') * 10 + (text[9] - '0');
  *minutes = ((text[11] - '0') * 10 + (text[12] - '0')) * 60 + (text[14] - '0') * 10 +
             (text[15] - '0');
  return true;
}

// 功能：判断议程条目是否对当前分类显隐可见。
bool ItemVisible(const content::AgendaItem& item,
                 const std::map<std::string, bool>& category_visible) {
  const auto found = category_visible.find(
      item.source_kind == content::AgendaSourceKind::kTask ? ":tasks" : item.category_id);
  return found == category_visible.end() ? true : found->second;
}

}  // namespace

CalendarWindow::CalendarWindow(content::Store* store, const config::UserSettings* settings,
                               ui::WorkspaceTokens workspace_tokens, ui::ThemePreference theme,
                               std::string accent, CalendarCallbacks callbacks)
    : store_(store),
      settings_(settings),
      workspace_tokens_(std::move(workspace_tokens)),
      theme_preference_(theme),
      accent_(std::move(accent)),
      callbacks_(std::move(callbacks)) {
  today_ = calendar::TodayLocal();
  selected_ = today_;
  SetModelMonthFromDate(selected_);
}

CalendarWindow::~CalendarWindow() = default;

bool CalendarWindow::Show(HWND owner, const RECT& physical_rect, UINT dpi, std::string* error) {
  (void)dpi;  // 实际 DPI 由平台在创建后给出，避免两处换算不一致。
  auto options = WorkspaceOptions(L"DesktopWidgetCalendarWindow");
  options.title = Utf8ToUtf16(i18n::T(i18n::S::kCalWindowTitle));
  options.width_dip = 936;
  options.height_dip = 600;
  options.min_width_dip = 640;
  options.min_height_dip = 460;
  options.tiling = true;
  if (!Create(owner, options, error)) return false;

  SetWindowPos(hwnd(), nullptr, physical_rect.left, physical_rect.top,
               physical_rect.right - physical_rect.left, physical_rect.bottom - physical_rect.top,
               SWP_NOZORDER | SWP_NOACTIVATE);
  SetTheme(theme_preference_, accent_);
  Rebuild();
  Invalidate();
  return true;
}

void CalendarWindow::Refresh() {
  agenda_.items.clear();
  Rebuild();
  Invalidate();
}

void CalendarWindow::SetView(CalendarViewMode view) {
  if (view_ == view) return;
  view_ = view;
  // 切视图不丢选择：只把浏览月份拉回选中日期所在月。
  SetModelMonthFromDate(selected_);
  Refresh();
}

void CalendarWindow::SetSelectedDate(const calendar::Date& date) {
  if (!date.valid()) return;
  selected_ = date;
  SetModelMonthFromDate(date);
  Refresh();
}

void CalendarWindow::SetModelMonth(int year, int month) {
  if (year < 1900 || year > 9998 || month < 1 || month > 12) return;
  model_year_ = year;
  model_month_ = month;
  Refresh();
}

void CalendarWindow::SetCategoryVisible(const std::string& category_id, bool visible) {
  category_visible_[category_id] = visible;
  Refresh();
}

bool CalendarWindow::CategoryVisible(const std::string& category_id) const {
  const auto found = category_visible_.find(category_id);
  return found == category_visible_.end() ? true : found->second;
}

void CalendarWindow::SetLunarProvider(
    std::function<std::string(const calendar::Date&)> provider) {
  lunar_provider_ = std::move(provider);
  Refresh();
}

void CalendarWindow::SetModelMonthFromDate(const calendar::Date& date) {
  if (!date.valid()) return;
  model_year_ = date.year;
  model_month_ = date.month;
}

ui::TextStyle CalendarWindow::Style(float size, int weight) const {
  ui::TextStyle style;
  style.family = tokens().typography.cjk_family;
  style.size = size;
  style.weight = weight;
  return style;
}

ui::RectF CalendarWindow::CellRect(int index) const {
  return ui::GridCellRect(layout_, index);
}

std::vector<const content::AgendaItem*> CalendarWindow::VisibleItemsForDay(
    const std::string& day) const {
  std::vector<const content::AgendaItem*> visible;
  for (const content::AgendaItem* item : content::AgendaItemsForDate(agenda_, day)) {
    if (ItemVisible(*item, category_visible_)) visible.push_back(item);
  }
  return visible;
}

int CalendarWindow::EventBarCapacity(const ui::RectF& cell) const {
  const float step = workspace_tokens_.event_bar_height + workspace_tokens_.event_bar_gap;
  if (step <= 0.0f) return 0;
  const float top = cell.top + workspace_tokens_.grid_cell_event_top;
  // 末尾预留一行给“另 N 项”，避免事件条压住单元格下沿。
  const int rows = static_cast<int>((cell.bottom - top) / step);
  return std::max(0, rows - 1);
}

ui::RectF CalendarWindow::EventBarRect(const ui::RectF& cell, int index) const {
  const float step = workspace_tokens_.event_bar_height + workspace_tokens_.event_bar_gap;
  const float top = cell.top + workspace_tokens_.grid_cell_event_top +
                    static_cast<float>(index) * step;
  return ui::RectF{cell.left + 2.0f, top, cell.right - 4.0f,
                   top + workspace_tokens_.event_bar_height};
}

void CalendarWindow::Rebuild() {
  const ui::RectF body = body_rect();
  if (body.Width() < 1.0f || body.Height() < 1.0f) return;
  ++generation_;
  today_ = calendar::TodayLocal();
  if (!selected_.valid()) selected_ = today_;
  if (model_year_ == 0) SetModelMonthFromDate(selected_);

  ui::WorkspaceSpec spec;
  spec.mode = ui::WorkspaceMode::kInsetRail;
  spec.inset = workspace_tokens_.rail_inset;
  spec.rail_width = workspace_tokens_.rail_width;
  spec.list_width = list_width_ > 0.0f ? list_width_ : workspace_tokens_.list_width;
  spec.content_gap = workspace_tokens_.content_gap;
  spec.columns = 7;
  spec.rows = 6;
  layout_ = ui::ComputeWorkspace(body.Width(), body.Height(), spec, workspace_tokens_);

  QueryVisibleRange();

  // 视图切换后旧的 42 格日期不再有效，先清空避免键盘动作命中上一月的格子。
  grid_dates_.clear();

  // 分类显隐：未显式设置过的分类默认可见，隐藏只影响展示。
  category_rows_.clear();
  category_ids_.clear();
  if (store_) {
    std::vector<const content::CalendarCategory*> sorted;
    for (const content::CalendarCategory& category : store_->calendar().categories) {
      sorted.push_back(&category);
      if (category_visible_.find(category.id) == category_visible_.end()) {
        // 未显式设置过的分类按配置里的 visible 初始化；之后用户切换只改内存。
        category_visible_[category.id] = category.visible;
      }
    }
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const content::CalendarCategory* a, const content::CalendarCategory* b) {
                       return a->sort < b->sort;
                     });
    float row_top = layout_.rail.top + 26.0f;
    for (const content::CalendarCategory* category : sorted) {
      if (row_top + workspace_tokens_.rail_row > layout_.rail.bottom) break;
      category_ids_.push_back(category->id);
      category_rows_.push_back(ui::RectF{layout_.rail.left + 10.0f, row_top,
                                         layout_.rail.right - 10.0f,
                                         row_top + workspace_tokens_.rail_row});
      row_top += workspace_tokens_.rail_row + 2.0f;
    }
    row_top+=26;
    for (const char* group:{":tasks",":holidays"}) {
      if (row_top+workspace_tokens_.rail_row>layout_.rail.bottom-228) break;
      category_ids_.push_back(group);
      category_rows_.push_back({layout_.rail.left+10,row_top,layout_.rail.right-10,
                                row_top+workspace_tokens_.rail_row});
      row_top+=workspace_tokens_.rail_row+2;
    }
  }

  // 迷你月历：与大月历共用 42 格布局函数，区分浏览月份与选中日。
  mini_cells_.clear();
  const calendar::MonthGrid mini =
      calendar::BuildMonthGrid(model_year_, model_month_,
                               settings_ ? settings_->week_start : calendar::WeekStart::kMonday,
                               today_, selected_, {});
  const float mini_left = layout_.rail.left + 10.0f;
  const float mini_width = layout_.rail.Width() - 20.0f;
  const float mini_top = layout_.rail.bottom - 152.f;
  const bool fits=category_rows_.empty() || category_rows_.back().bottom<mini_top-74;
  for (int i = 0; fits && i < 42; ++i) {
    const int column = i % 7;
    const int row = i / 7;
    mini_cells_.push_back(ui::RectF{ui::EdgeAt(mini_left, mini_width, column, 7),
                                    mini_top + row * 24.0f,
                                    ui::EdgeAt(mini_left, mini_width, column + 1, 7),
                                    mini_top + (row + 1) * 24.0f});
  }

  // 分段：日程以网格中心为准，不居中到整张图。
  const float segment_center = (layout_.grid.left + layout_.grid.right) * 0.5f;
  const float item_width =
      std::max(60.0f,
               EstimateTextWidth(workspace_tokens_.segment_text, 1) + 24.0f);
  const std::vector<float> segment_widths(4, item_width);
  const ui::RectF track = ui::SegmentRect(
      segment_center, (workspace_tokens_.top_band - workspace_tokens_.segment_height) * 0.5f,
      segment_widths, workspace_tokens_);
  segment_items_ = ui::SegmentItems(track, segment_widths, workspace_tokens_);

  // 标题带右侧三控件：从右到左为下一月、今天、上一月。
  title_buttons_.clear();
  const float button_size = 25.0f;
  float right = layout_.content.right - 8.0f;
  title_buttons_.push_back(ui::RectF{right - button_size, layout_.title_band.top + 18.0f, right,
                                     layout_.title_band.top + 18.0f + button_size});
  right -= button_size + 8.0f;
  title_buttons_.push_back(ui::RectF{right - 56.0f, layout_.title_band.top + 18.0f, right,
                                     layout_.title_band.top + 18.0f + button_size});
  right -= 56.0f + 8.0f;
  title_buttons_.push_back(ui::RectF{right - button_size, layout_.title_band.top + 18.0f, right,
                                     layout_.title_band.top + 18.0f + button_size});

  // 快照：绘制、命中与可访问节点共用这一份矩形。
  ui::SnapshotBuilder builder(generation_, body.Width(), body.Height(), dpi());
  const ui::RectF clip = body;
  const char* segment_targets[4] = {"day", "week", "month", "year"};
  for (size_t i = 0; i < segment_items_.size(); ++i) {
    ui::SnapshotAction action;
    action.kind = ui::SnapshotActionKind::kSegment;
    action.target = segment_targets[i];
    ui::SnapshotElement& element =
        builder.Add(std::string("segment:") + segment_targets[i], segment_items_[i], action);
    element.clip = clip;
    element.focus_order = builder.NextFocusOrder();
    element.accessible_name = Utf8ToUtf16(i18n::T(SegmentLabelId(i)));
    element.selected = (i == 2 && view_ == CalendarViewMode::kMonth) ||
                       (i == 0 && view_ == CalendarViewMode::kDay) ||
                       (i == 1 && view_ == CalendarViewMode::kWeek) ||
                       (i == 3 && view_ == CalendarViewMode::kYear);
  }

  const ui::RectF add_button{layout_.content.left, (workspace_tokens_.top_band -
                                                    workspace_tokens_.icon_button) * 0.5f,
                             layout_.content.left + workspace_tokens_.icon_button,
                             (workspace_tokens_.top_band + workspace_tokens_.icon_button) * 0.5f};
  {
    ui::SnapshotAction action;
    action.kind = ui::SnapshotActionKind::kTool;
    action.target = "add";
    ui::SnapshotElement& element = builder.Add("tool:add", add_button, action);
    element.clip = clip;
    element.accessible_name = Utf8ToUtf16(i18n::T(i18n::S::kCalAddTask));
    element.focus_order = builder.NextFocusOrder();
  }
  const ui::RectF search_button{
      layout_.content.right - workspace_tokens_.icon_button, add_button.top,
      layout_.content.right, add_button.bottom};
  {
    ui::SnapshotAction action;
    action.kind = ui::SnapshotActionKind::kTool;
    action.target = "search";
    ui::SnapshotElement& element = builder.Add("tool:search", search_button, action);
    element.clip = clip;
    element.accessible_name = Utf8ToUtf16(i18n::T(i18n::S::kSearchHint));
    element.focus_order = builder.NextFocusOrder();
  }

  if (!mini_cells_.empty()) for (int i=0; i<2; ++i) {
    ui::SnapshotAction action;
    action.kind = ui::SnapshotActionKind::kTool;
    action.target = i ? "miniNext" : "miniPrev";
    const float x = i ? layout_.rail.right-36 : layout_.rail.left+10;
    auto& button = builder.Add(action.target, {x,mini_top-59,x+26,mini_top-33},action);
    button.clip = layout_.rail;
    button.accessible_name = Utf8ToUtf16(i18n::T(i ? i18n::S::kCalNextMonth : i18n::S::kCalPrevMonth));
    button.focus_order = builder.NextFocusOrder();
  }
  for (size_t i = 0; i < title_buttons_.size(); ++i) {
    ui::SnapshotAction action;
    action.kind = ui::SnapshotActionKind::kTool;
    action.target = i == 0 ? "next" : (i == 1 ? "today" : "prev");
    ui::SnapshotElement& element =
        builder.Add(std::string("title:") + action.target, title_buttons_[i], action);
    element.clip = clip;
    element.accessible_name = Utf8ToUtf16(
        i18n::T(action.target == "next" ? i18n::S::kCalNextMonth
                                        : (action.target == "prev" ? i18n::S::kCalPrevMonth
                                                                   : i18n::S::kCalToday)));
    element.focus_order = builder.NextFocusOrder();
  }

  for (size_t i = 0; i < category_rows_.size() && i < category_ids_.size(); ++i) {
    ui::SnapshotAction action;
    action.kind = ui::SnapshotActionKind::kRailRow;
    action.target = category_ids_[i];
    ui::SnapshotElement& element =
        builder.Add("category:" + category_ids_[i], category_rows_[i], action);
    element.clip = layout_.rail;
    element.focus_order = builder.NextFocusOrder();
    element.selected = CategoryVisible(category_ids_[i]);
    const content::CalendarCategory* category =
        store_ ? store_->calendar().FindCategory(category_ids_[i]) : nullptr;
    [[maybe_unused]] const bool zh=i18n::CurrentLocale()==i18n::Locale::kZhCN;
    element.text = category ? Utf8ToUtf16(CategoryLabel(*category)) : category_ids_[i]==":tasks" ?
        (i18n::TW(i18n::S::kUiScheduledReminders)):(i18n::TW(i18n::S::kUiFestivals));
    element.accessible_name = element.text;
  }

  if (view_ == CalendarViewMode::kMonth) {
    grid_dates_.clear();
    const calendar::MonthGrid grid =
        calendar::BuildMonthGrid(model_year_, model_month_,
                                 settings_ ? settings_->week_start : calendar::WeekStart::kMonday,
                                 today_, selected_, {});
    for (int i = 0; i < static_cast<int>(grid.cells.size()); ++i) {
      grid_dates_.push_back(grid.cells[static_cast<size_t>(i)].date);
      ui::SnapshotAction action;
      action.kind = ui::SnapshotActionKind::kGridCell;
      action.index = i;
      ui::SnapshotElement& element =
          builder.Add("cell:" + std::to_string(i), CellRect(i), action);
      element.clip = layout_.grid;
      element.focus_order = builder.NextFocusOrder();
      element.selected = calendar::SameDate(grid_dates_.back(), selected_);
      element.text = Utf8ToUtf16(calendar::FormatDate(grid_dates_.back()));
      element.accessible_name = element.text;
    }
    // 事件条也进快照：否则画出来的条不可点，命中会落到整格。
    for (int i = 0; i < static_cast<int>(grid_dates_.size()); ++i) {
      const ui::RectF cell = CellRect(i);
      const std::vector<const content::AgendaItem*> items = VisibleItemsForDay(DayKey(grid_dates_[static_cast<size_t>(i)]));
      const int count = std::min(EventBarCapacity(cell), static_cast<int>(items.size()));
      for (int bar = 0; bar < count; ++bar) {
        ui::SnapshotAction bar_action;
        bar_action.kind = ui::SnapshotActionKind::kEventBar;
        bar_action.target = items[static_cast<size_t>(bar)]->instance_key;
        ui::SnapshotElement& element =
            builder.Add("evt:" + items[static_cast<size_t>(bar)]->instance_key,
                        EventBarRect(cell, bar), bar_action);
        element.clip = layout_.grid;
        element.focus_order = builder.NextFocusOrder();
        element.text = Utf8ToUtf16(items[static_cast<size_t>(bar)]->title);
        element.accessible_name =
            element.text + L" " +
            Utf8ToUtf16(items[static_cast<size_t>(bar)]->start_local);
      }
    }
  }

  if (view_ == CalendarViewMode::kWeek || view_ == CalendarViewMode::kDay) BuildTimeline(builder);
  if (view_ == CalendarViewMode::kYear) {
    const int cols = layout_.grid.Width() >= 720 ? 4 : 3;
    for (int i = 0; i < 12; ++i) {
      const auto& g = layout_.grid;
      const float w = g.Width()/cols, h = g.Height()/(12/cols);
      const float x = g.left + (i%cols)*w, y = g.top + (i/cols)*h;
      auto& month = builder.Add("year:" + std::to_string(i), {x,y,x+w,y+h},
          {ui::SnapshotActionKind::kGridCell, "year", i});
      month.accessible_name = Utf8ToUtf16(i18n::MonthTitle(model_year_, i+1));
    }
  }
  for (size_t i = 0; i < mini_cells_.size(); ++i) {
    ui::SnapshotAction action;
    action.kind = ui::SnapshotActionKind::kGridCell;
    action.index = static_cast<int>(i);
    action.target = "mini";
    ui::SnapshotElement& element =
        builder.Add("mini:" + std::to_string(i), mini_cells_[i], action);
    element.clip = layout_.rail;
  }

  snapshot_ = builder.Take();
}

void CalendarWindow::QueryVisibleRange() {
  if (!store_) return;
  calendar::Date range_start;
  calendar::Date range_end;
  switch (view_) {
    case CalendarViewMode::kMonth: {
      const calendar::MonthGrid grid =
          calendar::BuildMonthGrid(model_year_, model_month_,
                                   settings_ ? settings_->week_start
                                             : calendar::WeekStart::kMonday,
                                   today_, selected_, {});
      range_start = grid.cells.front().date;
      range_end = calendar::AddDays(grid.cells.back().date, 1);
      break;
    }
    case CalendarViewMode::kWeek: {
      range_start = FirstDay();
      range_end = calendar::AddDays(range_start, 7);
      break;
    }
    case CalendarViewMode::kDay:
      range_start = selected_;
      range_end = calendar::AddDays(selected_, 1);
      break;
    case CalendarViewMode::kYear:
      range_start = calendar::Date{model_year_, 1, 1};
      range_end = calendar::Date{model_year_ + 1, 1, 1};
      break;
  }
  content::AgendaQuery query;
  query.start_date = calendar::FormatDate(range_start);
  query.end_exclusive = calendar::FormatDate(range_end);
  query.include_done = true;
  query.limit = view_ == CalendarViewMode::kYear ? 4096 : 1024;
  agenda_ = content::QueryAgenda(query, store_->calendar(), store_->tasks(), store_->lists());
  if (!agenda_.warning.empty() && callbacks_.on_content_error) {
    callbacks_.on_content_error(agenda_.warning);
  }
}

std::string CalendarWindow::MonthTitleText() const {
  return i18n::MonthTitle(model_year_, model_month_);
}

void CalendarWindow::DrawTopBand(ui::Canvas& canvas) {
  const auto& ws = ui::WorkspacePalette(workspace_tokens_, theme().dark);
  const auto& palette = theme().palette;
  canvas.FillRect(ui::RectF{0.0f, 0.0f, body_rect().right, workspace_tokens_.top_band},
                  palette.window);

  std::wstring label_storage[4] = {Utf8ToUtf16(i18n::T(i18n::S::kCalViewDay)),
                                   Utf8ToUtf16(i18n::T(i18n::S::kCalViewWeek)),
                                   Utf8ToUtf16(i18n::T(i18n::S::kCalViewMonth)),
                                   Utf8ToUtf16(i18n::T(i18n::S::kCalViewYear))};
  if (!segment_items_.empty()) {
    canvas.FillRoundRect(
        ui::RectF{segment_items_.front().left, segment_items_.front().top,
                  segment_items_.back().right, segment_items_.back().bottom},
        workspace_tokens_.segment_radius, ws.segment_track);
  }
  for (size_t i = 0; i < segment_items_.size(); ++i) {
    const bool selected = (i == 0 && view_ == CalendarViewMode::kDay) ||
                          (i == 1 && view_ == CalendarViewMode::kWeek) ||
                          (i == 2 && view_ == CalendarViewMode::kMonth) ||
                          (i == 3 && view_ == CalendarViewMode::kYear);
    if (selected) {
      ui::RectF thumb = segment_items_[i].Inset(workspace_tokens_.segment_inset);
      canvas.FillRoundRect(thumb, workspace_tokens_.segment_radius, ws.segment_thumb);
    }
    ui::TextStyle style = Style(workspace_tokens_.segment_text, selected ? 600 : 400);
    style.align = ui::TextAlign::kCenter;
    canvas.DrawText(label_storage[i], segment_items_[i], style,
                    selected ? palette.text : palette.secondary);
  }

  if (const ui::SnapshotElement* add = ui::FindElement(snapshot_, "tool:add")) {
    canvas.StrokeRoundRect(add->draw, workspace_tokens_.icon_button * 0.5f, palette.border, 1.0f);
    canvas.DrawLine(add->draw.left + 10.0f, (add->draw.top + add->draw.bottom) * 0.5f,
                    add->draw.right - 10.0f, (add->draw.top + add->draw.bottom) * 0.5f,
                    palette.text, 1.4f);
    canvas.DrawLine((add->draw.left + add->draw.right) * 0.5f, add->draw.top + 10.0f,
                    (add->draw.left + add->draw.right) * 0.5f, add->draw.bottom - 10.0f,
                    palette.text, 1.4f);
  }
  if (const ui::SnapshotElement* search = ui::FindElement(snapshot_, "tool:search")) {
    canvas.StrokeRoundRect(search->draw, workspace_tokens_.icon_button * 0.5f, palette.border,
                           1.0f);
    canvas.StrokeRoundRect(
        ui::RectF{search->draw.left + 9.0f, search->draw.top + 9.0f, search->draw.left + 20.0f,
                  search->draw.top + 20.0f},
        5.0f, palette.text, 1.4f);
    canvas.DrawLine(search->draw.left + 19.0f, search->draw.top + 19.0f, search->draw.left + 26.0f,
                    search->draw.top + 26.0f, palette.text, 1.4f);
  }
}

void CalendarWindow::DrawRail(ui::Canvas& canvas) {
  if (layout_.rail.Width() <= 0.0f) return;
  const auto& ws = ui::WorkspacePalette(workspace_tokens_, theme().dark);
  const auto& palette = theme().palette;
  PaintRail(canvas, layout_.rail, ws);

  canvas.DrawTextUtf8(i18n::T(i18n::S::kCalCategories),
                      ui::RectF{layout_.rail.left + 14.0f, layout_.rail.top + 2.0f,
                                layout_.rail.right - 14.0f, layout_.rail.top + 22.0f},
                      Style(12.0f, 600), palette.secondary);

  for (size_t i = 0; i < category_rows_.size() && i < category_ids_.size(); ++i) {
    const ui::RectF& row = category_rows_[i];
    const content::CalendarCategory* category =
        store_ ? store_->calendar().FindCategory(category_ids_[i]) : nullptr;
    const auto* entry=ui::FindElement(snapshot_,"category:"+category_ids_[i]);
    if (!entry) continue;
    if (category_ids_[i]==":tasks")
      canvas.DrawText(i18n::TW(i18n::S::kUiOther),
                      {row.left+4,row.top-24,row.right,row.top},Style(11,600),palette.secondary);
    const bool visible = CategoryVisible(category_ids_[i]);
    if (visible && i==0) canvas.FillRoundRect(row, 8, ws.rail_selected);
    ui::Color dot = palette.secondary;
    if (category && !category->color.empty()) ui::ParseColor(category->color, &dot);
    if (!category) dot=category_ids_[i]==":tasks"?ui::Color{.08f,.55f,1,1}:ui::Color{.84f,.21f,.92f,1};
    const ui::RectF box{row.left+7, row.top+9, row.left+21, row.top+23};
    if (visible) {
      canvas.FillRoundRect(box, 4, dot);
      canvas.DrawCheck(box.Inset(2), ws.rail_top, 1.8f);
    } else canvas.StrokeRoundRect(box, 4, dot, 1.3f);
    canvas.DrawText(entry->text,
                        ui::RectF{row.left + 26.0f, row.top, row.right - 8.0f, row.bottom},
                        Style(13.0f, 400), visible ? palette.text : palette.disabled);
  }

  // 迷你月历
  if (!mini_cells_.empty()) {
    const float top = mini_cells_.front().top;
    canvas.DrawLine(layout_.rail.left+14,top-75,layout_.rail.right-14,top-75,palette.divider,1);
    auto header = Style(13,650);
    header.align=ui::TextAlign::kCenter;
    canvas.DrawTextUtf8(i18n::MonthTitle(model_year_, model_month_),
                        {layout_.rail.left+35,top-59,layout_.rail.right-35,top-33},header,palette.secondary);
    for (int i=0;i<2;++i)
      if (auto* button=ui::FindElement(snapshot_,i?"miniNext":"miniPrev"))
        canvas.DrawChevron(button->draw.Inset(5),i!=0,palette.secondary,1.25f);
    auto dow = Style(10,600);
    dow.align=ui::TextAlign::kCenter;
    for (int i=0;i<7;++i) {
      const auto& c=mini_cells_[i];
      int index=i+(settings_ && settings_->week_start==calendar::WeekStart::kSunday?6:0);
      canvas.DrawTextUtf8(std::string(i18n::CurrentLocale()==i18n::Locale::kZhCN?i18n::T(i18n::S::kCalViewWeek):"")+
          i18n::WeekdayShort(index),{c.left,top-24,c.right,top},dow,palette.secondary);
    }
    const calendar::MonthGrid grid =
        calendar::BuildMonthGrid(model_year_, model_month_,
                                 settings_ ? settings_->week_start : calendar::WeekStart::kMonday,
                                 today_, selected_, {});
    for (int i = 0; i < 42 && i < static_cast<int>(mini_cells_.size()); ++i) {
      const ui::RectF& cell = mini_cells_[static_cast<size_t>(i)];
      const calendar::MonthCell& info = grid.cells[static_cast<size_t>(i)];
      const bool is_today = calendar::SameDate(info.date, today_);
      const bool is_selected = calendar::SameDate(info.date, selected_);
      if (is_today) {
        canvas.FillCircle((cell.left + cell.right) * 0.5f, (cell.top + cell.bottom) * 0.5f,
                          8.0f, ws.today);
      } else if (is_selected && !is_today) {
        canvas.StrokeRoundRect(cell.Inset(4.0f), 4.0f, palette.focus, 1.0f);
      }
      const std::string label = std::to_string(info.date.day);
      ui::TextStyle style = Style(11.0f, 400);
      style.align = ui::TextAlign::kCenter;
      canvas.DrawTextUtf8(label, cell, style,
                          is_today ? palette.white
                                   : (info.in_month ? (is_selected ? palette.text
                                                                   : palette.secondary)
                                                    : palette.disabled));
    }
  }
}

void CalendarWindow::DrawTitleBand(ui::Canvas& canvas) {
  const auto& palette = theme().palette;
  const ui::RectF band = layout_.title_band;
  canvas.DrawTextUtf8(MonthTitleText(),
                      ui::RectF{band.left, band.top + 14.0f, band.right - 140.0f,
                                band.top + 48.0f},
                      Style(32.0f, 700), palette.text);

  // 周标题行：与各列日期右沿对齐，周末降一级亮度。
  const ui::RectF weekdays = layout_.weekday_row;
  if (view_ == CalendarViewMode::kDay || view_ == CalendarViewMode::kWeek) {
    int n = view_ == CalendarViewMode::kDay ? 1 : 7;
    float w = (weekdays.Width()-52)/n;
    canvas.FillRect(weekdays, palette.window);
    for (int i=0; i<n; ++i) {
      const auto date = calendar::AddDays(FirstDay(),i);
      const float x = weekdays.left+52+i*w;
      auto style = Style(13,600);
      style.align = ui::TextAlign::kCenter;
      canvas.DrawTextUtf8(std::to_string(date.month)+"/"+std::to_string(date.day)+" "+
          i18n::WeekdayShort(calendar::DayOfWeekMonday(date)), {x,weekdays.top,x+w,weekdays.bottom},
          style, calendar::SameDate(date,today_) ? palette.accent : palette.text);
    }
  }
  const int week_start =
      settings_ && settings_->week_start == calendar::WeekStart::kSunday ? 0 : 1;
  if (view_ == CalendarViewMode::kMonth) for (int i = 0; i < 7; ++i) {
    const ui::RectF column{ui::EdgeAt(weekdays.left, weekdays.Width(), i, 7), weekdays.top,
                           ui::EdgeAt(weekdays.left, weekdays.Width(), i + 1, 7),
                           weekdays.bottom};
    const int weekday_index = (week_start + i) % 7;
    const bool weekend = weekday_index == 0 || weekday_index == 6;
    ui::TextStyle style = Style(14.0f, 500);
    style.align = ui::TextAlign::kCenter;
    canvas.DrawTextUtf8(std::string(i18n::CurrentLocale() == i18n::Locale::kZhCN ? i18n::T(i18n::S::kCalViewWeek) : "") + i18n::WeekdayShort((weekday_index + 6) % 7), column, style,
                        weekend ? palette.secondary : palette.text);
  }
  canvas.DrawLine(weekdays.left, weekdays.bottom, weekdays.right, weekdays.bottom,
                  palette.divider, 1.0f);

  if (title_buttons_.size() == 3) {
    // 索引 0 为下一月（右），1 为今天，2 为上一月（左）。
    for (auto& button:title_buttons_) canvas.FillRoundRect(button,12.5f,ui::WithAlpha(palette.text,.08f));
    canvas.DrawChevron(title_buttons_[0], true, palette.secondary, 1.4f);
    ui::TextStyle today_style = Style(11.0f, 400);
    today_style.align = ui::TextAlign::kCenter;
    canvas.DrawTextUtf8(i18n::T(i18n::S::kCalToday),
                        ui::RectF{title_buttons_[1].left, title_buttons_[1].top,
                                  title_buttons_[1].right, title_buttons_[1].bottom},
                        today_style, palette.secondary);
    canvas.DrawChevron(title_buttons_[2], false, palette.secondary, 1.4f);
  }
}

void CalendarWindow::DrawMonth(ui::Canvas& canvas) {
  const auto& palette = theme().palette;
  // 网格线只画一次：先描全部列边界，再描行边界。
  for (size_t i = 1; i + 1 < layout_.column_edges.size(); ++i) {
    canvas.DrawLine(layout_.column_edges[i], layout_.grid.top, layout_.column_edges[i],
                    layout_.grid.bottom, palette.divider, 1.0f);
  }
  for (size_t i = 1; i + 1 < layout_.row_edges.size(); ++i) {
    canvas.DrawLine(layout_.grid.left, layout_.row_edges[i], layout_.grid.right,
                    layout_.row_edges[i], palette.divider, 1.0f);
  }
  canvas.PushClip(layout_.grid);
  for (int i = 0; i < static_cast<int>(grid_dates_.size()); ++i) {
    DrawCellContent(canvas, i);
  }
  canvas.PopClip();
}

void CalendarWindow::DrawCellContent(ui::Canvas& canvas, int cell_index) {
  if (cell_index < 0 || cell_index >= static_cast<int>(grid_dates_.size())) return;
  const auto& ws = ui::WorkspacePalette(workspace_tokens_, theme().dark);
  const auto& palette = theme().palette;
  const ui::RectF cell = CellRect(cell_index);
  const calendar::Date& date = grid_dates_[static_cast<size_t>(cell_index)];
  const std::string key = DayKey(date);

  const bool in_month = date.month == model_month_;
  const bool is_today = calendar::SameDate(date, today_);
  const bool is_selected = calendar::SameDate(date, selected_);
  const bool weekend = calendar::DayOfWeekMonday(date)>=5;
  if (weekend) canvas.FillRect(cell.Inset(.5f),ui::WithAlpha(palette.text,.032f));
  if (is_selected && !is_today) {
    canvas.FillRoundRect(cell.Inset(2.0f), workspace_tokens_.segment_inset,
                         ui::WithAlpha(palette.focus, 0.10f));
    canvas.StrokeRoundRect(cell.Inset(2.0f), workspace_tokens_.segment_inset, palette.focus,
                           1.0f);
  }

  // 农历距左 2–4；公历距右 10–12。今日公历数字居红圆。
  std::string lunar = lunar_provider_ ? lunar_provider_(date) : std::string();
  [[maybe_unused]] const bool chinese = i18n::CurrentLocale()==i18n::Locale::kZhCN;
  const auto festival = CategoryVisible(":holidays") ? Almanac(date,lunar) : std::string();
  const auto month = lunar.find(i18n::T(i18n::S::kCalViewMonth));
  if (month != std::string::npos && month + 3 < lunar.size()) {
    lunar = lunar.substr(month+3) == i18n::T(i18n::S::kCalendarWindowDay1) ? lunar.substr(0, month+3) : lunar.substr(month+3);
  }
  if (!lunar.empty() && cell.Width() > (chinese?60:132)) {
    canvas.DrawTextUtf8(lunar,
                        ui::RectF{cell.left + 4.0f, cell.top + 4.0f, cell.right - 36.0f,
                                  cell.top + 22.0f},
                        Style(13.0f, 500), !in_month ? palette.disabled : weekend ? palette.secondary : palette.text);
  }
  const float radius = workspace_tokens_.today_diameter * .5f;
  const float cx = cell.right - 18.f - radius, cy = cell.top + 15.f;
  if (is_today) canvas.FillCircle(cx, cy, radius, ws.today);
  auto number = Style(15, 500);
  number.align = ui::TextAlign::kCenter;
  const auto ink = !in_month ? palette.disabled :
      calendar::DayOfWeekMonday(date) >= 5 ? palette.secondary : palette.text;
  canvas.DrawTextUtf8(std::to_string(date.day), {cx-14, cy-12, cx+14, cy+12}, number,
                      is_today ? ws.dial_face : ink);
  if (i18n::CurrentLocale() == i18n::Locale::kZhCN)
    canvas.DrawTextUtf8(i18n::T(i18n::S::kDayShort6), {cx+11, cy-12, cell.right, cy+12}, number, ink);

  // 事件条：按可用高度排，溢出预留一行“另 N 项”。
  const std::vector<const content::AgendaItem*> items = VisibleItemsForDay(key);
  const int capacity = EventBarCapacity(cell);
  if (!festival.empty() && static_cast<int>(items.size())<=capacity &&
      EventBarRect(cell,static_cast<int>(items.size())).bottom<=cell.bottom) {
    const auto bar = EventBarRect(cell,static_cast<int>(items.size()));
    const ui::Color violet = theme().dark ? ui::Color{.92f,.35f,1,1} : ui::Color{.64f,.07f,.74f,1};
    canvas.FillRoundRect(bar,bar.Height()/2,ui::WithAlpha(violet,.21f));
    canvas.DrawTextUtf8("★ "+festival,{bar.left+4,bar.top,bar.right-2,bar.bottom},Style(12,600),violet);
  }
  for (int i = 0; i < capacity && i < static_cast<int>(items.size()); ++i) {
    const content::AgendaItem& item = *items[static_cast<size_t>(i)];
    const ui::RectF bar = EventBarRect(cell, i);
    ui::Color color = ui::WithAlpha(palette.accent, 0.9f);
    if (!item.color.empty()) ui::ParseColor(item.color, &color);
    if (item.all_day) {
      canvas.FillRoundRect(bar, bar.Height()/2, ui::WithAlpha(color, 0.29f));
    } else {
      canvas.FillRect(ui::RectF{bar.left, bar.top, bar.left + 3.0f, bar.bottom}, color);
      canvas.FillRoundRect(bar, 4.0f, ui::WithAlpha(color, 0.16f));
    }
    ui::TextStyle style = Style(11.0f, item.done ? 400 : 600);
    canvas.DrawTextUtf8(item.title,
                        ui::RectF{bar.left + 8.0f, bar.top, bar.right - 4.0f, bar.bottom}, style,
                        item.done ? palette.disabled : palette.text);
  }
  if (static_cast<int>(items.size()) > capacity && capacity >= 0) {
    const ui::RectF more = EventBarRect(cell, capacity);
    canvas.DrawTextUtf8(
        i18n::F(i18n::S::kCalMoreItems, std::to_string(items.size() - capacity)), more,
        Style(10.0f, 400), palette.secondary);
  }
}

calendar::Date CalendarWindow::FirstDay() const {
  if (view_ == CalendarViewMode::kDay) return selected_;
  const int shift = settings_ && settings_->week_start == calendar::WeekStart::kSunday ? 1 : 0;
  return calendar::AddDays(selected_, -(calendar::DayOfWeekMonday(selected_) + shift) % 7);
}

void CalendarWindow::BuildTimeline(ui::SnapshotBuilder& builder) {
  const auto& g = layout_.grid;
  const int columns = view_ == CalendarViewMode::kDay ? 1 : 7;
  const float w = (g.Width()-52)/columns;
  for (int i = 0; i < columns; ++i) {
    const float left = g.left+52+i*w;
    int row = 0;
    for (const auto* item : VisibleItemsForDay(DayKey(calendar::AddDays(FirstDay(), i)))) {
      int day = 0, start = 0, end_day = 0, end = 0;
      float y, height;
      if (item->all_day) {
        if (row >= 2) continue;
        y = g.top + 20*row++;
        height = 19;
      } else {
        if (!MinutesOf(item->start_local, &day, &start) || !MinutesOf(item->end_local, &end_day, &end)) continue;
        y = g.top + 44 + start*56.f/60 + time_scroll_;
        height = std::max(19.f, ((day == end_day ? end : 1440)-start)*56.f/60);
      }
      auto& element = builder.Add("evt:"+item->instance_key, {left+2,y,left+w-2,y+height},
          {ui::SnapshotActionKind::kEventBar,item->instance_key,i});
      element.clip = item->all_day ? ui::RectF{g.left,g.top,g.right,g.top+40} :
          ui::RectF{g.left,g.top+40,g.right,g.bottom};
      element.text = Utf8ToUtf16(item->title);
      element.accessible_name = element.text + L" " + Utf8ToUtf16(item->start_local);
      element.focus_order = builder.NextFocusOrder();
    }
  }
}

void CalendarWindow::DrawTimeGrid(ui::Canvas& canvas) {
  const auto& palette = theme().palette;
  const auto& g = layout_.grid;
  const int columns = view_ == CalendarViewMode::kDay ? 1 : 7;
  const float w = (g.Width()-52)/columns;
  canvas.PushClip({g.left,g.top+40,g.right,g.bottom});
  for (int hour=0; hour<24; ++hour) {
    const float y = g.top + 44 + hour*56 + time_scroll_;
    canvas.DrawLine(g.left+52,y,g.right,y,palette.divider,1);
    canvas.DrawTextUtf8(dw::Format("%02d:00",hour), {g.left,y-9,g.left+46,y+9},
                        Style(11,400),palette.secondary);
  }
  canvas.PopClip();
  for (int col=0; col<columns; ++col) {
    float x = g.left+52+col*w;
    canvas.DrawLine(x,g.top,x,g.bottom,palette.divider,1);
  }
  for (const auto& el : snapshot_.elements) {
    if (el.action.kind != ui::SnapshotActionKind::kEventBar) continue;
    canvas.PushClip(el.clip);
    canvas.FillRoundRect(el.draw,4,ui::WithAlpha(palette.accent,.3f));
    canvas.FillRect({el.draw.left,el.draw.top,el.draw.left+3,el.draw.bottom},palette.accent);
    canvas.DrawText(el.text,{el.draw.left+5,el.draw.top,el.draw.right,el.draw.top+19},
                    Style(11,600),palette.text);
    canvas.PopClip();
  }
}

void CalendarWindow::Search() {
  std::vector<InputField> fields{{i18n::TW(i18n::S::kCalendarWindowSearchEventsAndTasks), L""}};
  if (!store_ || !ShowInputDialog(hwnd(), i18n::TW(i18n::S::kUiSearch), &fields)) return;
  const auto needle = ToLowerAscii(Utf16ToUtf8(fields.front().value));
  std::vector<std::string> keys;
  InputField result{i18n::TW(i18n::S::kCalendarWindowMatches), L""};
  auto append = [&](const auto& key, const auto& title, const auto& date) {
    if (keys.size() >= 100 || ToLowerAscii(title).find(needle) == std::string::npos) return;
    keys.push_back(key);
    result.choices.push_back(std::to_wstring(keys.size())+L". "+Utf8ToUtf16(date+"  "+title));
  };
  for (const auto& task : store_->tasks()) append("task:"+task.id,task.title,task.due_date);
  for (const auto& event : store_->calendar().events) append(event.id,event.title,event.start_local);
  if (keys.empty()) { ShowAlert(hwnd(),i18n::TW(i18n::S::kCalendarWindowNoMatches),i18n::TW(i18n::S::kUiSearch),MB_OK); return; }
  result.value = result.choices.front();
  fields = {result};
  if (!ShowInputDialog(hwnd(), i18n::TW(i18n::S::kAppSearchResults), &fields)) return;
  auto it = std::find(result.choices.begin(), result.choices.end(), fields.front().value);
  if (it != result.choices.end() && callbacks_.on_open_item)
    callbacks_.on_open_item(keys[it-result.choices.begin()]);
}

void CalendarWindow::DrawYear(ui::Canvas& canvas) {
  const auto& palette = theme().palette;
  const int columns = layout_.grid.Width() >= 720.0f ? 4 : 3;
  const int rows = (12 + columns - 1) / columns;
  for (int month = 1; month <= 12; ++month) {
    const int column = (month - 1) % columns;
    const int row = (month - 1) / columns;
    const ui::RectF cell{ui::EdgeAt(layout_.grid.left, layout_.grid.Width(), column, columns),
                         ui::EdgeAt(layout_.grid.top, layout_.grid.Height(), row, rows),
                         ui::EdgeAt(layout_.grid.left, layout_.grid.Width(), column + 1, columns),
                         ui::EdgeAt(layout_.grid.top, layout_.grid.Height(), row + 1, rows)};
    canvas.DrawTextUtf8(i18n::MonthTitle(model_year_, month),
                        ui::RectF{cell.left + 8.0f, cell.top + 6.0f, cell.right - 8.0f,
                                  cell.top + 30.0f},
                        Style(14.0f, 600),
                        month == model_month_ ? palette.text : palette.secondary);
    const calendar::MonthGrid grid =
        calendar::BuildMonthGrid(model_year_, month,
                                 settings_ ? settings_->week_start
                                           : calendar::WeekStart::kMonday,
                                 today_, selected_, {});
    const float inner_left = cell.left + 8.0f;
    const float inner_top = cell.top + 32.0f;
    const float inner_width = cell.Width() - 16.0f;
    const float inner_height = cell.Height() - 38.0f;
    for (int i = 0; i < 42; ++i) {
      const int day_column = i % 7;
      const int day_row = i / 7;
      const ui::RectF day_cell{
          ui::EdgeAt(inner_left, inner_width, day_column, 7),
          inner_top + inner_height * static_cast<float>(day_row) / 6.0f,
          ui::EdgeAt(inner_left, inner_width, day_column + 1, 7),
          inner_top + inner_height * static_cast<float>(day_row + 1) / 6.0f};
      const calendar::MonthCell& info = grid.cells[static_cast<size_t>(i)];
      const bool is_today = calendar::SameDate(info.date, today_);
      ui::TextStyle style = Style(10.0f, 400);
      style.align = ui::TextAlign::kCenter;
      canvas.DrawTextUtf8(std::to_string(info.date.day), day_cell, style,
                          is_today ? palette.focus
                                   : (info.in_month ? palette.text : palette.disabled));
    }
  }
}


void CalendarWindow::OnPaint(ui::Canvas& canvas) {
  const auto& palette = theme().palette;
  canvas.FillRect(body_rect(), palette.window);
  canvas.PushClip(body_rect());
  canvas.FillRect(ui::RectF{layout_.content.left, layout_.content.top, layout_.content.right,
                            layout_.content.bottom},
                  palette.window);
  DrawTopBand(canvas);
  DrawRail(canvas);
  switch (view_) {
    case CalendarViewMode::kMonth:
      DrawTitleBand(canvas);
      DrawMonth(canvas);
      break;
    case CalendarViewMode::kWeek:
    case CalendarViewMode::kDay:
      DrawTitleBand(canvas);
      DrawTimeGrid(canvas);
      break;
    case CalendarViewMode::kYear:
      DrawTitleBand(canvas);
      DrawYear(canvas);
      break;
  }
  if (agenda_.truncated) {
    // 截断不是“不可用”：在网格底部显示一条窄状态带，不遮住日期与事件。
    const ui::RectF strip{layout_.grid.left, layout_.grid.bottom - 20.0f, layout_.grid.right,
                          layout_.grid.bottom};
    canvas.FillRect(strip, ui::WithAlpha(palette.warning, 0.18f));
    ui::TextStyle style = Style(10.0f, 400);
    style.align = ui::TextAlign::kCenter;
    canvas.DrawTextUtf8(i18n::T(i18n::S::kCalTruncated), strip, style, palette.warning);
  }
  canvas.PopClip();
}

void CalendarWindow::OnResize() { Rebuild(); }
void CalendarWindow::OnDpiChanged() { Rebuild(); }
void CalendarWindow::OnThemeChanged() { Rebuild(); }

bool CalendarWindow::OnMouseDown(float x, float y, int button) {
  if (button != 0) return false;
  const ui::SnapshotElement* element = nullptr;
  if (ui::HitSnapshot(snapshot_, x, y, &element) && element) {
    if (element->action.kind == ui::SnapshotActionKind::kEventBar) {
      drag_key_ = element->action.target;
      drag_x_ = x;
      drag_y_ = y;
      SetCapture(hwnd());
      return true;
    }
    pressed_action_ = action_index_.IdFor(element->id);
    Activate(*element);
    return true;
  }
  // 分隔条：命中带比可见线宽，拖动只改列表宽度并夹在允许范围内。
  const ui::RectF separator = ui::ListSeparator(layout_, workspace_tokens_);
  if (layout_.list.Width() > 0.0f && separator.Contains(x, y)) {
    dragging_separator_ = true;
    SetCapture(hwnd());
    return true;
  }
  return false;
}

void CalendarWindow::OnMouseMove(float x, float y, bool down) {
  if (dragging_separator_ && down) {
    const float desired = x - layout_.rail.right - workspace_tokens_.content_gap;
    if (desired >= workspace_tokens_.list_min && desired <= workspace_tokens_.list_max) {
      list_width_ = desired;
      Rebuild();
      Invalidate();
    }
    return;
  }
  const ui::SnapshotElement* element = nullptr;
  const int previous = hover_action_;
  hover_action_ = (ui::HitSnapshot(snapshot_, x, y, &element) && element)
                      ? action_index_.IdFor(element->id)
                      : 0;
  if (hover_action_ != previous) Invalidate();
}

void CalendarWindow::OnMouseUp(float x, float y, int button) {
  if (!drag_key_.empty()) {
    auto key = std::move(drag_key_);
    drag_key_.clear();
    if (button != 0 || GetCapture() != hwnd()) return;
    ReleaseCapture();
    if (std::abs(x-drag_x_) < 5 && std::abs(y-drag_y_) < 5) {
      if (callbacks_.on_open_item) callbacks_.on_open_item(key);
      return;
    }
    const auto* item = content::FindAgendaItem(agenda_, key);
    const auto& g = layout_.grid;
    if (!item || !item->writable || !g.Contains(x,y)) return;
    std::string date, time = item->all_day ? "" : item->start_local.substr(11);
    if (view_ == CalendarViewMode::kMonth) {
      for (int i=0; i<static_cast<int>(grid_dates_.size()); ++i)
        if (CellRect(i).Contains(x,y)) date = DayKey(grid_dates_[i]);
    } else {
      if (x < g.left+52) return;
      const int n = view_ == CalendarViewMode::kDay ? 1 : 7;
      date = DayKey(calendar::AddDays(FirstDay(), static_cast<int>((x-g.left-52)*n/(g.Width()-52))));
      if (!item->all_day) {
        const int minutes = std::clamp(item->start_minute +
            static_cast<int>(std::round((y-drag_y_)/14.f))*15,0,1439);
        time = dw::Format("%02d:%02d", minutes/60,minutes%60);
      }
    }
    if (date.empty()) return;
    content::Result result;
    if (const auto* task = store_->FindTask(item->source_id)) {
      result = store_->UpdateTask(task->id,task->revision,task->title,date,task->done,&time);
    } else {
      result = store_->MoveEventOccurrence(item->source_id,key,date+" "+(time.empty()?"00:00":time));
    }
    if (!result.ok()) { if (callbacks_.on_content_error) callbacks_.on_content_error(result.message); }
    else if (callbacks_.on_changed) callbacks_.on_changed();
    return;
  }
  if (dragging_separator_) {
    dragging_separator_ = false;
    ReleaseCapture();
  }
  pressed_action_ = 0;
}

void CalendarWindow::OnMouseDoubleClick(float x, float y) {
  // 分隔条双击还原默认宽度，不写对象历史也不改变选中日期。
  if (layout_.list.Width() > 0.0f &&
      ui::ListSeparator(layout_, workspace_tokens_).Contains(x, y)) {
    list_width_ = workspace_tokens_.list_width;
    Rebuild();
    Invalidate();
    return;
  }
  const ui::SnapshotElement* element = nullptr;
  if (ui::HitSnapshot(snapshot_, x, y, &element) && element &&
      element->action.kind == ui::SnapshotActionKind::kGridCell && callbacks_.on_request_create) {
    const int index = element->action.index;
    if (element->action.target == "mini" && index < static_cast<int>(mini_cells_.size())) {
      const calendar::MonthGrid grid =
          calendar::BuildMonthGrid(model_year_, model_month_,
                                   settings_ ? settings_->week_start
                                             : calendar::WeekStart::kMonday,
                                   today_, selected_, {});
      callbacks_.on_request_create(grid.cells[static_cast<size_t>(index)].date, false);
    } else if (index >= 0 && index < static_cast<int>(grid_dates_.size())) {
      callbacks_.on_request_create(grid_dates_[static_cast<size_t>(index)], false);
    }
  }
}

void CalendarWindow::OnMouseWheel(float x, float y, int delta) {
  if (view_ == CalendarViewMode::kWeek || view_ == CalendarViewMode::kDay) {
    time_scroll_ = std::clamp(time_scroll_ - WheelDistance(delta, 60.0f), std::min(0.f,layout_.grid.Height()-44-24*56), 0.0f);
    Rebuild();
    Invalidate();
    return;
  }
  if (layout_.grid.Contains(x,y) && delta) Navigate(delta>0?-1:1);
}

bool CalendarWindow::OnKeyDown(UINT virtual_key, UINT repeat_count, UINT flags) {
  (void)repeat_count;
  (void)flags;
  const bool control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
  if (control && virtual_key == 'Z' && store_) {
    const auto result = store_->UndoTaskChange();
    if (result.ok() && callbacks_.on_changed) callbacks_.on_changed();
    else MessageBeep(MB_ICONINFORMATION);
    return true;
  }
  if (virtual_key == VK_ESCAPE && !drag_key_.empty()) {
    drag_key_.clear();
    if (GetCapture() == hwnd()) ReleaseCapture();
    return true;
  }
  if (control && virtual_key == 'F') { Search(); return true; }
  if (control && virtual_key >= '1' && virtual_key <= '4') {
    const CalendarViewMode modes[4] = {CalendarViewMode::kDay, CalendarViewMode::kWeek,
                                       CalendarViewMode::kMonth, CalendarViewMode::kYear};
    SetView(modes[virtual_key - '1']);
    return true;
  }
  switch (virtual_key) {
    case VK_LEFT:
      SelectDate(calendar::AddDays(selected_, -1));
      return true;
    case VK_RIGHT:
      SelectDate(calendar::AddDays(selected_, 1));
      return true;
    case VK_UP:
      SelectDate(calendar::AddDays(selected_, -7));
      return true;
    case VK_DOWN:
      SelectDate(calendar::AddDays(selected_, 7));
      return true;
    case VK_PRIOR:
      Navigate(-1);
      return true;
    case VK_NEXT:
      Navigate(1);
      return true;
    case VK_HOME:
      GoToday();
      return true;
    case VK_RETURN: {
      const std::string key = DayKey(selected_);
      for (const content::AgendaItem* item : content::AgendaItemsForDate(agenda_, key)) {
        if (!ItemVisible(*item, category_visible_)) continue;
        if (callbacks_.on_open_item) callbacks_.on_open_item(item->instance_key);
        return true;
      }
      if (callbacks_.on_request_create) callbacks_.on_request_create(selected_, false);
      return true;
    }
    default:
      return false;
  }
}

bool CalendarWindow::WantsHandCursor(float x, float y) {
  const ui::SnapshotElement* element = nullptr;
  return ui::HitSnapshot(snapshot_, x, y, &element);
}

bool CalendarWindow::HeaderControl(float x, float y) const {
  const ui::SnapshotElement* element = nullptr;
  return ui::HitSnapshot(snapshot_, x, y, &element);
}

void CalendarWindow::Navigate(int months) {
  if (view_ == CalendarViewMode::kWeek || view_ == CalendarViewMode::kDay)
    return SelectDate(calendar::AddDays(selected_, months * (view_ == CalendarViewMode::kWeek ? 7 : 1)));
  if (view_ == CalendarViewMode::kYear) months *= 12;
  calendar::Date moved = calendar::AddMonths(calendar::Date{model_year_, model_month_, 1}, months);
  model_year_ = moved.year;
  model_month_ = moved.month;
  Refresh();
}

void CalendarWindow::GoToday() {
  today_ = calendar::TodayLocal();
  selected_ = today_;
  SetModelMonthFromDate(selected_);
  Refresh();
}

void CalendarWindow::SelectDate(const calendar::Date& date) {
  if (!date.valid()) return;
  selected_ = date;
  // 翻到相邻月份时同步标题与迷你月历，但保留当前视图。
  SetModelMonthFromDate(date);
  Refresh();
}

void CalendarWindow::Activate(const ui::SnapshotElement& element) {
  switch (element.action.kind) {
    case ui::SnapshotActionKind::kSegment: {
      const std::string& target = element.action.target;
      if (target == "day") SetView(CalendarViewMode::kDay);
      else if (target == "week") SetView(CalendarViewMode::kWeek);
      else if (target == "month") SetView(CalendarViewMode::kMonth);
      else if (target == "year") SetView(CalendarViewMode::kYear);
      return;
    }
    case ui::SnapshotActionKind::kTool: {
      const std::string& target = element.action.target;
      if (target=="miniPrev" || target=="miniNext") {
        const calendar::Date anchor{model_year_, model_month_, 1};
        SelectDate(calendar::AddMonths(anchor, target=="miniPrev"?-1:1));
      }
      else if (target == "prev") Navigate(-1);
      else if (target == "next") Navigate(1);
      else if (target == "today") GoToday();
      else if (target == "add" && callbacks_.on_request_create) {
        callbacks_.on_request_create(selected_, true);
      }
      else if (target == "search") Search();
      return;
    }
    case ui::SnapshotActionKind::kRailRow:
      SetCategoryVisible(element.action.target, !CategoryVisible(element.action.target));
      return;
    case ui::SnapshotActionKind::kGridCell: {
      const int index = element.action.index;
      if (element.action.target == "year") {
        SelectDate({model_year_, index+1, 1});
        SetView(CalendarViewMode::kMonth);
        return;
      }
      if (element.action.target == "mini" && index >= 0 &&
          index < static_cast<int>(mini_cells_.size())) {
        const calendar::MonthGrid grid =
            calendar::BuildMonthGrid(model_year_, model_month_,
                                     settings_ ? settings_->week_start
                                               : calendar::WeekStart::kMonday,
                                     today_, selected_, {});
        SelectDate(grid.cells[static_cast<size_t>(index)].date);
      } else if (index >= 0 && index < static_cast<int>(grid_dates_.size())) {
        SelectDate(grid_dates_[static_cast<size_t>(index)]);
      }
      return;
    }
    case ui::SnapshotActionKind::kEventBar:
      if (callbacks_.on_open_item) callbacks_.on_open_item(element.action.target);
      return;
    default:
      return;
  }
}

int CalendarWindow::AccessibleChildCount() const {
  return static_cast<int>(snapshot_.elements.size());
}

bool CalendarWindow::AccessibleChild(int index, ui::AccessibleNode* node) const {
  if (!node || index < 0 || index >= AccessibleChildCount()) return false;
  const ui::SnapshotElement& element = snapshot_.elements[static_cast<size_t>(index)];
  if (element.action.empty()) return false;
  node->child_id = index;
  node->action_id = action_index_.IdFor(element.id);
  node->name = element.accessible_name.empty() ? element.text : element.accessible_name;
  node->role = L"button";
  node->rect = element.hit;
  node->focused = element.focused;
  node->disabled = element.disabled;
  node->selected = element.selected;
  return true;
}

bool CalendarWindow::AccessibleHitTest(float x, float y, int* action_id) const {
  const ui::SnapshotElement* element = nullptr;
  if (!ui::HitSnapshot(snapshot_, x, y, &element) || !element) return false;
  if (action_id) *action_id = action_index_.IdFor(element->id);
  return true;
}

void CalendarWindow::AccessibleInvoke(int action_id) {
  const std::string* element_id = action_index_.ElementIdFor(action_id);
  if (!element_id) return;
  const ui::SnapshotElement* element = ui::FindElement(snapshot_, *element_id);
  if (element) Activate(*element);
}

void CalendarWindow::AccessibleFocus(int action_id) {
  const std::string* element_id = action_index_.ElementIdFor(action_id);
  if (!element_id) return;
  hover_action_ = action_id;
  Invalidate();
}

}  // namespace dw::app
