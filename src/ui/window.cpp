/*
 * 功能：自绘顶层窗口的窗口过程、组合目标、DPI/Resize、材质和输入分发。
 * 主要函数：Create、PaintFrame、HandleMessage、ApplyThemeInternal。
 * 生命周期：窗口拥有 Surface、Canvas 与 DWrite/D2D 借用引用；派生窗口
 * 必须在销毁前释放自己的子资源，绘制只在 UI 线程进行。
 */
#include "ui/window.h"

#include <d2d1helper.h>
#include <windowsx.h>
#include <shellscalingapi.h>
#include "i18n/localization.h"

#include <algorithm>
#include <cmath>

#include "common/log.h"
#include "common/path.h"
#include "common/strings.h"
#include "ui/controls.h"

namespace dw::ui {
namespace {

std::filesystem::path DefaultTokensPath() {
  std::filesystem::path base = path::ExecutableDirectory();
  return base / L"resources" / L"design_tokens.json";
}

// 功能：判断当前前台窗口是否为本窗口或本窗口的 owner 链上的内部窗口。
// 只沿显式 owner/root owner 关系判断，不把任意同进程窗口视作激活。
bool IsInternalForeground(HWND hwnd) {
  if (!hwnd) return false;
  HWND foreground = GetForegroundWindow();
  for (int depth = 0; foreground && depth < 8; ++depth) {
    if (foreground == hwnd) return true;
    HWND owner = GetWindow(foreground, GW_OWNER);
    if (!owner) {
      HWND root_owner = GetAncestor(foreground, GA_ROOTOWNER);
      owner = root_owner != foreground ? root_owner : nullptr;
    }
    if (!owner) break;
    foreground = owner;
  }
  return false;
}

}  // namespace

Window::Window() = default;
Window::~Window() { Destroy(); }

bool Window::Create(HWND owner, const Options& options, std::string* error) {
  if (hwnd_) return true;
  owner_ = owner;
  options_ = options;
  min_width_dip_ = std::max(320, options.min_width_dip);
  min_height_dip_ = std::max(240, options.min_height_dip);
  std::string token_warning;
  const std::filesystem::path token_path =
      options.tokens_path.empty() ? DefaultTokensPath() : options.tokens_path;
  tokens_ = LoadTokensOnce(token_path, &token_warning);
  if (!token_warning.empty()) LogWarn("ui.tokens.fallback", {{"reason", token_warning}});
  theme_ = ResolveTheme(tokens_, ThemePreference::kSystem, "");
  const bool try_composition = options.render_device != nullptr;
  std::string first_error;
  if (!CreateNativeWindow(owner, try_composition, &first_error)) {
    if (error) *error = first_error;
    return false;
  }
  if (!InitializeRenderer(&first_error)) {
    // 合成不可用时重建普通窗口，使用 D2D HWND 目标；材质降级为实色。
    if (try_composition) {
      DestroyWindow(hwnd_);
      hwnd_ = nullptr;
      composition_ = false;
      if (!CreateNativeWindow(owner, false, error)) return false;
      if (!InitializeRenderer(error)) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
        return false;
      }
    } else {
      if (error) *error = first_error;
      DestroyWindow(hwnd_);
      hwnd_ = nullptr;
      return false;
    }
  }
  created_ = true;
  ApplyThemeInternal();
  ShowWindow(hwnd_, SW_SHOWNORMAL);
  UpdateWindow(hwnd_);
  return true;
}

bool Window::CreateNativeWindow(HWND owner, bool composition, std::string* error) {
  composition_ = composition;
  if (!options_.class_name) {
    if (error) *error = "ui window class name is empty";
    return false;
  }
  WNDCLASSEXW window_class{};
  window_class.cbSize = sizeof(window_class);
  window_class.style = CS_HREDRAW | CS_VREDRAW;
  window_class.lpfnWndProc = WindowProc;
  window_class.hInstance = GetModuleHandleW(nullptr);
  window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  window_class.hbrBackground = nullptr;
  window_class.lpszClassName = options_.class_name;
  RegisterClassExW(&window_class);  // 同一进程重复注册时由系统返回已存在。
  const UINT dpi = owner ? GetDpiForWindow(owner) : GetDpiForSystem();
  dpi_ = dpi ? static_cast<float>(dpi) : 96.0f;
  const int width_px = MulDiv(options_.width_dip, static_cast<int>(dpi_), 96);
  const int height_px = MulDiv(options_.height_dip, static_cast<int>(dpi_), 96);
  RECT work{};
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
  const int width = std::min(width_px, static_cast<int>(work.right - work.left) - 24);
  const int height = std::min(height_px, static_cast<int>(work.bottom - work.top) - 24);
  const int left = work.left + (static_cast<int>(work.right - work.left) - width) / 2;
  const int top = work.top + (static_cast<int>(work.bottom - work.top) - height) / 2;
  DWORD ex_style = WS_EX_APPWINDOW;
  if (composition_) ex_style |= WS_EX_NOREDIRECTIONBITMAP;
  const DWORD style = WS_POPUP | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX |
                      WS_CLIPCHILDREN;
  hwnd_ = CreateWindowExW(ex_style, options_.class_name, options_.title.c_str(), style, left,
                          top, std::max(1, width), std::max(1, height), owner, nullptr,
                          GetModuleHandleW(nullptr), this);
  if (!hwnd_) {
    if (error) *error = "CreateWindowExW 失败: " + Win32ErrorText(GetLastError());
    return false;
  }
  dpi_ = static_cast<float>(GetDpiForWindow(hwnd_));
  if (dpi_ <= 0.0f) dpi_ = 96.0f;
  return true;
}

bool Window::InitializeRenderer(std::string* error) {
  if (composition_) {
    if (!options_.render_device) {
      if (error) *error = "composition 需要 RenderDevice";
      return false;
    }
    RECT client{};
    GetClientRect(hwnd_, &client);
    std::string surface_error;
    surface_ = gfx::CreateCompositionSurface(*options_.render_device, hwnd_,
                                             std::max<LONG>(1, client.right),
                                             std::max<LONG>(1, client.bottom), dpi_,
                                             &surface_error);
    if (!surface_) {
      if (error) *error = "创建 DirectComposition 目标失败: " + surface_error;
      return false;
    }
    dwrite_ = options_.render_device->dwrite_factory();
    d2d_factory_ = options_.render_device->d2d_factory();
    if (!dwrite_ || !d2d_factory_) {
      if (error) *error = "渲染设备缺少 DWrite/D2D 工厂";
      return false;
    }
  } else {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                                 d2d_factory_.GetAddressOf()))) {
      if (error) *error = "Create D2D factory 失败";
      return false;
    }
    Microsoft::WRL::ComPtr<IUnknown> dwrite_unknown;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   &dwrite_unknown)) ||
        FAILED(dwrite_unknown.As(&dwrite_))) {
      if (error) *error = "Create DWrite factory 失败";
      return false;
    }
    RECT client{};
    GetClientRect(hwnd_, &client);
    const D2D1_SIZE_U size = D2D1::SizeU(std::max<LONG>(1, client.right),
                                         std::max<LONG>(1, client.bottom));
    const D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), dpi_, dpi_);
    const D2D1_HWND_RENDER_TARGET_PROPERTIES hwnd_properties =
        D2D1::HwndRenderTargetProperties(hwnd_, size, D2D1_PRESENT_OPTIONS_NONE);
    if (FAILED(d2d_factory_->CreateHwndRenderTarget(properties, hwnd_properties,
                                                    &hwnd_target_))) {
      if (error) *error = "CreateHwndRenderTarget 失败";
      return false;
    }
    canvas_ = std::make_unique<Canvas>(hwnd_target_.Get(), dwrite_.Get(), tokens_);
  }
  return true;
}

void Window::ReleaseRenderer() {
  canvas_.reset();
  hwnd_target_.Reset();
  if (surface_) {
    surface_.reset();
  }
  dwrite_.Reset();
  d2d_factory_.Reset();
}

void Window::Destroy() {
  if (hwnd_) {
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
  }
  ReleaseRenderer();
  created_ = false;
}

bool Window::visible() const { return hwnd_ && IsWindowVisible(hwnd_) == TRUE; }

std::wstring Window::AccessibleWindowName() const {
  if (!hwnd_) return {};
  const int length = GetWindowTextLengthW(hwnd_);
  std::wstring text(static_cast<size_t>(std::max(0, length)) + 1, L'\0');
  if (length > 0) GetWindowTextW(hwnd_, text.data(), length + 1);
  text.resize(static_cast<size_t>(std::max(0, length)));
  return text;
}

const char* Window::backend_name() const {
  if (surface_) return surface_->backend_name();
  return hwnd_target_ ? "d2d-hwnd" : "uninitialized";
}

void Window::SetTitle(const std::wstring& title) {
  options_.title = title;
  if (hwnd_) SetWindowTextW(hwnd_, title.c_str());
  Invalidate();
}

void Window::SetTheme(ThemePreference preference, const std::string& accent_hex) {
  theme_ = ResolveTheme(tokens_, preference, accent_hex);
  ApplyThemeInternal();
  OnThemeChanged();
  Invalidate();
}

void Window::ApplyThemeInternal() {
  LogInfo("ui.theme", {{"backend", backend_name()},
                       {"theme", theme_.id},
                       {"dark", theme_.dark ? "true" : "false"}});
}

void Window::Invalidate() {
  if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void Window::SetMinimumSize(int width_dip, int height_dip) {
  min_width_dip_ = std::max(320, width_dip);
  min_height_dip_ = std::max(240, height_dip);
}

void Window::SetCaptureLayout(float width_dip, float height_dip) {
  chrome_ = LayoutChrome(width_dip, tokens_, options_.inset_sidebar);
  body_rect_ = RectF{0.0f, options_.inset_sidebar ? 0.f : tokens_.sizes.titlebar, width_dip, height_dip};
}

float Window::ToDipX(int px) const { return static_cast<float>(px) * 96.0f / dpi_; }
float Window::ToDipY(int px) const { return static_cast<float>(px) * 96.0f / dpi_; }
int Window::ToPx(float dip) const {
  return static_cast<int>(std::lround(dip * dpi_ / 96.0f));
}

void Window::PaintFrame() {
  if (!hwnd_ || painting_) return;
  if (IsIconic(hwnd_)) return;
  RECT client{};
  GetClientRect(hwnd_, &client);
  if (client.right <= 0 || client.bottom <= 0) return;
  painting_ = true;
  PAINTSTRUCT paint{};
  BeginPaint(hwnd_, &paint);
  const float width = ToDipX(client.right);
  const float height = ToDipY(client.bottom);
  chrome_ = LayoutChrome(width, tokens_, options_.inset_sidebar);
  body_rect_ = RectF{0.0f, options_.inset_sidebar ? 0.f : tokens_.sizes.titlebar, width, height};
  auto draw = [this](ID2D1RenderTarget* target, std::string* error) {
    if (!target) {
      if (error) *error = "null render target";
      return false;
    }
    if (!canvas_ || canvas_->target() != target) {
      canvas_ = std::make_unique<Canvas>(target, dwrite_.Get(), tokens_);
    }
    const RectF size = body_rect_;
    const RectF window_rect{0.0f, 0.0f, size.right, size.bottom};
    const Color background = theme_.palette.window;
    if (surface_) {
      canvas_->Clear(Color{0.0f, 0.0f, 0.0f, 0.0f});
    } else {
      canvas_->Clear(background);
    }
    canvas_->PushRoundClip(window_rect, tokens_.radii.window);
    if (surface_) {
      canvas_->FillRoundRect(window_rect, tokens_.radii.window, background);
    }
    OnPaint(*canvas_);
    if (!options_.inset_sidebar) DrawDivider(*canvas_, theme_.palette, 0.0f, size.right, tokens_.sizes.titlebar - 0.5f);
    DrawChrome(*canvas_, theme_.palette, tokens_, chrome_, options_.inset_sidebar ? L"" : options_.title, active_,
               IsZoomed(hwnd_) == TRUE, group_hover_, hot_action_, pressed_action_);
    if (tile_open_) DrawTileMenu(*canvas_,tile_hot_);
    canvas_->StrokeRoundRect(window_rect.Inset(.5f),tokens_.radii.window,Color{0,0,0,.72f},1);
    canvas_->StrokeRoundRect(window_rect.Inset(1.5f),tokens_.radii.window-1,Color{1,1,1,.13f},1);
    canvas_->PopRoundClip();
    return true;
  };
  if (surface_) {
    std::string error;
    if (!surface_->DrawCallbackFrame(draw, &error)) {
      LogWarn("ui.frame.failed", {{"error", error}, {"backend", backend_name()}});
    }
  } else if (hwnd_target_) {
    hwnd_target_->BeginDraw();
    hwnd_target_->SetDpi(dpi_, dpi_);
    std::string error;
    const bool ok = draw(hwnd_target_.Get(), &error);
    const HRESULT end = hwnd_target_->EndDraw();
    if (!ok || FAILED(end)) {
      LogWarn("ui.frame.failed", {{"error", error}, {"hresult", HresultText(end)}});
      if (end == D2DERR_RECREATE_TARGET) {
        ReleaseRenderer();
        std::string recreate_error;
        if (!InitializeRenderer(&recreate_error)) {
          LogError("ui.renderer.recreate_failed", {{"error", recreate_error}});
        }
      }
    }
  }
  EndPaint(hwnd_, &paint);
  painting_ = false;
}

void Window::ResizeRenderer() {
  if (!hwnd_) return;
  RECT client{};
  GetClientRect(hwnd_, &client);
  if (client.right <= 0 || client.bottom <= 0) return;
  canvas_.reset();
  std::string error;
  if (surface_) {
    if (!surface_->Resize(static_cast<UINT>(client.right), static_cast<UINT>(client.bottom), dpi_,
                          &error)) {
      LogWarn("ui.resize.failed", {{"error", error}});
    }
  } else if (hwnd_target_) {
    const HRESULT hr = hwnd_target_->Resize(
        D2D1::SizeU(static_cast<UINT32>(client.right), static_cast<UINT32>(client.bottom)));
    if (FAILED(hr)) LogWarn("ui.resize.failed", {{"error", HresultText(hr)}});
    hwnd_target_->SetDpi(dpi_, dpi_);
    canvas_ = std::make_unique<Canvas>(hwnd_target_.Get(), dwrite_.Get(), tokens_);
  }
}

void Window::UpdateCursor() {
  if (!hwnd_) return;
  POINT point{};
  GetCursorPos(&point);
  ScreenToClient(hwnd_, &point);
  const float x = ToDipX(point.x);
  const float y = ToDipY(point.y);
  const bool hand = group_hover_ || WantsHandCursor(x, y);
  SetCursor(LoadCursorW(nullptr, hand ? IDC_HAND : IDC_ARROW));
}

namespace {
constexpr UINT_PTR kTileTimer=0x9401;
constexpr RectF kTileMenu{45,46,243,222};
RectF TileCell(int i) {
  if (i==8) return {54,188,234,216};
  const float x=55+45.f*(i%4),y=i<4 ? 72.f : 145.f;
  return {x,y,x+42,y+37};
}
int TileAt(float x,float y) {
  for (int i=0;i<=8;++i) if (TileCell(i).Contains(x,y)) return i;
  return -1;
}
BOOL CALLBACK CollectDisplays(HMONITOR monitor,HDC,LPRECT,LPARAM data) {
  reinterpret_cast<std::vector<HMONITOR>*>(data)->push_back(monitor);
  return TRUE;
}
}

// 使用目标屏幕的实际工作区，跨屏时按目标 DPI 检查最小尺寸。
bool Window::TileTarget(int slot,RECT* result) const {
  auto monitor=MonitorFromWindow(hwnd_,MONITOR_DEFAULTTONEAREST);
  if (slot==8) {
    std::vector<HMONITOR> monitors;
    EnumDisplayMonitors(nullptr,nullptr,CollectDisplays,reinterpret_cast<LPARAM>(&monitors));
    if (monitors.size()<2) return false;
    auto it=std::find(monitors.begin(),monitors.end(),monitor);
    monitor=it==monitors.end() || ++it==monitors.end() ? monitors.front() : *it;
  }
  MONITORINFO info{};
  info.cbSize=sizeof(info);
  if (!GetMonitorInfoW(monitor,&info)) return false;
  UINT dx=static_cast<UINT>(dpi_),dy=dx;
  if (FAILED(GetDpiForMonitor(monitor,MDT_EFFECTIVE_DPI,&dx,&dy))) dx=dy=static_cast<UINT>(dpi_);
  if (!TileBounds(info.rcWork,slot,MulDiv(min_width_dip_,dx,96),MulDiv(min_height_dip_,dy,96),result)) return false;
  if (slot==8) {
    RECT source{};
    GetWindowRect(hwnd_,&source);
    const LONG width=std::min(result->right-result->left,static_cast<LONG>(MulDiv(source.right-source.left,dx,static_cast<int>(dpi_))));
    const LONG height=std::min(result->bottom-result->top,static_cast<LONG>(MulDiv(source.bottom-source.top,dy,static_cast<int>(dpi_))));
    result->left+=(result->right-result->left-width)/2;
    result->top+=(result->bottom-result->top-height)/2;
    result->right=result->left+width;
    result->bottom=result->top+height;
  }
  return true;
}

void Window::CloseTiles() {
  KillTimer(hwnd_,kTileTimer);
  if (tile_open_) {
    tile_open_=false;
    tile_hot_=tile_pressed_=-1;
    Invalidate();
  }
}
void Window::ApplyTile(int slot) {
  RECT r{};
  if (!TileTarget(slot,&r)) return;
  CloseTiles();
  if (IsZoomed(hwnd_)) ShowWindow(hwnd_,SW_RESTORE);
  SetWindowPos(hwnd_,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);
}

void Window::DrawTileMenu(Canvas& canvas,int hot) {
  const auto& p=theme_.palette;
  const bool zh=i18n::CurrentLocale()==i18n::Locale::kZhCN;
  canvas.FillRoundRect(kTileMenu.Inset(-2),14,Color{0,0,0,.28f});
  canvas.FillRoundRect(kTileMenu,12,WithAlpha(p.sidebar,.99f));
  canvas.DrawLine(66,46,73,38,p.border,1);
  canvas.DrawLine(73,38,80,46,p.border,1);
  for (float line=0;line<=8;++line)
    canvas.DrawLine(73-line*.88f,39+line,73+line*.88f,39+line,p.sidebar,1.4f);
  canvas.StrokeRoundRect(kTileMenu.Inset(.5f),12,WithAlpha(p.border,.72f),1);
  auto text=CaptionStyle(tokens_);
  text.size=11;
  canvas.DrawText(zh ? L"移动与调整大小" : L"Move and resize",{60,52,234,73},text,p.secondary);
  canvas.DrawLine(60,116,228,116,p.divider,1);
  canvas.DrawText(zh ? L"四分屏" : L"Quarters",{60,120,234,144},text,p.secondary);
  for (int i=0;i<=8;++i) {
    RECT target{};
    const bool enabled=TileTarget(i,&target);
    const auto ink=enabled ? p.text : WithAlpha(p.text,.3f);
    const auto cell=TileCell(i);
    if (i==hot && enabled) canvas.FillRoundRect(cell,7,p.hover);
    if (i==8) {
      text.align=TextAlign::kCenter;
      canvas.DrawText(zh ? L"移至下一台显示器" : L"Move to next display",cell,text,ink);
      continue;
    }
    const auto c=cell.Center();
    canvas.StrokeRoundRect({c.x-12,c.y-9,c.x+12,c.y+9},3,ink,1.5f);
    RECT fill{};
    TileBounds({0,0,20,14},i,0,0,&fill);
    canvas.FillRoundRect({c.x-10+fill.left,c.y-7+fill.top,c.x-10+fill.right,c.y-7+fill.bottom},1.4f,ink);
  }
}

void Window::PerformChromeAction(ChromeAction action) {
  switch (action) {
    case ChromeAction::kClose: PostMessageW(hwnd_, WM_CLOSE, 0, 0); break;
    case ChromeAction::kMinimize: ShowWindow(hwnd_, SW_MINIMIZE); break;
    case ChromeAction::kMaximize:
      ShowWindow(hwnd_, IsZoomed(hwnd_) ? SW_RESTORE : SW_MAXIMIZE);
      break;
    case ChromeAction::kMenu: {
      POINT point{};
      GetCursorPos(&point);
      ShowSystemMenu(hwnd_, point.x, point.y);
      break;
    }
    case ChromeAction::kNone: break;
  }
}

LRESULT CALLBACK Window::WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
    auto* self = static_cast<Window*>(create->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    if (self) self->hwnd_ = hwnd;
  }
  auto* self = reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (self) return self->HandleMessage(hwnd, message, wparam, lparam);
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT Window::HandleMessage(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case WM_NCCALCSIZE:
      return HandleNcCalcSize(hwnd, wparam, lparam);
    case WM_NCHITTEST: {
      POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      ScreenToClient(hwnd, &point);
      RECT client{};
      GetClientRect(hwnd, &client);
      chrome_ = LayoutChrome(ToDipX(client.right), tokens_, options_.inset_sidebar);
      const float x=ToDipX(point.x), y=ToDipY(point.y);
      const auto hit=HitTestFrame(hwnd,chrome_,x,y,ToDipY(client.bottom));
      if (hit==HTCAPTION && (HeaderControl(x,y) || (tile_open_ && kTileMenu.Inset(-18).Contains(x,y)))) return HTCLIENT;
      return hit;
    }
    case WM_NCACTIVATE:
      // 内部 EDIT/对话框/菜单拥有前台时，标题栏仍保持激活外观。
      active_ = IsInternalForeground(hwnd);
      InvalidateRect(hwnd, nullptr, FALSE);
      return TRUE;
    case WM_NCPAINT:
      return 0;
    case WM_ACTIVATE:
      if (LOWORD(wparam)==WA_INACTIVE) CloseTiles();
      active_ = IsInternalForeground(hwnd);
      InvalidateRect(hwnd, nullptr, FALSE);
      break;
    case WM_GETMINMAXINFO: {
      auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
      info->ptMinTrackSize.x = ToPx(static_cast<float>(min_width_dip_));
      info->ptMinTrackSize.y = ToPx(static_cast<float>(min_height_dip_));
      return 0;
    }
    case WM_SIZE:
      if (wparam == SIZE_MINIMIZED) {
        OnMinimized();
        return 0;
      }
      ResizeRenderer();
      OnResize();
      if (wparam == SIZE_RESTORED || wparam == SIZE_MAXIMIZED) OnRestored();
      Invalidate();
      return 0;
    case WM_DPICHANGED: {
      dpi_ = static_cast<float>(HIWORD(wparam));
      if (dpi_ <= 0.0f) dpi_ = 96.0f;
      const RECT* suggested = reinterpret_cast<const RECT*>(lparam);
      if (suggested) {
        RECT target = *suggested;
        MONITORINFO monitor{};
        monitor.cbSize = sizeof(monitor);
        if (GetMonitorInfoW(MonitorFromRect(&target, MONITOR_DEFAULTTONEAREST), &monitor)) {
          const int work_width = monitor.rcWork.right - monitor.rcWork.left;
          const int work_height = monitor.rcWork.bottom - monitor.rcWork.top;
          int width = std::min<int>(target.right - target.left, work_width);
          int height = std::min<int>(target.bottom - target.top, work_height);
          if (target.right > monitor.rcWork.right) {
            target.left = std::max<LONG>(monitor.rcWork.left,
                                         monitor.rcWork.right - width);
          }
          if (target.bottom > monitor.rcWork.bottom) {
            target.top = std::max<LONG>(monitor.rcWork.top,
                                        monitor.rcWork.bottom - height);
          }
          if (target.left < monitor.rcWork.left) target.left = monitor.rcWork.left;
          if (target.top < monitor.rcWork.top) target.top = monitor.rcWork.top;
          target.right = target.left + width;
          target.bottom = target.top + height;
        }
        SetWindowPos(hwnd, nullptr, target.left, target.top, target.right - target.left,
                     target.bottom - target.top, SWP_NOZORDER | SWP_NOACTIVATE);
      }
      ResizeRenderer();
      ApplyThemeInternal();
      OnDpiChanged();
      Invalidate();
      return 0;
    }
    case WM_PAINT:
      PaintFrame();
      return 0;
    case WM_ERASEBKGND:
      return 1;
    case WM_TIMER:
      if (wparam==kTileTimer) {
        KillTimer(hwnd,kTileTimer);
        if (hot_action_==ChromeAction::kMaximize && CanTile() && !GetCapture()) {
          tile_open_=true;
          Invalidate();
        }
        return 0;
      }
      break;
    case WM_MOUSEMOVE: {
      const float x = ToDipX(GET_X_LPARAM(lparam));
      const float y = ToDipY(GET_Y_LPARAM(lparam));
      if (!tracking_leave_) {
        TRACKMOUSEEVENT track{};
        track.cbSize = sizeof(track);
        track.dwFlags = TME_LEAVE;
        track.hwndTrack = hwnd;
        TrackMouseEvent(&track);
        tracking_leave_ = true;
      }
      const bool in_group = chrome_.group.Inset(-4.0f).Contains(x, y);
      const ChromeAction hot = in_group ? HitTestChrome(chrome_, x, y) : ChromeAction::kNone;
      if (tile_open_ && kTileMenu.Inset(-18).Contains(x,y) && hot==ChromeAction::kNone) {
        const int slot=TileAt(x,y);
        if (tile_hot_!=slot) { tile_hot_=slot; Invalidate(); }
        return 0;
      }
      if (in_group != group_hover_ || hot != hot_action_) {
        if (hot==ChromeAction::kMaximize && options_.tiling && CanTile()) SetTimer(hwnd,kTileTimer,420,nullptr);
        else CloseTiles();
        group_hover_ = in_group;
        hot_action_ = hot;
        Invalidate();
      }
      UpdateCursor();
      OnMouseMove(x, y, (wparam & MK_LBUTTON) != 0);
      return 0;
    }
    case WM_MOUSELEAVE:
      CloseTiles();
      tracking_leave_ = false;
      if (group_hover_) {
        group_hover_ = false;
        hot_action_ = ChromeAction::kNone;
        Invalidate();
      }
      OnMouseMove(-1.0f, -1.0f, false);
      return 0;
    case WM_LBUTTONDOWN: {
      const float x = ToDipX(GET_X_LPARAM(lparam));
      const float y = ToDipY(GET_Y_LPARAM(lparam));
      if (tile_open_ && kTileMenu.Contains(x,y)) {
        tile_pressed_=TileAt(x,y);
        return 0;
      }
      CloseTiles();
      const ChromeAction action = HitTestChrome(chrome_, x, y);
      if (action != ChromeAction::kNone) {
        pressed_action_ = action;
        SetCapture(hwnd);
        Invalidate();
        return 0;
      }
      OnMouseDown(x, y, 0);
      return 0;
    }
    case WM_LBUTTONUP: {
      const float x = ToDipX(GET_X_LPARAM(lparam));
      const float y = ToDipY(GET_Y_LPARAM(lparam));
      if (tile_open_) {
        const int slot=TileAt(x,y);
        if (slot>=0 && tile_pressed_==slot) ApplyTile(slot);
        tile_pressed_=-1;
        return 0;
      }
      if (pressed_action_ != ChromeAction::kNone) {
        const ChromeAction action = HitTestChrome(chrome_, x, y);
        const ChromeAction pressed = pressed_action_;
        pressed_action_ = ChromeAction::kNone;
        ReleaseCapture();
        if (action == pressed) PerformChromeAction(pressed);
        Invalidate();
        return 0;
      }
      OnMouseUp(x, y, 0);
      return 0;
    }
    case WM_LBUTTONDBLCLK:
      OnMouseDoubleClick(ToDipX(GET_X_LPARAM(lparam)), ToDipY(GET_Y_LPARAM(lparam)));
      return 0;
    case WM_RBUTTONUP:
      OnMessage(message, wparam, lparam);
      return 0;
    case WM_COMMAND:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC:
      return OnMessage(message, wparam, lparam);
    case WM_MOUSEWHEEL: {
      POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      ScreenToClient(hwnd, &point);
      OnMouseWheel(ToDipX(point.x), ToDipY(point.y), GET_WHEEL_DELTA_WPARAM(wparam));
      return 0;
    }
    case WM_SETCURSOR:
      UpdateCursor();
      return TRUE;
    case WM_CAPTURECHANGED:
      if (pressed_action_ != ChromeAction::kNone) {
        pressed_action_ = ChromeAction::kNone;
        Invalidate();
      }
      return 0;
    case WM_KEYDOWN:
      if (options_.tiling && CanTile() && wparam==VK_F10 && (GetKeyState(VK_CONTROL)&0x8000)) {
        tile_open_=true; tile_hot_=0; Invalidate(); return 0;
      }
      if (tile_open_) {
        if (wparam==VK_ESCAPE) CloseTiles();
        else if (wparam==VK_RETURN || wparam==VK_SPACE) ApplyTile(tile_hot_);
        else if (wparam==VK_LEFT || wparam==VK_RIGHT || wparam==VK_UP || wparam==VK_DOWN || wparam==VK_TAB) {
          const int delta=wparam==VK_UP ? -4 : wparam==VK_DOWN ? 4 : wparam==VK_LEFT ? -1 : 1;
          tile_hot_=(std::max(0,tile_hot_)+delta+9)%9;
          Invalidate();
        }
        return 0;
      }
      if (OnKeyDown(static_cast<UINT>(wparam), static_cast<UINT>(lparam & 0xFFFF),
                    static_cast<UINT>(lparam))) {
        return 0;
      }
      return DefWindowProcW(hwnd, message, wparam, lparam);
    case WM_CLOSE:
      if (OnClose()) return 0;
      if (options_.close_hides) {
        ShowWindow(hwnd, SW_HIDE);
      } else {
        DestroyWindow(hwnd);
      }
      return 0;
    case WM_GETOBJECT: {
      if (static_cast<LONG>(lparam) == OBJID_CLIENT) {
        Microsoft::WRL::ComPtr<IAccessible> accessible;
        if (SUCCEEDED(CreateAccessible(this, &accessible))) {
          const LRESULT result = LresultFromObject(IID_IAccessible, wparam, accessible.Get());
          if (result != 0) return result;
        }
      }
      break;
    }
    case WM_NCRBUTTONUP: {
      const int hit = static_cast<int>(wparam);
      if (hit == HTCAPTION) {
        ShowSystemMenu(hwnd, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
        return 0;
      }
      break;
    }
    case WM_DESTROY:
      ReleaseRenderer();
      OnDestroyed();
      hwnd_ = nullptr;
      created_ = false;
      return 0;
    case WM_NCDESTROY:
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
      return 0;
    default:
      break;
  }
  const LRESULT custom = OnMessage(message, wparam, lparam);
  if (custom != 0) return custom;
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

bool Window::ComposeFrame(const gfx::Surface::DrawCallback& callback, std::string* error) {
  if (!callback) {
    if (error) *error = "composition callback empty";
    return false;
  }
  if (surface_) return surface_->DrawCallbackFrame(callback, error);
  if (!hwnd_target_) {
    if (error) *error = "window has no render target";
    return false;
  }
  hwnd_target_->BeginDraw();
  hwnd_target_->SetDpi(dpi_, dpi_);
  const bool painted = callback(hwnd_target_.Get(), error);
  const HRESULT end = hwnd_target_->EndDraw();
  if (!painted || FAILED(end)) {
    if (error) *error = "D2D frame failed: " + HresultText(end);
    return false;
  }
  return true;
}

bool Window::CaptureFrame(std::vector<uint8_t>* pixels, UINT* width, UINT* height,
                          std::string* error) {
  if (!surface_) {
    if (error) *error = "当前后端不支持窗口像素捕获";
    return false;
  }
  auto draw = [this](ID2D1RenderTarget* target, std::string* draw_error) {
    if (!target) {
      if (draw_error) *draw_error = "null target";
      return false;
    }
    if (!canvas_ || canvas_->target() != target) {
      canvas_ = std::make_unique<Canvas>(target, dwrite_.Get(), tokens_);
    }
    canvas_->Clear(theme_.palette.window);
    OnPaint(*canvas_);
    if (!options_.inset_sidebar) DrawDivider(*canvas_, theme_.palette, 0.0f, body_rect_.right,
                tokens_.sizes.titlebar - 0.5f);
    DrawChrome(*canvas_, theme_.palette, tokens_, chrome_, options_.inset_sidebar ? L"" : options_.title, true,
               IsZoomed(hwnd_) == TRUE, false, ChromeAction::kNone, ChromeAction::kNone);
    return true;
  };
  return surface_->DrawCallbackAndCapture(draw, pixels, width, height, error);
}

}  // namespace dw::ui
