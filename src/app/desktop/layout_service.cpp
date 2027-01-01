// 显示器工作区与组件网格之间的坐标换算。主要接口为 ScaleOf、CurrentSpan、RegionsClose。
#include "app/desktop/layout_service.h"
#include <map>

#include <algorithm>
#include <cmath>
#include <map>

#include "common/strings.h"
#include "i18n/localization.h"
#include "widget/registry.h"

namespace dw::app::layout_service {
namespace {
thread_local double widget_scale=1.;

double ScaleOf(const window::MonitorInfo& monitor) {
  return std::max(0.5, static_cast<double>(monitor.dpi) / 96.0);
}

layout::Span CurrentSpan(const config::Widget& widget) {
  return layout::Span{std::clamp(widget.span_columns, 1, 16),
                      std::clamp(widget.span_rows, 1, 16)};
}

// 功能：判断两个已保存区域是否等价。用于识别 0.2.0 固定 6x4 旧默认；只做
// 数值比较，不做“看起来差不多”的模糊匹配，避免覆盖用户自定义区域。
bool RegionsClose(const layout::Region& a, const layout::Region& b) {
  return a.columns == b.columns && a.rows == b.rows &&
         std::fabs(a.origin_x - b.origin_x) <= 0.002 &&
         std::fabs(a.origin_y - b.origin_y) <= 0.002 &&
         std::fabs(a.pitch - b.pitch) <= 0.002 &&
         std::fabs(a.gap - b.gap) <= 0.5;
}

layout::Region ResolveRegion(const config::ScreenLayout& screen,
                             const window::MonitorInfo& monitor) {
  if (screen.mode == "auto") return layout::AutoWorkAreaRegion(WorkAreaDip(monitor),widget_scale);
  auto region=screen.region;
  region.pitch*=widget_scale;
  region.gap*=widget_scale;
  return region;
}

}  // namespace

double WidgetScale(){return widget_scale;}
void SetWidgetScale(double scale){widget_scale=std::clamp(scale,.8,1.25);}

std::string ScreenIdFor(const window::MonitorInfo& monitor) {
  if (!monitor.device_name.empty()) return Utf16ToUtf8(monitor.device_name);
  return "display-" + std::to_string(monitor.index);
}

layout::WorkArea WorkAreaDip(const window::MonitorInfo& monitor) {
  const double scale = ScaleOf(monitor);
  layout::WorkArea work;
  work.x = monitor.work.left / scale;
  work.y = monitor.work.top / scale;
  work.width = (monitor.work.right - monitor.work.left) / scale;
  work.height = (monitor.work.bottom - monitor.work.top) / scale;
  // Dock 显隐会在同一显示模式下反复改写 rcWork。固定本次会话的网格坐标系，
  // 仅在显示器位置、分辨率或缩放改变后重新取样，其他窗口仍遵循实时工作区。
  if(monitor.handle && !monitor.device_name.empty() && work.width>=200 && work.height>=200){
    struct Snapshot{RECT bounds;UINT dpi;layout::WorkArea work;};
    static thread_local std::map<std::wstring,Snapshot> screens;
    auto& last=screens[monitor.device_name];
    if(last.dpi!=monitor.dpi || !EqualRect(&last.bounds,&monitor.bounds))
      last={monitor.bounds,monitor.dpi,work};
    return last.work;
  }
  return work;
}

bool DefaultRegion(const window::MonitorInfo& monitor, layout::Region* region) {
  if (!region) return false;
  const layout::WorkArea work = WorkAreaDip(monitor);
  if (work.width < 200.0 || work.height < 200.0) return false;
  const layout::Region candidate = layout::AutoWorkAreaRegion(work,widget_scale);
  std::string error;
  if (!layout::ValidateRegion(candidate, &error)) return false;
  *region = candidate;
  return true;
}

void EnsureScreens(config::AppConfig* config,
                   const std::vector<window::MonitorInfo>& monitors) {
  if (!config) return;
  for (const window::MonitorInfo& monitor : monitors) {
    const std::string id = ScreenIdFor(monitor);
    config::ScreenLayout* existing = config->FindScreen(id);
    if (existing) {
      existing->monitor = id;
      // 自动模式每次按当前工作区/DIP 重算；自定义区域保持不变。
      if (existing->mode == "auto") {
        layout::Region region;
        if (DefaultRegion(monitor, &region)) existing->region = region;
      }
      continue;
    }
    layout::Region region;
    if (!DefaultRegion(monitor, &region)) continue;
    config::ScreenLayout screen;
    screen.id = id;
    screen.monitor = id;
    screen.mode = "auto";
    screen.region = region;
    config->screens.push_back(std::move(screen));
  }
}

const window::MonitorInfo* MonitorForScreen(const config::AppConfig& config,
                                            const std::string& screen_id,
                                            const std::vector<window::MonitorInfo>& monitors) {
  if (!screen_id.empty()) {
    if (const config::ScreenLayout* screen = config.FindScreen(screen_id)) {
      if (const window::MonitorInfo* monitor =
              window::ResolveMonitor(screen->monitor, monitors)) {
        return monitor;
      }
      if (const window::MonitorInfo* monitor = window::ResolveMonitor(screen_id, monitors)) {
        return monitor;
      }
    }
    if (const window::MonitorInfo* monitor = window::ResolveMonitor(screen_id, monitors)) {
      return monitor;
    }
  }
  return window::ResolveMonitor("primary", monitors);
}

bool MetricsForScreen(const config::AppConfig& config, const std::string& screen_id,
                      const std::vector<window::MonitorInfo>& monitors,
                      layout::Metrics* metrics) {
  if (!metrics) return false;
  const config::ScreenLayout* screen = config.FindScreen(screen_id);
  if (screen) {
    // 已保存屏幕只解析到它自己的显示器。断屏时返回 false，绝不把同一批
    // 组件按原 screenId 过滤后叠回主屏。
    const window::MonitorInfo* monitor = window::ResolveMonitor(screen->monitor, monitors);
    if (!monitor) monitor = window::ResolveMonitor(screen->id, monitors);
    if (!monitor) return false;
    *metrics = layout::ComputeMetrics(ResolveRegion(*screen, *monitor), WorkAreaDip(*monitor));
    return metrics->valid;
  }
  // 未登记的新屏幕/主屏查询才允许回落主屏。
  const window::MonitorInfo* monitor = window::ResolveMonitor("primary", monitors);
  if (!monitor) return false;
  *metrics = layout::ComputeMetrics(layout::AutoWorkAreaRegion(WorkAreaDip(*monitor),widget_scale),
                                    WorkAreaDip(*monitor));
  return metrics->valid;
}

std::vector<layout::Occupant> OccupantsFor(const config::AppConfig& config,
                                           const std::string& screen_id,
                                           const std::string& region_id) {
  std::vector<layout::Occupant> occupants;
  for (const config::Widget& widget : config.widgets) {
    if (widget.placement != "placed") continue;
    if (widget.screen_id != screen_id) continue;
    if (!region_id.empty() && widget.region_id != region_id) continue;
    layout::Occupant occupant;
    occupant.id = widget.id;
    occupant.placement = layout::Placement{widget.grid_column, widget.grid_row,
                                            CurrentSpan(widget)};
    occupant.placed = true;
    occupants.push_back(std::move(occupant));
  }
  return occupants;
}

bool WidgetRectDip(const config::AppConfig& config, const config::Widget& widget,
                   const std::vector<window::MonitorInfo>& monitors, layout::RectD* rect) {
  if (!rect || widget.placement != "placed") return false;
  layout::Metrics metrics;
  if (!MetricsForScreen(config, widget.screen_id, monitors, &metrics)) return false;
  const layout::Placement placement{widget.grid_column, widget.grid_row, CurrentSpan(widget)};
  if (!layout::Inside(metrics, placement)) return false;
  *rect = WidgetVisualRect(metrics, placement);
  return rect->width > 0.0 && rect->height > 0.0;
}

layout::RectD WidgetVisualRect(const layout::Metrics& metrics,
                               const layout::Placement& placement) {
  return layout::CellRect(metrics, placement);
}

bool WidgetWindowRect(const config::AppConfig& config, const config::Widget& widget,
                      const std::vector<window::MonitorInfo>& monitors, RECT* rect) {
  if (!rect) return false;
  layout::RectD dip;
  if (!WidgetRectDip(config, widget, monitors, &dip)) return false;
  // 目标屏幕可能不是主屏，用组件所属屏幕的 DPI 换算。
  const window::MonitorInfo* owner = MonitorForScreen(config, widget.screen_id, monitors);
  if (!owner) return false;
  *rect = window::DipToPhysicalRect(dip.x, dip.y, dip.width, dip.height, *owner);
  return rect->right > rect->left && rect->bottom > rect->top;
}

void RefreshDerivedSizes(config::AppConfig* config,
                         const std::vector<window::MonitorInfo>& monitors) {
  if (!config) return;
  for (config::Widget& widget : config->widgets) {
    layout::RectD rect;
    if (WidgetRectDip(*config, widget, monitors, &rect)) {
      widget.width = rect.width;
      widget.height = rect.height;
    }
  }
}

void SetPlacement(config::Widget* widget, const std::string& screen_id,
                  const std::string& region_id, const layout::Placement& placement) {
  if (!widget) return;
  widget->screen_id = screen_id;
  widget->region_id = region_id.empty() ? "main" : region_id;
  widget->grid_column = placement.column;
  widget->grid_row = placement.row;
  widget->span_columns = placement.span.columns;
  widget->span_rows = placement.span.rows;
  widget->placement = "placed";
}

bool MigrateLayout(config::AppConfig* config,
                   const std::vector<window::MonitorInfo>& monitors, std::string* error) {
  if (!config) return false;
  EnsureScreens(config, monitors);
  if (!config->needs_layout_migration) {
    for(const auto& screen:config->screens){
      layout::Metrics metrics;
      if(MetricsForScreen(*config,screen.id,monitors,&metrics))
        ReflowRegion(config,screen.id,metrics);
    }
    RefreshDerivedSizes(config, monitors);
    return true;
  }
  if (config->schema_version >= 2) {
    // 0.2.0 已是 schema 2：只升级屏幕区域模式并保留组件内容与归属。
    // 可靠识别旧 6x4 居中默认 → auto；其余一律 custom，不覆盖用户定制。
    struct ScreenUpgrade {
      layout::Metrics old_metrics;
      layout::Metrics new_metrics;
      bool remap = false;
    };
    std::map<std::string, ScreenUpgrade> upgrades;
    for (config::ScreenLayout& screen : config->screens) {
      const window::MonitorInfo* monitor = window::ResolveMonitor(screen.monitor, monitors);
      if (!monitor) monitor = window::ResolveMonitor(screen.id, monitors);
      if (!monitor) {
        // 断屏：保留原 screenId、mode 和占位，重新连接时继续使用。
        continue;
      }
      const layout::WorkArea work = WorkAreaDip(*monitor);
      ScreenUpgrade upgrade;
      upgrade.old_metrics = layout::ComputeMetrics(screen.region, work);
      const layout::Region legacy = layout::LegacyDefaultRegion(work);
      const bool recognized_legacy = RegionsClose(screen.region, legacy);
      if (screen.mode == "auto" || recognized_legacy) {
        screen.mode = "auto";
        screen.region = layout::AutoWorkAreaRegion(work,widget_scale);
        upgrade.new_metrics = layout::ComputeMetrics(screen.region, work);
        upgrade.remap = upgrade.old_metrics.valid && upgrade.new_metrics.valid;
      } else {
        screen.mode = "custom";
        upgrade.new_metrics = upgrade.old_metrics;
      }
      upgrades[screen.id] = upgrade;
    }
    std::map<std::string, std::vector<layout::Occupant>> occupants;
    for (config::Widget& widget : config->widgets) {
      if (widget.type == config::WidgetType::kUnknown) {
        widget.placement = "unplaced";
        continue;
      }
      if (widget.placement != "placed") continue;
      const std::string screen_id = widget.screen_id;
      std::vector<layout::Occupant>& items = occupants[screen_id];
      const auto upgrade = upgrades.find(screen_id);
      if (upgrade == upgrades.end() || !upgrade->second.remap) {
        layout::Occupant occupant;
        occupant.id = widget.id;
        occupant.placement = layout::Placement{widget.grid_column, widget.grid_row,
                                                CurrentSpan(widget)};
        occupant.placed = true;
        items.push_back(std::move(occupant));
        continue;
      }
      const layout::Span span = CurrentSpan(widget);
      const layout::Placement old_placement{widget.grid_column, widget.grid_row, span};
      layout::Placement preferred = old_placement;
      if (layout::Inside(upgrade->second.old_metrics, old_placement)) {
        const layout::RectD old_rect = layout::CellRect(upgrade->second.old_metrics,
                                                        old_placement);
        preferred = layout::SnapOrigin(upgrade->second.new_metrics, old_rect.x, old_rect.y, span);
      }
      std::optional<layout::Placement> placement;
      if (layout::CanPlace(upgrade->second.new_metrics, items, widget.id, preferred)) {
        placement = preferred;
      } else {
        placement = layout::NearestFit(upgrade->second.new_metrics, items, span,
                                       preferred.column, preferred.row, widget.id);
      }
      if (!placement) placement = layout::FirstFit(upgrade->second.new_metrics, items, span,
                                                   widget.id);
      if (!placement) {
        // 保留原 screen/region 归属和内容；只标记未放置，便于恢复。
        widget.placement = "unplaced";
        continue;
      }
      SetPlacement(&widget, screen_id, widget.region_id, *placement);
      layout::Occupant occupant;
      occupant.id = widget.id;
      occupant.placement = *placement;
      occupant.placed = true;
      items.push_back(std::move(occupant));
    }
    config->schema_version = 3;
    config->needs_layout_migration = false;
    ++config->layout_revision;
    RefreshDerivedSizes(config, monitors);
    return true;
  }

  std::map<std::string, std::vector<layout::Occupant>> occupants;
  for (config::Widget& widget : config->widgets) {
    if (widget.type == config::WidgetType::kUnknown) {
      widget.placement = "unplaced";
      widget.span_columns = 2;
      widget.span_rows = 2;
      continue;
    }
    const window::MonitorInfo* monitor = window::ResolveMonitor(widget.monitor, monitors);
    if (!monitor) monitor = window::ResolveMonitor("primary", monitors);
    if (!monitor) {
      widget.placement = "unplaced";
      if (error) *error = "no monitor is available for layout migration";
      continue;
    }
    const std::string screen_id = ScreenIdFor(*monitor);
    layout::Metrics metrics;
    if (!MetricsForScreen(*config, screen_id, monitors, &metrics)) {
      widget.placement = "unplaced";
      widget.screen_id = screen_id;
      continue;
    }
    const widget::WidgetDefinition* definition = widget::Find(widget.type);
    std::vector<layout::Span> supported;
    if (definition) {
      supported = definition->spans;
    } else {
      supported.push_back(layout::Span{2, 2});
    }
    std::optional<layout::Span> span =
        layout::BestSpanForSize(supported, widget.width, widget.height, metrics.pitch,
                                metrics.gap);
    if (!span) span = definition ? definition->default_span : layout::Span{2, 2};
    // 旧版物理矩形按旧 anchor/offset/size 解析后再换算成 DIP 左上角。
    const RECT old_rect = window::PlaceWidget(widget, *monitor);
    const double scale = ScaleOf(*monitor);
    const double left_dip = (old_rect.left - monitor->work.left) / scale;
    const double top_dip = (old_rect.top - monitor->work.top) / scale;
    const int preferred_column =
        static_cast<int>(std::lround((left_dip - metrics.origin_x) / metrics.pitch));
    const int preferred_row =
        static_cast<int>(std::lround((top_dip - metrics.origin_y) / metrics.pitch));
    std::vector<layout::Occupant>& screen_items = occupants[screen_id];
    std::optional<layout::Placement> placement =
        layout::NearestFit(metrics, screen_items, *span, preferred_column, preferred_row,
                           widget.id);
    if (!placement) {
      placement = layout::FirstFit(metrics, screen_items, *span, widget.id);
    }
    if (!placement) {
      widget.placement = "unplaced";
      widget.screen_id = screen_id;
      widget.region_id = "main";
      widget.span_columns = span->columns;
      widget.span_rows = span->rows;
      continue;
    }
    SetPlacement(&widget, screen_id, "main", *placement);
    layout::Occupant occupant;
    occupant.id = widget.id;
    occupant.placement = *placement;
    occupant.placed = true;
    screen_items.push_back(std::move(occupant));
  }
  config->schema_version = 3;
  config->needs_layout_migration = false;
  ++config->layout_revision;
  RefreshDerivedSizes(config, monitors);
  return true;
}

bool FirstFitFor(const config::AppConfig& config, const std::string& screen_id,
                 const std::string& region_id, const layout::Span& span,
                 const std::string& self, layout::Placement* placement, std::string* error) {
  layout::Metrics metrics;
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  if (!MetricsForScreen(config, screen_id, monitors, &metrics)) {
    if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
    return false;
  }
  const auto found = layout::FirstFit(metrics, OccupantsFor(config, screen_id, region_id), span,
                                      self);
  if (!found) {
    if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
    return false;
  }
  *placement = *found;
  return true;
}

void ReflowRegion(config::AppConfig* config, const std::string& screen_id,
                  const layout::Metrics& metrics) {
  if (!config || !metrics.valid) return;
  std::vector<layout::Occupant> occupied;
  std::vector<config::Widget*> displaced;
  // 先保留所有合法项，再处理越界项，避免前面的越界卡占掉后面的合法位置。
  for (auto& widget : config->widgets) {
    if (widget.placement != "placed" || widget.screen_id != screen_id) continue;
    const layout::Placement current{widget.grid_column, widget.grid_row, CurrentSpan(widget)};
    if (layout::CanPlace(metrics, occupied, widget.id, current)) {
      occupied.push_back({widget.id, current, true});
    } else {
      displaced.push_back(&widget);
    }
  }
  for (auto* widget : displaced) {
    const auto span = CurrentSpan(*widget);
    const auto target = layout::NearestFit(metrics, occupied, span,
                                           widget->grid_column, widget->grid_row, widget->id);
    if (!target) {
      widget->placement = "unplaced";
      continue;
    }
    SetPlacement(widget, screen_id, widget->region_id, *target);
    widget->has_collapse_bookmark = false;
    occupied.push_back({widget->id, *target, true});
  }
}

bool PreviewSpanPlacement(const config::AppConfig& config, const config::Widget& widget,
                          const layout::Span& span,
                          const std::vector<window::MonitorInfo>& monitors,
                          layout::Placement* placement, std::string* error) {
  layout::Metrics metrics;
  if (!MetricsForScreen(config, widget.screen_id, monitors, &metrics)) {
    if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
    return false;
  }
  // 右键改尺寸时先保留当前起点。空间冲突再按新尺寸查找最近的完整空位。
  const auto items = OccupantsFor(config, widget.screen_id, widget.region_id);
  const layout::Placement requested{widget.grid_column, widget.grid_row, span};
  if (layout::CanPlace(metrics, items, widget.id, requested)) {
    *placement = requested;
    return true;
  }
  const double center_x = metrics.work.x + metrics.origin_x +
      (widget.grid_column + span.columns * 0.5) * metrics.pitch - metrics.gap * 0.5;
  const double center_y = metrics.work.y + metrics.origin_y +
      (widget.grid_row + span.rows * 0.5) * metrics.pitch - metrics.gap * 0.5;
  const auto found = layout::NearestFitToCenter(metrics, items, span, center_x, center_y, widget.id);
  if (!found) {
    if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
    return false;
  }
  *placement = *found;
  return true;
}

}  // namespace dw::app::layout_service
