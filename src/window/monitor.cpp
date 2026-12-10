#include "window/monitor.h"

#include <shellscalingapi.h>
#include <algorithm>
#include <cmath>
#include <cwchar>

#include "common/strings.h"

namespace dw::window {
namespace {

BOOL CALLBACK MonitorCallback(HMONITOR monitor, HDC, LPRECT, LPARAM user_data) {
  auto* monitors = reinterpret_cast<std::vector<MonitorInfo>*>(user_data);
  MONITORINFOEXW info{};
  info.cbSize = sizeof(info);
  if (!GetMonitorInfoW(monitor, &info)) return TRUE;
  MonitorInfo entry;
  entry.handle = monitor;
  entry.bounds = info.rcMonitor;
  entry.work = info.rcWork;
  entry.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
  entry.device_name = info.szDevice;
  UINT dpi_x = 96;
  UINT dpi_y = 96;
  if (SUCCEEDED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y))) {
    entry.dpi = dpi_x;
  }
  monitors->push_back(entry);
  return TRUE;
}

double Scale(const MonitorInfo& monitor) { return static_cast<double>(monitor.dpi) / 96.0; }

}  // namespace

std::vector<MonitorInfo> EnumerateMonitors() {
  std::vector<MonitorInfo> monitors;
  EnumDisplayMonitors(nullptr, nullptr, MonitorCallback,
                      reinterpret_cast<LPARAM>(&monitors));
  for (size_t i = 0; i < monitors.size(); ++i) monitors[i].index = static_cast<int>(i);
  if (monitors.empty()) {
    MonitorInfo fallback;
    fallback.bounds = RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    fallback.work = fallback.bounds;
    fallback.primary = true;
    fallback.device_name = L"\\\\.\\DISPLAY1";
    monitors.push_back(fallback);
  }
  return monitors;
}

const MonitorInfo* ResolveMonitor(const std::string& selector,
                                  const std::vector<MonitorInfo>& monitors) {
  if (monitors.empty()) return nullptr;
  if (selector.empty() || IEqualsAscii(selector, "primary")) {
    for (const auto& monitor : monitors) {
      if (monitor.primary) return &monitor;
    }
    return &monitors.front();
  }
  int64_t index = 0;
  if (ParseInt64Strict(selector, &index) && index >= 0 &&
      index < static_cast<int64_t>(monitors.size())) {
    return &monitors[static_cast<size_t>(index)];
  }
  const std::wstring wide = Utf8ToUtf16(selector);
  for (const auto& monitor : monitors) {
    if (_wcsicmp(monitor.device_name.c_str(), wide.c_str()) == 0) return &monitor;
  }
  return nullptr;
}

const MonitorInfo* MonitorForRect(const RECT& rect, const std::vector<MonitorInfo>& monitors) {
  const MonitorInfo* best = nullptr;
  int64_t best_area = 0;
  for (const auto& monitor : monitors) {
    RECT intersection{};
    if (!IntersectRect(&intersection, &rect, &monitor.bounds)) continue;
    const int64_t area = static_cast<int64_t>(intersection.right - intersection.left) *
                         (intersection.bottom - intersection.top);
    if (area > best_area) {
      best_area = area;
      best = &monitor;
    }
  }
  return best;
}

RECT PlaceWidget(const config::Widget& widget, const MonitorInfo& monitor) {
  const double scale = Scale(monitor);
  const int width = std::max(1, static_cast<int>(std::lround(widget.width * scale)));
  const int height = std::max(1, static_cast<int>(std::lround(widget.height * scale)));
  const int offset_x = static_cast<int>(std::lround(widget.offset_x * scale));
  const int offset_y = static_cast<int>(std::lround(widget.offset_y * scale));
  const int work_width = monitor.work.right - monitor.work.left;
  const int work_height = monitor.work.bottom - monitor.work.top;
  int left = monitor.work.left;
  int top = monitor.work.top;
  switch (widget.anchor) {
    case config::Anchor::kTopLeft:
      break;
    case config::Anchor::kTopCenter:
      left += (work_width - width) / 2;
      break;
    case config::Anchor::kTopRight:
      left += work_width - width;
      break;
    case config::Anchor::kCenterLeft:
      top += (work_height - height) / 2;
      break;
    case config::Anchor::kCenter:
      left += (work_width - width) / 2;
      top += (work_height - height) / 2;
      break;
    case config::Anchor::kCenterRight:
      left += work_width - width;
      top += (work_height - height) / 2;
      break;
    case config::Anchor::kBottomLeft:
      top += work_height - height;
      break;
    case config::Anchor::kBottomCenter:
      left += (work_width - width) / 2;
      top += work_height - height;
      break;
    case config::Anchor::kBottomRight:
      left += work_width - width;
      top += work_height - height;
      break;
  }
  left += offset_x;
  top += offset_y;
  return RECT{left, top, left + width, top + height};
}

void PhysicalRectToDip(const RECT& rect, const MonitorInfo& monitor, double* x_dip,
                       double* y_dip) {
  *x_dip = static_cast<double>(rect.left) * 96.0 / monitor.dpi;
  *y_dip = static_cast<double>(rect.top) * 96.0 / monitor.dpi;
}

RECT DipToPhysicalRect(double x_dip, double y_dip, double width_dip, double height_dip,
                       const MonitorInfo& monitor) {
  const double scale = Scale(monitor);
  const int left = static_cast<int>(std::lround(x_dip * scale));
  const int top = static_cast<int>(std::lround(y_dip * scale));
  // 从两端分别取整，确保共用网格边的组件在分数 DPI 下仍共用同一个像素边。
  const int right = static_cast<int>(std::lround((x_dip + width_dip) * scale));
  const int bottom = static_cast<int>(std::lround((y_dip + height_dip) * scale));
  return RECT{left, top, std::max(left + 1, right), std::max(top + 1, bottom)};
}

RECT ClampRectToWorkArea(const RECT& rect, const RECT& work) {
  const int width = rect.right - rect.left;
  const int height = rect.bottom - rect.top;
  int left = rect.left;
  int top = rect.top;
  const int work_width = work.right - work.left;
  const int work_height = work.bottom - work.top;
  if (left + width > work.right) left = work.right - width;
  if (top + height > work.bottom) top = work.bottom - height;
  if (left < work.left) left = work.left;
  if (top < work.top) top = work.top;
  if (width >= work_width) left = work.left;
  if (height >= work_height) top = work.top;
  return RECT{left, top, left + width, top + height};
}

}  // namespace dw::window
