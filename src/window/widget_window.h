#pragma once

#include <windows.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "calendar/calendar_model.h"

#include "config/config.h"
#include "data/data.h"
#include "gfx/render_device.h"
#include "gfx/surface.h"
#include "scene/scene.h"
#include "window/monitor.h"

namespace dw::gfx {
class WallpaperBackdrop;
}

namespace dw::window {

class WidgetWindow;

struct WindowCallbacks {
  std::function<void(WidgetWindow*, const RECT&)> on_moved;
  std::function<void(WidgetWindow*, const std::string& action)> on_action;
  std::function<void(WidgetWindow*, long hresult)> on_surface_error;
  std::function<void(WidgetWindow*)> on_context_menu;
  std::function<void(WidgetWindow*, uint32_t type, double x_dip, double y_dip)>
      on_pointer_event;
  // Returns true when a content control consumed the click; the window then
  // does not start a drag.
  std::function<bool(WidgetWindow*, double x_dip, double y_dip)> on_hit_test;
  // 功能：拖动中的网格预览。返回吸附后的物理矩形；valid 表示该格可提交。
  // 宿主只在松开时提交，预览本身不写配置。
  std::function<RECT(WidgetWindow*, const RECT& proposed, bool* valid)> on_drag_preview;
  // 功能：编辑模式下方向键按格移动（dx/dy 为 ±1）；不自由移动像素。
  std::function<void(WidgetWindow*, int dx, int dy)> on_nudge;
};

class WidgetWindow {
 public:
  WidgetWindow();
  ~WidgetWindow();
  WidgetWindow(const WidgetWindow&) = delete;
  WidgetWindow& operator=(const WidgetWindow&) = delete;

  bool Create(gfx::RenderDevice* device, const config::Widget& widget,
              const config::Theme& theme, const RECT& rect, UINT dpi,
              const WindowCallbacks& callbacks, std::string* error);
  void Destroy();

  void SetRect(const RECT& rect, UINT dpi, bool render);
  void SetTopmost(bool topmost);
  bool AttachToDesktop(HWND parent);
  void DetachFromDesktop();
  // DesktopLayer 完成 style/坐标转换后同步组件状态，避免 SetRect 使用错误的
  // 屏幕坐标。
  void MarkDesktopAttached(HWND parent) {
    desktop_attached_ = true;
    desktop_parent_ = parent;
  }
  void MarkDesktopDetached() {
    desktop_attached_ = false;
    desktop_parent_ = nullptr;
  }

  void SetData(std::shared_ptr<const data::Snapshot> snapshot);
  void SetPluginScene(std::shared_ptr<const scene::Scene> scene_value, std::string status,
                      uint64_t generation);
  void SetPluginStatus(const std::string& status);
  void SetSceneProvider(std::function<scene::Scene()> provider);
  // 功能：为带时钟绑定的模板设置按需刷新周期；0 表示使用组件默认截止时间。
  void SetSceneRefreshInterval(int64_t interval_ms) { scene_refresh_ms_ = interval_ms; }
  // Applies an already-validated widget/theme update without recreating the
  // window or its surface. Layer/input backend changes require recreation and
  // are handled by the host.
  void ApplyWidget(const config::Widget& widget, const config::Theme& theme);
  void SetWallpaper(gfx::WallpaperBackdrop* wallpaper) { wallpaper_ = wallpaper; }
  void SetVisible(bool visible);
  bool visible() const;
  // 功能：会话锁定期间停止持续绘制；期限事件仍由宿主计时器按绝对时间处理。
  void SetSessionLocked(bool locked) { session_locked_ = locked; }
  void RequestRender(int64_t delay_ms = 0);
  void RenderNow();
  void SetEditMode(bool edit_mode);
  bool edit_mode() const { return edit_mode_; }
  // 原位文本编辑期间禁用拖动手势；文本宿主仍是本窗口的子窗口。
  void SetInlineEditing(bool editing) { inline_editing_ = editing; }
  bool inline_editing() const { return inline_editing_; }
  // 设置原位输入宿主的子窗口，并在窗口尺寸/DPI 变化时重新铺满客户区。
  void SetInlineHost(HWND host);
  void LayoutInlineHost();

  HWND hwnd() const { return hwnd_; }
  const config::Widget& config() const { return widget_; }
  const config::Theme& theme() const { return theme_; }
  RECT window_rect() const;
  uint64_t present_count() const;
  uint64_t frame_count() const;
  const char* backend_name() const;
  bool uses_composition() const;
  bool last_draw_ok() const;
  long last_hresult() const;
  bool CaptureBgra(std::vector<uint8_t>* pixels, UINT* width, UINT* height,
                   std::string* error) const;
  // 功能：重建当前场景并在 Present 前读取像素，避免 flip 交换链回读空后缓冲。
  bool CaptureSceneBgra(std::vector<uint8_t>* pixels, UINT* width, UINT* height,
                        std::string* error);
  bool IsOnDesktopLayer() const { return desktop_attached_; }
  const std::string& plugin_status() const { return plugin_status_; }

  static void RegisterWindowClasses();

 private:
  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  LRESULT HandleMessage(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);

  bool CreateSurface(std::string* error);
  bool RecreateSurface(std::string* error);
  void ScheduleTimer(int64_t delay_ms);
  void SaveMovedRect();
  void SendPluginEvent(uint32_t type, double x_dip, double y_dip);
  double DpiScale() const { return static_cast<double>(dpi_) / 96.0; }

  gfx::RenderDevice* device_ = nullptr;
  gfx::WallpaperBackdrop* wallpaper_ = nullptr;
  HWND hwnd_ = nullptr;
  config::Widget widget_;
  config::Theme theme_;
  WindowCallbacks callbacks_;
  std::unique_ptr<gfx::Surface> surface_;
  HWND parent_before_desktop_ = nullptr;
  HWND desktop_parent_ = nullptr;
  HWND inline_host_ = nullptr;
  std::shared_ptr<const data::Snapshot> data_;
  std::shared_ptr<const scene::Scene> plugin_scene_;
  std::function<scene::Scene()> scene_provider_;
  int64_t scene_refresh_ms_ = 0;
  std::string plugin_status_ = "starting";
  uint64_t plugin_generation_ = 0;
  UINT dpi_ = 96;
  UINT width_px_ = 1;
  UINT height_px_ = 1;
  bool desktop_attached_ = false;
  bool layered_backend_ = false;
  bool edit_mode_ = false;
  bool inline_editing_ = false;
  bool session_locked_ = false;
  bool dragging_ = false;
  bool render_posted_ = false;
  bool rendering_ = false;
  bool destroying_ = false;
  bool last_ok_ = true;
  bool glass_logged_ = false;
  POINT drag_start_cursor_{};
  RECT drag_start_rect_{};
  RECT drag_preview_rect_{};
  bool drag_preview_valid_ = true;
  bool dragging_started_ = false;
  UINT_PTR timer_id_ = 1;
  uint64_t render_failures_ = 0;
};

}  // namespace dw::window
