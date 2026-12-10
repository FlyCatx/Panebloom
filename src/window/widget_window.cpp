#include "window/widget_window.h"

#include <d2d1.h>
#include <d2d1_1.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <mutex>

#include "app/scene_builder.h"
#include "widget/widget_ui.h"
#include "common/log.h"
#include "common/strings.h"
#include "runtime/activity_policy.h"
#include "ui/geometry.h"

namespace dw::window {
namespace {

constexpr wchar_t kWindowClass[] = L"DesktopWidget.WidgetWindow";
constexpr UINT kRenderTimerId = 1;
constexpr UINT kRenderMessage = WM_APP + 41;
constexpr UINT kDragCancelTimerId = 2;
constexpr UINT kDragRenderTimerId = 3;
constexpr UINT kDragRenderIntervalMs = 33;

std::once_flag g_register_once;

bool IsDeviceLost(long hresult) {
  return hresult == static_cast<long>(DXGI_ERROR_DEVICE_REMOVED) ||
         hresult == static_cast<long>(DXGI_ERROR_DEVICE_RESET);
}

}  // namespace

WidgetWindow::WidgetWindow() = default;

WidgetWindow::~WidgetWindow() { Destroy(); }

void WidgetWindow::RegisterWindowClasses() {
  std::call_once(g_register_once, [] {
    WNDCLASSEXW widget_class{};
    widget_class.cbSize = sizeof(widget_class);
    widget_class.style = 0;
    widget_class.lpfnWndProc = WindowProc;
    widget_class.hInstance = GetModuleHandleW(nullptr);
    widget_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    widget_class.hbrBackground = nullptr;
    widget_class.lpszClassName = kWindowClass;
    RegisterClassExW(&widget_class);
  });
}

bool WidgetWindow::Create(gfx::RenderDevice* device, const config::Widget& widget,
                          const config::Theme& theme, const RECT& rect, UINT dpi,
                          const WindowCallbacks& callbacks, std::string* error,
                          bool initially_visible) {
  if (!device) {
    if (error) *error = "null render device";
    return false;
  }
  RegisterWindowClasses();
  device_ = device;
  widget_ = widget;
  theme_ = theme;
  callbacks_ = callbacks;
  UpdateGlassSettings();
  if (widget_.type != config::WidgetType::kPlugin) plugin_status_ = "n/a";
  dpi_ = std::max<UINT>(48, dpi);
  width_px_ = static_cast<UINT>(std::max<LONG>(1, rect.right - rect.left));
  height_px_ = static_cast<UINT>(std::max<LONG>(1, rect.bottom - rect.top));
  // 便签使用 layered 预乘 alpha 后端，使原位输入子宿主能稳定合成在内容之上；
  // 其余组件使用 DirectComposition。两种后端都支持圆角 alpha 和形状命中。
  // 整组件点击穿透已取消，圆角之外的形状命中由 WM_NCHITTEST 处理。
  layered_backend_ = false;
  DWORD ex_style = WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP;
  if (widget_.no_activate && !edit_mode_) ex_style |= WS_EX_NOACTIVATE;
  hwnd_ = CreateWindowExW(ex_style, kWindowClass, L"", WS_POPUP, rect.left, rect.top,
                          static_cast<int>(width_px_), static_cast<int>(height_px_), nullptr,
                          nullptr, GetModuleHandleW(nullptr), this);
  if (!hwnd_) {
    if (error) *error = "CreateWindowExW failed: " + Win32ErrorText(GetLastError());
    return false;
  }
  if (!CreateSurface(error)) {
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
    return false;
  }
  UpdateWindowShape();
  if (initially_visible) ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
  if (widget_.topmost && widget_.layer == config::LayerMode::kOverlay) {
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  }
  if (initially_visible) RequestRender(0);
  LogInfo("window.created",
          {{"widget", widget_.id},
           {"backend", layered_backend_ ? "layered" : "directcomposition"},
           {"width", std::to_string(width_px_)},
           {"height", std::to_string(height_px_)},
           {"dpi", std::to_string(dpi_)}});
  return true;
}

bool WidgetWindow::CreateSurface(std::string* error) {
  return device_->CreateSurface(hwnd_, !layered_backend_, width_px_, height_px_,
                                static_cast<float>(dpi_), &surface_, error);
}

bool WidgetWindow::RecreateSurface(std::string* error) {
  surface_.reset();
  return CreateSurface(error);
}

void WidgetWindow::Destroy() {
  if (destroying_) return;
  destroying_ = true;
  if (hwnd_) {
    KillTimer(hwnd_, kRenderTimerId);
  }
  surface_.reset();
  if (hwnd_) {
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
  }
}

void WidgetWindow::SetInlineHost(HWND host) {
  inline_host_ = host;
  LayoutInlineHost();
}

void WidgetWindow::LayoutInlineHost() {
  if (!hwnd_ || !IsWindow(inline_host_)) return;
  RECT rect{};
  if (!GetWindowRect(hwnd_, &rect)) return;
  const int width = std::max(1, static_cast<int>(rect.right - rect.left));
  const int height = std::max(1, static_cast<int>(rect.bottom - rect.top));
  const bool topmost = (GetWindowLongPtrW(hwnd_, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
  SetWindowPos(inline_host_, topmost ? HWND_TOPMOST : HWND_TOP, rect.left, rect.top, width,
               height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
  SendMessageW(inline_host_, WM_SIZE, SIZE_RESTORED, MAKELPARAM(width, height));
  SendMessageW(inline_host_, WM_APP + 42, 0, 0);
  InvalidateRect(inline_host_, nullptr, TRUE);
}

void WidgetWindow::SetRect(const RECT& rect, UINT dpi, bool render) {
  if (!hwnd_) return;
  const UINT old_width = width_px_;
  const UINT old_height = height_px_;
  const UINT old_dpi = dpi_;
  dpi_ = std::max<UINT>(48, dpi);
  width_px_ = static_cast<UINT>(std::max<LONG>(1, rect.right - rect.left));
  height_px_ = static_cast<UINT>(std::max<LONG>(1, rect.bottom - rect.top));
  int left = rect.left;
  int top = rect.top;
  if (desktop_attached_ && desktop_parent_) {
    POINT point{rect.left, rect.top};
    ScreenToClient(desktop_parent_, &point);
    left = point.x;
    top = point.y;
  }
  SetWindowPos(hwnd_, nullptr, left, top, static_cast<int>(width_px_),
               static_cast<int>(height_px_), SWP_NOZORDER | SWP_NOACTIVATE);
  if (surface_ && (width_px_ != old_width || height_px_ != old_height || dpi_ != old_dpi)) {
    UpdateWindowShape();
    std::string error;
    if (!surface_->Resize(width_px_, height_px_, static_cast<float>(dpi_), &error)) {
      LogWarn("window.resize.failed", {{"widget", widget_.id}, {"error", error}});
      if (callbacks_.on_surface_error) callbacks_.on_surface_error(this, surface_->last_hresult());
    }
  }
  if (render) RequestRender(0);
}

void WidgetWindow::SetTopmost(bool topmost) {
  if (!hwnd_ || desktop_attached_) return;
  SetWindowPos(hwnd_, topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

bool WidgetWindow::AttachToDesktop(HWND parent) {
  if (!hwnd_ || !parent) return false;
  if (desktop_attached_) return true;
  parent_before_desktop_ = GetParent(hwnd_);
  if (!SetParent(hwnd_, parent)) return false;
  desktop_attached_ = true;
  desktop_parent_ = parent;
  SetWindowPos(hwnd_, HWND_BOTTOM, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  LogInfo("window.desktop.attached", {{"widget", widget_.id}});
  return true;
}

void WidgetWindow::DetachFromDesktop() {
  if (!hwnd_ || !desktop_attached_) return;
  SetParent(hwnd_, nullptr);
  desktop_attached_ = false;
  desktop_parent_ = nullptr;
  if (widget_.topmost) SetTopmost(true);
  LogInfo("window.desktop.detached", {{"widget", widget_.id}});
}

void WidgetWindow::SetData(std::shared_ptr<const data::Snapshot> snapshot) {
  data_ = std::move(snapshot);
  RequestRender(0);
}

void WidgetWindow::SetPluginScene(std::shared_ptr<const scene::Scene> scene_value,
                                  std::string status, uint64_t generation) {
  if (generation != 0 && generation < plugin_generation_) return;
  plugin_generation_ = generation;
  plugin_scene_ = std::move(scene_value);
  plugin_status_ = std::move(status);
  RequestRender(0);
}

void WidgetWindow::SetPluginStatus(const std::string& status) {
  plugin_status_ = status;
  if (!plugin_scene_) RequestRender(0);
}

void WidgetWindow::SetSceneProvider(SceneProvider provider) {
  scene_provider_ = std::move(provider);
  RequestRender(0);
}

std::string WidgetWindow::SceneActionAt(double x, double y) const {
  for (auto it = scene_hits_.rbegin(); it != scene_hits_.rend(); ++it) {
    if (x >= it->x && x < it->x + it->width && y >= it->y && y < it->y + it->height) {
      return it->action;
    }
  }
  return {};
}

void WidgetWindow::ApplyWidget(const config::Widget& widget, const config::Theme& theme) {
  if (!hwnd_) return;
  const bool material_changed = widget_.type != widget.type ||
                                widget_.settings_json != widget.settings_json;
  const bool shape_changed = widget_.panel != widget.panel ||
                             theme_.corner_radius != theme.corner_radius;
  widget_ = widget;
  theme_ = theme;
  if (shape_changed) UpdateWindowShape();
  if (material_changed) UpdateGlassSettings();
  RequestRender(0);
}

void WidgetWindow::SetVisible(bool visible) {
  if (!hwnd_) return;
  if (((GetWindowLongPtrW(hwnd_, GWL_STYLE) & WS_VISIBLE) != 0) == visible) return;
  if (!visible && dragging_) EndDrag(true);
  ShowWindow(hwnd_, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
  if (visible) RequestRender(0);
}

bool WidgetWindow::visible() const {
  return hwnd_ && IsWindowVisible(hwnd_);
}

void WidgetWindow::RequestRender(int64_t delay_ms) {
  if (!hwnd_ || destroying_) return;
  ScheduleTimer(delay_ms);
}

void WidgetWindow::ScheduleTimer(int64_t delay_ms) {
  KillTimer(hwnd_, kRenderTimerId);
  if (delay_ms <= 0) {
    if (!render_posted_) {
      render_posted_ = true;
      PostMessageW(hwnd_, kRenderMessage, 0, 0);
    }
    return;
  }
  const UINT delay = static_cast<UINT>(std::min<int64_t>(delay_ms, 60000));
  SetTimer(hwnd_, kRenderTimerId, delay, nullptr);
}

void WidgetWindow::RenderNow() {
  if (!hwnd_ || !surface_ || destroying_ || rendering_) return;
  if (width_px_ == 0 || height_px_ == 0) return;
  // 隐藏、最小化、锁屏或监视器离线时不持续绘制；期限事件由 App 计时器单独推进。
  runtime::ActivityInputs activity;
  activity.window_visible = IsWindowVisible(hwnd_) != FALSE;
  activity.window_minimized = IsIconic(hwnd_) != FALSE;
  activity.session_locked = session_locked_;
  activity.monitor_online = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONULL) != nullptr;
  activity.stack_page_current = true;
  if (!runtime::Evaluate(activity).render) return;
  if (dragging_started_) {
    // 位移随指针即时生效，材质仅从最新位置采样。
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG elapsed = now - drag_rendered_at_;
    if (elapsed < kDragRenderIntervalMs) {
      if (!drag_render_pending_) {
        drag_render_pending_ = SetTimer(hwnd_, kDragRenderTimerId,
            kDragRenderIntervalMs - static_cast<UINT>(elapsed), nullptr) != 0;
      }
      return;
    }
    if (drag_render_pending_) {
      KillTimer(hwnd_, kDragRenderTimerId);
      drag_render_pending_ = false;
    }
    drag_rendered_at_ = now;
  }
  rendering_ = true;
  try {
    scene::Scene built;
    std::vector<widget::HitRegion> hits;
    if (scene_provider_) {
      built = scene_provider_(&hits);
    } else {
      app::SceneContext context;
      context.widget = &widget_;
      context.theme = &theme_;
      context.data_snapshot = data_.get();
      context.plugin_scene = plugin_scene_.get();
      context.plugin_status = plugin_status_;
      context.now_unix_ms = NowUnixMs();
      built = app::BuildWidgetScene(context);
    }
    if (edit_mode_) {
      const scene::Color accent{theme_.accent.r, theme_.accent.g, theme_.accent.b, 1.0f};
      const double width = static_cast<double>(width_px_) / DpiScale();
      const double height = static_cast<double>(height_px_) / DpiScale();
      scene::Command border;
      border.op = scene::Op::kRect;
      border.color = accent;
      border.x = 1;
      border.y = 1;
      border.width = std::max(0.0, width - 2);
      border.height = 2;
      built.commands.push_back(border);
      border.y = std::max(0.0, height - 3);
      built.commands.push_back(border);
      border.x = 1;
      border.y = 1;
      border.width = 2;
      border.height = std::max(0.0, height - 2);
      built.commands.push_back(border);
      border.x = std::max(0.0, width - 3);
      built.commands.push_back(border);
      scene::Command handle;
      handle.op = scene::Op::kCircle;
      handle.center_x = width - 8;
      handle.center_y = height - 8;
      handle.radius = 4;
      handle.color = accent;
      built.commands.push_back(handle);
    }
    // 壁纸背景已经准备好为 GPU 位图；绘制只引用资源，不查询、不解码、不编码。
    // 位图在贝塞尔圆角遮罩内绘制，再叠加半透明底色与前景。
    std::string error;
    RECT screen_rect{};
    const bool has_background = wallpaper_ && widget_.panel && wallpaper_->available() &&
                                GetWindowRect(hwnd_, &screen_rect) != FALSE;
    const double width_dip = static_cast<double>(width_px_) / DpiScale();
    const double height_dip = static_cast<double>(height_px_) / DpiScale();
    const float radius = std::max(ui::kWidgetCornerRadius,
                                  static_cast<float>(theme_.corner_radius));
    bool ok = false;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> glass;
    std::string material_error;
    if (has_background && !dragging_started_) {
      auto params = glass_params_;
      params.light_mode = light_mode_;
      if (widget_.type != config::WidgetType::kGlass) {
        params.tint = light_mode_ ? 0.10f : 0.12f;
        params.highlight = light_mode_ ? 0.62f : 0.72f;
      }
      glass = wallpaper_->PrepareGlass(screen_rect, static_cast<float>(dpi_), radius,
                                       params, &material_error);
    }
    const bool glass_drawn = glass != nullptr;
    const bool used_csharp = glass_drawn;
    if (widget_.panel) {
      ok = surface_->DrawWithMaskedBackground(
          [&](ID2D1RenderTarget* target, std::string* draw_error) {
            if (!has_background) return true;
            if (glass) {
              target->DrawBitmap(glass.Get(), D2D1::RectF(0, 0, static_cast<float>(width_dip),
                                  static_cast<float>(height_dip)), 1.0f,
                                  D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            } else {
              wallpaper_->Draw(target, screen_rect, static_cast<float>(dpi_), draw_error);
            }
            return true;
          },
          built, static_cast<float>(width_dip), static_cast<float>(height_dip), radius,
          &error);
    } else {
      ok = surface_->Draw(built, &error);
    }
    if (widget_.type == config::WidgetType::kGlass && !dragging_started_) {
      const bool previous = glass_material_ok_;
      glass_material_ok_ = ok && glass_drawn;
      glass_material_error_ = (plain_glass_ || glass_material_ok_) ? std::string()
          : (material_error.empty() ? "已回退普通壁纸" : material_error);
      if (!glass_logged_ || previous != glass_material_ok_) {
        glass_logged_ = true;
        LogInfo("glass.material",
                {{"widget", widget_.id},
                 {"csharp", used_csharp ? "true" : "false"},
                 {"ok", glass_material_ok_ ? "true" : "false"},
                 {"error", glass_material_error_}});
      }
      if (previous != glass_material_ok_) {
        // 首帧/失败回退后刷新前景状态文字，让界面显示真实结果。
        RequestRender(0);
      }
    }
    if (!ok) {
      last_ok_ = false;
      const long hr = surface_->last_hresult();
      ++render_failures_;
      if (render_failures_ <= 5) {
        LogWarn("window.draw.failed",
                {{"widget", widget_.id},
                 {"backend", surface_->backend_name()},
                 {"hresult", HresultText(hr)},
                 {"error", error}});
      }
      if (IsDeviceLost(hr)) {
        if (callbacks_.on_surface_error) callbacks_.on_surface_error(this, hr);
      } else if (hr == static_cast<long>(D2DERR_RECREATE_TARGET)) {
        std::string recreate_error;
        if (!RecreateSurface(&recreate_error)) {
          LogError("window.surface.recreate_failed",
                   {{"widget", widget_.id}, {"error", recreate_error}});
          if (callbacks_.on_surface_error) callbacks_.on_surface_error(this, hr);
        } else {
          RequestRender(0);
        }
      } else {
        if (callbacks_.on_surface_error) callbacks_.on_surface_error(this, hr);
      }
    } else {
      last_ok_ = true;
      scene_hits_ = std::move(hits);
      render_failures_ = 0;
      const int64_t delay = scene_refresh_ms_ > 0
                                ? scene_refresh_ms_
                                : app::NextWidgetDeadlineMs(widget_, NowUnixMs());
      if (delay > 0) ScheduleTimer(delay);
    }
  } catch (...) {
    last_ok_ = false;
    LogError("window.draw.exception", {{"widget", widget_.id}});
  }
  rendering_ = false;
}

void WidgetWindow::SetEditMode(bool edit_mode) {
  if (!hwnd_ || edit_mode_ == edit_mode) return;
  edit_mode_ = edit_mode;
  LONG_PTR ex = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
  if (edit_mode) {
    ex &= ~static_cast<LONG_PTR>(WS_EX_NOACTIVATE);
    SetForegroundWindow(hwnd_);
    SetFocus(hwnd_);
  } else {
    if (widget_.no_activate) ex |= WS_EX_NOACTIVATE;
  }
  SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, ex);
  SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
  RequestRender(0);
}

// 功能：在应用组件参数时解析一次材质设置；绘制只读取已验证的数值。
gfx::WallpaperBackdrop::GlassParams WidgetWindow::GlassSettings(const config::Widget& widget) {
  gfx::WallpaperBackdrop::GlassParams params;
  if (widget.type != config::WidgetType::kGlass) {
    params.blur = 18.0f;
    params.refraction = 15.0f;
    params.dispersion = 1.15f;
    return params;
  }
  const widget::Settings settings(widget);
  params.blur = static_cast<float>(settings.GetNumber("blur", 18, 0, 48));
  params.tint = static_cast<float>(settings.GetNumber("tint", 0.18, 0, 0.9));
  if (settings.GetString("mode", "glass", 12) == "plain") {
    params.refraction = 0;
    params.dispersion = 0;
    params.highlight = 0;
  } else {
    params.tint *= 0.65f;
    params.refraction = static_cast<float>(settings.GetNumber("refraction", 10, 0, 40));
    params.dispersion = static_cast<float>(settings.GetNumber("dispersion", 1.5, 0, 8));
    params.highlight = static_cast<float>(settings.GetNumber("highlight", 0.55, 0, 1));
    params.light_angle = static_cast<float>(settings.GetNumber("light_angle", 45, 0, 360));
  }
  return params;
}

void WidgetWindow::UpdateGlassSettings() {
  glass_params_ = GlassSettings(widget_);
  plain_glass_ = widget_.type == config::WidgetType::kGlass &&
      widget::Settings(widget_).GetString("mode", "glass", 12) == "plain";
}

// 功能：从实际客户区生成与绘制相同的贝塞尔轮廓。窗口区域留出抗锯齿像素，
// Windows 因而能把完全透明的角交给 Explorer 的图标线程。
void WidgetWindow::UpdateWindowShape() {
  window_shape_.Reset();
  if (!widget_.panel) {
    SetWindowRgn(hwnd_, nullptr, TRUE);
    return;
  }
  RECT client{};
  if (!GetClientRect(hwnd_, &client) || IsRectEmpty(&client)) return;
  const float scale = static_cast<float>(DpiScale());
  const float radius = std::max(ui::kWidgetCornerRadius, static_cast<float>(theme_.corner_radius));
  if (FAILED(ui::CreateBezierRoundedRect(
          device_->d2d_factory(), D2D1::RectF(0, 0, client.right / scale, client.bottom / scale),
          radius, &window_shape_))) return;

  const LONG corner_rows = std::min(static_cast<LONG>(std::ceil(radius * scale)), client.bottom / 2);
  HRGN region = CreateRectRgn(0, corner_rows, client.right, client.bottom - corner_rows);
  HRGN strip = CreateRectRgn(0, 0, 0, 0);
  if (region && strip) {
    LONG inset = std::min(corner_rows, (client.right - 1) / 2);
    for (LONG row = 0; row < corner_rows; ++row) {
      while (inset > 0) {
        BOOL inside = FALSE;
        window_shape_->FillContainsPoint(D2D1::Point2F(inset / scale, (row + 1) / scale),
                                         nullptr, 0.05f, &inside);
        if (!inside) break;
        --inset;
      }
      // HRGN 只负责窗口范围，额外保留相邻像素供 D2D 保留覆盖率。
      const LONG visual_inset = std::max<LONG>(0, inset - 1);
      SetRectRgn(strip, visual_inset, row, client.right - visual_inset, row + 1);
      CombineRgn(region, region, strip, RGN_OR);
      const LONG bottom = client.bottom - row;
      SetRectRgn(strip, visual_inset, bottom - 1, client.right - visual_inset, bottom);
      CombineRgn(region, region, strip, RGN_OR);
    }
    if (SetWindowRgn(hwnd_, region, TRUE)) region = nullptr;
  }
  if (strip) DeleteObject(strip);
  if (region) DeleteObject(region);
}

RECT WidgetWindow::DragRect(POINT cursor) const {
  RECT rect = drag_start_rect_;
  OffsetRect(&rect, cursor.x - drag_start_cursor_.x, cursor.y - drag_start_cursor_.y);
  return rect;
}

// 功能：鼠标与触摸只移动现有窗口，保留按下时的像素偏移与当前绘制资源。
void WidgetWindow::MoveDrag(POINT cursor) {
  if (!dragging_) return;
  if (!dragging_started_) {
    const int dx = cursor.x - drag_start_cursor_.x;
    const int dy = cursor.y - drag_start_cursor_.y;
    if (std::abs(dx) < GetSystemMetrics(SM_CXDRAG) &&
        std::abs(dy) < GetSystemMetrics(SM_CYDRAG)) return;
    dragging_started_ = true;
    if (desktop_attached_) {
      SetWindowPos(hwnd_, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    if (!desktop_mouse_drag_) SetTimer(hwnd_, kDragCancelTimerId, 25, nullptr);
  }
  const RECT target = DragRect(cursor);
  if (EqualRect(&target, &drag_preview_rect_)) return;
  drag_preview_rect_ = target;
  POINT position{target.left, target.top};
  if (desktop_attached_ && desktop_parent_) ScreenToClient(desktop_parent_, &position);
  SetWindowPos(hwnd_, nullptr, position.x, position.y, 0, 0,
               SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
  RequestRender(0);
  ScreenToClient(hwnd_, &cursor);
  SendPluginEvent(3, cursor.x / DpiScale(), cursor.y / DpiScale());
}

// 功能：以物理屏幕坐标完成鼠标或触摸释放，并只提交一次布局变更。
void WidgetWindow::ReleaseDrag(POINT cursor) {
  POINT point = cursor;
  ScreenToClient(hwnd_, &point);
  const bool was_dragging = dragging_;
  const bool moved = was_dragging && (dragging_started_ ||
      std::abs(cursor.x - drag_start_cursor_.x) >= GetSystemMetrics(SM_CXDRAG) ||
      std::abs(cursor.y - drag_start_cursor_.y) >= GetSystemMetrics(SM_CYDRAG));
  const RECT final_rect = DragRect(cursor);
  if (was_dragging) EndDrag(false);
  SendPluginEvent(2, point.x / DpiScale(), point.y / DpiScale());
  if (moved && callbacks_.on_moved) {
    callbacks_.on_moved(this, final_rect);
  } else if (was_dragging && !moved && !edit_mode_ && callbacks_.on_hit_test &&
             (app::UsesDirectWidgetControls(widget_.type) ||
              (widget_.span_columns <= 2 && widget_.span_rows <= 2 &&
               widget_.type != config::WidgetType::kRect))) {
    callbacks_.on_hit_test(this, point.x / DpiScale(), point.y / DpiScale());
  }
}

void WidgetWindow::EndDrag(bool restore) {
  const bool redraw = dragging_started_;
  KillTimer(hwnd_, kDragRenderTimerId);
  drag_render_pending_ = false;
  drag_rendered_at_ = 0;
  dragging_ = false;
  desktop_mouse_drag_ = false;
  drag_foreground_ = nullptr;
  touch_id_ = 0;
  KillTimer(hwnd_, kDragCancelTimerId);
  if (GetCapture() == hwnd_) ReleaseCapture();
  if (restore && dragging_started_) SetRect(drag_start_rect_, dpi_, true);
  dragging_started_ = false;
  if (redraw) RequestRender(0);
}

void WidgetWindow::SendPluginEvent(uint32_t type, double x_dip, double y_dip) {
  if (callbacks_.on_pointer_event) callbacks_.on_pointer_event(this, type, x_dip, y_dip);
}

LRESULT CALLBACK WidgetWindow::WindowProc(HWND hwnd, UINT message, WPARAM wparam,
                                          LPARAM lparam) {
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
    auto* self = static_cast<WidgetWindow*>(create->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    if (self) self->hwnd_ = hwnd;
  }
  auto* self = reinterpret_cast<WidgetWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (self) return self->HandleMessage(hwnd, message, wparam, lparam);
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT WidgetWindow::HandleMessage(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case WM_NCDESTROY:
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
      hwnd_ = nullptr;
      return 0;
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT: {
      PAINTSTRUCT paint{};
      BeginPaint(hwnd, &paint);
      EndPaint(hwnd, &paint);
      return 0;
    }
    case WM_SIZE:
      LayoutInlineHost();
      return 0;
    case WM_TIMER:
      if (wparam == kRenderTimerId) {
        KillTimer(hwnd, kRenderTimerId);
        RenderNow();
      } else if (wparam == kDragRenderTimerId) {
        KillTimer(hwnd, kDragRenderTimerId);
        drag_render_pending_ = false;
        if (dragging_started_) RenderNow();
      } else if (wparam == kDragCancelTimerId && dragging_) {
        if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) {
          EndDrag(true);
        } else if (desktop_mouse_drag_) {
          // Explorer 是桌面子窗口的前台根窗口。指针离开组件后，跨进程捕获
          // 可能不再派发鼠标消息。仅在实际按住鼠标期间跟踪物理光标。
          POINT cursor{};
          if (drag_foreground_ && GetForegroundWindow() != drag_foreground_) {
            EndDrag(true);
          } else if (GetCursorPos(&cursor)) {
            const int button = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
            if (GetAsyncKeyState(button) & 0x8000) {
              MoveDrag(cursor);
            } else {
              desktop_release_polled_ = true;
              ReleaseDrag(cursor);
            }
          }
        }
      }
      return 0;
    case kRenderMessage:
      render_posted_ = false;
      RenderNow();
      return 0;
    // Windows 为接触中的触点提供隐式捕获。使用实际物理坐标并阻止同一触点再生成鼠标拖动。
    case WM_POINTERDOWN:
    case WM_POINTERUPDATE:
    case WM_POINTERUP: {
      const UINT32 id = GET_POINTERID_WPARAM(wparam);
      POINTER_INPUT_TYPE type{};
      if (!GetPointerType(id, &type) || type != PT_TOUCH) {
        return DefWindowProcW(hwnd, message, wparam, lparam);
      }
      POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      if (message == WM_POINTERDOWN) {
        if (touch_id_ || dragging_ || !IS_POINTER_PRIMARY_WPARAM(wparam)) return 0;
        touch_id_ = id;
        ScreenToClient(hwnd, &point);
        HandleMessage(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(point.x, point.y));
      } else if (id == touch_id_) {
        if (IS_POINTER_CANCELED_WPARAM(wparam)) {
          EndDrag(true);
        } else if (message == WM_POINTERUPDATE) {
          MoveDrag(point);
        } else {
          ScreenToClient(hwnd, &point);
          HandleMessage(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(point.x, point.y));
          touch_id_ = 0;
        }
      }
      return 0;
    }
    case WM_POINTERCAPTURECHANGED:
      if (touch_id_ && GET_POINTERID_WPARAM(wparam) == touch_id_) EndDrag(true);
      return 0;
    case WM_LBUTTONDOWN: {
      if (inline_editing_) return 0;
      desktop_release_polled_ = false;
      const POINT hit_point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      const bool compact_card = widget_.span_columns <= 2 && widget_.span_rows <= 2 &&
                                widget_.type != config::WidgetType::kRect;
      if (!edit_mode_) {
        LogDebug("window.click",
                 {{"widget", widget_.id},
                  {"x", std::to_string(hit_point.x)},
                  {"y", std::to_string(hit_point.y)}});
        const bool defer_click = widget_.draggable &&
            (compact_card || app::UsesDirectWidgetControls(widget_.type));
        if (!defer_click && callbacks_.on_hit_test &&
            callbacks_.on_hit_test(this, hit_point.x / DpiScale(), hit_point.y / DpiScale())) {
          return 0;
        }
      } else {
        SetFocus(hwnd);
      }
      if (widget_.draggable) {
        dragging_ = true;
        dragging_started_ = false;
        drag_start_cursor_ = hit_point;
        ClientToScreen(hwnd, &drag_start_cursor_);
        GetWindowRect(hwnd, &drag_start_rect_);
        drag_preview_rect_ = drag_start_rect_;
        LogDebug("window.drag.down",
                 {{"widget", widget_.id},
                  {"cursor_x", std::to_string(drag_start_cursor_.x)},
                  {"cursor_y", std::to_string(drag_start_cursor_.y)},
                  {"left", std::to_string(drag_start_rect_.left)},
                  {"top", std::to_string(drag_start_rect_.top)}});
        if (!touch_id_) {
          const int button = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
          desktop_mouse_drag_ = desktop_attached_ && (GetAsyncKeyState(button) & 0x8000);
          if (desktop_mouse_drag_) {
            drag_foreground_ = GetForegroundWindow();
            SetTimer(hwnd, kDragCancelTimerId, 16, nullptr);
          } else {
            SetCapture(hwnd);
          }
        }
      }
      POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      SendPluginEvent(1, point.x / DpiScale(), point.y / DpiScale());
      return 0;
    }
    case WM_MOUSEMOVE: {
      if (dragging_ && !touch_id_) {
        POINT cursor{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        if (ClientToScreen(hwnd, &cursor)) MoveDrag(cursor);
      }
      return 0;
    }
    case WM_LBUTTONUP: {
      if (desktop_release_polled_) {
        desktop_release_polled_ = false;
        return 0;
      }
      POINT cursor{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      if (ClientToScreen(hwnd, &cursor)) ReleaseDrag(cursor);
      return 0;
    }
    case WM_CANCELMODE:
      if (dragging_ || touch_id_) EndDrag(true);
      return 0;
    case WM_CAPTURECHANGED:
      if (dragging_ && !touch_id_ && !desktop_mouse_drag_) EndDrag(true);
      return 0;
    case WM_RBUTTONUP: {
      POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      if (dragging_) EndDrag(true);
      if (callbacks_.on_context_menu && ClientToScreen(hwnd, &point)) {
        LogDebug("window.context.open", {{"widget", widget_.id}});
        callbacks_.on_context_menu(this, point);
      }
      return 0;
    }
    case WM_NCHITTEST: {
      if (window_shape_) {
        POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        ScreenToClient(hwnd, &point);
        const float scale = static_cast<float>(DpiScale());
        BOOL inside = TRUE;
        window_shape_->FillContainsPoint(
            D2D1::Point2F((point.x + 0.5f) / scale, (point.y + 0.5f) / scale),
            nullptr, 0.05f, &inside);
        if (!inside) return HTTRANSPARENT;
      }
      return HTCLIENT;
    }
    case WM_MOUSEACTIVATE:
      if ((desktop_attached_ || widget_.no_activate) && !edit_mode_) return MA_NOACTIVATE;
      return MA_ACTIVATE;
    case WM_DPICHANGED: {
      const UINT new_dpi = HIWORD(wparam);
      const RECT* suggested = reinterpret_cast<const RECT*>(lparam);
      if (desktop_attached_) {
        // 桌面子窗口的最终尺寸由布局服务从所属屏幕计算。
        RequestRender(0);
        return 0;
      }
      dpi_ = std::max<UINT>(48, new_dpi);
      if (suggested) {
        width_px_ = static_cast<UINT>(std::max<LONG>(1, suggested->right - suggested->left));
        height_px_ = static_cast<UINT>(std::max<LONG>(1, suggested->bottom - suggested->top));
        SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                     static_cast<int>(width_px_), static_cast<int>(height_px_),
                     SWP_NOZORDER | SWP_NOACTIVATE);
      }
      if (surface_) {
        std::string error;
        surface_->Resize(width_px_, height_px_, static_cast<float>(dpi_), &error);
      }
      UpdateWindowShape();
      LayoutInlineHost();
      RequestRender(0);
      return 0;
    }
    case WM_WINDOWPOSCHANGED:
      return DefWindowProcW(hwnd, message, wparam, lparam);
    case WM_KEYDOWN:
      if (dragging_ && wparam == VK_ESCAPE) {
        EndDrag(true);
        return 0;
      }
      if (edit_mode_) {
        if (wparam == VK_ESCAPE) {
          SetEditMode(false);
          return 0;
        }
        int dx = 0;
        int dy = 0;
        if (wparam == VK_LEFT) dx = -1;
        if (wparam == VK_RIGHT) dx = 1;
        if (wparam == VK_UP) dy = -1;
        if (wparam == VK_DOWN) dy = 1;
        if ((dx || dy) && callbacks_.on_nudge) {
          callbacks_.on_nudge(this, dx, dy);
        }
        return 0;
      }
      return 0;
    default:
      return DefWindowProcW(hwnd, message, wparam, lparam);
  }
}

RECT WidgetWindow::window_rect() const {
  RECT rect{};
  if (hwnd_) GetWindowRect(hwnd_, &rect);
  return rect;
}

uint64_t WidgetWindow::present_count() const {
  return surface_ ? surface_->present_count() : 0;
}

uint64_t WidgetWindow::frame_count() const {
  return surface_ ? surface_->frame_count() : 0;
}

const char* WidgetWindow::backend_name() const {
  return surface_ ? surface_->backend_name() : "none";
}

bool WidgetWindow::uses_composition() const {
  return surface_ && surface_->uses_composition();
}

bool WidgetWindow::last_draw_ok() const {
  return surface_ && surface_->last_draw_succeeded() && last_ok_;
}

long WidgetWindow::last_hresult() const {
  return surface_ ? surface_->last_hresult() : 0;
}

bool WidgetWindow::CaptureSceneBgra(std::vector<uint8_t>* pixels, UINT* width, UINT* height,
                                    std::string* error) {
  if (!surface_) {
    if (error) *error = "no surface";
    return false;
  }
  scene::Scene built;
  if (scene_provider_) {
    built = scene_provider_(nullptr);
  } else {
    app::SceneContext context;
    context.widget = &widget_;
    context.theme = &theme_;
    context.data_snapshot = data_.get();
    context.plugin_scene = plugin_scene_.get();
    context.plugin_status = plugin_status_;
    context.now_unix_ms = NowUnixMs();
    built = app::BuildWidgetScene(context);
  }
  return surface_->DrawAndCapture(built, pixels, width, height, error);
}

bool WidgetWindow::CaptureBgra(std::vector<uint8_t>* pixels, UINT* width, UINT* height,
                               std::string* error) const {
  if (!surface_) {
    if (error) *error = "no surface";
    return false;
  }
  return surface_->CaptureBgra(pixels, width, height, error);
}

}  // namespace dw::window
