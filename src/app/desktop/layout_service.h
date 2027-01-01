#pragma once

// 功能：宿主侧网格布局服务。把配置中的屏幕/区域/整数位置解析为真实显示器上的
// DIP 与物理窗口矩形，并负责旧布局迁移、占位检查与新组件首次适配。
// 线程：只在 UI 线程调用；读取不可变配置与显示器快照，不触碰渲染资源。

#include <windows.h>

#include <string>
#include <vector>

#include "config/config.h"
#include "layout/grid.h"
#include "window/monitor.h"

namespace dw::app::layout_service {



// 功能：稳定屏幕 ID。使用显示器设备名（如 \\.\DISPLAY1），不使用枚举索引。
std::string ScreenIdFor(const window::MonitorInfo& monitor);

// 功能：工作区换算为 DIP（支持负坐标与每屏 DPI）。
layout::WorkArea WorkAreaDip(const window::MonitorInfo& monitor);

// 功能：为新显示器生成默认区域：6x4 格，节距取宽高约束的较小值并居中。
bool DefaultRegion(const window::MonitorInfo& monitor, layout::Region* region);

// 功能：确保每个当前显示器都有屏幕区域；保留已存在区域和已断开屏幕记录。
// 桌面宿主设置一次全局逻辑尺寸比例，各显示器仍独立应用 DPI。
double WidgetScale();
void SetWidgetScale(double scale);
void EnsureScreens(config::AppConfig* config,
                   const std::vector<window::MonitorInfo>& monitors);

const window::MonitorInfo* MonitorForScreen(const config::AppConfig& config,
                                            const std::string& screen_id,
                                            const std::vector<window::MonitorInfo>& monitors);

// 功能：解析某屏幕的有效网格；屏幕已断开时返回 false。
bool MetricsForScreen(const config::AppConfig& config, const std::string& screen_id,
                      const std::vector<window::MonitorInfo>& monitors,
                      layout::Metrics* metrics);

// 功能：屏幕与区域内的已放置占位（包含隐藏但已放置的组件）。
std::vector<layout::Occupant> OccupantsFor(const config::AppConfig& config,
                                           const std::string& screen_id,
                                           const std::string& region_id);

// 功能：组件在 DIP 中的目标矩形；未放置、屏幕断开或越界返回 false。
bool WidgetRectDip(const config::AppConfig& config, const config::Widget& widget,
                   const std::vector<window::MonitorInfo>& monitors, layout::RectD* rect);
// 功能：按当前跨度生成窗口、绘制、吸附与占位共用的矩形。
layout::RectD WidgetVisualRect(const layout::Metrics& metrics,
                               const layout::Placement& placement);

// 功能：组件在物理像素中的窗口矩形。
bool WidgetWindowRect(const config::AppConfig& config, const config::Widget& widget,
                      const std::vector<window::MonitorInfo>& monitors, RECT* rect);

// 功能：为全部已放置组件刷新派生尺寸；显示器/区域变化后调用。
void RefreshDerivedSizes(config::AppConfig* config,
                         const std::vector<window::MonitorInfo>& monitors);

// 功能：把组件放到指定屏幕/区域/位置。派生尺寸由 RefreshDerivedSizes 更新。
void SetPlacement(config::Widget* widget, const std::string& screen_id,
                  const std::string& region_id, const layout::Placement& placement);

// 功能：旧版 anchor/offset/size 布局迁移。幂等：已迁移配置直接返回。
// 顺序：原位置最近格 → 最近空位 → 未放置；不丢失内容 ID。
bool MigrateLayout(config::AppConfig* config,
                   const std::vector<window::MonitorInfo>& monitors, std::string* error);

// 功能：为类型在指定屏幕首次适配。无空间返回 false 并写入原因。
bool FirstFitFor(const config::AppConfig& config, const std::string& screen_id,
                 const std::string& region_id, const layout::Span& span,
                 const std::string& self, layout::Placement* placement, std::string* error);

// 功能：请求的跨度是否能在该组件当前位置附近合法放置；用于尺寸切换预览。
// 功能：显式修改网格时保留仍合法的组件，将越界项放入最近空位。
void ReflowRegion(config::AppConfig* config, const std::string& screen_id,
                  const layout::Metrics& metrics);

bool PreviewSpanPlacement(const config::AppConfig& config, const config::Widget& widget,
                          const layout::Span& span,
                          const std::vector<window::MonitorInfo>& monitors,
                          layout::Placement* placement, std::string* error);

}  // namespace dw::app::layout_service
