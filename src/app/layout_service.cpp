#include "app/layout_service.h"

#include <algorithm>
#include <cmath>
#include <map>

#include "common/strings.h"
#include "i18n/localization.h"
#include "widget/registry.h"

namespace dw::app::layout_service {
namespace {

double ScaleOf(const window::MonitorInfo& monitor) {
  return std::max(0.5, static_cast<double>(monitor.dpi) / 96.0);
}

layout::Span CurrentSpan(const config::Widget& widget) {
  return layout::Span{std::clamp(widget.span_columns, 1, 16),
                      std::clamp(widget.span_rows, 1, 16)};
}

}  // namespace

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
  return work;
}

bool DefaultRegion(const window::MonitorInfo& monitor, layout::Region* region) {
  if (!region) return false;
  const layout::WorkArea work = WorkAreaDip(monitor);
  if (work.width < 200.0 || work.height < 200.0) return false;
  layout::Region candidate;
  candidate.columns = 6;
  candidate.rows = 4;
  candidate.gap = 12.0;
  // 六列四行且保持方格：节距受宽度和高度共同约束。
  double pitch = std::min(work.width * 0.13, work.height * 0.16);
  pitch = std::max(96.0, pitch);
  pitch = std::min(pitch, std::min(work.width, work.height) / 2.0);
  candidate.pitch = pitch / work.width;
  const double used_width = candidate.columns * pitch;
  const double used_height = candidate.rows * pitch;
  candidate.origin_x = std::clamp((work.width - used_width) / 2.0 / work.width, 0.0, 0.9);
  candidate.origin_y = std::clamp((work.height - used_height) / 2.0 / work.height, 0.0, 0.9);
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
      continue;
    }
    layout::Region region;
    if (!DefaultRegion(monitor, &region)) continue;
    config::ScreenLayout screen;
    screen.id = id;
    screen.monitor = id;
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
  const window::MonitorInfo* monitor = MonitorForScreen(config, screen_id, monitors);
  if (!monitor) return false;
  const config::ScreenLayout* screen = config.FindScreen(screen_id);
  layout::Region region;
  if (screen) {
    region = screen->region;
  } else if (!DefaultRegion(*monitor, &region)) {
    return false;
  }
  *metrics = layout::ComputeMetrics(region, WorkAreaDip(*monitor));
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
  *rect = layout::CellRect(metrics, placement);
  return rect->width > 0.0 && rect->height > 0.0;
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
  config->schema_version = 2;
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

bool PreviewSpanPlacement(const config::AppConfig& config, const config::Widget& widget,
                          const layout::Span& span,
                          const std::vector<window::MonitorInfo>& monitors,
                          layout::Placement* placement, std::string* error) {
  layout::Metrics metrics;
  if (!MetricsForScreen(config, widget.screen_id, monitors, &metrics)) {
    if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
    return false;
  }
  const auto found = layout::NearestFit(metrics,
                                       OccupantsFor(config, widget.screen_id, widget.region_id),
                                       span, widget.grid_column, widget.grid_row, widget.id);
  if (!found) {
    if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
    return false;
  }
  *placement = *found;
  return true;
}

}  // namespace dw::app::layout_service
