#include "window/widget_window.h"

#include <d2d1.h>
#include <d2d1_1.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <mutex>

#include "app/scene_builder.h"
#include "common/json.h"
#include "cJSON.h"
#include "common/log.h"
#include "common/strings.h"
#include "gfx/wallpaper.h"
#include "runtime/activity_policy.h"
#include "ui/geometry.h"

namespace dw::window {
namespace {

constexpr wchar_t kWindowClass[] = L"DesktopWidget.WidgetWindow";
constexpr UINT kRenderTimerId = 1;
constexpr UINT kRenderMessage = WM_APP + 41;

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
                          const WindowCallbacks& callbacks, std::string* error) {
  if (!device) {
    if (error) *error = "null render device";
    return false;
  }
  RegisterWindowClasses();
  device_ = device;
  widget_ = widget;
  theme_ = theme;
  callbacks_ = callbacks;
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
  ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
  if (widget_.topmost && widget_.layer == config::LayerMode::kOverlay) {
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  }
  RequestRender(0);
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
  if (surface_) {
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

void WidgetWindow::SetSceneProvider(std::function<scene::Scene()> provider) {
  scene_provider_ = std::move(provider);
  RequestRender(0);
}

void WidgetWindow::ApplyWidget(const config::Widget& widget, const config::Theme& theme) {
  if (!hwnd_) return;
  widget_ = widget;
  theme_ = theme;
  RequestRender(0);
}

void WidgetWindow::SetVisible(bool visible) {
  if (!hwnd_) return;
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
  rendering_ = true;
  try {
    scene::Scene built;
    if (scene_provider_) {
      built = scene_provider_();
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
    bool has_background = wallpaper_ && widget_.panel && wallpaper_->available() &&
                          GetWindowRect(hwnd_, &screen_rect) != FALSE;
    const double width_dip = static_cast<double>(width_px_) / DpiScale();
    const double height_dip = static_cast<double>(height_px_) / DpiScale();
    const float radius =
        static_cast<float>(widget_.panel_radius >= 0.0 ? widget_.panel_radius
                                                       : theme_.corner_radius);
    bool ok = false;
    if (has_background) {
      const config::Widget glass_widget = widget_;
      ok = surface_->DrawWithMaskedBackground(
          [this, &screen_rect, &glass_widget](ID2D1RenderTarget* target,
                                              std::string* draw_error) {
            if (glass_widget.type == config::WidgetType::kGlass) {
              // 仅 2x2 液态玻璃预览走真实折射；参数从已校验的 settings 读取。
              json::Document document;
              std::string parse_error;
              if (json::Document::Parse(
                      glass_widget.settings_json.empty() ? "{}" : glass_widget.settings_json,
                      json::Limits{}, &document, &parse_error)) {
                const cJSON* root = document.root();
                auto number = [&](const char* key, float fallback, float low, float high) {
                  const cJSON* item =
                      root ? cJSON_GetObjectItemCaseSensitive(root, key) : nullptr;
                  if (!item || !cJSON_IsNumber(item)) return fallback;
                  return std::clamp(static_cast<float>(item->valuedouble), low, high);
                };
                const cJSON* mode =
                    root ? cJSON_GetObjectItemCaseSensitive(root, "mode") : nullptr;
                const bool plain = cJSON_IsString(mode) && mode->valuestring &&
                                   std::string(mode->valuestring) == "plain";
                if (!plain) {
                  gfx::WallpaperBackdrop::GlassParams params;
                  params.blur = number("blur", 18.0f, 0.0f, 48.0f);
                  params.refraction = number("refraction", 10.0f, 0.0f, 40.0f);
                  params.dispersion = number("dispersion", 1.5f, 0.0f, 8.0f);
                  params.tint = number("tint", 0.18f, 0.0f, 0.9f);
                  params.highlight = number("highlight", 0.55f, 0.0f, 1.0f);
                  params.light_angle = number("light_angle", 45.0f, 0.0f, 360.0f);
                  const float radius =
                      static_cast<float>(glass_widget.panel_radius >= 0.0
                                             ? glass_widget.panel_radius
                                             : theme_.corner_radius);
                  if (wallpaper_->DrawGlass(
                          target, screen_rect, static_cast<float>(dpi_),
                          static_cast<float>(width_px_) / static_cast<float>(DpiScale()),
                          static_cast<float>(height_px_) / static_cast<float>(DpiScale()),
                          radius, params, draw_error)) {
                    return true;
                  }
                  // 能力不足或效果失败：明确回退普通壁纸，不把透明度当玻璃。
                }
              }
            }
            return wallpaper_->Draw(target, screen_rect, static_cast<float>(dpi_),
                                    draw_error);
          },
          built, static_cast<float>(width_dip), static_cast<float>(height_dip), radius,
          &error);
    }
    // 位图不可用时回退到场景自身的实色/半透明底色，不让一帧空白。
    if (!ok) ok = surface_->Draw(built, &error);
    if (widget_.type == config::WidgetType::kGlass && !glass_logged_) {
      glass_logged_ = true;
      LogInfo("glass.material",
              {{"widget", widget_.id},
               {"gpu", wallpaper_ && wallpaper_->glass_supported() ? "true" : "false"},
               {"ok", ok ? "true" : "false"}});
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

void WidgetWindow::SaveMovedRect() {
  if (!callbacks_.on_moved) return;
  RECT rect{};
  if (GetWindowRect(hwnd_, &rect)) callbacks_.on_moved(this, rect);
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
      }
      return 0;
    case kRenderMessage:
      render_posted_ = false;
      RenderNow();
      return 0;
    case WM_LBUTTONDOWN: {
      if (inline_editing_) return 0;
      const POINT hit_point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      if (!edit_mode_) {
        LogDebug("window.click",
                 {{"widget", widget_.id},
                  {"x", std::to_string(hit_point.x)},
                  {"y", std::to_string(hit_point.y)}});
        if (callbacks_.on_hit_test &&
            callbacks_.on_hit_test(this, hit_point.x / DpiScale(), hit_point.y / DpiScale())) {
          return 0;
        }
      } else {
        SetFocus(hwnd);
      }
      if (widget_.draggable) {
        dragging_ = true;
        drag_preview_valid_ = true;
        GetCursorPos(&drag_start_cursor_);
        GetWindowRect(hwnd, &drag_start_rect_);
        drag_preview_rect_ = drag_start_rect_;
        LogDebug("window.drag.down",
                 {{"widget", widget_.id},
                  {"cursor_x", std::to_string(drag_start_cursor_.x)},
                  {"cursor_y", std::to_string(drag_start_cursor_.y)},
                  {"left", std::to_string(drag_start_rect_.left)},
                  {"top", std::to_string(drag_start_rect_.top)}});
        SetCapture(hwnd);
      }
      POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      SendPluginEvent(1, point.x / DpiScale(), point.y / DpiScale());
      return 0;
    }
    case WM_MOUSEMOVE: {
      if (dragging_) {
        POINT cursor{};
        GetCursorPos(&cursor);
        const int dx = cursor.x - drag_start_cursor_.x;
        const int dy = cursor.y - drag_start_cursor_.y;
        RECT proposed = drag_start_rect_;
        proposed.left += dx;
        proposed.top += dy;
        proposed.right += dx;
        proposed.bottom += dy;
        RECT target = proposed;
        if (callbacks_.on_drag_preview) {
          bool valid = true;
          target = callbacks_.on_drag_preview(this, proposed, &valid);
          drag_preview_valid_ = valid;
        }
        drag_preview_rect_ = target;
        int left = target.left;
        int top = target.top;
        if (desktop_attached_ && desktop_parent_) {
          POINT point{left, top};
          ScreenToClient(desktop_parent_, &point);
          left = point.x;
          top = point.y;
        }
        SetWindowPos(hwnd, nullptr, left, top, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        SendPluginEvent(3, point.x / DpiScale(), point.y / DpiScale());
      }
      return 0;
    }
    case WM_LBUTTONUP: {
      const bool was_dragging = dragging_;
      if (dragging_) {
        dragging_ = false;
        ReleaseCapture();
      }
      POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      SendPluginEvent(2, point.x / DpiScale(), point.y / DpiScale());
      if (was_dragging) {
        if (!drag_preview_valid_) {
          // 预览格被占用或越界：恢复拖动前位置，不提交。
          int left = drag_start_rect_.left;
          int top = drag_start_rect_.top;
          if (desktop_attached_ && desktop_parent_) {
            POINT restore{left, top};
            ScreenToClient(desktop_parent_, &restore);
            left = restore.x;
            top = restore.y;
          }
          SetWindowPos(hwnd, nullptr, left, top, 0, 0,
                       SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
          RequestRender(0);
          return 0;
        }
        RECT final_rect{};
        GetWindowRect(hwnd, &final_rect);
        LogDebug("window.drag.up",
                 {{"widget", widget_.id},
                  {"left", std::to_string(final_rect.left)},
                  {"top", std::to_string(final_rect.top)}});
        SaveMovedRect();
      }
      return 0;
    }
    case WM_CAPTURECHANGED:
      if (dragging_) {
        dragging_ = false;
        drag_preview_valid_ = false;
      }
      return 0;
    case WM_RBUTTONUP:
      if (callbacks_.on_context_menu) callbacks_.on_context_menu(this);
      return 0;
    case WM_NCHITTEST: {
      // 圆角之外不属于组件可见区域：交给桌面图标或下层窗口处理。
      // 这是窗口形状命中，不是整组件点击穿透。
      if (!edit_mode_ && widget_.panel) {
        POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        ScreenToClient(hwnd, &point);
        const float scale = static_cast<float>(dpi_) / 96.0f;
        const float width_dip = static_cast<float>(width_px_) / scale;
        const float height_dip = static_cast<float>(height_px_) / scale;
        const float radius = widget_.panel_radius >= 0.0
                                 ? static_cast<float>(widget_.panel_radius)
                                 : static_cast<float>(theme_.corner_radius);
        if (!ui::ContainsRoundedRect(width_dip, height_dip, radius,
                                     static_cast<float>(point.x) / scale,
                                     static_cast<float>(point.y) / scale)) {
          return HTTRANSPARENT;
        }
      }
      return HTCLIENT;
    }
    case WM_MOUSEACTIVATE:
      if (widget_.no_activate && !edit_mode_) return MA_NOACTIVATE;
      return MA_ACTIVATE;
    case WM_DPICHANGED: {
      const UINT new_dpi = HIWORD(wparam);
      const RECT* suggested = reinterpret_cast<const RECT*>(lparam);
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
      LayoutInlineHost();
      RequestRender(0);
      return 0;
    }
    case WM_WINDOWPOSCHANGED:
      return DefWindowProcW(hwnd, message, wparam, lparam);
    case WM_KEYDOWN:
      if (dragging_ && wparam == VK_ESCAPE) {
        dragging_ = false;
        ReleaseCapture();
        int left = drag_start_rect_.left;
        int top = drag_start_rect_.top;
        if (desktop_attached_ && desktop_parent_) {
          POINT restore{left, top};
          ScreenToClient(desktop_parent_, &restore);
          left = restore.x;
          top = restore.y;
        }
        SetWindowPos(hwnd, nullptr, left, top, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        RequestRender(0);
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
    built = scene_provider_();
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
