// Show 打开世界时钟、闹钟、秒表、计时和专注页，OnPaint 读取会话状态。
// 窗口和控件由创建线程管理，宿主传入的服务在窗口存续期间保持有效。
#include "workspace/clock/clock_window.h"
#include "workspace/shared/input_dialog.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "workspace/clock/clock_map.h"
#include "calendar/calendar_model.h"
#include "common/strings.h"
#include "common/time_util.h"
#include "i18n/localization.h"
#include "ui/controls.h"
#include "ui/menu.h"

namespace dw::app {
namespace {

constexpr UINT_PTR kClockTickTimer = 0x9801;
constexpr int64_t kPreviewRangeMs = 24ll * 60 * 60 * 1000;
constexpr int64_t kPreviewStepMs = 15ll * 60 * 1000;
constexpr int64_t kPreviewPageMs = 60ll * 60 * 1000;
constexpr float kCardGap = 12.0f;
constexpr float kCardLeftInset = 15.0f;
constexpr float kMapCardGap = 14.0f;
constexpr float kSegmentWidth = 480.0f;
constexpr float kSegmentItem = kSegmentWidth / 5.0f;
constexpr float kCityLabelWidth = 48.0f;
constexpr float kCityLabelHeight = 30.0f;
constexpr float kRowHeight = 182.0f;
constexpr float kRowGap = 14.0f;
const wchar_t* kTimerSounds(int index) {
  constexpr i18n::S ids[]={i18n::S::kClockWindowSystemDefault,i18n::S::kClockWindowExclamation,i18n::S::kClockWindowSystemSound,i18n::S::kControlMute};
  return i18n::TW(ids[index]);
}

std::string FormatTime(int minutes) {
  if (minutes < 0) return "—";
  char buffer[8] = {};
  std::snprintf(buffer, sizeof(buffer), "%02d:%02d", minutes / 60, minutes % 60);
  return buffer;
}

std::string FormatDuration(int64_t milliseconds) {
  if (milliseconds < 0) milliseconds = 0;
  const int64_t total = milliseconds / 1000;
  const int64_t hours = total / 3600;
  const int64_t minutes = (total / 60) % 60;
  const int64_t seconds = total % 60;
  char buffer[32] = {};
  if (hours > 0) {
    std::snprintf(buffer, sizeof(buffer), "%lld:%02lld:%02lld",
                  static_cast<long long>(hours), static_cast<long long>(minutes),
                  static_cast<long long>(seconds));
  } else {
    std::snprintf(buffer, sizeof(buffer), "%02lld:%02lld", static_cast<long long>(minutes),
                  static_cast<long long>(seconds));
  }
  return buffer;
}

std::string FormatStopwatch(int64_t milliseconds) {
  if (milliseconds < 0) milliseconds = 0;
  const int64_t total = milliseconds / 1000;
  const int64_t hours = total / 3600;
  const int64_t minutes = (total / 60) % 60;
  const int64_t seconds = total % 60;
  const int64_t centis = (milliseconds % 1000) / 10;
  char buffer[40] = {};
  if (hours > 0) {
    std::snprintf(buffer, sizeof(buffer), "%lld:%02lld:%02lld.%02lld",
                  static_cast<long long>(hours), static_cast<long long>(minutes),
                  static_cast<long long>(seconds), static_cast<long long>(centis));
  } else {
    std::snprintf(buffer, sizeof(buffer), "%02lld:%02lld.%02lld",
                  static_cast<long long>(minutes), static_cast<long long>(seconds),
                  static_cast<long long>(centis));
  }
  return buffer;
}

std::string FormatOffset(int offset_minutes) {
  const bool negative = offset_minutes < 0;
  const int absolute = std::abs(offset_minutes);
  char buffer[24] = {};
  if (absolute % 60 == 0) {
    std::snprintf(buffer, sizeof(buffer), "UTC%s%d", negative ? "-" : "+", absolute / 60);
  } else {
    std::snprintf(buffer, sizeof(buffer), "UTC%s%d:%02d", negative ? "-" : "+",
                  absolute / 60, absolute % 60);
  }
  return buffer;
}

int WeekdayMondayIndex(int sunday_index) { return (sunday_index + 6) % 7; }

ui::RectF InsetX(const ui::RectF& rect, float amount) {
  return ui::RectF{rect.left + amount, rect.top, rect.right - amount, rect.bottom};
}

}  // namespace

ClockWindow::ClockWindow(runtime::TimeSession* session, std::vector<runtime::CityEntry> cities,
                         ui::WorkspaceTokens tokens, ui::ThemePreference theme,
                         std::string accent, std::function<void()> on_session_changed)
    : session_(session),
      catalog_(std::move(cities)),
      workspace_tokens_(tokens),
      theme_preference_(theme),
      accent_(std::move(accent)),
      on_session_changed_(std::move(on_session_changed)) {
  if (session_) {
    visible_ = session_->cities();
    if (visible_.empty() && !catalog_.empty()) visible_.push_back(catalog_.front());
  }
}

ClockWindow::~ClockWindow() = default;

bool ClockWindow::Show(HWND owner, const RECT& physical_rect, UINT dpi,
                       std::string* error) {
  if (!session_) {
    if (error) *error = "clock window requires a time session";
    return false;
  }
  const int width_px = static_cast<int>(physical_rect.right - physical_rect.left);
  const int height_px = static_cast<int>(physical_rect.bottom - physical_rect.top);
  if (width_px <= 0 || height_px <= 0 || dpi == 0) {
    if (error) *error = "clock window rectangle is empty";
    return false;
  }
  if (ui::Window::hwnd()) {
    SetWindowPos(ui::Window::hwnd(), nullptr, physical_rect.left, physical_rect.top, width_px,
                 height_px, SWP_NOZORDER | SWP_NOACTIVATE);
    SetTheme(theme_preference_, accent_);
    ShowWindow(ui::Window::hwnd(), SW_SHOWNORMAL);
    SetForegroundWindow(ui::Window::hwnd());
    Refresh();
    return true;
  }
  layout_dpi_ = dpi;
  show_rect_ = physical_rect;
  const int width_dip = std::max(520, MulDiv(width_px, 96, static_cast<int>(dpi)));
  const int height_dip = std::max(420, MulDiv(height_px, 96, static_cast<int>(dpi)));
  auto options = WorkspaceOptions(L"DesktopWidgetClockWindow");
  options.title = i18n::TW(i18n::S::kClockClockAndFocus);  // “时钟与专注”
  options.width_dip = width_dip;
  options.height_dip = height_dip;
  options.min_width_dip = 520;
  options.min_height_dip = 420;
  // 全宽形态：不动 inset_sidebar 的侧栏语义，只借用它的 52 高顶带和三键位置。
  options.tiling = true;
  if (!ui::Window::Create(owner, options, error)) return false;
  SetWindowPos(ui::Window::hwnd(), nullptr, physical_rect.left, physical_rect.top, width_px,
               height_px, SWP_NOZORDER | SWP_NOACTIVATE);
  SetTheme(theme_preference_, accent_);
  ShowWindow(ui::Window::hwnd(), SW_SHOWNORMAL);
  SetForegroundWindow(ui::Window::hwnd());
  UpdateTickTimer();
  Refresh();
  // 同步跑一帧，让 snapshot() 在 Show 返回后即可用（验收导出依赖它）。
  UpdateWindow(ui::Window::hwnd());
  return true;
}

// 根据不变的城市 ID 刷新内置目录，保留用户列表顺序和时区。
void ClockWindow::LocalizeCities(const std::vector<runtime::CityEntry>& cities) {
  catalog_=cities;
  for(auto& city:visible_) for(const auto& entry:catalog_)
    if(entry.city_id==city.city_id) {city.local_name=entry.local_name;break;}
  Invalidate();
}
void ClockWindow::Refresh() {
  if (!session_) return;
  const int64_t now = session_->NowUnixMs();
  if (!status_.empty() && status_until_ms_ != 0 && now >= status_until_ms_) {
    status_.clear();
    status_error_ = false;
    status_until_ms_ = 0;
  }
  UpdateTickTimer();
  Invalidate();
}

void ClockWindow::SetTab(int index) {
  const int clamped = std::clamp(index, 0, static_cast<int>(kTabCount) - 1);
  tab_ = clamped;
  preview_active_ = false;
  preview_hover_ = false;
  preview_offset_ms_ = 0;
  page_scroll_ = 0.0f;
  focused_id_.clear();
  card_scroll_=0;
  SetStatus(std::string(), false);
  Refresh();
}

// ---------------------------------------------------------------------------
// 布局

void ClockWindow::Layout(ui::Canvas* canvas) {
  const float width = body_rect().right;
  const float height = body_rect().bottom;
  snapshot_ = ui::LayoutSnapshot{};
  action_ids_.clear();
  cards_.clear();
  markers_.clear();
  alarm_rows_.clear();
  timer_rows_.clear();
  if (!(width > 0.0f) || !(height > 0.0f)) return;

  ui::WorkspaceSpec spec;
  spec.mode = ui::WorkspaceMode::kFullWidth;
  spec.inset = workspace_tokens_.rail_inset;
  workspace_ = ui::ComputeWorkspace(width, height, spec, workspace_tokens_);
  now_unix_ms_ = session_ ? session_->NowUnixMs() : 0;

  ui::SnapshotBuilder builder(++layout_generation_, width, height, dpi());
  BuildTabStrip(builder);
  switch (tab_) {
    case kWorld: BuildWorld(builder, canvas, now_unix_ms_); break;
    case kAlarm: BuildAlarm(builder, now_unix_ms_); break;
    case kStopwatch: BuildStopwatch(builder, now_unix_ms_); break;
    case kTimer: BuildTimer(builder, now_unix_ms_); break;
    case kFocus: BuildFocus(builder, now_unix_ms_); break;
    default: break;
  }
  builder.Finish();
  snapshot_ = builder.Take();

  for (const ui::SnapshotElement& element : snapshot_.elements) {
    if (!element.action.empty()) action_ids_.push_back(element.id);
  }
  if (!hover_id_.empty() && !ui::FindElement(snapshot_, hover_id_)) hover_id_.clear();
  if (!focused_id_.empty() && !ui::FindElement(snapshot_, focused_id_)) focused_id_.clear();
  UpdateTickTimer();
}

void ClockWindow::BuildTabStrip(ui::SnapshotBuilder& builder) {
  tabs_ = TabStrip{};
  const float available =
      std::max(0.0f, workspace_.top_band.Width() - 2.0f * 118.0f);
  tabs_.overflow = available < kSegmentWidth;
  std::vector<int> visible;
  if (!tabs_.overflow) {
    for (int index = 0; index < kTabCount; ++index) visible.push_back(index);
  } else {
    const int max_items =
        std::clamp(static_cast<int>((available - 56.0f) / kSegmentItem), 2, 4);
    const int first = std::clamp(tab_ - max_items / 2, 0, kTabCount - max_items);
    for (int index = 0; index < max_items; ++index) visible.push_back(first + index);
  }
  std::vector<float> widths;
  widths.reserve(visible.size() + 1);
  for (size_t index = 0; index < visible.size(); ++index) widths.push_back(kSegmentItem);
  if (tabs_.overflow) widths.push_back(56.0f);
  const float center = workspace_.top_band.Width() * 0.5f;
  const ui::RectF track =
      ui::SegmentRect(center, 8.0f, widths, workspace_tokens_);
  const std::vector<ui::RectF> items =
      ui::SegmentItems(track, widths, workspace_tokens_);
  if (items.size() != widths.size()) return;

  tabs_.visible = visible;
  tabs_.rects.assign(items.begin(), items.begin() + static_cast<ptrdiff_t>(visible.size()));
  for (size_t index = 0; index < visible.size(); ++index) {
    const int tab = visible[index];
    const std::string id = "tab:" + std::to_string(tab);
    ui::SnapshotAction action;
    action.kind = ui::SnapshotActionKind::kSegment;
    action.target = id;
    ui::SnapshotElement& element = builder.Add(id, items[index], action);
    element.text = Wide(TabLabel(tab));
    element.accessible_name = element.text;
    element.selected = tab == tab_;
    builder.SetFocusOrder(id, builder.NextFocusOrder());
  }
  if (tabs_.overflow) {
    tabs_.more = items.back();
    ui::SnapshotAction action;
    action.kind = ui::SnapshotActionKind::kTool;
    action.target = "tab.more";
    ui::SnapshotElement& element = builder.Add("tab.more", tabs_.more, action);
    element.text = L"…";
    element.accessible_name = Wide(std::string(i18n::T(i18n::S::kClockMore)));
    builder.SetFocusOrder("tab.more", builder.NextFocusOrder());
  }

  // 全局加号：随页签改变可访问名称；秒表页隐藏。
  plus_rect_ = ui::RectF{workspace_.top_band.Width() - 16.0f - workspace_tokens_.icon_button,
                         8.0f,
                         workspace_.top_band.Width() - 16.0f,
                         8.0f + workspace_tokens_.icon_button};
  if (tab_ != kStopwatch) {
    ui::SnapshotAction action;
    action.kind = ui::SnapshotActionKind::kTool;
    action.target = "tool.add";
    ui::SnapshotElement& element = builder.Add("tool:add", plus_rect_, action);
    element.text = L"+";
    switch (tab_) {
      case kWorld: element.accessible_name = Wide(std::string(i18n::T(i18n::S::kClockWindowAddCity))); break;
      case kAlarm: element.accessible_name = Wide(std::string(i18n::T(i18n::S::kClockWindowNewAlarm))); break;
      case kTimer: element.accessible_name = Wide(std::string(i18n::T(i18n::S::kClockWindowNewTimer))); break;
      case kFocus: element.accessible_name = Wide(std::string(i18n::T(i18n::S::kClockWindowFocusSettings))); break;
      default: element.accessible_name = Wide(std::string(i18n::T(i18n::S::kCommonAdd))); break;
    }
    builder.SetFocusOrder("tool:add", builder.NextFocusOrder());
  }
}

void ClockWindow::BuildWorld(ui::SnapshotBuilder& builder, ui::Canvas* canvas,
                             int64_t now_unix_ms) {
  const ui::RectF& content = workspace_.content;
  float card_width = workspace_tokens_.card_width;
  const float card_height = workspace_tokens_.card_height;
  const int count = static_cast<int>(visible_.size());
  const float region_width = std::max(1.0f, content.Width() - 2.0f * kCardLeftInset);
  card_columns_ = count > 0
                      ? std::min(count, std::max(1, static_cast<int>(std::floor(
                                                      (region_width + kCardGap) /
                                                      (card_width + kCardGap)))))
                      : 1;
  if(count>=card_columns_) card_width=(region_width-kCardGap*(card_columns_-1))/card_columns_;
  card_rows_ = count > 0 ? (count + card_columns_ - 1) / card_columns_ : 1;
  const float cards_height =
      static_cast<float>(card_rows_) * card_height +
      static_cast<float>(std::max(0, card_rows_ - 1)) * kCardGap;
  const float available = content.Height();
  // 地图固定在上方，只允许城市卡片滚动。
  short_page_=false;
  page_scroll_=page_scroll_max_=0;
  const float map_height=std::max(1.f,std::min(available-kMapCardGap-card_height,
                                             content.Width()*.5f));
  const float top=content.top;
  map_area_ = ui::RectF{content.left, top, content.right, top + map_height};
  map_ = FitViewport(map_area_);

  const float cards_top = map_area_.bottom + kMapCardGap;
  const float view_height=std::max(1.f,content.bottom-cards_top);
  card_track_ = ui::RectF{content.left + kCardLeftInset, cards_top,
                          content.right - kCardLeftInset, cards_top + cards_height};
  card_view_ = ui::RectF{card_track_.left, cards_top, card_track_.right,
                         cards_top + view_height};
  card_scroll_max_ = std::max(0.0f, cards_height - view_height);
  card_scroll_ = std::clamp(card_scroll_, 0.0f, card_scroll_max_);

  const int64_t display_now = preview_active_ ? now_unix_ms + preview_offset_ms_ : now_unix_ms;
  std::vector<runtime::CityTime> times;
  times.reserve(visible_.size());
  for (const runtime::CityEntry& city : visible_) {
    times.push_back(runtime::LocalTimeFor(city, display_now));
  }
  float label_width = kCityLabelWidth;
  if (canvas) {
    for (const runtime::CityEntry& city : visible_) {
      const float width =
          canvas->MeasureText(Wide(city.local_name), Style(11.0f, 600), 220.0f).width;
      label_width = std::max(label_width, width + 8.0f);
    }
  }
  markers_ = PlaceCities(map_, visible_, times, label_width, kCityLabelHeight);
  city_label_width_ = label_width;
  dropped_city_labels_ = 0;
  for (const CityMarker& marker : markers_) {
    if (marker.x >= 0.0f && marker.label.empty()) ++dropped_city_labels_;
  }
  cards_.reserve(times.size());
  for (size_t index = 0; index < visible_.size() && index < times.size(); ++index) {
    WorldCardView card;
    card.city = visible_[index];
    card.time = times[index];
    const int column = static_cast<int>(index) % card_columns_;
    const int row = static_cast<int>(index) / card_columns_;
    const float left = card_track_.left +
                       static_cast<float>(column) * (card_width + kCardGap);
    const float top_y = card_track_.top +
                        static_cast<float>(row) * (card_height + kCardGap) - card_scroll_;
    card.rect = ui::RectF{left, top_y, left + card_width, top_y + card_height};
    if (card.time.local_minutes >= 0) {
      card.sun = runtime::ComputeSunTimes(card.time.local_date, card.city.latitude,
                                          card.city.longitude,
                                          card.time.offset_minutes / 60.0);
    }
    cards_.push_back(std::move(card));
  }

  ui::SnapshotAction map_action;
  map_action.kind = ui::SnapshotActionKind::kTool;
  map_action.target = "map.preview";
  ui::SnapshotElement& map = builder.Add("map", map_.rect, map_action);
  map.accessible_name = Wide(std::string(i18n::T(i18n::S::kClockWindowWorldMapPreviewTime)));
  builder.SetFocusOrder("map", builder.NextFocusOrder());
  builder.SetClip("map", content);

  const ui::RectF card_clip = short_page_ ? content : card_view_;
  for (const WorldCardView& card : cards_) {
    ui::SnapshotAction action;
    action.kind = ui::SnapshotActionKind::kCard;
    action.target = "city:" + card.city.city_id;
    const std::string id = "city:" + card.city.city_id;
    ui::SnapshotElement& element = builder.Add(id, card.rect, action);
    element.text = Wide(card.city.local_name);
    element.accessible_name =
        Wide(card.city.local_name + " " + FormatTime(card.time.local_minutes));
    builder.SetClip(id, card_clip);
    builder.SetFocusOrder(id, builder.NextFocusOrder());
  }

  if (preview_active_) {
    preview_bar_ = ui::RectF{map_.rect.left + 12.0f, map_.rect.bottom - 50.0f,
                             map_.rect.right - 12.0f, map_.rect.bottom - 10.0f};
    preview_now_ = ui::RectF{preview_bar_.right - 72.0f, preview_bar_.top + 8.0f,
                             preview_bar_.right - 12.0f, preview_bar_.bottom - 8.0f};
    ui::SnapshotAction ruler;
    ruler.kind = ui::SnapshotActionKind::kTool;
    ruler.target = "preview.ruler";
    ui::SnapshotElement& bar = builder.Add("preview.bar", preview_bar_, ruler);
    bar.accessible_name = Wide(std::string(i18n::T(i18n::S::kClockWindowTimePreviewRuler)));
    builder.SetFocusOrder("preview.bar", builder.NextFocusOrder());
    ui::SnapshotAction now;
    now.kind = ui::SnapshotActionKind::kTool;
    now.target = "preview.now";
    ui::SnapshotElement& now_element = builder.Add("preview.now", preview_now_, now);
    now_element.text = Wide(std::string(i18n::T(i18n::S::kUiNow)));
    now_element.accessible_name = now_element.text;
    builder.SetFocusOrder("preview.now", builder.NextFocusOrder());
  }
}

void ClockWindow::BuildAlarm(ui::SnapshotBuilder& builder, int64_t now_unix_ms) {
  (void)now_unix_ms;
  const ui::RectF& content = workspace_.content;
  ui::RectF view{content.left + 16.0f, content.top + 12.0f, content.right - 16.0f,
                 content.bottom - 8.0f};
  std::vector<const runtime::Alarm*> order;
  if (session_) {
    for (const runtime::Alarm& alarm : session_->alarms()) order.push_back(&alarm);
  }
  std::stable_sort(order.begin(), order.end(),
                   [](const runtime::Alarm* a, const runtime::Alarm* b) {
                     const int64_t trigger_a = a->next_trigger_unix_ms > 0
                                                   ? a->next_trigger_unix_ms
                                                   : std::numeric_limits<int64_t>::max();
                     const int64_t trigger_b = b->next_trigger_unix_ms > 0
                                                   ? b->next_trigger_unix_ms
                                                   : std::numeric_limits<int64_t>::max();
                     if (trigger_a != trigger_b) return trigger_a < trigger_b;
                     if (a->local_time_minutes != b->local_time_minutes) {
                       return a->local_time_minutes < b->local_time_minutes;
                     }
                     return a->id < b->id;
                   });
  const int columns=std::max(1,static_cast<int>((view.Width()+kRowGap)/(192+kRowGap)));
  const float total_height = static_cast<float>((order.size()+columns-1)/columns)*(kRowHeight+kRowGap);
  alarm_scroll_max_ = std::max(0.0f, total_height - view.Height());
  alarm_scroll_ = std::clamp(alarm_scroll_, 0.0f, alarm_scroll_max_);
  for (size_t index = 0; index < order.size(); ++index) {
    const runtime::Alarm& alarm = *order[index];
    const float top = view.top + static_cast<float>(index/columns)*(kRowHeight+kRowGap)-alarm_scroll_;
    const float left=view.left+static_cast<float>(index%columns)*(192+kRowGap);
    const ui::RectF row{left,top,left+192,top+kRowHeight};
    alarm_rows_.push_back(SimpleRow{alarm.id, row});
    ui::SnapshotAction action;
    action.kind = ui::SnapshotActionKind::kListRow;
    action.target = "alarm.row:" + alarm.id;
    ui::SnapshotElement& element =
        builder.Add("alarm:" + alarm.id, row, action);
    element.text = Wide(FormatTime(alarm.local_time_minutes));
    element.accessible_name =
        Wide(FormatTime(alarm.local_time_minutes) + " " + alarm.label);
    element.selected = false;
    builder.SetClip("alarm:" + alarm.id, view);
    builder.SetFocusOrder("alarm:" + alarm.id, builder.NextFocusOrder());

    const ui::RectF toggle{left+20,top+134,left+70,top+158};
    ui::SnapshotAction toggle_action;
    toggle_action.kind = ui::SnapshotActionKind::kTool;
    toggle_action.target = "alarm.toggle:" + alarm.id;
    ui::SnapshotElement& toggle_element =
        builder.Add("alarm.toggle:" + alarm.id, toggle, toggle_action);
    toggle_element.accessible_name =
        Wide(alarm.enabled ? std::string(i18n::T(i18n::S::kClockWindowDisableAlarm))
                           : std::string(i18n::T(i18n::S::kClockWindowEnableAlarm)));
    toggle_element.selected = alarm.enabled;
    builder.SetFocusOrder("alarm.toggle:" + alarm.id, builder.NextFocusOrder());

    builder.SetClip("alarm.toggle:"+alarm.id,view);
    const ui::RectF time_rect{left+10,top+16,left+158,top+74};
    ui::SnapshotAction time_action;
    time_action.kind = ui::SnapshotActionKind::kTool;
    time_action.target = "alarm.time:" + alarm.id;
    ui::SnapshotElement& time_element =
        builder.Add("alarm.time:" + alarm.id, time_rect, time_action);
    time_element.accessible_name = Wide(std::string(i18n::T(i18n::S::kClockWindowChangeAlarmTime)));
    builder.SetFocusOrder("alarm.time:" + alarm.id, builder.NextFocusOrder());

    builder.SetClip("alarm.time:"+alarm.id,view);
    const ui::RectF more{row.right-34,top+6,row.right-4,top+36};
    ui::SnapshotAction more_action;
    more_action.kind = ui::SnapshotActionKind::kTool;
    more_action.target = "alarm.more:" + alarm.id;
    ui::SnapshotElement& more_element =
        builder.Add("alarm.more:" + alarm.id, more, more_action);
    more_element.text = L"…";
    builder.SetClip("alarm.more:"+alarm.id,view);
    more_element.accessible_name = Wide(std::string(i18n::T(i18n::S::kClockWindowAlarmActions)));
    builder.SetFocusOrder("alarm.more:" + alarm.id, builder.NextFocusOrder());
  }
}

void ClockWindow::BuildStopwatch(ui::SnapshotBuilder& builder, int64_t now_unix_ms) {
  (void)now_unix_ms;
  const ui::RectF& content = workspace_.content;
  stopwatch_text_ = ui::RectF{content.left + 24.0f, content.top + 18.0f,
                              content.right - 24.0f, content.top + 150.0f};
  const runtime::TimerSession* session = Stopwatch();
  const runtime::SessionState state = session ? session->state : runtime::SessionState::kIdle;
  const float center=(content.left+content.right)*.5f;
  const float y=content.bottom-76;
  const bool running=state==runtime::SessionState::kRunning;
  const bool paused=state==runtime::SessionState::kPaused;
  auto button=[&](const char* id,float left,const char* target,const wchar_t* text,bool enabled){
    ui::SnapshotAction a;
    a.kind=ui::SnapshotActionKind::kTool;
    a.target=target;
    auto& e=builder.Add(id,{left,y,left+150,y+30},a);
    e.accessible_name=e.text=text;
    e.disabled=!enabled;
    builder.SetFocusOrder(id,builder.NextFocusOrder());
  };
  button("stopwatch.primary",center+10,running?"stopwatch.pause":paused?"stopwatch.resume":"stopwatch.start",
         running?i18n::TW(i18n::S::kMediaPause):paused?i18n::TW(i18n::S::kGameResume):i18n::TW(i18n::S::kSettingsSectionStartup),true);
  button("stopwatch.secondary",center-160,running?"stopwatch.lap":"stopwatch.reset",
         paused?i18n::TW(i18n::S::kStopwatchReset):i18n::TW(i18n::S::kClockWindowLap),running||paused);
  const float half=std::min(202.f,content.Width()*.46f);
  lap_view_={center-half,content.top+184,center+half,y-14};
  const int lap_count = session ? static_cast<int>(session->laps.size()) : 0;
  lap_scroll_max_ =
      std::max(0.0f, static_cast<float>(lap_count) * 32.0f - lap_view_.Height());
  lap_scroll_ = std::clamp(lap_scroll_, 0.0f, lap_scroll_max_);

}

void ClockWindow::BuildTimer(ui::SnapshotBuilder& builder, int64_t now_unix_ms) {
  (void)now_unix_ms;
  const ui::RectF& content = workspace_.content;
  const float center=(content.left+content.right)*.5f;
  const bool active=session_ && std::any_of(session_->sessions().begin(),session_->sessions().end(),
    [](const auto& t){return t.kind==runtime::SessionKind::kCountdown;});
  const bool history=session_ && !session_->recent().empty() && !active;
  const float label_y=content.top+(active?20.f:history?std::clamp(content.Height()-492.f,6.f,content.Height()*.2f):content.Height()*.2f);
  const float step=std::min(138.f,content.Width()/3.5f);
  for (int index = 0; index < 3; ++index) {
    const float left=center+(index-1)*step;
    timer_fields_rect_[index]={left-step*.43f,label_y+20,left+step*.43f,label_y+124};
    ui::SnapshotAction action;
    action.kind = ui::SnapshotActionKind::kTool;
    action.target = "timer.field:" + std::to_string(index);
    const std::string id = "timer.field:" + std::to_string(index);
    ui::SnapshotElement& element =
        builder.Add(id, timer_fields_rect_[index], action);
    element.text = Wide(timer_fields_[index]);
    element.accessible_name =
        Wide(std::string(index == 0 ? std::string(i18n::T(i18n::S::kUiH2))
                                    : index == 1 ? std::string(i18n::T(i18n::S::kUiM))
                                                 : std::string(i18n::T(i18n::S::kUiS))) +
             " " + timer_fields_[index]);
    element.focused = id == focused_id_;
    builder.SetFocusOrder(id, builder.NextFocusOrder());
  }

  auto& sound=builder.Add("timer.sound",{center-100,label_y+156,center+100,label_y+181},
                          {ui::SnapshotActionKind::kTool,"timer.sound",-1});
  sound.text=sound.accessible_name=kTimerSounds(timer_sound_);
  builder.SetFocusOrder("timer.sound",builder.NextFocusOrder());
  const float button_y=label_y+(active?206.f:std::clamp(content.bottom-label_y-(history?275.f:46.f),206.f,350.f));
  if(history){
    const int count=int(session_->recent().size());
    recent_width_=std::min(191.f,(content.Width()-32-8*(count-1))/count);
    const float y=std::min(content.bottom-38,button_y+225);
    for(int n=0;n<count;++n){
      const float x=content.left+16+n*(recent_width_+8);
      for(int i=0;i<2;++i){
        std::string key=(i?"timer.again:":"timer.forget:")+std::to_string(n);
        float left=x+(i?recent_width_-36:6);
        auto& btn=builder.Add(key,{left,y,left+30,y+30},{ui::SnapshotActionKind::kTool,key,-1});
        btn.text=btn.accessible_name=i?i18n::TW(i18n::S::kClockWindowRestart):i18n::TW(i18n::S::kClockWindowRemoveRecent);
        builder.SetFocusOrder(key,builder.NextFocusOrder());
      }
    }
  }
  timer_start_rect_={center+10,button_y,center+160,button_y+30};
  ui::SnapshotAction clear;
  clear.kind=ui::SnapshotActionKind::kTool;
  clear.target="timer.clear";
  auto& reset=builder.Add("timer.clear",{center-160,button_y,center-10,button_y+30},clear);
  reset.text=reset.accessible_name=i18n::TW(i18n::S::kUiCancel);
  builder.SetFocusOrder("timer.clear",builder.NextFocusOrder());
  ui::SnapshotAction start_action;
  start_action.kind = ui::SnapshotActionKind::kTool;
  start_action.target = "timer.start";
  ui::SnapshotElement& start = builder.Add("timer.start", timer_start_rect_, start_action);
  start.text = Wide(i18n::T(i18n::S::kStopwatchStart));
  start.accessible_name = start.text;
  builder.SetFocusOrder("timer.start", builder.NextFocusOrder());

  // 并行计时卡：按会话 ID 定位，互不影响。
  std::vector<const runtime::TimerSession*> timers;
  if (session_) {
    for (const runtime::TimerSession& item : session_->sessions()) {
      if (item.kind == runtime::SessionKind::kCountdown) timers.push_back(&item);
    }
  }
  std::stable_sort(timers.begin(), timers.end(),
                   [](const runtime::TimerSession* a, const runtime::TimerSession* b) {
                     return a->id < b->id;
                   });
  const float card_width = workspace_tokens_.card_width;
  const float card_height = 118.0f;
  const float track_left = content.left + 24.0f;
  const float track_right = content.right - 24.0f;
  const int columns = std::max(
      1, static_cast<int>(std::floor((track_right - track_left + kCardGap) /
                                     (card_width + kCardGap))));
  const int rows = timers.empty() ? 0 : (static_cast<int>(timers.size()) + columns - 1) /
                                          columns;
  const float track_top = label_y + 254;
  timer_cards_view_ = ui::RectF{content.left, track_top, content.right,
                                content.bottom - 8.0f};
  const float track_height = static_cast<float>(rows) * (card_height + kCardGap);
  timer_rows_.clear();
  timer_scroll_max_ = std::max(0.0f, track_top + track_height - (content.bottom - 8.0f));
  timer_scroll_ = std::clamp(timer_scroll_, 0.0f, timer_scroll_max_);
  for (size_t index = 0; index < timers.size(); ++index) {
    const int column = static_cast<int>(index) % columns;
    const int row = static_cast<int>(index) / columns;
    const float left = track_left + static_cast<float>(column) * (card_width + kCardGap);
    const float top = track_top + static_cast<float>(row) * (card_height + kCardGap) -
                      timer_scroll_;
    const ui::RectF card{left, top, left + card_width, top + card_height};
    timer_rows_.push_back(SimpleRow{timers[index]->id, card});
    ui::SnapshotAction card_action;
    card_action.kind = ui::SnapshotActionKind::kCard;
    card_action.target = "timer.card:" + timers[index]->id;
    const std::string card_id = "timer.card:" + timers[index]->id;
    ui::SnapshotElement& element = builder.Add(card_id, card, card_action);
    element.text = Wide(FormatDuration(session_->RemainingMs(*timers[index], now_unix_ms_)));
    element.accessible_name = element.text;
    builder.SetFocusOrder(card_id, builder.NextFocusOrder());

    const bool running = timers[index]->state == runtime::SessionState::kRunning;
    const ui::RectF pause{card.left + 12.0f, card.bottom - 38.0f, card.left + 92.0f,
                          card.bottom - 10.0f};
    ui::SnapshotAction pause_action;
    pause_action.kind = ui::SnapshotActionKind::kTool;
    pause_action.target = "timer.pause:" + timers[index]->id;
    ui::SnapshotElement& pause_element =
        builder.Add("timer.pause:" + timers[index]->id, pause, pause_action);
    pause_element.text = Wide(running ? i18n::T(i18n::S::kPomodoroPause)
                                      : i18n::T(i18n::S::kStopwatchStart));
    pause_element.accessible_name = pause_element.text;
    builder.SetFocusOrder("timer.pause:" + timers[index]->id, builder.NextFocusOrder());

    const ui::RectF stop{card.left + 100.0f, card.bottom - 38.0f, card.right - 12.0f,
                         card.bottom - 10.0f};
    ui::SnapshotAction stop_action;
    stop_action.kind = ui::SnapshotActionKind::kTool;
    stop_action.target = "timer.stop:" + timers[index]->id;
    ui::SnapshotElement& stop_element =
        builder.Add("timer.stop:" + timers[index]->id, stop, stop_action);
    stop_element.text = Wide(std::string(i18n::T(i18n::S::kListEnd)));
    stop_element.accessible_name = stop_element.text;
    builder.SetFocusOrder("timer.stop:" + timers[index]->id, builder.NextFocusOrder());
  }
}

void ClockWindow::BuildFocus(ui::SnapshotBuilder& builder, int64_t now_unix_ms) {
  (void)now_unix_ms;
  const ui::RectF& content = workspace_.content;
  const runtime::TimerSession* session = FocusSession();
  const float radius =
      std::clamp(std::min(content.Width() * 0.30f, content.Height() * 0.28f), 64.0f, 138.0f);
  focus_radius_ = radius;
  const float center_x = (content.left + content.right) * 0.5f;
  const float center_y = content.top + content.Height() * 0.40f;
  focus_ring_ = ui::RectF{center_x - radius, center_y - radius, center_x + radius,
                          center_y + radius};
  const float button_y = std::min(center_y + radius + 26.0f, content.bottom - 56.0f);
  const float button_width = 104.0f;
  const float gap = 10.0f;
  const float total = button_width * 3.0f + gap * 2.0f;
  const float left = center_x - total * 0.5f;
  const runtime::SessionState state =
      session ? session->state : runtime::SessionState::kIdle;
  const bool running = state == runtime::SessionState::kRunning;
  const bool paused = state == runtime::SessionState::kPaused;
  const char* primary = running ? "focus.pause" : (paused ? "focus.resume" : "focus.start");
  const struct {
    const char* id;
    const char* command;
    std::string label;
  } buttons[3] = {
      {"focus.primary", primary,
       std::string(running ? i18n::T(i18n::S::kPomodoroPause)
                           : (paused ? i18n::T(i18n::S::kStopwatchStart)
                                     : i18n::T(i18n::S::kPomodoroStart)))},
      {"focus.skip", "focus.skip", std::string(i18n::T(i18n::S::kPomodoroSkip))},
      {"focus.reset", "focus.reset", std::string(i18n::T(i18n::S::kPomodoroReset))},
  };
  for (int index = 0; index < 3; ++index) {
    const ui::RectF rect{left + static_cast<float>(index) * (button_width + gap), button_y,
                         left + static_cast<float>(index) * (button_width + gap) +
                             button_width,
                         button_y + 36.0f};
    ui::SnapshotAction action;
    action.kind = ui::SnapshotActionKind::kTool;
    action.target = buttons[index].command;
    ui::SnapshotElement& element = builder.Add(buttons[index].id, rect, action);
    element.text = Wide(buttons[index].label);
    element.accessible_name = element.text;
    builder.SetFocusOrder(buttons[index].id, builder.NextFocusOrder());
  }
}

// ---------------------------------------------------------------------------
// 绘制

void ClockWindow::OnPaint(ui::Canvas& canvas) {
  Layout(&canvas);
  const ui::WorkspaceTokens::Palette& workspace_colors = WorkspaceColors();
  if (theme().dark) canvas.FillRect(workspace_.content, ui::Mix(workspace_colors.dial_face, workspace_colors.card_surface, .62f));
  PaintTopBand(canvas);
  switch (tab_) {
    case kWorld: PaintWorld(canvas, now_unix_ms_); break;
    case kAlarm: PaintAlarm(canvas); break;
    case kStopwatch: PaintStopwatch(canvas, now_unix_ms_); break;
    case kTimer: PaintTimer(canvas, now_unix_ms_); break;
    case kFocus: PaintFocus(canvas, now_unix_ms_); break;
    default: break;
  }

  if (!focused_id_.empty()) {
    if (const ui::SnapshotElement* element = ui::FindElement(snapshot_, focused_id_)) {
      if (ui::IsInteractive(*element)) {
        canvas.DrawFocusRing(element->hit, 6.0f, ThemePalette().focus, 2.0f);
      }
    }
  }
  PaintStatus(canvas);
}

void ClockWindow::PaintTopBand(ui::Canvas& canvas) {
  const ui::Palette& palette = ThemePalette();
  const ui::WorkspaceTokens::Palette& colors = WorkspaceColors();
  canvas.FillRect(workspace_.top_band, theme().dark ? ui::Mix(colors.dial_face, colors.card_surface, .62f) : palette.window);
  canvas.DrawLine(0.0f, workspace_.top_band.bottom - 0.5f, workspace_.top_band.right,
                  workspace_.top_band.bottom - 0.5f, palette.divider, 1.0f);

  // 轨道与选片
  if (!tabs_.visible.empty()) {
    const ui::SnapshotElement* first =
        ui::FindElement(snapshot_, "tab:" + std::to_string(tabs_.visible.front()));
    const ui::SnapshotElement* last =
        ui::FindElement(snapshot_, "tab:" + std::to_string(tabs_.visible.back()));
    const ui::SnapshotElement* more =
        tabs_.overflow ? ui::FindElement(snapshot_, "tab.more") : nullptr;
    if (first && last) {
      const float right = more ? more->draw.right : last->draw.right;
      const ui::RectF track{first->draw.left, first->draw.top, right,
                            first->draw.bottom};
      canvas.FillRoundRect(track, workspace_tokens_.segment_radius,
                           colors.segment_track);
    }
  }
  if (tabs_.overflow) {
    if (const ui::SnapshotElement* more = ui::FindElement(snapshot_, "tab.more")) {
      const bool hovered = hover_id_ == "tab.more";
      if (hovered) {
        canvas.FillRoundRect(more->draw.Inset(2.0f), 10.0f, colors.segment_thumb);
      }
      canvas.DrawGlyph(L'', more->draw, 14.0f,
                       hovered ? palette.text : palette.secondary);
    }
  }

  for (int tab : tabs_.visible) {
    if (tab < 0 || tab >= kTabCount) continue;
    const std::string id = "tab:" + std::to_string(tab);
    const ui::SnapshotElement* element = ui::FindElement(snapshot_, id);
    if (!element) continue;
    const bool selected = tab == tab_;
    if (selected) {
      ui::RectF thumb = element->draw.Inset(2.0f);
      thumb.top += 4.0f;
      thumb.bottom -= 4.0f;
      canvas.FillRoundRect(thumb, workspace_tokens_.segment_radius - 4.0f,
                           colors.segment_thumb);
    }
    canvas.DrawTextUtf8(TabLabel(tab), InsetX(element->draw, 4.0f),
                        Style(workspace_tokens_.segment_text, selected ? 600 : 500,
                              ui::TextAlign::kCenter),
                        selected ? palette.text : palette.secondary);
  }

  if (const ui::SnapshotElement* add = ui::FindElement(snapshot_, "tool:add")) {
    const bool hovered = hover_id_ == "tool:add";
    if (hovered) {
      canvas.FillRoundRect(add->draw.Inset(2.0f), 10.0f, colors.segment_thumb);
    }
    const ui::Color ink = hovered ? palette.text : palette.secondary;
    const float center_x = (add->draw.left + add->draw.right) * 0.5f;
    const float center_y = (add->draw.top + add->draw.bottom) * 0.5f;
    canvas.DrawLine(center_x - 7.0f, center_y, center_x + 7.0f, center_y, ink, 1.6f);
    canvas.DrawLine(center_x, center_y - 7.0f, center_x, center_y + 7.0f, ink, 1.6f);
  }
}

void ClockWindow::PaintLand(ui::Canvas& canvas, int64_t utc) {
  static constexpr short vertices[][2] = {
#include "../resources/data/world_land.inc"
  };
  using Microsoft::WRL::ComPtr;
  auto* target = canvas.target();
  ComPtr<ID2D1Factory> factory;
  target->GetFactory(&factory);
  if (!land_) {
    ComPtr<ID2D1PathGeometry> path;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(&path)) || FAILED(path->Open(&sink))) return;
    bool open = false;
    for (const auto& v : vertices) {
      if (v[0] == 32767) {
        if (open) sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        open = false;
        continue;
      }
      const auto point = D2D1::Point2F(180.f + v[0] * .01f, 87.8f - v[1] * .01f);
      if (open) sink->AddLine(point);
      else sink->BeginFigure(point, D2D1_FIGURE_BEGIN_FILLED);
      open = true;
    }
    if (open) sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (FAILED(sink->Close())) return;
    land_ = path;
  }
  const auto& colors = WorkspaceColors();
  ComPtr<ID2D1SolidColorBrush> brush;
  if (FAILED(target->CreateSolidColorBrush(colors.map_land_light.ToD2D(), &brush))) return;
  D2D1_MATRIX_3X2_F original;
  target->GetTransform(&original);
  const auto& rect = map_.rect;
  canvas.PushClip(rect);
  target->SetTransform(D2D1::Matrix3x2F::Scale(rect.Width()/360.f, rect.Height()/175.6f) *
                       D2D1::Matrix3x2F::Translation(rect.left, rect.top) * original);
  target->FillGeometry(land_.Get(), brush.Get());
  target->SetTransform(original);
  // The pole opposite the sun is in darkness. Close the terminator along that edge.
  const auto points = TerminatorCurve(utc, map_);
  ComPtr<ID2D1PathGeometry> shade;
  ComPtr<ID2D1GeometrySink> sink;
  if (points.size() >= 4 && SUCCEEDED(factory->CreatePathGeometry(&shade)) && SUCCEEDED(shade->Open(&sink))) {
    const auto day = calendar::LocalDateFromUnixMs(utc);
    const int md = day.month * 100 + day.day;
    const float edge = md >= 321 && md < 923 ? rect.bottom : rect.top;
    sink->BeginFigure({rect.left, edge}, D2D1_FIGURE_BEGIN_FILLED);
    for (size_t i = 0; i + 1 < points.size(); i += 2) sink->AddLine({points[i], points[i+1]});
    sink->AddLine({rect.right, edge});
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (SUCCEEDED(sink->Close())) {
      brush->SetColor(ui::WithAlpha(colors.map_ocean, 0.60f).ToD2D());
      target->FillGeometry(shade.Get(), brush.Get());
    }
  }
  canvas.PopClip();
}

void ClockWindow::PaintWorld(ui::Canvas& canvas, int64_t now_unix_ms) {
  const ui::Palette& palette = ThemePalette();
  const ui::WorkspaceTokens::Palette& colors = WorkspaceColors();
  const ui::RectF& content = workspace_.content;
  canvas.PushClip(content);

  if (map_.rect.Width() > 0.0f && map_.rect.Height() > 0.0f) {
    // 投影区外保留海洋留边，避免宽窗出现窗口底色断带。
    canvas.FillRect(map_area_, colors.map_ocean);
    canvas.FillRect(map_.rect, colors.map_ocean);
    PaintLand(canvas, preview_active_ ? now_unix_ms + preview_offset_ms_ : now_unix_ms);
    // 经线
    const ui::Color graticule = ui::Mix(colors.map_ocean, colors.map_land_light, 0.22f);
    const std::vector<float> lines = GraticuleLon(map_, 13);
    for (size_t index = 0; index + 3 < lines.size(); index += 4) {
      canvas.DrawLine(lines[index], lines[index + 1], lines[index + 2], lines[index + 3],
                      graticule, 1.0f);
    }
    // 晨昏线：跨 ±180° 的 x 跳变处切段。
    const std::vector<float> terminator =
        TerminatorCurve(preview_active_ ? now_unix_ms + preview_offset_ms_ : now_unix_ms, map_);
    const ui::Color night_line =
        ui::WithAlpha(palette.text, 0.44f);
    const float split = map_.rect.Width() * 0.5f;
    for (size_t index = 0; index + 3 < terminator.size(); index += 2) {
      if (std::fabs(terminator[index + 2] - terminator[index]) > split) continue;
      canvas.DrawLine(terminator[index], terminator[index + 1], terminator[index + 2],
                      terminator[index + 3], night_line, 1.2f);
    }

    // 城市点与两行标签
    for (const CityMarker& marker : markers_) {
      if (marker.x < 0.0f) continue;
      const std::string id = "city:" + marker.city_id;
      const bool hot = hover_id_ == id || focused_id_ == id;
      if (hot) {
        canvas.FillCircle(marker.x, marker.y, 7.0f, ui::WithAlpha(colors.city_marker, 0.28f));
      }
      canvas.FillCircle(marker.x, marker.y, 4.0f, colors.city_marker);
      if (marker.label.empty()) continue;
      const float width = city_label_width_;
      const float left=marker.label_left;
      if(std::abs(marker.label_top+15-marker.y)>32)
        canvas.DrawLine(marker.x,marker.y,marker.anchor_right?left:left+width,marker.label_top+15,
                        ui::WithAlpha(colors.city_marker,.55f),1);
      const ui::RectF name_rect{left, marker.label_top, left + width, marker.label_top+15};
      const ui::RectF time_rect{left, marker.label_top+15, left + width, marker.label_top+30};
      const ui::TextAlign align =
          marker.anchor_right ? ui::TextAlign::kLeft : ui::TextAlign::kRight;
      canvas.DrawTextUtf8(marker.label, name_rect, Style(11.5f, 600, align),
                          palette.text);
      canvas.DrawTextUtf8(marker.time_label, time_rect, Style(10.0f, 400, align),
                          palette.secondary);
    }
    if (preview_active_) {
      // 时间预览条
      canvas.FillRoundRect(preview_bar_, 10.0f, ui::WithAlpha(colors.card_surface, 0.94f));
      const int64_t display = now_unix_ms + preview_offset_ms_;
      const std::wstring stamp = Wide(dw::FormatLocalDateTimeMs(display, false));
      canvas.DrawText(stamp,
                      ui::RectF{preview_bar_.left + 12.0f, preview_bar_.top + 6.0f,
                                preview_bar_.left + 190.0f, preview_bar_.bottom - 6.0f},
                      Style(11.0f, 600), palette.text);
      canvas.DrawTextUtf8(std::string(i18n::T(i18n::S::kClockPreview)),
                          ui::RectF{preview_bar_.left + 198.0f, preview_bar_.top + 6.0f,
                                    preview_bar_.left + 262.0f, preview_bar_.bottom - 6.0f},
                          Style(10.0f, 600, ui::TextAlign::kCenter), colors.city_marker);
      // 刻度：每 3 小时一条，中心为现在。
      for (int hour = -24; hour <= 24; hour += 3) {
        const float fraction = (static_cast<float>(hour) + 24.0f) / 48.0f;
        const float x = preview_bar_.left + 12.0f +
                        fraction * (preview_bar_.Width() - 24.0f);
        const float tick_top = preview_bar_.top + 28.0f;
        canvas.DrawLine(x, tick_top, x, tick_top + (hour % 6 == 0 ? 9.0f : 5.0f),
                        ui::WithAlpha(palette.secondary, 0.7f), 1.0f);
      }
      const float center_x = preview_bar_.left + 12.0f +
                             (preview_bar_.Width() - 24.0f) * 0.5f;
      canvas.DrawLine(center_x, preview_bar_.top + 24.0f, center_x, preview_bar_.bottom - 8.0f,
                      colors.city_marker, 1.5f);
      canvas.FillRoundRect(preview_now_, 8.0f, ui::WithAlpha(colors.city_marker, 0.22f));
      canvas.DrawTextUtf8(std::string(i18n::T(i18n::S::kUiNow)), preview_now_,
                          Style(10.5f, 600, ui::TextAlign::kCenter), palette.text);
    }
    if (dropped_city_labels_ > 0) {
      canvas.DrawTextUtf8(
          std::string(i18n::T(i18n::S::kClockWindowPlus)) + std::to_string(dropped_city_labels_) +
              std::string(i18n::T(i18n::S::kClockWindowCities)),
          ui::RectF{map_.rect.right - 160.0f, map_.rect.bottom - 30.0f, map_.rect.right - 8.0f,
                    map_.rect.bottom - 12.0f},
          Style(10.0f, 400, ui::TextAlign::kRight), palette.secondary);
    }
  }

  // 城市卡
  const ui::RectF card_clip = short_page_ ? content : card_view_;
  canvas.PushClip(card_clip);
  for (const WorldCardView& card : cards_) {
    if (card.rect.bottom < card_clip.top || card.rect.top > card_clip.bottom) continue;
    canvas.FillRoundRect(card.rect, 12.0f, colors.card_surface);
    const float center_x = (card.rect.left + card.rect.right) * 0.5f;
    const float radius = workspace_tokens_.dial_diameter * 0.5f;
    const float center_y = card.rect.top + 20.0f + radius;
    canvas.FillCircle(center_x, center_y, radius, colors.dial_face);
    const ui::Color ink = palette.text;
    const ui::Color second_ink = colors.city_marker;
    // 数字：半径 0.79R，12 点在正上方，顺时针。
    for (int number = 1; number <= 12; ++number) {
      const double angle = (30.0 * number - 90.0) * 3.14159265358979323846 / 180.0;
      const float x = center_x + static_cast<float>(std::cos(angle) * radius * 0.79);
      const float y = center_y + static_cast<float>(std::sin(angle) * radius * 0.79);
      const ui::RectF box{x - 10.0f, y - 8.0f, x + 10.0f, y + 8.0f};
      canvas.DrawTextUtf8(std::to_string(number), box,
                          Style(11.0f, 600, ui::TextAlign::kCenter), ink);
    }
    const int hour = card.time.local_minutes >= 0 ? card.time.local_minutes / 60 : 0;
    const int minute = card.time.local_minutes >= 0 ? card.time.local_minutes % 60 : 0;
    const int second = static_cast<int>(
        ((preview_active_ ? now_unix_ms + preview_offset_ms_ : now_unix_ms) % 60000 +
         60000) %
        60000 / 1000);
    const double hour_angle =
        (30.0 * (static_cast<double>(hour % 12) + minute / 60.0 + second / 3600.0) - 90.0) *
        3.14159265358979323846 / 180.0;
    const double minute_angle =
        (6.0 * (minute + second / 60.0) - 90.0) * 3.14159265358979323846 / 180.0;
    const double second_angle =
        (6.0 * second - 90.0) * 3.14159265358979323846 / 180.0;
    const auto hand = [&](double angle, double length_ratio, float width,
                          const ui::Color& color) {
      canvas.DrawLine(center_x, center_y,
                      center_x + static_cast<float>(std::cos(angle) * radius * length_ratio),
                      center_y + static_cast<float>(std::sin(angle) * radius * length_ratio),
                      color, width);
    };
    if (card.time.local_minutes >= 0) {
      hand(hour_angle, 0.52, 3.0f, ink);
      hand(minute_angle, 0.85, 2.4f, ink);
      hand(second_angle, 0.90, 1.2f, second_ink);
      canvas.FillCircle(center_x, center_y, 2.6f, ink);
      canvas.FillCircle(center_x, center_y, 1.2f, colors.dial_face);
    } else {
      // 时区不可用时不给假指针，只保留盘面和城市卡文字。
      canvas.DrawTextUtf8("—",
                          ui::RectF{center_x - 20.0f, center_y - 12.0f,
                                    center_x + 20.0f, center_y + 12.0f},
                          Style(18.0f, 600, ui::TextAlign::kCenter), ink);
    }

    const float line_left = card.rect.left + 12.0f;
    const float line_right = card.rect.right - 12.0f;
    canvas.DrawTextUtf8(card.city.local_name + " " + FormatTime(card.time.local_minutes),
                        {line_left, card.rect.top + 151, line_right, card.rect.top + 168},
                        Style(13, 600, ui::TextAlign::kCenter), ink);
    std::string day = std::string(i18n::T(i18n::S::kUiToday));
    if (card.time.local_minutes < 0) {
      day = std::string(i18n::T(i18n::S::kClockZoneUnavailable));
    } else if (card.time.day_offset < 0) {
      day = std::string(i18n::T(i18n::S::kUiYesterday));
    } else if (card.time.day_offset > 0) {
      day = std::string(i18n::T(i18n::S::kUiTomorrow2));
    }
    canvas.DrawTextUtf8(day + "  " + FormatOffset(card.time.offset_minutes),
                        ui::RectF{line_left, card.rect.top + 168.0f, line_right,
                                  card.rect.top + 184.0f},
                        Style(12.0f, 500, ui::TextAlign::kCenter), palette.secondary);
    std::string sunrise = std::string(i18n::T(i18n::S::kClockWindowSunrise));
    std::string sunset = std::string(i18n::T(i18n::S::kClockWindowSunset));
    if (card.sun.valid && card.sun.polar_day) {
      sunrise = std::string(i18n::T(i18n::S::kClockPolarDay));
      sunset = sunrise;
    } else if (card.sun.valid && card.sun.polar_night) {
      sunrise = std::string(i18n::T(i18n::S::kClockPolarNight));
      sunset = sunrise;
    } else if (card.sun.valid) {
      sunrise = std::string(i18n::T(i18n::S::kClockWindowSunrise2)) + FormatTime(card.sun.sunrise_minutes);
      sunset = std::string(i18n::T(i18n::S::kClockWindowSunset2)) + FormatTime(card.sun.sunset_minutes);
    }
    canvas.DrawTextUtf8(sunrise,
                        ui::RectF{line_left, card.rect.top + 186.0f, line_right,
                                  card.rect.top + 202.0f},
                        Style(12.0f, 500, ui::TextAlign::kCenter), palette.secondary);
    canvas.DrawTextUtf8(sunset,
                        ui::RectF{line_left, card.rect.top + 202.0f, line_right,
                                  card.rect.top + 218.0f},
                        Style(12.0f, 500, ui::TextAlign::kCenter), palette.secondary);
  }
  canvas.PopClip();

  if (card_scroll_max_ > 0.0f && card_view_.Width() > 0.0f) {
    const ui::RectF track{content.right - 8.0f, card_view_.top, content.right - 3.0f,
                          card_view_.bottom};
    ui::DrawScrollbar(canvas, palette, track,
                      card_scroll_ / card_scroll_max_,
                      card_view_.Height() /
                          std::max(1.0f, static_cast<float>(card_rows_) * workspace_tokens_.card_height +
                                             static_cast<float>(std::max(0, card_rows_ - 1)) *
                                                 kCardGap));
  }
  canvas.PopClip();
}

void ClockWindow::PaintAlarm(ui::Canvas& canvas) {
  const ui::Palette& palette = ThemePalette();
  const ui::WorkspaceTokens::Palette& colors = WorkspaceColors();
  const ui::RectF& content = workspace_.content;
  const ui::RectF view{content.left + 16.0f, content.top + 12.0f, content.right - 16.0f,
                       content.bottom - 8.0f};
  canvas.PushClip(view);
  if (alarm_rows_.empty()) {
    canvas.DrawTextUtf8(std::string(i18n::T(i18n::S::kClockWindowUseThePlusButtonTo)),
                        ui::RectF{content.left + 24.0f, content.top + 40.0f,
                                  content.right - 24.0f, content.bottom - 40.0f},
                        Style(13.0f, 400, ui::TextAlign::kCenter), palette.secondary);
  }
  for (const SimpleRow& row : alarm_rows_) {
    if (!session_) continue;
    const runtime::Alarm* alarm = session_->FindAlarm(row.id);
    if (!alarm) continue;
    canvas.FillRoundRect(row.rect, 12.0f, colors.card_surface);
    const bool disabled = !alarm->enabled;
    const ui::Color ink = disabled ? palette.disabled : palette.text;
    const float x=row.rect.left+18,y=row.rect.top;
    canvas.DrawTextUtf8(FormatTime(alarm->local_time_minutes), {x,y+16,x+146,y+74},Style(41,400),ink);
    canvas.DrawTextUtf8(alarm->label,{x,y+73,x+158,y+92},Style(13,600),ink);
    std::string repeat = std::string(i18n::T(i18n::S::kClockWindowOnce));
    if (alarm->repeat_weekdays.size() >= 7) {
      repeat = std::string(i18n::T(i18n::S::kClockWindowEveryDay));
    } else if (!alarm->repeat_weekdays.empty()) {
      repeat.clear();
      for (int weekday : alarm->repeat_weekdays) {
        if (!repeat.empty()) repeat += " ";
        repeat += i18n::WeekdayShort(WeekdayMondayIndex(weekday));
      }
    }
    canvas.DrawTextUtf8(std::string(i18n::T(i18n::S::kClockWindowRepeat))+repeat,{x,y+92,x+165,y+111},Style(11,400),palette.secondary);
    canvas.DrawTextUtf8(alarm->snooze_minutes ? i18n::T(i18n::S::kClockWindowSnooze)+std::to_string(alarm->snooze_minutes)+i18n::T(i18n::S::kAtlasMin) : i18n::T(i18n::S::kClockWindowSnoozeOff),
                        {x,y+109,x+166,y+127},Style(11,400),palette.secondary);
    if (auto* t=ui::FindElement(snapshot_,"alarm.toggle:"+alarm->id)) {
      canvas.FillRoundRect(t->draw,12,alarm->enabled?colors.city_marker:palette.disabled);
      canvas.FillCircle(alarm->enabled?t->draw.right-12:t->draw.left+12,t->draw.top+12,10,palette.white);
    }
    if (const ui::SnapshotElement* more =
            ui::FindElement(snapshot_, "alarm.more:" + alarm->id)) {
      canvas.DrawGlyph(L'', more->draw, 14.0f,
                       hover_id_ == more->id ? palette.text : palette.secondary);
    }
  }
  if (alarm_scroll_max_ > 0.0f) {
    const ui::RectF track{view.right - 8.0f, view.top + 4.0f, view.right - 3.0f,
                          view.bottom - 4.0f};
    ui::DrawScrollbar(canvas, palette, track, alarm_scroll_ / alarm_scroll_max_,
                      (track.Height() - 8.0f) /
                          std::max(1.0f, track.Height() + alarm_scroll_max_ - 8.0f));
  }
  canvas.PopClip();
}

void ClockWindow::PaintStopwatch(ui::Canvas& canvas, int64_t now_unix_ms) {
  const ui::Palette& palette = ThemePalette();
  const ui::WorkspaceTokens::Palette& colors = WorkspaceColors();
  const runtime::TimerSession* session = Stopwatch();
  const int64_t elapsed = session ? session_->ElapsedMs(*session, now_unix_ms) : 0;
  canvas.DrawTextUtf8(FormatStopwatch(elapsed), stopwatch_text_,
                      Style(std::min(94.f,stopwatch_text_.Width()/6.5f), 300, ui::TextAlign::kCenter), palette.text);

  const runtime::SessionState state = session ? session->state : runtime::SessionState::kIdle;
  for (const auto* id : {"stopwatch.primary","stopwatch.secondary"}) {
    if (auto* e=ui::FindElement(snapshot_,id)) {
      const bool primary=e->id=="stopwatch.primary";
      const auto fill=primary ? (state==runtime::SessionState::kRunning ? palette.error : palette.success) : colors.card_surface;
      canvas.FillRoundRect(e->draw,15,hover_id_==id?ui::Mix(fill,palette.white,.1f):fill);
      canvas.DrawTextUtf8(dw::Utf16ToUtf8(e->text),e->draw,Style(13,600,ui::TextAlign::kCenter),
                          e->disabled ? palette.disabled : primary ? palette.white : palette.text);
    }
  }
  const float x=lap_view_.left,y=lap_view_.top;
  canvas.DrawTextUtf8(i18n::T(i18n::S::kClockWindowLap),{x,y-28,x+60,y},Style(11,400),palette.secondary);
  canvas.DrawTextUtf8(i18n::T(i18n::S::kClockWindowLap2),{x+60,y-28,x+190,y},Style(11,400,ui::TextAlign::kRight),palette.secondary);
  canvas.DrawTextUtf8(i18n::T(i18n::S::kClockWindowTotal),{x+194,y-28,x+328,y},Style(11,400,ui::TextAlign::kRight),palette.secondary);
  canvas.DrawLine(x,y,lap_view_.right,y,palette.divider,1);
  canvas.PushClip(lap_view_);
  if (session && !session->laps.empty()) {
    int64_t fastest = session->laps.front(), prior=0;
    int64_t slowest = session->laps.front();
    for (int64_t lap : session->laps) {
      fastest = std::min(fastest, lap-prior);
      slowest = std::max(slowest, lap-prior);
      prior=lap;
    }
    const float row_height = 32.0f;
    for (size_t index = 0; index < session->laps.size(); ++index) {
      const float top = lap_view_.top + static_cast<float>(index) * row_height -
                        lap_scroll_;
      if (top + row_height < lap_view_.top || top > lap_view_.bottom) continue;
      const int64_t total = session->laps[index];
      const int64_t split = index == 0 ? total : total - session->laps[index - 1];
      const std::string number = "#" + std::to_string(index + 1);
      canvas.DrawTextUtf8(number,
                          ui::RectF{lap_view_.left, top, lap_view_.left + 52.0f,
                                    top + row_height},
                          Style(11.0f, 600), palette.secondary);
      canvas.DrawTextUtf8(FormatStopwatch(split),
                          ui::RectF{lap_view_.left + 56.0f, top,
                                    lap_view_.left + 190.0f, top + row_height},
                          Style(12.0f, 400), palette.text);
      canvas.DrawTextUtf8(FormatStopwatch(total),
                          ui::RectF{lap_view_.left + 194.0f, top,
                                    lap_view_.left + 328.0f, top + row_height},
                          Style(12.0f, 400, ui::TextAlign::kRight), palette.text);
      std::string tag;
      if (session->laps.size() > 1 && split == fastest) {
        tag = std::string(i18n::T(i18n::S::kClockLapFastest));
      } else if (session->laps.size() > 1 && split == slowest) {
        tag = std::string(i18n::T(i18n::S::kClockLapSlowest));
      }
      if (!tag.empty()) {
        canvas.DrawTextUtf8(tag,
                            ui::RectF{lap_view_.left + 332.0f, top,
                                      lap_view_.right, top + row_height},
                            Style(10.0f, 600, ui::TextAlign::kRight), colors.city_marker);
      }
      canvas.DrawLine(lap_view_.left, top + row_height - 0.5f, lap_view_.right,
                      top + row_height - 0.5f, palette.divider, 1.0f);
    }
  } else if (session) {
    canvas.DrawTextUtf8(std::string(i18n::T(i18n::S::kClockWindowUseLapWhileRunning)),
                        ui::RectF{lap_view_.left, lap_view_.top, lap_view_.right,
                                  lap_view_.top + 24.0f},
                        Style(11.0f, 400, ui::TextAlign::kCenter), palette.secondary);
  }
  canvas.PopClip();
}

void ClockWindow::PaintTimer(ui::Canvas& canvas, int64_t now_unix_ms) {
  const ui::Palette& palette = ThemePalette();
  const ui::WorkspaceTokens::Palette& colors = WorkspaceColors();
  const ui::RectF& content = workspace_.content;
  canvas.PushClip(content);
  for (int index = 0; index < 3; ++index) {
    const std::string id = "timer.field:" + std::to_string(index);
    const ui::SnapshotElement* element = ui::FindElement(snapshot_, id);
    if (!element) continue;
    const bool focused = focused_id_ == id;
    auto r=element->draw;
    if (focused || hover_id_==id) canvas.FillRoundRect(r,12,colors.card_surface);
    const auto size=std::min(89.f,r.Width()*.78f);
    const auto& value=timer_fields_[index];
    canvas.DrawTextUtf8((value.size()<2?"0":"")+value,r,Style(size,300,ui::TextAlign::kCenter),palette.text);
    if(index<2) canvas.DrawTextUtf8(":",{r.right-12,r.top,timer_fields_rect_[index+1].left+12,r.bottom},
                                    Style(size*.85f,300,ui::TextAlign::kCenter),palette.text);
    const std::string label =
        index == 0 ? std::string(i18n::T(i18n::S::kUiH2))
                   : index == 1 ? std::string(i18n::T(i18n::S::kUiM))
                                : std::string(i18n::T(i18n::S::kUiS));
    canvas.DrawTextUtf8(label,
                        ui::RectF{element->draw.left, element->draw.top - 18.0f,
                                  element->draw.right, element->draw.top - 2.0f},
                        Style(10.5f, 400, ui::TextAlign::kCenter), palette.secondary);
  }
  if (const auto* tone=ui::FindElement(snapshot_,"timer.sound")) {
    auto r=tone->draw;
    canvas.DrawText(i18n::TW(i18n::S::kClockTimer),{r.left+9,r.top-25,r.right,r.top},Style(12,500),palette.secondary);
    canvas.FillRoundRect(r,6,colors.card_surface);
    canvas.DrawText(tone->text,{r.left+10,r.top,r.right-24,r.bottom},Style(12,600),palette.text);
    canvas.DrawText(L"⌄",{r.right-22,r.top,r.right,r.bottom},Style(14,600),palette.text);
  }
  if(session_ && ui::FindElement(snapshot_,"timer.again:0")){
    float y=timer_start_rect_.bottom+37;
    canvas.DrawText(i18n::TW(i18n::S::kClockWindowRecent),{content.left,y-34,content.right,y-4},
                    Style(15,600,ui::TextAlign::kCenter),palette.text);
    for(size_t n=0;n<session_->recent().size();++n){
      auto id=std::to_string(n);
      auto* clear=ui::FindElement(snapshot_,"timer.forget:"+id);
      if(!clear) continue;
      float x=clear->draw.left-6;
      canvas.FillRoundRect({x,y,x+recent_width_,clear->draw.bottom+6},12,colors.card_surface);
      canvas.DrawTextUtf8(FormatDuration(session_->recent()[n].duration_ms),
        {x+2,y,x+recent_width_-2,clear->draw.top},Style(std::min(30.f,recent_width_/5),400,ui::TextAlign::kCenter),palette.text);
      for(int i=0;i<2;++i){
        auto* tool=ui::FindElement(snapshot_,(i?"timer.again:":"timer.forget:")+id);
        if(!tool) continue;
        auto r=tool->draw;
        auto color=i?palette.success:palette.secondary;
        canvas.FillCircle(r.left+15,r.top+15,14,ui::WithAlpha(color,.22f));
        canvas.DrawText(i?L"▶":L"×",r,Style(14,600,ui::TextAlign::kCenter),color);
      }
    }
  }
  canvas.FillRoundRect(timer_start_rect_,15,palette.success);
  canvas.DrawTextUtf8(i18n::T(i18n::S::kClockWindowStartTimer),timer_start_rect_,Style(13,600,ui::TextAlign::kCenter),palette.white);
  if (auto* reset=ui::FindElement(snapshot_,"timer.clear")) {
    canvas.FillRoundRect(reset->draw,15,colors.card_surface);
    canvas.DrawTextUtf8(i18n::T(i18n::S::kUiCancel),reset->draw,Style(13,500,ui::TextAlign::kCenter),palette.text);
  }
  canvas.PushClip(timer_cards_view_);
  for (const SimpleRow& row : timer_rows_) {
    if (!session_) continue;
    if (row.rect.bottom < timer_cards_view_.top ||
        row.rect.top > timer_cards_view_.bottom) {
      continue;
    }
    const runtime::TimerSession* timer = session_->FindSession(row.id);
    if (!timer) continue;
    canvas.FillRoundRect(row.rect, 12.0f, colors.card_surface);
    canvas.DrawTextUtf8(std::string(i18n::T(i18n::S::kClockWindowTimer))+FormatDuration(timer->duration_ms),
                        ui::RectF{row.rect.left + 12.0f, row.rect.top + 8.0f,
                                  row.rect.right - 12.0f, row.rect.top + 24.0f},
                        Style(10.5f, 600), palette.secondary);
    const int64_t remaining = session_->RemainingMs(*timer, now_unix_ms);
    canvas.DrawTextUtf8(FormatDuration(remaining),
                        ui::RectF{row.rect.left + 12.0f, row.rect.top + 26.0f,
                                  row.rect.right - 12.0f, row.rect.top + 58.0f},
                        Style(26.0f, 600), palette.text);
    const float fraction =
        timer->duration_ms > 0
            ? static_cast<float>(std::clamp<double>(
                  static_cast<double>(session_->ElapsedMs(*timer, now_unix_ms)) /
                      static_cast<double>(timer->duration_ms),
                  0.0, 1.0))
            : 0.0f;
    ui::DrawProgressBar(canvas, palette,
                        ui::RectF{row.rect.left + 12.0f, row.rect.top + 64.0f,
                                  row.rect.right - 12.0f, row.rect.top + 70.0f},
                        fraction);
    for (const char* prefix : {"timer.pause:", "timer.stop:"}) {
      const std::string id = std::string(prefix) + row.id;
      if (const ui::SnapshotElement* element = ui::FindElement(snapshot_, id)) {
        ui::ControlState state;
        state.hover = hover_id_ == id;
        state.focused = focused_id_ == id;
        const ui::ButtonKind kind = std::strcmp(prefix, "timer.pause:") == 0
                                        ? ui::ButtonKind::kSecondary
                                        : ui::ButtonKind::kQuiet;
        ui::DrawButton(canvas, palette, element->draw, element->text, state, kind, 7.0f);
      }
    }
  }
  canvas.PopClip();
  if (timer_scroll_max_ > 0.0f) {
    const ui::RectF track{content.right - 8.0f, content.top + 180.0f, content.right - 3.0f,
                          content.bottom - 8.0f};
    ui::DrawScrollbar(canvas, palette, track, timer_scroll_ / timer_scroll_max_, 0.4f);
  }
  canvas.PopClip();
}

void ClockWindow::PaintFocus(ui::Canvas& canvas, int64_t now_unix_ms) {
  const ui::Palette& palette = ThemePalette();
  const ui::WorkspaceTokens::Palette& colors = WorkspaceColors();
  const runtime::TimerSession* session = FocusSession();
  const runtime::FocusSettings focus = session_ ? session_->focus_settings()
                                                : runtime::FocusSettings{};
  const std::string phase = session ? session->phase : "focus";
  const int64_t duration =
      session ? session->duration_ms
              : (session_ ? session_->FocusPhaseDurationMs(phase) : 25 * 60000);
  const int64_t elapsed = session ? session_->ElapsedMs(*session, now_unix_ms) : 0;
  const double fraction =
      duration > 0 ? std::clamp(static_cast<double>(elapsed) / static_cast<double>(duration),
                                0.0, 1.0)
                   : 0.0;
  const float center_x = (focus_ring_.left + focus_ring_.right) * 0.5f;
  const float center_y = (focus_ring_.top + focus_ring_.bottom) * 0.5f;
  const float radius = focus_radius_;
  // 进度环：96 段线段，起于 12 点顺时针；关闭秒针时只在分钟变化时重绘。
  canvas.FillCircle(center_x, center_y, radius, ui::WithAlpha(colors.segment_track, 0.55f));
  canvas.FillCircle(center_x, center_y, radius - 10.0f, theme().dark ? ui::Mix(colors.dial_face, colors.card_surface, .62f) : palette.window);
  const int segments = 96;
  for (int index = 0; index < segments; ++index) {
    const double start =
        (static_cast<double>(index) / segments * 360.0 - 90.0) * 3.14159265358979323846 /
        180.0;
    const double end = (static_cast<double>(index + 1) / segments * 360.0 - 90.0) *
                       3.14159265358979323846 / 180.0;
    if (static_cast<double>(index) / segments > fraction) break;
    canvas.DrawLine(center_x + static_cast<float>(std::cos(start) * (radius - 5.0f)),
                    center_y + static_cast<float>(std::sin(start) * (radius - 5.0f)),
                    center_x + static_cast<float>(std::cos(end) * (radius - 5.0f)),
                    center_y + static_cast<float>(std::sin(end) * (radius - 5.0f)),
                    palette.accent, 5.0f);
  }

  const std::string phase_text =
      phase == "short" ? i18n::T(i18n::S::kPomodoroShort)
      : phase == "long" ? i18n::T(i18n::S::kPomodoroLong)
                        : i18n::T(i18n::S::kPomodoroFocus);
  const int64_t remaining =
      session ? session_->RemainingMs(*session, now_unix_ms)
              : (session_ ? session_->FocusPhaseDurationMs(phase) : 25 * 60000);
  canvas.DrawTextUtf8(phase_text,
                      ui::RectF{center_x - radius, center_y - 52.0f,
                                center_x + radius, center_y - 28.0f},
                      Style(13.0f, 600, ui::TextAlign::kCenter), palette.secondary);
  canvas.DrawTextUtf8(FormatDuration(remaining),
                      ui::RectF{center_x - radius, center_y - 28.0f,
                                center_x + radius, center_y + 24.0f},
                      Style(38.0f, 600, ui::TextAlign::kCenter), palette.text);
  const int round = session ? session->round : 0;
  const std::string rounds = i18n::F(i18n::S::kPomodoroRounds, std::to_string(round));
  canvas.DrawTextUtf8(rounds,
                      ui::RectF{center_x - radius, center_y + 28.0f,
                                center_x + radius, center_y + 46.0f},
                      Style(11.0f, 400, ui::TextAlign::kCenter), palette.secondary);
  if (focus.auto_start) {
    canvas.DrawTextUtf8(i18n::T(i18n::S::kPomodoroAutoStart),
                        ui::RectF{center_x - radius, center_y + 46.0f,
                                  center_x + radius, center_y + 62.0f},
                        Style(10.0f, 400, ui::TextAlign::kCenter),
                        ui::WithAlpha(palette.secondary, 0.8f));
  }

  for (const char* id : {"focus.primary", "focus.skip", "focus.reset"}) {
    if (const ui::SnapshotElement* element = ui::FindElement(snapshot_, id)) {
      ui::ControlState state;
      state.hover = hover_id_ == id;
      state.focused = focused_id_ == id;
      const ui::ButtonKind kind = std::strcmp(id, "focus.primary") == 0
                                      ? ui::ButtonKind::kPrimary
                                      : ui::ButtonKind::kQuiet;
      ui::DrawButton(canvas, palette, element->draw, element->text, state, kind, 9.0f);
    }
  }
}

void ClockWindow::PaintStatus(ui::Canvas& canvas) {
  if (status_.empty()) return;
  const int64_t now = session_ ? session_->NowUnixMs() : 0;
  if (status_until_ms_ != 0 && now >= status_until_ms_) return;
  const ui::Palette& palette = ThemePalette();
  const ui::RectF rect{workspace_.content.left + 16.0f, workspace_.content.bottom - 40.0f,
                       workspace_.content.right - 16.0f, workspace_.content.bottom - 10.0f};
  canvas.FillRoundRect(rect, 8.0f,
                       ui::WithAlpha(palette.shadow, 0.55f));
  canvas.DrawTextUtf8(status_, InsetX(rect, 8.0f), Style(11.0f, 400, ui::TextAlign::kLeft),
                      status_error_ ? palette.error : palette.text);
}

// ---------------------------------------------------------------------------
// 输入与命令

void ClockWindow::Activate(const ui::SnapshotElement& element) {
  if (element.action.empty()) return;
  ActivateCommand(element.action.target);
}

void ClockWindow::ActivateCommand(const std::string& command) {
  if (command == "tab.more") {
    ShowMoreMenu();
    return;
  }
  if (command.rfind("tab:", 0) == 0) {
    ActivateTab(std::atoi(command.c_str() + 4));
    return;
  }
  if (command == "tool.add") {
    switch (tab_) {
      case kWorld: AddCity(); break;
      case kAlarm: AddAlarm(); break;
      case kTimer: AddTimer(); break;
      case kFocus: ShowFocusSettings(); break;
      default: break;
    }
    return;
  }
  if (command == "map.preview") {
    if (preview_active_) {
      ExitPreview();
    } else {
      preview_active_ = true;
      preview_offset_ms_ = 0;
      Invalidate();
    }
    return;
  }
  if (command == "preview.now") {
    ExitPreview();
    return;
  }
  if (command == "preview.ruler") return;  // 由鼠标坐标设置偏移
  if (command == "focus.settings") {
    ShowFocusSettings();
    return;
  }
  if (command.rfind("city:", 0) == 0) {
    ShowCityMenu(command.substr(5));
    return;
  }
  if(command.starts_with("alarm.row:")) return AddAlarm(command.substr(10));
  if (command.rfind("alarm.more:", 0) == 0) {
    ShowAlarmMenu(command.substr(command.find(':') + 1));
    return;
  }
  if (command.rfind("alarm.time:", 0) == 0) {
    AddAlarm(command.substr(11));
    return;
  }
  if (command.rfind("alarm.toggle:", 0) == 0) {
    RunAlarmCommand(command.substr(13), "toggle");
    return;
  }
  if (command == "stopwatch.start" || command == "stopwatch.pause" ||
      command == "stopwatch.resume" || command == "stopwatch.lap" ||
      command == "stopwatch.reset") {
    RunSessionCommand("stopwatch", command.c_str() + 10);
    return;
  }
  if (command.rfind("timer.field:", 0) == 0) {
    timer_field_ = std::clamp(std::atoi(command.c_str() + 12), 0, 2);
    focused_id_ = command;
    Invalidate();
    return;
  }
  if (command=="timer.sound") {
    std::vector<ui::MenuItem> items;
    for (int i=0;i<4;++i) items.push_back({kTimerSounds(i),L"",i+1,false,i==timer_sound_});
    ui::MenuItem presets{i18n::TW(i18n::S::kClockWindowPresets),L"",0};
    for (int minutes : {5,10,15,25,45,60})
      presets.submenu.push_back({std::to_wstring(minutes)+i18n::TW(i18n::S::kAtlasMin),L"",100+minutes});
    items.push_back(std::move(presets));
    const auto* button=ui::FindElement(snapshot_,command);
    if (!button) return;
    ui::PopupMenu menu;
    int choice=menu.Show(hwnd(),ScreenPoint(button->draw.left,button->draw.bottom),items,theme().dark,false,int(button->draw.Width()));
    if (choice>=100) {
      timer_fields_[0]=std::to_string((choice-100)/60);
      timer_fields_[1]=std::to_string((choice-100)%60);
      timer_fields_[2]="0";
    } else if (choice) timer_sound_=choice-1;
    Refresh();
    return;
  }
  if(command.starts_with("timer.forget:") || command.starts_with("timer.again:")){
    size_t index=std::atoi(command.c_str()+command.find(':')+1);
    if(!session_ || index>=session_->recent().size()) return;
    if(command.starts_with("timer.forget:")){
      session_->ForgetTimer(index);
      if(on_session_changed_) on_session_changed_();
      Refresh();
      return;
    }
    auto entry=session_->recent()[index];
    timer_fields_[0]=std::to_string(entry.duration_ms/3600000);
    timer_fields_[1]=std::to_string(entry.duration_ms/60000%60);
    timer_fields_[2]=std::to_string(entry.duration_ms/1000%60);
    timer_sound_=entry.sound;
    AddTimer();
    return;
  }
  if (command=="timer.clear") { ResetTimerInput(); Invalidate(); return; }
  if (command == "timer.start") {
    AddTimer();
    return;
  }
  if (command.rfind("timer.card:", 0) == 0) {
    ShowTimerCardMenu(command.substr(11));
    return;
  }
  if (command.rfind("timer.pause:", 0) == 0) {
    const std::string id = command.substr(12);
    const runtime::TimerSession* timer =
        session_ ? session_->FindSession(id) : nullptr;
    RunSessionCommand(id, timer && timer->state == runtime::SessionState::kRunning ? "pause"
                                                                                   : "resume");
    return;
  }
  if (command.rfind("timer.stop:", 0) == 0) {
    RunSessionCommand(command.substr(11), "stop");
    return;
  }
  if (command.rfind("timer.extend:", 0) == 0) {
    RunSessionCommand(command.substr(13), "extend");
    return;
  }
  if (command == "focus.start" || command == "focus.pause" || command == "focus.resume" ||
      command == "focus.skip" || command == "focus.reset") {
    RunSessionCommand("focus", command.c_str() + 6);
    return;
  }
}

void ClockWindow::ActivateTab(int tab) {
  SetTab(tab);
}

void ClockWindow::ActivateFocused() {
  if (focused_id_.empty()) return;
  const ui::SnapshotElement* element = ui::FindElement(snapshot_, focused_id_);
  if (!element || !ui::IsInteractive(*element)) return;
  Activate(*element);
}

void ClockWindow::CycleFocus(bool reverse) {
  std::vector<const ui::SnapshotElement*> order;
  for (const ui::SnapshotElement& element : snapshot_.elements) {
    if (element.focus_order >= 0) order.push_back(&element);
  }
  if (order.empty()) return;
  std::sort(order.begin(), order.end(),
            [](const ui::SnapshotElement* a, const ui::SnapshotElement* b) {
              return a->focus_order < b->focus_order;
            });
  int index = -1;
  for (size_t i = 0; i < order.size(); ++i) {
    if (order[i]->id == focused_id_) {
      index = static_cast<int>(i);
      break;
    }
  }
  int next = 0;
  if (index < 0) {
    next = reverse ? static_cast<int>(order.size()) - 1 : 0;
  } else {
    next = (index + (reverse ? -1 : 1) + static_cast<int>(order.size())) %
           static_cast<int>(order.size());
  }
  FocusId(order[static_cast<size_t>(next)]->id);
}

void ClockWindow::FocusId(const std::string& id) {
  focused_id_ = id;
  if (id == "map" && tab_ == kWorld) {
    preview_active_ = true;
    preview_offset_ms_ = 0;
  }
  Invalidate();
}

void ClockWindow::SyncHover(float x, float y) {
  std::string hover;
  if (x >= 0.0f && y >= 0.0f) {
    const ui::SnapshotElement* element = nullptr;
    if (ui::HitSnapshot(snapshot_, x, y, &element) && element) hover = element->id;
  }
  const bool over_map_edge =
      tab_ == kWorld && map_.rect.Contains(x, y) && y > map_.rect.bottom - 28.0f;
  if (over_map_edge) {
    if (!preview_active_) {
      preview_active_ = true;
      preview_offset_ms_ = 0;
    }
    preview_hover_ = true;
  } else {
    preview_hover_ = preview_active_ && preview_bar_.Contains(x, y);
  }
  if (hover != hover_id_ || preview_hover_) {
    hover_id_ = hover;
    Invalidate();
  }
}

void ClockWindow::SetStatus(const std::string& text, bool error) {
  status_ = text;
  status_error_ = error;
  status_until_ms_ = text.empty() || !session_ ? 0 : session_->NowUnixMs() + 4000;
}

void ClockWindow::SetTickTimer(UINT interval) {
  if (!hwnd()) return;
  if (interval == 0) {
    if (tick_timer_ != 0) {
      KillTimer(hwnd(), tick_timer_);
      tick_timer_ = 0;
      tick_interval_ = 0;
    }
    return;
  }
  if (tick_timer_ != 0 && tick_interval_ == interval) return;
  if (tick_timer_ != 0) KillTimer(hwnd(), tick_timer_);
  tick_timer_ = SetTimer(hwnd(), kClockTickTimer, interval, nullptr);
  tick_interval_ = interval;
}

void ClockWindow::UpdateTickTimer() {
  if (!hwnd() || !IsWindowVisible(hwnd()) || IsIconic(hwnd())) {
    SetTickTimer(0);
    return;
  }
  bool running = false;
  bool stopwatch_running = false;
  if (session_) {
    for (const runtime::TimerSession& item : session_->sessions()) {
      if (item.state != runtime::SessionState::kRunning) continue;
      running = true;
      if (item.kind == runtime::SessionKind::kStopwatch) stopwatch_running = true;
    }
  }
  const UINT interval = stopwatch_running ? 50 : (running || preview_active_ ? 250 : 1000);
  SetTickTimer(interval);
}

void ClockWindow::ExitPreview() {
  preview_active_ = false;
  preview_hover_ = false;
  preview_offset_ms_ = 0;
  Invalidate();
}

void ClockWindow::AdjustPreview(int64_t delta_ms) {
  preview_offset_ms_ = std::clamp(preview_offset_ms_ + delta_ms, -kPreviewRangeMs,
                                  kPreviewRangeMs);
  preview_offset_ms_ =
      static_cast<int64_t>(std::llround(static_cast<double>(preview_offset_ms_) /
                                        static_cast<double>(kPreviewStepMs))) *
      kPreviewStepMs;
  Invalidate();
}

int64_t ClockWindow::DisplayNowMs() const {
  return preview_active_ ? now_unix_ms_ + preview_offset_ms_ : now_unix_ms_;
}

void ClockWindow::ResetTimerInput() {
  timer_fields_[0] = "0";
  timer_fields_[1] = "0";
  timer_fields_[2] = "0";
  timer_field_ = 2;
}

void ClockWindow::AppendTimerDigit(int digit) {
  const int limit = timer_field_ == 0 ? 23 : 59;
  int value = std::atoi(timer_fields_[timer_field_].c_str());
  value = value * 10 + digit;
  if (value > limit) value = digit;
  timer_fields_[timer_field_] = std::to_string(value);
  Invalidate();
}

void ClockWindow::BackspaceTimerInput() {
  int value = std::atoi(timer_fields_[timer_field_].c_str());
  value /= 10;
  timer_fields_[timer_field_] = std::to_string(value);
  Invalidate();
}

void ClockWindow::BumpTimerField(int delta) {
  const int limit = timer_field_ == 0 ? 23 : 59;
  int value = std::atoi(timer_fields_[timer_field_].c_str()) + delta;
  if (value < 0) value = limit;
  if (value > limit) value = 0;
  timer_fields_[timer_field_] = std::to_string(value);
  Invalidate();
}

void ClockWindow::PersistCities() {
  std::string error;
  for (size_t i = 0; i < visible_.size(); ++i) visible_[i].sort = static_cast<int>(i);
  if (!session_->SetCities(visible_, &error)) return SetStatus(error, true);
  if (on_session_changed_) on_session_changed_();
  Refresh();
}

// 地图按投影距离优先列出附近城市。时区始终取用户选中的 Windows 规则。
void ClockWindow::AddCity(float x,float y) {
  std::vector<std::pair<double,size_t>> ranked;
  for (size_t i=0;i<catalog_.size();++i) {
    const auto& c=catalog_[i];
    if (std::any_of(visible_.begin(),visible_.end(),[&](const auto& v){return v.city_id==c.city_id;})) continue;
    float px=0,py=0;
    Project(map_,c.longitude,c.latitude,&px,&py);
    const float dx=std::abs(px-x);
    ranked.emplace_back(x<0 ? 0.0 : std::hypot(std::min(dx,map_.rect.Width()-dx),py-y),i);
  }
  if (ranked.empty()) return SetStatus(std::string(i18n::T(i18n::S::kClockWindowAllCitiesAdded)), false);
  if (x < 0) {
    std::sort(ranked.begin(), ranked.end(), [&](auto a, auto b) {
      return CompareStringEx(i18n::CurrentLocale()==i18n::Locale::kZhCN?L"zh-CN":L"en-US", 0, Wide(catalog_[a.second].local_name).c_str(), -1,
          Wide(catalog_[b.second].local_name).c_str(), -1, nullptr, nullptr, 0) == CSTR_LESS_THAN;
    });
  } else std::sort(ranked.begin(),ranked.end());
  std::vector<std::wstring> labels;
  for (const auto& entry : ranked) {
    const auto& c=catalog_[entry.second];
    // 与内置城市目录顺序一致，时区键只用于换算。
    const char* regions[] = {
      i18n::T(i18n::S::kClockWindowChina),i18n::T(i18n::S::kClockWindowJapan),i18n::T(i18n::S::kClockWindowUnitedKingdom),i18n::T(i18n::S::kClockWindowUnitedStates),i18n::T(i18n::S::kClockWindowFrance),i18n::T(i18n::S::kClockWindowAustralia),i18n::T(i18n::S::kClockWindowUnitedStates),i18n::T(i18n::S::kClockWindowIndia),i18n::T(i18n::S::kClockWindowNepal),i18n::T(i18n::S::kClockWindowSouthKorea),i18n::T(i18n::S::kClockWindowSingapore),i18n::T(i18n::S::kClockWindowChina),i18n::T(i18n::S::kClockWindowChina),
      i18n::T(i18n::S::kClockWindowUae),i18n::T(i18n::S::kClockWindowThailand),i18n::T(i18n::S::kClockWindowRussia),i18n::T(i18n::S::kClockWindowGermany),i18n::T(i18n::S::kClockWindowItaly),i18n::T(i18n::S::kClockWindowUnitedStates),i18n::T(i18n::S::kClockWindowUnitedStates),i18n::T(i18n::S::kClockWindowUnitedStates),i18n::T(i18n::S::kClockWindowCanada),i18n::T(i18n::S::kClockWindowCanada),i18n::T(i18n::S::kClockWindowBrazil),i18n::T(i18n::S::kClockWindowPeru),i18n::T(i18n::S::kClockWindowEgypt),
      i18n::T(i18n::S::kClockWindowSouthAfrica),i18n::T(i18n::S::kClockWindowKenya),i18n::T(i18n::S::kClockWindowNewZealand),i18n::T(i18n::S::kClockWindowAustralia),i18n::T(i18n::S::kClockWindowUnitedStates),i18n::T(i18n::S::kClockWindowUnitedStates),i18n::T(i18n::S::kClockWindowMexico),i18n::T(i18n::S::kClockWindowArgentina),i18n::T(i18n::S::kClockWindowBangladesh),i18n::T(i18n::S::kClockWindowPakistan),i18n::T(i18n::S::kClockWindowTrkiye)};
    labels.push_back(Wide(c.local_name + "（" + (entry.second < std::size(regions) ?
        regions[entry.second] : c.city_id) + "）"));
  }
  int chosen=PickItem(hwnd(),x<0 ? i18n::TW(i18n::S::kClockWindowChooseCity) : i18n::TW(i18n::S::kClockWindowNearbyCitiesAndTimeZones),labels);
  if (chosen>=0) {
    visible_.push_back(catalog_[ranked[chosen].second]);
    PersistCities();
  }
}

void ClockWindow::AddAlarm(std::string id) {
  if (!session_) return;
  runtime::Alarm alarm;
  if(id.empty()) {
    alarm.id=session_->NewSessionId("alarm");
    alarm.local_time_minutes=420;
    alarm.label=i18n::T(i18n::S::kClockAlarm);
    alarm.snooze_minutes=9;
  } else {
    auto* current=session_->FindAlarm(id);
    if(!current) return;
    alarm=*current;
  }
  std::wstring days;
  for(int d:alarm.repeat_weekdays) days+=static_cast<wchar_t>(L'0'+d);
  std::vector<std::wstring> sounds{i18n::TW(i18n::S::kClockWindowDefaultSound),i18n::TW(i18n::S::kClockWindowExclamation),i18n::TW(i18n::S::kClockWindowSystemSound)};
  const auto delay=alarm.snooze_minutes ? std::to_wstring(alarm.snooze_minutes)+i18n::TW(i18n::S::kAtlasMin) : i18n::TW(i18n::S::kAiThinkingOff);
  std::vector<InputField> fields{{i18n::TW(i18n::S::kCatTime),Wide(FormatTime(alarm.local_time_minutes))},{i18n::TW(i18n::S::kClockWindowRepeat2),days},
      {i18n::TW(i18n::S::kClockWindowLabel), Wide(alarm.label)},{i18n::TW(i18n::S::kClockWindowSound),sounds[alarm.sound],false,sounds},
      {i18n::TW(i18n::S::kClockAlarmSnooze),delay,false,{i18n::TW(i18n::S::kAiThinkingOff),i18n::TW(i18n::S::kClockWindow5Min),i18n::TW(i18n::S::kClockWindow9Min),i18n::TW(i18n::S::kClockWindow10Min),i18n::TW(i18n::S::kClockWindow15Min)}}};
  while(ShowInputDialog(hwnd(),id.empty()?i18n::TW(i18n::S::kClockWindowAddAlarm):i18n::TW(i18n::S::kClockWindowEditAlarm),&fields)) {
    const auto& t=fields[0].value;
    if(t.size()!=5 || t.find(':')!=2 || t.rfind(':')!=2 || t.find_first_not_of(L"0123456789:")!=std::wstring::npos ||
       t.substr(0,2)>L"23" || t[3]>L'5') {
      ShowAlert(hwnd(),i18n::TW(i18n::S::kClockWindowUse24HourTimeE),i18n::TW(i18n::S::kClockWindowCheckAlarmTime),MB_OK);continue;
    }
    alarm.local_time_minutes=std::stoi(t.substr(0,2))*60+std::stoi(t.substr(3));
    alarm.repeat_weekdays.clear();
    for(int i=0;i<7;++i) if(fields[1].value.find(static_cast<wchar_t>('0'+i))!=std::wstring::npos)
      alarm.repeat_weekdays.push_back(i);
    alarm.label=dw::Utf16ToUtf8(fields[2].value);
    alarm.sound=fields[3].value==sounds[1]?1:fields[3].value==sounds[2]?2:0;
    alarm.snooze_minutes=_wtoi(fields[4].value.c_str());
    std::string error;
    if(!(id.empty()?session_->AddAlarm(alarm,&error):session_->UpdateAlarm(alarm,&error))) {
      ShowAlert(hwnd(),Wide(error).c_str(),i18n::TW(i18n::S::kClockWindowCouldNotSaveAlarm),MB_OK);continue;
    }
    SetStatus({},false);
    if(on_session_changed_) on_session_changed_();
    Refresh();return;
  }
}

void ClockWindow::AddTimer() {
  if (!session_) return;
  const int hours = std::atoi(timer_fields_[0].c_str());
  const int minutes = std::atoi(timer_fields_[1].c_str());
  const int seconds = std::atoi(timer_fields_[2].c_str());
  const int64_t duration =
      (static_cast<int64_t>(hours) * 3600 + minutes * 60 + seconds) * 1000;
  if (duration <= 0) {
    SetStatus(std::string(i18n::T(i18n::S::kClockWindowEnterADuration)),
              true);
    return;
  }
  std::string error;
  const std::string id = session_->NewSessionId("timer");
  runtime::TimerSession* timer =
      session_->EnsureSession(id, runtime::SessionKind::kCountdown, duration, &error);
  if (timer) timer->sound=timer_sound_;
  if (!timer || !session_->Start(id, timer->revision, &error)) {
    SetStatus(error, true);
    return;
  }
  session_->RememberTimer(duration,timer_sound_);
  SetStatus(std::string(), false);
  if (on_session_changed_) on_session_changed_();
  Refresh();
}

void ClockWindow::ApplyFocusPreset(int command) {
  if (!session_) return;
  runtime::FocusSettings focus = session_->focus_settings();
  if (command >= 300 && command <= 302) {
    static const int kFocus[] = {15, 25, 50};
    focus.focus_minutes = kFocus[command - 300];
  } else if (command >= 310 && command <= 312) {
    static const int kShort[] = {5, 10, 15};
    focus.short_minutes = kShort[command - 310];
  } else if (command >= 320 && command <= 322) {
    static const int kLong[] = {15, 20, 30};
    focus.long_minutes = kLong[command - 320];
  } else if (command >= 330 && command <= 332) {
    static const int kRounds[] = {3, 4, 5};
    focus.rounds_before_long = kRounds[command - 330];
  } else if (command == 340) {
    focus.auto_start = !focus.auto_start;
  } else {
    return;
  }
  std::string error;
  if (!session_->SetFocusSettings(focus, &error)) {
    SetStatus(error, true);
    return;
  }
  if (on_session_changed_) on_session_changed_();
  Refresh();
}

bool ClockWindow::RunSessionCommand(const std::string& id, const char* command) {
  if (!session_) return false;
  std::string error;
  runtime::TimerSession* timer = session_->FindSession(id);
  if (!timer && id == "stopwatch") timer = EnsureStopwatch();
  if (!timer && id == "focus") timer = EnsureFocus();
  if (!timer) {
    SetStatus(error.empty() ? "session not found" : error, true);
    return false;
  }
  const uint64_t revision = timer->revision;
  bool ok = false;
  if (std::strcmp(command, "start") == 0) {
    ok = session_->Start(id, revision, &error);
  } else if (std::strcmp(command, "pause") == 0) {
    ok = session_->Pause(id, revision, &error);
  } else if (std::strcmp(command, "resume") == 0) {
    ok = timer->kind == runtime::SessionKind::kCountdown && timer->state != runtime::SessionState::kPaused
        ? session_->Start(id, revision, &error) : session_->Resume(id, revision, &error);
  } else if (std::strcmp(command, "reset") == 0) {
    ok = session_->Reset(id, revision, &error);
  } else if (std::strcmp(command, "stop") == 0) {
    if (timer->kind == runtime::SessionKind::kCountdown) {
      session_->RememberTimer(timer->duration_ms,timer->sound);
      // 已到点的会话可以直接移除。
      if (timer->state == runtime::SessionState::kRunning || timer->state == runtime::SessionState::kPaused)
        session_->Stop(id, revision, &error);
      ok = session_->RemoveSession(id, &error);
    } else ok = session_->Stop(id, revision, &error);
  } else if (std::strcmp(command, "skip") == 0) {
    ok = session_->Skip(id, revision, &error);
  } else if (std::strcmp(command, "lap") == 0) {
    ok = session_->AddLap(id, revision, &error);
  } else if (std::strcmp(command, "extend") == 0) {
    ok = session_->Extend(id, 5 * 60000, revision, &error);
  } else {
    error = "unknown session command";
  }
  if (!ok) {
    SetStatus(error, true);
    return false;
  }
  SetStatus(std::string(), false);
  if (on_session_changed_) on_session_changed_();
  Refresh();
  return true;
}

bool ClockWindow::RunAlarmCommand(const std::string& id, const char* command) {
  if (!session_) return false;
  std::string error;
  bool ok = false;
  if (std::strcmp(command, "toggle") == 0) {
    const runtime::Alarm* alarm = session_->FindAlarm(id);
    if (alarm) ok = session_->SetAlarmEnabled(id, !alarm->enabled, &error);
  } else if (std::strcmp(command, "snooze") == 0) {
    const runtime::Alarm* alarm = session_->FindAlarm(id);
    ok = session_->Snooze(id, alarm ? std::max(1, alarm->snooze_minutes) : 10, &error);
  } else if (std::strcmp(command, "delete") == 0) {
    ok = session_->RemoveAlarm(id, &error);
  } else {
    error = "unknown alarm command";
  }
  if (!ok) {
    SetStatus(error, true);
    return false;
  }
  SetStatus(std::string(), false);
  if (on_session_changed_) on_session_changed_();
  Refresh();
  return true;
}

// ---------------------------------------------------------------------------
// 菜单

POINT ClockWindow::ScreenPoint(float x, float y) const {
  POINT point{static_cast<LONG>(std::lround(x * dpi() / 96.0f)),
              static_cast<LONG>(std::lround(y * dpi() / 96.0f))};
  if (hwnd()) ClientToScreen(hwnd(), &point);
  return point;
}

void ClockWindow::ShowMoreMenu() {
  const ui::SnapshotElement* anchor =
      ui::FindElement(snapshot_, tabs_.overflow ? "tab.more" : "tool:add");
  if (!anchor) return;
  std::vector<ui::MenuItem> items;
  for (int tab = 0; tab < kTabCount; ++tab) {
    ui::MenuItem item;
    item.label = Wide(TabLabel(tab));
    item.command = 100 + tab;
    item.checked = tab == tab_;
    items.push_back(std::move(item));
  }
  ui::PopupMenu menu;
  const int selected =
      menu.Show(hwnd(), ScreenPoint(anchor->draw.left, anchor->draw.bottom),
                std::move(items), theme().dark);
  if (selected >= 100 && selected < 100 + kTabCount) SetTab(selected - 100);
}

void ClockWindow::ShowCityMenu(const std::string& city_id) {
  const ui::SnapshotElement* anchor = ui::FindElement(snapshot_, "city:" + city_id);
  if (!anchor) return;
  std::vector<ui::MenuItem> items;
  items.push_back({Wide(std::string(i18n::T(i18n::S::kClockWindowPreviewTime))),
                   L"", 500, false, false, false, {}});
  items.push_back({Wide(std::string(i18n::T(i18n::S::kClockWindowMoveToFront))),
                   L"", 501, false, false, false, {}});
  items.push_back({Wide(std::string(i18n::T(i18n::S::kListRemove))), L"", 502, false, false,
                   false, {}});
  ui::PopupMenu menu;
  const int selected =
      menu.Show(hwnd(), ScreenPoint(anchor->draw.left, anchor->draw.bottom),
                std::move(items), theme().dark);
  if (selected == 500) {
    preview_active_ = true;
    preview_offset_ms_ = 0;
    Invalidate();
  } else if (selected == 501) {
    for (auto it = visible_.begin(); it != visible_.end(); ++it) {
      if (it->city_id != city_id) continue;
      runtime::CityEntry city = *it;
      visible_.erase(it);
      visible_.insert(visible_.begin(), std::move(city));
      break;
    }
    PersistCities();
  } else if (selected == 502 && visible_.size() > 1) {
    visible_.erase(std::remove_if(visible_.begin(), visible_.end(),
                                  [&](const runtime::CityEntry& city) {
                                    return city.city_id == city_id;
                                  }),
                   visible_.end());
    PersistCities();
  }
}

void ClockWindow::ShowAlarmMenu(const std::string& alarm_id) {
  const ui::SnapshotElement* anchor = ui::FindElement(snapshot_, "alarm:" + alarm_id);
  if (!anchor) return;
  std::vector<ui::MenuItem> items;
  const auto* alarm=session_->FindAlarm(alarm_id);
  if(alarm && alarm->snooze_minutes>0)
    items.push_back({i18n::TW(i18n::S::kClockWindowSnooze2)+std::to_wstring(alarm->snooze_minutes)+i18n::TW(i18n::S::kAtlasMin),L"",600});
  items.push_back({Wide(std::string(i18n::T(i18n::S::kBtnDelete))), L"", 601, false, false,
                   false, {}});
  ui::PopupMenu menu;
  const int selected =
      menu.Show(hwnd(), ScreenPoint(anchor->draw.left, anchor->draw.bottom),
                std::move(items), theme().dark);
  if (selected == 600) RunAlarmCommand(alarm_id, "snooze");
  if (selected == 601) RunAlarmCommand(alarm_id, "delete");
}

void ClockWindow::ShowFocusSettings() {
  const ui::SnapshotElement* anchor = ui::FindElement(snapshot_, "tool:add");
  if (!anchor) anchor = ui::FindElement(snapshot_, "focus.primary");
  if (!anchor) return;
  if (!session_) return;
  const runtime::FocusSettings focus = session_->focus_settings();
  std::vector<ui::MenuItem> items;
  ui::MenuItem focus_item;
  focus_item.label = Wide(std::string(i18n::T(i18n::S::kClockWindowFocusLength)));
  for (int index = 0; index < 3; ++index) {
    const int minutes[] = {15, 25, 50};
    ui::MenuItem entry;
    entry.label = Wide(std::to_string(minutes[index]) + " " + std::string(i18n::T(i18n::S::kClockWindowMin)));
    entry.command = 300 + index;
    entry.checked = focus.focus_minutes == minutes[index];
    focus_item.submenu.push_back(std::move(entry));
  }
  items.push_back(std::move(focus_item));
  ui::MenuItem short_item;
  short_item.label = Wide(std::string(i18n::T(i18n::S::kPomodoroShort)));
  for (int index = 0; index < 3; ++index) {
    const int minutes[] = {5, 10, 15};
    ui::MenuItem entry;
    entry.label = Wide(std::to_string(minutes[index]) + " " + std::string(i18n::T(i18n::S::kClockWindowMin)));
    entry.command = 310 + index;
    entry.checked = focus.short_minutes == minutes[index];
    short_item.submenu.push_back(std::move(entry));
  }
  items.push_back(std::move(short_item));
  ui::MenuItem long_item;
  long_item.label = Wide(std::string(i18n::T(i18n::S::kPomodoroLong)));
  for (int index = 0; index < 3; ++index) {
    const int minutes[] = {15, 20, 30};
    ui::MenuItem entry;
    entry.label = Wide(std::to_string(minutes[index]) + " " + std::string(i18n::T(i18n::S::kClockWindowMin)));
    entry.command = 320 + index;
    entry.checked = focus.long_minutes == minutes[index];
    long_item.submenu.push_back(std::move(entry));
  }
  items.push_back(std::move(long_item));
  ui::MenuItem rounds_item;
  rounds_item.label = Wide(std::string(i18n::T(i18n::S::kClockWindowRoundsBeforeLongBreak)));
  for (int index = 0; index < 3; ++index) {
    const int rounds[] = {3, 4, 5};
    ui::MenuItem entry;
    entry.label = Wide(std::to_string(rounds[index]));
    entry.command = 330 + index;
    entry.checked = focus.rounds_before_long == rounds[index];
    rounds_item.submenu.push_back(std::move(entry));
  }
  items.push_back(std::move(rounds_item));
  ui::MenuItem auto_item;
  auto_item.label = Wide(i18n::T(i18n::S::kPomodoroAutoStart));
  auto_item.command = 340;
  auto_item.checked = focus.auto_start;
  items.push_back(std::move(auto_item));
  ui::PopupMenu menu;
  const int selected =
      menu.Show(hwnd(), ScreenPoint(anchor->draw.left, anchor->draw.bottom),
                std::move(items), theme().dark);
  if (selected >= 300) ApplyFocusPreset(selected);
}

void ClockWindow::ShowTimerCardMenu(const std::string& session_id) {
  const ui::SnapshotElement* anchor =
      ui::FindElement(snapshot_, "timer.card:" + session_id);
  if (!anchor) return;
  std::vector<ui::MenuItem> items;
  items.push_back({Wide(std::string(i18n::T(i18n::S::kClockWindowExtend5Minutes))),
                   L"", 800, false, false, false, {}});
  items.push_back({Wide(std::string(i18n::T(i18n::S::kUiStop))), L"", 801, false, false,
                   false, {}});
  items.push_back({Wide(std::string(i18n::T(i18n::S::kGoalReset))), L"", 802, false, false,
                   false, {}});
  ui::PopupMenu menu;
  const int selected =
      menu.Show(hwnd(), ScreenPoint(anchor->draw.left, anchor->draw.bottom),
                std::move(items), theme().dark);
  if (selected == 800) RunSessionCommand(session_id, "extend");
  if (selected == 801) RunSessionCommand(session_id, "stop");
  if (selected == 802) RunSessionCommand(session_id, "reset");
}

// ---------------------------------------------------------------------------
// 事件

bool ClockWindow::OnMouseDown(float x, float y, int button) {
  if (button != 0) return false;
  if (preview_active_ && preview_bar_.Contains(x, y)) {
    if (preview_now_.Contains(x, y)) {
      ExitPreview();
      return true;
    }
    const float fraction =
        std::clamp((x - preview_bar_.left - 12.0f) /
                       std::max(1.0f, preview_bar_.Width() - 24.0f),
                   0.0f, 1.0f);
    preview_offset_ms_ =
        static_cast<int64_t>(std::llround((static_cast<double>(fraction) * 2.0 - 1.0) *
                                          static_cast<double>(kPreviewRangeMs) /
                                          static_cast<double>(kPreviewStepMs))) *
        kPreviewStepMs;
    Invalidate();
    return true;
  }
  const ui::SnapshotElement* element = nullptr;
  if (!ui::HitSnapshot(snapshot_, x, y, &element) || !element) return false;
  pressed_id_ = element->id;
  Invalidate();
  return true;
}

void ClockWindow::OnMouseMove(float x, float y, bool down) {
  (void)down;
  if (x < 0.0f || y < 0.0f) {
    if (!hover_id_.empty()) {
      hover_id_.clear();
      Invalidate();
    }
    return;
  }
  SyncHover(x, y);
}

void ClockWindow::OnMouseUp(float x, float y, int button) {
  if (button != 0 || pressed_id_.empty()) return;
  const std::string pressed = pressed_id_;
  pressed_id_.clear();
  const ui::SnapshotElement* element = nullptr;
  if (!ui::HitSnapshot(snapshot_, x, y, &element) || !element) {
    Invalidate();
    return;
  }
  if (element->id != pressed) {
    Invalidate();
    return;
  }
  if (element->action.target == "map.preview" && !(GetKeyState(VK_SHIFT)&0x8000)) {
    ExitPreview();
    return AddCity(x,y);
  }
  const bool tab_click=element->id.starts_with("tab:");
  Activate(*element);
  if(tab_click) focused_id_.clear();
}

void ClockWindow::OnMouseWheel(float x, float y, int delta) {
  const float step = WheelDistance(delta, 64.0f);
  switch (tab_) {
    case kWorld:
      if(card_view_.Contains(x,y)) card_scroll_=std::clamp(card_scroll_+step,0.f,card_scroll_max_);
      break;
    case kAlarm:
      alarm_scroll_ = std::clamp(alarm_scroll_ + step, 0.0f, alarm_scroll_max_);
      break;
    case kStopwatch:
      lap_scroll_ = std::clamp(lap_scroll_ + step, 0.0f, lap_scroll_max_);
      break;
    case kTimer:
      timer_scroll_ = std::clamp(timer_scroll_ + step, 0.0f, timer_scroll_max_);
      break;
    default: break;
  }
  Invalidate();
}

bool ClockWindow::OnKeyDown(UINT virtual_key, UINT repeat_count, UINT flags) {
  (void)repeat_count;
  (void)flags;
  const bool control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
  if (control && virtual_key >= '1' && virtual_key <= '5') {
    SetTab(static_cast<int>(virtual_key - '1'));
    return true;
  }
  if (preview_active_) {
    if (virtual_key == VK_ESCAPE || virtual_key == VK_HOME) {
      ExitPreview();
      return true;
    }
    if (virtual_key == VK_LEFT) {
      AdjustPreview(-kPreviewStepMs);
      return true;
    }
    if (virtual_key == VK_RIGHT) {
      AdjustPreview(kPreviewStepMs);
      return true;
    }
    if (virtual_key == VK_PRIOR) {
      AdjustPreview(kPreviewPageMs);
      return true;
    }
    if (virtual_key == VK_NEXT) {
      AdjustPreview(-kPreviewPageMs);
      return true;
    }
  }
  if (virtual_key == VK_ESCAPE) {
    if (!focused_id_.empty()) {
      focused_id_.clear();
      Invalidate();
      return true;
    }
    return false;
  }
  if (virtual_key == VK_TAB) {
    CycleFocus((GetKeyState(VK_SHIFT) & 0x8000) != 0);
    return true;
  }
  if (virtual_key == VK_RETURN || virtual_key == VK_SPACE) {
    if (!focused_id_.empty()) {
      ActivateFocused();
      return true;
    }
  }
  if (tab_ == kTimer && focused_id_.rfind("timer.field:", 0) == 0) {
    if(virtual_key>=VK_NUMPAD0 && virtual_key<=VK_NUMPAD9) virtual_key='0'+virtual_key-VK_NUMPAD0;
    if (virtual_key >= '0' && virtual_key <= '9') {
      AppendTimerDigit(static_cast<int>(virtual_key - '0'));
      return true;
    }
    if (virtual_key == VK_BACK) {
      BackspaceTimerInput();
      return true;
    }
    if (virtual_key == VK_UP) {
      BumpTimerField(1);
      return true;
    }
    if (virtual_key == VK_DOWN) {
      BumpTimerField(-1);
      return true;
    }
    if (virtual_key == VK_LEFT || virtual_key == VK_RIGHT) {
      const int delta = virtual_key == VK_LEFT ? -1 : 1;
      timer_field_ = (timer_field_ + delta + 3) % 3;
      focused_id_ = "timer.field:" + std::to_string(timer_field_);
      Invalidate();
      return true;
    }
  }
  return false;
}

bool ClockWindow::WantsHandCursor(float x, float y) {
  if (preview_active_ && preview_bar_.Contains(x, y)) return true;
  const ui::SnapshotElement* element = nullptr;
  return ui::HitSnapshot(snapshot_, x, y, &element) && element &&
         ui::IsInteractive(*element);
}

bool ClockWindow::OnClose() {
  // 关闭按钮只隐藏窗口：会话继续运行，重新打开仍接续（C1）。返回 false 让基类
  // 按 close_hides 处理，不销毁窗口。
  return false;
}

void ClockWindow::OnDestroyed() {
  if (tick_timer_ != 0) {
    KillTimer(hwnd(), tick_timer_);
    tick_timer_ = 0;
    tick_interval_ = 0;
  }
  snapshot_ = ui::LayoutSnapshot{};
  action_ids_.clear();
  // 不停止任何会话：窗口销毁与计时生命周期无关。
}

void ClockWindow::OnResize() {
  page_scroll_ = 0.0f;
  Invalidate();
}

void ClockWindow::OnMinimized() { SetTickTimer(0); }

void ClockWindow::OnRestored() {
  UpdateTickTimer();
  Invalidate();
}

void ClockWindow::OnDpiChanged() { Invalidate(); }

void ClockWindow::OnThemeChanged() { Invalidate(); }

LRESULT ClockWindow::OnMessage(UINT message, WPARAM wparam, LPARAM lparam) {
  (void)lparam;
  if (message == WM_TIMER && tick_timer_ != 0 && wparam == tick_timer_) {
    Refresh();
    return 0;
  }
  if (message == WM_POWERBROADCAST) {
    if (wparam == PBT_APMRESUMEAUTOMATIC || wparam == PBT_APMRESUMESUSPEND) {
      // 唤醒先校正时间再绘制；到期认领仍由 App 的 CollectDue 完成。
      if (session_) session_->Reconcile(session_->NowUnixMs());
      Refresh();
      return 1;
    }
  }
  return 0;
}

// ---------------------------------------------------------------------------
// 辅助

runtime::TimerSession* ClockWindow::EnsureStopwatch() {
  if (!session_) return nullptr;
  std::string error;
  runtime::TimerSession* timer =
      session_->EnsureSession("stopwatch", runtime::SessionKind::kStopwatch, 0, &error);
  if (!timer) SetStatus(error, true);
  return timer;
}

runtime::TimerSession* ClockWindow::EnsureFocus() {
  if (!session_) return nullptr;
  std::string error;
  runtime::TimerSession* timer = session_->EnsureSession(
      "focus", runtime::SessionKind::kFocus,
      session_->FocusPhaseDurationMs("focus"), &error);
  if (!timer) SetStatus(error, true);
  return timer;
}

const runtime::TimerSession* ClockWindow::Stopwatch() const {
  return session_ ? session_->FindSession("stopwatch") : nullptr;
}

const runtime::TimerSession* ClockWindow::FocusSession() const {
  return session_ ? session_->FindSession("focus") : nullptr;
}

const ui::Palette& ClockWindow::ThemePalette() const { return theme().palette; }

const ui::WorkspaceTokens::Palette& ClockWindow::WorkspaceColors() const {
  return ui::WorkspacePalette(workspace_tokens_, theme().dark);
}

std::string ClockWindow::TabLabel(int tab) const {
  // 五段文案统一走 i18n 稳定 ID；不再用内联中英文兜底，避免漏翻或两处不一致。
  switch (tab) {
    case kWorld: return i18n::T(i18n::S::kClockWorld);
    case kAlarm: return i18n::T(i18n::S::kClockAlarm);
    case kStopwatch: return i18n::T(i18n::S::kClockStopwatch);
    case kTimer: return i18n::T(i18n::S::kClockTimer);
    case kFocus: return i18n::T(i18n::S::kClockFocus);
    default: return std::string();
  }
}

std::string ClockWindow::Tr(const char* zh, const char* en) const {
  return i18n::CurrentLocale() == i18n::Locale::kZhCN ? zh : en;
}

std::wstring ClockWindow::Wide(const std::string& text) const {
  return dw::Utf8ToUtf16(text);
}

ui::TextStyle ClockWindow::Style(float size, int weight, ui::TextAlign align,
                                  ui::TextVAlign valign) const {
  ui::TextStyle style;
  style.family = tokens().typography.cjk_family;
  style.size = size;
  style.weight = weight;
  style.align = align;
  style.valign = valign;
  style.ellipsis = true;
  return style;
}

ui::ControlState ClockWindow::ControlStateFor(const std::string& id) const {
  ui::ControlState state;
  state.hover = hover_id_ == id;
  state.pressed = pressed_id_ == id;
  state.focused = focused_id_ == id;
  return state;
}

// ---------------------------------------------------------------------------
// 无障碍

int ClockWindow::AccessibleChildCount() const {
  return static_cast<int>(action_ids_.size());
}

bool ClockWindow::AccessibleChild(int index, ui::AccessibleNode* node) const {
  if (!node || index < 0 || static_cast<size_t>(index) >= action_ids_.size()) return false;
  const ui::SnapshotElement* element =
      ui::FindElement(snapshot_, action_ids_[static_cast<size_t>(index)]);
  if (!element) return false;
  node->child_id = index + 1;
  node->action_id = index + 1;
  node->name = !element->accessible_name.empty() ? element->accessible_name : element->text;
  if (node->name.empty()) node->name = Wide(element->id);
  node->role = element->action.kind == ui::SnapshotActionKind::kSegment ? L"tab" : L"button";
  node->value = element->text;
  node->rect = element->hit;
  node->focused = element->id == focused_id_;
  node->disabled = element->disabled;
  node->selected = element->selected;
  return true;
}

bool ClockWindow::AccessibleHitTest(float x, float y, int* action_id) const {
  if (action_id) *action_id = 0;
  const ui::SnapshotElement* element = nullptr;
  if (!ui::HitSnapshot(snapshot_, x, y, &element) || !element) return false;
  for (size_t index = 0; index < action_ids_.size(); ++index) {
    if (action_ids_[index] == element->id) {
      if (action_id) *action_id = static_cast<int>(index) + 1;
      return true;
    }
  }
  return false;
}

void ClockWindow::AccessibleInvoke(int action_id) {
  const int index = action_id - 1;
  if (index < 0 || static_cast<size_t>(index) >= action_ids_.size()) return;
  const ui::SnapshotElement* element =
      ui::FindElement(snapshot_, action_ids_[static_cast<size_t>(index)]);
  if (element) Activate(*element);
}

void ClockWindow::AccessibleFocus(int action_id) {
  const int index = action_id - 1;
  if (index < 0 || static_cast<size_t>(index) >= action_ids_.size()) return;
  FocusId(action_ids_[static_cast<size_t>(index)]);
}

}  // namespace dw::app
