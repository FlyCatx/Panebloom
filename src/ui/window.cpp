/*
 * 功能：自绘顶层窗口的窗口过程、组合目标、DPI/Resize、材质和输入分发。
 * 主要函数：Create、PaintFrame、HandleMessage、ApplyThemeInternal。
 * 生命周期：窗口拥有 Surface、Canvas 与 DWrite/D2D 借用引用；派生窗口
 * 必须在销毁前释放自己的子资源，绘制只在 UI 线程进行。
 */
#include "ui/brand.h"
#include "ui/window.h"
#include "ui/menu.h"
#include "geometry/geometry.h"

#include <d2d1helper.h>
#include <d2d1_1helper.h>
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

// 语言变化时通知同线程已打开的工作区，保留编辑内容与焦点。
void Window::RefreshOpenWindows() {
  EnumThreadWindows(GetCurrentThreadId(),[](HWND w,LPARAM)->BOOL {
    if(auto* view=static_cast<Window*>(GetPropW(w,L"DW.Workspace"))) {
      view->OnLocaleChanged();
      view->Invalidate();
      RedrawWindow(w,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
    }
    return TRUE;
  },0);
}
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
  if (!options_.render_device) options_.render_device=shared_device;
  const bool try_composition = options_.render_device != nullptr;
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
  SetPropW(hwnd_,L"DW.Workspace",this);
  created_ = true;
  ApplyThemeInternal();
  ShowWindow(hwnd_, SW_SHOWNORMAL);
  ClipFrame();
  UpdateWindow(hwnd_);
  return true;
}

bool Window::CreateNativeWindow(HWND owner, bool composition, std::string* error) {
  composition_ = composition;
  clip_width_ = -1;
  if (!options_.class_name) {
    if (error) *error = "ui window class name is empty";
    return false;
  }
  WNDCLASSEXW window_class{};
  window_class.cbSize = sizeof(window_class);
  window_class.style = CS_HREDRAW | CS_VREDRAW | (options_.double_click?CS_DBLCLKS:0);
  window_class.lpfnWndProc = WindowProc;
  window_class.hInstance = GetModuleHandleW(nullptr);
  window_class.hIcon = dw::ui::BrandIcon(false);
  window_class.hIconSm = dw::ui::BrandIcon(true);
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
  // 合成窗口直接显示预乘透明度，避免不透明底图填满抗锯齿边缘。
  if (composition) ex_style |= WS_EX_NOREDIRECTIONBITMAP;
  const DWORD style = WS_OVERLAPPEDWINDOW |
                      WS_CLIPCHILDREN;
  hwnd_ = CreateWindowExW(ex_style, options_.class_name, options_.title.c_str(), style, left,
                          top, std::max(1, width), std::max(1, height), owner, nullptr,
                          GetModuleHandleW(nullptr), this);
  if (!hwnd_) {
    if (error) *error = i18n::T(i18n::S::kWindowCreatewindowexwFailed) + Win32ErrorText(GetLastError());
    return false;
  }
  dpi_ = static_cast<float>(GetDpiForWindow(hwnd_));
  if (dpi_ <= 0.0f) dpi_ = 96.0f;
  return true;
}

bool Window::InitializeRenderer(std::string* error) {
  if (composition_) {
    if (!options_.render_device) {
      if (error) *error = i18n::T(i18n::S::kWindowCompositionRequiresRenderdevice);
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
      if (error) *error = i18n::T(i18n::S::kWindowCannotCreateDirectcompositionTarget) + surface_error;
      return false;
    }
    dwrite_ = options_.render_device->dwrite_factory();
    renderer_generation_=options_.render_device->generation();
    d2d_factory_ = options_.render_device->d2d_factory();
    if (!dwrite_ || !d2d_factory_) {
      if (error) *error = i18n::T(i18n::S::kWindowMissingDwriteD2DFactory);
      return false;
    }
  } else {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                                 d2d_factory_.GetAddressOf()))) {
      if (error) *error = i18n::T(i18n::S::kWindowD2DFactoryFailed);
      return false;
    }
    Microsoft::WRL::ComPtr<IUnknown> dwrite_unknown;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   &dwrite_unknown)) ||
        FAILED(dwrite_unknown.As(&dwrite_))) {
      if (error) *error = i18n::T(i18n::S::kWindowDwriteFactoryFailed);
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
      if (error) *error = i18n::T(i18n::S::kWindowCreatehwndrendertargetFailed);
      return false;
    }
    canvas_ = std::make_unique<Canvas>(hwnd_target_.Get(), dwrite_.Get(), tokens_);
  }
  return true;
}

void Window::ReleaseRenderer() {
  move_frames_.Reset(hwnd_);
  renderer_width_=renderer_height_=0;
  move_content_.Reset();
  in_move_loop_=false;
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
  if(hwnd_) {
    if(theme_.dark) RemovePropW(hwnd_,L"DW.Light");
    else SetPropW(hwnd_,L"DW.Light",reinterpret_cast<HANDLE>(1));
  }
  LogInfo("ui.theme", {{"backend", backend_name()},
                       {"theme", theme_.id},
                       {"dark", theme_.dark ? "true" : "false"}});
}

void Window::Invalidate() {
  content_dirty_=true;
  if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void Window::SetMinimumSize(int width_dip, int height_dip) {
  min_width_dip_ = std::max(320, width_dip);
  min_height_dip_ = std::max(240, height_dip);
}

void Window::UpdateClientLayout(float width_dip, float height_dip) {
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
  // 最小化时也要确认更新区域，否则重复 WM_PAINT 会饿死桌面宿主的 WM_TIMER。
  if (IsIconic(hwnd_)) { ValidateRect(hwnd_,nullptr); return; }
  RECT client{};
  GetClientRect(hwnd_, &client);
  if (client.right <= 0 || client.bottom <= 0) { ValidateRect(hwnd_,nullptr); return; }
  painting_ = true;
  PAINTSTRUCT paint{};
  BeginPaint(hwnd_, &paint);
  // 设备代次变化后重建整个目标，不能将旧设备上的前景贴到新上下文。
  if(surface_ && renderer_generation_!=options_.render_device->generation()) {
    const bool moving=in_move_loop_;
    ReleaseRenderer();
    std::string error;
    if(!InitializeRenderer(&error))LogWarn("ui.renderer.recreate_failed",{{"error",error}});
    in_move_loop_=moving;
  }
  if(in_move_loop_)move_frames_.Painted(hwnd_);
  UpdateClientLayout(ToDipX(client.right), ToDipY(client.bottom));
  auto draw = [this](ID2D1RenderTarget* target, std::string* error) {
    if (!target) {
      if (error) *error = "null render target";
      return false;
    }
    if (!canvas_ || canvas_->target() != target) {
      canvas_ = std::make_unique<Canvas>(target, dwrite_.Get(), tokens_);
    }
    target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    uses_wallpaper_=false;
    canvas_->draw_wallpaper=surface_ && !theme_.high_contrast?wallpaper:nullptr;
    canvas_->window=hwnd_;
    canvas_->window_dpi=dpi_;
    const RectF size = body_rect_;
    const RectF window_rect{0.0f, 0.0f, size.right, size.bottom};
    // 只在原生移动循环中缓存内容。壁纸、侧栏底图和标题栏仍跟随当前位置。
    // 动态控件通过 Invalidate 标脏，不再每 250 毫秒无条件重排整个前景。
    if (in_move_loop_ && canvas_->draw_wallpaper && !IsZoomed(hwnd_)) {
      if (!move_content_ || content_dirty_) {
        Microsoft::WRL::ComPtr<ID2D1DeviceContext> dc;
        if (SUCCEEDED(target->QueryInterface(IID_PPV_ARGS(&dc)))) {
          if (!move_content_) {
            Microsoft::WRL::ComPtr<ID2D1Bitmap1> layer;
            const auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),dpi_,dpi_);
            if (SUCCEEDED(dc->CreateBitmap(target->GetPixelSize(),nullptr,0,props,&layer)))
              move_content_=layer;
          }
          if (move_content_) {
            Microsoft::WRL::ComPtr<ID2D1Image> output;
            dc->GetTarget(&output);
            dc->SetTarget(move_content_.Get());
            canvas_->Clear({0,0,0,0});
            move_rail_={};
            canvas_->deferred_rail=&move_rail_;
            content_dirty_=false;
            OnPaint(*canvas_);
            canvas_->deferred_rail=nullptr;
            dc->SetTarget(output.Get());
          }
        }
      }
    } else {
      move_content_.Reset();
    }
    const Color background = theme_.palette.window;
    if (surface_) {
      canvas_->Clear(Color{0.0f, 0.0f, 0.0f, 0.0f});
    } else {
      canvas_->Clear(background);
    }
    canvas_->PushRoundClip(window_rect, IsZoomed(hwnd_)?0:tokens_.radii.window);
    // 窗口主体保持实色，只有 PaintRail 指定的区域参与壁纸合成。
    if (surface_) canvas_->FillRect(window_rect,background);
    if (move_content_) {
      if (move_rail_.radius>0 && wallpaper) {
        canvas_->PushRoundClip(move_rail_.rect,move_rail_.radius);
        wallpaper(target,hwnd_,dpi_);
        canvas_->PopRoundClip();
      }
      target->DrawBitmap(move_content_.Get());
    } else {
      OnPaint(*canvas_);
    }
    if (!options_.inset_sidebar) DrawDivider(*canvas_, theme_.palette, 0.0f, size.right, tokens_.sizes.titlebar - 0.5f);
    DrawChrome(*canvas_, theme_.palette, tokens_, chrome_, options_.inset_sidebar ? L"" : options_.title, active_,
               IsZoomed(hwnd_) == TRUE, group_hover_, hot_action_, pressed_action_);
    if (tile_open_) DrawTileMenu(*canvas_,tile_hot_);
    if(!IsZoomed(hwnd_)) canvas_->StrokeRoundRect(window_rect,
        tokens_.radii.window,theme_.dark?Color{1,1,1,.19f}:Color{0,0,0,.17f},1);
    canvas_->PopRoundClip();
    return true;
  };
  if (surface_) {
    std::string error;
    if (!surface_->DrawCallbackFrame(draw, &error)) {
      move_frames_.Reset(hwnd_);
      move_content_.Reset();
      in_move_loop_=false;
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

// HWND 目标忽略 alpha。仅在尺寸或 DPI 变化时重建形状，避免异步重绘闪出实色方角。
void Window::ClipFrame() {
  if (!hwnd_ || IsIconic(hwnd_)) return;
  RECT rect{};
  GetWindowRect(hwnd_, &rect);
  const int width = rect.right - rect.left, height = rect.bottom - rect.top;
  const int radius = IsZoomed(hwnd_) ? 0 : ToPx(tokens_.radii.window);
  if (clip_width_ == width && clip_height_ == height && clip_radius_ == radius) return;
  clip_width_ = width;
  clip_height_ = height;
  clip_radius_ = radius;
  const bool transparent = (GetWindowLongPtrW(hwnd_,GWL_EXSTYLE)&WS_EX_NOREDIRECTIONBITMAP)!=0;
  HRGN mask = radius ? BezierRegion(0, 0, width, height, radius*2, radius*2, transparent) : nullptr;
  if (!SetWindowRgn(hwnd_, mask, TRUE) && mask) DeleteObject(mask);
}

void Window::ResizeRenderer() {
  ClipFrame();
  if (!hwnd_) return;
  RECT client{};
  GetClientRect(hwnd_, &client);
  if (client.right <= 0 || client.bottom <= 0) return;
  // 日历等工作区会在 OnResize/OnDpiChanged 中同步重建绘制与命中快照。
  // 还原到相同像素尺寸也要先更新逻辑边界，不能等下一次 WM_PAINT。
  UpdateClientLayout(ToDipX(client.right), ToDipY(client.bottom));
  // 跨屏时 WM_DPICHANGED 内的 SetWindowPos 会同步产生 WM_SIZE，同一尺寸只改一次交换链。
  if(renderer_width_==UINT(client.right) && renderer_height_==UINT(client.bottom) &&
     renderer_dpi_==dpi_)return;
  move_frames_.Reset(hwnd_);
  move_content_.Reset();
  canvas_.reset();
  std::string error;
  if (surface_) {
    if (!surface_->Resize(static_cast<UINT>(client.right), static_cast<UINT>(client.bottom), dpi_,
                          &error)) {
      LogWarn("ui.resize.failed", {{"error", error}});
      return;
    }
  } else if (hwnd_target_) {
    const HRESULT hr = hwnd_target_->Resize(
        D2D1::SizeU(static_cast<UINT32>(client.right), static_cast<UINT32>(client.bottom)));
    if (FAILED(hr)) {
      LogWarn("ui.resize.failed", {{"error", HresultText(hr)}});
      return;
    }
    hwnd_target_->SetDpi(dpi_, dpi_);
    canvas_ = std::make_unique<Canvas>(hwnd_target_.Get(), dwrite_.Get(), tokens_);
  } else return;
  renderer_width_=UINT(client.right);
  renderer_height_=UINT(client.bottom);
  renderer_dpi_=dpi_;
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
constexpr RectF kTileMenu{45,46,277,257};
RectF TileCell(int i) {
  if (i==9) return {54,186,268,216};
  if (i==8) return {54,218,268,248};
  const float x=59+54.f*(i%4),y=i<4 ? 72.f : 145.f;
  return {x,y,x+42,y+37};
}
int TileAt(float x,float y) {
  for (int i=0;i<=9;++i) if (TileCell(i).Contains(x,y)) return i;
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
  if (fullscreen_) {
    fullscreen_=false;
    CloseTiles();
    SetWindowPlacement(hwnd_,&previous_);
    if (slot==9) return;
  } else if (slot==9) {
    MONITORINFO info{};
    info.cbSize=sizeof(info);
    previous_.length=sizeof(previous_);
    if (!GetWindowPlacement(hwnd_,&previous_) ||
        !GetMonitorInfoW(MonitorFromWindow(hwnd_,MONITOR_DEFAULTTONEAREST),&info)) return;
    CloseTiles();
    if (IsZoomed(hwnd_)) ShowWindow(hwnd_,SW_RESTORE);
    const auto& r=info.rcMonitor;
    fullscreen_=SetWindowPos(hwnd_,HWND_TOP,r.left,r.top,r.right-r.left,r.bottom-r.top,0)!=FALSE;
    return;
  }
  RECT r{};
  if (!TileTarget(slot,&r)) return;
  CloseTiles();
  if (IsZoomed(hwnd_)) ShowWindow(hwnd_,SW_RESTORE);
  SetWindowPos(hwnd_,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);
}

void Window::DrawTileMenu(Canvas& canvas,int hot) {
  const auto& p=theme_.palette;
  canvas.FillRoundRect(kTileMenu.Inset(-2),14,Color{0,0,0,.28f});
  canvas.FillRoundRect(kTileMenu,12,WithAlpha(p.sidebar,.99f));
  canvas.DrawLine(66,46,73,38,p.border,1);
  canvas.DrawLine(73,38,80,46,p.border,1);
  for (float line=0;line<=8;++line)
    canvas.DrawLine(73-line*.88f,39+line,73+line*.88f,39+line,p.sidebar,1.4f);
  DrawPopupEdge(canvas,kTileMenu,12,p.card,theme_.high_contrast,p.border);
  auto text=CaptionStyle(tokens_);
  text.size=11;
  canvas.DrawText(i18n::TW(i18n::S::kWindowMoveAndResize),{60,52,234,73},text,p.secondary);
  canvas.DrawLine(60,116,262,116,p.divider,1);
  canvas.DrawText(i18n::TW(i18n::S::kWindowArrangeInQuarters),{60,120,234,144},text,p.secondary);
  for (int i=0;i<=9;++i) {
    RECT target{};
    const bool enabled=i==9 || TileTarget(i,&target);
    const auto ink=enabled ? p.text : WithAlpha(p.text,.3f);
    const auto cell=TileCell(i);
    if (i==hot && enabled) canvas.FillRoundRect(cell,7,p.hover);
    if (i==9) {
      canvas.DrawLine(60,184,262,184,p.divider,1);
      text.align=TextAlign::kCenter;
      canvas.DrawText(i18n::TW(fullscreen_?i18n::S::kWindowExitFullScreenEsc:i18n::S::kWindowFullScreenF11),cell,text,ink);
      continue;
    }
    if (i==8) {
      text.align=TextAlign::kCenter;
      canvas.DrawText(i18n::TW(i18n::S::kWindowMoveToNextDisplay),cell,text,ink);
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
      if (fullscreen_) {ApplyTile(9);break;}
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

bool RedirectNativeChild(HWND child) {
  const auto style=GetWindowLongPtrW(child,GWL_EXSTYLE);
  if (style&WS_EX_LAYERED) return true;
  SetWindowLongPtrW(child,GWL_EXSTYLE,style|WS_EX_LAYERED);
  if (SetLayeredWindowAttributes(child,0,255,LWA_ALPHA)) return true;
  SetWindowLongPtrW(child,GWL_EXSTYLE,style);
  return false;
}

LRESULT Window::HandleMessage(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case WM_PARENTNOTIFY:
      if (LOWORD(wparam)==WM_CREATE && composition_ && options_.native_children &&
          !RedirectNativeChild(reinterpret_cast<HWND>(lparam))) {
        // 系统拒绝独立重定向时，保留原生输入和不透明窗口裁切。
        SetWindowLongPtrW(hwnd,GWL_EXSTYLE,GetWindowLongPtrW(hwnd,GWL_EXSTYLE)&~WS_EX_NOREDIRECTIONBITMAP);
        clip_width_=-1;
        ClipFrame();
      }
      break;
    case WM_NCCALCSIZE:
      return HandleNcCalcSize(hwnd, wparam, lparam);
    case WM_NCHITTEST: {
      POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      ScreenToClient(hwnd, &point);
      RECT client{};
      GetClientRect(hwnd, &client);
      chrome_ = LayoutChrome(ToDipX(client.right), tokens_, options_.inset_sidebar);
      const float x=ToDipX(point.x), y=ToDipY(point.y);
      if (composition_ && !IsZoomed(hwnd) &&
          !ContainsRoundedRect(ToDipX(client.right), ToDipY(client.bottom), tokens_.radii.window,
                               ToDipX(point.x) + .5f * ToDipX(1), ToDipY(point.y) + .5f * ToDipY(1)))
        return HTTRANSPARENT;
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
    case WM_SETTINGCHANGE:
    case WM_DISPLAYCHANGE:
      if (IsZoomed(hwnd)) SetTimer(hwnd, dw::ui::kWorkAreaTimer, 100, nullptr);
      break;
    case WM_GETMINMAXINFO: {
      auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
      dw::ui::QueryMaximizeBounds(hwnd, info);
      info->ptMinTrackSize.x = ToPx(static_cast<float>(min_width_dip_));
      info->ptMinTrackSize.y = ToPx(static_cast<float>(min_height_dip_));
      return 0;
    }
    case WM_SIZE:
      if (wparam == SIZE_MAXIMIZED) SetTimer(hwnd, dw::ui::kWorkAreaTimer, 100, nullptr);
      if (wparam == SIZE_MINIMIZED) {
        in_move_loop_=false;
        move_frames_.Reset(hwnd);
        move_content_.Reset();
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
    case WM_PRINT:
    case WM_PRINTCLIENT:
      // 无重定向的合成窗口由本窗口提供自己的像素，供模态弹窗取样。
      if(surface_ && !painting_ && wparam) {
        std::vector<uint8_t> pixels;
        UINT w=0,h=0;
        std::string error;
        if(CaptureFrame(&pixels,&w,&h,&error) && w && h && pixels.size()==size_t(w)*h*4) {
          BITMAPINFO info{};
          info.bmiHeader={sizeof(BITMAPINFOHEADER),LONG(w),-LONG(h),1,32,BI_RGB};
          SetDIBitsToDevice(reinterpret_cast<HDC>(wparam),0,0,w,h,0,0,0,h,pixels.data(),&info,DIB_RGB_COLORS);
          if(message==WM_PRINT && (lparam&PRF_CHILDREN))
            DefWindowProcW(hwnd,WM_PRINT,wparam,PRF_CHILDREN|PRF_CHECKVISIBLE);
          return 1;
        }
      }
      break;
    case WM_PAINT:
      PaintFrame();
      return 0;
    case WM_ERASEBKGND:
      return 1;
    case WM_ENTERSIZEMOVE:
      move_frames_.Reset(hwnd);
      in_move_loop_=true;
      break;
    case WM_SIZING:
      move_frames_.Reset(hwnd);
      in_move_loop_=false;
      move_content_.Reset();
      break;
    case WM_CANCELMODE:
    case WM_EXITSIZEMOVE:
      if(in_move_loop_) {
        move_frames_.Reset(hwnd);
        in_move_loop_=false;
        move_content_.Reset();
        if(uses_wallpaper_)Invalidate();
      }
      break;
    case WM_MOVE:
      if(created_ && NeedsWallpaperFrame() && !IsIconic(hwnd)) {
        if(in_move_loop_)move_frames_.Request(hwnd);
        else InvalidateRect(hwnd,nullptr,FALSE);
      }
      break;
    case WM_TIMER:
      if(wparam==MoveFrames::kTimer) {
        move_frames_.OnTimer(hwnd);
        return 0;
      }
      if (wparam == dw::ui::kWorkAreaTimer) {
        KillTimer(hwnd, dw::ui::kWorkAreaTimer);
        dw::ui::FitMaximizedWindow(hwnd);
        return 0;
      }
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
      if(LOWORD(lparam)>=HTLEFT && LOWORD(lparam)<=HTBOTTOMRIGHT)
        return DefWindowProcW(hwnd_,message,wparam,lparam);
      UpdateCursor();
      return TRUE;
    case WM_CAPTURECHANGED:
      OnMessage(message,wparam,lparam);
      if (pressed_action_ != ChromeAction::kNone) {
        pressed_action_ = ChromeAction::kNone;
        Invalidate();
      }
      return 0;
    case WM_KEYDOWN:
      if ((fullscreen_ && (wparam==VK_ESCAPE || wparam==VK_F11)) ||
          (wparam==VK_F11 && options_.tiling && CanTile())) {
        if (!(lparam & (1LL<<30))) ApplyTile(9);
        return 0;
      }
      if (options_.tiling && CanTile() && wparam==VK_F10 && (GetKeyState(VK_CONTROL)&0x8000)) {
        tile_open_=true; tile_hot_=0; Invalidate(); return 0;
      }
      if (tile_open_) {
        if (wparam==VK_ESCAPE) CloseTiles();
        else if (wparam==VK_RETURN || wparam==VK_SPACE) ApplyTile(tile_hot_);
        else if (wparam==VK_LEFT || wparam==VK_RIGHT || wparam==VK_UP || wparam==VK_DOWN || wparam==VK_TAB) {
          const int delta=wparam==VK_UP ? -4 : wparam==VK_DOWN ? 4 : wparam==VK_LEFT ? -1 : 1;
          tile_hot_=(std::max(0,tile_hot_)+delta+10)%10;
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
      RemovePropW(hwnd,L"DW.Workspace");
      RemovePropW(hwnd,L"DW.Light");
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
    if (error) *error = i18n::T(i18n::S::kWindowWindowCaptureUnavailable);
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
    const RectF bounds{0,0,body_rect_.right,body_rect_.bottom};
    canvas_->Clear(Color{0,0,0,0});
    canvas_->PushRoundClip(bounds,IsZoomed(hwnd_)?0:tokens_.radii.window);
    canvas_->FillRect(bounds,theme_.palette.window);
    OnPaint(*canvas_);
    if (!options_.inset_sidebar) DrawDivider(*canvas_, theme_.palette, 0.0f, body_rect_.right,
                tokens_.sizes.titlebar - 0.5f);
    DrawChrome(*canvas_, theme_.palette, tokens_, chrome_, options_.inset_sidebar ? L"" : options_.title, true,
               IsZoomed(hwnd_) == TRUE, false, ChromeAction::kNone, ChromeAction::kNone);
    canvas_->PopRoundClip();
    return true;
  };
  return surface_->DrawCallbackAndCapture(draw, pixels, width, height, error);
}

}  // namespace dw::ui
