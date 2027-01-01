// 桌面组件窗口、渲染调度与输入转发。主要接口为 Create、Destroy、SetRect。
// 窗口和控件由创建线程管理，宿主传入的服务在窗口存续期间保持有效。
#pragma once

#include <windows.h>
#include "window/drop_outline.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "calendar/calendar_model.h"

#include "config/config.h"
#include "config/settings.h"
#include "data/data.h"
#include "gfx/render_device.h"
#include "gfx/surface.h"
#include "gfx/wallpaper.h"
#include "scene/scene.h"
#include "ui/accessibility.h"
#include "window/monitor.h"
#include "widget/widget_ui.h"

namespace dw::window {

class WidgetWindow;

struct WindowCallbacks {
  std::function<RECT(const RECT&,bool)> preview;
  std::function<void(WidgetWindow*, const RECT&)> on_moved;
  std::function<void(WidgetWindow*, const std::string& action)> on_action;
  std::function<void(WidgetWindow*, long hresult)> on_surface_error;
  std::function<void(WidgetWindow*, POINT)> on_context_menu;
  std::function<void(WidgetWindow*, uint32_t type, double x_dip, double y_dip)>
      on_pointer_event;
  // Returns true when a content control consumed the click; the window then
  // does not start a drag.
  std::function<bool(WidgetWindow*, double x_dip, double y_dip)> on_hit_test;
  // 功能：编辑模式下方向键按格移动（dx/dy 为 ±1）；不自由移动像素。
  std::function<void(WidgetWindow*, int dx, int dy)> on_nudge;
};

class WidgetWindow : private ui::AccessibleHost {
 public:
  WidgetWindow();
  ~WidgetWindow();
  WidgetWindow(const WidgetWindow&) = delete;
  WidgetWindow& operator=(const WidgetWindow&) = delete;

  bool Create(gfx::RenderDevice* device, const config::Widget& widget,
              const config::Theme& theme, const RECT& rect, UINT dpi,
              const WindowCallbacks& callbacks, std::string* error,
              bool initially_visible = true);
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
  using SceneProvider = std::function<scene::Scene(std::vector<widget::HitRegion>*, int64_t*)>;
  void SetSceneProvider(SceneProvider provider);
  // 功能：从上次成功显示的场景命中区取动作，坐标为客户区 DIP。
  std::string SceneActionAt(double x, double y) const;
  void FocusControls();

  // 功能：为带时钟绑定的模板设置按需刷新周期；0 表示使用组件默认截止时间。
  void SetSceneRefreshInterval(int64_t interval_ms) { scene_refresh_ms_ = interval_ms; }
  // Applies an already-validated widget/theme update without recreating the
  // window or its surface. Layer/input backend changes require recreation and
  // are handled by the host.
  void ApplyWidget(const config::Widget& widget, const config::Theme& theme);
  void SetWallpaper(gfx::WallpaperBackdrop* wallpaper) { wallpaper_ = wallpaper; }
  // 全局材质默认值；不覆盖液态玻璃组件自己的 mode 开关。
  void SetGlobalGlass(const config::GlassPreferences& preferences);
  void SetAttentionAway(bool away) {
    if (away == attention_away_) return;
    attention_away_ = away;
    RefreshFocusStyle();
  }
  bool light_mode()const { return light_mode_; }
  void SetLightMode(bool enabled) {
    if (light_mode_ == enabled) return;
    light_mode_ = enabled;
    RequestRender(0);
  }
  void SetVisible(bool visible);
  bool visible() const;
  // 功能：会话锁定期间停止持续绘制；期限事件仍由宿主计时器按绝对时间处理。
  void SetSessionLocked(bool locked) { session_locked_ = locked; }
  void RequestRender(int64_t delay_ms = 0);
  void RenderNow(bool wallpaper_only=false);
  void RequestWallpaperFrame();
  bool UsesWallpaper() const;
  void SetEditMode(bool edit_mode);
  bool edit_mode() const { return edit_mode_; }
  // 原位文本编辑期间禁用拖动手势；文本宿主仍是本窗口的子窗口。
  // 设置原位输入宿主的子窗口，并在窗口尺寸/DPI 变化时重新铺满客户区。
  void SetInlineHost(HWND host);
  void LayoutInlineHost();

  static gfx::WallpaperBackdrop::GlassParams GlassSettings(
      const config::Widget& widget,
      const config::GlassPreferences* global = nullptr);
  HWND hwnd() const { return hwnd_; }
  UINT render_dpi() const { return dpi_; }
  void NextMonitorPage(){++widget_.monitor_page; RequestRender(0);}
  void SetRuntimeSettings(const std::string& json){ widget_.settings_json=json; RequestRender(0); }
  const config::Widget& config() const { return widget_; }
  const config::Theme& theme() const { return theme_; }
  RECT window_rect() const;
  uint64_t present_count() const;
  uint64_t frame_count() const;
  const char* backend_name() const;
  bool uses_composition() const;
  bool last_draw_ok() const;
  long last_hresult() const;
  // 功能：玻璃材质最后一次实际绘制结果。false 表示已回退普通壁纸或尚未绘制，
  // 前景状态文字必须读取该值，不能按 mode 猜测 GPU 成功。
  bool glass_material_ok() const { return glass_material_ok_; }
  const std::string& glass_material_error() const { return glass_material_error_; }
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
  void UpdateWindowShape();
  void UpdateGlassSettings();
  RECT DragRect(POINT cursor) const;
  void MoveDrag(POINT cursor);
  void ReleaseDrag(POINT cursor);
  void EndDrag(bool restore);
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
  SceneProvider scene_provider_;
  // 功能：将最近一次呈现的命中区暴露给键盘与 MSAA。
  int AccessibleChildCount() const override;
  bool AccessibleChild(int index, ui::AccessibleNode* node) const override;
  bool AccessibleHitTest(float x, float y, int* action_id) const override;
  void AccessibleInvoke(int action_id) override;
  void AccessibleFocus(int action_id) override;
  std::wstring AccessibleWindowName() const override;
  HWND AccessibleHwnd() const override { return hwnd_; }
  bool game_keyboard_=false;
  std::string focused_action_;
  // 仅持有滑块手势的几何副本，刷新场景时不引用旧命中列表。
  widget::HitRegion slider_{};
  ULONGLONG slider_tick_ = 0;
  void UpdateSlider(double x, bool final);
  std::string pressed_action_;
  void SetTodoHover(std::string action);
  std::string todo_hover_;

  std::vector<widget::HitRegion> scene_hits_;
  int64_t scene_refresh_ms_ = 0;
  std::string plugin_status_ = "starting";
  uint64_t plugin_generation_ = 0;
  UINT dpi_ = 96;
  UINT width_px_ = 1;
  UINT height_px_ = 1;
  bool desktop_attached_ = false;
  bool layered_backend_ = false;
  bool edit_mode_ = false;
  bool session_locked_ = false;
  bool dragging_ = false;
  bool desktop_mouse_drag_ = false;
  bool desktop_release_polled_ = false;
  HWND drag_foreground_ = nullptr;
  bool render_posted_ = false;
  bool wallpaper_only_ = false;
  bool cached_glass_ = false;
  bool foreground_ready_ = false;
  scene::Scene foreground_;
  std::string_view EffectiveMaterial(bool mono) const;
  bool rendering_ = false;
  bool destroying_ = false;
  bool last_ok_ = true;
  config::GlassPreferences global_glass_;
  gfx::WallpaperBackdrop::GlassParams glass_params_;
  bool plain_glass_ = false;
  bool glass_logged_ = false;
  bool glass_material_ok_ = false;
  std::string_view CardStyle() const;
  bool Monochrome() const;
  void RefreshFocusStyle();
  bool presented_mono_ = false;
  bool attention_away_ = false;
  bool pointer_inside_ = false;
  bool light_mode_ = false;
  std::string glass_material_error_;
  POINT drag_start_cursor_{};
  RECT drag_start_rect_{};
  RECT drag_preview_rect_{};
  DropOutline outline_;
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> window_shape_;
  bool dragging_started_ = false;
  bool drag_frame_pending_ = false;
  ULONGLONG drag_frame_tick_ = 0;
  UINT32 touch_id_ = 0;
  UINT_PTR timer_id_ = 1;
  uint64_t render_failures_ = 0;
};

}  // namespace dw::window
