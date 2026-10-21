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

  void SetData(std::shared_ptr<const data::Snapshot> snapshot);
  void SetPluginScene(std::shared_ptr<const scene::Scene> scene_value, std::string status,
                      uint64_t generation);
  void SetPluginStatus(const std::string& status);
  void SetSceneProvider(std::function<scene::Scene()> provider);
  // Applies an already-validated widget/theme update without recreating the
  // window or its surface. Layer/input backend changes require recreation and
  // are handled by the host.
  void ApplyWidget(const config::Widget& widget, const config::Theme& theme);
  void SetVisible(bool visible);
  bool visible() const;
  void RequestRender(int64_t delay_ms = 0);
  void RenderNow();
  void SetEditMode(bool edit_mode);
  bool edit_mode() const { return edit_mode_; }
  void ToggleClickThroughForTesting(bool enabled);
  void SetClickThrough(bool enabled);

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
  bool IsOnDesktopLayer() const { return desktop_attached_; }
  bool click_through() const { return click_through_; }
  const std::string& plugin_status() const { return plugin_status_; }

  static void RegisterWindowClasses();

 private:
  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  static LRESULT CALLBACK ProxyProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  LRESULT HandleMessage(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  LRESULT HandleProxy(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);

  bool CreateSurface(std::string* error);
  bool RecreateSurface(std::string* error);
  void CreateInputProxies();
  void UpdateInputProxies();
  void DestroyInputProxies();
  void ApplyInputStyle();
  void ScheduleTimer(int64_t delay_ms);
  void SaveMovedRect();
  void SendPluginEvent(uint32_t type, double x_dip, double y_dip);
  double DpiScale() const { return static_cast<double>(dpi_) / 96.0; }

  gfx::RenderDevice* device_ = nullptr;
  HWND hwnd_ = nullptr;
  config::Widget widget_;
  config::Theme theme_;
  WindowCallbacks callbacks_;
  std::unique_ptr<gfx::Surface> surface_;
  HWND parent_before_desktop_ = nullptr;
  HWND desktop_parent_ = nullptr;
  std::vector<HWND> proxies_;
  std::shared_ptr<const data::Snapshot> data_;
  std::shared_ptr<const scene::Scene> plugin_scene_;
  std::function<scene::Scene()> scene_provider_;
  std::string plugin_status_ = "starting";
  uint64_t plugin_generation_ = 0;
  UINT dpi_ = 96;
  UINT width_px_ = 1;
  UINT height_px_ = 1;
  bool click_through_ = false;
  bool desktop_attached_ = false;
  bool edit_mode_ = false;
  bool dragging_ = false;
  bool render_posted_ = false;
  bool rendering_ = false;
  bool destroying_ = false;
  bool last_ok_ = true;
  POINT drag_start_cursor_{};
  RECT drag_start_rect_{};
  UINT_PTR timer_id_ = 1;
  uint64_t render_failures_ = 0;
};

}  // namespace dw::window
