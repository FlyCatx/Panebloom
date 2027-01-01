// 组件创建、网格占位、预览与拖动提交。在宿主 UI 线程执行，状态归 App 所有。
#include "app/app.h"
#include "common/strings.h"
#include "common/json.h"
#include "common/path.h"
#include "common/time_util.h"
#include "widget/widget_settings.h"
#include "widget/registry.h"
#include "widget/widget_ui.h"
#include "workspace/shared/input_dialog.h"
#include "cJSON.h"
#include "ui/tokens.h"
#include "widget/content_labels.h"

namespace dw::app {
bool App::ApplyWidget(const config::Widget& widget, std::string* error) {
  config::Widget normalized = widget;
  normalized.layer = config::LayerMode::kDesktop;
  normalized.topmost = false;
  const int index = [&]() {
    for (size_t i = 0; i < config_.widgets.size(); ++i) {
      if (config_.widgets[i].id == normalized.id) return static_cast<int>(i);
    }
    return -1;
  }();
  if (index < 0) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, normalized.id);
    return false;
  }
  const config::Widget& old = config_.widgets[static_cast<size_t>(index)];
  if (normalized.type != config::WidgetType::kUnknown &&
      (normalized.span_columns != old.span_columns || normalized.span_rows != old.span_rows) &&
      !widget::Supports(normalized.type,
                        layout::Span{normalized.span_columns, normalized.span_rows})) {
    if (error) *error = i18n::T(i18n::S::kSizeNotSupported);
    return false;
  }
  const bool explicit_cell = normalized.grid_column != old.grid_column ||
                             normalized.grid_row != old.grid_row;
  const bool layout_changed = explicit_cell || normalized.placement != old.placement ||
      normalized.screen_id != old.screen_id || normalized.region_id != old.region_id ||
      normalized.span_columns != old.span_columns || normalized.span_rows != old.span_rows;
  const auto monitors = window::EnumerateMonitors();
  config::AppConfig candidate = config_;
  if (layout_changed && normalized.placement == "placed") {
    layout_service::EnsureScreens(&candidate, monitors);
    if (explicit_cell || old.placement != "placed") {
      // 手动填写的格位必须能精确放置，失败时保留原布局。
      const layout::Placement requested{normalized.grid_column, normalized.grid_row,
                                        {normalized.span_columns, normalized.span_rows}};
      layout::Metrics metrics;
      if (!layout_service::MetricsForScreen(candidate, normalized.screen_id, monitors, &metrics) ||
          !layout::CanPlace(metrics, layout_service::OccupantsFor(candidate, normalized.screen_id,
                                normalized.region_id), normalized.id, requested)) {
        if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
        return false;
      }
    } else {
      layout::Placement nearest;
      if (!layout_service::PreviewSpanPlacement(candidate, normalized,
              {normalized.span_columns, normalized.span_rows}, monitors, &nearest, error)) {
        return false;
      }
      layout_service::SetPlacement(&normalized, normalized.screen_id, normalized.region_id, nearest);
    }
    normalized.has_collapse_bookmark = false;
  }
  candidate.widgets[static_cast<size_t>(index)] = normalized;
  layout_service::RefreshDerivedSizes(&candidate, monitors);
  if (layout_changed) ++candidate.layout_revision;
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  return true;
}

config::Widget App::MakeNewWidget(config::WidgetType type) const {
  config::Widget widget;
  widget.type = type;
  widget.type_name = config::WidgetTypeName(type);
  widget.monitor = "primary";
  widget.anchor = config::Anchor::kTopLeft;
  widget.layer = config::LayerMode::kDesktop;
  widget.topmost = false;
  widget.input = config::InputMode::kInteractive;
  widget.draggable = true;
  widget.no_activate = true;
  widget.enabled = true;
  widget.panel = true;
  widget.align = config::TextAlign::kLeft;
  const layout::Span span = widget::DefaultSpan(type);
  widget.span_columns = span.columns;
  widget.span_rows = span.rows;
  widget.placement = "unplaced";
  widget.region_id = "main";
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  if (const window::MonitorInfo* primary = window::ResolveMonitor("primary", monitors)) {
    widget.screen_id = layout_service::ScreenIdFor(*primary);
  }
  switch (type) {
    case config::WidgetType::kNote:
      widget.max_fps = 2;
      widget.font_size = 13;
      break;
    case config::WidgetType::kTodo:
      widget.max_fps = 2;
      widget.font_size = 13;
      break;
    case config::WidgetType::kCalendar:
      widget.max_fps = 2;
      widget.font_size = 12;
      break;
    case config::WidgetType::kClock:
      widget.max_fps = 1;
      widget.font_size = 34;
      widget.align = config::TextAlign::kCenter;
      widget.clock_show_date = true;
      widget.clock_show_weekday = true;
      widget.clock_24h = true;
      widget.clock_show_seconds = true;
      widget.clock_face = "ticks";
      break;
    case config::WidgetType::kData:
      widget.max_fps = 1;
      widget.font_size = 13;
      widget.rows = widget.MonitorDefaults();
      widget.data_layout = "detailed";
      break;
    case config::WidgetType::kCountdown:
      widget.max_fps = 1;
      widget.font_size = 14;
      widget.countdown_remind = true;
      break;
    case config::WidgetType::kPomodoro:
      widget.max_fps = 1;
      widget.font_size = 14;
      widget.pomodoro_phase = "focus";
      widget.pomodoro_remaining_ms = 25 * 60000;
      widget.pomodoro_running = false;
      break;
    case config::WidgetType::kQuickLaunch:
      widget.max_fps = 2;
      widget.font_size = 13;
      break;
    case config::WidgetType::kWeather:
      widget.max_fps = 1;
      widget.font_size = 14;
      widget.weather_location = i18n::T(i18n::S::kAppShanghai);
      widget.weather_latitude = 31.2304;
      widget.weather_longitude = 121.4737;
      widget.weather_unit = "celsius";
      widget.weather_refresh_minutes = 10;
      break;
    case config::WidgetType::kSmartStack:
      widget.settings_json = R"({"children":[{"id":"morning","type":"weather","settings":{"location":")"+JsonEscape(i18n::T(i18n::S::kAppShanghai))+R"(","latitude":31.2304,"longitude":121.4737}},{"id":"plan","type":"schedule","settings":{}},{"id":"tasks","type":"todo","settings":{}},{"id":"evening","type":"clock","settings":{}}]})";
      break;
    case config::WidgetType::kGlass:
      // 玻璃参数保存在 settings_json，逐键校验；默认跟随系统壁纸。
      widget.settings_json =
          "{\"blur\":18,\"refraction\":20,\"dispersion\":1.0,\"tint\":0.18,"
          "\"highlight\":0.5,\"ior\":1.7,\"fresnel\":0.5,\"exposure\":0,"
          "\"light_angle\":30,\"mode\":\"glass\"}";
      widget.max_fps = 0.5;
      break;
    case config::WidgetType::kSlideshow:
      widget.settings_json = "{\"fit\":\"cover\",\"interval_seconds\":30}";
      widget.max_fps = 0.2;
      break;
    case config::WidgetType::kDice:
      widget.settings_json = "{\"count\":2,\"sides\":6}";
      widget.max_fps = 2;
      break;
    case config::WidgetType::kGoal:
      widget.settings_json =
          "{\"target\":100,\"current\":0,\"unit\":\"\"}";
      widget.max_fps = 2;
      break;
    case config::WidgetType::kToggle:
      widget.settings_json =
          "{\"kind\":\"mute\",\"state\":false}";
      widget.max_fps = 2;
      break;
    case config::WidgetType::kTranslate:
      widget.settings_json =
          R"({"target":"中文","input":"apple","output":"苹果"})";
      widget.max_fps = 2;
      break;
    case config::WidgetType::kAiChat:
      widget.settings_json = "{\"click\":\"window\"}";
      widget.max_fps = 4;
      break;
    case config::WidgetType::kQuote:
      widget.settings_json = "{\"offset\":0}";
      widget.max_fps = 2;
      break;
    case config::WidgetType::kClipboard:
      widget.settings_json = "{\"enabled\":false}";
      widget.max_fps = 2;
      break;
    case config::WidgetType::kColorPicker:
      widget.settings_json = "{\"last_hex\":\"#3B82F6\"}";
      widget.max_fps = 2;
      break;
    case config::WidgetType::kConverter:
      widget.settings_json =
          "{\"category\":\"length\",\"from\":\"m\",\"to\":\"km\",\"value\":1}";
      widget.max_fps = 2;
      break;
    case config::WidgetType::kFolder:
      widget.settings_json = "{\"path\":\"\"}";
      widget.max_fps = 2;
      break;
    case config::WidgetType::kSearch:
      widget.settings_json = "{\"query\":\"\"}";
      widget.max_fps = 2;
      break;
    case config::WidgetType::kGame2048:
    case config::WidgetType::kMinesweeper:
    case config::WidgetType::kTicTacToe:
      widget.max_fps = 2;
      break;
    default:
      widget.max_fps = 2;
      break;
  }
  widget.id = NewWidgetId(type);
  return widget;
}

std::string App::NewWidgetId(config::WidgetType type) const {
  const std::string prefix = config::WidgetTypeName(type);
  for (int i = 1; i < 10000; ++i) {
    const std::string id = prefix + "-" + std::to_string(i);
    if (!config_.FindWidget(id)) return id;
  }
  return prefix + "-" + RandomHex(4);
}

bool App::AddWidget(config::WidgetType type, std::string* error) {
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  std::string screen_id;
  if (const window::MonitorInfo* primary = window::ResolveMonitor("primary", monitors)) {
    screen_id = layout_service::ScreenIdFor(*primary);
  }
  return AddWidgetOnScreen(type, screen_id, widget::DefaultSpan(type), error);
}

bool App::ApplyCandidatePlacement(config::AppConfig* candidate, const std::string& id,
                                  const std::string& screen_id, const std::string& region_id,
                                  const layout::Placement& placement,
                                  std::string* error) const {
  if (!candidate) return false;
  config::Widget* widget = nullptr;
  for (auto& item : candidate->widgets) {
    if (item.id == id) {
      widget = &item;
      break;
    }
  }
  if (!widget) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, id);
    return false;
  }
  if (!widget::Supports(widget->type, placement.span)) {
    if (error) *error = i18n::T(i18n::S::kSizeNotSupported);
    return false;
  }
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  layout::Metrics metrics;
  if (!layout_service::MetricsForScreen(*candidate, screen_id, monitors, &metrics)) {
    if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
    return false;
  }
  if (!layout::CanPlace(metrics,
                        layout_service::OccupantsFor(*candidate, screen_id, region_id), id,
                        placement)) {
    if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
    return false;
  }
  layout_service::SetPlacement(widget, screen_id, region_id, placement);
  ++candidate->layout_revision;
  layout_service::RefreshDerivedSizes(candidate, monitors);
  return true;
}

// 仅应用于新建实例和对应预览，不改写用户已保存的形态或绑定。
static void ApplyLibraryStyle(config::Widget& card,const std::string& style) {
  if (style.empty()) return;
  using Type = config::WidgetType;
  if (card.type == Type::kWeather) card.weather_view = style;
  else if (card.type == Type::kClock) {
    card.clock_face = style;
    if (style=="ticks") {
      card.clock_show_date = false;
      card.clock_show_weekday = false;
      card.clock_show_seconds = false;
    }
  } else if (card.type == Type::kNote) card.recent_notes = style=="recent";
  else if (card.type == Type::kAnalogClock && style=="world")
    card.settings_json=R"({"world":true})";
  else card.alternate_style = style=="alt";
}

bool App::AddWidgetOnScreen(config::WidgetType type, const std::string& screen_id,
                            const layout::Span& span, std::string* error, const std::string& style) {
  if (config_.widgets.size() >= 64) {
    if (error) *error = i18n::T(i18n::S::kDeskMaxWidgets);
    return false;
  }
  if (!widget::Supports(type, span)) {
    if (error) *error = i18n::T(i18n::S::kSizeNotSupported);
    return false;
  }
  config::Widget widget = MakeNewWidget(type);
  if(type==config::WidgetType::kData){
    widget.span_columns=span.columns;widget.span_rows=span.rows;
    widget.rows=widget.MonitorDefaults();
  }
  ApplyLibraryStyle(widget,style);
  const std::string target_screen = screen_id.empty() ? widget.screen_id : screen_id;
  layout::Placement placement;
  if (!layout_service::FirstFitFor(config_, target_screen, "main", span,
                                   widget.id, &placement, error)) {
    return false;
  }
  if (type == config::WidgetType::kNote && !widget.recent_notes) {
    std::string note_id;
    const content::Result result = content_.CreateNote("", "", &note_id);
    if (!result.ok() && !result.save_failed()) {
      if (error) *error = result.message;
      return false;
    }
    widget.note_id = note_id;
  } else if (type == config::WidgetType::kTodo) {
    std::string list_id = content_.DefaultListId();
    if (list_id.empty()) {
      const content::Result result =
          content_.CreateList(std::string(i18n::T(i18n::S::kTodoDefaultList)), &list_id);
      if (!result.ok() && !result.save_failed()) {
        if (error) *error = result.message;
        return false;
      }
    }
    widget.list_id = list_id;
  }
  config::AppConfig candidate = config_;
  candidate.widgets.push_back(std::move(widget));
  const std::string new_id = candidate.widgets.back().id;
  if (!ApplyCandidatePlacement(&candidate, new_id, target_screen, "main", placement, error)) {
    return false;
  }
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  NotifyContentChanged();
  LogInfo("widget.added", {{"id", new_id}, {"screen", target_screen},
                           {"span", layout::SpanName(placement.span)}});
  return true;
}

bool App::SetWidgetPlacement(const std::string& id, const std::string& screen_id,
                             const std::string& region_id, const layout::Placement& placement,
                             std::string* error) {
  config::AppConfig candidate = config_;
  if (!ApplyCandidatePlacement(&candidate, id, screen_id, region_id, placement, error)) {
    return false;
  }
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  return true;
}

bool App::SetWidgetSpan(const std::string& id, const layout::Span& span, std::string* error) {
  const config::Widget* current = config_.FindWidget(id);
  if (!current) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, id);
    return false;
  }
  if (!widget::Supports(current->type, span)) {
    if (error) *error = i18n::T(i18n::S::kSizeNotSupported);
    return false;
  }
  config::AppConfig candidate = config_;
  config::Widget* widget = nullptr;
  for (auto& item : candidate.widgets) {
    if (item.id == id) {
      widget = &item;
      break;
    }
  }
  if (!widget) return false;
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  if (widget->placement == "placed") {
    layout::Placement placement;
    std::string place_error;
    if (!layout_service::PreviewSpanPlacement(candidate, *widget, span, monitors, &placement,
                                              &place_error)) {
      if (error) *error = place_error;
      return false;
    }
    if (!ApplyCandidatePlacement(&candidate, id, widget->screen_id, widget->region_id,
                                 placement, error)) {
      return false;
    }
    config::Widget* updated = nullptr;
    for (auto& item : candidate.widgets) {
      if (item.id == id) updated = &item;
    }
    // 常规尺寸切换清除过期的 AI 展开书签。
    if (updated) updated->has_collapse_bookmark = false;
  } else {
    widget->span_columns = span.columns;
    widget->span_rows = span.rows;
    widget->has_collapse_bookmark = false;
    ++candidate.layout_revision;
  }
  if(current->type==config::WidgetType::kData && current->rows==current->MonitorDefaults()){
    for(auto& item:candidate.widgets)if(item.id==id)item.rows=item.MonitorDefaults();
  }
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  return true;
}

bool App::PlaceWidget(const std::string& id, std::string* error) {
  const config::Widget* widget = config_.FindWidget(id);
  if (!widget) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, id);
    return false;
  }
  const layout::Span span{widget->span_columns, widget->span_rows};
  config::AppConfig candidate = config_;
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  layout::Metrics metrics;
  if (!layout_service::MetricsForScreen(candidate, widget->screen_id, monitors, &metrics)) {
    if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
    return false;
  }
  std::optional<layout::Placement> placement = layout::NearestFit(
      metrics, layout_service::OccupantsFor(candidate, widget->screen_id, widget->region_id),
      span, widget->grid_column, widget->grid_row, id);
  if (!placement) {
    placement = layout::FirstFit(
        metrics, layout_service::OccupantsFor(candidate, widget->screen_id, widget->region_id),
        span, id);
  }
  if (!placement) {
    if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
    return false;
  }
  if (!ApplyCandidatePlacement(&candidate, id, widget->screen_id, widget->region_id,
                               *placement, error)) {
    return false;
  }
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  return true;
}

bool App::SaveScreenRegion(const std::string& screen_id, const layout::Region& region,
                           std::string* error) {
  std::string validation;
  if (!layout::ValidateRegion(region, &validation)) {
    if (error) *error = validation;
    return false;
  }
  config::AppConfig candidate = config_;
  config::ScreenLayout* screen = candidate.FindScreen(screen_id);
  if (!screen) {
    if (error) *error = i18n::T(i18n::S::kCommonUnavailable);
    return false;
  }
  screen->region = region;
  // “恢复默认”提交的是当前工作区的自动区域：保留 auto 语义，后续 DPI/分辨率
  // 变化继续铺满；其他编辑明确标记为 custom，不被运行期覆盖。
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  screen->mode = "custom";
  if (const window::MonitorInfo* monitor =
          layout_service::MonitorForScreen(candidate, screen_id, monitors)) {
    layout::Region default_region;
    if (layout_service::DefaultRegion(*monitor, &default_region) &&
        std::fabs(default_region.origin_x - region.origin_x) <= 0.002 &&
        std::fabs(default_region.origin_y - region.origin_y) <= 0.002 &&
        std::fabs(default_region.pitch - region.pitch) <= 0.002 &&
        std::fabs(default_region.gap - region.gap) <= 0.01 &&
        default_region.columns == region.columns && default_region.rows == region.rows) {
      screen->mode = "auto";
      screen->region = default_region;
    }
  }
  if (screen->mode == "custom") {
    // The editor displays effective values. Persist base values so scaling is applied once.
    screen->region.pitch /= layout_service::WidgetScale();
    screen->region.gap /= layout_service::WidgetScale();
    if (!layout::ValidateRegion(screen->region, &validation)) {
      if (error) *error = validation;
      return false;
    }
  }
  layout::Metrics metrics;
  if (!layout_service::MetricsForScreen(candidate, screen_id, monitors, &metrics)) {
    if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
    return false;
  }
  layout_service::ReflowRegion(&candidate, screen_id, metrics);
  ++candidate.layout_revision;
  layout_service::RefreshDerivedSizes(&candidate, monitors);
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  return true;
}

layout::Region App::DefaultScreenRegion(const std::string& screen_id) const {
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  const window::MonitorInfo* monitor =
      layout_service::MonitorForScreen(config_, screen_id, monitors);
  layout::Region region;
  if (monitor) layout_service::DefaultRegion(*monitor, &region);
  return region;
}

std::vector<ScreenView> App::Screens() const {
  const std::vector<window::MonitorInfo> monitors = window::LayoutMonitors();
  std::vector<ScreenView> views;
  for (const config::ScreenLayout& screen : config_.screens) {
    ScreenView view;
    view.id = screen.id;
    view.label = screen.id;
    view.columns = screen.region.columns;
    view.rows = screen.region.rows;
    const window::MonitorInfo* monitor = window::ResolveMonitor(screen.monitor, monitors);
    if (!monitor) monitor = window::ResolveMonitor(screen.id, monitors);
    if (monitor) {
      view.connected = true;
      view.primary = monitor->primary;
      view.dpi = static_cast<int>(monitor->dpi);
      layout::Metrics metrics;
      if (layout_service::MetricsForScreen(config_, screen.id, monitors, &metrics)) {
        view.effective_columns = metrics.columns;
        view.effective_rows = metrics.rows;
        view.pitch_dip = metrics.pitch;
      }
      view.label = Utf16ToUtf8(window::DisplayLabel(*monitor));
    } else {
      continue;
    }
    if (std::any_of(views.begin(), views.end(), [&](const ScreenView& v) {
          return v.label == view.label;
        })) continue;
    views.push_back(std::move(view));
  }
  return views;
}

bool App::WidgetUsesLightTheme() const {
  if (settings_.ui_theme == "light") return true;
  if (settings_.ui_theme == "dark") return false;
  if (settings_.ui_theme == "system") return !ui::SystemUsesDarkTheme();
  return config_.theme.id == "light";
}

config::Theme App::WidgetSceneTheme() const {
  config::Theme theme = config_.theme;
  ui::Color accent;
  if(ui::ParseColor(settings_.ui_accent.empty()?system_accent_:settings_.ui_accent,&accent))
    theme.accent={accent.r,accent.g,accent.b,1};
  if (!widget_high_contrast_) return theme;
  const auto color = [](int index) {
    const COLORREF rgb = GetSysColor(index);
    return config::Color{GetRValue(rgb) / 255.0f, GetGValue(rgb) / 255.0f,
                         GetBValue(rgb) / 255.0f, 1.0f};
  };
  theme.surface = color(COLOR_WINDOW);
  theme.text = color(COLOR_WINDOWTEXT);
  theme.muted = theme.text;
  theme.accent = theme.text;
  return theme;
}

// 功能：用组件当前档位与宿主已有的只读数据快照绘制编辑草稿。
void App::UpdateWidgetPreviewSize(config::Widget* draft) const {
  const auto* current = config_.FindWidget(draft->id);
  if (current && current->screen_id == draft->screen_id &&
      current->span_columns == draft->span_columns && current->span_rows == draft->span_rows &&
      current->placement == "placed") return;
  const auto monitors = window::EnumerateMonitors();
  layout::Metrics metrics;
  if (!layout_service::MetricsForScreen(config_, draft->screen_id, monitors, &metrics)) return;
  const auto rect = layout::CellRect(metrics, {0, 0, {draft->span_columns, draft->span_rows}});
  if (rect.width > 0 && rect.height > 0) {
    draft->width = rect.width;
    draft->height = rect.height;
  }
}

// 功能：用所选屏幕的实际网格尺寸和固定快照预览新组件，绘制期间只读。
LibraryPreview App::BuildLibraryPreview(config::WidgetType type, const std::string& screen_id,
                                        const layout::Span& span, const std::string& style) const {
  if (!widget::Supports(type, span)) return {};
  config::Widget draft = MakeNewWidget(type);
  ApplyLibraryStyle(draft,style);
  if (!screen_id.empty()) draft.screen_id = screen_id;
  draft.span_columns = span.columns;
  draft.span_rows = span.rows;
  if(type==config::WidgetType::kData)draft.rows=draft.MonitorDefaults();
  draft.width = 68 * span.columns - 8;
  draft.height = 68 * span.rows - 8;
  UpdateWidgetPreviewSize(&draft);
  if (type==config::WidgetType::kMap || type==config::WidgetType::kStocks) draft.id="preview-atlas";

  if (type == config::WidgetType::kText && draft.text.empty()) draft.text = i18n::T(i18n::S::kTypeText);
  draft.note_id = "sample-note";
  draft.list_id = "sample-list";
  [[maybe_unused]] const bool chinese = i18n::CurrentLocale() == i18n::Locale::kZhCN;
  const content::Store sample_content(
      {{"sample-note", i18n::T(i18n::S::kAppQuickNote),
        i18n::T(i18n::S::kAppCaptureAnIdea)}},
      {{"sample-list", i18n::T(i18n::S::kAppTodaySTasks)}},
      {{"sample-task-1", "sample-list", i18n::T(i18n::S::kAppRead), false, 0, "2026-12-11"},
       {"sample-task-2", "sample-list", i18n::T(i18n::S::kAppWalk), false, 1, "2026-12-11"}});
  data::Snapshot data;
  data.values[data::Key::kCpuUsage] = {true, 36, "%", 0, "ok"};
  data.values[data::Key::kGpu] = {true, 21, "%", 0, "ok"};
  data.values[data::Key::kDiskRead] = {true, 240000, "B/s", 0, "ok"};
  data.values[data::Key::kDiskWrite] = {true, 100000, "B/s", 0, "ok"};
  data.values[data::Key::kNetTx] = {true, 40960, "B/s", 0, "ok"};
  data.values[data::Key::kMemoryUsage] = {true, 62, "%", 0, "ok"};
  data.values[data::Key::kNetRx] = {true, 1536000, "B/s", 0, "ok"};
  data::WeatherSnapshot weather;
  weather.status = data::WeatherStatus::kReady;
  weather.location = draft.weather_location;
  weather.temperature = 21;
  weather.daily_minimum = 16;
  weather.daily_maximum = 24;
  weather.hourly = {{"09:00", 20, 1}, {"10:00", 21, 2}, {"11:00", 22, 61},
                    {"12:00", 24, 0}, {"13:00", 23, 0}, {"14:00", 21, 3}};
  weather.daily = {{"12-11", 16, 24, 0}, {"12-12", 15, 22, 1}, {"12-13", 16, 23, 2},
                   {"12-14", 14, 18, 61}, {"12-15", 11, 17, 3}};
  system::MediaSnapshot media;
  media.has_session = true;
  media.can_play_pause = true;
  media.can_next = true;
  media.title = "Morning Light";
  media.artist = "Studio";
  SceneContext context;
  context.widget = &draft;
  const config::Theme theme = WidgetSceneTheme();
  context.theme = &theme;
  context.high_contrast = widget_high_contrast_;
  context.settings = &settings_;
  context.content = &sample_content;
  context.now_unix_ms = 1796947200000LL;
  context.card_tokens = widget_card_tokens_;
  context.widget_light_mode = WidgetUsesLightTheme();
  context.data_snapshot = &data;
  context.weather = &weather;
  context.media_snapshot = &media;
  return {BuildWidgetScene(context), draft.width, draft.height};
}

scene::Scene App::BuildWidgetPreview(const config::Widget& draft) {
  // 普通预览只画卡片，设置页的黑白折射样张仅由 BuildGlassPreview 使用。
  return BuildSceneForConfig(draft);
}

gfx::GlassPreviewFrame App::BuildGlassPreview(int width, int height, float dpi,
                                              gfx::GlassPreviewPattern pattern) {
  gfx::GlassPreviewFrame output;
  config::Widget card;
  card.type = config::WidgetType::kRect;
  auto params = window::WidgetWindow::GlassSettings(card, &settings_.glass);
  params.light_mode = WidgetUsesLightTheme();
  const float radius = std::max(ui::kWidgetCornerRadius, static_cast<float>(config_.theme.corner_radius));
  wallpaper_.RenderGlassPreview(width,height,radius,dpi,pattern,params,&output,nullptr);
  return output;
}

void App::OnWidgetMoved(window::WidgetWindow* window, const RECT& rect) {
  if (!window) return;
  std::string error;
  if (!CommitPlacementFromRect(window, rect, &error)) {
    LogWarn("window.move.rejected", {{"widget", window->config().id}, {"error", error}});
    // 提交失败：窗口吸附回配置位置，保持可见状态不漂移。
    const config::Widget* widget = config_.FindWidget(window->config().id);
    const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
    RECT target{};
    if (widget && layout_service::WidgetWindowRect(config_, *widget, monitors, &target)) {
      const window::MonitorInfo* owner =
          layout_service::MonitorForScreen(config_, widget->screen_id, monitors);
      window->SetRect(target, owner ? owner->dpi : 96, true);
    }
    return;
  }
  const config::Widget* widget = config_.FindWidget(window->config().id);
  if (widget) RepositionPanelsForWidget(widget->id, window->window_rect());
  LogInfo("window.moved", {{"widget", window->config().id},
                           {"screen", widget ? widget->screen_id : ""},
                           {"column", widget ? std::to_string(widget->grid_column) : ""},
                           {"row", widget ? std::to_string(widget->grid_row) : ""}});
}

void App::OnWidgetNudge(window::WidgetWindow* window, int dx, int dy) {
  if (!window) return;
  const config::Widget* widget = config_.FindWidget(window->config().id);
  if (!widget || widget->placement != "placed") return;
  const layout::Span span{std::max(1, widget->span_columns),
                          std::max(1, widget->span_rows)};
  const layout::Placement target{widget->grid_column + dx, widget->grid_row + dy, span};
  std::string error;
  if (!SetWidgetPlacement(widget->id, widget->screen_id, widget->region_id, target, &error)) {
    LogDebug("window.nudge.rejected", {{"widget", widget->id}, {"error", error}});
  }
}

bool App::CommitPlacementFromRect(window::WidgetWindow* window, const RECT& rect,
                                  std::string* error) {
  if (!window) return false;
  const config::Widget* widget = config_.FindWidget(window->config().id);
  if (!widget) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, window->config().id);
    return false;
  }
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  const POINT center{rect.left + (rect.right - rect.left) / 2,
                     rect.top + (rect.bottom - rect.top) / 2};
  const HMONITOR handle = MonitorFromPoint(center, MONITOR_DEFAULTTONEAREST);
  const window::MonitorInfo* monitor = nullptr;
  for (const auto& item : monitors) {
    if (item.handle != handle) continue;
    monitor = &item;
    break;
  }
  if (!monitor) {
    if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
    return false;
  }
  const std::string screen_id = layout_service::ScreenIdFor(*monitor);
  config::AppConfig candidate = config_;
  // 目标显示器可能是刚接入的：先补齐屏幕区域，再计算有效网格。
  layout_service::EnsureScreens(&candidate, monitors);
  layout::Metrics metrics;
  if (!layout_service::MetricsForScreen(candidate, screen_id, monitors, &metrics)) {
    if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
    return false;
  }
  const double scale = std::max(0.5, static_cast<double>(monitor->dpi) / 96.0);
  const layout::Span span{std::max(1, widget->span_columns), std::max(1, widget->span_rows)};
  const auto placement = layout::NearestFitToCenter(
      metrics, layout_service::OccupantsFor(candidate, screen_id, "main"), span,
      (static_cast<double>(rect.left) + rect.right) / (2 * scale),
      (static_cast<double>(rect.top) + rect.bottom) / (2 * scale), widget->id);
  if (!placement) {
    if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
    return false;
  }
  if (widget->screen_id == screen_id && widget->grid_column == placement->column &&
      widget->grid_row == placement->row) {
    RECT target{};
    if (!layout_service::WidgetWindowRect(config_, *widget, monitors, &target)) return false;
    window->SetRect(target, monitor->dpi, true);
    return true;
  }
  const std::string id = widget->id;
  if (!ApplyCandidatePlacement(&candidate, id, screen_id, "main", *placement, error) ||
      !CommitConfig(candidate, error)) return false;
  const config::Widget* updated = config_.FindWidget(id);
  if (!updated) return false;
  config::Widget desktop_widget = *updated;
  desktop_widget.layer = config::LayerMode::kDesktop;
  desktop_widget.topmost = false;
  RECT target{};
  if (layout_service::WidgetWindowRect(config_, *updated, monitors, &target)) {
    window->SetRect(target, monitor->dpi, true);
  }
  window->ApplyWidget(desktop_widget, config_.theme);
  if (management_) management_->OnConfigChanged();
  return true;
}

bool App::RefreshGridSizes() {
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  layout_service::EnsureScreens(&config_, monitors);
  layout_service::RefreshDerivedSizes(&config_, monitors);
  return true;
}

}  // namespace dw::app
