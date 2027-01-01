// 显示器枚举与工作区查询。主要接口为 EnumerateMonitors、ResolveMonitor、MonitorForRect。
#pragma once

#include <windows.h>

#include <string>
#include <vector>

#include "config/config.h"

namespace dw::window {

struct MonitorInfo {
  HMONITOR handle = nullptr;
  RECT bounds{};
  RECT work{};
  UINT dpi = 96;
  bool primary = false;
  int index = 0;
  std::wstring device_name;
};

std::vector<MonitorInfo> LayoutMonitors();
std::wstring DisplayLabel(const MonitorInfo& monitor);
std::vector<MonitorInfo> EnumerateMonitors();
const MonitorInfo* ResolveMonitor(const std::string& selector,
                                  const std::vector<MonitorInfo>& monitors);
const MonitorInfo* MonitorForRect(const RECT& rect, const std::vector<MonitorInfo>& monitors);

// Physical-pixel window rect for a DIP-sized widget anchored in a monitor's work
// area. Supports negative screen coordinates and per-monitor DPI.
RECT PlaceWidget(const config::Widget& widget, const MonitorInfo& monitor);

// DIP position of a physical window rect used by runtime-state persistence.
void PhysicalRectToDip(const RECT& rect, const MonitorInfo& monitor, double* x_dip,
                       double* y_dip);
RECT DipToPhysicalRect(double x_dip, double y_dip, double width_dip, double height_dip,
                       const MonitorInfo& monitor);

RECT ClampRectToWorkArea(const RECT& rect, const RECT& work);

}  // namespace dw::window
