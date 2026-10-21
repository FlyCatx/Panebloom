#include "window/widget_window.h"

#include <d2d1.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <mutex>

#include "app/scene_builder.h"
#include "common/log.h"
#include "common/strings.h"

namespace dw::window {
namespace {

constexpr wchar_t kWindowClass[] = L"DesktopWidget.WidgetWindow";
constexpr wchar_t kProxyClass[] = L"DesktopWidget.InputProxy";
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

    WNDCLASSEXW proxy_class{};
    proxy_class.cbSize = sizeof(proxy_class);
    proxy_class.style = 0;
    proxy_class.lpfnWndProc = ProxyProc;
    proxy_class.hInstance = GetModuleHandleW(nullptr);
    proxy_class.hCursor = LoadCursorW(nullptr, IDC_HAND);
    proxy_class.hbrBackground = nullptr;
    proxy_class.lpszClassName = kProxyClass;
    RegisterClassExW(&proxy_class);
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
  const bool composition = widget_.input == config::InputMode::kDrag ||
                           widget_.input == config::InputMode::kInteractive;
  click_through_ = widget_.click_through || !composition;
  DWORD ex_style = WS_EX_TOOLWINDOW;
  if (composition) {
    ex_style |= WS_EX_NOREDIRECTIONBITMAP;
    if (click_through_) ex_style |= WS_EX_TRANSPARENT;
  } else {
    ex_style |= WS_EX_LAYERED | WS_EX_TRANSPARENT;
    click_through_ = true;
  }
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
  if (widget_.input == config::InputMode::kLocal) CreateInputProxies();
  ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
  if (widget_.topmost && widget_.layer == config::LayerMode::kOverlay) {
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  }
  UpdateInputProxies();
  RequestRender(0);
  LogInfo("window.created",
          {{"widget", widget_.id},
           {"backend", composition ? "directcomposition" : "layered"},
           {"width", std::to_string(width_px_)},
           {"height", std::to_string(height_px_)},
           {"dpi", std::to_string(dpi_)}});
  return true;
}

bool WidgetWindow::CreateSurface(std::string* error) {
  const bool composition = widget_.input == config::InputMode::kDrag ||
                           widget_.input == config::InputMode::kInteractive;
  return device_->CreateSurface(hwnd_, composition, width_px_, height_px_,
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
    DestroyInputProxies();
  }
  surface_.reset();
  if (hwnd_) {
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
  }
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
  UpdateInputProxies();
  if (render) RequestRender(0);
}

void WidgetWindow::SetTopmost(bool topmost) {
  if (!hwnd_ || desktop_attached_) return;
  SetWindowPos(hwnd_, topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  for (HWND proxy : proxies_) {
    SetWindowPos(proxy, topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  }
}

bool WidgetWindow::AttachToDesktop(HWND parent) {
  if (!hwnd_ || !parent) return false;
  if (desktop_attached_) return true;
  parent_before_desktop_ = GetParent(hwnd_);
  if (!SetParent(hwnd_, parent)) return false;
  desktop_attached_ = true;
  desktop_parent_ = parent;
  for (HWND proxy : proxies_) SetParent(proxy, parent);
  SetWindowPos(hwnd_, HWND_BOTTOM, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  UpdateInputProxies();
  LogInfo("window.desktop.attached", {{"widget", widget_.id}});
  return true;
}

void WidgetWindow::DetachFromDesktop() {
  if (!hwnd_ || !desktop_attached_) return;
  SetParent(hwnd_, nullptr);
  for (HWND proxy : proxies_) SetParent(proxy, nullptr);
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
  const bool had_regions = !widget_.hit_regions.empty();
  widget_ = widget;
  theme_ = theme;
  const bool composition = widget_.input == config::InputMode::kDrag ||
                           widget_.input == config::InputMode::kInteractive;
  SetClickThrough(widget_.click_through || !composition);
  if (had_regions != widget_.hit_regions.empty() ||
      widget_.hit_regions.size() != proxies_.size()) {
    if (widget_.input == config::InputMode::kLocal) {
      CreateInputProxies();
    } else {
      DestroyInputProxies();
    }
  } else {
    UpdateInputProxies();
  }
  RequestRender(0);
}

void WidgetWindow::SetVisible(bool visible) {
  if (!hwnd_) return;
  ShowWindow(hwnd_, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
  for (HWND proxy : proxies_) {
    ShowWindow(proxy, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
  }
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
  if (width_px_ == 0 || height_px_ == 0 || IsIconic(hwnd_)) return;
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
    std::string error;
    const bool ok = surface_->Draw(built, &error);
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
      const int64_t delay = app::NextWidgetDeadlineMs(widget_, NowUnixMs());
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
    if (click_through_) ex &= ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT);
    SetForegroundWindow(hwnd_);
    SetFocus(hwnd_);
  } else {
    if (widget_.no_activate) ex |= WS_EX_NOACTIVATE;
    if (click_through_) ex |= WS_EX_TRANSPARENT;
  }
  SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, ex);
  SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
  RequestRender(0);
}

void WidgetWindow::ToggleClickThroughForTesting(bool enabled) {
  if (!hwnd_ || !click_through_) return;
  SetClickThrough(enabled);
}

void WidgetWindow::SetClickThrough(bool enabled) {
  if (!hwnd_) return;
  click_through_ = enabled;
  LONG_PTR ex = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
  if (enabled) {
    ex |= WS_EX_TRANSPARENT;
  } else {
    ex &= ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT);
  }
  SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, ex);
  SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

void WidgetWindow::CreateInputProxies() {
  DestroyInputProxies();
  for (size_t i = 0; i < widget_.hit_regions.size(); ++i) {
    const auto& region = widget_.hit_regions[i];
    HWND proxy = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kProxyClass, L"", WS_POPUP,
        0, 0, static_cast<int>(std::max(1.0, region.width * DpiScale())),
        static_cast<int>(std::max(1.0, region.height * DpiScale())), nullptr, nullptr,
        GetModuleHandleW(nullptr), this);
    if (!proxy) continue;
    SetWindowLongPtrW(proxy, GWLP_ID, static_cast<LONG_PTR>(i));
    SetLayeredWindowAttributes(proxy, 0, 1, LWA_ALPHA);
    proxies_.push_back(proxy);
    ShowWindow(proxy, SW_SHOWNOACTIVATE);
  }
}

void WidgetWindow::UpdateInputProxies() {
  if (!hwnd_ || proxies_.empty()) return;
  RECT window_rect{};
  GetWindowRect(hwnd_, &window_rect);
  const double scale = DpiScale();
  for (size_t i = 0; i < proxies_.size() && i < widget_.hit_regions.size(); ++i) {
    const auto& region = widget_.hit_regions[i];
    const int left = window_rect.left + static_cast<int>(std::lround(region.x * scale));
    const int top = window_rect.top + static_cast<int>(std::lround(region.y * scale));
    const int width = static_cast<int>(std::max(1.0, region.width * scale));
    const int height = static_cast<int>(std::max(1.0, region.height * scale));
    if (desktop_attached_ && desktop_parent_) {
      POINT point{left, top};
      ScreenToClient(desktop_parent_, &point);
      SetWindowPos(proxies_[i], nullptr, point.x, point.y, width, height,
                   SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW);
    } else {
      SetWindowPos(proxies_[i], HWND_TOPMOST, left, top, width, height,
                   SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
  }
}

void WidgetWindow::DestroyInputProxies() {
  for (HWND proxy : proxies_) {
    if (proxy) DestroyWindow(proxy);
  }
  proxies_.clear();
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
      if (edit_mode_) {
        SetFocus(hwnd);
        return 0;
      }
      const POINT hit_point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      LogDebug("window.click",
               {{"widget", widget_.id},
                {"x", std::to_string(hit_point.x)},
                {"y", std::to_string(hit_point.y)}});
      if (callbacks_.on_hit_test &&
          callbacks_.on_hit_test(this, hit_point.x / DpiScale(), hit_point.y / DpiScale())) {
        return 0;
      }
      if (widget_.draggable) {
        dragging_ = true;
        GetCursorPos(&drag_start_cursor_);
        GetWindowRect(hwnd, &drag_start_rect_);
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
        int left = drag_start_rect_.left + dx;
        int top = drag_start_rect_.top + dy;
        if (desktop_attached_ && desktop_parent_) {
          POINT point{left, top};
          ScreenToClient(desktop_parent_, &point);
          left = point.x;
          top = point.y;
        }
        SetWindowPos(hwnd, nullptr, left, top, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        UpdateInputProxies();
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
      dragging_ = false;
      return 0;
    case WM_RBUTTONUP:
      if (callbacks_.on_context_menu) callbacks_.on_context_menu(this);
      return 0;
    case WM_NCHITTEST:
      if (click_through_ && !edit_mode_) return HTTRANSPARENT;
      return HTCLIENT;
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
      UpdateInputProxies();
      RequestRender(0);
      return 0;
    }
    case WM_WINDOWPOSCHANGED:
      UpdateInputProxies();
      return DefWindowProcW(hwnd, message, wparam, lparam);
    case WM_KEYDOWN:
      if (edit_mode_) {
        const int step = (GetKeyState(VK_SHIFT) & 0x8000) ? 10 : 1;
        RECT rect{};
        GetWindowRect(hwnd, &rect);
        int dx = 0;
        int dy = 0;
        if (wparam == VK_LEFT) dx = -step;
        if (wparam == VK_RIGHT) dx = step;
        if (wparam == VK_UP) dy = -step;
        if (wparam == VK_DOWN) dy = step;
        if (wparam == VK_ESCAPE) {
          SetEditMode(false);
          return 0;
        }
        if (dx || dy) {
          SetWindowPos(hwnd, nullptr, rect.left + dx, rect.top + dy, 0, 0,
                       SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
          UpdateInputProxies();
          SaveMovedRect();
        }
        return 0;
      }
      return 0;
    default:
      return DefWindowProcW(hwnd, message, wparam, lparam);
  }
}

LRESULT CALLBACK WidgetWindow::ProxyProc(HWND hwnd, UINT message, WPARAM wparam,
                                         LPARAM lparam) {
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
    auto* self = static_cast<WidgetWindow*>(create->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
  }
  auto* self = reinterpret_cast<WidgetWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (!self) return DefWindowProcW(hwnd, message, wparam, lparam);
  return self->HandleProxy(hwnd, message, wparam, lparam);
}

LRESULT WidgetWindow::HandleProxy(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case WM_NCHITTEST:
      return HTCLIENT;
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT: {
      PAINTSTRUCT paint{};
      BeginPaint(hwnd, &paint);
      EndPaint(hwnd, &paint);
      return 0;
    }
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN: {
      const size_t index = static_cast<size_t>(GetWindowLongPtrW(hwnd, GWLP_ID));
      if (index < widget_.hit_regions.size()) {
        const std::string action = widget_.hit_regions[index].action;
        if (callbacks_.on_action) callbacks_.on_action(this, action);
      }
      return 0;
    }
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

bool WidgetWindow::CaptureBgra(std::vector<uint8_t>* pixels, UINT* width, UINT* height,
                               std::string* error) const {
  if (!surface_) {
    if (error) *error = "no surface";
    return false;
  }
  return surface_->CaptureBgra(pixels, width, height, error);
}

}  // namespace dw::window
