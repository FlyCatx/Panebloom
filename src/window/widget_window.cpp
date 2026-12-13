#include "window/card_material.h"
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
  // 首次提交前确定该屏状态，避免先显示原色再切换玻璃。
  if (HWND active = GetForegroundWindow()) {
    wchar_t cls[128]{};
    GetClassNameW(active, cls, 128);
    attention_away_ = active != GetShellWindow() && !IsIconic(active) &&
        wcscmp(cls, L"WorkerW") && wcscmp(cls, L"Progman") && wcscmp(cls, L"Shell_TrayWnd") &&
        wcscmp(cls, L"Shell_SecondaryTrayWnd") &&
        MonitorFromWindow(active, MONITOR_DEFAULTTONULL) == MonitorFromRect(&rect, MONITOR_DEFAULTTONULL);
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

// 按 DIP 换算绝对值，限制系统调用频率，松开时保证写入最终值。
void WidgetWindow::UpdateSlider(double x, bool final) {
  if (slider_.action.empty() || !callbacks_.on_action) return;
  const auto now = GetTickCount64();
  if (!final && now - slider_tick_ < 80) return;
  slider_tick_ = now;
  // 两端都是半圆；指针位于滑块中心时往返换算不改变当前值。
  const double diameter = std::max(0.0, slider_.height - 3);
  const double t = (x - slider_.x - diameter * .5) / std::max(1.0, slider_.width - diameter);
  const auto action = slider_.action + std::to_string(std::lround(std::clamp(t, 0.0, 1.0) * 100));
  if (final) {
    slider_ = {};
    if (GetCapture() == hwnd_) ReleaseCapture();
  }
  callbacks_.on_action(this, action);
}

std::string WidgetWindow::SceneActionAt(double x, double y) const {
  for (auto it = scene_hits_.rbegin(); it != scene_hits_.rend(); ++it) {
    if (x >= it->x && x < it->x + it->width && y >= it->y && y < it->y + it->height) {
      return it->action;
    }
  }
  return {};
}

int WidgetWindow::AccessibleChildCount() const {
  return static_cast<int>(scene_hits_.size());
}

bool WidgetWindow::AccessibleChild(int index, ui::AccessibleNode* node) const {
  if (!node || index < 0 || index >= AccessibleChildCount()) return false;
  const auto& hit = scene_hits_[static_cast<size_t>(index)];
  node->action_id = node->child_id = index + 1;
  node->name = Utf8ToUtf16(hit.label);
  node->role = hit.checked.has_value() ? L"checkbox" : L"button";
  node->checked = hit.checked.value_or(false);
  node->rect = {static_cast<float>(hit.x), static_cast<float>(hit.y),
                static_cast<float>(hit.x + hit.width), static_cast<float>(hit.y + hit.height)};
  node->focused = GetFocus() == hwnd_ && focused_action_ == hit.action;
  node->disabled = edit_mode_;
  return true;
}

bool WidgetWindow::AccessibleHitTest(float x, float y, int* action_id) const {
  for (int index = AccessibleChildCount() - 1; index >= 0; --index) {
    const auto& hit = scene_hits_[static_cast<size_t>(index)];
    if (x >= hit.x && x < hit.x + hit.width && y >= hit.y && y < hit.y + hit.height) {
      *action_id = index + 1;
      return true;
    }
  }
  return false;
}

void WidgetWindow::AccessibleInvoke(int action_id) {
  if (edit_mode_ || !callbacks_.on_action || action_id < 1 ||
      action_id > AccessibleChildCount()) return;
  const std::string action = scene_hits_[static_cast<size_t>(action_id - 1)].action;
  callbacks_.on_action(this, action);
}

void WidgetWindow::AccessibleFocus(int action_id) {
  if (action_id < 1 || action_id > AccessibleChildCount()) return;
  focused_action_ = scene_hits_[static_cast<size_t>(action_id - 1)].action;
  SetFocus(hwnd_);
  NotifyWinEvent(EVENT_OBJECT_FOCUS, hwnd_, OBJID_CLIENT, action_id);
  RequestRender(0);
}

std::wstring WidgetWindow::AccessibleWindowName() const {
  return Utf8ToUtf16(app::DefaultWidgetName(widget_));
}

void WidgetWindow::FocusControls() {
  if (!scene_hits_.empty()) AccessibleFocus(1);
}


void WidgetWindow::ApplyWidget(const config::Widget& widget, const config::Theme& theme) {
  if (!hwnd_) return;
  const bool material_changed = widget_.type != widget.type || widget_.material != widget.material ||
                                widget_.background_opacity != widget.background_opacity ||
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
    int64_t next_update_ms = 0;
    if (scene_provider_) {
      built = scene_provider_(&hits, &next_update_ms);
    } else {
      app::SceneContext context;
      context.widget = &widget_;
      context.theme = &theme_;
      context.data_snapshot = data_.get();
      context.plugin_scene = plugin_scene_.get();
      context.plugin_status = plugin_status_;
      context.now_unix_ms = NowUnixMs();
      built = app::BuildWidgetScene(context, &hits, &next_update_ms);
    }
    if (!edit_mode_ && GetFocus() == hwnd_ && !focused_action_.empty()) {
      const auto focused = std::find_if(hits.begin(), hits.end(), [this](const auto& hit) {
        return hit.action == focused_action_;
      });
      if (focused != hits.end()) {
        const scene::Color color = light_mode_ ? widget::RGBA(0x073B74FF)
                                               : widget::RGBA(0xD2E8FFFF);
        const double x = focused->x + 1;
        const double y = focused->y + 1;
        const double right = focused->x + focused->width - 1;
        const double bottom = focused->y + focused->height - 1;
        widget::AddLine(&built, x, y, right, y, 2, color);
        widget::AddLine(&built, x, bottom, right, bottom, 2, color);
        widget::AddLine(&built, x, y, x, bottom, 2, color);
        widget::AddLine(&built, right, y, right, bottom, 2, color);
      }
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
    const bool mono = UseFocusGlass(attention_away_, widget_.focus_glass && widget_.panel,
                      edit_mode_ || inline_editing_ || dragging_started_,pointer_inside_,GetFocus()==hwnd_);
    const bool has_background = (mono || config::ResolveMaterial(widget_, global_glass_.mode) != "solid") &&
                                wallpaper_ && widget_.panel && wallpaper_->available() &&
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
      if (mono) params.plain = false;
      if (widget_.type != config::WidgetType::kGlass) {
        params.tint = light_mode_ ? 0.10f : 0.12f;
        params.highlight = light_mode_ ? 0.62f : 0.72f;
      }
      glass = wallpaper_->PrepareGlass(screen_rect, static_cast<float>(dpi_), radius,
                                       params, &material_error);
    }
    const bool glass_drawn = glass != nullptr;
    if (mono) ApplyFocusGlass(built,width_dip,height_dip,light_mode_,glass_drawn);
    if (widget_.panel) {
      ok = surface_->DrawWithMaskedBackground(
          [&](ID2D1RenderTarget* target, std::string* draw_error) {
            if (!has_background) return true;
            if (glass) {
              // 原生玻璃输出形状 Alpha；背景透明度作为最终混合不透明度。
              const float glass_opacity =
                  mono ? 1.f : std::clamp(glass_params_.background_opacity, 0.0f, 1.0f);
              target->DrawBitmap(glass.Get(), D2D1::RectF(0, 0, static_cast<float>(width_dip),
                                  static_cast<float>(height_dip)), glass_opacity,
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
                 {"backend", wallpaper_ ? wallpaper_->glass_backend() : "none"},
                 {"source", wallpaper_ ? (wallpaper_->live_active() ? "live" : "static")
                                       : "none"},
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
                                : next_update_ms;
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
// 说明：非玻璃组件使用全局默认值；玻璃预览组件保留自己的 mode 开关，并在缺失
// 字段时回退到全局值。两者不会互相覆盖。
gfx::WallpaperBackdrop::GlassParams WidgetWindow::GlassSettings(
    const config::Widget& widget, const config::GlassPreferences* global) {
  const config::GlassPreferences defaults;
  const config::GlassPreferences& base = global ? *global : defaults;
  gfx::WallpaperBackdrop::GlassParams params;
  params.blur = static_cast<float>(base.blur);
  params.refraction = static_cast<float>(base.refraction);
  params.dispersion = static_cast<float>(base.dispersion);
  params.tint = static_cast<float>(base.tint);
  params.highlight = static_cast<float>(base.glare);
  params.glare = static_cast<float>(base.glare);
  params.ior = static_cast<float>(base.ior);
  params.fresnel = static_cast<float>(base.fresnel);
  params.light_angle = static_cast<float>(base.light_angle);
  params.exposure = static_cast<float>(base.exposure);
  params.background_opacity = static_cast<float>(base.background_opacity);
  params.plain = config::ResolveMaterial(widget, base.mode) == "plain";

  if (widget.background_opacity >= 0) {
    params.background_opacity = static_cast<float>(widget.background_opacity);
  }

  if (widget.type == config::WidgetType::kGlass) {
    const widget::Settings settings(widget);
    // 液态玻璃预览组件的 mode 是独立开关；不读取全局 mode。
    if (widget.material == "auto" || widget.material == "follow")
      params.plain = settings.GetString("mode", "glass", 12) == "plain";
    params.blur = static_cast<float>(settings.GetNumber("blur", base.blur, 0, 48));
    params.tint = static_cast<float>(settings.GetNumber("tint", base.tint, 0, 0.9));
    params.refraction =
        static_cast<float>(settings.GetNumber("refraction", base.refraction, 0, 48));
    params.dispersion =
        static_cast<float>(settings.GetNumber("dispersion", base.dispersion, 0, 8));
    params.highlight =
        static_cast<float>(settings.GetNumber("highlight", base.glare, 0, 1));
    params.glare = params.highlight;
    params.ior = static_cast<float>(settings.GetNumber("ior", base.ior, 1.0, 2.0));
    params.fresnel = static_cast<float>(settings.GetNumber("fresnel", base.fresnel, 0, 1));
    params.exposure =
        static_cast<float>(settings.GetNumber("exposure", base.exposure, -1, 1));
    params.light_angle =
        static_cast<float>(settings.GetNumber("light_angle", base.light_angle, 0, 360));
    if (widget.background_opacity < 0) {
      params.background_opacity = static_cast<float>(base.background_opacity);
    }
  }

  if (params.plain) {
    params.refraction = 0;
    params.dispersion = 0;
    params.highlight = 0;
    params.glare = 0;
    params.fresnel = 0;
  } else {
    params.tint *= 0.65f;
  }
  return params;
}

void WidgetWindow::SetGlobalGlass(const config::GlassPreferences& preferences) {
  global_glass_ = preferences;
  UpdateGlassSettings();
  RequestRender(0);
}

void WidgetWindow::UpdateGlassSettings() {
  glass_params_ = GlassSettings(widget_, &global_glass_);
  plain_glass_ = glass_params_.plain;
}

// 功能：创建或改变尺寸时在 UI 线程同步命中曲线和桌面窗口的外包区域。
// 只排除整像素透明的角落，部分覆盖像素仍由 D2D 抗锯齿。移动时复用区域。
void WidgetWindow::UpdateWindowShape() {
  window_shape_.Reset();
  SetWindowRgn(hwnd_, nullptr, TRUE);
  if (!widget_.panel) return;
  RECT client{};
  if (!GetClientRect(hwnd_, &client) || IsRectEmpty(&client)) return;
  const float scale = static_cast<float>(DpiScale());
  const float radius = std::max(ui::kWidgetCornerRadius, static_cast<float>(theme_.corner_radius));
  if (FAILED(ui::CreateBezierRoundedRect(
          device_->d2d_factory(), D2D1::RectF(0, 0, client.right / scale, client.bottom / scale),
          radius, &window_shape_))) return;
  const int w = client.right, h = client.bottom;
  const int limit = std::min({w / 2, h / 2, static_cast<int>(std::ceil(radius * scale))});
  HRGN region = CreateRectRgn(0, 0, w, h);
  if (!region) return;
  int x = limit;
  for (int y = 0; y < limit && x > 0; ++y) {
    // 在每个像素靠中心的一角采样；曲线单调，整段扫描只需约两倍半径次查询。
    while (x > 0) {
      BOOL inside = FALSE;
      if (FAILED(window_shape_->FillContainsPoint(
              D2D1::Point2F((x + .05f) / scale, (y + 1.05f) / scale),
              nullptr, .01f / scale, &inside))) {
        DeleteObject(region);
        return;
      }
      if (!inside) break;
      --x;
    }
    if (!x) break;
    for (int top : {y, h - 1 - y}) {
      for (int left : {0, w - x}) {
        HRGN corner = CreateRectRgn(left, top, left + x, top + 1);
        if (!corner || CombineRgn(region, region, corner, RGN_DIFF) == ERROR) {
          if (corner) DeleteObject(corner);
          DeleteObject(region);
          return;
        }
        DeleteObject(corner);
      }
    }
  }
  // 成功后区域归系统所有，失败则保留矩形窗口和精确的命中测试。
  if (!SetWindowRgn(hwnd_, region, TRUE)) DeleteObject(region);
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
  const std::string pressed = pressed_action_;
  const bool moved = was_dragging && (dragging_started_ ||
      std::abs(cursor.x - drag_start_cursor_.x) >= GetSystemMetrics(SM_CXDRAG) ||
      std::abs(cursor.y - drag_start_cursor_.y) >= GetSystemMetrics(SM_CYDRAG));
  const RECT final_rect = DragRect(cursor);
  if (was_dragging) EndDrag(false);
  SendPluginEvent(2, point.x / DpiScale(), point.y / DpiScale());
  if (moved && callbacks_.on_moved) {
    callbacks_.on_moved(this, final_rect);
  } else if (was_dragging && !moved && !edit_mode_ && callbacks_.on_hit_test &&
             (!scene_hits_.empty() || app::UsesDirectWidgetControls(widget_.type) ||
              (widget_.span_columns <= 2 && widget_.span_rows <= 2 &&
               widget_.type != config::WidgetType::kRect))) {
    if (pressed == SceneActionAt(point.x / DpiScale(), point.y / DpiScale())) {
      callbacks_.on_hit_test(this, point.x / DpiScale(), point.y / DpiScale());
    }
  }
}

void WidgetWindow::EndDrag(bool restore) {
  const bool redraw = dragging_started_;
  KillTimer(hwnd_, kDragRenderTimerId);
  drag_render_pending_ = false;
  drag_rendered_at_ = 0;
  dragging_ = false;
  pressed_action_.clear();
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
      if (!edit_mode_ && !touch_id_ && callbacks_.on_action &&
          widget_.type == config::WidgetType::kControlCenter) {
        const double x = hit_point.x / DpiScale(), y = hit_point.y / DpiScale();
        for (const auto& hit : scene_hits_) {
          if ((hit.action == "control.volume:" || hit.action == "brightness.set:") && x >= hit.x &&
              x < hit.x + hit.width && y >= hit.y && y < hit.y + hit.height) {
            slider_ = hit;
            slider_tick_ = 0;
            SetCapture(hwnd);
            UpdateSlider(x, false);
            return 0;
          }
        }
      }
      const bool compact_card = widget_.span_columns <= 2 && widget_.span_rows <= 2 &&
                                widget_.type != config::WidgetType::kRect;
      if (!edit_mode_) {
        LogDebug("window.click",
                 {{"widget", widget_.id},
                  {"x", std::to_string(hit_point.x)},
                  {"y", std::to_string(hit_point.y)}});
        const bool defer_click = widget_.draggable &&
            (compact_card || !scene_hits_.empty());
        if (!defer_click && callbacks_.on_hit_test &&
            callbacks_.on_hit_test(this, hit_point.x / DpiScale(), hit_point.y / DpiScale())) {
          return 0;
        }
      } else {
        SetFocus(hwnd);
      }
      if (widget_.draggable) {
        pressed_action_ = SceneActionAt(hit_point.x / DpiScale(), hit_point.y / DpiScale());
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
    case WM_MOUSELEAVE:
      pointer_inside_ = false;
      if (attention_away_ && widget_.focus_glass) RequestRender(0);
      return 0;
    case WM_MOUSEMOVE: {
      if (!pointer_inside_ && widget_.input != config::InputMode::kNone) {
        TRACKMOUSEEVENT track{sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0};
        pointer_inside_ = TrackMouseEvent(&track) != FALSE;
        if (pointer_inside_ && attention_away_ && widget_.focus_glass) RequestRender(0);
      }
      if (!slider_.action.empty()) {
        UpdateSlider(GET_X_LPARAM(lparam) / DpiScale(), !(wparam & MK_LBUTTON));
        return 0;
      }
      // 拖动滑块时不触发整个窗口的位置调整。
      if (dragging_ && !touch_id_) {
        POINT cursor{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        if (ClientToScreen(hwnd, &cursor)) MoveDrag(cursor);
      }
      return 0;
    }
    case WM_LBUTTONUP: {
      if (!slider_.action.empty()) {
        UpdateSlider(GET_X_LPARAM(lparam) / DpiScale(), true);
        return 0;
      }
      if (desktop_release_polled_) {
        desktop_release_polled_ = false;
        return 0;
      }
      POINT cursor{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      if (ClientToScreen(hwnd, &cursor)) ReleaseDrag(cursor);
      return 0;
    }
    case WM_CANCELMODE:
      if (!slider_.action.empty()) {
        slider_ = {};
        if (GetCapture() == hwnd) ReleaseCapture();
      }
      if (dragging_ || touch_id_) EndDrag(true);
      return 0;
    case WM_CAPTURECHANGED:
      slider_ = {};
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
      if (!edit_mode_ && widget_.input == config::InputMode::kNone) return HTTRANSPARENT;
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
    case WM_WINDOWPOSCHANGING: {
      // Explorer 子窗口的旧客户区可能含桌面或相邻组件的像素，移动和吸附均禁止位块复制。
      auto* pos = reinterpret_cast<WINDOWPOS*>(lparam);
      if (pos && (!(pos->flags & SWP_NOMOVE) || !(pos->flags & SWP_NOSIZE)))
        pos->flags |= SWP_NOCOPYBITS;
      break;
    }
    case WM_WINDOWPOSCHANGED:
      return DefWindowProcW(hwnd, message, wparam, lparam);
    case WM_GETOBJECT: {
      if (static_cast<LONG>(lparam) != OBJID_CLIENT) break;
      Microsoft::WRL::ComPtr<IAccessible> accessible;
      if (SUCCEEDED(ui::CreateAccessible(this, &accessible))) {
        return LresultFromObject(IID_IAccessible, wparam, accessible.Get());
      }
      break;
    }
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
      RequestRender(0);
      return 0;
    case WM_MOUSEWHEEL:
      if (!edit_mode_ && callbacks_.on_action &&
          widget_.type == config::WidgetType::kControlCenter) {
        POINT pt{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        ScreenToClient(hwnd, &pt);
        const auto id = SceneActionAt(pt.x / DpiScale(), pt.y / DpiScale());
        const bool up = GET_WHEEL_DELTA_WPARAM(wparam) > 0;
        if (id == "control.volume:" || id == "brightness.set:") {
          callbacks_.on_action(this, id == "control.volume:"
                                         ? (up ? "control.volume_up" : "control.volume_down")
                                         : (up ? "brightness.up" : "brightness.down"));
          return 0;
        }
      }
      if (config::IsStack(widget_.type) && !edit_mode_ && callbacks_.on_action) {
        callbacks_.on_action(this, GET_WHEEL_DELTA_WPARAM(wparam) > 0 ? "stack.prev" : "stack.next");
        return 0;
      }
      break;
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
      if (wparam == VK_TAB && !scene_hits_.empty()) {
        const auto current = std::find_if(scene_hits_.begin(), scene_hits_.end(),
            [this](const auto& hit) { return hit.action == focused_action_; });
        const int count = AccessibleChildCount();
        const bool backward = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        const int index = current == scene_hits_.end() ? (backward ? count - 1 : 0)
            : (static_cast<int>(current - scene_hits_.begin()) + (backward ? -1 : 1) + count) % count;
        AccessibleFocus(index + 1);
      } else if (wparam == VK_RETURN || wparam == VK_SPACE) {
        const auto current = std::find_if(scene_hits_.begin(), scene_hits_.end(),
            [this](const auto& hit) { return hit.action == focused_action_; });
        if (current != scene_hits_.end()) {
          AccessibleInvoke(static_cast<int>(current - scene_hits_.begin()) + 1);
        }
      } else if (config::IsStack(widget_.type) && callbacks_.on_action) {
        if (wparam == VK_LEFT) callbacks_.on_action(this, "stack.prev");
        if (wparam == VK_RIGHT) callbacks_.on_action(this, "stack.next");
      } else if (widget_.type == config::WidgetType::kGame2048 && callbacks_.on_action) {
        if (wparam == VK_LEFT) callbacks_.on_action(this, "g2048.left");
        if (wparam == VK_RIGHT) callbacks_.on_action(this, "g2048.right");
        if (wparam == VK_UP) callbacks_.on_action(this, "g2048.up");
        if (wparam == VK_DOWN) callbacks_.on_action(this, "g2048.down");
      }
      return 0;
    default:
      break;
  }
  return DefWindowProcW(hwnd, message, wparam, lparam);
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
    built = scene_provider_(nullptr, nullptr);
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
